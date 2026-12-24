#include "Commands/MCPPhysicsCommands.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "PhysicsEngine/PhysicsConstraintActor.h"
#include "PhysicsEngine/BodySetup.h"
#include "ScopedTransaction.h"
#include "Engine/CollisionProfile.h"

void FMCPPhysicsCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // set_physics_simulation
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_physics_simulation"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("set_physics_simulation"));

        const FString Label    = GetStr (Params, TEXT("label"), TEXT(""));
        const bool    bSimulate = GetBool(Params, TEXT("simulate"), false);
        const bool    bGravity  = GetBool(Params, TEXT("gravity"),  true);

        if (Label.IsEmpty()) throw std::runtime_error("label is required");

        AActor* Actor = RequireActor(Label);

        // Gather all primitive components on the actor
        TArray<UPrimitiveComponent*> PrimComps;
        Actor->GetComponents<UPrimitiveComponent>(PrimComps);
        if (PrimComps.Num() == 0)
            throw std::runtime_error("Actor has no PrimitiveComponents to simulate physics on");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetPhysicsSimulation", "MCP Set Physics Simulation"));
        Actor->Modify();

        int32 MobilityChanged = 0;
        TArray<TSharedPtr<FJsonValue>> Warnings;
        for (UPrimitiveComponent* Comp : PrimComps)
        {
            if (!Comp) continue;
            Comp->Modify();
            // As the check box in the Details panel: a body only moves if it is Movable, and the default
            // collision profiles follow (FBodyInstanceEditorHelpers)
            if (bSimulate && Comp->Mobility != EComponentMobility::Movable)
            {
                Comp->SetMobility(EComponentMobility::Movable);
                ++MobilityChanged;
            }
            const FName Profile = Comp->GetCollisionProfileName();
            if (bSimulate && (Profile == UCollisionProfile::BlockAll_ProfileName || Profile == UCollisionProfile::BlockAllDynamic_ProfileName))
                Comp->SetCollisionProfileName(UCollisionProfile::PhysicsActor_ProfileName);
            else if (!bSimulate && Profile == UCollisionProfile::PhysicsActor_ProfileName)
                Comp->SetCollisionProfileName(UCollisionProfile::BlockAllDynamic_ProfileName);
            Comp->SetSimulatePhysics(bSimulate);
            if (bSimulate)
            {
                Comp->SetEnableGravity(bGravity);
                if (!CollisionEnabledHasPhysics(Comp->GetCollisionEnabled()))
                    Warnings.Add(MakeShared<FJsonValueString>(FString::Printf(
                        TEXT("%s will not move: its collision profile '%s' has no physics collision (set_collision_preset)"),
                        *Comp->GetName(), *Comp->GetCollisionProfileName().ToString())));
            }
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor"),           Actor->GetActorLabel());
        Data->SetBoolField  (TEXT("simulate_physics"), bSimulate);
        Data->SetBoolField  (TEXT("gravity_enabled"),  bGravity);
        if (MobilityChanged) Data->SetNumberField(TEXT("changed_to_movable"), (double)MobilityChanged);
        if (Warnings.Num()) Data->SetArrayField(TEXT("warnings"), Warnings);
        Data->SetNumberField(TEXT("components_affected"), (double)PrimComps.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // add_physics_constraint
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_physics_constraint"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("add_physics_constraint"));

        const FString Actor1Label = GetStr(Params, TEXT("actor1"), TEXT(""));
        const FString Actor2Label = GetStr(Params, TEXT("actor2"), TEXT(""));
        const FString TypeStr     = GetStr(Params, TEXT("type"),   TEXT("Fixed"));

        if (Actor1Label.IsEmpty()) throw std::runtime_error("actor1 is required");
        if (Actor2Label.IsEmpty()) throw std::runtime_error("actor2 is required");

        AActor* Actor1 = RequireActor(Actor1Label);
        AActor* Actor2 = RequireActor(Actor2Label);

        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddPhysicsConstraint", "MCP Add Physics Constraint"));

        // Spawn a PhysicsConstraintActor at the midpoint of the two actors
        FVector Loc1 = Actor1->GetActorLocation();
        FVector Loc2 = Actor2->GetActorLocation();
        FVector MidPoint = (Loc1 + Loc2) * 0.5f;

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

        APhysicsConstraintActor* ConstraintActor = World->SpawnActor<APhysicsConstraintActor>(
            MidPoint, FRotator::ZeroRotator, SpawnParams);

        if (!ConstraintActor)
            throw std::runtime_error("Failed to spawn PhysicsConstraintActor");

        UPhysicsConstraintComponent* Constraint = ConstraintActor->GetConstraintComp();
        if (!Constraint)
            throw std::runtime_error("PhysicsConstraintActor has no ConstraintComponent");

        // Bind the two actors
        Constraint->ConstraintActor1 = Actor1;
        Constraint->ConstraintActor2 = Actor2;
        Constraint->SetConstrainedComponents(
            Actor1->FindComponentByClass<UPrimitiveComponent>(), NAME_None,
            Actor2->FindComponentByClass<UPrimitiveComponent>(), NAME_None);

        // Configure based on type
        FString TypeLower = TypeStr.ToLower();
        if (TypeLower == TEXT("hinge"))
        {
            // Hinge: free rotation on one axis, locked linear
            Constraint->SetAngularSwing1Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetAngularSwing2Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetAngularTwistLimit(EAngularConstraintMotion::ACM_Free, 0.f);
            Constraint->SetLinearXLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
            Constraint->SetLinearYLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
            Constraint->SetLinearZLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
        }
        else if (TypeLower == TEXT("prismatic"))
        {
            // Prismatic: free on one linear axis, all rotation locked
            Constraint->SetAngularSwing1Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetAngularSwing2Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetAngularTwistLimit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetLinearXLimit(ELinearConstraintMotion::LCM_Free, 0.f);
            Constraint->SetLinearYLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
            Constraint->SetLinearZLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
        }
        else if (TypeLower == TEXT("ball_socket") || TypeLower == TEXT("ballsocket"))
        {
            // Ball socket: free rotation, locked linear
            Constraint->SetAngularSwing1Limit(EAngularConstraintMotion::ACM_Free, 0.f);
            Constraint->SetAngularSwing2Limit(EAngularConstraintMotion::ACM_Free, 0.f);
            Constraint->SetAngularTwistLimit(EAngularConstraintMotion::ACM_Free, 0.f);
            Constraint->SetLinearXLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
            Constraint->SetLinearYLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
            Constraint->SetLinearZLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
        }
        else // "fixed" or default
        {
            // Fixed: all locked
            Constraint->SetAngularSwing1Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetAngularSwing2Limit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetAngularTwistLimit(EAngularConstraintMotion::ACM_Locked, 0.f);
            Constraint->SetLinearXLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
            Constraint->SetLinearYLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
            Constraint->SetLinearZLimit(ELinearConstraintMotion::LCM_Locked, 0.f);
        }

        ConstraintActor->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("constraint_actor"), ConstraintActor->GetActorLabel());
        Data->SetStringField(TEXT("actor1"),           Actor1->GetActorLabel());
        Data->SetStringField(TEXT("actor2"),           Actor2->GetActorLabel());
        Data->SetStringField(TEXT("type"),             TypeStr);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_collision_preset
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_collision_preset"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("set_collision_preset"));

        const FString Label  = GetStr(Params, TEXT("label"),  TEXT(""));
        const FString Preset = GetStr(Params, TEXT("preset"), TEXT(""));

        if (Label.IsEmpty())  throw std::runtime_error("label is required");
        if (Preset.IsEmpty()) throw std::runtime_error("preset is required");

        AActor* Actor = RequireActor(Label);

        TArray<UPrimitiveComponent*> PrimComps;
        Actor->GetComponents<UPrimitiveComponent>(PrimComps);
        if (PrimComps.Num() == 0)
            throw std::runtime_error("Actor has no PrimitiveComponents");

        // The component takes any name, and then has no preset at all
        FCollisionResponseTemplate Known;
        if (FName(*Preset) != UCollisionProfile::CustomCollisionProfileName && !UCollisionProfile::Get()->GetProfileTemplate(FName(*Preset), Known))
        {
            TArray<TSharedPtr<FName>> Names;
            UCollisionProfile::GetProfileNames(Names);
            TArray<FString> List;
            for (const TSharedPtr<FName>& N : Names) if (N.IsValid()) List.Add(N->ToString());
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("There is no collision preset '%s'. There are: %s. Nothing was changed"),
                *Preset, *FString::Join(List, TEXT(", ")).Left(2000))));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetCollisionPreset", "MCP Set Collision Preset"));
        Actor->Modify();

        FName PresetName(*Preset);
        for (UPrimitiveComponent* Comp : PrimComps)
        {
            if (!Comp) continue;
            Comp->Modify();
            Comp->SetCollisionProfileName(PresetName);
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor"),  Actor->GetActorLabel());
        Data->SetStringField(TEXT("preset"), Preset);
        Data->SetNumberField(TEXT("components_affected"), (double)PrimComps.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_collision_response
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_collision_response"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("set_collision_response"));

        const FString Label    = GetStr(Params, TEXT("label"),    TEXT(""));
        const FString Channel  = GetStr(Params, TEXT("channel"),  TEXT(""));
        const FString Response = GetStr(Params, TEXT("response"), TEXT(""));

        if (Label.IsEmpty())    throw std::runtime_error("label is required");
        if (Channel.IsEmpty())  throw std::runtime_error("channel is required");
        if (Response.IsEmpty()) throw std::runtime_error("response is required");

        AActor* Actor = RequireActor(Label);

        // Resolve ECollisionChannel from string name
        // Common channels: WorldStatic, WorldDynamic, Pawn, Visibility, Camera, PhysicsBody, Vehicle, Destructible
        ECollisionChannel CollChan = ECC_WorldStatic;
        FString ChannelLower = Channel.ToLower();
        if      (ChannelLower == TEXT("worldstatic"))    CollChan = ECC_WorldStatic;
        else if (ChannelLower == TEXT("worlddynamic"))   CollChan = ECC_WorldDynamic;
        else if (ChannelLower == TEXT("pawn"))           CollChan = ECC_Pawn;
        else if (ChannelLower == TEXT("visibility"))     CollChan = ECC_Visibility;
        else if (ChannelLower == TEXT("camera"))         CollChan = ECC_Camera;
        else if (ChannelLower == TEXT("physicsbody"))    CollChan = ECC_PhysicsBody;
        else if (ChannelLower == TEXT("vehicle"))        CollChan = ECC_Vehicle;
        else if (ChannelLower == TEXT("destructible"))   CollChan = ECC_Destructible;
        else
        {
            // Try resolving by trace channel index
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Unknown collision channel '%s'. Valid: WorldStatic, WorldDynamic, Pawn, Visibility, Camera, PhysicsBody, Vehicle, Destructible"),
                *Channel)));
        }

        // Resolve response type
        ECollisionResponse CollResp = ECR_Ignore;
        FString ResponseLower = Response.ToLower();
        if      (ResponseLower == TEXT("ignore"))  CollResp = ECR_Ignore;
        else if (ResponseLower == TEXT("overlap")) CollResp = ECR_Overlap;
        else if (ResponseLower == TEXT("block"))   CollResp = ECR_Block;
        else
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Unknown response '%s'. Valid: Ignore, Overlap, Block"), *Response)));
        }

        TArray<UPrimitiveComponent*> PrimComps;
        Actor->GetComponents<UPrimitiveComponent>(PrimComps);
        if (PrimComps.Num() == 0)
            throw std::runtime_error("Actor has no PrimitiveComponents");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetCollisionResponse", "MCP Set Collision Response"));
        Actor->Modify();

        for (UPrimitiveComponent* Comp : PrimComps)
        {
            if (!Comp) continue;
            Comp->Modify();
            // Or the mesh asset puts its own collision back the next time the component is registered
            if (UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Comp)) Mesh->bUseDefaultCollision = false;
            Comp->SetCollisionResponseToChannel(CollChan, CollResp);
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor"),    Actor->GetActorLabel());
        Data->SetStringField(TEXT("channel"),  Channel);
        Data->SetStringField(TEXT("response"), Response);
        Data->SetNumberField(TEXT("components_affected"), (double)PrimComps.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_physics_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_physics_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Label = GetStr(Params, TEXT("label"), TEXT(""));
        if (Label.IsEmpty()) throw std::runtime_error("label is required");

        UWorld* World = GetReadWorld(Params);
        AActor* Actor = RequireActor(Label, World);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor"), Actor->GetActorLabel());
        Data->SetStringField(TEXT("class"), Actor->GetClass()->GetName());

        // Get the primary primitive component
        UPrimitiveComponent* RootPrim = Cast<UPrimitiveComponent>(Actor->GetRootComponent());
        if (!RootPrim)
        {
            // Fall back to first primitive component
            TArray<UPrimitiveComponent*> PrimComps;
            Actor->GetComponents<UPrimitiveComponent>(PrimComps);
            if (PrimComps.Num() > 0) RootPrim = PrimComps[0];
        }

        if (RootPrim)
        {
            Data->SetBoolField  (TEXT("simulating_physics"), RootPrim->IsSimulatingPhysics());
            Data->SetBoolField  (TEXT("gravity_enabled"),    RootPrim->IsGravityEnabled());
            Data->SetNumberField(TEXT("mass_kg"),            RootPrim->GetMass());
            Data->SetStringField(TEXT("collision_profile"),  RootPrim->GetCollisionProfileName().ToString());

            // Collision enabled state
            ECollisionEnabled::Type CollEnabled = RootPrim->GetCollisionEnabled();
            FString CollEnabledStr;
            switch (CollEnabled)
            {
                case ECollisionEnabled::NoCollision:         CollEnabledStr = TEXT("NoCollision");         break;
                case ECollisionEnabled::QueryOnly:           CollEnabledStr = TEXT("QueryOnly");           break;
                case ECollisionEnabled::PhysicsOnly:         CollEnabledStr = TEXT("PhysicsOnly");         break;
                case ECollisionEnabled::QueryAndPhysics:     CollEnabledStr = TEXT("QueryAndPhysics");     break;
                default:                                     CollEnabledStr = TEXT("Unknown");             break;
            }
            Data->SetStringField(TEXT("collision_enabled"), CollEnabledStr);

            // Velocities (only meaningful at runtime, but report them)
            FVector LinVel = RootPrim->GetPhysicsLinearVelocity();
            TSharedPtr<FJsonObject> LinVelObj = MakeShared<FJsonObject>();
            LinVelObj->SetNumberField(TEXT("x"), LinVel.X);
            LinVelObj->SetNumberField(TEXT("y"), LinVel.Y);
            LinVelObj->SetNumberField(TEXT("z"), LinVel.Z);
            Data->SetObjectField(TEXT("linear_velocity"), LinVelObj);

            FVector AngVel = RootPrim->GetPhysicsAngularVelocityInDegrees();
            TSharedPtr<FJsonObject> AngVelObj = MakeShared<FJsonObject>();
            AngVelObj->SetNumberField(TEXT("x"), AngVel.X);
            AngVelObj->SetNumberField(TEXT("y"), AngVel.Y);
            AngVelObj->SetNumberField(TEXT("z"), AngVel.Z);
            Data->SetObjectField(TEXT("angular_velocity_degrees"), AngVelObj);

            // Bounds
            FBoxSphereBounds Bounds = RootPrim->Bounds;
            TSharedPtr<FJsonObject> BoundsObj = MakeShared<FJsonObject>();
            BoundsObj->SetNumberField(TEXT("sphere_radius"), Bounds.SphereRadius);
            BoundsObj->SetNumberField(TEXT("box_extent_x"),  Bounds.BoxExtent.X);
            BoundsObj->SetNumberField(TEXT("box_extent_y"),  Bounds.BoxExtent.Y);
            BoundsObj->SetNumberField(TEXT("box_extent_z"),  Bounds.BoxExtent.Z);
            Data->SetObjectField(TEXT("bounds"), BoundsObj);
        }
        else
        {
            Data->SetBoolField(TEXT("has_primitive_component"), false);
        }

        return SuccessWithData(MarkWorld(Data, World));
    }));
}
