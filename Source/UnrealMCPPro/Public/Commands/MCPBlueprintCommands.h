#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPBlueprintCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
