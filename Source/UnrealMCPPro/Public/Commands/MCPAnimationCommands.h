#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPAnimationCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
