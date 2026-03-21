#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPComponentCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
