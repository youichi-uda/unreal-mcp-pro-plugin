#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPMaterialEditorCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);
};
