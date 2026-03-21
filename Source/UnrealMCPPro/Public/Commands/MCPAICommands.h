#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPAICommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
