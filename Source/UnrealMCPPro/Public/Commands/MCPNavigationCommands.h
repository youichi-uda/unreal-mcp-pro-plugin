#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPNavigationCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
