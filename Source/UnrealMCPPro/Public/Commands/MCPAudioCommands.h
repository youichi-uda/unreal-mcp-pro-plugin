#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPAudioCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
