#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPStaticMeshCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
