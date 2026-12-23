#include "Commands/MCPRenderingCommands.h"
#include "MCPCommandRouter.h"
#include "MCPPropertyUtils.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/Engine.h"
#include "ScopedTransaction.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "EditorViewportClient.h"
#include "LevelEditorViewport.h"
#include <stdexcept>

/** What a settings command did: names that took the value, and names that did not with the reason. */
struct FMCPApplied
{
    TSharedPtr<FJsonObject> Applied = MakeShared<FJsonObject>();
    TSharedPtr<FJsonObject> NotApplied = MakeShared<FJsonObject>();

    /** Same strength as typing it into the console. Reads the value back: a variable can be missing, read-only or clamped. */
    void CVar(const TCHAR* Name, float Value)
    {
        IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name);
        if (!Var) { NotApplied->SetStringField(Name, TEXT("this engine version has no such console variable")); return; }
        Var->Set(*FString::SanitizeFloat(Value, 0), ECVF_SetByConsole);
        if (FMath::IsNearlyEqual(Var->GetFloat(), Value, 1.e-3f)) Applied->SetNumberField(Name, Value);
        else NotApplied->SetStringField(Name, FString::Printf(TEXT("the console variable stayed at %s"), *Var->GetString()));
    }

    TSharedPtr<FJsonObject> Report() const
    {
        if (!Applied->Values.Num())
        {
            FString Why;
            for (const auto& P : NotApplied->Values) Why += FString::Printf(TEXT(" %s: %s."), *FString(*P.Key), *P.Value->AsString());
            throw std::runtime_error(TCHAR_TO_UTF8(*(Why.IsEmpty() ? FString(TEXT("No setting was given")) : TEXT("Nothing was applied.") + Why)));
        }
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetObjectField(TEXT("applied"), Applied);
        if (NotApplied->Values.Num()) Data->SetObjectField(TEXT("not_applied"), NotApplied);
        Data->SetStringField(TEXT("note"), TEXT("Console variables (r.*) last until the editor closes; a PostProcessVolume is saved with the level"));
        return Data;
    }
};

/** Lumen has no console variables for quality and distance: they belong to the post process settings. */
static void SetOnUnboundVolume(UWorld* World, FMCPApplied& Out, const TCHAR* Name, float Value, TFunctionRef<void(FPostProcessSettings&, float)> Set)
{
    APostProcessVolume* Best = nullptr;
    for (TActorIterator<APostProcessVolume> It(World); It; ++It)
        if (It->bUnbound && It->bEnabled && (!Best || It->Priority > Best->Priority)) Best = *It;
    if (!Best) { Out.NotApplied->SetStringField(Name, TEXT("it is a setting of a PostProcessVolume, and the level has no unbound one: call add_post_process_volume first")); return; }
    Best->Modify();
    Set(Best->Settings, Value);
    Best->MarkPackageDirty();
    Out.Applied->SetStringField(Name, FString::Printf(TEXT("%s on %s"), *FString::SanitizeFloat(Value), *Best->GetActorLabel()));
}

static void SetLumenQuality(UWorld* World, FMCPApplied& Out, float Q)
{
    SetOnUnboundVolume(World, Out, TEXT("LumenSceneLightingQuality"), Q, [](FPostProcessSettings& S, float V) { S.bOverride_LumenSceneLightingQuality = true; S.LumenSceneLightingQuality = V; });
    SetOnUnboundVolume(World, Out, TEXT("LumenFinalGatherQuality"),   Q, [](FPostProcessSettings& S, float V) { S.bOverride_LumenFinalGatherQuality = true;   S.LumenFinalGatherQuality = V; });
}

/** The method is what a view uses unless a volume overrides it (0 none, 1 Lumen, 2 screen space); Allow switches Lumen off everywhere. */
static void SetLumenGI(FMCPApplied& Out, bool bOn)
{
    if (bOn) Out.CVar(TEXT("r.DynamicGlobalIlluminationMethod"), 1);
    Out.CVar(TEXT("r.Lumen.DiffuseIndirect.Allow"), bOn ? 1 : 0);
}

static void SetLumenReflections(FMCPApplied& Out, bool bOn)
{
    if (bOn) Out.CVar(TEXT("r.ReflectionMethod"), 1);
    Out.CVar(TEXT("r.Lumen.Reflections.Allow"), bOn ? 1 : 0);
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
        const FVector Extent(GetFloat(Params, TEXT("extent_x"), 100.f), GetFloat(Params, TEXT("extent_y"), 100.f), GetFloat(Params, TEXT("extent_z"), 100.f));
        if (Extent.X <= 0 || Extent.Y <= 0 || Extent.Z <= 0)
            throw std::runtime_error("The extent must be greater than 0 on every axis");
        const float   BlendRadius     = GetFloat  (Params, TEXT("blend_radius"), 0.f);
        const FString Label           = GetStr    (Params, TEXT("label"),       TEXT("PostProcessVolume"));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddPPV", "MCP Add Post Process Volume"));

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        APostProcessVolume* PPV = World->SpawnActor<APostProcessVolume>(Loc, FRotator::ZeroRotator, SpawnParams);
        if (!PPV) throw std::runtime_error("Failed to spawn PostProcessVolume");

        MCPPropertyUtils::FinishSpawn(PPV, FTransform(Loc), Extent);
        PPV->bUnbound    = bInfiniteExtent;
        PPV->BlendWeight = BlendWeight;
        PPV->BlendRadius = BlendRadius;
        PPV->SetActorLabel(Label);
        PPV->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), PPV->GetActorLabel());
        Data->SetStringField(TEXT("actor_path"),  PPV->GetPathName());
        Data->SetBoolField  (TEXT("unbound"),     bInfiniteExtent);
        Data->SetStringField(TEXT("size"),        Text(PPV->GetComponentsBoundingBox(true).GetSize()));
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

        const FString ActorLabel = GetStr(Params, TEXT("label"), TEXT(""));
        if (ActorLabel.IsEmpty())
        {
            // The whole editor, by console variables
            FMCPApplied Out;
            if (HasParam(Params, TEXT("enabled")))             Out.CVar(TEXT("r.Nanite"), GetBool(Params, TEXT("enabled"), true) ? 1 : 0);
            if (HasParam(Params, TEXT("max_pixels_per_edge"))) Out.CVar(TEXT("r.Nanite.MaxPixelsPerEdge"), GetFloat(Params, TEXT("max_pixels_per_edge"), 1.f));
            if (HasParam(Params, TEXT("tessellation")))        Out.CVar(TEXT("r.Nanite.Tessellation"), GetBool(Params, TEXT("tessellation"), false) ? 1 : 0);
            return SuccessWithData(Out.Report());
        }

        // The meshes of one actor
        AActor* Actor = RequireActor(ActorLabel);
        if (HasParam(Params, TEXT("max_pixels_per_edge")) || HasParam(Params, TEXT("tessellation")))
            throw std::runtime_error("max_pixels_per_edge and tessellation belong to the whole editor: call again for them without label. Nothing was changed");
        if (!HasParam(Params, TEXT("enabled"))) throw std::runtime_error("enabled is required with label");
        const bool bEnable = GetBool(Params, TEXT("enabled"), true);

        TSet<UStaticMesh*> Meshes;
        TInlineComponentArray<UStaticMeshComponent*> Comps(Actor);
        for (UStaticMeshComponent* SMC : Comps)
            if (SMC && SMC->GetStaticMesh()) Meshes.Add(SMC->GetStaticMesh());
        if (Meshes.Num() == 0) throw std::runtime_error("The actor has no static mesh");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetNanite", "MCP Set Nanite Settings"));
        TArray<TSharedPtr<FJsonValue>> Changed, Already;
        for (UStaticMesh* Mesh : Meshes)
        {
            FMeshNaniteSettings Settings = Mesh->GetNaniteSettings();
            const TSharedPtr<FJsonValue> Path = MakeShared<FJsonValueString>(Mesh->GetPathName());
            if (static_cast<bool>(Settings.bEnabled) == bEnable) { Already.Add(Path); continue; }
            Mesh->Modify();
            Settings.bEnabled = bEnable;
            Mesh->SetNaniteSettings(Settings);
            Mesh->NotifyNaniteSettingsChanged(); // rebuilds the mesh
            Mesh->MarkPackageDirty();
            Changed.Add(Path);
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("enabled"), bEnable);
        Data->SetArrayField(TEXT("changed_assets"), Changed);
        if (Already.Num()) Data->SetArrayField(TEXT("already_so"), Already);
        Data->SetStringField(TEXT("note"), TEXT("Nanite is a setting of the mesh asset: every actor with this mesh changes too"));
        return SuccessWithData(Data);
    }));

    // set_lumen_gi_settings
    Router->Register(TEXT("set_lumen_gi_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetLumenGI", "MCP Set Lumen Settings"));
        FMCPApplied Out;
        if (HasParam(Params, TEXT("enabled")))
        {
            SetLumenGI(Out, GetBool(Params, TEXT("enabled"), true));
            SetLumenReflections(Out, GetBool(Params, TEXT("enabled"), true));
        }
        if (HasParam(Params, TEXT("quality")))
            SetLumenQuality(World, Out, GetFloat(Params, TEXT("quality"), 1.f));
        if (HasParam(Params, TEXT("final_gather_quality")))
            SetOnUnboundVolume(World, Out, TEXT("LumenFinalGatherQuality"), GetFloat(Params, TEXT("final_gather_quality"), 1.f),
                [](FPostProcessSettings& S, float V) { S.bOverride_LumenFinalGatherQuality = true; S.LumenFinalGatherQuality = V; });
        if (HasParam(Params, TEXT("max_trace_distance")))
            SetOnUnboundVolume(World, Out, TEXT("LumenMaxTraceDistance"), GetFloat(Params, TEXT("max_trace_distance"), 20000.f),
                [](FPostProcessSettings& S, float V) { S.bOverride_LumenMaxTraceDistance = true; S.LumenMaxTraceDistance = V; });
        if (HasParam(Params, TEXT("hardware_ray_tracing")))
            Out.CVar(TEXT("r.Lumen.HardwareRayTracing"), GetBool(Params, TEXT("hardware_ray_tracing"), false) ? 1 : 0);
        return SuccessWithData(Out.Report());
    }));

    // set_lumen_settings
    Router->Register(TEXT("set_lumen_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetLumen", "MCP Set Lumen Settings"));
        FMCPApplied Out;
        if (HasParam(Params, TEXT("enable_lumen")))
        {
            SetLumenGI(Out, GetBool(Params, TEXT("enable_lumen"), true));
            SetLumenReflections(Out, GetBool(Params, TEXT("enable_lumen"), true));
        }
        if (HasParam(Params, TEXT("enable_global_illumination")))
            SetLumenGI(Out, GetBool(Params, TEXT("enable_global_illumination"), true));
        if (HasParam(Params, TEXT("enable_reflections")))
            SetLumenReflections(Out, GetBool(Params, TEXT("enable_reflections"), true));
        if (HasParam(Params, TEXT("quality")))
            SetLumenQuality(GetEditorWorld(), Out, GetFloat(Params, TEXT("quality"), 1.f));
        return SuccessWithData(Out.Report());
    }));

    // set_virtual_shadow_maps
    Router->Register(TEXT("set_virtual_shadow_maps"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        FMCPApplied Out;
        if (HasParam(Params, TEXT("enabled")))
            Out.CVar(TEXT("r.Shadow.Virtual.Enable"), GetBool(Params, TEXT("enabled"), true) ? 1 : 0);
        if (HasParam(Params, TEXT("resolution_lod_bias")))
            Out.CVar(TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal"), GetFloat(Params, TEXT("resolution_lod_bias"), 0.f));
        if (HasParam(Params, TEXT("cache_invalidation_mode")))
            Out.NotApplied->SetStringField(TEXT("cache_invalidation_mode"), TEXT("the engine has no such setting; set 'Shadow Cache Invalidation Behavior' on the mesh component"));
        if (HasParam(Params, TEXT("max_physical_pages")))
            Out.CVar(TEXT("r.Shadow.Virtual.MaxPhysicalPages"), GetInt(Params, TEXT("max_physical_pages"), 4096));
        if (HasParam(Params, TEXT("one_pass_projection")))
            Out.CVar(TEXT("r.Shadow.Virtual.OnePassProjection"), GetBool(Params, TEXT("one_pass_projection"), false) ? 1 : 0);
        return SuccessWithData(Out.Report());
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
