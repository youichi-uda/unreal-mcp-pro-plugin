#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPNiagaraCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
