#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPTransformCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
