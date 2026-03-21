#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPAssetCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
