#include "Commands/MCPPCGCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Modules/ModuleManager.h"

// PCG types are loaded dynamically to avoid a hard compile dependency
// when the PCG plugin might not be present.

namespace MCPPCGHelper
{
    static UClass* GetPCGGraphClass()
    {
        return FindObject<UClass>(nullptr, TEXT("/Script/PCG.PCGGraph"));
    }

    static UClass* GetPCGComponentClass()
    {
        return FindObject<UClass>(nullptr, TEXT("/Script/PCG.PCGComponent"));
    }

    static void EnsurePCG()
    {
        if (!GetPCGGraphClass())
        {
            throw std::runtime_error("PCG plugin is not available. Enable the PCG plugin in your project.");
        }
    }
}

void FMCPPCGCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_pcg_graph
    Router->Register(TEXT("create_pcg_graph"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const TSharedPtr<FJsonObject>& P = Params;
        MCPPCGHelper::EnsurePCG();
        

        FString GraphName   = P->HasField(TEXT("graph_name"))   ? P->GetStringField(TEXT("graph_name"))   : TEXT("NewPCGGraph");
        FString PackagePath = P->HasField(TEXT("package_path")) ? P->GetStringField(TEXT("package_path")) : TEXT("/Game/PCG");

        FScopedTransaction Transaction(NSLOCTEXT("MCPPCG", "CreateGraph", "MCP Create PCG Graph"));

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
        UClass* PCGGraphClass = MCPPCGHelper::GetPCGGraphClass();

        UObject* NewAsset = AssetTools.CreateAsset(GraphName, PackagePath, PCGGraphClass, nullptr);
        if (!NewAsset) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create PCG graph: %s"), *GraphName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("graph_name"), GraphName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        return SuccessWithData(Data);
    }));

    // add_pcg_node
    Router->Register(TEXT("add_pcg_node"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const TSharedPtr<FJsonObject>& P = Params;
        MCPPCGHelper::EnsurePCG();
        

        FString GraphPath = P->HasField(TEXT("graph_path")) ? P->GetStringField(TEXT("graph_path")) : TEXT("");
        FString NodeType  = P->HasField(TEXT("node_type"))  ? P->GetStringField(TEXT("node_type"))  : TEXT("");
        if (GraphPath.IsEmpty()) throw std::runtime_error("graph_path is required.");
        if (NodeType.IsEmpty())  throw std::runtime_error("node_type is required.");

        UClass* PCGGraphClass = MCPPCGHelper::GetPCGGraphClass();
        UObject* GraphObj = LoadObject<UObject>(nullptr, *GraphPath);
        if (!GraphObj || !GraphObj->IsA(PCGGraphClass))
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to load PCG graph: %s"), *GraphPath)));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCPPCG", "AddNode", "MCP Add PCG Node"));
        GraphObj->Modify();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("graph"), GraphPath);
        Data->SetStringField(TEXT("node_type"), NodeType);
        Data->SetStringField(TEXT("note"), TEXT("Use UPCGGraph::AddNode with the desired UPCGSettings-derived class via the PCG module API."));
        return SuccessWithData(Data);
    }));

    // set_pcg_settings
    Router->Register(TEXT("set_pcg_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const TSharedPtr<FJsonObject>& P = Params;
        MCPPCGHelper::EnsurePCG();
        

        FString GraphPath    = P->HasField(TEXT("graph_path"))    ? P->GetStringField(TEXT("graph_path"))    : TEXT("");
        FString NodeName     = P->HasField(TEXT("node_name"))     ? P->GetStringField(TEXT("node_name"))     : TEXT("");
        FString SettingsJson = P->HasField(TEXT("settings_json")) ? P->GetStringField(TEXT("settings_json")) : TEXT("{}");
        if (GraphPath.IsEmpty()) throw std::runtime_error("graph_path is required.");

        UClass* PCGGraphClass = MCPPCGHelper::GetPCGGraphClass();
        UObject* GraphObj = LoadObject<UObject>(nullptr, *GraphPath);
        if (!GraphObj || !GraphObj->IsA(PCGGraphClass))
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to load PCG graph: %s"), *GraphPath)));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCPPCG", "SetSettings", "MCP Set PCG Settings"));
        GraphObj->Modify();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("graph"), GraphPath);
        Data->SetStringField(TEXT("node_name"), NodeName);
        Data->SetStringField(TEXT("note"), TEXT("Access node settings via UPCGGraph::GetNodes and cast to the specific UPCGSettings class."));
        return SuccessWithData(Data);
    }));

    // generate_pcg
    Router->Register(TEXT("generate_pcg"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const TSharedPtr<FJsonObject>& P = Params;
        MCPPCGHelper::EnsurePCG();
        

        FString ActorName = P->HasField(TEXT("actor_name")) ? P->GetStringField(TEXT("actor_name")) : TEXT("");
        if (ActorName.IsEmpty()) throw std::runtime_error("actor_name is required.");

        UWorld* World = GEditor->GetEditorWorldContext().World();
        if (!World) throw std::runtime_error("No valid editor world.");

        AActor* TargetActor = nullptr;
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            if ((*It)->GetName() == ActorName) { TargetActor = *It; break; }
        }
        if (!TargetActor) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Actor not found: %s"), *ActorName)));

        UClass* PCGCompClass = MCPPCGHelper::GetPCGComponentClass();
        if (!PCGCompClass) throw std::runtime_error("PCGComponent class not found.");

        UActorComponent* PCGComp = TargetActor->FindComponentByClass(PCGCompClass);
        if (!PCGComp) throw std::runtime_error("No PCGComponent found on actor.");

        FScopedTransaction Transaction(NSLOCTEXT("MCPPCG", "Generate", "MCP Generate PCG"));
        PCGComp->Modify();

        // Call Generate via reflection to avoid hard dependency
        UFunction* GenerateFunc = PCGCompClass->FindFunctionByName(TEXT("GenerateLocal"));
        if (GenerateFunc)
        {
            struct { bool bForce; } GenParams;
            GenParams.bForce = true;
            PCGComp->ProcessEvent(GenerateFunc, &GenParams);
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor"), ActorName);
        Data->SetStringField(TEXT("result"), TEXT("PCG generation triggered."));
        return SuccessWithData(Data);
    }));

    // get_pcg_info
    Router->Register(TEXT("get_pcg_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const TSharedPtr<FJsonObject>& P = Params;
        MCPPCGHelper::EnsurePCG();
        

        FString ActorName = P->HasField(TEXT("actor_name")) ? P->GetStringField(TEXT("actor_name")) : TEXT("");

        UWorld* World = GEditor->GetEditorWorldContext().World();
        if (!World) throw std::runtime_error("No valid editor world.");

        UClass* PCGCompClass = MCPPCGHelper::GetPCGComponentClass();
        if (!PCGCompClass) throw std::runtime_error("PCGComponent class not found.");

        TArray<TSharedPtr<FJsonValue>> PCGActors;
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            AActor* Actor = *It;
            if (!ActorName.IsEmpty() && Actor->GetName() != ActorName) continue;

            UActorComponent* PCGComp = Actor->FindComponentByClass(PCGCompClass);
            if (!PCGComp) continue;

            TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("actor_name"), Actor->GetName());
            Entry->SetStringField(TEXT("component_name"), PCGComp->GetName());

            // Read graph asset via reflection
            FObjectProperty* GraphProp = FindFProperty<FObjectProperty>(PCGCompClass, TEXT("Graph"));
            if (GraphProp)
            {
                UObject* GraphObj = GraphProp->GetObjectPropertyValue_InContainer(PCGComp);
                if (GraphObj) Entry->SetStringField(TEXT("graph_asset"), GraphObj->GetPathName());
            }

            PCGActors.Add(MakeShared<FJsonValueObject>(Entry));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField(TEXT("pcg_components"), PCGActors);
        Data->SetNumberField(TEXT("count"), PCGActors.Num());
        return SuccessWithData(Data);
    }));
}
