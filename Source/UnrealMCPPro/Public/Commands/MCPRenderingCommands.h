#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPRenderingCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
