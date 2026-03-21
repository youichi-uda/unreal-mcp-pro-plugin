#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPSkeletalMeshCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
