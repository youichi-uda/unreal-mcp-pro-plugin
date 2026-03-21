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
#include "EnvironmentQuery/EnvQuery.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AIController.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"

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
        UObject* NewAsset = AssetTools.CreateAsset(AssetName, AssetPath, UBehaviorTree::StaticClass(), BTFactory);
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
        UObject* NewAsset = AssetTools.CreateAsset(AssetName, AssetPath, UBlackboardData::StaticClass(), BBFactory);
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
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("add_bt_node: Behavior Tree node graph editing requires the BehaviorTreeEditor module's graph editor. Use the Behavior Tree editor in the Unreal Editor to add Selector, Sequence, and Task nodes."));
        return R;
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

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetBBKey", "MCP Set Blackboard Key"));
        BB->Modify();

        // Check if key already exists
        for (const FBlackboardEntry& Entry : BB->Keys)
        {
            if (Entry.EntryName.ToString() == KeyName)
            {
                TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
                Data->SetStringField(TEXT("key_name"), KeyName);
                Data->SetBoolField(TEXT("already_existed"), true);
                return SuccessWithData(Data);
            }
        }

        // Add new key
        FBlackboardEntry NewEntry;
        NewEntry.EntryName = FName(*KeyName);

        if (KeyType == TEXT("Bool"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Bool>(BB);
        else if (KeyType == TEXT("Int"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Int>(BB);
        else if (KeyType == TEXT("Float"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Float>(BB);
        else if (KeyType == TEXT("Vector"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Vector>(BB);
        else if (KeyType == TEXT("Object"))
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Object>(BB);
        else
            NewEntry.KeyType = NewObject<UBlackboardKeyType_Float>(BB); // default

        BB->Keys.Add(NewEntry);
        BB->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("key_name"),       KeyName);
        Data->SetStringField(TEXT("key_type"),       KeyType);
        Data->SetStringField(TEXT("blackboard_path"), BBPath);
        return SuccessWithData(Data);
    }));

    // create_eqs
    Router->Register(TEXT("create_eqs"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("create_eqs: Environment Query System assets require UEnvQueryFactory from the AIModule editor tools. Use the Content Browser: Artificial Intelligence > EQS Query, or Python automation."));
        return R;
    }));

    // get_ai_info
    Router->Register(TEXT("get_ai_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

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
        return SuccessWithData(Data);
    }));
}
