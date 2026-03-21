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
#include "Algo/Reverse.h"
#include <stdexcept>

// GAverageFPS is updated each frame by the engine's tick
extern ENGINE_API float GAverageFPS;

void FMCPDebugCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_console_log
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_console_log"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const int32   Count    = GetInt(Params, TEXT("count"),    100);
        const FString Category = GetStr(Params, TEXT("category"), TEXT(""));

        // Read from GLog's stored output if available
        // We expose the last N lines from the in-memory ring buffer
        TArray<TSharedPtr<FJsonValue>> LineArr;

        // Use the static log output device
        if (GLog)
        {
            // Flush to get most-recent entries
            GLog->Flush();
        }

        // Pull lines from engine's OutputLogModule if loaded
        // Fallback: return info about log location
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        // Try to get log file path
        FString LogFilePath = FPaths::ProjectLogDir() / (FString(FApp::GetProjectName()) + TEXT(".log"));
        FPaths::MakeStandardFilename(LogFilePath);

        if (FPaths::FileExists(LogFilePath))
        {
            TArray<FString> AllLines;
            FFileHelper::LoadFileToStringArray(AllLines, *LogFilePath);

            // Filter by category if needed
            TArray<FString> Filtered;
            for (int32 i = AllLines.Num() - 1; i >= 0 && Filtered.Num() < Count; --i)
            {
                const FString& Line = AllLines[i];
                if (Category.IsEmpty() || Line.Contains(Category, ESearchCase::IgnoreCase))
                {
                    Filtered.Add(Line);
                }
            }

            // Reverse so oldest first
            Algo::Reverse(Filtered);

            for (const FString& L : Filtered)
                LineArr.Add(MakeShared<FJsonValueString>(L));

            Data->SetStringField(TEXT("log_file"), LogFilePath);
        }
        else
        {
            // Log file not available — at least report the path
            Data->SetStringField(TEXT("log_file"), LogFilePath);
            Data->SetStringField(TEXT("note"),     TEXT("Log file not found. The editor log is typically in ProjectDir/Saved/Logs/"));
        }

        Data->SetArrayField (TEXT("lines"), LineArr);
        Data->SetNumberField(TEXT("count"), (double)LineArr.Num());
        return SuccessWithData(Data);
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
    // get_output_log  (alias / convenience)
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_output_log"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const int32 Count = GetInt(Params, TEXT("count"), 200);

        TArray<TSharedPtr<FJsonValue>> LineArr;
        FString LogFilePath = FPaths::ProjectLogDir() / (FString(FApp::GetProjectName()) + TEXT(".log"));
        FPaths::MakeStandardFilename(LogFilePath);

        if (FPaths::FileExists(LogFilePath))
        {
            TArray<FString> AllLines;
            FFileHelper::LoadFileToStringArray(AllLines, *LogFilePath);

            const int32 Start = FMath::Max(0, AllLines.Num() - Count);
            for (int32 i = Start; i < AllLines.Num(); ++i)
                LineArr.Add(MakeShared<FJsonValueString>(AllLines[i]));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("lines"), LineArr);
        Data->SetNumberField(TEXT("count"), (double)LineArr.Num());
        Data->SetStringField(TEXT("log_file"), LogFilePath);
        return SuccessWithData(Data);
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
        UWorld* World = GetEditorWorld();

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

        return SuccessWithData(Data);
    }));
}
