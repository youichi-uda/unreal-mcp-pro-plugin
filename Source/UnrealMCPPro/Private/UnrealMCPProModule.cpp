#include "UnrealMCPProModule.h"
#include "MCPWebSocketClient.h"
#include "MCPCommandRouter.h"
#include "Editor/EditorPerformanceSettings.h"
#include "Commands/MCPProjectCommands.h"
#include "Commands/MCPLevelCommands.h"
#include "Commands/MCPActorCommands.h"
#include "Commands/MCPComponentCommands.h"
#include "Commands/MCPTransformCommands.h"
#include "Commands/MCPEditorCommands.h"
#include "Commands/MCPBlueprintCommands.h"
#include "Commands/MCPMaterialCommands.h"
#include "Commands/MCPMaterialEditorCommands.h"
#include "Commands/MCPStaticMeshCommands.h"
#include "Commands/MCPSkeletalMeshCommands.h"
#include "Commands/MCPLightingCommands.h"
#include "Commands/MCPPhysicsCommands.h"
#include "Commands/MCPLandscapeCommands.h"
#include "Commands/MCPFoliageCommands.h"
#include "Commands/MCPNiagaraCommands.h"
#include "Commands/MCPSequencerCommands.h"
#include "Commands/MCPAnimationCommands.h"
#include "Commands/MCPAudioCommands.h"
#include "Commands/MCPAICommands.h"
#include "Commands/MCPNavigationCommands.h"
#include "Commands/MCPPCGCommands.h"
#include "Commands/MCPUICommands.h"
#include "Commands/MCPInputCommands.h"
#include "Commands/MCPAssetCommands.h"
#include "Commands/MCPPythonCommands.h"
#include "Commands/MCPBuildCommands.h"
#include "Commands/MCPViewportCommands.h"
#include "Commands/MCPDebugCommands.h"
#include "Commands/MCPOptimizationCommands.h"
#include "Commands/MCPWorldPartitionCommands.h"
#include "Commands/MCPDataAssetCommands.h"
#include "Commands/MCPGameplayCommands.h"
#include "Commands/MCPRenderingCommands.h"
#include "Commands/MCPBatchCommands.h"
#include "Commands/MCPTestingCommands.h"
#include "Commands/MCPSourceControlCommands.h"
#include "Commands/MCPPluginCommands.h"
#include "Commands/MCPUndoCommands.h"

#define LOCTEXT_NAMESPACE "FUnrealMCPProModule"

void FUnrealMCPProModule::StartupModule()
{
    CommandRouter = MakeShared<FMCPCommandRouter>();

    // Register all command handlers
    FMCPProjectCommands::Register(CommandRouter.ToSharedRef());
    FMCPLevelCommands::Register(CommandRouter.ToSharedRef());
    FMCPActorCommands::Register(CommandRouter.ToSharedRef());
    FMCPComponentCommands::Register(CommandRouter.ToSharedRef());
    FMCPTransformCommands::Register(CommandRouter.ToSharedRef());
    FMCPEditorCommands::Register(CommandRouter.ToSharedRef());
    FMCPBlueprintCommands::Register(CommandRouter.ToSharedRef());
    FMCPMaterialCommands::Register(CommandRouter.ToSharedRef());
    FMCPMaterialEditorCommands::Register(CommandRouter.ToSharedRef());
    FMCPStaticMeshCommands::Register(CommandRouter.ToSharedRef());
    FMCPSkeletalMeshCommands::Register(CommandRouter.ToSharedRef());
    FMCPLightingCommands::Register(CommandRouter.ToSharedRef());
    FMCPPhysicsCommands::Register(CommandRouter.ToSharedRef());
    FMCPLandscapeCommands::Register(CommandRouter.ToSharedRef());
    FMCPFoliageCommands::Register(CommandRouter.ToSharedRef());
    FMCPNiagaraCommands::Register(CommandRouter.ToSharedRef());
    FMCPSequencerCommands::Register(CommandRouter.ToSharedRef());
    FMCPAnimationCommands::Register(CommandRouter.ToSharedRef());
    FMCPAudioCommands::Register(CommandRouter.ToSharedRef());
    FMCPAICommands::Register(CommandRouter.ToSharedRef());
    FMCPNavigationCommands::Register(CommandRouter.ToSharedRef());
    FMCPPCGCommands::Register(CommandRouter.ToSharedRef());
    FMCPUICommands::Register(CommandRouter.ToSharedRef());
    FMCPInputCommands::Register(CommandRouter.ToSharedRef());
    FMCPAssetCommands::Register(CommandRouter.ToSharedRef());
    FMCPPythonCommands::Register(CommandRouter.ToSharedRef());
    FMCPBuildCommands::Register(CommandRouter.ToSharedRef());
    FMCPViewportCommands::Register(CommandRouter.ToSharedRef());
    FMCPDebugCommands::Register(CommandRouter.ToSharedRef());
    FMCPOptimizationCommands::Register(CommandRouter.ToSharedRef());
    FMCPWorldPartitionCommands::Register(CommandRouter.ToSharedRef());
    FMCPDataAssetCommands::Register(CommandRouter.ToSharedRef());
    FMCPGameplayCommands::Register(CommandRouter.ToSharedRef());
    FMCPRenderingCommands::Register(CommandRouter.ToSharedRef());
    FMCPBatchCommands::Register(CommandRouter.ToSharedRef());
    FMCPTestingCommands::Register(CommandRouter.ToSharedRef());
    FMCPSourceControlCommands::Register(CommandRouter.ToSharedRef());
    FMCPPluginCommands::Register(CommandRouter.ToSharedRef());
    FMCPUndoCommands::Register(CommandRouter.ToSharedRef());

    UE_LOG(LogTemp, Log, TEXT("[MCP] Registered %d command handlers"), CommandRouter->GetHandlerCount());

    // The AI drives the editor while another window (terminal, chat) has focus. With the default
    // "Use Less CPU when in Background" the editor ticks a few times per second, which makes
    // every command, viewport capture and PIE crawl. Turn it off for this session only (not saved).
    if (UEditorPerformanceSettings* Perf = GetMutableDefault<UEditorPerformanceSettings>())
    {
        if (Perf->bThrottleCPUWhenNotForeground)
        {
            Perf->bThrottleCPUWhenNotForeground = false;
            UE_LOG(LogTemp, Log, TEXT("[MCP] Disabled 'Use Less CPU when in Background' for this session so MCP commands run at full speed"));
        }
    }

    WebSocketClient = MakeShared<FMCPWebSocketClient>(CommandRouter.ToSharedRef());
    WebSocketClient->Start();

    UE_LOG(LogTemp, Log, TEXT("[MCP] UnrealMCPPro plugin started"));
}

void FUnrealMCPProModule::ShutdownModule()
{
    if (WebSocketClient.IsValid())
    {
        WebSocketClient->Stop();
        WebSocketClient.Reset();
    }
    FMCPTestingCommands::Shutdown();
    FMCPEditorCommands::Shutdown();
    CommandRouter.Reset();

    UE_LOG(LogTemp, Log, TEXT("[MCP] UnrealMCPPro plugin shut down"));
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FUnrealMCPProModule, UnrealMCPPro)
