#include "Commands/MCPLevelCommands.h"
#include "Editor.h"
#include "FileHelpers.h"
#include "FileHelpers.h"
#include "LevelEditor.h"
#include "Engine/World.h"
#include "Engine/LevelStreaming.h"
#include "GameFramework/Actor.h"
#include "EngineUtils.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Misc/Paths.h"

void FMCPLevelCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_level_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_level_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("map_name"),       World->GetMapName());
        Data->SetStringField(TEXT("package_name"),   World->GetOutermost()->GetName());
        Data->SetStringField(TEXT("persistent_name"),World->PersistentLevel->GetName());

        // Streaming levels
        TArray<TSharedPtr<FJsonValue>> StreamingArr;
        for (ULevelStreaming* Streaming : World->GetStreamingLevels())
        {
            if (!Streaming) continue;
            TSharedPtr<FJsonObject> SL = MakeShared<FJsonObject>();
            SL->SetStringField(TEXT("package_name"), Streaming->GetWorldAssetPackageName());
            SL->SetBoolField  (TEXT("is_visible"),   Streaming->IsLevelVisible());
            SL->SetBoolField  (TEXT("is_loaded"),    Streaming->IsLevelLoaded());
            StreamingArr.Add(MakeShared<FJsonValueObject>(SL));
        }
        Data->SetArrayField (TEXT("streaming_levels"), StreamingArr);
        Data->SetNumberField(TEXT("actor_count"),      (double)World->PersistentLevel->Actors.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // load_level
    // -------------------------------------------------------------------------
    Router->Register(TEXT("load_level"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString MapPath = GetStr(Params, TEXT("map_path"), TEXT(""));
        if (MapPath.IsEmpty()) throw std::runtime_error("map_path is required");

        const bool bSuccess = FEditorFileUtils::LoadMap(MapPath, /*bLoadAsTemplate=*/false, /*bShowProgress=*/true);
        if (!bSuccess) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to load map: %s"), *MapPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("loaded_map"), MapPath);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // save_level
    // -------------------------------------------------------------------------
    Router->Register(TEXT("save_level"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const bool bSaveAll = GetBool(Params, TEXT("save_all"), false);

        bool bSuccess = false;
        if (bSaveAll)
        {
            bSuccess = FEditorFileUtils::SaveDirtyPackages(
                /*bPromptUserToSave=*/false,
                /*bSaveMapPackages=*/true,
                /*bSaveContentPackages=*/true);
        }
        else
        {
            bSuccess = FEditorFileUtils::SaveCurrentLevel();
        }

        if (!bSuccess) throw std::runtime_error("Save level failed");
        return Success();
    }));

    // -------------------------------------------------------------------------
    // new_level
    // -------------------------------------------------------------------------
    Router->Register(TEXT("new_level"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString TemplatePath = GetStr(Params, TEXT("template_path"), TEXT(""));

        bool bSuccess = false;
        if (TemplatePath.IsEmpty())
        {
            bSuccess = GEditor->Exec(GetEditorWorld(), TEXT("MAP NEW"));
        }
        else
        {
            bSuccess = FEditorFileUtils::LoadMap(TemplatePath, /*bLoadAsTemplate=*/true, /*bShowProgress=*/true);
        }

        if (!bSuccess) throw std::runtime_error("new_level failed");

        UWorld* World = GetEditorWorld();
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("map_name"), World->GetMapName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_world_outliner
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_world_outliner"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        const FString FilterClass = GetStr(Params, TEXT("filter_class"), TEXT(""));

        TArray<TSharedPtr<FJsonValue>> ActorArray;

        for (TActorIterator<AActor> It(World); It; ++It)
        {
            AActor* Actor = *It;
            if (!Actor || Actor->IsPendingKillPending()) continue;

            // Optional class filter
            if (!FilterClass.IsEmpty())
            {
                if (!Actor->GetClass()->GetName().Contains(FilterClass)) continue;
            }

            TSharedPtr<FJsonObject> A = MakeShared<FJsonObject>();
            A->SetStringField(TEXT("name"),        Actor->GetActorLabel());
            A->SetStringField(TEXT("class"),       Actor->GetClass()->GetName());
            A->SetStringField(TEXT("path"),        Actor->GetPathName());
            A->SetBoolField  (TEXT("is_selected"), Actor->IsSelected());
            A->SetBoolField  (TEXT("is_hidden"),   Actor->IsHidden());

            // Parent
            if (AActor* Parent = Actor->GetAttachParentActor())
            {
                A->SetStringField(TEXT("parent"), Parent->GetActorLabel());
            }

            // Tags
            TArray<TSharedPtr<FJsonValue>> TagArr;
            for (const FName& Tag : Actor->Tags)
            {
                TagArr.Add(MakeShared<FJsonValueString>(Tag.ToString()));
            }
            A->SetArrayField(TEXT("tags"), TagArr);

            ActorArray.Add(MakeShared<FJsonValueObject>(A));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("actors"), ActorArray);
        Data->SetNumberField(TEXT("count"),  (double)ActorArray.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // list_levels
    // -------------------------------------------------------------------------
    Router->Register(TEXT("list_levels"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        IAssetRegistry& AR = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

        TArray<FAssetData> Assets;
        AR.GetAssetsByClass(UWorld::StaticClass()->GetClassPathName(), Assets);

        TArray<TSharedPtr<FJsonValue>> LevelArr;
        for (const FAssetData& Asset : Assets)
        {
            TSharedPtr<FJsonObject> L = MakeShared<FJsonObject>();
            L->SetStringField(TEXT("name"),         Asset.AssetName.ToString());
            L->SetStringField(TEXT("package_name"), Asset.PackageName.ToString());
            L->SetStringField(TEXT("package_path"), Asset.PackagePath.ToString());
            L->SetStringField(TEXT("object_path"),  Asset.GetObjectPathString());
            LevelArr.Add(MakeShared<FJsonValueObject>(L));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("levels"), LevelArr);
        Data->SetNumberField(TEXT("count"),  (double)LevelArr.Num());
        return SuccessWithData(Data);
    }));
}
