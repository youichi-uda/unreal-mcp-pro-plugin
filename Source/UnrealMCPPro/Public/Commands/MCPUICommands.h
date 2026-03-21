#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPUICommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
