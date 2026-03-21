#pragma once

#include "CoreMinimal.h"
#include "MCPJsonRpc.h"

DECLARE_DELEGATE_RetVal_OneParam(TSharedPtr<FJsonObject>, FMCPCommandHandler, const TSharedPtr<FJsonObject>& /* Params */);

class FMCPCommandRouter
{
public:
    void Register(const FString& Method, FMCPCommandHandler Handler);
    FString Dispatch(const FMCPJsonRpcRequest& Request);
    int32 GetHandlerCount() const { return Handlers.Num(); }

private:
    TMap<FString, FMCPCommandHandler> Handlers;
};
