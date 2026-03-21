#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPSourceControlCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
