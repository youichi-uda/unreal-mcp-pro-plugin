#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPSequencerCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
