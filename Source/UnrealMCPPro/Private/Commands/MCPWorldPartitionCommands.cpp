#include "Commands/MCPWorldPartitionCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/Level.h"
#include "ScopedTransaction.h"
#include "WorldPartition/WorldPartition.h"
#include "WorldPartition/DataLayer/DataLayerManager.h"
#include "WorldPartition/DataLayer/DataLayerInstance.h"
#include "WorldPartition/DataLayer/DataLayerInstanceWithAsset.h"
#include "WorldPartition/DataLayer/DataLayerAsset.h"
#include "WorldPartition/DataLayer/WorldDataLayers.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Factories/Factory.h"
#include "AssetToolsModule.h"
#include "EngineUtils.h"
#include <stdexcept>

void FMCPWorldPartitionCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // get_world_partition_info
    Router->Register(TEXT("get_world_partition_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        UWorldPartition* WP = World->GetWorldPartition();
        if (!WP)
        {
            Data->SetBoolField  (TEXT("world_partition_enabled"), false);
            Data->SetStringField(TEXT("note"), TEXT("World Partition is not enabled for this level. Enable it in World Settings > World > Enable World Partition."));
            return SuccessWithData(Data);
        }

        Data->SetBoolField(TEXT("world_partition_enabled"), true);

        // Load state
        Data->SetBoolField(TEXT("is_initialized"), WP->IsInitialized());

        // Note: GetRuntimeGrid/GetDefaultEditorHash APIs removed in UE 5.7
        // Use the World Partition Editor UI for grid/cell configuration.

        // Data Layers
        TArray<TSharedPtr<FJsonValue>> LayerArr;
        AWorldDataLayers* DataLayers = nullptr;
        for (TActorIterator<AWorldDataLayers> It(World); It; ++It)
        {
            DataLayers = *It;
            break;
        }
        if (DataLayers)
        {
            DataLayers->ForEachDataLayerInstance([&](UDataLayerInstance* Layer) -> bool
            {
                if (!Layer) return true;
                TSharedPtr<FJsonObject> L = MakeShared<FJsonObject>();
                L->SetStringField(TEXT("name"),       Layer->GetDataLayerShortName());
                L->SetStringField(TEXT("full_name"),  Layer->GetDataLayerFullName());
                L->SetBoolField  (TEXT("is_visible"), Layer->IsEffectiveVisible());
                L->SetBoolField  (TEXT("is_loaded"),  Layer->IsEffectiveLoadedInEditor());

                if (const UDataLayerAsset* Asset = Layer->GetAsset())
                    L->SetStringField(TEXT("asset_path"), Asset->GetPathName());

                LayerArr.Add(MakeShared<FJsonValueObject>(L));
                return true; // continue
            });
        }
        Data->SetArrayField (TEXT("data_layers"),      LayerArr);
        Data->SetNumberField(TEXT("data_layer_count"), (double)LayerArr.Num());

        // Level streaming info
        Data->SetStringField(TEXT("world_path"), World->GetPathName());
        Data->SetStringField(TEXT("level_name"), World->GetCurrentLevel()
            ? World->GetCurrentLevel()->GetPathName() : TEXT("None"));

        return SuccessWithData(Data);
    }));

    // add_data_layer
    Router->Register(TEXT("add_data_layer"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString LayerName = GetStr(Params, TEXT("layer_name"), TEXT(""));
        if (LayerName.IsEmpty()) throw std::runtime_error("layer_name is required");

        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        UWorldPartition* WP = World->GetWorldPartition();
        if (!WP)
            throw std::runtime_error("World Partition is not enabled. Enable it in World Settings before adding data layers.");

        AWorldDataLayers* DataLayers = nullptr;
        for (TActorIterator<AWorldDataLayers> It(World); It; ++It) { DataLayers = *It; break; }
        if (!DataLayers)
            throw std::runtime_error("WorldDataLayers actor not found in the level.");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddDataLayer", "MCP Add Data Layer"));
        DataLayers->Modify();

        // Create data layer asset first
        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/WorldPartition/DataLayers"));

        UFactory* DLFactory = nullptr;
        for (UFactory* Factory : AssetTools.GetNewAssetFactories())
        {
            if (Factory && Factory->GetSupportedClass() == UDataLayerAsset::StaticClass())
            {
                DLFactory = Factory;
                break;
            }
        }

        UObject* NewAsset = AssetTools.CreateAsset(LayerName, AssetPath, UDataLayerAsset::StaticClass(), DLFactory);

        if (!NewAsset)
        {
            TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
            R->SetBoolField(TEXT("success"), false);
            R->SetStringField(TEXT("error"), TEXT("Failed to create DataLayerAsset. Try creating it manually in the Content Browser under the DataLayers folder."));
            return R;
        }

        UDataLayerAsset* DLAsset = Cast<UDataLayerAsset>(NewAsset);
        UDataLayerInstance* DLInstance = DataLayers->CreateDataLayer<UDataLayerInstanceWithAsset>(DLAsset);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("layer_name"),  LayerName);
        Data->SetStringField(TEXT("asset_path"),  NewAsset->GetPathName());
        Data->SetBoolField  (TEXT("created"),     DLInstance != nullptr);
        return SuccessWithData(Data);
    }));

    // set_actor_data_layer
    Router->Register(TEXT("set_actor_data_layer"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString ActorLabel = GetStr(Params, TEXT("label"),      TEXT(""));
        const FString LayerName  = GetStr(Params, TEXT("layer_name"), TEXT(""));

        if (ActorLabel.IsEmpty()) throw std::runtime_error("label is required");
        if (LayerName.IsEmpty())  throw std::runtime_error("layer_name is required");

        AActor* Actor = RequireActor(ActorLabel);
        UWorld* World = Actor->GetWorld();

        AWorldDataLayers* DataLayers = nullptr;
        for (TActorIterator<AWorldDataLayers> It(World); It; ++It) { DataLayers = *It; break; }
        if (!DataLayers)
            throw std::runtime_error("WorldDataLayers not found. Ensure World Partition is enabled.");

        UDataLayerInstance* TargetLayer = nullptr;
        DataLayers->ForEachDataLayerInstance([&](UDataLayerInstance* Layer) -> bool
        {
            if (Layer && Layer->GetDataLayerShortName() == LayerName)
            {
                TargetLayer = Layer;
                return false; // stop
            }
            return true; // continue
        });

        if (!TargetLayer)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Data layer not found: %s"), *LayerName)));

        // Data layer assignment requires the DataLayerEditor module which uses
        // the WorldPartition selection tooling. We return a helpful message.
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("set_actor_data_layer: Use the World Partition Data Layers panel (Window > World Partition > Data Layers) to assign actors to data layers, or use Python: unreal.DataLayerEditorSubsystem.add_actor_to_data_layer()."));
        return R;
    }));

    // load_region
    Router->Register(TEXT("load_region"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        UWorldPartition* WP = World->GetWorldPartition();
        if (!WP)
            throw std::runtime_error("World Partition is not enabled for this level.");

        const float X    = GetFloat(Params, TEXT("x"),    0.f);
        const float Y    = GetFloat(Params, TEXT("y"),    0.f);
        const float Z    = GetFloat(Params, TEXT("z"),    0.f);
        const float Size = GetFloat(Params, TEXT("size"), 5000.f);

        // LoadEditorCells API removed/changed in UE 5.7.
        // Use the World Partition panel or Python: unreal.WorldPartitionEditorSubsystem.load_editor_cells_at_position()

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetNumberField(TEXT("x"),    X);
        Data->SetNumberField(TEXT("y"),    Y);
        Data->SetNumberField(TEXT("z"),    Z);
        Data->SetNumberField(TEXT("size"), Size);
        Data->SetStringField(TEXT("result"), TEXT("load_region: LoadEditorCells API changed in UE 5.7. Use the World Partition Editor panel (Window > World Partition) to load editor cells, or Python: unreal.WorldPartitionEditorSubsystem.load_editor_cells_at_position()."));
        return SuccessWithData(Data);
    }));
}
