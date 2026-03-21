#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPMaterialCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
