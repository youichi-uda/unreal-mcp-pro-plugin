#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleManager.h"

class FMCPWebSocketClient;
class FMCPCommandRouter;

class FUnrealMCPProModule : public IModuleInterface
{
public:
    virtual void StartupModule() override;
    virtual void ShutdownModule() override;

private:
    TSharedPtr<FMCPCommandRouter> CommandRouter;
    TSharedPtr<FMCPWebSocketClient> WebSocketClient;
};
