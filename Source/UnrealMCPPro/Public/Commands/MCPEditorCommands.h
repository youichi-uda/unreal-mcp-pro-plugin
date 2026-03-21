#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPEditorCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
