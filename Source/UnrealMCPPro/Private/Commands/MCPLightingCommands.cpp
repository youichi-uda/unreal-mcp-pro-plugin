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
#include "Components/LocalLightComponent.h"
#include "MCPPropertyUtils.h"

static FString DescribeKeys(const TSharedPtr<FJsonObject>& Obj)
{
    TArray<FString> Keys;
    for (const auto& V : Obj->Values) Keys.Add(FString(*V.Key));
    return FString::Join(Keys, TEXT(", "));
}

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
        USceneComponent* Root = NewLight->GetRootComponent();
        if (Root) Root->SetMobility(EComponentMobility::Movable); // the values below only take effect on a Movable light
        if (ULightComponent* LC = NewLight->FindComponentByClass<ULightComponent>())
        {
            if (HasParam(Params, TEXT("intensity"))) LC->SetIntensity(GetFloat(Params, TEXT("intensity"), 1.f));
            if (HasParam(Params, TEXT("r")) || HasParam(Params, TEXT("g")) || HasParam(Params, TEXT("b")))
                LC->SetLightColor(FLinearColor(GetFloat(Params, TEXT("r"), 1.f), GetFloat(Params, TEXT("g"), 1.f), GetFloat(Params, TEXT("b"), 1.f)));
            if (HasParam(Params, TEXT("cast_shadows"))) LC->SetCastShadows(GetBool(Params, TEXT("cast_shadows"), true));
            if (ULocalLightComponent* Local = Cast<ULocalLightComponent>(LC))
                if (HasParam(Params, TEXT("attenuation_radius"))) Local->SetAttenuationRadius(GetFloat(Params, TEXT("attenuation_radius"), 1000.f));
        }
        if (Root && Mobility == TEXT("Static"))          Root->SetMobility(EComponentMobility::Static);
        else if (Root && Mobility == TEXT("Stationary")) Root->SetMobility(EComponentMobility::Stationary);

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

        // Say no before anything is changed
        const bool bRadius = HasParam(Params, TEXT("attenuation_radius"));
        const bool bCone   = HasParam(Params, TEXT("inner_cone_angle")) || HasParam(Params, TEXT("outer_cone_angle"));
        if (bRadius && !LC->IsA<ULocalLightComponent>())
            throw std::runtime_error("attenuation_radius: a directional light has none. Nothing was changed");
        if (bCone && !LC->IsA<USpotLightComponent>())
            throw std::runtime_error("inner_cone_angle and outer_cone_angle: only a spot light has them. Nothing was changed");

        TMap<FString, TSharedPtr<FJsonValue>> Values;
        auto Take = [&](const TCHAR* Key, const TCHAR* Property)
        {
            if (HasParam(Params, Key)) Values.Add(Property, Params->TryGetField(Key));
        };
        Take(TEXT("intensity"), TEXT("Intensity"));
        if (HasParam(Params, TEXT("r")) || HasParam(Params, TEXT("g")) || HasParam(Params, TEXT("b")))
        {
            const FLinearColor Old = LC->GetLightColor();
            const FColor Color = FLinearColor(GetFloat(Params, TEXT("r"), Old.R), GetFloat(Params, TEXT("g"), Old.G),
                GetFloat(Params, TEXT("b"), Old.B)).ToFColor(true);
            Values.Add(TEXT("LightColor"), MakeShared<FJsonValueString>(Color.ToString()));
        }
        if (HasParam(Params, TEXT("temperature")))
            Values.Add(TEXT("bUseTemperature"), MakeShared<FJsonValueBoolean>(true));
        Take(TEXT("temperature"), TEXT("Temperature"));
        Take(TEXT("cast_shadows"), TEXT("CastShadows"));
        Take(TEXT("attenuation_radius"), TEXT("AttenuationRadius"));
        Take(TEXT("inner_cone_angle"), TEXT("InnerConeAngle"));
        Take(TEXT("outer_cone_angle"), TEXT("OuterConeAngle"));
        if (Values.Num() == 0) throw std::runtime_error("No property was given");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetLightProp", "MCP Set Light Property"));

        // Written as the Details panel does it. The Set...() functions ignore Static lights, and some also Stationary ones
        TSharedPtr<FJsonObject> Now = MakeShared<FJsonObject>();
        for (const TPair<FString, TSharedPtr<FJsonValue>>& V : Values)
        {
            FString Error;
            if (!MCPPropertyUtils::SetPropertyFromJson(LC, V.Key, V.Value, Error))
                throw std::runtime_error(TCHAR_TO_UTF8(*(Now->Values.Num()
                    ? FString::Printf(TEXT("%s. Changed before that: %s"), *Error, *DescribeKeys(Now)) : Error)));
            // The change can rebuild the components of a Blueprint actor
            LC = Actor->FindComponentByClass<ULightComponent>();
            if (!LC) throw std::runtime_error("The light component is gone after the change");
            Now->SetStringField(V.Key, MCPPropertyUtils::ExportValue(LC, MCPPropertyUtils::FindPropertyLoose(LC->GetClass(), V.Key)));
        }
        Actor->MarkPackageDirty();
        LC->MarkRenderStateDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetObjectField(TEXT("values"), Now);
        Data->SetStringField(TEXT("mobility"), LC->Mobility == EComponentMobility::Static ? TEXT("Static")
            : LC->Mobility == EComponentMobility::Stationary ? TEXT("Stationary") : TEXT("Movable"));
        if (LC->Mobility == EComponentMobility::Static)
            Data->SetStringField(TEXT("note"), TEXT("A Static light only shows the change after build_lighting"));
        return SuccessWithData(Data);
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
