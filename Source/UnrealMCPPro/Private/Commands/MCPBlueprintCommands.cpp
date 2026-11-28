#include "Commands/MCPBlueprintCommands.h"
#include "Editor.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "Components/ActorComponent.h"
#include "ScopedTransaction.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Factories/BlueprintFactory.h"
#include "UObject/SavePackage.h"
#include "PackageTools.h"
#include "EdGraphSchema_K2.h"
#include "Engine/InheritableComponentHandler.h"
#include "GameFramework/Actor.h"

void FMCPBlueprintCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // create_blueprint
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_blueprint"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetPath   = GetStr(Params, TEXT("asset_path"),   TEXT(""));
        const FString AssetName   = GetStr(Params, TEXT("asset_name"),   TEXT(""));
        const FString ParentClass = GetStr(Params, TEXT("parent_class"), TEXT("Actor"));

        if (AssetPath.IsEmpty()) throw std::runtime_error("asset_path is required");
        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        // Resolve parent class
        UClass* Parent = AActor::StaticClass();
        for (TObjectIterator<UClass> It; It; ++It)
        {
            if (It->GetName() == ParentClass || It->GetPathName() == ParentClass)
            {
                Parent = *It;
                break;
            }
        }

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        UBlueprintFactory* Factory = NewObject<UBlueprintFactory>();
        Factory->ParentClass = Parent;

        UObject* NewAsset = AssetTools.CreateAsset(AssetName, AssetPath, UBlueprint::StaticClass(), Factory);
        if (!NewAsset) throw std::runtime_error("CreateAsset returned null for Blueprint");

        UBlueprint* BP = CastChecked<UBlueprint>(NewAsset);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),    BP->GetName());
        Data->SetStringField(TEXT("package_name"),  BP->GetOutermost()->GetName());
        Data->SetStringField(TEXT("parent_class"),  Parent->GetName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // add_blueprint_component
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_blueprint_component"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString BPPath    = GetStr(Params, TEXT("blueprint_path"),  TEXT(""));
        const FString CompClass = GetStr(Params, TEXT("component_class"), TEXT(""));
        const FString CompName  = GetStr(Params, TEXT("component_name"),  TEXT(""));

        if (BPPath.IsEmpty())    throw std::runtime_error("blueprint_path is required");
        if (CompClass.IsEmpty()) throw std::runtime_error("component_class is required");

        UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *BPPath);
        if (!BP) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blueprint not found: %s"), *BPPath)));

        UClass* NewCompClass = nullptr;
        for (TObjectIterator<UClass> It; It; ++It)
        {
            if ((It->GetName() == CompClass || It->GetPathName() == CompClass)
                && It->IsChildOf(UActorComponent::StaticClass()))
            {
                NewCompClass = *It;
                break;
            }
        }
        if (!NewCompClass) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Component class not found: %s"), *CompClass)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddBPComponent", "MCP Add Blueprint Component"));
        BP->Modify();

        USCS_Node* NewNode = BP->SimpleConstructionScript->CreateNode(NewCompClass,
            CompName.IsEmpty() ? FName(*CompClass) : FName(*CompName));

        BP->SimpleConstructionScript->AddNode(NewNode);
        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("component_name"), NewNode->GetVariableName().ToString());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_blueprint_default
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_blueprint_default"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString BPPath    = GetStr(Params, TEXT("blueprint_path"),  TEXT(""));
        const FString PropName  = GetStr(Params, TEXT("property_name"),   TEXT(""));
        const FString PropValue = GetStr(Params, TEXT("property_value"),  TEXT(""));

        if (BPPath.IsEmpty())   throw std::runtime_error("blueprint_path is required");
        if (PropName.IsEmpty()) throw std::runtime_error("property_name is required");

        UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *BPPath);
        if (!BP) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blueprint not found: %s"), *BPPath)));

        UObject* CDO = BP->GeneratedClass ? BP->GeneratedClass->GetDefaultObject() : nullptr;
        if (!CDO) throw std::runtime_error("Blueprint CDO unavailable; compile first");

        const FString ComponentName = GetStr(Params, TEXT("component"), TEXT(""));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetBPDefault", "MCP Set Blueprint Default"));

        // Resolve the object whose default we edit: the CDO, or a component template.
        UObject* Target = CDO;
        FString TargetKind = TEXT("class_default_object");
        if (!ComponentName.IsEmpty())
        {
            Target = nullptr;
            const FName CompFName(*ComponentName);

            // 1) Components added via the SCS of this Blueprint or one of its parent Blueprints.
            for (UBlueprint* Cur = BP; Cur && !Target;
                 Cur = Cast<UBlueprint>(Cur->ParentClass ? Cur->ParentClass->ClassGeneratedBy : nullptr))
            {
                if (!Cur->SimpleConstructionScript) continue;
                for (USCS_Node* Node : Cur->SimpleConstructionScript->GetAllNodes())
                {
                    if (!Node || Node->GetVariableName() != CompFName) continue;
                    if (Cur == BP)
                    {
                        Target = Node->ComponentTemplate;
                        TargetKind = TEXT("scs_component_template");
                    }
                    else if (UInheritableComponentHandler* ICH = BP->GetInheritableComponentHandler(true))
                    {
                        // Inherited from a parent Blueprint: edit (or create) an override template
                        ICH->Modify();
                        const FComponentKey Key(Node);
                        Target = ICH->GetOverridenComponentTemplate(Key);
                        if (!Target) Target = ICH->CreateOverridenComponentTemplate(Key);
                        TargetKind = TEXT("inherited_component_override");
                    }
                    break;
                }
            }

            // 2) Native components (created in C++ constructors) live on the CDO.
            if (!Target)
            {
                if (AActor* ActorCDO = Cast<AActor>(CDO))
                {
                    TInlineComponentArray<UActorComponent*> Comps;
                    ActorCDO->GetComponents(Comps);
                    for (UActorComponent* C : Comps)
                    {
                        if (C && C->GetFName() == CompFName)
                        {
                            Target = C;
                            TargetKind = TEXT("native_component");
                            break;
                        }
                    }
                }
            }

            if (!Target)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("Component '%s' not found in Blueprint '%s' (checked SCS, parent Blueprints and native components)"),
                    *ComponentName, *BPPath)));
        }

        FProperty* Prop = Target->GetClass()->FindPropertyByName(FName(*PropName));
        if (!Prop)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Property '%s' not found on %s"), *PropName, *Target->GetClass()->GetName())));

        Target->Modify();
        void* ValAddr = Prop->ContainerPtrToValuePtr<void>(Target);
        const TCHAR* ImportResult = Prop->ImportText_Direct(*PropValue, ValAddr, Target, PPF_None);
        if (!ImportResult)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Could not parse value '%s' for property '%s' (%s)"), *PropValue, *PropName, *Prop->GetCPPType())));

        FString NewValue;
        Prop->ExportTextItem_Direct(NewValue, ValAddr, nullptr, Target, PPF_None);

        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("property"),    PropName);
        Data->SetStringField(TEXT("value"),       NewValue);
        Data->SetStringField(TEXT("target"),      Target->GetName());
        Data->SetStringField(TEXT("target_kind"), TargetKind);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_blueprint_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_blueprint_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString BPPath = GetStr(Params, TEXT("blueprint_path"), TEXT(""));
        if (BPPath.IsEmpty()) throw std::runtime_error("blueprint_path is required");

        UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *BPPath);
        if (!BP) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blueprint not found: %s"), *BPPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("name"),         BP->GetName());
        Data->SetStringField(TEXT("package_name"), BP->GetOutermost()->GetName());
        Data->SetStringField(TEXT("parent_class"), BP->ParentClass ? BP->ParentClass->GetName() : TEXT(""));
        Data->SetBoolField  (TEXT("is_data_only"), FBlueprintEditorUtils::IsDataOnlyBlueprint(BP));

        // Variables
        TArray<TSharedPtr<FJsonValue>> VarArr;
        for (const FBPVariableDescription& Var : BP->NewVariables)
        {
            TSharedPtr<FJsonObject> V = MakeShared<FJsonObject>();
            V->SetStringField(TEXT("name"),     Var.VarName.ToString());
            V->SetStringField(TEXT("type"),     Var.VarType.PinCategory.ToString());
            V->SetStringField(TEXT("category"), Var.Category.ToString());
            VarArr.Add(MakeShared<FJsonValueObject>(V));
        }
        Data->SetArrayField(TEXT("variables"), VarArr);

        // SCS Components
        TArray<TSharedPtr<FJsonValue>> CompArr;
        if (BP->SimpleConstructionScript)
        {
            for (USCS_Node* Node : BP->SimpleConstructionScript->GetAllNodes())
            {
                if (!Node) continue;
                TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
                C->SetStringField(TEXT("name"),  Node->GetVariableName().ToString());
                C->SetStringField(TEXT("class"), Node->ComponentClass ? Node->ComponentClass->GetName() : TEXT(""));
                CompArr.Add(MakeShared<FJsonValueObject>(C));
            }
        }
        Data->SetArrayField(TEXT("components"), CompArr);

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // compile_blueprint
    // -------------------------------------------------------------------------
    Router->Register(TEXT("compile_blueprint"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString BPPath = GetStr(Params, TEXT("blueprint_path"), TEXT(""));
        if (BPPath.IsEmpty()) throw std::runtime_error("blueprint_path is required");

        UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *BPPath);
        if (!BP) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blueprint not found: %s"), *BPPath)));

        EBlueprintCompileOptions Options = EBlueprintCompileOptions::None;
        if (GetBool(Params, TEXT("save_on_compile"), false))
            Options |= EBlueprintCompileOptions::SaveIntermediateProducts;

        FKismetEditorUtilities::CompileBlueprint(BP, Options);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField  (TEXT("compile_ok"), BP->Status == BS_UpToDate || BP->Status == BS_UpToDateWithWarnings);
        Data->SetStringField(TEXT("status"),
            BP->Status == BS_UpToDate             ? TEXT("up_to_date") :
            BP->Status == BS_UpToDateWithWarnings ? TEXT("warnings")   :
            BP->Status == BS_Error                ? TEXT("error")      :
            TEXT("unknown"));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // create_blueprint_variable
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_blueprint_variable"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString BPPath       = GetStr(Params, TEXT("blueprint_path"), TEXT(""));
        const FString VarName      = GetStr(Params, TEXT("var_name"),       TEXT(""));
        const FString VarType      = GetStr(Params, TEXT("var_type"),       TEXT("bool"));
        const FString DefaultValue = GetStr(Params, TEXT("default_value"),  TEXT(""));

        if (BPPath.IsEmpty())  throw std::runtime_error("blueprint_path is required");
        if (VarName.IsEmpty()) throw std::runtime_error("var_name is required");

        UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *BPPath);
        if (!BP) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blueprint not found: %s"), *BPPath)));

        // Build a UE5-correct pin type
        FEdGraphPinType PinType;
        const FString T = VarType.ToLower();
        auto SetStruct = [&PinType](UScriptStruct* S)
        {
            PinType.PinCategory = UEdGraphSchema_K2::PC_Struct;
            PinType.PinSubCategoryObject = S;
        };
        if      (T == TEXT("bool") || T == TEXT("boolean"))                      PinType.PinCategory = UEdGraphSchema_K2::PC_Boolean;
        else if (T == TEXT("int") || T == TEXT("integer") || T == TEXT("int32"))  PinType.PinCategory = UEdGraphSchema_K2::PC_Int;
        else if (T == TEXT("int64"))                                             PinType.PinCategory = UEdGraphSchema_K2::PC_Int64;
        else if (T == TEXT("byte"))                                              PinType.PinCategory = UEdGraphSchema_K2::PC_Byte;
        else if (T == TEXT("float") || T == TEXT("double") || T == TEXT("real"))
        {
            // UE5 Blueprint "Float" variables are real pins with double precision
            PinType.PinCategory    = UEdGraphSchema_K2::PC_Real;
            PinType.PinSubCategory = UEdGraphSchema_K2::PC_Double;
        }
        else if (T == TEXT("string"))    PinType.PinCategory = UEdGraphSchema_K2::PC_String;
        else if (T == TEXT("name"))      PinType.PinCategory = UEdGraphSchema_K2::PC_Name;
        else if (T == TEXT("text"))      PinType.PinCategory = UEdGraphSchema_K2::PC_Text;
        else if (T == TEXT("vector"))    SetStruct(TBaseStructure<FVector>::Get());
        else if (T == TEXT("vector2d"))  SetStruct(TBaseStructure<FVector2D>::Get());
        else if (T == TEXT("rotator"))   SetStruct(TBaseStructure<FRotator>::Get());
        else if (T == TEXT("transform")) SetStruct(TBaseStructure<FTransform>::Get());
        else if (T == TEXT("color") || T == TEXT("linearcolor")) SetStruct(TBaseStructure<FLinearColor>::Get());
        else
        {
            // Fall back to a reflected struct, enum or object class by name / path
            UObject* Found = nullptr;
            if (VarType.StartsWith(TEXT("/")))
                Found = LoadObject<UObject>(nullptr, *VarType);
            if (!Found) Found = FindFirstObject<UScriptStruct>(*VarType, EFindFirstObjectOptions::NativeFirst);
            if (!Found) Found = FindFirstObject<UEnum>(*VarType, EFindFirstObjectOptions::NativeFirst);
            if (!Found) Found = FindFirstObject<UClass>(*VarType, EFindFirstObjectOptions::NativeFirst);
            if (UBlueprint* TypeBP = Cast<UBlueprint>(Found)) Found = TypeBP->GeneratedClass;

            if (UScriptStruct* S = Cast<UScriptStruct>(Found))
            {
                SetStruct(S);
            }
            else if (UEnum* E = Cast<UEnum>(Found))
            {
                PinType.PinCategory = UEdGraphSchema_K2::PC_Byte;
                PinType.PinSubCategoryObject = E;
            }
            else if (UClass* C = Cast<UClass>(Found))
            {
                PinType.PinCategory = UEdGraphSchema_K2::PC_Object;
                PinType.PinSubCategoryObject = C;
            }
            else
            {
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("Unknown variable type '%s'. Use Bool, Int, Int64, Byte, Float, String, Name, Text, Vector, Vector2D, Rotator, Transform, Color, or a struct/enum/class name or path."),
                    *VarType)));
            }
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateBPVar", "MCP Create Blueprint Variable"));
        BP->Modify();

        if (!FBlueprintEditorUtils::AddMemberVariable(BP, FName(*VarName), PinType, DefaultValue))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Failed to add variable '%s' (name already in use?)"), *VarName)));

        // Compile so the variable exists on the generated class / CDO with its default value
        FKismetEditorUtilities::CompileBlueprint(BP);

        FString AppliedDefault;
        if (BP->GeneratedClass)
        {
            if (FProperty* Prop = BP->GeneratedClass->FindPropertyByName(FName(*VarName)))
            {
                UObject* CDO = BP->GeneratedClass->GetDefaultObject();
                Prop->ExportTextItem_Direct(AppliedDefault, Prop->ContainerPtrToValuePtr<void>(CDO), nullptr, CDO, PPF_None);
            }
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("var_name"),     VarName);
        Data->SetStringField(TEXT("pin_category"), PinType.PinCategory.ToString());
        if (!PinType.PinSubCategory.IsNone())
            Data->SetStringField(TEXT("pin_sub_category"), PinType.PinSubCategory.ToString());
        if (PinType.PinSubCategoryObject.IsValid())
            Data->SetStringField(TEXT("pin_sub_category_object"), PinType.PinSubCategoryObject->GetPathName());
        Data->SetStringField(TEXT("default_value"), AppliedDefault);
        Data->SetBoolField  (TEXT("compiled"),      BP->Status != BS_Error);
        return SuccessWithData(Data);
    }));
}
