#include "Commands/MCPBuildCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "RenderUtils.h"
#include "GameFramework/WorldSettings.h"
#include "Engine/World.h"
#include "LevelEditor.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IProjectManager.h"
#include "LightingBuildOptions.h"
#include "HAL/FileManager.h"
#include "Misc/DateTime.h"
#include "Misc/App.h"
#include "Misc/EngineVersion.h"
#include <stdexcept>

namespace
{
    // State of the single background packaging job started by package_project
    struct FMCPPackageJob
    {
        FProcHandle Handle;
        uint32      Pid = 0;
        FString     PackageLogPath;
        FString     OutputDir;
        FString     Platform;
        FString     Config;
        FDateTime   StartTime;
        int32       ReturnCode = -1;

        static FMCPPackageJob& Get()
        {
            static FMCPPackageJob Instance;
            return Instance;
        }
    };
}

void FMCPBuildCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // build_lighting, build_lighting_maps
    for (const TCHAR* Name : { TEXT("build_lighting"), TEXT("build_lighting_maps") })
    Router->Register(Name, FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();

        FLightingBuildOptions Options;
        Options.bOnlyBuildSelected     = GetBool(Params, TEXT("only_selected"),      false);
        Options.bOnlyBuildCurrentLevel = GetBool(Params, TEXT("only_current_level"), false);

        const FString Quality = GetStr(Params, TEXT("quality"), TEXT("Preview"));
        ELightingBuildQuality BuildQuality = Quality_Preview;
        if      (Quality == TEXT("Medium"))     BuildQuality = Quality_Medium;
        else if (Quality == TEXT("High"))       BuildQuality = Quality_High;
        else if (Quality == TEXT("Production")) BuildQuality = Quality_Production;

        else if (Quality != TEXT("Preview"))
            throw std::runtime_error("quality must be one of Preview, Medium, High, Production");
        Options.QualityLevel = BuildQuality;

        // The engine only logs "Skipping Lighting Build!" and returns in these cases
        if (!IsStaticLightingAllowed())
            throw std::runtime_error("Static lighting is off in this project (Project Settings > Rendering > Allow Static Lighting). Nothing was built");
        if (const AWorldSettings* WS = GetEditorWorld() ? GetEditorWorld()->GetWorldSettings() : nullptr)
            if (WS->bForceNoPrecomputedLighting)
                throw std::runtime_error("This level has Force No Precomputed Lighting set in World Settings. Nothing was built");
        if (GEditor->IsLightingBuildCurrentlyRunning())
            throw std::runtime_error("A lighting build is already running; see get_build_status");

        GEditor->BuildLighting(Options);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("quality"),         Quality);
        Data->SetNumberField(TEXT("quality_level"),   (double)(int32)Options.QualityLevel);
        Data->SetBoolField  (TEXT("only_selected"),   Options.bOnlyBuildSelected);
        Data->SetBoolField  (TEXT("only_current"),    Options.bOnlyBuildCurrentLevel);
        Data->SetBoolField  (TEXT("running"),         GEditor->IsLightingBuildCurrentlyRunning());
        Data->SetStringField(TEXT("result"),          TEXT("The build was started and goes on in the background. Save only after it has ended: see get_build_status and the output log."));
        return SuccessWithData(Data);
    }));

    // cook_content
    Router->Register(TEXT("cook_content"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();

        const FString Platform = GetStr(Params, TEXT("platform"), TEXT("Windows"));

        // Cook via UnrealEditor-Cmd.exe with -run=Cook
        const FString ProjectPath = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
        const FString EditorExe   = FPlatformProcess::GenerateApplicationPath(TEXT("UnrealEditor-Cmd"), EBuildConfiguration::Development);

        if (!IFileManager::Get().FileExists(*EditorExe))
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("UnrealEditor-Cmd not found at: %s. Run cook manually via: UnrealEditor-Cmd.exe <ProjectPath> -run=Cook -TargetPlatform=%s"),
                *EditorExe, *Platform)));
        }

        const FString Args = FString::Printf(
            TEXT("\"%s\" -run=Cook -TargetPlatform=%s -Unversioned -AllMaps"),
            *ProjectPath, *Platform);

        uint32 PID = 0;
        FProcHandle ProcHandle = FPlatformProcess::CreateProc(*EditorExe, *Args, /*bLaunchDetached=*/true,
            /*bLaunchHidden=*/false, /*bLaunchReallyHidden=*/false, &PID, 0, nullptr, nullptr);

        const bool bStarted = ProcHandle.IsValid();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField  (TEXT("process_started"), bStarted);
        Data->SetStringField(TEXT("platform"),        Platform);
        Data->SetNumberField(TEXT("process_id"),      (double)PID);
        Data->SetStringField(TEXT("note"),            TEXT("Cook process launched in background. Check the Output Log or a separate terminal for progress."));
        return SuccessWithData(Data);
    }));

    // package_project: launches UAT BuildCookRun in the background and tracks it.
    Router->Register(TEXT("package_project"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("package_project"));
        FMCPPackageJob& Job = FMCPPackageJob::Get();
        if (Job.Handle.IsValid() && FPlatformProcess::IsProcRunning(Job.Handle))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("A package job is already running (pid %u, log %s). Poll get_build_status."), Job.Pid, *Job.PackageLogPath)));

        const FString Platform = GetStr(Params, TEXT("platform"), TEXT("Windows"));
        const FString Config   = GetStr(Params, TEXT("config"),   TEXT("Development"));
        if (Config != TEXT("Development") && Config != TEXT("Shipping") && Config != TEXT("DebugGame"))
            throw std::runtime_error("config must be Development, Shipping or DebugGame");

        FString UATPlatform;
        if      (Platform == TEXT("Windows") || Platform == TEXT("Win64")) UATPlatform = TEXT("Win64");
        else if (Platform == TEXT("Linux"))   UATPlatform = TEXT("Linux");
        else if (Platform == TEXT("Android")) UATPlatform = TEXT("Android");
        else if (Platform == TEXT("IOS"))     UATPlatform = TEXT("IOS");
        else if (Platform == TEXT("Mac"))     UATPlatform = TEXT("Mac");
        else throw std::runtime_error("platform must be Windows, Linux, Android, IOS or Mac");

        const FString ProjectPath = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
        FString OutputDir = GetStr(Params, TEXT("output_dir"), TEXT(""));
        if (OutputDir.IsEmpty())
            OutputDir = FPaths::ProjectSavedDir() / TEXT("MCPPackages") / UATPlatform;
        OutputDir = FPaths::ConvertRelativePathToFull(OutputDir);
        IFileManager::Get().MakeDirectory(*OutputDir, true);

#if PLATFORM_WINDOWS
        const FString RunUAT = FPaths::ConvertRelativePathToFull(FPaths::EngineDir() / TEXT("Build/BatchFiles/RunUAT.bat"));
#else
        const FString RunUAT = FPaths::ConvertRelativePathToFull(FPaths::EngineDir() / TEXT("Build/BatchFiles/RunUAT.sh"));
#endif
        if (!IFileManager::Get().FileExists(*RunUAT))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("RunUAT not found: %s"), *RunUAT)));

        const FString LogDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Logs"));
        IFileManager::Get().MakeDirectory(*LogDir, true);
        const FString PackageLogPath = LogDir / FString::Printf(TEXT("MCP_Package_%s.log"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));

        FString UATArgs = FString::Printf(
            TEXT("BuildCookRun -project=\"%s\" -noP4 -platform=%s -clientconfig=%s -serverconfig=%s ")
            TEXT("-build -cook -stage -pak -package -archive -archivedirectory=\"%s\" ")
            TEXT("-nocompileeditor -skipbuildeditor -utf8output -unattended"),
            *ProjectPath, *UATPlatform, *Config, *Config, *OutputDir);
        if (GetBool(Params, TEXT("clean"), false)) UATArgs += TEXT(" -clean");

#if PLATFORM_WINDOWS
        const FString Exe  = TEXT("cmd.exe");
        const FString Args = FString::Printf(TEXT("/s /c \"\"%s\" %s > \"%s\" 2>&1\""), *RunUAT, *UATArgs, *PackageLogPath);
#else
        const FString Exe  = TEXT("/bin/sh");
        const FString Args = FString::Printf(TEXT("-c '\"%s\" %s > \"%s\" 2>&1'"), *RunUAT, *UATArgs, *PackageLogPath);
#endif

        uint32 Pid = 0;
        FProcHandle Handle = FPlatformProcess::CreateProc(*Exe, *Args, /*bLaunchDetached=*/false,
            /*bLaunchHidden=*/true, /*bLaunchReallyHidden=*/true, &Pid, 0, nullptr, nullptr);
        if (!Handle.IsValid())
            throw std::runtime_error("Failed to start RunUAT BuildCookRun process");

        if (Job.Handle.IsValid()) FPlatformProcess::CloseProc(Job.Handle);
        Job.Handle    = Handle;
        Job.Pid       = Pid;
        Job.PackageLogPath   = PackageLogPath;
        Job.OutputDir = OutputDir;
        Job.Platform  = UATPlatform;
        Job.Config    = Config;
        Job.StartTime = FDateTime::Now();
        Job.ReturnCode = -1;

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField  (TEXT("started"),    true);
        Data->SetNumberField(TEXT("pid"),        (double)Pid);
        Data->SetStringField(TEXT("platform"),   UATPlatform);
        Data->SetStringField(TEXT("config"),     Config);
        Data->SetStringField(TEXT("output_dir"), OutputDir);
        Data->SetStringField(TEXT("log_path"),   PackageLogPath);
        Data->SetStringField(TEXT("command"),    RunUAT + TEXT(" ") + UATArgs);
        Data->SetStringField(TEXT("next"),       TEXT("Packaging runs in the background (minutes). Poll get_build_status for progress and the exit code."));
        return SuccessWithData(Data);
    }));

    // get_build_status
    Router->Register(TEXT("get_build_status"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        if (!GEditor)
        {
            Data->SetBoolField(TEXT("editor_available"), false);
            return SuccessWithData(Data);
        }

        Data->SetBoolField(TEXT("editor_available"), true);
        Data->SetBoolField(TEXT("is_playing"),       GEditor->IsPlayingSessionInEditor());
        Data->SetBoolField(TEXT("is_simulating"),    GEditor->IsSimulatingInEditor());

        // Lighting build status
        Data->SetBoolField(TEXT("lighting_needs_rebuild"),
            GEditor->GetEditorWorldContext().World() ?
            GEditor->GetEditorWorldContext().World()->GetCurrentLevel() != nullptr : false);

        // Project info
        Data->SetStringField(TEXT("project_name"), FApp::GetProjectName());
        Data->SetStringField(TEXT("project_dir"),  FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));
        Data->SetStringField(TEXT("engine_version"), FEngineVersion::Current().ToString());

        // Check if maps need saving
        UWorld* World = GEditor->GetEditorWorldContext().World();
        if (World)
        {
            Data->SetStringField(TEXT("current_level"), World->GetCurrentLevel()
                ? World->GetCurrentLevel()->GetPathName() : TEXT("None"));
            Data->SetBoolField  (TEXT("world_is_dirty"), World->GetCurrentLevel()
                ? World->GetCurrentLevel()->GetOutermost()->IsDirty() : false);
        }

        // Package job (package_project)
        FMCPPackageJob& Job = FMCPPackageJob::Get();
        if (Job.Handle.IsValid() || !Job.PackageLogPath.IsEmpty())
        {
            TSharedPtr<FJsonObject> Pkg = MakeShared<FJsonObject>();
            const bool bRunning = Job.Handle.IsValid() && FPlatformProcess::IsProcRunning(Job.Handle);
            if (!bRunning && Job.Handle.IsValid())
            {
                int32 Code = -1;
                if (FPlatformProcess::GetProcReturnCode(Job.Handle, &Code)) Job.ReturnCode = Code;
                FPlatformProcess::CloseProc(Job.Handle);
                Job.Handle = FProcHandle();
            }
            Pkg->SetBoolField  (TEXT("running"),    bRunning);
            Pkg->SetNumberField(TEXT("pid"),        (double)Job.Pid);
            Pkg->SetStringField(TEXT("platform"),   Job.Platform);
            Pkg->SetStringField(TEXT("config"),     Job.Config);
            Pkg->SetStringField(TEXT("output_dir"), Job.OutputDir);
            Pkg->SetStringField(TEXT("log_path"),   Job.PackageLogPath);
            Pkg->SetNumberField(TEXT("elapsed_seconds"), (FDateTime::Now() - Job.StartTime).GetTotalSeconds());
            if (!bRunning)
            {
                Pkg->SetNumberField(TEXT("exit_code"), (double)Job.ReturnCode);
                Pkg->SetBoolField  (TEXT("succeeded"), Job.ReturnCode == 0);
            }
            // Tail of the log
            FString LogText;
            if (FFileHelper::LoadFileToString(LogText, *Job.PackageLogPath, FFileHelper::EHashOptions::None, FILEREAD_AllowWrite))
            {
                TArray<FString> Lines;
                LogText.ParseIntoArrayLines(Lines);
                TArray<TSharedPtr<FJsonValue>> Tail;
                for (int32 i = FMath::Max(0, Lines.Num() - 15); i < Lines.Num(); ++i)
                    Tail.Add(MakeShared<FJsonValueString>(Lines[i]));
                Pkg->SetArrayField(TEXT("log_tail"), Tail);
            }
            Data->SetObjectField(TEXT("package_job"), Pkg);
        }

        return SuccessWithData(Data);
    }));
}
