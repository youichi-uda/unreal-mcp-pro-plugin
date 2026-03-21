#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPBatchCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
