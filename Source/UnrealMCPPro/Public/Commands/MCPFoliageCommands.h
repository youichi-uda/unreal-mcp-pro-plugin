#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPFoliageCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
