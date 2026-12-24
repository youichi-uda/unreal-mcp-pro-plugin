#include "Commands/MCPNavigationCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "NavigationSystem.h"
#include "NavMesh/RecastNavMesh.h"
#include "NavModifierVolume.h"
#include "NavAreas/NavArea.h"
#include "NavAreas/NavArea_Default.h"
#include "NavAreas/NavArea_Obstacle.h"
#include "NavAreas/NavArea_Null.h"
#include "MCPPropertyUtils.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Components/BrushComponent.h"

void FMCPNavigationCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // build_navigation
    Router->Register(TEXT("build_navigation"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
        if (!NavSys)
            throw std::runtime_error("NavigationSystemV1 not available in this level. Ensure NavMesh is set up in Project Settings > Navigation System.");

        // Build() does nothing while the engine holds its lock, and only the log tells
        if (NavSys->IsNavigationBuildingLocked())
            throw std::runtime_error("The editor is still loading this level or its assets, and does not build navigation yet. Nothing was built; call again in a few seconds. If it stays so, look whether something else has locked the navigation build");
        NavSys->Build();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("result"), TEXT("Navigation mesh rebuild triggered."));

        // Report RecastNavMesh actors
        TArray<TSharedPtr<FJsonValue>> NavMeshArr;
        for (TActorIterator<ARecastNavMesh> It(World); It; ++It)
        {
            ARecastNavMesh* NavMesh = *It;
            if (!NavMesh) continue;
            TSharedPtr<FJsonObject> NM = MakeShared<FJsonObject>();
            NM->SetStringField(TEXT("label"), NavMesh->GetActorLabel());
            NM->SetNumberField(TEXT("tile_size_uu"), NavMesh->TileSizeUU);
            NM->SetNumberField(TEXT("cell_size"),    NavMesh->GetCellSize(ENavigationDataResolution::Default));
            NM->SetNumberField(TEXT("cell_height"),  NavMesh->GetCellHeight(ENavigationDataResolution::Default));
            NavMeshArr.Add(MakeShared<FJsonValueObject>(NM));
        }
        Data->SetArrayField (TEXT("nav_meshes"), NavMeshArr);
        Data->SetNumberField(TEXT("nav_mesh_count"), (double)NavMeshArr.Num());
        return SuccessWithData(Data);
    }));

    // set_nav_mesh_settings
    Router->Register(TEXT("set_nav_mesh_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        ARecastNavMesh* NavMesh = nullptr;
        for (TActorIterator<ARecastNavMesh> It(World); It; ++It)
        {
            NavMesh = *It;
            break;
        }
        if (!NavMesh)
            throw std::runtime_error("No RecastNavMesh found in the level. Add a NavMeshBoundsVolume to generate a navmesh.");

        for (const TCHAR* Key : { TEXT("tile_size_uu"), TEXT("cell_size"), TEXT("cell_height"), TEXT("agent_max_step_height"), TEXT("agent_height"), TEXT("agent_radius") })
            if (HasParam(Params, Key) && GetFloat(Params, Key, 0.f) <= 0.f)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s must be greater than 0. Nothing was changed"), Key)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetNavMesh", "MCP Set NavMesh Settings"));
        NavMesh->Modify();

        if (HasParam(Params, TEXT("tile_size_uu")))
            NavMesh->TileSizeUU = GetFloat(Params, TEXT("tile_size_uu"), 1000.f);
        // The build reads these per resolution; the members CellSize, CellHeight and AgentMaxStepHeight are not used any more
        constexpr ENavigationDataResolution Resolution = ENavigationDataResolution::Default;
        if (HasParam(Params, TEXT("cell_size")))
            NavMesh->SetCellSize(Resolution, GetFloat(Params, TEXT("cell_size"), 19.f));
        if (HasParam(Params, TEXT("cell_height")))
            NavMesh->SetCellHeight(Resolution, GetFloat(Params, TEXT("cell_height"), 10.f));
        if (HasParam(Params, TEXT("agent_max_step_height")))
            NavMesh->SetAgentMaxStepHeight(Resolution, GetFloat(Params, TEXT("agent_max_step_height"), 35.f));
        if (HasParam(Params, TEXT("agent_height")))
            NavMesh->AgentHeight = GetFloat(Params, TEXT("agent_height"), 144.f);
        if (HasParam(Params, TEXT("agent_radius")))
            NavMesh->AgentRadius = GetFloat(Params, TEXT("agent_radius"), 34.f);
        if (HasParam(Params, TEXT("agent_max_slope")))
            NavMesh->AgentMaxSlope = GetFloat(Params, TEXT("agent_max_slope"), 44.f);
        if (HasParam(Params, TEXT("draw_distance")))
            NavMesh->DefaultDrawDistance = GetFloat(Params, TEXT("draw_distance"), 5000.f);

        NavMesh->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("nav_mesh"),       NavMesh->GetActorLabel());
        Data->SetNumberField(TEXT("tile_size_uu"),   NavMesh->TileSizeUU);
        Data->SetNumberField(TEXT("cell_size"),      NavMesh->GetCellSize(Resolution));
        Data->SetNumberField(TEXT("cell_height"),    NavMesh->GetCellHeight(Resolution));
        Data->SetNumberField(TEXT("agent_max_step_height"), NavMesh->GetAgentMaxStepHeight(Resolution));
        Data->SetNumberField(TEXT("agent_max_slope"), NavMesh->AgentMaxSlope);
        Data->SetNumberField(TEXT("agent_height"),   NavMesh->AgentHeight);
        Data->SetNumberField(TEXT("agent_radius"),   NavMesh->AgentRadius);
        FString Note = TEXT("Call build_navigation to use the new settings.");
        if (HasParam(Params, TEXT("agent_height")) || HasParam(Params, TEXT("agent_radius")))
            Note += TEXT(" agent_height and agent_radius go back to the project's values when the level is opened again: change them in Project Settings > Navigation System > Supported Agents.");
        Data->SetStringField(TEXT("note"), Note);
        return SuccessWithData(Data);
    }));

    // add_nav_modifier
    Router->Register(TEXT("add_nav_modifier"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        FVector Loc(
            GetFloat(Params, TEXT("x"), 0.f),
            GetFloat(Params, TEXT("y"), 0.f),
            GetFloat(Params, TEXT("z"), 0.f));
        FVector Extent(
            GetFloat(Params, TEXT("extent_x"), 500.f),
            GetFloat(Params, TEXT("extent_y"), 500.f),
            GetFloat(Params, TEXT("extent_z"), 200.f));
        const FString AreaType  = GetStr(Params, TEXT("area_type"), TEXT("Null"));
        const FString Label     = GetStr(Params, TEXT("label"),     TEXT("NavModifier"));

        // Null cannot be walked on. Obstacle can: it only costs so much that a path takes any other way.
        UClass* AreaClass =
            AreaType == TEXT("Null")     ? UNavArea_Null::StaticClass() :
            AreaType == TEXT("Obstacle") ? UNavArea_Obstacle::StaticClass() :
            AreaType == TEXT("Default")  ? UNavArea_Default::StaticClass() :
            MCPPropertyUtils::RequireClass(AreaType, UNavArea::StaticClass());
        if (Extent.X <= 0 || Extent.Y <= 0 || Extent.Z <= 0)
            throw std::runtime_error("The extent must be greater than 0 on every axis");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddNavModifier", "MCP Add Nav Modifier"));

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        ANavModifierVolume* NavMod = World->SpawnActor<ANavModifierVolume>(Loc, FRotator::ZeroRotator, SpawnParams);
        if (!NavMod) throw std::runtime_error("Failed to spawn NavModifierVolume");

        MCPPropertyUtils::BuildBox(NavMod, Extent);
        NavMod->SetAreaClass(AreaClass); // also tells the navigation system about the new box

        NavMod->SetActorLabel(Label);
        NavMod->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), NavMod->GetActorLabel());
        Data->SetStringField(TEXT("actor_path"),  NavMod->GetPathName());
        Data->SetStringField(TEXT("area_type"),   AreaType);
        Data->SetStringField(TEXT("area_class"),  NavMod->GetAreaClass() ? NavMod->GetAreaClass()->GetName() : TEXT("None"));
        const FVector Size = NavMod->GetComponentsBoundingBox(true).GetSize();
        Data->SetStringField(TEXT("size"),        FString::Printf(TEXT("%.1f,%.1f,%.1f"), Size.X, Size.Y, Size.Z));
        return SuccessWithData(Data);
    }));

    // test_path
    Router->Register(TEXT("test_path"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        FVector Start(
            GetFloat(Params, TEXT("start_x"), 0.f),
            GetFloat(Params, TEXT("start_y"), 0.f),
            GetFloat(Params, TEXT("start_z"), 0.f));
        FVector End(
            GetFloat(Params, TEXT("end_x"), 100.f),
            GetFloat(Params, TEXT("end_y"), 100.f),
            GetFloat(Params, TEXT("end_z"), 0.f));

        UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(World);
        if (!NavSys)
            throw std::runtime_error("NavigationSystemV1 not available.");

        FPathFindingQuery Query;
        Query.StartLocation = Start;
        Query.EndLocation   = End;

        // Get default nav data
        const ANavigationData* NavData = NavSys->GetDefaultNavDataInstance();
        if (NavData)
            Query.NavData = NavData;

        // In UE 5.7, TestPathSync returns bool
        const bool bPathFound = NavSys->TestPathSync(Query);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("path_found"), bPathFound);
        Data->SetStringField(TEXT("result"), bPathFound
            ? TEXT("Path found between start and end locations.")
            : TEXT("No path found between the given locations."));

        TSharedPtr<FJsonObject> StartObj = MakeShared<FJsonObject>();
        StartObj->SetNumberField(TEXT("x"), Start.X);
        StartObj->SetNumberField(TEXT("y"), Start.Y);
        StartObj->SetNumberField(TEXT("z"), Start.Z);
        Data->SetObjectField(TEXT("start"), StartObj);

        TSharedPtr<FJsonObject> EndObj = MakeShared<FJsonObject>();
        EndObj->SetNumberField(TEXT("x"), End.X);
        EndObj->SetNumberField(TEXT("y"), End.Y);
        EndObj->SetNumberField(TEXT("z"), End.Z);
        Data->SetObjectField(TEXT("end"), EndObj);

        return SuccessWithData(Data);
    }));
}
