#include "Commands/MCPBuildCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "LevelEditor.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IProjectManager.h"
#include "LightingBuildOptions.h"
#include <stdexcept>

void FMCPBuildCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // build_lighting_maps
    Router->Register(TEXT("build_lighting_maps"), FMCPCommandHandler::CreateLambda(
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

        GEditor->BuildLighting(Options);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("quality"),         Quality);
        Data->SetBoolField  (TEXT("only_selected"),   Options.bOnlyBuildSelected);
        Data->SetBoolField  (TEXT("only_current"),    Options.bOnlyBuildCurrentLevel);
        Data->SetStringField(TEXT("result"),          TEXT("Lighting build triggered. Check the Output Log for progress."));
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
            TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
            R->SetBoolField(TEXT("success"), false);
            R->SetStringField(TEXT("error"), FString::Printf(TEXT("UnrealEditor-Cmd not found at: %s. Run cook manually via: UnrealEditor-Cmd.exe <ProjectPath> -run=Cook -TargetPlatform=%s"), *EditorExe, *Platform));
            return R;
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

    // package_project
    Router->Register(TEXT("package_project"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("package_project: Use the Unreal Automation Tool (UAT): RunUAT.bat BuildCookRun -project=<.uproject> -platform=<Platform> -build -cook -stage -package. Or use the Platforms menu in the Unreal Editor (Platforms > Package Project)."));
        return R;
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

        return SuccessWithData(Data);
    }));
}
