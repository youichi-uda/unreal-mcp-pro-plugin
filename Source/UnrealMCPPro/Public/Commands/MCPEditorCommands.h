#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPEditorCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);

    /** Call right before RequestPlaySession(): the game of that session keeps running while Slate wants to be responsive. */
    static void KeepNextPlaySessionTicking();
    static void Shutdown();
};
