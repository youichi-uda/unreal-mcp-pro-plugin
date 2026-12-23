#pragma once

#include "CoreMinimal.h"
#include "MCPJsonRpc.h"
#include "MCPTypeParser.h"
#include "MCPCommandRouter.h"
#include "Engine/World.h"
#include "Editor.h"
#include "EngineUtils.h"
#include "Engine/Player.h"
#include "GameFramework/PlayerController.h"
#include "Misc/StringOutputDevice.h"
#include "Dom/JsonObject.h"
#include <stdexcept>

class FMCPBaseCommand
{
protected:
    // Quick success result
    static TSharedPtr<FJsonObject> Success(const FString& Message = TEXT(""))
    {
        return MCPJsonRpc::SuccessResult(Message);
    }

    // Success with data
    static TSharedPtr<FJsonObject> SuccessWithData(TSharedPtr<FJsonObject> Data)
    {
        TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
        Result->SetBoolField(TEXT("success"), true);
        if (Data.IsValid())
            Result->SetObjectField(TEXT("data"), Data);
        return Result;
    }

    // Get the editor world
    static UWorld* GetEditorWorld()
    {
        return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
    }

    /**
     * For commands that only read: the running game while playing in the editor, else the level in the editor.
     * "world" ("pie" or "editor") chooses. Answers from the other world look like a game that does nothing.
     */
    static UWorld* GetReadWorld(const TSharedPtr<FJsonObject>& Params)
    {
        UWorld* Editor = GetEditorWorld();
        UWorld* Game = nullptr;
        if (GEditor && GEditor->PlayWorld) Game = GEditor->PlayWorld;
        const FString Want = Params.IsValid() ? GetStr(Params, TEXT("world")) : FString();
        UWorld* World = Game ? Game : Editor;
        if (Want == TEXT("editor")) World = Editor;
        else if (Want == TEXT("pie"))
        {
            if (!Game) throw std::runtime_error("world 'pie': no game is running. Use play_in_editor first");
            World = Game;
        }
        else if (!Want.IsEmpty()) throw std::runtime_error("world must be 'editor' or 'pie'");
        if (!World) throw std::runtime_error("No world available");
        return World;
    }

    /** Says in the answer which world it is about. */
    static TSharedPtr<FJsonObject> MarkWorld(TSharedPtr<FJsonObject> Data, const UWorld* World)
    {
        const bool bPlaying = GEditor && GEditor->PlayWorld != nullptr;
        Data->SetStringField(TEXT("world"), bPlaying && World == GEditor->PlayWorld ? TEXT("pie") : TEXT("editor"));
        Data->SetBoolField(TEXT("pie_active"), bPlaying);
        return Data;
    }

    /** Runs a console command, in the game if one is running. Throws if nothing in the engine knows it. */
    static TSharedPtr<FJsonObject> RunConsole(const FString& Command)
    {
        if (Command.TrimStartAndEnd().IsEmpty()) throw std::runtime_error("command is required");
        if (!GEditor) throw std::runtime_error("GEditor is null");
        UWorld* World = GetReadWorld(nullptr);
        FStringOutputDevice Out;
        Out.SetAutoEmitLineTerminator(true);
        // Cheats such as slomo and the exec functions of the game are only reached through the player
        APlayerController* PC = World != GetEditorWorld() ? World->GetFirstPlayerController() : nullptr;
        UPlayer* Player = PC ? ToRawPtr(PC->Player) : nullptr;
        const bool bKnown = Player ? Player->Exec(World, *Command, Out) : GEditor->Exec(World, *Command, Out);
        const FString Printed = FString(*Out).TrimStartAndEnd();
        if (!bKnown)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unreal does not know the console command '%s'%s%s"),
                *Command, Printed.IsEmpty() ? TEXT("") : TEXT(": "), *Printed.Left(2000))));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("command"), Command);
        Data->SetStringField(TEXT("output"), Printed.Left(20000));
        if (Printed.IsEmpty()) Data->SetStringField(TEXT("note"), TEXT("The command printed nothing here; what it writes to the log is in get_output_log"));
        return MarkWorld(Data, World);
    }

    // Find actor by label (display name), FName, or path
    static AActor* FindActor(const FString& Label) { return FindActor(Label, GetEditorWorld()); }

    static AActor* FindActor(const FString& Label, UWorld* World)
    {
        if (!World) return nullptr;

        // Try by label first
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            AActor* Actor = *It;
            if (Actor->GetActorLabel() == Label)
                return Actor;
        }

        // Try by FName
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            AActor* Actor = *It;
            if (Actor->GetName() == Label)
                return Actor;
        }

        // Try by path
        AActor* Found = FindObject<AActor>(nullptr, *Label);
        return Found && Found->GetWorld() == World ? Found : nullptr;
    }

    // Require actor or throw
    static AActor* RequireActor(const FString& Label) { return RequireActor(Label, GetEditorWorld()); }

    static AActor* RequireActor(const FString& Label, UWorld* World)
    {
        AActor* Actor = FindActor(Label, World);
        if (!Actor)
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Actor not found: '%s'. Use find_actors to search."), *Label)));
        }
        return Actor;
    }

    // Check not in PIE for edit operations
    static void ThrowIfPIE(const FString& CommandName = TEXT("This command"))
    {
        if (GEditor && GEditor->IsPlayingSessionInEditor())
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("'%s' cannot be used during Play In Editor. Use stop_pie first."), *CommandName)));
        }
    }

    // "1,2,3", the form that the tools take
    static FString Text(const FVector& V)  { return FString::Printf(TEXT("%.3f,%.3f,%.3f"), V.X, V.Y, V.Z); }
    static FString Text(const FRotator& R) { return FString::Printf(TEXT("%.3f,%.3f,%.3f"), R.Pitch, R.Yaw, R.Roll); }

    // Param helpers (delegating to MCPTypeParser)
    static FString GetStr(const TSharedPtr<FJsonObject>& P, const FString& Key, const FString& Default = TEXT(""))
    {
        return MCPTypeParser::GetStringParam(P, Key, Default);
    }

    static int32 GetInt(const TSharedPtr<FJsonObject>& P, const FString& Key, int32 Default = 0)
    {
        return MCPTypeParser::GetIntParam(P, Key, Default);
    }

    static float GetFloat(const TSharedPtr<FJsonObject>& P, const FString& Key, float Default = 0.0f)
    {
        return MCPTypeParser::GetFloatParam(P, Key, Default);
    }

    static bool GetBool(const TSharedPtr<FJsonObject>& P, const FString& Key, bool Default = false)
    {
        return MCPTypeParser::GetBoolParam(P, Key, Default);
    }

    static TArray<FString> GetStrArray(const TSharedPtr<FJsonObject>& P, const FString& Key)
    {
        return MCPTypeParser::GetStringArrayParam(P, Key);
    }

    static bool HasParam(const TSharedPtr<FJsonObject>& P, const FString& Key)
    {
        return P.IsValid() && P->HasField(Key);
    }
};
