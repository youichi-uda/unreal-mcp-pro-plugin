#include "MCPTypeParser.h"
#include <stdexcept>

namespace MCPTypeParser
{
    [[noreturn]] static void CannotRead(const FString& Value, const TCHAR* As)
    {
        throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Cannot read '%s' as %s"), *Value, As)));
    }

    bool ReadNumber(const FString& Text, double& Out)
    {
        const FString S = Text.TrimStartAndEnd();
        const TCHAR* C = *S;
        if (*C == TEXT('+') || *C == TEXT('-')) ++C;
        int32 Digits = 0;
        while (FChar::IsDigit(*C)) { ++C; ++Digits; }
        if (*C == TEXT('.')) { ++C; while (FChar::IsDigit(*C)) { ++C; ++Digits; } }
        if (!Digits) return false;
        if (*C == TEXT('e') || *C == TEXT('E'))
        {
            ++C;
            if (*C == TEXT('+') || *C == TEXT('-')) ++C;
            if (!FChar::IsDigit(*C)) return false;
            while (FChar::IsDigit(*C)) ++C;
        }
        if (*C == TEXT('f') || *C == TEXT('F')) ++C;
        if (*C) return false;
        Out = FCString::Atod(*S);
        return true;
    }

    TArray<float> ExtractNumbers(const FString& Value)
    {
        FString Working = Value.TrimStartAndEnd();

        // Strip type prefix like "FVector(" or "FRotator("
        int32 ParenStart;
        if (Working.FindChar(TEXT('('), ParenStart))
        {
            int32 ParenEnd;
            if (!Working.FindLastChar(TEXT(')'), ParenEnd) || ParenEnd != Working.Len() - 1)
                CannotRead(Value, TEXT("numbers with commas between them"));
            Working = Working.Mid(ParenStart + 1, ParenEnd - ParenStart - 1);
        }

        TArray<FString> Parts;
        Working.ParseIntoArray(Parts, TEXT(","), /*InCullEmpty=*/false);
        if (Working.TrimStartAndEnd().IsEmpty()) return {};

        TArray<float> Numbers;
        for (const FString& Part : Parts)
        {
            double Num = 0;
            if (!ReadNumber(Part, Num) || !FMath::IsFinite((float)Num)) CannotRead(Value, TEXT("numbers with commas between them"));
            Numbers.Add((float)Num);
        }
        return Numbers;
    }

    FVector ParseVector(const FString& Value)
    {
        TArray<float> Nums = ExtractNumbers(Value);
        if (Nums.Num() != 3) CannotRead(Value, TEXT("x,y,z"));
        return FVector(Nums[0], Nums[1], Nums[2]);
    }

    FRotator ParseRotator(const FString& Value)
    {
        TArray<float> Nums = ExtractNumbers(Value);
        if (Nums.Num() != 3) CannotRead(Value, TEXT("pitch,yaw,roll"));
        return FRotator(Nums[0], Nums[1], Nums[2]);
    }

    FLinearColor ParseColor(const FString& Value)
    {
        FString Working = Value.TrimStartAndEnd();

        // Hex color
        if (Working.StartsWith(TEXT("#")))
        {
            const FString Hex = Working.Mid(1);
            for (const TCHAR Ch : Hex) if (!FChar::IsHexDigit(Ch)) CannotRead(Value, TEXT("#RRGGBB"));
            if (Hex.Len() != 6 && Hex.Len() != 8) CannotRead(Value, TEXT("#RRGGBB"));
            FColor Color = FColor::FromHex(Working);
            return FLinearColor(Color);
        }

        TArray<float> Nums = ExtractNumbers(Working);
        if (Nums.Num() == 4)
            return FLinearColor(Nums[0], Nums[1], Nums[2], Nums[3]);
        if (Nums.Num() == 3)
            return FLinearColor(Nums[0], Nums[1], Nums[2], 1.0f);

        CannotRead(Value, TEXT("r,g,b[,a] or #RRGGBB"));
    }

    FVector2D ParseVector2D(const FString& Value)
    {
        TArray<float> Nums = ExtractNumbers(Value);
        if (Nums.Num() != 2) CannotRead(Value, TEXT("x,y"));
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
