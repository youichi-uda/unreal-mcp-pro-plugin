#include "Commands/MCPEditorCommands.h"
#include "Editor.h"
#include "UnrealEdGlobals.h"
#include "Editor/UnrealEdEngine.h"
#include "LevelEditorViewport.h"
#include "EditorViewportClient.h"
#include "GameFramework/Actor.h"
#include "Misc/OutputDeviceNull.h"
#include "Misc/FileHelper.h"
#include "Misc/App.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "LevelEditor.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "MCPTypeParser.h"
#include <stdexcept>

void FMCPEditorCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // play_in_editor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("play_in_editor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor is null");

        const FString Mode = GetStr(Params, TEXT("mode"), TEXT("SelectedViewport"));

        FRequestPlaySessionParams PlayParams;

        if (Mode == TEXT("Simulate"))
        {
            PlayParams.WorldType = EPlaySessionWorldType::SimulateInEditor;
        }
        else if (Mode == TEXT("NewEditorWindow"))
        {
            PlayParams.DestinationSlateViewport = nullptr;
        }
        else if (Mode == TEXT("MobilePreview"))
        {
            PlayParams.SessionDestination = EPlaySessionDestinationType::NewProcess;
        }
        // Default: play in selected viewport (SessionDestination defaults to InProcess)

        GEditor->RequestPlaySession(PlayParams);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("mode"), Mode);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // stop_pie
    // -------------------------------------------------------------------------
    Router->Register(TEXT("stop_pie"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor is null");

        if (!GEditor->IsPlayingSessionInEditor() && !GEditor->bIsSimulatingInEditor)
        {
            throw std::runtime_error("No active PIE session to stop");
        }

        GEditor->RequestEndPlayMap();

        return Success();
    }));

    // -------------------------------------------------------------------------
    // get_play_state
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_play_state"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor is null");

        const bool bPlaying    = GEditor->IsPlayingSessionInEditor();
        const bool bSimulating = GEditor->bIsSimulatingInEditor;
        const bool bPaused     = GEditor->PlayWorld ? GEditor->PlayWorld->IsPaused() : false;

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("playing"),    bPlaying);
        Data->SetBoolField(TEXT("simulating"), bSimulating);
        Data->SetBoolField(TEXT("paused"),     bPaused);
        Data->SetBoolField(TEXT("active"),     bPlaying || bSimulating);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // execute_console_command
    // -------------------------------------------------------------------------
    Router->Register(TEXT("execute_console_command"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Command = GetStr(Params, TEXT("command"), TEXT(""));
        if (Command.IsEmpty()) throw std::runtime_error("command is required");

        if (!GEditor) throw std::runtime_error("GEditor is null");

        UWorld* World = GetEditorWorld();
        // GEditor->Exec returns bool on older UE but is void in 5.x — just call it
        GEditor->Exec(World, *Command);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("command"), Command);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_output_log
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_output_log"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const int32  Count  = GetInt(Params, TEXT("count"),  50);
        const FString Filter = GetStr(Params, TEXT("filter"), TEXT(""));

        // FMessageLog::Messages() is private in UE 5.7; read from the log file instead.
        TArray<TSharedPtr<FJsonValue>> LogArr;

        FString LogFilePath = FPaths::ProjectLogDir() / (FString(FApp::GetProjectName()) + TEXT(".log"));
        FPaths::MakeStandardFilename(LogFilePath);

        if (FPaths::FileExists(LogFilePath))
        {
            TArray<FString> AllLines;
            FFileHelper::LoadFileToStringArray(AllLines, *LogFilePath);

            const int32 Start = FMath::Max(0, AllLines.Num() - Count);
            for (int32 i = Start; i < AllLines.Num(); ++i)
            {
                const FString& Line = AllLines[i];
                if (!Filter.IsEmpty() && !Line.Contains(Filter, ESearchCase::IgnoreCase))
                    continue;

                TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
                Entry->SetStringField(TEXT("message"), Line);
                LogArr.Add(MakeShared<FJsonValueObject>(Entry));
            }
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("entries"),  LogArr);
        Data->SetNumberField(TEXT("count"),    (double)LogArr.Num());
        Data->SetStringField(TEXT("log_file"), LogFilePath);
        Data->SetStringField(TEXT("note"),     TEXT("Log entries read from project log file."));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // focus_viewport
    // -------------------------------------------------------------------------
    Router->Register(TEXT("focus_viewport"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor is null");

        // Get the active level editing viewport client
        FLevelEditorViewportClient* ViewportClient = GCurrentLevelEditingViewportClient;
        if (!ViewportClient)
        {
            // Fall back: iterate registered viewport clients
            for (FLevelEditorViewportClient* VC : GEditor->GetLevelViewportClients())
            {
                if (VC)
                {
                    ViewportClient = VC;
                    break;
                }
            }
        }
        if (!ViewportClient) throw std::runtime_error("No active viewport client found");

        FVector FocusLocation = FVector::ZeroVector;
        float   Distance      = GetFloat(Params, TEXT("distance"), 500.f);

        // If label provided, focus on actor
        const FString Label = GetStr(Params, TEXT("label"), TEXT(""));
        if (!Label.IsEmpty())
        {
            AActor* Actor = FindActor(Label);
            if (!Actor)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Actor not found: %s"), *Label)));

            // Get actor bounds
            FVector Origin, Extent;
            Actor->GetActorBounds(false, Origin, Extent);
            FocusLocation = Origin;

            // Auto-distance: use extent diagonal
            const float Diagonal = Extent.Size();
            if (Diagonal > 1.f)
                Distance = Diagonal * 2.5f;
        }
        else
        {
            // Use explicit location parameter "x,y,z"
            const FString LocStr = GetStr(Params, TEXT("location"), TEXT(""));
            if (!LocStr.IsEmpty())
            {
                FocusLocation = MCPTypeParser::ParseVector(LocStr);
            }
            // Otherwise use current viewport look-at as a fallback (keep FocusLocation as zero)
        }

        // Position camera at FocusLocation + Distance offset along current view direction (backwards)
        const FRotator CurrentRot = ViewportClient->GetViewRotation();
        const FVector  BackDir    = -CurrentRot.Vector(); // opposite of forward
        const FVector  NewCamPos  = FocusLocation + BackDir * Distance;

        ViewportClient->SetViewLocation(NewCamPos);

        // Point camera at focus location
        const FVector  Forward    = (FocusLocation - NewCamPos).GetSafeNormal();
        if (!Forward.IsNearlyZero())
        {
            const FRotator NewRot = Forward.Rotation();
            ViewportClient->SetViewRotation(NewRot);
        }

        ViewportClient->Invalidate();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetNumberField(TEXT("focus_x"),    FocusLocation.X);
        Data->SetNumberField(TEXT("focus_y"),    FocusLocation.Y);
        Data->SetNumberField(TEXT("focus_z"),    FocusLocation.Z);
        Data->SetNumberField(TEXT("distance"),   Distance);
        Data->SetNumberField(TEXT("camera_x"),   NewCamPos.X);
        Data->SetNumberField(TEXT("camera_y"),   NewCamPos.Y);
        Data->SetNumberField(TEXT("camera_z"),   NewCamPos.Z);
        return SuccessWithData(Data);
    }));
}
