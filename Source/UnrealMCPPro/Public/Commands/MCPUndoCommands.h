#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPUndoCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
