#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPPCGCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
