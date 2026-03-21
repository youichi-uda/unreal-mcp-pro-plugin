#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPPythonCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
