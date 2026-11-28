#include "Commands/MCPViewportCommands.h"
#include "MCPCommandRouter.h"
#include "MCPTypeParser.h"
#include "Editor.h"
#include "UnrealEdGlobals.h"
#include "Editor/UnrealEdEngine.h"
#include "EditorViewportClient.h"
#include "LevelEditorViewport.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Slate/SceneViewport.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/Base64.h"
#include "ImageUtils.h"
#include "HighResScreenshot.h"
#include "ScopedTransaction.h"
#include "Misc/ScopeExit.h"
#include <stdexcept>
#include "RenderingThread.h"

// Helper to get (or find) the active level viewport client
static FLevelEditorViewportClient* GetActiveViewportClient()
{
    FLevelEditorViewportClient* VC = GCurrentLevelEditingViewportClient;
    if (!VC && GEditor)
    {
        for (FLevelEditorViewportClient* Candidate : GEditor->GetLevelViewportClients())
        {
            if (Candidate)
            {
                VC = Candidate;
                break;
            }
        }
    }
    return VC;
}

// Map view mode string to EViewModeIndex
static EViewModeIndex ParseViewMode(const FString& Mode)
{
    if (Mode == TEXT("Lit"))            return VMI_Lit;
    if (Mode == TEXT("Unlit"))          return VMI_Unlit;
    if (Mode == TEXT("Wireframe"))      return VMI_BrushWireframe;
    if (Mode == TEXT("DetailLighting")) return VMI_Lit_DetailLighting;
    if (Mode == TEXT("LightingOnly"))   return VMI_LightingOnly;
    if (Mode == TEXT("PathTracing"))    return VMI_PathTracing;
    // Fallback: try lit
    return VMI_Lit;
}

static FString ViewModeToString(EViewModeIndex Mode)
{
    switch (Mode)
    {
        case VMI_Lit:               return TEXT("Lit");
        case VMI_Unlit:             return TEXT("Unlit");
        case VMI_BrushWireframe:
        case VMI_Wireframe:         return TEXT("Wireframe");
        case VMI_Lit_DetailLighting:return TEXT("DetailLighting");
        case VMI_LightingOnly:      return TEXT("LightingOnly");
        case VMI_PathTracing:       return TEXT("PathTracing");
        default:                    return TEXT("Unknown");
    }
}

void FMCPViewportCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_viewport_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_viewport_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        FLevelEditorViewportClient* VC = GetActiveViewportClient();
        if (!VC) throw std::runtime_error("No active viewport client found");

        const FVector   CamLoc = VC->GetViewLocation();
        const FRotator  CamRot = VC->GetViewRotation();
        const float     FOV    = VC->ViewFOV;
        const EViewModeIndex VM = VC->GetViewMode();

        // Viewport size
        int32 VPWidth  = 0;
        int32 VPHeight = 0;
        if (FViewport* VP = VC->Viewport)
        {
            VPWidth  = VP->GetSizeXY().X;
            VPHeight = VP->GetSizeXY().Y;
        }

        TSharedPtr<FJsonObject> CamLocObj = MakeShared<FJsonObject>();
        CamLocObj->SetNumberField(TEXT("x"), CamLoc.X);
        CamLocObj->SetNumberField(TEXT("y"), CamLoc.Y);
        CamLocObj->SetNumberField(TEXT("z"), CamLoc.Z);

        TSharedPtr<FJsonObject> CamRotObj = MakeShared<FJsonObject>();
        CamRotObj->SetNumberField(TEXT("pitch"), CamRot.Pitch);
        CamRotObj->SetNumberField(TEXT("yaw"),   CamRot.Yaw);
        CamRotObj->SetNumberField(TEXT("roll"),  CamRot.Roll);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetObjectField(TEXT("camera_location"), CamLocObj);
        Data->SetObjectField(TEXT("camera_rotation"), CamRotObj);
        Data->SetNumberField(TEXT("fov"),             FOV);
        Data->SetNumberField(TEXT("viewport_width"),  (double)VPWidth);
        Data->SetNumberField(TEXT("viewport_height"), (double)VPHeight);
        Data->SetStringField(TEXT("view_mode"),       ViewModeToString(VM));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_viewport_camera
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_viewport_camera"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        FLevelEditorViewportClient* VC = GetActiveViewportClient();
        if (!VC) throw std::runtime_error("No active viewport client found");

        // TS sends location as "x,y,z" string and rotation as "pitch,yaw,roll" string
        const FString LocStr = GetStr(Params, TEXT("location"), TEXT(""));
        const FString RotStr = GetStr(Params, TEXT("rotation"), TEXT(""));

        FVector  NewLoc = VC->GetViewLocation();
        FRotator NewRot = VC->GetViewRotation();

        if (!LocStr.IsEmpty())
        {
            NewLoc = MCPTypeParser::ParseVector(LocStr);
        }
        else
        {
            // Accept individual floats as fallback
            NewLoc.X = GetFloat(Params, TEXT("x"), NewLoc.X);
            NewLoc.Y = GetFloat(Params, TEXT("y"), NewLoc.Y);
            NewLoc.Z = GetFloat(Params, TEXT("z"), NewLoc.Z);
        }

        if (!RotStr.IsEmpty())
        {
            NewRot = MCPTypeParser::ParseRotator(RotStr);
        }
        else
        {
            NewRot.Pitch = GetFloat(Params, TEXT("pitch"), NewRot.Pitch);
            NewRot.Yaw   = GetFloat(Params, TEXT("yaw"),   NewRot.Yaw);
            NewRot.Roll  = GetFloat(Params, TEXT("roll"),  NewRot.Roll);
        }

        VC->SetViewLocation(NewLoc);
        VC->SetViewRotation(NewRot);
        VC->Invalidate();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetNumberField(TEXT("x"),     NewLoc.X);
        Data->SetNumberField(TEXT("y"),     NewLoc.Y);
        Data->SetNumberField(TEXT("z"),     NewLoc.Z);
        Data->SetNumberField(TEXT("pitch"), NewRot.Pitch);
        Data->SetNumberField(TEXT("yaw"),   NewRot.Yaw);
        Data->SetNumberField(TEXT("roll"),  NewRot.Roll);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_view_mode
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_view_mode"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        FLevelEditorViewportClient* VC = GetActiveViewportClient();
        if (!VC) throw std::runtime_error("No active viewport client found");

        const FString ModeStr = GetStr(Params, TEXT("mode"), TEXT("Lit"));
        const EViewModeIndex VM = ParseViewMode(ModeStr);

        VC->SetViewMode(VM);
        VC->Invalidate();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("view_mode"), ViewModeToString(VM));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // focus_on_actor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("focus_on_actor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor is null");

        const FString Label = GetStr(Params, TEXT("label"), TEXT(""));
        if (Label.IsEmpty()) throw std::runtime_error("label is required");

        AActor* Actor = FindActor(Label);
        if (!Actor)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Actor not found: %s"), *Label)));

        // Select the actor so MoveViewportCamerasToActor works correctly
        GEditor->SelectNone(false, false, false);
        GEditor->SelectActor(Actor, true, true, true);

        // Move all viewport cameras to focus on this actor
        TArray<AActor*> ActorArr;
        ActorArr.Add(Actor);
        GEditor->MoveViewportCamerasToActor(ActorArr, /*bActiveViewportOnly=*/false);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), Actor->GetActorLabel());

        const FVector Loc = Actor->GetActorLocation();
        Data->SetNumberField(TEXT("x"), Loc.X);
        Data->SetNumberField(TEXT("y"), Loc.Y);
        Data->SetNumberField(TEXT("z"), Loc.Z);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // capture_viewport
    // -------------------------------------------------------------------------
    Router->Register(TEXT("capture_viewport"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        // During Play In Editor capture what the player sees; otherwise the level viewport.
        FLevelEditorViewportClient* VC = nullptr;
        FViewport* Viewport = (GEditor && GEditor->PlayWorld) ? GEditor->GetPIEViewport() : nullptr;
        const bool bPIE = Viewport != nullptr;
        if (!Viewport)
        {
            VC = GetActiveViewportClient();
            if (!VC) throw std::runtime_error("No active viewport client found");
            Viewport = VC->Viewport;
        }
        if (!Viewport) throw std::runtime_error("Viewport is null");

        // game_view (default true) hides editor icons, gizmos and collision wireframes
        const bool bGameView = GetBool(Params, TEXT("game_view"), true);
        const bool bPrevGameView = VC ? VC->IsInGameView() : false;
        if (VC && bGameView != bPrevGameView) VC->SetGameView(bGameView);
        ON_SCOPE_EXIT { if (VC && VC->IsInGameView() != bPrevGameView) VC->SetGameView(bPrevGameView); };

        // Determine output filename
        FString Filename = GetStr(Params, TEXT("filename"), TEXT(""));
        if (Filename.IsEmpty())
        {
            const FString Timestamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
            Filename = FString::Printf(TEXT("MCPCapture_%s.png"), *Timestamp);
        }

        // Ensure it ends with .png
        if (!Filename.EndsWith(TEXT(".png")))
            Filename += TEXT(".png");

        // Resolve to Saved/Screenshots directory
        const FString SaveDir = FPaths::ProjectSavedDir() / TEXT("Screenshots");
        IPlatformFile& PF = FPlatformFileManager::Get().GetPlatformFile();
        if (!PF.DirectoryExists(*SaveDir))
            PF.CreateDirectoryTree(*SaveDir);

        const FString FilePath = FPaths::ConvertRelativePathToFull(SaveDir / Filename);

        // Render a fresh frame so the capture reflects the latest edits
        if (VC) VC->Invalidate();
        Viewport->Draw();
        FlushRenderingCommands();

        // Read pixels from the viewport
        TArray<FColor> Pixels;
        const int32 VPWidth  = Viewport->GetSizeXY().X;
        const int32 VPHeight = Viewport->GetSizeXY().Y;

        if (VPWidth <= 0 || VPHeight <= 0)
            throw std::runtime_error("Viewport has zero size");

        Viewport->ReadPixels(Pixels);

        if (Pixels.Num() != VPWidth * VPHeight)
            throw std::runtime_error("ReadPixels returned unexpected number of pixels");

        // Fix alpha (ReadPixels may leave alpha as 0)
        for (FColor& Pixel : Pixels)
            Pixel.A = 255;

        // Optional resize to caller-specified dimensions
        // width/height: exact size; only one of them keeps the aspect ratio;
        // neither: downscale to at most max_width (default 1280) for a compact image
        int32 ReqWidth  = GetInt(Params, TEXT("width"),  0);
        int32 ReqHeight = GetInt(Params, TEXT("height"), 0);
        if (ReqWidth > 0 && ReqHeight <= 0) ReqHeight = FMath::Max(1, FMath::RoundToInt((double)ReqWidth * VPHeight / VPWidth));
        else if (ReqHeight > 0 && ReqWidth <= 0) ReqWidth = FMath::Max(1, FMath::RoundToInt((double)ReqHeight * VPWidth / VPHeight));
        else if (ReqWidth <= 0 && ReqHeight <= 0)
        {
            const int32 MaxW = GetInt(Params, TEXT("max_width"), 1280);
            if (MaxW > 0 && VPWidth > MaxW)
            {
                ReqWidth = MaxW;
                ReqHeight = FMath::Max(1, FMath::RoundToInt((double)MaxW * VPHeight / VPWidth));
            }
        }
        int32 OutWidth  = VPWidth;
        int32 OutHeight = VPHeight;
        TArray<FColor> OutPixels = MoveTemp(Pixels);
        if (ReqWidth > 0 && ReqHeight > 0 && (ReqWidth != VPWidth || ReqHeight != VPHeight))
        {
            TArray<FColor> Resized;
            Resized.SetNumUninitialized(ReqWidth * ReqHeight);
            FImageUtils::ImageResize(VPWidth, VPHeight, OutPixels, ReqWidth, ReqHeight, Resized, /*bLinearSpace=*/false);
            OutPixels = MoveTemp(Resized);
            OutWidth  = ReqWidth;
            OutHeight = ReqHeight;
        }

        // Compress to PNG
        TArray<uint8> PngData;
        FImageUtils::ThumbnailCompressImageArray(OutWidth, OutHeight, OutPixels, PngData);

        if (!FFileHelper::SaveArrayToFile(PngData, *FilePath))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to save screenshot to: %s"), *FilePath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("file_path"), FilePath);
        Data->SetStringField(TEXT("source"), bPIE ? TEXT("pie") : (bGameView ? TEXT("level_viewport_game_view") : TEXT("level_viewport")));
        Data->SetNumberField(TEXT("width"),     (double)OutWidth);
        Data->SetNumberField(TEXT("height"),    (double)OutHeight);
        Data->SetNumberField(TEXT("file_size"), (double)PngData.Num());
        return SuccessWithData(Data);
    }));
}
