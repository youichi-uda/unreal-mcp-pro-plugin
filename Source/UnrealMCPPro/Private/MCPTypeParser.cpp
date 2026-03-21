#include "MCPTypeParser.h"

namespace MCPTypeParser
{
    TArray<float> ExtractNumbers(const FString& Value)
    {
        FString Working = Value.TrimStartAndEnd();

        // Strip type prefix like "FVector(" or "FRotator("
        int32 ParenStart;
        if (Working.FindChar(TEXT('('), ParenStart))
        {
            int32 ParenEnd;
            if (Working.FindLastChar(TEXT(')'), ParenEnd) && ParenEnd > ParenStart)
                Working = Working.Mid(ParenStart + 1, ParenEnd - ParenStart - 1);
            else
                Working = Working.Mid(ParenStart + 1);
        }

        TArray<FString> Parts;
        Working.ParseIntoArray(Parts, TEXT(","));

        TArray<float> Numbers;
        for (const FString& Part : Parts)
        {
            float Num;
            if (LexTryParseString(Num, *Part.TrimStartAndEnd()))
                Numbers.Add(Num);
        }
        return Numbers;
    }

    FVector ParseVector(const FString& Value)
    {
        TArray<float> Nums = ExtractNumbers(Value);
        if (Nums.Num() < 3)
        {
            UE_LOG(LogTemp, Warning, TEXT("[MCP] Cannot parse FVector from '%s', expected 3 numbers"), *Value);
            return FVector::ZeroVector;
        }
        return FVector(Nums[0], Nums[1], Nums[2]);
    }

    FRotator ParseRotator(const FString& Value)
    {
        TArray<float> Nums = ExtractNumbers(Value);
        if (Nums.Num() < 3)
        {
            UE_LOG(LogTemp, Warning, TEXT("[MCP] Cannot parse FRotator from '%s', expected 3 numbers"), *Value);
            return FRotator::ZeroRotator;
        }
        return FRotator(Nums[0], Nums[1], Nums[2]);
    }

    FLinearColor ParseColor(const FString& Value)
    {
        FString Working = Value.TrimStartAndEnd();

        // Hex color
        if (Working.StartsWith(TEXT("#")))
        {
            FColor Color = FColor::FromHex(Working);
            return FLinearColor(Color);
        }

        TArray<float> Nums = ExtractNumbers(Working);
        if (Nums.Num() >= 4)
            return FLinearColor(Nums[0], Nums[1], Nums[2], Nums[3]);
        if (Nums.Num() >= 3)
            return FLinearColor(Nums[0], Nums[1], Nums[2], 1.0f);

        UE_LOG(LogTemp, Warning, TEXT("[MCP] Cannot parse FLinearColor from '%s'"), *Value);
        return FLinearColor::White;
    }

    FVector2D ParseVector2D(const FString& Value)
    {
        TArray<float> Nums = ExtractNumbers(Value);
        if (Nums.Num() < 2)
        {
            UE_LOG(LogTemp, Warning, TEXT("[MCP] Cannot parse FVector2D from '%s', expected 2 numbers"), *Value);
            return FVector2D::ZeroVector;
        }
        return FVector2D(Nums[0], Nums[1]);
    }

    FString GetStringParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, const FString& Default)
    {
        FString Value;
        if (Params.IsValid() && Params->TryGetStringField(Key, Value))
            return Value;
        return Default;
    }

    int32 GetIntParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, int32 Default)
    {
        int32 Value;
        if (Params.IsValid() && Params->TryGetNumberField(Key, Value))
            return Value;
        // Try double conversion
        double DValue;
        if (Params.IsValid() && Params->TryGetNumberField(Key, DValue))
            return (int32)DValue;
        return Default;
    }

    float GetFloatParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, float Default)
    {
        double Value;
        if (Params.IsValid() && Params->TryGetNumberField(Key, Value))
            return (float)Value;
        return Default;
    }

    bool GetBoolParam(const TSharedPtr<FJsonObject>& Params, const FString& Key, bool Default)
    {
        bool Value;
        if (Params.IsValid() && Params->TryGetBoolField(Key, Value))
            return Value;
        return Default;
    }

    TArray<FString> GetStringArrayParam(const TSharedPtr<FJsonObject>& Params, const FString& Key)
    {
        TArray<FString> Result;
        if (!Params.IsValid()) return Result;

        const TArray<TSharedPtr<FJsonValue>>* ArrayField;
        if (Params->TryGetArrayField(Key, ArrayField))
        {
            for (const auto& Val : *ArrayField)
            {
                FString Str;
                if (Val->TryGetString(Str))
                    Result.Add(Str);
            }
        }
        return Result;
    }
}
