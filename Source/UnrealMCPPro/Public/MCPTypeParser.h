#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

namespace MCPTypeParser
{
    // The whole text as a number ("1", "-0.5", "1e-3"). "5 cm" and "" are not numbers.
    bool ReadNumber(const FString& Text, double& Out);

    // The Parse* functions throw if the text cannot be read: 0,0,0 or white in its place looked like a success.

    // Parse "x,y,z" or "FVector(x,y,z)" into FVector
    FVector ParseVector(const FString& Value);

    // Parse "pitch,yaw,roll" or "FRotator(p,y,r)" into FRotator
    FRotator ParseRotator(const FString& Value);

    // Parse "r,g,b,a" or "#RRGGBB" or "FLinearColor(r,g,b,a)" into FLinearColor
    FLinearColor ParseColor(const FString& Value);

    // Parse "x,y" into FVector2D
    FVector2D ParseVector2D(const FString& Value);

    // Extract float numbers from string, stripping type prefixes. Empty text gives no numbers; a part that is no number throws
    TArray<float> ExtractNumbers(const FString& Value);

    // Helper to get typed params from JSON
    FString GetStringParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, const FString& Default = TEXT(""));
    int32 GetIntParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, int32 Default = 0);
    float GetFloatParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, float Default = 0.0f);
    bool GetBoolParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, bool Default = false);
    TArray<FString> GetStringArrayParam(const TSharedPtr<FJsonObject>& Params, const FString& Key);
}
