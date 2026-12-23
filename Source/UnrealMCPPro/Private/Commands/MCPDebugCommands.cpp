#include "Commands/MCPDebugCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EditorViewportClient.h"
#include "LevelEditorViewport.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/App.h"
#include "HAL/PlatformOutputDevices.h"
#include "Algo/Reverse.h"
#include <stdexcept>

// GAverageFPS is updated each frame by the engine's tick
extern ENGINE_API float GAverageFPS;

/** The last Count lines of this editor's log that contain Filter, oldest first. */
static TSharedPtr<FJsonObject> ReadLog(int32 Count, const FString& Filter)
{
    if (Count <= 0) throw std::runtime_error("count must be 1 or more");
    if (GLog) GLog->Flush();

    // The real file: -log=Name and a second editor of the same project write elsewhere than <Project>.log
    const FString LogFilePath = FPaths::ConvertRelativePathToFull(FPlatformOutputDevices::GetAbsoluteLogFilename());

    // The editor holds the file open for writing, so without FILEREAD_AllowWrite Windows refuses to open it
    FString Text;
    if (!FFileHelper::LoadFileToString(Text, *LogFilePath, FFileHelper::EHashOptions::None, FILEREAD_AllowWrite))
        throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Could not read the log file %s (is logging switched off with -NoLog?)"), *LogFilePath)));
    TArray<FString> All;
    Text.ParseIntoArrayLines(All);

    TArray<TSharedPtr<FJsonValue>> Lines;
    int32 Matched = 0;
    for (int32 i = All.Num() - 1; i >= 0; --i)
    {
        if (!Filter.IsEmpty() && !All[i].Contains(Filter, ESearchCase::IgnoreCase)) continue;
        if (++Matched <= Count) Lines.Add(MakeShared<FJsonValueString>(All[i]));
    }
    Algo::Reverse(Lines);

    TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
    Data->SetArrayField (TEXT("lines"), Lines);
    Data->SetNumberField(TEXT("count"), (double)Lines.Num());
    Data->SetNumberField(TEXT("matching_lines"), (double)Matched);
    Data->SetNumberField(TEXT("scanned_lines"), (double)All.Num());
    Data->SetStringField(TEXT("log_file"), LogFilePath);
    return Data;
}

void FMCPDebugCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_console_log
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_console_log"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        return SuccessWithData(ReadLog(GetInt(Params, TEXT("count"), 100), GetStr(Params, TEXT("category"), TEXT(""))));
    }));

    // -------------------------------------------------------------------------
    // run_console_command
    // -------------------------------------------------------------------------
    Router->Register(TEXT("run_console_command"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Command = GetStr(Params, TEXT("command"), TEXT(""));
        if (Command.IsEmpty()) throw std::runtime_error("command is required");

        // Execute via GEngine
        if (!GEngine)
            throw std::runtime_error("GEngine not available");

        UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
        GEngine->Exec(World, *Command);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("command"),  Command);
        Data->SetStringField(TEXT("status"),   TEXT("executed"));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_stat
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_stat"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString StatName = GetStr(Params, TEXT("stat_name"), TEXT(""));
        if (StatName.IsEmpty()) throw std::runtime_error("stat_name is required");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("stat_name"), StatName);

        // Use IConsoleManager to find known CVar stats
        IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(*FString::Printf(TEXT("stat.%s"), *StatName));
        if (CVar)
        {
            Data->SetNumberField(TEXT("value"), (double)CVar->GetFloat());
            Data->SetStringField(TEXT("source"), TEXT("cvar"));
        }
        else
        {
            // Provide useful engine timing stats via GEngine
            if (StatName.Equals(TEXT("FPS"), ESearchCase::IgnoreCase))
            {
                Data->SetNumberField(TEXT("value"), (double)GAverageFPS);
                Data->SetStringField(TEXT("source"), TEXT("engine"));
            }
            else
            {
                Data->SetStringField(TEXT("note"),
                    TEXT("Stat not directly readable from C++. Use run_console_command with 'stat <name>' to display in viewport."));
                // Issue the stat command so it shows in viewport
                if (GEngine)
                {
                    UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
                    GEngine->Exec(World, *FString::Printf(TEXT("stat %s"), *StatName));
                }
                Data->SetStringField(TEXT("command_issued"), FString::Printf(TEXT("stat %s"), *StatName));
            }
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_show_flag
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_show_flag"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString FlagName = GetStr(Params, TEXT("flag"),    TEXT(""));
        const bool    bEnabled = GetBool(Params, TEXT("enabled"), true);

        if (FlagName.IsEmpty()) throw std::runtime_error("flag is required");

        // Set the show flag on all active viewport clients
        bool bApplied = false;
        for (FEditorViewportClient* VC : GEditor->GetAllViewportClients())
        {
            if (!VC) continue;

            // Build the command: "ShowFlag.<FlagName> <0|1>"
            const FString Cmd = FString::Printf(TEXT("ShowFlag.%s %d"), *FlagName, bEnabled ? 1 : 0);
            GEngine->Exec(VC->GetWorld(), *Cmd);
            VC->Invalidate();
            bApplied = true;
        }

        if (!bApplied)
        {
            // Fallback: use GEngine Exec on editor world
            if (GEngine && GEditor)
            {
                UWorld* World = GEditor->GetEditorWorldContext().World();
                const FString Cmd = FString::Printf(TEXT("ShowFlag.%s %d"), *FlagName, bEnabled ? 1 : 0);
                GEngine->Exec(World, *Cmd);
                bApplied = true;
            }
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("flag"),    FlagName);
        Data->SetBoolField  (TEXT("enabled"), bEnabled);
        Data->SetBoolField  (TEXT("applied"), bApplied);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_output_log
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_output_log"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        return SuccessWithData(ReadLog(GetInt(Params, TEXT("count"), 50), GetStr(Params, TEXT("filter"), TEXT(""))));
    }));

    // -------------------------------------------------------------------------
    // execute_console_command  (alias used by TS tool execute_console_command)
    // -------------------------------------------------------------------------
    Router->Register(TEXT("execute_console_command"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Command = GetStr(Params, TEXT("command"), TEXT(""));
        if (Command.IsEmpty()) throw std::runtime_error("command is required");

        if (!GEngine) throw std::runtime_error("GEngine not available");

        UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
        GEngine->Exec(World, *Command);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("command"), Command);
        Data->SetStringField(TEXT("status"),  TEXT("executed"));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // profile_scene
    // -------------------------------------------------------------------------
    Router->Register(TEXT("profile_scene"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEngine) throw std::runtime_error("GEngine not available");

        UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;

        // Trigger a GPU profile dump
        GEngine->Exec(World, TEXT("profilegpu"));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("status"),
            TEXT("GPU profile initiated. Results written to log. Use get_console_log to retrieve."));
        Data->SetStringField(TEXT("command"), TEXT("profilegpu"));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_scene_stats
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_scene_stats"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        // Count actors
        int32 ActorCount = 0;
        for (TActorIterator<AActor> It(World); It; ++It) ++ActorCount;
        Data->SetNumberField(TEXT("actor_count"), (double)ActorCount);

        // Streaming level count
        Data->SetNumberField(TEXT("streaming_level_count"), (double)World->GetStreamingLevels().Num());

        // Engine timing (only meaningful in PIE/game, but still expose)
        if (GEngine)
        {
            Data->SetNumberField(TEXT("fps"), (double)GAverageFPS);
            Data->SetNumberField(TEXT("delta_time_ms"), (double)(GAverageFPS > 0.f ? 1000.f / GAverageFPS : 0.f));
        }

        Data->SetStringField(TEXT("map_name"), World->GetMapName());
        Data->SetStringField(TEXT("note"),
            TEXT("For triangle/draw-call counts use stat SceneRendering in the viewport console."));

        return SuccessWithData(MarkWorld(Data, World));
    }));
}
