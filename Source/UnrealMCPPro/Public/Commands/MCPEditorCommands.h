#pragma once
#include "Commands/MCPBaseCommand.h"

class FMCPEditorCommands : public FMCPBaseCommand
{
public:
    static void Register(TSharedRef<FMCPCommandRouter> Router);

    /** Call right after RequestPlaySession(): the game of that session keeps running while Slate wants to be responsive. */
    static void KeepRequestedPlaySessionTicking();
    static void Shutdown();
};
