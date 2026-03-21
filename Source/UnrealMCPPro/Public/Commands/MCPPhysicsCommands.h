#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPPhysicsCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
