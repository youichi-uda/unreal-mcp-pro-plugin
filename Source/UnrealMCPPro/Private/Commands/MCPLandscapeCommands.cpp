#include "Commands/MCPLandscapeCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "LandscapeProxy.h"
#include "Landscape.h"
#include "LandscapeInfo.h"
#include "LandscapeLayerInfoObject.h"
#include "EngineUtils.h"
#include "Engine/World.h"

void FMCPLandscapeCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_landscape
    Router->Register(TEXT("create_landscape"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("create_landscape requires use of the Landscape editor mode via Python scripting (unreal.EditorLevelLibrary) or the Unreal Editor UI. Programmatic creation via C++ requires LandscapeEditorModule internals not exposed in the MCP plugin API."));
        return R;
    }));

    // sculpt_landscape
    Router->Register(TEXT("sculpt_landscape"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("sculpt_landscape requires direct heightmap data manipulation via ALandscape/ULandscapeComponent which needs the full LandscapeEdit module and is not safely scriptable via the MCP API. Use the Landscape sculpt tools in the editor or unreal.LandscapeEditorObject via Python."));
        return R;
    }));

    // paint_landscape_layer
    Router->Register(TEXT("paint_landscape_layer"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("paint_landscape_layer requires LandscapeEdit paint operations that must run within the Landscape editor mode. Use the Landscape Paint tool in the editor or Python automation."));
        return R;
    }));

    // add_landscape_layer
    Router->Register(TEXT("add_landscape_layer"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString LayerName = GetStr(Params, TEXT("layer_name"), TEXT(""));
        if (LayerName.IsEmpty()) throw std::runtime_error("layer_name is required");

        UWorld* World = GetEditorWorld();
        ALandscape* Landscape = nullptr;
        for (TActorIterator<ALandscape> It(World); It; ++It)
        {
            Landscape = *It;
            break;
        }
        if (!Landscape)
            throw std::runtime_error("No Landscape actor found in the current level");

        ULandscapeInfo* Info = Landscape->GetLandscapeInfo();
        if (!Info)
            throw std::runtime_error("Landscape has no LandscapeInfo");

        // Check if layer already exists
        for (const FLandscapeInfoLayerSettings& Layer : Info->Layers)
        {
            if (Layer.GetLayerName().ToString() == LayerName)
            {
                TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
                Data->SetStringField(TEXT("layer_name"), LayerName);
                Data->SetBoolField(TEXT("already_existed"), true);
                return SuccessWithData(Data);
            }
        }

        // Layer info objects must be created as assets; we inform the user
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("add_landscape_layer: To add a new layer, create a LandscapeLayerInfoObject asset in the Content Browser and assign it in the Landscape material. Use 'get_landscape_info' to see existing layers."));
        return R;
    }));

    // import_heightmap
    Router->Register(TEXT("import_heightmap"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("import_heightmap requires the FLandscapeEditorUtils::SetHeightmapData or LandscapeImport APIs which run within the LandscapeEditorMode context. Use the Landscape Import UI in the editor or Python: unreal.EditorLevelLibrary with a heightmap PNG/RAW file."));
        return R;
    }));

    // get_landscape_info
    Router->Register(TEXT("get_landscape_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        TArray<TSharedPtr<FJsonValue>> LandscapeArr;

        for (TActorIterator<ALandscape> It(World); It; ++It)
        {
            ALandscape* Landscape = *It;
            if (!Landscape) continue;

            TSharedPtr<FJsonObject> LandData = MakeShared<FJsonObject>();
            LandData->SetStringField(TEXT("label"),    Landscape->GetActorLabel());
            LandData->SetStringField(TEXT("path"),     Landscape->GetPathName());

            // Location
            const FVector Loc = Landscape->GetActorLocation();
            TSharedPtr<FJsonObject> LocObj = MakeShared<FJsonObject>();
            LocObj->SetNumberField(TEXT("x"), Loc.X);
            LocObj->SetNumberField(TEXT("y"), Loc.Y);
            LocObj->SetNumberField(TEXT("z"), Loc.Z);
            LandData->SetObjectField(TEXT("location"), LocObj);

            // Scale
            const FVector Scale = Landscape->GetActorScale3D();
            TSharedPtr<FJsonObject> ScaleObj = MakeShared<FJsonObject>();
            ScaleObj->SetNumberField(TEXT("x"), Scale.X);
            ScaleObj->SetNumberField(TEXT("y"), Scale.Y);
            ScaleObj->SetNumberField(TEXT("z"), Scale.Z);
            LandData->SetObjectField(TEXT("scale"), ScaleObj);

            // Landscape info
            ULandscapeInfo* Info = Landscape->GetLandscapeInfo();
            if (Info)
            {
                LandData->SetNumberField(TEXT("component_count_x"), (double)Info->ComponentSizeQuads);
                // proxy_count: Info->Proxies not available in UE 5.7; omitted

                // Layers
                TArray<TSharedPtr<FJsonValue>> LayerArr;
                for (const FLandscapeInfoLayerSettings& Layer : Info->Layers)
                {
                    TSharedPtr<FJsonObject> LayerObj = MakeShared<FJsonObject>();
                    LayerObj->SetStringField(TEXT("name"), Layer.GetLayerName().ToString());
                    if (Layer.LayerInfoObj)
                    {
                        LayerObj->SetStringField(TEXT("layer_info_path"), Layer.LayerInfoObj->GetPathName());
                        // bNoWeightBlend removed in UE 5.7
                    }
                    LayerArr.Add(MakeShared<FJsonValueObject>(LayerObj));
                }
                LandData->SetArrayField(TEXT("layers"), LayerArr);
                LandData->SetNumberField(TEXT("layer_count"), (double)LayerArr.Num());
            }

            // Material
            if (Landscape->LandscapeMaterial)
                LandData->SetStringField(TEXT("material"), Landscape->LandscapeMaterial->GetPathName());

            // Component resolution
            LandData->SetNumberField(TEXT("component_size_quads"), (double)Landscape->ComponentSizeQuads);
            LandData->SetNumberField(TEXT("num_subsections"),      (double)Landscape->NumSubsections);
            LandData->SetNumberField(TEXT("subsection_size_quads"),(double)Landscape->SubsectionSizeQuads);

            LandscapeArr.Add(MakeShared<FJsonValueObject>(LandData));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("landscapes"),   LandscapeArr);
        Data->SetNumberField(TEXT("count"),        (double)LandscapeArr.Num());
        return SuccessWithData(Data);
    }));
}
