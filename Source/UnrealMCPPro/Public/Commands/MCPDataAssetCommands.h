#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPDataAssetCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
