#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPViewportCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
