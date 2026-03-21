#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPPluginCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
