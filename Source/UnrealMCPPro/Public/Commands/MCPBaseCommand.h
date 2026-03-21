#pragma once

#include "CoreMinimal.h"
#include "MCPJsonRpc.h"
#include "MCPTypeParser.h"
#include "MCPCommandRouter.h"
#include "Engine/World.h"
#include "Editor.h"
#include "EngineUtils.h"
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

    // Find actor by label (display name), FName, or path
    static AActor* FindActor(const FString& Label)
    {
        UWorld* World = GetEditorWorld();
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
        return Found;
    }

    // Require actor or throw
    static AActor* RequireActor(const FString& Label)
    {
        AActor* Actor = FindActor(Label);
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
