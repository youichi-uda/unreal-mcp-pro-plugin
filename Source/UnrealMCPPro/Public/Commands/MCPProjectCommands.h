#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPProjectCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
