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
#include "Misc/PackageName.h"
#include "UObject/Package.h"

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

        // Never let a "Save changes?" dialog block the editor
        TArray<UPackage*> Dirty;
        FEditorFileUtils::GetDirtyWorldPackages(Dirty);
        if (Dirty.Num() > 0)
        {
            if (GetBool(Params, TEXT("save_current"), false))
            {
                if (!FEditorFileUtils::SaveDirtyPackages(false, true, false))
                    throw std::runtime_error("Saving the current level failed");
            }
            else if (GetBool(Params, TEXT("discard_unsaved"), false))
            {
                for (UPackage* P : Dirty) if (P) P->SetDirtyFlag(false);
            }
            else
            {
                throw std::runtime_error("The current level has unsaved changes. Call save_level first, or pass save_current=true or discard_unsaved=true.");
            }
        }
        FString PackageName = MapPath;
        if (PackageName.EndsWith(TEXT(".umap"))) PackageName.LeftChopInline(5);
        int32 Dot;
        if (PackageName.FindChar(TEXT('.'), Dot)) PackageName.LeftInline(Dot);
        if (!FPackageName::IsValidLongPackageName(PackageName) || !FPackageName::DoesPackageExist(PackageName))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Map not found: %s"), *MapPath)));
        const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
        const bool bSuccess = FEditorFileUtils::LoadMap(Filename, /*bLoadAsTemplate=*/false, /*bShowProgress=*/false);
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
        FString Path = GetStr(Params, TEXT("path"), TEXT(""));
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        const FString CurrentPackage = World->GetOutermost()->GetName();
        const bool bUntitled = FPackageName::IsTempPackage(CurrentPackage) || CurrentPackage.StartsWith(TEXT("/Temp/"));
        if (Path.IsEmpty() && bUntitled)
            throw std::runtime_error("This level has never been saved: pass path, e.g. /Game/Maps/MyLevel (no Save As dialog is opened)");

        bool bSuccess = true;
        if (!Path.IsEmpty())
        {
            if (Path.EndsWith(TEXT(".umap"))) Path.LeftChopInline(5);
            if (!FPackageName::IsValidLongPackageName(Path))
                throw std::runtime_error("path must be a long package name such as /Game/Maps/MyLevel");
            const FString Filename = FPackageName::LongPackageNameToFilename(Path, FPackageName::GetMapPackageExtension());
            bSuccess = FEditorFileUtils::SaveMap(World, Filename);
        }
        else
        {
            bSuccess = FEditorFileUtils::SaveCurrentLevel();
        }
        if (bSuccess && bSaveAll)
            bSuccess = FEditorFileUtils::SaveDirtyPackages(/*bPromptUserToSave=*/false, /*bSaveMapPackages=*/true, /*bSaveContentPackages=*/true);

        if (!bSuccess) throw std::runtime_error("Save level failed");
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("level"), GetEditorWorld()->GetOutermost()->GetName());
        Data->SetBoolField(TEXT("saved_all"), bSaveAll);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // new_level
    // -------------------------------------------------------------------------
    Router->Register(TEXT("new_level"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        FString Template = GetStr(Params, TEXT("template_path"), GetStr(Params, TEXT("template"), TEXT("Default")));
        const FString SavePath = GetStr(Params, TEXT("path"), TEXT(""));
        const bool bDiscard = GetBool(Params, TEXT("discard_unsaved"), false);
        const bool bSaveCurrent = GetBool(Params, TEXT("save_current"), false);

        // Never let a "Save changes?" dialog block the editor: decide up front.
        TArray<UPackage*> Dirty;
        FEditorFileUtils::GetDirtyWorldPackages(Dirty);
        if (Dirty.Num() > 0)
        {
            if (bSaveCurrent)
            {
                if (!FEditorFileUtils::SaveDirtyPackages(false, true, false))
                    throw std::runtime_error("Saving the current level failed (an untitled level needs save_level with a path first)");
            }
            else if (bDiscard)
            {
                for (UPackage* P : Dirty) if (P) P->SetDirtyFlag(false);
            }
            else
            {
                throw std::runtime_error("The current level has unsaved changes. Call save_level first, or pass save_current=true or discard_unsaved=true.");
            }
        }

        static const TMap<FString, FString> Templates = {
            { TEXT("default"),   TEXT("/Engine/Maps/Templates/Template_Default") },
            { TEXT("basic"),     TEXT("/Engine/Maps/Templates/Template_Default") },
            { TEXT("openworld"), TEXT("/Engine/Maps/Templates/OpenWorld") },
            { TEXT("timeofday"), TEXT("/Engine/Maps/Templates/TimeOfDay_Default") },
        };
        const FString Key = Template.ToLower().Replace(TEXT(" "), TEXT(""));
        bool bSuccess = false;
        if (Key == TEXT("empty") || Key.IsEmpty())
        {
            bSuccess = GEditor->NewMap(false) != nullptr;
        }
        else
        {
            const FString* Known = Templates.Find(Key);
            const FString PackageName = Known ? *Known : Template;
            if (!FPackageName::IsValidLongPackageName(PackageName) || !FPackageName::DoesPackageExist(PackageName))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown level template '%s' (use Default, Empty, OpenWorld, TimeOfDay or a map package path)"), *Template)));
            const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
            bSuccess = FEditorFileUtils::LoadMap(Filename, /*bLoadAsTemplate=*/true, /*bShowProgress=*/false);
        }
        if (!bSuccess) throw std::runtime_error("new_level failed");

        UWorld* World = GetEditorWorld();
        if (!SavePath.IsEmpty())
        {
            FString P = SavePath;
            if (P.EndsWith(TEXT(".umap"))) P.LeftChopInline(5);
            if (!FPackageName::IsValidLongPackageName(P)) throw std::runtime_error("path must be like /Game/Maps/MyLevel");
            if (!FEditorFileUtils::SaveMap(World, FPackageName::LongPackageNameToFilename(P, FPackageName::GetMapPackageExtension())))
                throw std::runtime_error("Level created but saving it to path failed");
            World = GetEditorWorld();
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("map_name"), World->GetMapName());
        Data->SetStringField(TEXT("package"),  World->GetOutermost()->GetName());
        Data->SetStringField(TEXT("template"), Template);
        Data->SetBoolField  (TEXT("world_partition"), World->GetWorldPartition() != nullptr);
        int32 Actors = 0;
        for (TActorIterator<AActor> It(World); It; ++It) ++Actors;
        Data->SetNumberField(TEXT("actor_count"), (double)Actors);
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
