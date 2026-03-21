#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPGameplayCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
