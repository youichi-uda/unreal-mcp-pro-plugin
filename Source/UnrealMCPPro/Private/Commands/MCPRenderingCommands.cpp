#include "Commands/MCPRenderingCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/Engine.h"
#include "ScopedTransaction.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Actor.h"
#include "EditorViewportClient.h"
#include "LevelEditorViewport.h"
#include <stdexcept>

// Helper to set a float console variable safely
static void SetCVarF(const TCHAR* VarName, float Value)
{
    IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(VarName);
    if (CVar) CVar->Set(Value, ECVF_SetByCode);
}

static void SetCVarI(const TCHAR* VarName, int32 Value)
{
    IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(VarName);
    if (CVar) CVar->Set(Value, ECVF_SetByCode);
}

void FMCPRenderingCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // add_post_process_volume
    Router->Register(TEXT("add_post_process_volume"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        FVector Loc(
            GetFloat(Params, TEXT("x"), 0.f),
            GetFloat(Params, TEXT("y"), 0.f),
            GetFloat(Params, TEXT("z"), 0.f));
        const bool    bInfiniteExtent = GetBool  (Params, TEXT("unbound"),     true);
        const float   BlendWeight     = GetFloat  (Params, TEXT("blend_weight"), 1.f);
        const float   BlendRadius     = GetFloat  (Params, TEXT("blend_radius"), 0.f);
        const FString Label           = GetStr    (Params, TEXT("label"),       TEXT("PostProcessVolume"));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddPPV", "MCP Add Post Process Volume"));

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        APostProcessVolume* PPV = World->SpawnActor<APostProcessVolume>(Loc, FRotator::ZeroRotator, SpawnParams);
        if (!PPV) throw std::runtime_error("Failed to spawn PostProcessVolume");

        PPV->bUnbound    = bInfiniteExtent;
        PPV->BlendWeight = BlendWeight;
        PPV->BlendRadius = BlendRadius;
        PPV->SetActorLabel(Label);
        PPV->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), PPV->GetActorLabel());
        Data->SetStringField(TEXT("actor_path"),  PPV->GetPathName());
        Data->SetBoolField  (TEXT("unbound"),     bInfiniteExtent);
        Data->SetNumberField(TEXT("blend_weight"), BlendWeight);
        return SuccessWithData(Data);
    }));

    // set_post_process_settings
    Router->Register(TEXT("set_post_process_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString Label = GetStr(Params, TEXT("label"), TEXT(""));

        // Find the PostProcessVolume
        APostProcessVolume* PPV = nullptr;
        if (!Label.IsEmpty())
        {
            AActor* Actor = FindActor(Label);
            if (!Actor) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Actor not found: %s"), *Label)));
            PPV = Cast<APostProcessVolume>(Actor);
            if (!PPV) throw std::runtime_error("Actor is not a PostProcessVolume");
        }
        else
        {
            // Use the first unbound PPV
            UWorld* World = GetEditorWorld();
            for (TActorIterator<APostProcessVolume> It(World); It; ++It)
            {
                PPV = *It;
                if (PPV->bUnbound) break;
            }
            if (!PPV) throw std::runtime_error("No PostProcessVolume found in level. Use add_post_process_volume first.");
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetPPS", "MCP Set Post Process Settings"));
        PPV->Modify();

        FPostProcessSettings& Settings = PPV->Settings;

        // Exposure
        if (HasParam(Params, TEXT("auto_exposure_bias")))
        {
            Settings.bOverride_AutoExposureBias = true;
            Settings.AutoExposureBias = GetFloat(Params, TEXT("auto_exposure_bias"), 0.f);
        }
        if (HasParam(Params, TEXT("auto_exposure_min_brightness")))
        {
            Settings.bOverride_AutoExposureMinBrightness = true;
            Settings.AutoExposureMinBrightness = GetFloat(Params, TEXT("auto_exposure_min_brightness"), -10.f);
        }
        if (HasParam(Params, TEXT("auto_exposure_max_brightness")))
        {
            Settings.bOverride_AutoExposureMaxBrightness = true;
            Settings.AutoExposureMaxBrightness = GetFloat(Params, TEXT("auto_exposure_max_brightness"), 20.f);
        }

        // Bloom
        if (HasParam(Params, TEXT("bloom_intensity")))
        {
            Settings.bOverride_BloomIntensity = true;
            Settings.BloomIntensity = GetFloat(Params, TEXT("bloom_intensity"), 0.675f);
        }
        if (HasParam(Params, TEXT("bloom_threshold")))
        {
            Settings.bOverride_BloomThreshold = true;
            Settings.BloomThreshold = GetFloat(Params, TEXT("bloom_threshold"), -1.f);
        }

        // Depth of Field
        if (HasParam(Params, TEXT("focal_distance")))
        {
            Settings.bOverride_DepthOfFieldFocalDistance = true;
            Settings.DepthOfFieldFocalDistance = GetFloat(Params, TEXT("focal_distance"), 1000.f);
        }
        if (HasParam(Params, TEXT("dof_fstop")))
        {
            Settings.bOverride_DepthOfFieldFstop = true;
            Settings.DepthOfFieldFstop = GetFloat(Params, TEXT("dof_fstop"), 4.f);
        }

        // Vignette
        if (HasParam(Params, TEXT("vignette_intensity")))
        {
            Settings.bOverride_VignetteIntensity = true;
            Settings.VignetteIntensity = GetFloat(Params, TEXT("vignette_intensity"), 0.4f);
        }

        // Color Grading
        if (HasParam(Params, TEXT("color_saturation")))
        {
            Settings.bOverride_ColorSaturation = true;
            const float S = GetFloat(Params, TEXT("color_saturation"), 1.f);
            Settings.ColorSaturation = FVector4(S, S, S, S);
        }
        if (HasParam(Params, TEXT("color_contrast")))
        {
            Settings.bOverride_ColorContrast = true;
            const float C = GetFloat(Params, TEXT("color_contrast"), 1.f);
            Settings.ColorContrast = FVector4(C, C, C, C);
        }

        // Ambient Occlusion
        if (HasParam(Params, TEXT("ambient_occlusion_intensity")))
        {
            Settings.bOverride_AmbientOcclusionIntensity = true;
            Settings.AmbientOcclusionIntensity = GetFloat(Params, TEXT("ambient_occlusion_intensity"), 0.5f);
        }
        if (HasParam(Params, TEXT("ambient_occlusion_radius")))
        {
            Settings.bOverride_AmbientOcclusionRadius = true;
            Settings.AmbientOcclusionRadius = GetFloat(Params, TEXT("ambient_occlusion_radius"), 40.f);
        }

        // Motion Blur
        if (HasParam(Params, TEXT("motion_blur_amount")))
        {
            Settings.bOverride_MotionBlurAmount = true;
            Settings.MotionBlurAmount = GetFloat(Params, TEXT("motion_blur_amount"), 0.5f);
        }

        PPV->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), PPV->GetActorLabel());
        Data->SetStringField(TEXT("result"),      TEXT("Post process settings updated."));
        return SuccessWithData(Data);
    }));

    // set_nanite_settings
    Router->Register(TEXT("set_nanite_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        // Global Nanite settings via console variables
        if (HasParam(Params, TEXT("enabled")))
        {
            const bool bEnable = GetBool(Params, TEXT("enabled"), true);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Nanite %d"), bEnable ? 1 : 0));
        }
        if (HasParam(Params, TEXT("max_pixels_per_edge")))
        {
            const float PPE = GetFloat(Params, TEXT("max_pixels_per_edge"), 1.f);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Nanite.MaxPixelsPerEdge %f"), PPE));
        }
        if (HasParam(Params, TEXT("tessellation")))
        {
            const bool bTess = GetBool(Params, TEXT("tessellation"), false);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Nanite.Tessellation %d"), bTess ? 1 : 0));
        }

        // Per-mesh Nanite enable on a specific actor
        const FString ActorLabel = GetStr(Params, TEXT("label"), TEXT(""));
        if (!ActorLabel.IsEmpty())
        {
            AActor* Actor = RequireActor(ActorLabel);
            FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetNanite", "MCP Set Nanite Settings"));

            TArray<UActorComponent*> Comps;
            Actor->GetComponents(Comps);
            for (UActorComponent* Comp : Comps)
            {
                if (UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Comp))
                {
                    SMC->Modify();
                    if (HasParam(Params, TEXT("enabled")))
                    {
                        const bool bEnable = GetBool(Params, TEXT("enabled"), true);
                        if (SMC->GetStaticMesh())
                        {
                            SMC->GetStaticMesh()->Modify();
PRAGMA_DISABLE_DEPRECATION_WARNINGS
                            SMC->GetStaticMesh()->NaniteSettings.bEnabled = bEnable;
PRAGMA_ENABLE_DEPRECATION_WARNINGS
                            SMC->GetStaticMesh()->MarkPackageDirty();
                        }
                    }
                }
            }
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("result"), TEXT("Nanite settings applied via console variables."));
        return SuccessWithData(Data);
    }));

    // set_lumen_gi_settings
    Router->Register(TEXT("set_lumen_gi_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        if (HasParam(Params, TEXT("enabled")))
        {
            const bool bEnable = GetBool(Params, TEXT("enabled"), true);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Lumen.Enabled %d"), bEnable ? 1 : 0));
            GEditor->Exec(World, *FString::Printf(TEXT("r.Lumen.GlobalIllumination.Enable %d"), bEnable ? 1 : 0));
        }
        if (HasParam(Params, TEXT("quality")))
        {
            const float Q = GetFloat(Params, TEXT("quality"), 1.f);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Lumen.GlobalIllumination.Quality %f"), Q));
        }
        if (HasParam(Params, TEXT("final_gather_quality")))
        {
            const float FGQ = GetFloat(Params, TEXT("final_gather_quality"), 1.f);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Lumen.Reflections.Quality %f"), FGQ));
        }
        if (HasParam(Params, TEXT("scene_capture_cache_resolution")))
        {
            const float Res = GetFloat(Params, TEXT("scene_capture_cache_resolution"), 1.f);
            SetCVarF(TEXT("r.Lumen.GlobalIllumination.RadianceCacheResolution"), Res);
        }
        if (HasParam(Params, TEXT("max_trace_distance")))
        {
            const float Dist = GetFloat(Params, TEXT("max_trace_distance"), 20000.f);
            SetCVarF(TEXT("r.Lumen.MaxTraceDistance"), Dist);
        }
        if (HasParam(Params, TEXT("hardware_ray_tracing")))
        {
            const bool bHWRT = GetBool(Params, TEXT("hardware_ray_tracing"), false);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Lumen.HardwareRayTracing %d"), bHWRT ? 1 : 0));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("result"), TEXT("Lumen GI settings applied. Check the Output Log for any errors."));
        return SuccessWithData(Data);
    }));

    // set_virtual_shadow_maps
    Router->Register(TEXT("set_virtual_shadow_maps"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        if (HasParam(Params, TEXT("enabled")))
        {
            const bool bEnable = GetBool(Params, TEXT("enabled"), true);
            GEditor->Exec(World, *FString::Printf(TEXT("r.Shadow.Virtual.Enable %d"), bEnable ? 1 : 0));
        }
        if (HasParam(Params, TEXT("resolution_lod_bias")))
        {
            const float Bias = GetFloat(Params, TEXT("resolution_lod_bias"), 0.f);
            SetCVarF(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal"), Bias);
        }
        if (HasParam(Params, TEXT("cache_invalidation_mode")))
        {
            const int32 Mode = GetInt(Params, TEXT("cache_invalidation_mode"), 2);
            SetCVarI(TEXT("r.Shadow.Virtual.Cache.InvalidationBehavior"), Mode);
        }
        if (HasParam(Params, TEXT("max_physical_pages")))
        {
            const int32 Pages = GetInt(Params, TEXT("max_physical_pages"), 4096);
            SetCVarI(TEXT("r.Shadow.Virtual.MaxPhysicalPages"), Pages);
        }
        if (HasParam(Params, TEXT("one_pass_projection")))
        {
            const bool bOnePass = GetBool(Params, TEXT("one_pass_projection"), false);
            SetCVarI(TEXT("r.Shadow.Virtual.OnePassProjection"), bOnePass ? 1 : 0);
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("result"), TEXT("Virtual Shadow Map settings applied via console variables."));
        return SuccessWithData(Data);
    }));

    // set_show_flag
    Router->Register(TEXT("set_show_flag"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString FlagName = GetStr(Params, TEXT("flag"),  TEXT(""));
        const bool    bEnabled = GetBool(Params, TEXT("enabled"), true);

        if (FlagName.IsEmpty()) throw std::runtime_error("flag is required (e.g. 'PostProcessing', 'Bloom', 'AO', 'ScreenSpaceReflections')");

        // Apply to all visible viewport clients
        for (FEditorViewportClient* Client : GEditor->GetAllViewportClients())
        {
            if (!Client) continue;
            FEngineShowFlags& ShowFlags = Client->EngineShowFlags;

            // Map flag names to ShowFlags setters
            bool bFound = true;
            if      (FlagName == TEXT("PostProcessing"))           ShowFlags.SetPostProcessing(bEnabled);
            else if (FlagName == TEXT("Bloom"))                    ShowFlags.SetBloom(bEnabled);
            else if (FlagName == TEXT("AmbientOcclusion") ||
                     FlagName == TEXT("AO"))                       ShowFlags.SetAmbientOcclusion(bEnabled);
            else if (FlagName == TEXT("ScreenSpaceReflections") ||
                     FlagName == TEXT("SSR"))                      ShowFlags.SetScreenSpaceReflections(bEnabled);
            else if (FlagName == TEXT("Fog"))                      ShowFlags.SetFog(bEnabled);
            // AtmosphericFog show flag removed in UE 5.7
            else if (FlagName == TEXT("DynamicShadows") ||
                     FlagName == TEXT("Shadows"))                  ShowFlags.SetDynamicShadows(bEnabled);
            else if (FlagName == TEXT("ContactShadows"))           ShowFlags.SetContactShadows(bEnabled);
            else if (FlagName == TEXT("MotionBlur"))               ShowFlags.SetMotionBlur(bEnabled);
            else if (FlagName == TEXT("AntiAliasing") ||
                     FlagName == TEXT("AA"))                       ShowFlags.SetAntiAliasing(bEnabled);
            else if (FlagName == TEXT("Decals"))                   ShowFlags.SetDecals(bEnabled);
            else if (FlagName == TEXT("Particles"))                ShowFlags.SetParticles(bEnabled);
            else if (FlagName == TEXT("StaticMeshes"))             ShowFlags.SetStaticMeshes(bEnabled);
            else if (FlagName == TEXT("SkeletalMeshes"))           ShowFlags.SetSkeletalMeshes(bEnabled);
            else if (FlagName == TEXT("Terrain"))                  ShowFlags.SetLandscape(bEnabled);
            else if (FlagName == TEXT("BSP"))                      ShowFlags.SetBSP(bEnabled);
            else if (FlagName == TEXT("Paper2DSprites"))           ShowFlags.SetPaper2DSprites(bEnabled);
            else if (FlagName == TEXT("Lighting"))                 ShowFlags.SetLighting(bEnabled);
            else if (FlagName == TEXT("GlobalIllumination"))       ShowFlags.SetGlobalIllumination(bEnabled);
            else if (FlagName == TEXT("Wireframe"))                ShowFlags.SetWireframe(bEnabled);
            else if (FlagName == TEXT("Brush"))                    ShowFlags.SetBrushes(bEnabled);
            else if (FlagName == TEXT("Navigation"))               ShowFlags.SetNavigation(bEnabled);
            else
            {
                bFound = false;
            }

            if (!bFound)
            {
                // Try via console command with ShowFlag prefix
                UWorld* World = GetEditorWorld();
                GEditor->Exec(World, *FString::Printf(TEXT("ShowFlag.%s %d"), *FlagName, bEnabled ? 1 : 0));
            }

            Client->Invalidate();
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("flag"),    FlagName);
        Data->SetBoolField  (TEXT("enabled"), bEnabled);
        return SuccessWithData(Data);
    }));
}
