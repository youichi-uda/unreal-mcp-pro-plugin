#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPActorCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
