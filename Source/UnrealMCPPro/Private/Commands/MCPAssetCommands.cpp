#include "Commands/MCPAssetCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "AssetToolsModule.h"
#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "ObjectTools.h"
#include "PackageTools.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "UObject/MetaData.h"
#include "Engine/ObjectLibrary.h"
#include "HAL/FileManager.h"
#include "Exporters/Exporter.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/ObjectRedirector.h"
#include <stdexcept>

// "/Game/A/M", "/Game/A/M.M" or a copied reference "/Script/Engine.Material'/Game/A/M.M'". Asking the registry
// for "/Game/A/M" as it is finds the package M, not the asset in it, as soon as that is loaded.
static FAssetData FindAsset(const FString& Given)
{
    const FString Path = FPackageName::ExportTextPathToObjectPath(Given);
    const FString Short = FPackageName::GetShortName(Path);
    const bool bPackage = !Short.Contains(TEXT("."));
    IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();
    const auto IsAsset = [](const FAssetData& AD) { return AD.IsValid() && AD.AssetClassPath != UPackage::StaticClass()->GetClassPathName(); };

    FAssetData AD = Registry.GetAssetByObjectPath(FSoftObjectPath(bPackage ? Path + TEXT(".") + Short : Path));
    if (IsAsset(AD)) return AD;
    if (bPackage)
    {
        TArray<FAssetData> Found;
        Registry.GetAssetsByPackageName(FName(*Path), Found);
        for (const FAssetData& F : Found)
            if (IsAsset(F)) return F;
    }
    return FAssetData();
}

static FAssetData RequireAsset(const FString& Given)
{
    const FAssetData AD = FindAsset(Given);
    if (AD.IsValid()) return AD;
    throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Asset not found: %s"), *Given)));
}

void FMCPAssetCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // find_assets
    // -------------------------------------------------------------------------
    Router->Register(TEXT("find_assets"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString SearchPath   = GetStr(Params, TEXT("path"),         TEXT("/Game"));
        const FString ClassFilter  = GetStr(Params, TEXT("class_filter"), TEXT(""));
        // TS sends "query" as the name filter field
        const FString NameFilter   = GetStr(Params, TEXT("query"),        GetStr(Params, TEXT("name_filter"), TEXT("")));
        const int32   MaxResults   = GetInt(Params, TEXT("max_results"),  100);

        IAssetRegistry& Registry = FAssetRegistryModule::GetRegistry();

        FARFilter Filter;
        Filter.bRecursivePaths = true;
        Filter.PackagePaths.Add(FName(*SearchPath));
        if (!ClassFilter.IsEmpty())
        {
            Filter.ClassNames.Add(FName(*ClassFilter));
        }

        TArray<FAssetData> Assets;
        Registry.GetAssets(Filter, Assets);

        TArray<TSharedPtr<FJsonValue>> AssetArr;
        for (const FAssetData& AD : Assets)
        {
            if (AssetArr.Num() >= MaxResults) break;

            // Apply name filter if provided
            if (!NameFilter.IsEmpty() &&
                !AD.AssetName.ToString().Contains(NameFilter, ESearchCase::IgnoreCase))
            {
                continue;
            }

            TSharedPtr<FJsonObject> A = MakeShared<FJsonObject>();
            A->SetStringField(TEXT("name"),         AD.AssetName.ToString());
            A->SetStringField(TEXT("path"),         AD.PackageName.ToString());
            A->SetStringField(TEXT("object_path"),  AD.GetSoftObjectPath().ToString());
            A->SetStringField(TEXT("class"),        AD.AssetClassPath.GetAssetName().ToString());
            AssetArr.Add(MakeShared<FJsonValueObject>(A));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("assets"), AssetArr);
        Data->SetNumberField(TEXT("count"),  (double)AssetArr.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_asset_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_asset_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        // TS uses "asset" as the param name
        const FString AssetPath = GetStr(Params, TEXT("asset"), GetStr(Params, TEXT("asset_path"), TEXT("")));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        const FAssetData AD = RequireAsset(AssetPath);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("name"),        AD.AssetName.ToString());
        Data->SetStringField(TEXT("package_name"),AD.PackageName.ToString());
        Data->SetStringField(TEXT("object_path"), AD.GetSoftObjectPath().ToString());
        Data->SetStringField(TEXT("class"),       AD.AssetClassPath.GetAssetName().ToString());

        // Disk size via package
        IFileManager& FM = IFileManager::Get();
        FString PackageFilename;
        if (FPackageName::TryConvertLongPackageNameToFilename(AD.PackageName.ToString(), PackageFilename, FPackageName::GetAssetPackageExtension()))
        {
            const int64 FileSize = FM.FileSize(*PackageFilename);
            if (FileSize >= 0)
                Data->SetNumberField(TEXT("disk_size_bytes"), (double)FileSize);
        }

        // Load the asset to get more info
        UObject* LoadedAsset = AD.GetAsset();
        if (LoadedAsset)
        {
            Data->SetStringField(TEXT("full_class"), LoadedAsset->GetClass()->GetPathName());
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // import_asset
    // -------------------------------------------------------------------------
    Router->Register(TEXT("import_asset"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("import_asset"));

        const FString FilePath    = GetStr(Params, TEXT("file_path"),   TEXT(""));
        const FString Destination = GetStr(Params, TEXT("destination"), TEXT(""));
        // TS sends "name", spec says "asset_name"
        const FString AssetName   = GetStr(Params, TEXT("name"),        GetStr(Params, TEXT("asset_name"), TEXT("")));

        if (FilePath.IsEmpty())    throw std::runtime_error("file_path is required");
        if (Destination.IsEmpty()) throw std::runtime_error("destination is required");

        if (!FPaths::FileExists(FilePath))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("File not found: %s"), *FilePath)));

        FAssetToolsModule& AssetToolsModule = FModuleManager::GetModuleChecked<FAssetToolsModule>("AssetTools");
        IAssetTools& AssetTools = AssetToolsModule.Get();

        UAssetImportTask* Task = NewObject<UAssetImportTask>();
        Task->AddToRoot();
        Task->Filename        = FilePath;
        Task->DestinationPath = Destination;
        if (!AssetName.IsEmpty())
            Task->DestinationName = AssetName;
        Task->bSave           = true;
        Task->bAutomated      = true;
        Task->bReplaceExisting = false;

        TArray<UAssetImportTask*> Tasks = { Task };
        AssetTools.ImportAssetTasks(Tasks);

        TArray<UObject*> ImportedObjects = Task->GetObjects();
        Task->RemoveFromRoot();

        if (ImportedObjects.Num() == 0)
            throw std::runtime_error("Import returned no objects — check file type/path");

        TArray<TSharedPtr<FJsonValue>> ImportedArr;
        for (UObject* Obj : ImportedObjects)
        {
            TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
            O->SetStringField(TEXT("name"),  Obj->GetName());
            O->SetStringField(TEXT("path"),  Obj->GetPathName());
            O->SetStringField(TEXT("class"), Obj->GetClass()->GetName());
            ImportedArr.Add(MakeShared<FJsonValueObject>(O));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("imported"), ImportedArr);
        Data->SetNumberField(TEXT("count"),    (double)ImportedArr.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // export_asset
    // -------------------------------------------------------------------------
    Router->Register(TEXT("export_asset"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        // TS uses "asset" field
        const FString AssetPath  = GetStr(Params, TEXT("asset"),       GetStr(Params, TEXT("asset_path"), TEXT("")));
        const FString OutputPath = GetStr(Params, TEXT("output_path"), TEXT(""));

        if (AssetPath.IsEmpty())  throw std::runtime_error("asset is required");
        if (OutputPath.IsEmpty()) throw std::runtime_error("output_path is required");

        // Load the asset
        UObject* Asset = RequireAsset(AssetPath).GetAsset();
        if (!Asset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Could not load asset: %s"), *AssetPath)));

        // Ensure output directory exists
        const FString OutDir = FPaths::GetPath(OutputPath);
        if (!OutDir.IsEmpty())
            IFileManager::Get().MakeDirectory(*OutDir, true);

        const int32 ExportResult = UExporter::ExportToFile(Asset, nullptr, *OutputPath, false, false);
        if (ExportResult == 0)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Export failed for: %s"), *AssetPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset"),       AssetPath);
        Data->SetStringField(TEXT("output_path"), OutputPath);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // delete_asset
    // -------------------------------------------------------------------------
    Router->Register(TEXT("delete_asset"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("delete_asset"));

        // TS uses "asset" field
        const FString AssetPath = GetStr(Params, TEXT("asset"), GetStr(Params, TEXT("asset_path"), TEXT("")));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        const FAssetData AD = RequireAsset(AssetPath);

        TArray<FName> Users;
        FAssetRegistryModule::GetRegistry().GetReferencers(AD.PackageName, Users);

        TArray<FAssetData> ToDelete = { AD };
        // no dialog may open: nobody is there to close it
        TGuardValue<bool> Unattended(GIsRunningUnattendedScript, true);
        const int32 Deleted = ObjectTools::DeleteAssets(ToDelete, /*bShowConfirmation=*/false);
        if (Deleted == 0)
        {
            Users.Remove(AD.PackageName);
            FString Why = TEXT("It is open or in use, or cannot be written; get_output_log may tell more");
            if (Users.Num() > 0)
                Why = TEXT("It is used by ") + FString::JoinBy(Users, TEXT(", "), [](const FName& N) { return N.ToString(); });
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s was not deleted. %s"), *AssetPath, *Why)));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("deleted"), AssetPath);
        Data->SetNumberField(TEXT("count"),   (double)Deleted);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // rename_asset
    // -------------------------------------------------------------------------
    Router->Register(TEXT("rename_asset"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("rename_asset"));

        // TS uses "asset" field
        const FString AssetPath = GetStr(Params, TEXT("asset"), GetStr(Params, TEXT("asset_path"), TEXT("")));
        const FString NewName   = GetStr(Params, TEXT("new_name"), TEXT(""));
        const FString NewPath   = GetStr(Params, TEXT("new_path"), TEXT(""));

        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");
        if (NewName.IsEmpty() && NewPath.IsEmpty()) throw std::runtime_error("new_name or new_path is required");

        const FAssetData AD = RequireAsset(AssetPath);

        FAssetToolsModule& AssetToolsModule = FModuleManager::GetModuleChecked<FAssetToolsModule>("AssetTools");
        IAssetTools& AssetTools = AssetToolsModule.Get();

        // Build new package path
        FString TargetPackagePath;
        FString TargetAssetName;
        if (!NewPath.IsEmpty())
        {
            // Full new path provided
            TargetPackagePath = FPackageName::GetLongPackagePath(NewPath);
            TargetAssetName   = FPackageName::GetShortName(NewPath);
        }
        else
        {
            // Just rename in same folder
            TargetPackagePath = FPackageName::GetLongPackagePath(AD.PackageName.ToString());
            TargetAssetName   = NewName;
        }

        const FString Target = TargetPackagePath / TargetAssetName;
        FText Reason;
        if (!FPackageName::IsValidLongPackageName(Target, /*bIncludeReadOnlyRoots=*/false, &Reason))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s cannot be the new path: %s"), *Target, *Reason.ToString())));
        if (Target.Equals(AD.PackageName.ToString()))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s has this name already"), *Target)));
        if (!FName::IsValidXName(TargetAssetName, INVALID_OBJECTNAME_CHARACTERS, &Reason))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s cannot be the name: %s"), *TargetAssetName, *Reason.ToString())));
        const FAssetData There = FindAsset(Target);
        if (There.IsValid() && There.PackageName != AD.PackageName && !There.IsRedirector())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("There is something at %s already"), *Target)));

        UObject* Asset = AD.GetAsset();
        if (!Asset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Could not load asset: %s"), *AssetPath)));
        const FString OldPath = Asset->GetPathName();

        TArray<FAssetRenameData> RenameData;
        RenameData.Add(FAssetRenameData(Asset, TargetPackagePath, TargetAssetName));

        // no dialog may open: nobody is there to close it
        TGuardValue<bool> Unattended(GIsRunningUnattendedScript, true);
        if (!AssetTools.RenameAssets(RenameData))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Failed to rename asset: %s. get_output_log tells why (LogAssetTools). An asset that C++ classes or project settings point to cannot be renamed from here"), *AssetPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("original_path"),  AssetPath);
        Data->SetStringField(TEXT("new_package"),    Target);
        // what still points to the old place is sent on by this
        if (FindObject<UObjectRedirector>(nullptr, *OldPath))
            Data->SetBoolField(TEXT("redirector_left"), true);
        return SuccessWithData(Data);
    }));
}
