#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

struct FMCPJsonRpcRequest
{
    FString Method;
    TSharedPtr<FJsonObject> Params;
    FString Id;

    static bool Parse(const FString& JsonString, FMCPJsonRpcRequest& OutRequest)
    {
        TSharedPtr<FJsonObject> JsonObject;
        TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonString);
        if (!FJsonSerializer::Deserialize(Reader, JsonObject) || !JsonObject.IsValid())
            return false;

        OutRequest.Method = JsonObject->GetStringField(TEXT("method"));
        OutRequest.Id = JsonObject->GetStringField(TEXT("id"));

        const TSharedPtr<FJsonObject>* ParamsObj;
        if (JsonObject->TryGetObjectField(TEXT("params"), ParamsObj))
            OutRequest.Params = *ParamsObj;
        else
            OutRequest.Params = MakeShared<FJsonObject>();

        return true;
    }
};

namespace MCPJsonRpc
{
    inline FString CreateSuccessResponse(const FString& Id, TSharedPtr<FJsonObject> Result)
    {
        TSharedPtr<FJsonObject> Response = MakeShared<FJsonObject>();
        Response->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
        Response->SetStringField(TEXT("id"), Id);
        Response->SetObjectField(TEXT("result"), Result.IsValid() ? Result : MakeShared<FJsonObject>());

        FString OutputString;
        TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutputString);
        FJsonSerializer::Serialize(Response.ToSharedRef(), Writer);
        return OutputString;
    }

    inline FString CreateErrorResponse(const FString& Id, int32 Code, const FString& Message, TSharedPtr<FJsonObject> Data = nullptr)
    {
        TSharedPtr<FJsonObject> Error = MakeShared<FJsonObject>();
        Error->SetNumberField(TEXT("code"), Code);
        Error->SetStringField(TEXT("message"), Message);
        if (Data.IsValid())
            Error->SetObjectField(TEXT("data"), Data);

        TSharedPtr<FJsonObject> Response = MakeShared<FJsonObject>();
        Response->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
        Response->SetStringField(TEXT("id"), Id);
        Response->SetObjectField(TEXT("error"), Error);

        FString OutputString;
        TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutputString);
        FJsonSerializer::Serialize(Response.ToSharedRef(), Writer);
        return OutputString;
    }

    inline FString CreatePongResponse()
    {
        return TEXT("{\"jsonrpc\":\"2.0\",\"method\":\"pong\",\"params\":{}}");
    }

    inline TSharedPtr<FJsonObject> SuccessResult(const FString& Message = TEXT(""))
    {
        TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
        Result->SetBoolField(TEXT("success"), true);
        if (!Message.IsEmpty())
            Result->SetStringField(TEXT("message"), Message);
        return Result;
    }
}
