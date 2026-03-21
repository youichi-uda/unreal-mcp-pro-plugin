#include "MCPCommandRouter.h"

void FMCPCommandRouter::Register(const FString& Method, FMCPCommandHandler Handler)
{
    Handlers.Add(Method, Handler);
}

FString FMCPCommandRouter::Dispatch(const FMCPJsonRpcRequest& Request)
{
    FMCPCommandHandler* Handler = Handlers.Find(Request.Method);
    if (!Handler)
    {
        return MCPJsonRpc::CreateErrorResponse(Request.Id, -32601,
            FString::Printf(TEXT("Method not found: %s"), *Request.Method));
    }

    try
    {
        TSharedPtr<FJsonObject> Result = Handler->Execute(Request.Params);
        return MCPJsonRpc::CreateSuccessResponse(Request.Id, Result);
    }
    catch (const std::exception& Ex)
    {
        return MCPJsonRpc::CreateErrorResponse(Request.Id, -32000,
            FString(UTF8_TO_TCHAR(Ex.what())));
    }
}
