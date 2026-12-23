#include "Commands/MCPWorldPartitionCommands.h"
#include "MCPPropertyUtils.h"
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
#include "DataLayer/DataLayerEditorSubsystem.h"
#include "WorldPartition/WorldPartitionEditorLoaderAdapter.h"
#include "WorldPartition/WorldPartitionActorLoaderInterface.h"
#include "WorldPartition/LoaderAdapter/LoaderAdapterShape.h"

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

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UDataLayerAsset::StaticClass(), LayerName, AssetPath, DLFactory);

        if (!NewAsset)
            throw std::runtime_error("Failed to create the DataLayerAsset (does an asset with that name already exist?)");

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
        const bool bRemove       = GetBool(Params, TEXT("remove"), false);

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
            if (Layer && (Layer->GetDataLayerShortName() == LayerName || Layer->GetDataLayerFullName() == LayerName))
            {
                TargetLayer = Layer;
                return false; // stop
            }
            return true; // continue
        });
        if (!TargetLayer)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Data layer not found: %s"), *LayerName)));

        UDataLayerEditorSubsystem* DLSub = UDataLayerEditorSubsystem::Get();
        if (!DLSub) throw std::runtime_error("DataLayerEditorSubsystem is not available");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetActorDataLayer", "MCP Set Actor Data Layer"));
        const bool bChanged = bRemove
            ? DLSub->RemoveActorFromDataLayer(Actor, TargetLayer)
            : DLSub->AddActorToDataLayer(Actor, TargetLayer);

        bool bIsMember = false;
        TArray<TSharedPtr<FJsonValue>> Layers;
        for (const UDataLayerInstance* L : Actor->GetDataLayerInstances())
        {
            if (!L) continue;
            Layers.Add(MakeShared<FJsonValueString>(L->GetDataLayerShortName()));
            if (L == TargetLayer) bIsMember = true;
        }
        if (bRemove ? bIsMember : !bIsMember)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Could not %s '%s' %s data layer '%s' (is the layer read-only or is the actor not World Partition managed?)"),
                bRemove ? TEXT("remove") : TEXT("add"), *ActorLabel, bRemove ? TEXT("from") : TEXT("to"), *LayerName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor"),  Actor->GetActorLabel());
        Data->SetStringField(TEXT("layer"),  TargetLayer->GetDataLayerShortName());
        Data->SetBoolField  (TEXT("removed"), bRemove);
        Data->SetBoolField  (TEXT("changed"), bChanged);
        Data->SetArrayField (TEXT("actor_data_layers"), Layers);
        return SuccessWithData(Data);
    }));

    // load_region
    Router->Register(TEXT("load_region"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        UWorldPartition* WP = World->GetWorldPartition();
        if (!WP)
            throw std::runtime_error("World Partition is not enabled for this level.");

        const FVector Center(GetFloat(Params, TEXT("x"), 0.f), GetFloat(Params, TEXT("y"), 0.f), GetFloat(Params, TEXT("z"), 0.f));
        const float Size = FMath::Max(1.f, GetFloat(Params, TEXT("size"), 5000.f));
        const bool bUnload = GetBool(Params, TEXT("unload"), false);
        const FBox Box = FBox::BuildAABB(Center, FVector(Size * 0.5f));

        int32 Adapters = 0;
        if (bUnload)
        {
            // Release loaded regions that intersect the box (same as unloading them in the WP editor)
            TArray<UWorldPartitionEditorLoaderAdapter*> ToRelease;
            for (UWorldPartitionEditorLoaderAdapter* Adapter : WP->GetRegisteredEditorLoaderAdapters())
            {
                if (!Adapter || !Adapter->GetLoaderAdapter()) continue;
                const TOptional<FBox> Bounds = Adapter->GetLoaderAdapter()->GetBoundingBox();
                if (Bounds.IsSet() && Bounds.GetValue().Intersect(Box))
                    ToRelease.Add(Adapter);
            }
            for (UWorldPartitionEditorLoaderAdapter* Adapter : ToRelease)
                WP->ReleaseEditorLoaderAdapter(Adapter);
            Adapters = ToRelease.Num();
        }
        else
        {
            UWorldPartitionEditorLoaderAdapter* Adapter =
                WP->CreateEditorLoaderAdapter<FLoaderAdapterShape>(World, Box, TEXT("MCP Loaded Region"));
            Adapter->GetLoaderAdapter()->SetUserCreated(true);
            Adapter->GetLoaderAdapter()->Load();
            Adapters = 1;
        }

        int32 ActorsInBox = 0;
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            if (Box.IsInsideOrOn(It->GetActorLocation())) ++ActorsInBox;
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetNumberField(TEXT("x"),    Center.X);
        Data->SetNumberField(TEXT("y"),    Center.Y);
        Data->SetNumberField(TEXT("z"),    Center.Z);
        Data->SetNumberField(TEXT("size"), Size);
        Data->SetStringField(TEXT("action"), bUnload ? TEXT("unloaded") : TEXT("loaded"));
        Data->SetNumberField(TEXT("regions_affected"), (double)Adapters);
        Data->SetNumberField(TEXT("actors_loaded_in_box"), (double)ActorsInBox);
        return SuccessWithData(Data);
    }));
}
