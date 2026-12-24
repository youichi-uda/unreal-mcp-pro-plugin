#include "Commands/MCPLevelCommands.h"
#include "Editor.h"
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
#include "CoreGlobals.h"

namespace MCPLevel
{
    /** Here, just before the file is written: the server's look cannot see what another call does meanwhile. */
    static void RequireFreePath(const FString& PackageName, bool bOverwrite)
    {
        if (!bOverwrite && FPackageName::DoesPackageExist(PackageName))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s already exists and would be replaced on disk. Pass another path, or overwrite=true. Nothing was done"), *PackageName)));
    }

    static FString DirtyNames(const TArray<UPackage*>& Packages)
    {
        TArray<FString> Names;
        for (const UPackage* P : Packages) if (P && P->IsDirty()) Names.AddUnique(P->GetName());
        const int32 Total = Names.Num();
        if (Total > 10) { Names.SetNum(10); Names.Add(FString::Printf(TEXT("and %d more"), Total - 10)); }
        return FString::Join(Names, TEXT(", "));
    }

    /**
     * Before another level is opened: save the changes, or drop them, or refuse. The engine's save functions
     * return true if a file could not be written, so look at what is still unsaved.
     * Returns the packages whose changes are dropped; give them to KeepChanges() if no level is opened after all.
     */
    static TArray<TWeakObjectPtr<UPackage>> LeaveLevel(bool bSave, bool bDiscard)
    {
        TArray<TWeakObjectPtr<UPackage>> Dropped;
        TArray<UPackage*> Dirty;
        FEditorFileUtils::GetDirtyWorldPackages(Dirty);
        if (!Dirty.Num()) return Dropped;
        if (bSave)
        {
            // No dialogs: nobody may be there to close them
            TGuardValue<bool> Unattended(GIsRunningUnattendedScript, true);
            FEditorFileUtils::SaveDirtyPackages(false, true, false);
            Dirty.Reset();
            FEditorFileUtils::GetDirtyWorldPackages(Dirty);
            if (Dirty.Num())
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Not saved (read-only file, or a level that was never saved and needs save_level with a path): %s. The current level stays open"), *DirtyNames(Dirty))));
        }
        else if (bDiscard)
        {
            for (UPackage* P : Dirty) if (P) { P->SetDirtyFlag(false); Dropped.Add(P); }
        }
        else
        {
            throw std::runtime_error("The current level has unsaved changes. Call save_level first, or pass save_current=true or discard_unsaved=true.");
        }
        return Dropped;
    }

    static void KeepChanges(const TArray<TWeakObjectPtr<UPackage>>& Dropped)
    {
        for (const TWeakObjectPtr<UPackage>& P : Dropped) if (P.IsValid()) P->SetDirtyFlag(true);
    }
}

void FMCPLevelCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_level_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_level_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);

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
        return SuccessWithData(MarkWorld(Data, World));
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

        FString PackageName = MapPath;
        if (PackageName.EndsWith(TEXT(".umap"))) PackageName.LeftChopInline(5);
        int32 Dot;
        if (PackageName.FindChar(TEXT('.'), Dot)) PackageName.LeftInline(Dot);
        if (!FPackageName::IsValidLongPackageName(PackageName) || !FPackageName::DoesPackageExist(PackageName))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Map not found: %s"), *MapPath)));
        const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
        // After the checks: a wrong path must not cost the "unsaved" marks of the open level
        const auto Dropped = MCPLevel::LeaveLevel(GetBool(Params, TEXT("save_current"), false), GetBool(Params, TEXT("discard_unsaved"), false));
        const bool bSuccess = FEditorFileUtils::LoadMap(Filename, /*bLoadAsTemplate=*/false, /*bShowProgress=*/false);
        if (!bSuccess) MCPLevel::KeepChanges(Dropped);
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

        // The engine's save functions return true if a file could not be written, and skip what is not marked as changed:
        // count before and look again after. No dialogs: nobody may be there to close them.
        auto ToSave = [&]() -> TArray<UPackage*>
        {
            ULevel* Level = World->GetCurrentLevel();
            TArray<UPackage*> Packages = Level->GetLoadedExternalObjectPackages();
            Packages.Add(Level->GetPackage());
            if (bSaveAll)
            {
                TArray<UPackage*> More;
                FEditorFileUtils::GetDirtyWorldPackages(More);   Packages.Append(More);
                More.Reset();
                FEditorFileUtils::GetDirtyContentPackages(More); Packages.Append(More);
            }
            TArray<UPackage*> Dirty;
            for (UPackage* P : Packages) if (P && P->IsDirty()) Dirty.AddUnique(P);
            return Dirty;
        };
        const int32 Changed = ToSave().Num();
        TGuardValue<bool> Unattended(GIsRunningUnattendedScript, true);

        bool bSuccess = true;
        if (!Path.IsEmpty())
        {
            if (Path.EndsWith(TEXT(".umap"))) Path.LeftChopInline(5);
            if (!FPackageName::IsValidLongPackageName(Path))
                throw std::runtime_error("path must be a long package name such as /Game/Maps/MyLevel");
            // Saving the open level under its own name is an ordinary save
            if (!World->GetOutermost()->GetName().Equals(Path, ESearchCase::IgnoreCase)) MCPLevel::RequireFreePath(Path, GetBool(Params, TEXT("overwrite"), false));
            const FString Filename = FPackageName::LongPackageNameToFilename(Path, FPackageName::GetMapPackageExtension());
            bSuccess = FEditorFileUtils::SaveMap(World, Filename);
        }
        else
        {
            bSuccess = FEditorFileUtils::SaveCurrentLevel();
        }
        if (bSuccess && bSaveAll)
            bSuccess = FEditorFileUtils::SaveDirtyPackages(/*bPromptUserToSave=*/false, /*bSaveMapPackages=*/true, /*bSaveContentPackages=*/true);

        World = GetEditorWorld();
        const TArray<UPackage*> Left = ToSave();
        if (Left.Num())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Not saved (is the file read-only or not checked out?): %s"), *MCPLevel::DirtyNames(Left))));
        if (!bSuccess) throw std::runtime_error("Save level failed");
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("level"), GetEditorWorld()->GetOutermost()->GetName());
        Data->SetBoolField(TEXT("saved_all"), bSaveAll);
        Data->SetNumberField(TEXT("changed_packages_saved"), (double)Changed);
        if (Changed == 0 && Path.IsEmpty())
            Data->SetStringField(TEXT("note"), TEXT("Nothing was marked as changed, so no file was written"));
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

        FString SavePackage = SavePath;
        if (SavePackage.EndsWith(TEXT(".umap"))) SavePackage.LeftChopInline(5);
        if (!SavePackage.IsEmpty() && !FPackageName::IsValidLongPackageName(SavePackage))
            throw std::runtime_error("path must be like /Game/Maps/MyLevel");
        if (!SavePackage.IsEmpty()) MCPLevel::RequireFreePath(SavePackage, GetBool(Params, TEXT("overwrite"), false));

        static const TMap<FString, FString> Templates = {
            { TEXT("default"),   TEXT("/Engine/Maps/Templates/Template_Default") },
            { TEXT("basic"),     TEXT("/Engine/Maps/Templates/Template_Default") },
            { TEXT("openworld"), TEXT("/Engine/Maps/Templates/OpenWorld") },
            { TEXT("timeofday"), TEXT("/Engine/Maps/Templates/TimeOfDay_Default") },
        };
        const FString Key = Template.ToLower().Replace(TEXT(" "), TEXT(""));
        bool bSuccess = false;
        TArray<TWeakObjectPtr<UPackage>> Dropped;
        if (Key == TEXT("empty") || Key.IsEmpty())
        {
            Dropped = MCPLevel::LeaveLevel(bSaveCurrent, bDiscard);
            bSuccess = GEditor->NewMap(false) != nullptr;
        }
        else
        {
            const FString* Known = Templates.Find(Key);
            const FString PackageName = Known ? *Known : Template;
            if (!FPackageName::IsValidLongPackageName(PackageName) || !FPackageName::DoesPackageExist(PackageName))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown level template '%s' (use Default, Empty, OpenWorld, TimeOfDay or a map package path)"), *Template)));
            const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
            Dropped = MCPLevel::LeaveLevel(bSaveCurrent, bDiscard);
            bSuccess = FEditorFileUtils::LoadMap(Filename, /*bLoadAsTemplate=*/true, /*bShowProgress=*/false);
        }
        if (!bSuccess) MCPLevel::KeepChanges(Dropped);
        if (!bSuccess) throw std::runtime_error("new_level failed");

        UWorld* World = GetEditorWorld();
        if (!SavePath.IsEmpty())
        {
            TGuardValue<bool> Unattended(GIsRunningUnattendedScript, true);
            if (!FEditorFileUtils::SaveMap(World, FPackageName::LongPackageNameToFilename(SavePackage, FPackageName::GetMapPackageExtension())))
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
        UWorld* World = GetReadWorld(Params);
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
        return SuccessWithData(MarkWorld(Data, World));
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
