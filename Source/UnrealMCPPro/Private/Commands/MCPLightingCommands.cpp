#include "Commands/MCPLightingCommands.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PointLight.h"
#include "Engine/SpotLight.h"
#include "Engine/RectLight.h"
#include "Engine/SkyLight.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/RectLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Atmosphere/AtmosphericFog.h"
#include "ScopedTransaction.h"
#include "LightingBuildOptions.h"
#include "EditorLevelUtils.h"

void FMCPLightingCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // add_light
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_light"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        const FString LightType = GetStr(Params, TEXT("light_type"), TEXT("point"));
        FVector Loc(
            GetFloat(Params, TEXT("x"), 0.f),
            GetFloat(Params, TEXT("y"), 0.f),
            GetFloat(Params, TEXT("z"), 300.f));
        FRotator Rot(
            GetFloat(Params, TEXT("pitch"), -90.f),
            GetFloat(Params, TEXT("yaw"),     0.f),
            GetFloat(Params, TEXT("roll"),    0.f));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddLight", "MCP Add Light"));

        AActor* NewLight = nullptr;

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

        if (LightType == TEXT("directional"))
        {
            ADirectionalLight* DL = World->SpawnActor<ADirectionalLight>(Loc, Rot, SpawnParams);
            NewLight = DL;
        }
        else if (LightType == TEXT("spot"))
        {
            ASpotLight* SL = World->SpawnActor<ASpotLight>(Loc, Rot, SpawnParams);
            NewLight = SL;
        }
        else if (LightType == TEXT("rect"))
        {
            ARectLight* RL = World->SpawnActor<ARectLight>(Loc, Rot, SpawnParams);
            NewLight = RL;
        }
        else // point (default)
        {
            APointLight* PL = World->SpawnActor<APointLight>(Loc, Rot, SpawnParams);
            NewLight = PL;
        }

        if (!NewLight) throw std::runtime_error("SpawnActor failed for light");

        // Movable by default: projects with Lumen / static lighting disabled ignore Static lights
        const FString Mobility = GetStr(Params, TEXT("mobility"), TEXT("Movable"));
        if (USceneComponent* Root = NewLight->GetRootComponent())
            Root->SetMobility(Mobility == TEXT("Static") ? EComponentMobility::Static
                            : Mobility == TEXT("Stationary") ? EComponentMobility::Stationary : EComponentMobility::Movable);
        if (ULightComponent* LC = NewLight->FindComponentByClass<ULightComponent>())
        {
            if (HasParam(Params, TEXT("intensity"))) LC->SetIntensity(GetFloat(Params, TEXT("intensity"), 1.f));
            if (HasParam(Params, TEXT("r")) || HasParam(Params, TEXT("g")) || HasParam(Params, TEXT("b")))
                LC->SetLightColor(FLinearColor(GetFloat(Params, TEXT("r"), 1.f), GetFloat(Params, TEXT("g"), 1.f), GetFloat(Params, TEXT("b"), 1.f)));
            if (HasParam(Params, TEXT("cast_shadows"))) LC->SetCastShadows(GetBool(Params, TEXT("cast_shadows"), true));
            if (ULocalLightComponent* Local = Cast<ULocalLightComponent>(LC))
                if (HasParam(Params, TEXT("attenuation_radius"))) Local->SetAttenuationRadius(GetFloat(Params, TEXT("attenuation_radius"), 1000.f));
        }

        // Set label
        const FString Label = GetStr(Params, TEXT("label"), TEXT(""));
        if (!Label.IsEmpty()) NewLight->SetActorLabel(Label);

        NewLight->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), NewLight->GetActorLabel());
        Data->SetStringField(TEXT("actor_path"),  NewLight->GetPathName());
        Data->SetStringField(TEXT("light_type"),  LightType);
        Data->SetStringField(TEXT("mobility"),    Mobility);
        if (ULightComponent* LC = NewLight->FindComponentByClass<ULightComponent>())
        {
            Data->SetNumberField(TEXT("intensity"), LC->Intensity);
            Data->SetStringField(TEXT("color"), LC->GetLightColor().ToString());
        }
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_light_property
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_light_property"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));

        ULightComponent* LC = Actor->FindComponentByClass<ULightComponent>();
        if (!LC) throw std::runtime_error("Actor has no LightComponent");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetLightProp", "MCP Set Light Property"));
        LC->Modify();

        if (Params->HasField(TEXT("intensity")))
            LC->SetIntensity(GetFloat(Params, TEXT("intensity"), 1.f));

        if (Params->HasField(TEXT("r")) || Params->HasField(TEXT("g")) || Params->HasField(TEXT("b")))
        {
            FLinearColor Color(
                GetFloat(Params, TEXT("r"), 1.f),
                GetFloat(Params, TEXT("g"), 1.f),
                GetFloat(Params, TEXT("b"), 1.f),
                1.f);
            LC->SetLightColor(Color);
        }

        if (Params->HasField(TEXT("temperature")))
        {
            LC->bUseTemperature = true;
            LC->SetTemperature(GetFloat(Params, TEXT("temperature"), 6500.f));
        }

        if (Params->HasField(TEXT("cast_shadows")))
        {
            LC->SetCastShadows(GetBool(Params, TEXT("cast_shadows"), true));
        }

        if (Params->HasField(TEXT("attenuation_radius")))
        {
            if (UPointLightComponent* PLC = Cast<UPointLightComponent>(LC))
                PLC->SetAttenuationRadius(GetFloat(Params, TEXT("attenuation_radius"), 1000.f));
        }

        if (Params->HasField(TEXT("inner_cone_angle")) || Params->HasField(TEXT("outer_cone_angle")))
        {
            if (USpotLightComponent* SLC = Cast<USpotLightComponent>(LC))
            {
                if (Params->HasField(TEXT("inner_cone_angle")))
                    SLC->SetInnerConeAngle(GetFloat(Params, TEXT("inner_cone_angle"), 15.f));
                if (Params->HasField(TEXT("outer_cone_angle")))
                    SLC->SetOuterConeAngle(GetFloat(Params, TEXT("outer_cone_angle"), 45.f));
            }
        }

        LC->MarkRenderStateDirty();
        return Success();
    }));

    // -------------------------------------------------------------------------
    // build_lighting
    // -------------------------------------------------------------------------
    Router->Register(TEXT("build_lighting"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        FLightingBuildOptions Options;
        Options.bOnlyBuildSelected      = GetBool(Params, TEXT("only_selected"),      false);
        Options.bOnlyBuildCurrentLevel  = GetBool(Params, TEXT("only_current_level"), false);
        // bBuildReflectionCaptures removed in UE 5.7

        GEditor->BuildLighting(Options);

        return Success();
    }));

    // -------------------------------------------------------------------------
    // set_lumen_settings
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_lumen_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        // Lumen is configured via console variables and project settings
        UWorld* World = GetEditorWorld();

        // Build console commands for Lumen
        if (Params->HasField(TEXT("enable_lumen")))
        {
            const bool bEnable = GetBool(Params, TEXT("enable_lumen"), true);
            const FString Cmd = FString::Printf(TEXT("r.Lumen.Enabled %d"), bEnable ? 1 : 0);
            GEditor->Exec(World, *Cmd);
        }
        if (Params->HasField(TEXT("enable_global_illumination")))
        {
            const bool bEnable = GetBool(Params, TEXT("enable_global_illumination"), true);
            const FString Cmd = FString::Printf(TEXT("r.Lumen.GlobalIllumination.Enable %d"), bEnable ? 1 : 0);
            GEditor->Exec(World, *Cmd);
        }
        if (Params->HasField(TEXT("enable_reflections")))
        {
            const bool bEnable = GetBool(Params, TEXT("enable_reflections"), true);
            const FString Cmd = FString::Printf(TEXT("r.Lumen.Reflections.Enable %d"), bEnable ? 1 : 0);
            GEditor->Exec(World, *Cmd);
        }
        if (Params->HasField(TEXT("quality")))
        {
            const float Q = GetFloat(Params, TEXT("quality"), 1.f);
            const FString Cmd = FString::Printf(TEXT("r.Lumen.GlobalIllumination.Quality %f"), Q);
            GEditor->Exec(World, *Cmd);
        }

        return Success();
    }));

    // -------------------------------------------------------------------------
    // set_skylight
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_skylight"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        // Find or spawn skylight
        ASkyLight* SkyLight = nullptr;
        for (TActorIterator<ASkyLight> It(World); It; ++It)
        {
            SkyLight = *It;
            break;
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetSkylight", "MCP Set Skylight"));

        if (!SkyLight)
        {
            FActorSpawnParameters SP;
            SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
            SkyLight = World->SpawnActor<ASkyLight>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
            if (!SkyLight) throw std::runtime_error("Failed to spawn SkyLight");
        }

        USkyLightComponent* SLC = SkyLight->GetLightComponent();
        if (!SLC) throw std::runtime_error("SkyLight has no component");

        SLC->Modify();

        if (Params->HasField(TEXT("intensity")))
            SLC->SetIntensity(GetFloat(Params, TEXT("intensity"), 1.f));

        if (Params->HasField(TEXT("r")) || Params->HasField(TEXT("g")) || Params->HasField(TEXT("b")))
        {
            SLC->SetLightColor(FLinearColor(
                GetFloat(Params, TEXT("r"), 1.f),
                GetFloat(Params, TEXT("g"), 1.f),
                GetFloat(Params, TEXT("b"), 1.f)));
        }

        if (Params->HasField(TEXT("real_time_capture")))
            SLC->bRealTimeCapture = GetBool(Params, TEXT("real_time_capture"), false);

        SLC->MarkRenderStateDirty();
        SkyLight->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), SkyLight->GetActorLabel());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // add_sky_atmosphere
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_sky_atmosphere"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddSkyAtmosphere", "MCP Add Sky Atmosphere"));

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

        ASkyAtmosphere* Atmo = World->SpawnActor<ASkyAtmosphere>(FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
        if (!Atmo) throw std::runtime_error("Failed to spawn SkyAtmosphere");

        USkyAtmosphereComponent* AtmoComp = Atmo->GetComponent();
        if (AtmoComp)
        {
            AtmoComp->Modify();
            if (Params->HasField(TEXT("rayleigh_scattering_scale")))
                AtmoComp->RayleighScatteringScale = GetFloat(Params, TEXT("rayleigh_scattering_scale"), 0.0331f);
            if (Params->HasField(TEXT("mie_scattering_scale")))
                AtmoComp->MieScatteringScale = GetFloat(Params, TEXT("mie_scattering_scale"), 0.003996f);
            AtmoComp->MarkRenderStateDirty();
        }

        const FString Label = GetStr(Params, TEXT("label"), TEXT("SkyAtmosphere"));
        Atmo->SetActorLabel(Label);
        Atmo->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), Atmo->GetActorLabel());
        Data->SetStringField(TEXT("actor_path"),  Atmo->GetPathName());
        return SuccessWithData(Data);
    }));
}
