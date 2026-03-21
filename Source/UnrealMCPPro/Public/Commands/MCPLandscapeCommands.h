#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPLandscapeCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
