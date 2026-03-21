#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPLightingCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
