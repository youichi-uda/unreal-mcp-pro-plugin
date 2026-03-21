#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPLevelCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
