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
#include "PCGGraph.h"
#include "PCGNode.h"
#include "PCGPin.h"
#include "PCGSettings.h"
#include "PCGCommon.h"
#include "MCPPropertyUtils.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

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

namespace MCPPCGNodeHelpers
{
    static FString GetJsonString(const TSharedPtr<FJsonObject>& Params)
    {
        FString Json;
        if (Params.IsValid()) Params->TryGetStringField(TEXT("settings_json"), Json);
        return Json;
    }

    static UPCGGraph* LoadGraph(const FString& Path)
    {
        if (Path.IsEmpty()) throw std::runtime_error("graph_path is required.");
        UPCGGraph* Graph = LoadObject<UPCGGraph>(nullptr, *Path);
        if (!Graph) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to load PCG graph: %s"), *Path)));
        return Graph;
    }

    static FString NodeName(const UPCGNode* Node)
    {
        if (Node->HasAuthoredTitle()) return Node->GetAuthoredTitleName().ToString();
        return Node->GetNodeTitle(EPCGNodeTitleType::ListView).ToString();
    }

    static UPCGNode* FindNode(UPCGGraph* Graph, const FString& Name)
    {
        if (Name.Equals(TEXT("Input"), ESearchCase::IgnoreCase))  return Graph->GetInputNode();
        if (Name.Equals(TEXT("Output"), ESearchCase::IgnoreCase)) return Graph->GetOutputNode();
        for (UPCGNode* Node : Graph->GetNodes())
            if (Node && Node->GetName() == Name) return Node;

        // Titles are not unique: two spawners have the same one
        TArray<UPCGNode*> Titled;
        for (UPCGNode* Node : Graph->GetNodes())
            if (Node && (NodeName(Node).Equals(Name, ESearchCase::IgnoreCase)
                || Node->GetNodeTitle(EPCGNodeTitleType::FullTitle).ToString().Equals(Name, ESearchCase::IgnoreCase)))
                Titled.Add(Node);
        if (Titled.Num() > 1)
        {
            TArray<FString> Names;
            for (UPCGNode* Node : Titled) Names.Add(Node->GetName());
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%d PCG nodes are titled '%s'. Use one object_name instead: %s"),
                Titled.Num(), *Name, *FString::Join(Names, TEXT(", ")))));
        }
        return Titled.Num() ? Titled[0] : nullptr;
    }

    static UPCGNode* RequireNode(UPCGGraph* Graph, const FString& Name)
    {
        UPCGNode* Node = FindNode(Graph, Name);
        if (!Node) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("PCG node '%s' not found (see get_pcg_info / add_pcg_node results)"), *Name)));
        return Node;
    }

    static UClass* ResolveSettingsClass(const FString& InName)
    {
        FString Name = InName.Replace(TEXT(" "), TEXT(""));
        TArray<FString> Candidates = { Name, TEXT("PCG") + Name, Name + TEXT("Settings"), TEXT("PCG") + Name + TEXT("Settings"), TEXT("U") + Name };
        for (const FString& C : Candidates)
        {
            UClass* Cls = C.StartsWith(TEXT("/")) ? LoadObject<UClass>(nullptr, *C) : FindFirstObject<UClass>(*C, EFindFirstObjectOptions::NativeFirst);
            if (Cls && Cls->IsChildOf(UPCGSettings::StaticClass()) && !Cls->HasAnyClassFlags(CLASS_Abstract))
                return Cls;
        }
        return nullptr;
    }

    static FName FirstPinLabel(const TArray<TObjectPtr<UPCGPin>>& Pins)
    {
        return Pins.Num() > 0 && Pins[0] ? Pins[0]->Properties.Label : NAME_None;
    }

    static TSharedPtr<FJsonObject> ParseSettings(const TSharedPtr<FJsonObject>& Params)
    {
        const FString Json = GetJsonString(Params);
        if (Json.IsEmpty()) return nullptr;
        TSharedPtr<FJsonObject> Obj;
        TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
        if (!FJsonSerializer::Deserialize(Reader, Obj) || !Obj.IsValid())
            throw std::runtime_error("settings must be a JSON object");
        return Obj;
    }

    static TSharedPtr<FJsonObject> DescribeNode(UPCGNode* Node)
    {
        TSharedPtr<FJsonObject> N = MakeShared<FJsonObject>();
        N->SetStringField(TEXT("node_name"), NodeName(Node));
        N->SetStringField(TEXT("object_name"), Node->GetName());
        if (UPCGSettings* S = Node->GetSettings()) N->SetStringField(TEXT("settings_class"), S->GetClass()->GetName());
        TArray<TSharedPtr<FJsonValue>> In, Out;
        for (const UPCGPin* P : Node->GetInputPins())  if (P) In.Add(MakeShared<FJsonValueString>(P->Properties.Label.ToString()));
        for (const UPCGPin* P : Node->GetOutputPins()) if (P) Out.Add(MakeShared<FJsonValueString>(P->Properties.Label.ToString()));
        N->SetArrayField(TEXT("input_pins"), In);
        N->SetArrayField(TEXT("output_pins"), Out);
        return N;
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

        UClass* PCGGraphClass = MCPPCGHelper::GetPCGGraphClass();

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(PCGGraphClass, GraphName, PackagePath, nullptr);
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
        using namespace MCPPCGNodeHelpers;
        ThrowIfPIE();
        UPCGGraph* Graph = LoadGraph(GetStr(Params, TEXT("graph_path")));
        const FString NodeType = GetStr(Params, TEXT("node_type"));
        if (NodeType.IsEmpty()) throw std::runtime_error("node_type is required.");
        UClass* SettingsClass = ResolveSettingsClass(NodeType);
        if (!SettingsClass)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Unknown PCG settings class '%s' (e.g. PCGSurfaceSamplerSettings, PCGStaticMeshSpawnerSettings, PCGTransformPointsSettings)"), *NodeType)));

        const TSharedPtr<FJsonObject> SettingsJson = ParseSettings(Params);
        UPCGNode* From = HasParam(Params, TEXT("connect_from")) ? RequireNode(Graph, GetStr(Params, TEXT("connect_from"))) : nullptr;
        UPCGNode* To   = HasParam(Params, TEXT("connect_to"))   ? RequireNode(Graph, GetStr(Params, TEXT("connect_to")))   : nullptr;

        const FString Problem = MCPPropertyUtils::NewObjectProblem(SettingsClass, SettingsJson);
        if (!Problem.IsEmpty()) throw std::runtime_error(TCHAR_TO_UTF8(*(Problem + TEXT(". No node was added"))));

        FScopedTransaction Transaction(NSLOCTEXT("MCPPCG", "AddNode", "MCP Add PCG Node"));
        Graph->Modify();

        UPCGSettings* Settings = nullptr;
        UPCGNode* Node = Graph->AddNodeOfType(SettingsClass, Settings);
        if (!Node) throw std::runtime_error("UPCGGraph::AddNodeOfType failed");
        Node->SetNodePosition(GetInt(Params, TEXT("position_x"), 0), GetInt(Params, TEXT("position_y"), 0));

        TSharedPtr<FJsonObject> Data = DescribeNode(Node);
        if (SettingsJson.IsValid() && Settings)
        {
            TSharedPtr<FJsonObject> Applied = MCPPropertyUtils::ApplyJson(Settings, SettingsJson);
            if (MCPPropertyUtils::HasErrors(Applied))
                throw std::runtime_error(TCHAR_TO_UTF8(*(TEXT("Node added but settings failed: ") + MCPPropertyUtils::ErrorsToString(Applied))));
            Data->SetObjectField(TEXT("settings"), Applied->GetObjectField(TEXT("applied")));
        }

        TArray<TSharedPtr<FJsonValue>> Edges;
        auto Connect = [&](UPCGNode* A, FName APin, UPCGNode* B, FName BPin)
        {
            if (APin.IsNone()) APin = FirstPinLabel(A->GetOutputPins());
            if (BPin.IsNone()) BPin = FirstPinLabel(B->GetInputPins());
            if (APin.IsNone() || BPin.IsNone())
                throw std::runtime_error("Cannot connect: a node has no matching pins");
            Graph->AddEdge(A, APin, B, BPin);
            UPCGPin* InPin = B->GetInputPin(BPin);
            if (!InPin || !InPin->IsConnected())
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Edge %s.%s -> %s.%s was not created (check pin names)"),
                    *NodeName(A), *APin.ToString(), *NodeName(B), *BPin.ToString())));
            Edges.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("%s.%s -> %s.%s"), *NodeName(A), *APin.ToString(), *NodeName(B), *BPin.ToString())));
        };
        const FString FromPin = GetStr(Params, TEXT("from_pin"));
        const FString ToPin   = GetStr(Params, TEXT("to_pin"));
        if (From) Connect(From, FromPin.IsEmpty() ? NAME_None : FName(*FromPin), Node, ToPin.IsEmpty() ? NAME_None : FName(*ToPin));
        if (To)   Connect(Node, NAME_None, To, NAME_None);
        Data->SetArrayField(TEXT("edges"), Edges);

        Graph->MarkPackageDirty();
        Data->SetStringField(TEXT("graph"), Graph->GetPathName());
        Data->SetNumberField(TEXT("graph_node_count"), (double)Graph->GetNodes().Num());
        return SuccessWithData(Data);
    }));

    // set_pcg_settings
    Router->Register(TEXT("set_pcg_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPPCGNodeHelpers;
        ThrowIfPIE();
        UPCGGraph* Graph = LoadGraph(GetStr(Params, TEXT("graph_path")));
        const FString Name = GetStr(Params, TEXT("node_name"));
        if (Name.IsEmpty()) throw std::runtime_error("node_name is required.");
        UPCGNode* Node = RequireNode(Graph, Name);
        UPCGSettings* Settings = Node->GetSettings();
        if (!Settings) throw std::runtime_error("This node has no settings object");
        const TSharedPtr<FJsonObject> SettingsJson = ParseSettings(Params);
        if (!SettingsJson.IsValid() || SettingsJson->Values.Num() == 0)
            throw std::runtime_error("settings must contain at least one property");

        FScopedTransaction Transaction(NSLOCTEXT("MCPPCG", "SetSettings", "MCP Set PCG Settings"));
        TSharedPtr<FJsonObject> Applied = MCPPropertyUtils::ApplyJson(Settings, SettingsJson);
        if (MCPPropertyUtils::HasErrors(Applied))
            throw std::runtime_error(TCHAR_TO_UTF8(*(MCPPropertyUtils::ErrorsToString(Applied) + TEXT(". Nothing was changed"))));
        Graph->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = DescribeNode(Node);
        Data->SetStringField(TEXT("graph"), Graph->GetPathName());
        Data->SetObjectField(TEXT("settings"), Applied->GetObjectField(TEXT("applied")));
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
