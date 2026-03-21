#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPOptimizationCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
