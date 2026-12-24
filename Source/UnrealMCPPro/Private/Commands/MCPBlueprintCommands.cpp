#include "Commands/MCPBlueprintCommands.h"
#include "MCPPropertyUtils.h"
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
#include "EdGraphSchema_K2_Actions.h"
#include "Engine/InheritableComponentHandler.h"
#include "GameFramework/Actor.h"
#include "Components/PrimitiveComponent.h"
#include "K2Node_Event.h"
#include "K2Node_ComponentBoundEvent.h"
#include "K2Node_CallFunction.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphPin.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetStringLibrary.h"
#include "Kismet/KismetTextLibrary.h"

namespace MCPBPGraph
{
    static UBlueprint* LoadBP(const FString& Path)
    {
        if (Path.IsEmpty()) throw std::runtime_error("blueprint is required");
        UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *Path);
        if (!BP) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blueprint not found: %s"), *Path)));
        return BP;
    }

    static UEdGraph* EventGraph(UBlueprint* BP)
    {
        UEdGraph* G = FBlueprintEditorUtils::FindEventGraph(BP);
        if (!G) throw std::runtime_error("Blueprint has no event graph");
        return G;
    }

    static FString NodeId(const UEdGraphNode* N) { return N->GetName(); }

    static UEdGraphNode* FindNode(UEdGraph* G, const FString& Id)
    {
        for (UEdGraphNode* N : G->Nodes)
        {
            if (!N) continue;
            if (N->GetName() == Id || N->NodeGuid.ToString() == Id) return N;
        }
        for (UEdGraphNode* N : G->Nodes)
        {
            if (N && N->GetNodeTitle(ENodeTitleType::ListView).ToString().Equals(Id, ESearchCase::IgnoreCase)) return N;
        }
        throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Graph node '%s' not found (use get_blueprint_graph)"), *Id)));
    }

    static UEdGraphPin* FindPin(UEdGraphNode* N, const FString& Name, EEdGraphPinDirection Dir)
    {
        const FString Want = Name.Replace(TEXT(" "), TEXT(""));
        for (UEdGraphPin* P : N->Pins)
        {
            if (!P || P->bHidden || P->Direction != Dir) continue;
            if (P->PinName.ToString().Equals(Name, ESearchCase::IgnoreCase)
                || P->GetDisplayName().ToString().Replace(TEXT(" "), TEXT("")).Equals(Want, ESearchCase::IgnoreCase))
                return P;
        }
        // aliases for exec pins
        if (Name.Equals(TEXT("exec"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("execute"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("then"), ESearchCase::IgnoreCase))
            for (UEdGraphPin* P : N->Pins)
                if (P && P->Direction == Dir && P->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec) return P;
        return nullptr;
    }

    static UEdGraphPin* ExecOut(UEdGraphNode* N)
    {
        UEdGraphPin* First = nullptr;
        for (UEdGraphPin* P : N->Pins)
        {
            if (!P || P->Direction != EGPD_Output || P->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec) continue;
            if (P->PinName == UEdGraphSchema_K2::PN_Then) return P;
            if (!First) First = P;
        }
        return First;
    }

    static UEdGraphPin* ExecIn(UEdGraphNode* N)
    {
        for (UEdGraphPin* P : N->Pins)
            if (P && P->Direction == EGPD_Input && P->PinType.PinCategory == UEdGraphSchema_K2::PC_Exec) return P;
        return nullptr;
    }

    static TSharedPtr<FJsonObject> DescribeNode(UEdGraphNode* N)
    {
        TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
        O->SetStringField(TEXT("node"),  NodeId(N));
        O->SetStringField(TEXT("title"), N->GetNodeTitle(ENodeTitleType::ListView).ToString());
        O->SetStringField(TEXT("class"), N->GetClass()->GetName());
        O->SetNumberField(TEXT("x"), N->NodePosX);
        O->SetNumberField(TEXT("y"), N->NodePosY);
        if (N->IsAutomaticallyPlacedGhostNode()) O->SetStringField(TEXT("state"), TEXT("inactive until something is connected to it"));
        else if (!N->IsNodeEnabled()) O->SetStringField(TEXT("state"), TEXT("disabled"));
        TArray<TSharedPtr<FJsonValue>> Pins;
        for (UEdGraphPin* P : N->Pins)
        {
            if (!P || P->bHidden) continue;
            TSharedPtr<FJsonObject> PO = MakeShared<FJsonObject>();
            PO->SetStringField(TEXT("name"), P->PinName.ToString());
            PO->SetStringField(TEXT("dir"),  P->Direction == EGPD_Input ? TEXT("in") : TEXT("out"));
            FString Type = P->PinType.PinCategory.ToString();
            if (P->PinType.PinSubCategoryObject.IsValid()) Type += TEXT(":") + P->PinType.PinSubCategoryObject->GetName();
            PO->SetStringField(TEXT("type"), Type);
            if (!P->DefaultValue.IsEmpty()) PO->SetStringField(TEXT("default"), P->DefaultValue);
            if (P->DefaultObject) PO->SetStringField(TEXT("default"), P->DefaultObject->GetPathName());
            if (!P->DefaultTextValue.IsEmpty()) PO->SetStringField(TEXT("default"), P->DefaultTextValue.ToString());
            TArray<TSharedPtr<FJsonValue>> Links;
            for (UEdGraphPin* L : P->LinkedTo)
                if (L && L->GetOwningNode()) Links.Add(MakeShared<FJsonValueString>(NodeId(L->GetOwningNode()) + TEXT(".") + L->PinName.ToString()));
            if (Links.Num()) PO->SetArrayField(TEXT("linked_to"), Links);
            Pins.Add(MakeShared<FJsonValueObject>(PO));
        }
        O->SetArrayField(TEXT("pins"), Pins);
        return O;
    }

    /** Reads one value for a pin and says what is wrong with it, or writes it. */
    static FString PinValue(UEdGraphNode* N, const FString& Key, const TSharedPtr<FJsonValue>& Value, bool bWrite)
    {
        const UEdGraphSchema_K2* K2 = GetDefault<UEdGraphSchema_K2>();
        UEdGraphPin* Pin = FindPin(N, Key, EGPD_Input);
        if (!Pin) return FString::Printf(TEXT("no input pin '%s'"), *Key);
        FString Str;
        bool B; double D;
        if (Value->TryGetString(Str)) {}
        else if (Value->TryGetBool(B)) Str = B ? TEXT("true") : TEXT("false");
        else if (Value->TryGetNumber(D)) Str = FString::SanitizeFloat(D);
        else return FString::Printf(TEXT("pin '%s': use a string, number or bool"), *Key);

        const FName Kind = Pin->PinType.PinCategory;
        const bool bSoft = Kind == UEdGraphSchema_K2::PC_SoftObject || Kind == UEdGraphSchema_K2::PC_SoftClass;
        if (bSoft || Kind == UEdGraphSchema_K2::PC_Object || Kind == UEdGraphSchema_K2::PC_Class)
        {
            UObject* Obj = nullptr;
            if (!Str.IsEmpty() && Str != TEXT("None"))
            {
                Obj = LoadObject<UObject>(nullptr, *Str);
                if (!Obj) return FString::Printf(TEXT("pin '%s': asset not found %s"), *Key, *Str);
                // A class pin takes the class, not the Blueprint that makes it
                const bool bClassPin = Kind == UEdGraphSchema_K2::PC_Class || Kind == UEdGraphSchema_K2::PC_SoftClass;
                if (UBlueprint* AsBP = bClassPin ? Cast<UBlueprint>(Obj) : nullptr) Obj = AsBP->GeneratedClass;
            }
            // The schema drops a value it does not accept without a word: ask it first
            const FString Why = bSoft ? K2->IsPinDefaultValid(Pin, Obj ? Obj->GetPathName() : FString(), nullptr, FText::GetEmpty())
                                      : K2->IsPinDefaultValid(Pin, FString(), Obj, FText::GetEmpty());
            if (!Why.IsEmpty()) return FString::Printf(TEXT("pin '%s': %s"), *Key, *Why);
            if (bWrite) K2->TrySetDefaultObject(*Pin, Obj);
        }
        else if (Kind == UEdGraphSchema_K2::PC_Text)
        {
            if (bWrite) K2->TrySetDefaultText(*Pin, FText::FromString(Str));
        }
        else
        {
            const FString Why = K2->IsPinDefaultValid(Pin, Str, nullptr, FText::GetEmpty());
            if (!Why.IsEmpty()) return FString::Printf(TEXT("pin '%s': '%s' is not accepted: %s"), *Key, *Str, *Why);
            if (bWrite) K2->TrySetDefaultValue(*Pin, Str);
        }
        return FString();
    }

    /** All are looked at before the first is written: an error must not leave half of them changed. */
    static void CheckPinDefaults(UEdGraphNode* N, const TSharedPtr<FJsonObject>& Values)
    {
        TArray<FString> Errors;
        if (Values.IsValid())
            for (const auto& Pair : Values->Values)
            {
                FString Why = PinValue(N, FString(*Pair.Key), Pair.Value, false);
                // Spawn Actor, Create Widget, Format Text...: the class, table or format decides which other pins there are.
                // Nobody can say before it is written whether they take the other values
                const UEdGraphPin* Pin = FindPin(N, FString(*Pair.Key), EGPD_Input);
                if (Why.IsEmpty() && Pin && Values->Values.Num() > 1)
                {
                    const FName Kind = Pin->PinType.PinCategory;
                    bool bDecides = false;
                    for (const UClass* C = N->GetClass(); C && !bDecides; C = C->GetSuperClass())
                        bDecides = (C->GetName() == TEXT("K2Node_ConstructObjectFromClass") && Pin->PinName == TEXT("Class"))   // not a class variable of the actor
                            || (C->GetName() == TEXT("K2Node_GetDataTableRow") && Kind == UEdGraphSchema_K2::PC_Object)
                            || (C->GetName() == TEXT("K2Node_FormatText") && Pin->PinName == TEXT("Format"));
                    if (bDecides)
                        Why = FString::Printf(TEXT("pin '%s' can change the other pins of this node: set it in a call of its own, and then the others"), *FString(*Pair.Key));
                }
                if (!Why.IsEmpty()) Errors.Add(Why);
            }
        if (Errors.Num())
            throw std::runtime_error(TCHAR_TO_UTF8(*(TEXT("No pin value was set: ") + FString::Join(Errors, TEXT("; ")))));
    }

    static void SetPinDefaults(UEdGraphNode* N, const TSharedPtr<FJsonObject>& Values)
    {
        CheckPinDefaults(N, Values);
        if (!Values.IsValid()) return;
        TArray<FString> Done;
        for (const auto& Pair : Values->Values)
        {
            // Looked up again each time: a class pin makes the node build its pins anew, and the old ones are gone
            const FString Key(*Pair.Key), Why = PinValue(N, Key, Pair.Value, true);
            if (!Why.IsEmpty())
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s, after the node got new pins. Already set: %s"), *Why, *FString::Join(Done, TEXT(", ")))));
            Done.Add(Key);
        }
    }

    /** Function by "Class.Function" or bare name; searches self, the target component class and common libraries. */
    static UFunction* ResolveFunction(const FString& InName, UClass* SelfClass, UClass* TargetClass)
    {
        FString ClassName, FuncName = InName;
        InName.Split(TEXT("."), &ClassName, &FuncName);
        TArray<UClass*> Classes;
        if (!ClassName.IsEmpty())
        {
            UClass* C = FindFirstObject<UClass>(*ClassName, EFindFirstObjectOptions::NativeFirst);
            if (!C && ClassName.StartsWith(TEXT("U"))) C = FindFirstObject<UClass>(*ClassName.Mid(1), EFindFirstObjectOptions::NativeFirst);
            if (!C) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Class not found: %s"), *ClassName)));
            Classes.Add(C);
        }
        else
        {
            if (TargetClass) Classes.Add(TargetClass);
            if (SelfClass) Classes.Add(SelfClass);
            Classes.Append({ UKismetSystemLibrary::StaticClass(), UGameplayStatics::StaticClass(), UKismetMathLibrary::StaticClass(),
                             UKismetStringLibrary::StaticClass(), UKismetTextLibrary::StaticClass() });
        }
        for (UClass* C : Classes)
        {
            for (const FString& Candidate : { FuncName, TEXT("K2_") + FuncName })
            {
                if (UFunction* Fn = C->FindFunctionByName(FName(*Candidate)))
                    if (Fn->HasAnyFunctionFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure)) return Fn;
            }
        }
        throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
            TEXT("Blueprint-callable function '%s' not found. Use Class.Function (e.g. KismetSystemLibrary.PrintString, Actor.K2_DestroyActor, SceneComponent.K2_SetRelativeRotation)"), *InName)));
    }

    /** "x,y" or empty. Read before the node is made: FGraphNodeCreator ends the editor when it is left without Finalize(). */
    static TArray<float> NodePosition(const FString& Pos)
    {
        TArray<float> XY = MCPTypeParser::ExtractNumbers(Pos);
        if (XY.Num() != 0 && XY.Num() != 2)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("cannot read position '%s' as x,y. Nothing was added"), *Pos)));
        for (const float V : XY)
            if (FMath::Abs(V) > 1.e9f) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("position '%s' is too far away. Nothing was added"), *Pos)));
        return XY;
    }

    static void PlaceAfter(UEdGraph* G, UEdGraphNode* N, UEdGraphNode* Prev, const TArray<float>& XY)
    {
        if (XY.Num() == 2) { N->NodePosX = (int32)XY[0]; N->NodePosY = (int32)XY[1]; return; }
        if (Prev) { N->NodePosX = Prev->NodePosX + 320; N->NodePosY = Prev->NodePosY; return; }
        int32 MaxY = 0;
        for (UEdGraphNode* O : G->Nodes) if (O && O != N) MaxY = FMath::Max(MaxY, O->NodePosY);
        N->NodePosX = 0; N->NodePosY = MaxY + 250;
    }

    static FString PinId(const UEdGraphPin* P) { return NodeId(P->GetOwningNode()) + TEXT(".") + P->PinName.ToString(); }

    /** Connects A and B. An exec output and a data input hold one link only: the names of the links this cut are returned. */
    static TArray<FString> Link(UEdGraph* G, UEdGraphPin* A, UEdGraphPin* B, const TCHAR* What)
    {
        if (!A || !B)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Could not connect %s (missing pins)"), What)));
        TArray<TPair<FString, FString>> Old;
        for (UEdGraphPin* End : { A, B })
            for (UEdGraphPin* L : End->LinkedTo)
                if (L && L != A && L != B && L->GetOwningNode()) Old.Emplace(PinId(End), PinId(L));
        if (!G->GetSchema()->TryCreateConnection(A, B))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Could not connect %s: %s"), What, *G->GetSchema()->CanCreateConnection(A, B).Message.ToString())));
        TArray<FString> Cut;
        for (const auto& O : Old)
        {
            bool bStill = false;
            for (UEdGraphPin* End : { A, B })
                if (PinId(End) == O.Key)
                    for (UEdGraphPin* L : End->LinkedTo) bStill |= L && L->GetOwningNode() && PinId(L) == O.Value;
            if (!bStill) Cut.Add(O.Key + TEXT(" - ") + O.Value);
        }
        return Cut;
    }

    static void AddCutLinks(const TSharedPtr<FJsonObject>& Data, const TArray<FString>& Cut)
    {
        if (!Cut.Num()) return;
        TArray<TSharedPtr<FJsonValue>> Arr;
        for (const FString& S : Cut) Arr.Add(MakeShared<FJsonValueString>(S));
        Data->SetArrayField(TEXT("broken_links"), Arr);
    }
}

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
        UClass* Parent = MCPPropertyUtils::RequireClass(ParentClass, UObject::StaticClass());
        if (!FKismetEditorUtilities::CanCreateBlueprintOfClass(Parent))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("A Blueprint cannot be based on %s. Nothing was created"), *Parent->GetName())));

        UBlueprintFactory* Factory = NewObject<UBlueprintFactory>();
        Factory->ParentClass = Parent;

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UBlueprint::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset) throw std::runtime_error("CreateAsset returned null for Blueprint");

        UBlueprint* BP = CastChecked<UBlueprint>(NewAsset);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),    BP->GetName());
        Data->SetStringField(TEXT("package_name"),  BP->GetOutermost()->GetName());
        Data->SetStringField(TEXT("parent_class"),  BP->ParentClass ? BP->ParentClass->GetPathName() : FString());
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

        // Collision profile lives inside BodyInstance; expose it under friendly names
        if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Target))
        {
            if (PropName.Equals(TEXT("CollisionProfileName"), ESearchCase::IgnoreCase) || PropName.Equals(TEXT("collision_profile"), ESearchCase::IgnoreCase)
                || PropName.Equals(TEXT("CollisionProfile"), ESearchCase::IgnoreCase))
            {
                // All of it, not only the name: a placed actor may have its own responses under the same name ("Custom")
                const FName OldProfile = Prim->GetCollisionProfileName();
                const TEnumAsByte<ECollisionChannel> OldType = Prim->GetCollisionObjectType();
                const ECollisionEnabled::Type OldEnabled = Prim->BodyInstance.GetCollisionEnabled(false);
                const FCollisionResponseContainer OldResponses = Prim->GetCollisionResponseToChannels();
                TArray<UObject*> Instances;
                Prim->GetArchetypeInstances(Instances);
                Prim->Modify();
                Prim->SetCollisionProfileName(FName(*PropValue));
                int32 Updated = 0, OwnValue = 0;
                for (UObject* O : Instances)
                {
                    UPrimitiveComponent* Placed = Cast<UPrimitiveComponent>(O);
                    if (!Placed) continue;
                    const bool bFollow = Placed->GetCollisionProfileName() == OldProfile && Placed->GetCollisionObjectType() == OldType
                        && Placed->BodyInstance.GetCollisionEnabled(false) == OldEnabled && Placed->GetCollisionResponseToChannels() == OldResponses;
                    if (bFollow)
                    {
                        Placed->Modify();
                        Placed->SetCollisionProfileName(FName(*PropValue));
                    }
                    if (!Placed->IsTemplate() && Placed->GetTypedOuter<ULevel>()) ++(bFollow ? Updated : OwnValue);
                }
                FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
                TSharedPtr<FJsonObject> CData = MakeShared<FJsonObject>();
                CData->SetStringField(TEXT("property"), TEXT("CollisionProfileName"));
                CData->SetStringField(TEXT("value"), Prim->GetCollisionProfileName().ToString());
                CData->SetStringField(TEXT("target"), Target->GetName());
                CData->SetStringField(TEXT("target_kind"), TargetKind);
                CData->SetNumberField(TEXT("placed_updated"), (double)Updated);
                CData->SetNumberField(TEXT("placed_with_own_value"), (double)OwnValue);
                return SuccessWithData(CData);
            }
        }

        FString Error;
        int32 Updated = 0, OwnValue = 0;
        if (!MCPPropertyUtils::SetDefaultFromJson(Target, PropName, Params->TryGetField(TEXT("property_value")), Error, Updated, OwnValue))
            throw std::runtime_error(TCHAR_TO_UTF8(*Error));
        const FString NewValue = MCPPropertyUtils::ExportValue(Target, MCPPropertyUtils::FindPropertyLoose(Target->GetClass(), PropName));

        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("property"),    PropName);
        Data->SetStringField(TEXT("value"),       NewValue);
        Data->SetStringField(TEXT("target"),      Target->GetName());
        Data->SetStringField(TEXT("target_kind"), TargetKind);
        Data->SetNumberField(TEXT("placed_updated"), (double)Updated);
        Data->SetNumberField(TEXT("placed_with_own_value"), (double)OwnValue);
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

    // -------------------------------------------------------------------------
    // add_blueprint_event: BeginPlay/Tick/overlap events, or component-bound events
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_blueprint_event"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPBPGraph;
        ThrowIfPIE();
        UBlueprint* BP = LoadBP(GetStr(Params, TEXT("blueprint")));
        UEdGraph* G = EventGraph(BP);
        const FString Event = GetStr(Params, TEXT("event"));
        const FString Comp  = GetStr(Params, TEXT("component"));
        if (Event.IsEmpty()) throw std::runtime_error("event is required");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddBPEvent", "MCP Add Blueprint Event"));
        BP->Modify(); G->Modify();
        UEdGraphNode* Node = nullptr;
        if (!Comp.IsEmpty())
        {
            if (!BP->SkeletonGeneratedClass) FKismetEditorUtilities::CompileBlueprint(BP);
            FObjectProperty* CompProp = FindFProperty<FObjectProperty>(BP->SkeletonGeneratedClass, FName(*Comp));
            if (!CompProp) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Component variable '%s' not found (compile the Blueprint after adding components)"), *Comp)));
            const FName EventName(*(Event.StartsWith(TEXT("On")) ? Event : TEXT("OnComponent") + Event));
            if (!FindFProperty<FMulticastDelegateProperty>(CompProp->PropertyClass, EventName))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s has no event %s (e.g. OnComponentBeginOverlap, OnComponentEndOverlap, OnComponentHit, OnClicked)"),
                    *CompProp->PropertyClass->GetName(), *EventName.ToString())));
            if (!FKismetEditorUtilities::FindBoundEventForComponent(BP, EventName, CompProp->GetFName()))
            {
                // What FKismetEditorUtilities::CreateNewBoundEventForComponent does, without its jump to the node:
                // on 5.7 that function has no way to leave out the jump, which opens the Blueprint editor
                const FMulticastDelegateProperty* Delegate = FindFProperty<FMulticastDelegateProperty>(CompProp->PropertyClass, EventName);
                const FVector2D NodePos = G->GetGoodPlaceForNewNode();
                FEdGraphSchemaAction_K2NewNode::SpawnNode<UK2Node_ComponentBoundEvent>(G, NodePos, EK2NewNodeFlags::SelectNewNode,
                    [CompProp, Delegate](UK2Node_ComponentBoundEvent* New) { New->InitializeComponentBoundEventParams(CompProp, Delegate); });
            }
            Node = const_cast<UK2Node_ComponentBoundEvent*>(FKismetEditorUtilities::FindBoundEventForComponent(BP, EventName, CompProp->GetFName()));
        }
        else
        {
            static const TMap<FString, FName> Aliases = {
                { TEXT("beginplay"), TEXT("ReceiveBeginPlay") }, { TEXT("tick"), TEXT("ReceiveTick") },
                { TEXT("actorbeginoverlap"), TEXT("ReceiveActorBeginOverlap") }, { TEXT("actorendoverlap"), TEXT("ReceiveActorEndOverlap") },
                { TEXT("hit"), TEXT("ReceiveHit") }, { TEXT("destroyed"), TEXT("ReceiveDestroyed") },
                { TEXT("endplay"), TEXT("ReceiveEndPlay") }, { TEXT("anydamage"), TEXT("ReceiveAnyDamage") },
            };
            const FName* A = Aliases.Find(Event.ToLower().Replace(TEXT(" "), TEXT("")));
            const FName FuncName = A ? *A : FName(*Event);
            UClass* Owner = nullptr;
            for (UClass* C = BP->ParentClass; C; C = C->GetSuperClass())
                if (C->FindFunctionByName(FuncName, EIncludeSuperFlag::ExcludeSuper)) { Owner = C; }
            if (!Owner) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Event '%s' not found on %s (BeginPlay, Tick, ActorBeginOverlap, ActorEndOverlap, Hit, Destroyed, EndPlay, AnyDamage)"),
                *Event, BP->ParentClass ? *BP->ParentClass->GetName() : TEXT("?"))));
            // An event can be there only once. A new Blueprint has some of them, inactive until something is connected
            TArray<UK2Node_Event*> Events;
            FBlueprintEditorUtils::GetAllNodesOfClass<UK2Node_Event>(BP, Events);
            for (UK2Node_Event* E : Events)
                if (E->bOverrideFunction && E->EventReference.GetMemberName() == FuncName && (!Node || Node->IsAutomaticallyPlacedGhostNode())) Node = E;
            if (Node && Node->GetGraph() != G)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s is already in the graph '%s' of this Blueprint. Nothing was added"), *Event, *GetNameSafe(Node->GetGraph()))));
            if (Node) return SuccessWithData(DescribeNode(Node));
            int32 PosY = 0;
            for (UEdGraphNode* O : G->Nodes) if (O) PosY = FMath::Max(PosY, O->NodePosY + 250);
            Node = FKismetEditorUtilities::AddDefaultEventNode(BP, G, FuncName, Owner, PosY);
        }
        if (!Node) throw std::runtime_error("Failed to create the event node");
        FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
        return SuccessWithData(DescribeNode(Node));
    }));

    // -------------------------------------------------------------------------
    // add_blueprint_function_node: call a function, optionally on a component, chained after a node
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_blueprint_function_node"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPBPGraph;
        ThrowIfPIE();
        UBlueprint* BP = LoadBP(GetStr(Params, TEXT("blueprint")));
        UEdGraph* G = EventGraph(BP);
        const FString Target = GetStr(Params, TEXT("target"));
        if (!BP->SkeletonGeneratedClass) FKismetEditorUtilities::CompileBlueprint(BP);

        FObjectProperty* TargetProp = nullptr;
        if (!Target.IsEmpty())
        {
            TargetProp = FindFProperty<FObjectProperty>(BP->SkeletonGeneratedClass, FName(*Target));
            if (!TargetProp) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Target variable/component '%s' not found (compile after adding components)"), *Target)));
        }
        UFunction* Fn = ResolveFunction(GetStr(Params, TEXT("function")), BP->SkeletonGeneratedClass, TargetProp ? TargetProp->PropertyClass.Get() : nullptr);

        UEdGraphNode* Prev = HasParam(Params, TEXT("exec_from")) ? FindNode(G, GetStr(Params, TEXT("exec_from"))) : nullptr;
        UEdGraphPin* Out = nullptr;
        if (Prev)
        {
            Out = HasParam(Params, TEXT("exec_pin")) ? FindPin(Prev, GetStr(Params, TEXT("exec_pin")), EGPD_Output) : ExecOut(Prev);
            if (!Out) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s has no such exec output. Nothing was added"), *NodeId(Prev))));
        }

        const TArray<float> Position = NodePosition(GetStr(Params, TEXT("position")));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddBPCall", "MCP Add Blueprint Function Node"));
        BP->Modify(); G->Modify();
        FGraphNodeCreator<UK2Node_CallFunction> Creator(*G);
        UK2Node_CallFunction* Call = Creator.CreateNode(false);
        Call->SetFromFunction(Fn);
        PlaceAfter(G, Call, Prev, Position);
        Creator.Finalize();

        // A call that fails half way must not leave its nodes behind: a retry would add them again
        TArray<UEdGraphNode*> Added = { Call };
        TArray<FString> Cut;
        try
        {
        if (TargetProp)
        {
            FGraphNodeCreator<UK2Node_VariableGet> GetCreator(*G);
            UK2Node_VariableGet* Get = GetCreator.CreateNode(false);
            Get->VariableReference.SetSelfMember(TargetProp->GetFName());
            Get->NodePosX = Call->NodePosX - 200; Get->NodePosY = Call->NodePosY + 160;
            GetCreator.Finalize();
            Added.Add(Get);
            UEdGraphPin* SelfPin = Call->FindPin(UEdGraphSchema_K2::PN_Self);
            UEdGraphPin* ValPin = nullptr;
            for (UEdGraphPin* P : Get->Pins) if (P && P->Direction == EGPD_Output) { ValPin = P; break; }
            Link(G, ValPin, SelfPin, TEXT("the target to the call"));
        }
        const TSharedPtr<FJsonObject>* Pins = nullptr;
        if (Params->TryGetObjectField(TEXT("pins"), Pins) && Pins) SetPinDefaults(Call, *Pins);
        // Last, because it is the only step that changes what was there before
        if (Prev)
        {
            UEdGraphPin* In = ExecIn(Call);
            if (!In) throw std::runtime_error("This function is pure (no exec pin); connect its output with connect_blueprint_pins instead of exec_from");
            UEdGraphPin* Next = Out->LinkedTo.Num() ? Out->LinkedTo[0] : nullptr;
            Cut = Link(G, Out, In, TEXT("exec_from"));
            // What followed exec_from now follows the new node
            if (UEdGraphPin* Then = Next ? ExecOut(Call) : nullptr)
                if (G->GetSchema()->TryCreateConnection(Then, Next)) Cut.Reset();
        }
        }
        catch (...)
        {
            for (UEdGraphNode* N : Added) FBlueprintEditorUtils::RemoveNode(BP, N, true);
            throw;
        }

        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
        TSharedPtr<FJsonObject> Data = DescribeNode(Call);
        AddCutLinks(Data, Cut);
        Data->SetStringField(TEXT("function"), Fn->GetOuterUClass()->GetName() + TEXT(".") + Fn->GetName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // connect_blueprint_pins
    // -------------------------------------------------------------------------
    Router->Register(TEXT("connect_blueprint_pins"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPBPGraph;
        ThrowIfPIE();
        UBlueprint* BP = LoadBP(GetStr(Params, TEXT("blueprint")));
        UEdGraph* G = EventGraph(BP);
        UEdGraphNode* From = FindNode(G, GetStr(Params, TEXT("from_node")));
        UEdGraphNode* To   = FindNode(G, GetStr(Params, TEXT("to_node")));
        const FString FromPin = GetStr(Params, TEXT("from_pin"), TEXT("then"));
        const FString ToPin   = GetStr(Params, TEXT("to_pin"),   TEXT("execute"));
        UEdGraphPin* A = FindPin(From, FromPin, EGPD_Output);
        UEdGraphPin* B = FindPin(To,   ToPin,   EGPD_Input);
        if (!A) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Output pin '%s' not found on %s"), *FromPin, *NodeId(From))));
        if (!B) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Input pin '%s' not found on %s"), *ToPin, *NodeId(To))));
        FScopedTransaction Transaction(NSLOCTEXT("MCP", "ConnectBPPins", "MCP Connect Blueprint Pins"));
        BP->Modify(); G->Modify();
        const TArray<FString> Cut = Link(G, A, B, TEXT("the pins"));
        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("from"), NodeId(From) + TEXT(".") + A->PinName.ToString());
        Data->SetStringField(TEXT("to"),   NodeId(To) + TEXT(".") + B->PinName.ToString());
        AddCutLinks(Data, Cut);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_blueprint_pin_value
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_blueprint_pin_value"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPBPGraph;
        ThrowIfPIE();
        UBlueprint* BP = LoadBP(GetStr(Params, TEXT("blueprint")));
        UEdGraph* G = EventGraph(BP);
        UEdGraphNode* N = FindNode(G, GetStr(Params, TEXT("node")));
        const TSharedPtr<FJsonObject>* Pins = nullptr;
        if (!Params->TryGetObjectField(TEXT("pins"), Pins) || !Pins) throw std::runtime_error("pins ({pin: value}) is required");
        CheckPinDefaults(N, *Pins);
        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetBPPin", "MCP Set Blueprint Pin Value"));
        N->Modify();
        SetPinDefaults(N, *Pins);
        BP->Modify();
        FBlueprintEditorUtils::MarkBlueprintAsModified(BP);
        return SuccessWithData(DescribeNode(N));
    }));

    // -------------------------------------------------------------------------
    // get_blueprint_graph
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_blueprint_graph"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPBPGraph;
        UBlueprint* BP = LoadBP(GetStr(Params, TEXT("blueprint")));
        UEdGraph* G = EventGraph(BP);
        TArray<TSharedPtr<FJsonValue>> Nodes;
        for (UEdGraphNode* N : G->Nodes)
            if (N) Nodes.Add(MakeShared<FJsonValueObject>(DescribeNode(N)));
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("graph"), G->GetName());
        Data->SetArrayField(TEXT("nodes"), Nodes);
        Data->SetNumberField(TEXT("node_count"), (double)Nodes.Num());
        return SuccessWithData(Data);
    }));
}
