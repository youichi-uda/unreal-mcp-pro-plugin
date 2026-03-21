#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPInputCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
