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

        FProperty* Prop = CDO->GetClass()->FindPropertyByName(FName(*PropName));
        if (!Prop) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Property not found: %s"), *PropName)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetBPDefault", "MCP Set Blueprint Default"));
        CDO->Modify();

        void* ValAddr = Prop->ContainerPtrToValuePtr<void>(CDO);
        Prop->ImportText_Direct(*PropValue, ValAddr, CDO, PPF_None);

        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
        return Success();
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
        const FString BPPath   = GetStr(Params, TEXT("blueprint_path"), TEXT(""));
        const FString VarName  = GetStr(Params, TEXT("var_name"),       TEXT(""));
        const FString VarType  = GetStr(Params, TEXT("var_type"),       TEXT("bool"));

        if (BPPath.IsEmpty())  throw std::runtime_error("blueprint_path is required");
        if (VarName.IsEmpty()) throw std::runtime_error("var_name is required");

        UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *BPPath);
        if (!BP) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blueprint not found: %s"), *BPPath)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateBPVar", "MCP Create Blueprint Variable"));
        BP->Modify();

        // Build pin type
        FEdGraphPinType PinType;
        PinType.PinCategory = FName(*VarType);

        // Map common type names to proper pin categories
        static const TMap<FString,FName> TypeMap = {
            {TEXT("bool"),    UEdGraphSchema_K2::PC_Boolean},
            {TEXT("int"),     UEdGraphSchema_K2::PC_Int},
            {TEXT("int64"),   UEdGraphSchema_K2::PC_Int64},
            {TEXT("float"),   UEdGraphSchema_K2::PC_Real},
            {TEXT("double"),  UEdGraphSchema_K2::PC_Real},
            {TEXT("string"),  UEdGraphSchema_K2::PC_String},
            {TEXT("name"),    UEdGraphSchema_K2::PC_Name},
            {TEXT("text"),    UEdGraphSchema_K2::PC_Text},
            {TEXT("vector"),  UEdGraphSchema_K2::PC_Struct},
        };
        if (const FName* Mapped = TypeMap.Find(VarType.ToLower()))
            PinType.PinCategory = *Mapped;

        FBlueprintEditorUtils::AddMemberVariable(BP, FName(*VarName), PinType);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("var_name"), VarName);
        Data->SetStringField(TEXT("var_type"), PinType.PinCategory.ToString());
        return SuccessWithData(Data);
    }));
}
