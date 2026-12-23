#include "Commands/MCPTransformCommands.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Components/SceneComponent.h"
#include "ScopedTransaction.h"
#include "CollisionQueryParams.h"
#include "MCPPropertyUtils.h"

void FMCPTransformCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_transform
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_transform"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")), World);
        const FTransform T = Actor->GetActorTransform();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        TSharedPtr<FJsonObject> Loc = MakeShared<FJsonObject>();
        Loc->SetNumberField(TEXT("x"), T.GetLocation().X);
        Loc->SetNumberField(TEXT("y"), T.GetLocation().Y);
        Loc->SetNumberField(TEXT("z"), T.GetLocation().Z);
        Data->SetObjectField(TEXT("location"), Loc);

        const FRotator Rot = T.GetRotation().Rotator();
        TSharedPtr<FJsonObject> RotObj = MakeShared<FJsonObject>();
        RotObj->SetNumberField(TEXT("pitch"), Rot.Pitch);
        RotObj->SetNumberField(TEXT("yaw"),   Rot.Yaw);
        RotObj->SetNumberField(TEXT("roll"),  Rot.Roll);
        Data->SetObjectField(TEXT("rotation"), RotObj);

        TSharedPtr<FJsonObject> Scale = MakeShared<FJsonObject>();
        Scale->SetNumberField(TEXT("x"), T.GetScale3D().X);
        Scale->SetNumberField(TEXT("y"), T.GetScale3D().Y);
        Scale->SetNumberField(TEXT("z"), T.GetScale3D().Z);
        Data->SetObjectField(TEXT("scale"), Scale);

        return SuccessWithData(MarkWorld(Data, World));
    }));

    // -------------------------------------------------------------------------
    // set_transform
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_transform"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));

        const FTransform Current = Actor->GetActorTransform();
        const FVector CurrentLoc = Current.GetLocation();
        const FRotator CurrentRot = Current.GetRotation().Rotator();
        const FVector CurrentScale = Current.GetScale3D();

        FVector NewLoc(
            GetFloat(Params, TEXT("x"),     CurrentLoc.X),
            GetFloat(Params, TEXT("y"),     CurrentLoc.Y),
            GetFloat(Params, TEXT("z"),     CurrentLoc.Z));
        FRotator NewRot(
            GetFloat(Params, TEXT("pitch"), CurrentRot.Pitch),
            GetFloat(Params, TEXT("yaw"),   CurrentRot.Yaw),
            GetFloat(Params, TEXT("roll"),  CurrentRot.Roll));
        FVector NewScale(
            GetFloat(Params, TEXT("scale_x"), CurrentScale.X),
            GetFloat(Params, TEXT("scale_y"), CurrentScale.Y),
            GetFloat(Params, TEXT("scale_z"), CurrentScale.Z));

        MCPPropertyUtils::RequirePlace(Actor);
        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetTransform", "MCP Set Transform"));
        Actor->Modify();

        Actor->SetActorLocation(NewLoc, false, nullptr, ETeleportType::TeleportPhysics);
        Actor->SetActorRotation(NewRot, ETeleportType::TeleportPhysics);
        Actor->SetActorScale3D(NewScale);

        const FTransform Now = Actor->GetActorTransform();
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("location"), Now.GetLocation().ToCompactString());
        Data->SetStringField(TEXT("rotation"), Now.Rotator().ToCompactString());
        Data->SetStringField(TEXT("scale"),    Now.GetScale3D().ToCompactString());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_relative_transform
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_relative_transform"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const FString CompName = GetStr(Params, TEXT("component_name"), TEXT(""));

        USceneComponent* Target = nullptr;
        if (CompName.IsEmpty())
        {
            Target = Actor->GetRootComponent();
        }
        else
        {
            TArray<USceneComponent*> Comps;
            Actor->GetComponents<USceneComponent>(Comps);
            for (USceneComponent* SC : Comps)
            {
                if (SC && SC->GetName() == CompName) { Target = SC; break; }
            }
        }
        if (!Target) throw std::runtime_error("Scene component not found");

        const FVector RelLoc = Target->GetRelativeLocation();
        const FRotator RelRot = Target->GetRelativeRotation();
        const FVector RelScale = Target->GetRelativeScale3D();

        FVector NewLoc(
            GetFloat(Params, TEXT("x"),     RelLoc.X),
            GetFloat(Params, TEXT("y"),     RelLoc.Y),
            GetFloat(Params, TEXT("z"),     RelLoc.Z));
        FRotator NewRot(
            GetFloat(Params, TEXT("pitch"), RelRot.Pitch),
            GetFloat(Params, TEXT("yaw"),   RelRot.Yaw),
            GetFloat(Params, TEXT("roll"),  RelRot.Roll));
        FVector NewScale(
            GetFloat(Params, TEXT("scale_x"), RelScale.X),
            GetFloat(Params, TEXT("scale_y"), RelScale.Y),
            GetFloat(Params, TEXT("scale_z"), RelScale.Z));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetRelativeTransform", "MCP Set Relative Transform"));
        Target->Modify();
        Target->SetRelativeLocation(NewLoc);
        Target->SetRelativeRotation(NewRot);
        Target->SetRelativeScale3D(NewScale);

        return Success();
    }));

    // -------------------------------------------------------------------------
    // set_mobility
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_mobility"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const FString MobilityStr = GetStr(Params, TEXT("mobility"), TEXT("Static"));

        EComponentMobility::Type MobType = EComponentMobility::Static;
        if (MobilityStr == TEXT("Movable"))   MobType = EComponentMobility::Movable;
        else if (MobilityStr == TEXT("Stationary")) MobType = EComponentMobility::Stationary;

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetMobility", "MCP Set Mobility"));

        TArray<USceneComponent*> Comps;
        Actor->GetComponents<USceneComponent>(Comps);
        for (USceneComponent* SC : Comps)
        {
            if (!SC) continue;
            SC->Modify();
            SC->SetMobility(MobType);
        }

        return Success();
    }));

    // -------------------------------------------------------------------------
    // snap_to_ground
    // -------------------------------------------------------------------------
    Router->Register(TEXT("snap_to_ground"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        UWorld* World = Actor->GetWorld();

        MCPPropertyUtils::RequirePlace(Actor);

        // The lowest point has to touch the ground, not the pivot, which is the center of most shapes
        FVector Center, Extent;
        Actor->GetActorBounds(/*bOnlyCollidingComponents=*/true, Center, Extent);
        if (Extent.IsNearlyZero()) Actor->GetActorBounds(false, Center, Extent);
        if (Extent.IsNearlyZero()) Center = Actor->GetActorLocation();
        const FVector OldLoc = Actor->GetActorLocation();
        const double PivotAboveBottom = OldLoc.Z - (Center.Z - Extent.Z);

        // From the top, so that an actor that is already sunk into the floor finds this floor
        const FVector Start(Center.X, Center.Y, Center.Z + Extent.Z);
        const FVector End   = Start - FVector(0.f, 0.f, 100000.f);

        FHitResult Hit;
        FCollisionQueryParams QueryParams;
        QueryParams.AddIgnoredActor(Actor);
        TArray<AActor*> Children;
        Actor->GetAttachedActors(Children, true, true);
        QueryParams.AddIgnoredActors(Children);

        bool bHit = false;
        for (int32 Try = 0; Try < 32; ++Try)
        {
            bHit = World->LineTraceSingleByChannel(Hit, Start, End, ECC_WorldStatic, QueryParams);
            // The line starts inside something: that is around the actor, not under it
            if (!bHit || !Hit.bStartPenetrating || !Hit.GetComponent()) break;
            QueryParams.AddIgnoredComponent(Hit.GetComponent());
            bHit = false;
        }

        if (!bHit) throw std::runtime_error("snap_to_ground: no surface found below actor");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SnapToGround", "MCP Snap To Ground"));
        Actor->Modify();

        const FVector NewLoc(OldLoc.X, OldLoc.Y, Hit.ImpactPoint.Z + PivotAboveBottom);
        Actor->SetActorLocation(NewLoc, false, nullptr, ETeleportType::TeleportPhysics);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        const FVector Now = Actor->GetActorLocation();
        Data->SetNumberField(TEXT("x"), Now.X);
        Data->SetNumberField(TEXT("y"), Now.Y);
        Data->SetNumberField(TEXT("z"), Now.Z);
        Data->SetNumberField(TEXT("ground_z"), Hit.ImpactPoint.Z);
        Data->SetNumberField(TEXT("offset_from_pivot"), PivotAboveBottom);
        if (Hit.GetActor()) Data->SetStringField(TEXT("ground"), Hit.GetActor()->GetActorLabel());
        return SuccessWithData(Data);
    }));
}
