#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

namespace MCPTypeParser
{
    // Parse "x,y,z" or "FVector(x,y,z)" into FVector
    FVector ParseVector(const FString& Value);

    // Parse "pitch,yaw,roll" or "FRotator(p,y,r)" into FRotator
    FRotator ParseRotator(const FString& Value);

    // Parse "r,g,b,a" or "#RRGGBB" or "FLinearColor(r,g,b,a)" into FLinearColor
    FLinearColor ParseColor(const FString& Value);

    // Parse "x,y" into FVector2D
    FVector2D ParseVector2D(const FString& Value);

    // Extract float numbers from string, stripping type prefixes
    TArray<float> ExtractNumbers(const FString& Value);

    // Helper to get typed params from JSON
    FString GetStringParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, const FString& Default = TEXT(""));
    int32 GetIntParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, int32 Default = 0);
    float GetFloatParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, float Default = 0.0f);
    bool GetBoolParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, bool Default = false);
    TArray<FString> GetStringArrayParam(const TSharedPtr<FJsonObject>& Params, const FString& Key);
}
