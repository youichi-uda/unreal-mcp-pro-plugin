#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPWorldPartitionCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
