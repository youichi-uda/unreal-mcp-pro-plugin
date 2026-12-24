#include "Commands/MCPAICommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/BTNode.h"
#include "BehaviorTree/BTTaskNode.h"
#include "BehaviorTree/BTCompositeNode.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Bool.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Float.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Int.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Object.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Vector.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_String.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Enum.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Class.h"
#include "EnvironmentQuery/EnvQuery.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AIController.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "MCPPropertyUtils.h"
#include "BehaviorTree/BTDecorator.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/Composites/BTComposite_Selector.h"
#include "BehaviorTree/Composites/BTComposite_Sequence.h"
#include "BehaviorTree/Composites/BTComposite_SimpleParallel.h"
#include "BehaviorTree/Tasks/BTTask_RunBehavior.h"
#include "BehaviorTreeGraph.h"
#include "BehaviorTreeGraphNode.h"
#include "BehaviorTreeGraphNode_Root.h"
#include "BehaviorTreeGraphNode_Composite.h"
#include "BehaviorTreeGraphNode_SimpleParallel.h"
#include "BehaviorTreeGraphNode_Task.h"
#include "BehaviorTreeGraphNode_SubtreeTask.h"
#include "BehaviorTreeGraphNode_Decorator.h"
#include "BehaviorTreeGraphNode_Service.h"
#include "EdGraphSchema_BehaviorTree.h"
#include "AIGraphTypes.h"
#include "EdGraph/EdGraphPin.h"
#include "Kismet2/BlueprintEditorUtils.h"

namespace MCPBTHelpers
{
    /** The asset's editor graph, created the same way the Behavior Tree editor does when missing. */
    static UBehaviorTreeGraph* EnsureGraph(UBehaviorTree* BT)
    {
        if (UBehaviorTreeGraph* Existing = Cast<UBehaviorTreeGraph>(BT->BTGraph))
            return Existing;
        BT->Modify();
        const TSubclassOf<UEdGraphSchema> SchemaClass = GetDefault<UBehaviorTreeGraph>()->Schema;
        BT->BTGraph = FBlueprintEditorUtils::CreateNewGraph(BT, TEXT("Behavior Tree"), UBehaviorTreeGraph::StaticClass(),
            SchemaClass ? SchemaClass : TSubclassOf<UEdGraphSchema>(UEdGraphSchema_BehaviorTree::StaticClass()));
        UBehaviorTreeGraph* Graph = Cast<UBehaviorTreeGraph>(BT->BTGraph);
        if (!Graph) throw std::runtime_error("Could not create the Behavior Tree graph");
        Graph->GetSchema()->CreateDefaultNodesForGraph(*Graph);
        Graph->OnCreated();      // also spawns graph nodes for an existing runtime tree
        Graph->Initialize();
        Graph->UpdateAsset(UBehaviorTreeGraph::ClearDebuggerFlags | UBehaviorTreeGraph::KeepRebuildCounter);
        return Graph;
    }

    static FString NodeDisplayName(UBehaviorTreeGraphNode* Node)
    {
        if (Cast<UBehaviorTreeGraphNode_Root>(Node)) return TEXT("Root");
        if (UBTNode* BTNode = Cast<UBTNode>(Node->NodeInstance)) return BTNode->GetNodeName();
        return Node->GetName();
    }

    static UBehaviorTreeGraphNode* FindNode(UBehaviorTreeGraph* Graph, const FString& Name)
    {
        const bool bRoot = Name.IsEmpty() || Name.Equals(TEXT("Root"), ESearchCase::IgnoreCase);
        TArray<UBehaviorTreeGraphNode*> Named;
        for (UEdGraphNode* N : Graph->Nodes)
        {
            UBehaviorTreeGraphNode* BTN = Cast<UBehaviorTreeGraphNode>(N);
            if (!BTN) continue;
            if (bRoot ? Cast<UBehaviorTreeGraphNode_Root>(BTN) != nullptr : BTN->GetName() == Name) return BTN;
            if (!bRoot && NodeDisplayName(BTN).Equals(Name, ESearchCase::IgnoreCase)) Named.Add(BTN);
        }
        // Without a node_name every Sequence is called "Sequence"
        if (Named.Num() > 1)
        {
            TArray<FString> Names;
            for (UBehaviorTreeGraphNode* BTN : Named) Names.Add(BTN->GetName());
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%d nodes are called '%s'. Use one object_name instead: %s"),
                Named.Num(), *Name, *FString::Join(Names, TEXT(", ")))));
        }
        return Named.Num() ? Named[0] : nullptr;
    }

    /** Resolve a node class by short name (with or without prefix), class path or Blueprint path. */
    static UClass* ResolveNodeClass(const FString& InName, UClass* BaseClass, const TCHAR* Prefix)
    {
        if (InName.IsEmpty()) return nullptr;
        UClass* Found = nullptr;
        if (InName.StartsWith(TEXT("/")))
        {
            if (UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *InName, nullptr, LOAD_NoWarn | LOAD_Quiet))
                Found = BP->GeneratedClass;
            else
                Found = LoadObject<UClass>(nullptr, *InName, nullptr, LOAD_NoWarn | LOAD_Quiet);
        }
        if (!Found) Found = FindFirstObject<UClass>(*InName, EFindFirstObjectOptions::NativeFirst);
        if (!Found) Found = FindFirstObject<UClass>(*(FString(Prefix) + InName), EFindFirstObjectOptions::NativeFirst);
        if (Found && !Found->IsChildOf(BaseClass))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s is not a %s"), *Found->GetName(), *BaseClass->GetName())));
        if (Found && Found->HasAnyClassFlags(CLASS_Abstract))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s is abstract"), *Found->GetName())));
        return Found;
    }

    static TArray<UBehaviorTreeGraphNode*> ChildrenOf(UBehaviorTreeGraphNode* Parent)
    {
        TArray<UBehaviorTreeGraphNode*> Out;
        if (UEdGraphPin* OutPin = Parent->GetOutputPin())
            for (UEdGraphPin* Linked : OutPin->LinkedTo)
                if (UBehaviorTreeGraphNode* C = Linked ? Cast<UBehaviorTreeGraphNode>(Linked->GetOwningNode()) : nullptr)
                    Out.Add(C);
        return Out;
    }
}

void FMCPAICommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_behavior_tree
    Router->Register(TEXT("create_behavior_tree"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/AI"));
        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        // Find BehaviorTree factory
        UFactory* BTFactory = nullptr;
        for (UFactory* Factory : AssetTools.GetNewAssetFactories())
        {
            if (Factory && Factory->GetSupportedClass() == UBehaviorTree::StaticClass())
            {
                BTFactory = Factory;
                break;
            }
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateBT", "MCP Create Behavior Tree"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UBehaviorTree::StaticClass(), AssetName, AssetPath, BTFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create BehaviorTree: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        return SuccessWithData(Data);
    }));

    // create_blackboard
    Router->Register(TEXT("create_blackboard"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/AI"));
        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        UFactory* BBFactory = nullptr;
        for (UFactory* Factory : AssetTools.GetNewAssetFactories())
        {
            if (Factory && Factory->GetSupportedClass() == UBlackboardData::StaticClass())
            {
                BBFactory = Factory;
                break;
            }
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateBB", "MCP Create Blackboard"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UBlackboardData::StaticClass(), AssetName, AssetPath, BBFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create Blackboard: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        return SuccessWithData(Data);
    }));

    // add_bt_node
    Router->Register(TEXT("add_bt_node"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPBTHelpers;
        ThrowIfPIE();
        const FString TreePath  = GetStr(Params, TEXT("tree"));
        const FString NodeType  = GetStr(Params, TEXT("node_type"));
        const FString ParentKey = GetStr(Params, TEXT("parent"));
        FString NodeClassName   = GetStr(Params, TEXT("node_class"));
        if (NodeClassName.IsEmpty()) NodeClassName = GetStr(Params, TEXT("task_class"));
        const FString NodeName  = GetStr(Params, TEXT("node_name"));
        if (TreePath.IsEmpty()) throw std::runtime_error("tree is required");

        UBehaviorTree* BT = LoadObject<UBehaviorTree>(nullptr, *TreePath);
        if (!BT) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Behavior Tree not found: %s"), *TreePath)));

        const bool bSubNode = NodeType == TEXT("Decorator") || NodeType == TEXT("Service");
        UClass* InstanceClass = nullptr;
        UClass* GraphNodeClass = nullptr;
        if (NodeType == TEXT("Selector"))            { InstanceClass = UBTComposite_Selector::StaticClass();       GraphNodeClass = UBehaviorTreeGraphNode_Composite::StaticClass(); }
        else if (NodeType == TEXT("Sequence"))       { InstanceClass = UBTComposite_Sequence::StaticClass();       GraphNodeClass = UBehaviorTreeGraphNode_Composite::StaticClass(); }
        else if (NodeType == TEXT("SimpleParallel")) { InstanceClass = UBTComposite_SimpleParallel::StaticClass(); GraphNodeClass = UBehaviorTreeGraphNode_SimpleParallel::StaticClass(); }
        else if (NodeType == TEXT("Task"))
        {
            InstanceClass = ResolveNodeClass(NodeClassName, UBTTaskNode::StaticClass(), TEXT("BTTask_"));
            if (!InstanceClass) throw std::runtime_error("Task nodes need node_class, e.g. BTTask_Wait, BTTask_MoveTo or a Blueprint task path");
            GraphNodeClass = InstanceClass->IsChildOf(UBTTask_RunBehavior::StaticClass())
                ? UBehaviorTreeGraphNode_SubtreeTask::StaticClass() : UBehaviorTreeGraphNode_Task::StaticClass();
        }
        else if (NodeType == TEXT("Decorator"))
        {
            InstanceClass = ResolveNodeClass(NodeClassName, UBTDecorator::StaticClass(), TEXT("BTDecorator_"));
            if (!InstanceClass) throw std::runtime_error("Decorator nodes need node_class, e.g. BTDecorator_Blackboard, BTDecorator_Cooldown");
            GraphNodeClass = UBehaviorTreeGraphNode_Decorator::StaticClass();
        }
        else if (NodeType == TEXT("Service"))
        {
            InstanceClass = ResolveNodeClass(NodeClassName, UBTService::StaticClass(), TEXT("BTService_"));
            if (!InstanceClass) throw std::runtime_error("Service nodes need node_class, e.g. BTService_DefaultFocus");
            GraphNodeClass = UBehaviorTreeGraphNode_Service::StaticClass();
        }
        else throw std::runtime_error("node_type must be Selector, Sequence, SimpleParallel, Task, Decorator or Service");

        const TSharedPtr<FJsonObject>* Given = nullptr;
        if (Params->TryGetObjectField(TEXT("properties"), Given) && Given)
        {
            const FString Problem = MCPPropertyUtils::NewObjectProblem(InstanceClass, *Given);
            if (!Problem.IsEmpty()) throw std::runtime_error(TCHAR_TO_UTF8(*(Problem + TEXT(". No node was added"))));
        }

        // A tree without nodes has only the root to offer; the graph that shows it is not made for a call that fails
        const bool bAsksRoot = ParentKey.IsEmpty() || ParentKey.Equals(TEXT("Root"), ESearchCase::IgnoreCase);
        if (!BT->BTGraph && !BT->RootNode && (!bAsksRoot || bSubNode || NodeType == TEXT("Task")))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s has no nodes yet. Add a composite under Root first"), *TreePath)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddBTNode", "MCP Add Behavior Tree Node"));
        UBehaviorTreeGraph* Graph = EnsureGraph(BT);

        UBehaviorTreeGraphNode* Parent = FindNode(Graph, ParentKey);
        if (!Parent)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Parent node '%s' not found in %s"), *ParentKey, *TreePath)));

        if (bSubNode && Cast<UBehaviorTreeGraphNode_Root>(Parent))
            throw std::runtime_error("Decorators and services must attach to a composite or task node, not Root");
        if (!bSubNode && Cast<UBehaviorTreeGraphNode_Root>(Parent) && ChildrenOf(Parent).Num() > 0)
            throw std::runtime_error("Root already has a child; pass that composite's node_name as parent");
        Graph->Modify();

        UBehaviorTreeGraphNode* NewNode = NewObject<UBehaviorTreeGraphNode>(Graph, GraphNodeClass);
        NewNode->ClassData = FGraphNodeClassData(InstanceClass, FString());

        if (bSubNode)
        {
            // Same path as the editor's "Add Decorator/Service" action; also rebuilds the runtime tree
            Parent->AddSubNode(NewNode, Graph);
        }
        else
        {
            NewNode->SetFlags(RF_Transactional);
            Graph->AddNode(NewNode, /*bFromUI=*/false, /*bSelectNewNode=*/false);
            NewNode->CreateNewGuid();
            NewNode->PostPlacedNewNode();       // spawns NodeInstance from ClassData
            NewNode->AllocateDefaultPins();

            // Execution order follows X position: place after existing siblings
            int32 X = Parent->NodePosX;
            const TArray<UBehaviorTreeGraphNode*> Siblings = ChildrenOf(Parent);
            for (UBehaviorTreeGraphNode* S : Siblings) X = FMath::Max(X, S->NodePosX + 300);
            NewNode->NodePosX = X;
            NewNode->NodePosY = Parent->NodePosY + 200;

            UEdGraphPin* OutPin = Parent->GetOutputPin();
            UEdGraphPin* InPin  = NewNode->GetInputPin();
            if (!OutPin || !InPin || !Graph->GetSchema()->TryCreateConnection(OutPin, InPin))
            {
                Graph->RemoveNode(NewNode);
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("A %s node cannot be connected under '%s' (Root accepts one composite; tasks cannot have children)"),
                    *NodeType, *NodeDisplayName(Parent))));
            }
        }

        UBTNode* Instance = Cast<UBTNode>(NewNode->NodeInstance);
        if (!Instance) throw std::runtime_error("Node instance was not created");
        if (!NodeName.IsEmpty())
        {
            Instance->Modify();
            Instance->NodeName = NodeName;
        }

        TSharedPtr<FJsonObject> PropResult;
        const TSharedPtr<FJsonObject>* Props = nullptr;
        if (Params->TryGetObjectField(TEXT("properties"), Props) && Props && Props->IsValid())
        {
            PropResult = MCPPropertyUtils::ApplyJson(Instance, *Props);
            if (MCPPropertyUtils::HasErrors(PropResult))
                throw std::runtime_error(TCHAR_TO_UTF8(*(TEXT("Node added but properties failed: ") + MCPPropertyUtils::ErrorsToString(PropResult))));
        }

        Graph->UpdateAsset();
        Graph->NotifyGraphChanged();
        BT->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("tree"),       BT->GetPathName());
        Data->SetStringField(TEXT("node_type"),  NodeType);
        Data->SetStringField(TEXT("node_class"), InstanceClass->GetName());
        Data->SetStringField(TEXT("node_name"),  Instance->GetNodeName());
        Data->SetStringField(TEXT("object_name"), NewNode->GetName());
        Data->SetStringField(TEXT("parent"),     NodeDisplayName(Parent));
        Data->SetBoolField  (TEXT("runtime_root_set"), BT->RootNode != nullptr);
        if (PropResult.IsValid()) Data->SetObjectField(TEXT("properties"), PropResult->GetObjectField(TEXT("applied")));
        return SuccessWithData(Data);
    }));

    // set_blackboard_key
    Router->Register(TEXT("set_blackboard_key"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString BBPath   = GetStr(Params, TEXT("blackboard_path"), TEXT(""));
        const FString KeyName  = GetStr(Params, TEXT("key_name"), TEXT(""));
        const FString KeyType  = GetStr(Params, TEXT("key_type"), TEXT("Float"));

        if (BBPath.IsEmpty())  throw std::runtime_error("blackboard_path is required");
        if (KeyName.IsEmpty()) throw std::runtime_error("key_name is required");

        UBlackboardData* BB = LoadObject<UBlackboardData>(nullptr, *BBPath);
        if (!BB)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Blackboard not found: %s"), *BBPath)));

        auto TypeName = [](const UBlackboardKeyType* Type)
        {
            FString Name = Type ? Type->GetClass()->GetName() : TEXT("None");
            Name.RemoveFromStart(TEXT("BlackboardKeyType_"));
            return Name;
        };

        // Read before anything is made
        const FString EnumName  = GetStr(Params, TEXT("enum"));
        const FString BaseClass = GetStr(Params, TEXT("base_class"));
        UEnum* Enum = nullptr;
        if (KeyType == TEXT("Enum"))
        {
            const bool bExists = BB->Keys.ContainsByPredicate([&KeyName](const FBlackboardEntry& E) { return E.EntryName == FName(*KeyName); });
            if (EnumName.IsEmpty() && !bExists) throw std::runtime_error("An Enum key needs enum: the path of an enum asset or /Script/Module.EnumName. Nothing was changed");
            if (!EnumName.IsEmpty()) Enum = EnumName.StartsWith(TEXT("/"))
                ? LoadObject<UEnum>(nullptr, *EnumName, nullptr, LOAD_NoWarn | LOAD_Quiet)
                : FindFirstObject<UEnum>(*EnumName, EFindFirstObjectOptions::NativeFirst);
            if (!Enum && !EnumName.IsEmpty()) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Enum not found: %s. Nothing was changed"), *EnumName)));
        }
        else if (!EnumName.IsEmpty()) throw std::runtime_error("enum is only for a key of the type Enum. Nothing was changed");
        UClass* Base = nullptr;
        if (!BaseClass.IsEmpty())
        {
            if (KeyType != TEXT("Object") && KeyType != TEXT("Class")) throw std::runtime_error("base_class is only for a key of the type Object or Class. Nothing was changed");
            Base = MCPPropertyUtils::RequireClass(BaseClass, UObject::StaticClass());
        }

        // Check if key already exists
        for (const FBlackboardEntry& Entry : BB->Keys)
        {
            if (Entry.EntryName == FName(*KeyName))
            {
                const FString Is = TypeName(Entry.KeyType);
                if (!Is.Equals(KeyType, ESearchCase::IgnoreCase))
                    throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("The key '%s' exists and is a %s, not a %s. Nothing was changed"), *KeyName, *Is, *KeyType)));
                // An enum or a class that was named must be the one it has
                const UBlackboardKeyType_Enum* EnumKey = Cast<UBlackboardKeyType_Enum>(Entry.KeyType);
                const UBlackboardKeyType_Object* ObjectKey = Cast<UBlackboardKeyType_Object>(Entry.KeyType);
                const UBlackboardKeyType_Class* ClassKey = Cast<UBlackboardKeyType_Class>(Entry.KeyType);
                const UObject* Has = EnumKey ? (const UObject*)EnumKey->EnumType : ObjectKey ? (const UObject*)ObjectKey->BaseClass : ClassKey ? (const UObject*)ClassKey->BaseClass : nullptr;
                const UObject* Asked = Enum ? (const UObject*)Enum : (const UObject*)Base;
                if (Asked && Asked != Has)
                    throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("The key '%s' exists and is for %s, not %s. Nothing was changed"),
                        *KeyName, Has ? *Has->GetPathName() : TEXT("nothing"), *Asked->GetPathName())));
                TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
                Data->SetStringField(TEXT("key_name"), KeyName);
                Data->SetStringField(TEXT("key_type"), Is);
                Data->SetBoolField(TEXT("already_existed"), true);
                return SuccessWithData(Data);
            }
        }

        // Add new key
        FBlackboardEntry NewEntry;
        NewEntry.EntryName = FName(*KeyName);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetBBKey", "MCP Set Blackboard Key"));
        BB->Modify();

        if (KeyType == TEXT("Bool"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Bool>(BB);
        else if (KeyType == TEXT("Int"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Int>(BB);
        else if (KeyType == TEXT("Float"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Float>(BB);
        else if (KeyType == TEXT("Vector"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Vector>(BB);
        else if (KeyType == TEXT("String"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_String>(BB);
        else if (KeyType == TEXT("Object"))
        {
            UBlackboardKeyType_Object* Key = NewObject<UBlackboardKeyType_Object>(BB);
            if (Base) Key->BaseClass = Base;
            NewEntry.KeyType = Key;
        }
        else if (KeyType == TEXT("Class"))
        {
            UBlackboardKeyType_Class* Key = NewObject<UBlackboardKeyType_Class>(BB);
            if (Base) Key->BaseClass = Base;
            NewEntry.KeyType = Key;
        }
        else if (KeyType == TEXT("Enum"))
        {
            UBlackboardKeyType_Enum* Key = NewObject<UBlackboardKeyType_Enum>(BB);
            Key->EnumType = Enum;
            NewEntry.KeyType = Key;
        }
        else
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown key_type '%s'. Valid: Bool, Int, Float, String, Vector, Object, Enum, Class"), *KeyType)));

        BB->Keys.Add(NewEntry);
        BB->MarkPackageDirty();
        BB->PropagateKeyChangesToDerivedBlackboardAssets();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("key_name"),       KeyName);
        Data->SetStringField(TEXT("key_type"),       TypeName(NewEntry.KeyType));
        if (Enum) Data->SetStringField(TEXT("enum"), Enum->GetPathName());
        if (Base) Data->SetStringField(TEXT("base_class"), Base->GetPathName());
        Data->SetStringField(TEXT("blackboard_path"), BBPath);
        return SuccessWithData(Data);
    }));

    // create_eqs
    Router->Register(TEXT("create_eqs"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), GetStr(Params, TEXT("name")));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), GetStr(Params, TEXT("path"), TEXT("/Game/AI")));
        if (AssetName.IsEmpty()) throw std::runtime_error("name is required");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateEQS", "MCP Create EQS Query"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UEnvQuery::StaticClass(), AssetName, AssetPath);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        Data->SetStringField(TEXT("class"),      NewAsset->GetClass()->GetName());
        return SuccessWithData(Data);
    }));

    // get_ai_info
    Router->Register(TEXT("get_ai_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);

        const FString ActorLabel = GetStr(Params, TEXT("label"), TEXT(""));

        TArray<TSharedPtr<FJsonValue>> AIArr;

        for (TActorIterator<AAIController> It(World); It; ++It)
        {
            AAIController* AIC = *It;
            if (!AIC) continue;

            // Filter by actor label if specified
            if (!ActorLabel.IsEmpty())
            {
                APawn* Pawn = AIC->GetPawn();
                if (!Pawn || Pawn->GetActorLabel() != ActorLabel) continue;
            }

            TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("controller_label"), AIC->GetActorLabel());
            Entry->SetStringField(TEXT("controller_class"), AIC->GetClass()->GetName());
            Entry->SetStringField(TEXT("controller_path"),  AIC->GetPathName());

            APawn* Pawn = AIC->GetPawn();
            if (Pawn)
            {
                Entry->SetStringField(TEXT("possessed_pawn"),       Pawn->GetActorLabel());
                Entry->SetStringField(TEXT("possessed_pawn_class"), Pawn->GetClass()->GetName());
            }

            // Behavior tree info
            UBehaviorTreeComponent* BTC = Cast<UBehaviorTreeComponent>(
                AIC->GetComponentByClass(UBehaviorTreeComponent::StaticClass()));
            if (BTC)
            {
                Entry->SetBoolField(TEXT("is_running_behavior_tree"), BTC->IsRunning());
                UBehaviorTree* BT = BTC->GetCurrentTree();
                if (BT) Entry->SetStringField(TEXT("behavior_tree"), BT->GetPathName());
            }

            // Blackboard
            UBlackboardComponent* BBC = AIC->GetBlackboardComponent();
            if (BBC && BBC->GetBlackboardAsset())
            {
                Entry->SetStringField(TEXT("blackboard"), BBC->GetBlackboardAsset()->GetPathName());
            }

            AIArr.Add(MakeShared<FJsonValueObject>(Entry));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("ai_controllers"), AIArr);
        Data->SetNumberField(TEXT("count"),          (double)AIArr.Num());
        return SuccessWithData(MarkWorld(Data, World));
    }));
}
