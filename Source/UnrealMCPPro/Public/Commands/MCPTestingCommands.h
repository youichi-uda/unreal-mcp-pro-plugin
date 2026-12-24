#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPTestingCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
    /** Ends a test that still runs. Call it before the module goes. */
    static void Shutdown();
};
