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
#include "LandscapeEdit.h"
#include "LandscapeEditLayer.h"
#include "LandscapeDataAccess.h"
#include "LandscapeUtils.h"
#include "LandscapeSubsystem.h"
#include "LandscapeComponent.h"
#include "Materials/MaterialInterface.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"

namespace MCPLandscapeHelpers
{
    static ALandscape* FindLandscape(const FString& Label)
    {
        UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
        if (!World) throw std::runtime_error("No editor world available");
        for (TActorIterator<ALandscape> It(World); It; ++It)
        {
            if (Label.IsEmpty() || It->GetActorLabel() == Label || It->GetName() == Label)
                return *It;
        }
        throw std::runtime_error(Label.IsEmpty()
            ? "No Landscape in the current level (create one with create_landscape)"
            : TCHAR_TO_UTF8(*FString::Printf(TEXT("Landscape '%s' not found"), *Label)));
    }

    /** Edit layer that sculpt/paint should write to: the current editing layer or the first one. */
    static FGuid TargetEditLayer(ALandscape* Landscape)
    {
        const FGuid& Editing = Landscape->GetEditingLayer();
        if (Editing.IsValid()) return Editing;
        if (const ULandscapeEditLayerBase* First = Landscape->GetEditLayerConst(0))
            return First->GetGuid();
        return FGuid();
    }

    struct FBrushRegion
    {
        int32 X1, Y1, X2, Y2;
        double CX, CY, R;   // brush center/radius in landscape vertex space
    };

    static FBrushRegion MakeRegion(ALandscape* Landscape, ULandscapeInfo* Info, const FVector2D& WorldXY, float WorldRadius)
    {
        const FTransform LtoW = Landscape->LandscapeActorToWorld();
        const FVector Local = LtoW.InverseTransformPosition(FVector(WorldXY.X, WorldXY.Y, LtoW.GetLocation().Z));
        const double R = WorldRadius / FMath::Max(1e-3, FMath::Abs(LtoW.GetScale3D().X));
        int32 MinX, MinY, MaxX, MaxY;
        if (!Info->GetLandscapeExtent(MinX, MinY, MaxX, MaxY))
            throw std::runtime_error("Landscape has no extent (no components)");
        FBrushRegion Reg;
        Reg.CX = Local.X; Reg.CY = Local.Y; Reg.R = R;
        Reg.X1 = FMath::Clamp(FMath::FloorToInt(Local.X - R), MinX, MaxX);
        Reg.Y1 = FMath::Clamp(FMath::FloorToInt(Local.Y - R), MinY, MaxY);
        Reg.X2 = FMath::Clamp(FMath::CeilToInt(Local.X + R),  MinX, MaxX);
        Reg.Y2 = FMath::Clamp(FMath::CeilToInt(Local.Y + R),  MinY, MaxY);
        if (Reg.X1 >= Reg.X2 || Reg.Y1 >= Reg.Y2)
            throw std::runtime_error("The brush does not overlap the landscape");
        return Reg;
    }

    /** 1 inside the core, smooth fade to 0 at the radius. */
    static double Falloff(double Dist, double R, double FalloffFrac)
    {
        if (Dist >= R) return 0.0;
        const double Core = R * (1.0 - FMath::Clamp(FalloffFrac, 0.0, 1.0));
        if (Dist <= Core) return 1.0;
        const double T = (Dist - Core) / FMath::Max(1e-6, R - Core);
        return 0.5 * (1.0 + FMath::Cos(T * PI));
    }

    static void ParseXY(const FString& Str, FVector2D& Out)
    {
        TArray<float> N = MCPTypeParser::ExtractNumbers(Str);
        if (N.Num() < 2) throw std::runtime_error("position must be 'x,y'");
        Out = FVector2D(N[0], N[1]);
    }

    /** Valid (sections per component, quads per section) for a heightmap of W x H vertices. */
    static bool FindLayout(int32 W, int32 H, int32& OutSections, int32& OutQuads, int32& OutCompX, int32& OutCompY)
    {
        const int32 Quads[] = { 63, 127, 255, 31, 15, 7 };
        for (int32 Sections : { 1, 2 })
        {
            for (int32 Q : Quads)
            {
                const int32 QPC = Q * Sections;
                if ((W - 1) % QPC == 0 && (H - 1) % QPC == 0)
                {
                    const int32 CX = (W - 1) / QPC, CY = (H - 1) / QPC;
                    if (CX >= 1 && CY >= 1 && CX <= 32 && CY <= 32)
                    {
                        OutSections = Sections; OutQuads = Q; OutCompX = CX; OutCompY = CY;
                        return true;
                    }
                }
            }
        }
        return false;
    }

    /** Spawn and import a landscape like the editor's "New Landscape" panel (location = center). */
    static ALandscape* SpawnLandscape(UWorld* World, const FVector& Center, const FVector& Scale, int32 Sections, int32 Quads,
                                      int32 CompX, int32 CompY, TArray<uint16>& Heights, UMaterialInterface* Material, const FString& Label)
    {
        const int32 QPC = Sections * Quads;
        const int32 SizeX = CompX * QPC + 1;
        const int32 SizeY = CompY * QPC + 1;
        check(Heights.Num() == SizeX * SizeY);

        const FVector Offset = FTransform(FRotator::ZeroRotator, FVector::ZeroVector, Scale)
            .TransformVector(FVector(-CompX * QPC / 2.0, -CompY * QPC / 2.0, 0.0));

        ALandscape* Landscape = World->SpawnActor<ALandscape>(Center + Offset, FRotator::ZeroRotator);
        if (!Landscape) throw std::runtime_error("Failed to spawn ALandscape");
        Landscape->LandscapeMaterial = Material;
        Landscape->SetActorRelativeScale3D(Scale);
        Landscape->StaticLightingLOD = FMath::DivideAndRoundUp(FMath::CeilLogTwo((SizeX * SizeY) / (2048 * 2048) + 1), (uint32)2);

        TMap<FGuid, TArray<uint16>> HeightDataPerLayers;
        HeightDataPerLayers.Add(FGuid(), MoveTemp(Heights));
        TMap<FGuid, TArray<FLandscapeImportLayerInfo>> MaterialLayerDataPerLayers;
        MaterialLayerDataPerLayers.Add(FGuid(), TArray<FLandscapeImportLayerInfo>());

        Landscape->Import(FGuid::NewGuid(), 0, 0, SizeX - 1, SizeY - 1, Sections, Quads, HeightDataPerLayers, TEXT(""),
            MaterialLayerDataPerLayers, ELandscapeImportAlphamapType::Additive, TArrayView<const FLandscapeLayer>());

        Landscape->SetActorLabel(Label.IsEmpty() ? FString(TEXT("Landscape")) : Label);
        ULandscapeInfo* Info = Landscape->GetLandscapeInfo();
        if (!Info) throw std::runtime_error("Landscape import produced no LandscapeInfo");
        Info->UpdateLayerInfoMap(Landscape);

        // World Partition: split into streaming proxies like the editor does
        if (ULandscapeSubsystem* LS = World->GetSubsystem<ULandscapeSubsystem>())
        {
            if (LS->IsGridBased())
                LS->ChangeGridSize(Info, 2);
        }
        return Landscape;
    }

    static TSharedPtr<FJsonObject> Describe(ALandscape* Landscape)
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("label"), Landscape->GetActorLabel());
        Data->SetStringField(TEXT("path"),  Landscape->GetPathName());
        if (ULandscapeInfo* Info = Landscape->GetLandscapeInfo())
        {
            int32 MinX, MinY, MaxX, MaxY;
            if (Info->GetLandscapeExtent(MinX, MinY, MaxX, MaxY))
            {
                Data->SetNumberField(TEXT("vertices_x"), (double)(MaxX - MinX + 1));
                Data->SetNumberField(TEXT("vertices_y"), (double)(MaxY - MinY + 1));
            }
        }
        FBox Bounds(ForceInit);
        if (ULandscapeInfo* Info = Landscape->GetLandscapeInfo())
        {
            int32 MinX, MinY, MaxX, MaxY;
            if (Info->GetLandscapeExtent(MinX, MinY, MaxX, MaxY))
            {
                const FTransform T = Landscape->LandscapeActorToWorld();
                Bounds += T.TransformPosition(FVector(MinX, MinY, 0));
                Bounds += T.TransformPosition(FVector(MaxX, MaxY, 0));
            }
        }
        Data->SetStringField(TEXT("bounds_min"), Bounds.Min.ToString());
        Data->SetStringField(TEXT("bounds_max"), Bounds.Max.ToString());
        return Data;
    }

    /** Decode a heightmap file to 16-bit samples. */
    static void LoadHeightmap(const FString& Path, int32 InW, int32 InH, TArray<uint16>& Out, int32& OutW, int32& OutH)
    {
        TArray<uint8> Bytes;
        if (!FFileHelper::LoadFileToArray(Bytes, *Path))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Cannot read heightmap file: %s"), *Path)));
        const FString Ext = FPaths::GetExtension(Path).ToLower();
        if (Ext == TEXT("png"))
        {
            IImageWrapperModule& IWM = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
            TSharedPtr<IImageWrapper> W = IWM.CreateImageWrapper(EImageFormat::PNG);
            if (!W.IsValid() || !W->SetCompressed(Bytes.GetData(), Bytes.Num()))
                throw std::runtime_error("Not a valid PNG file");
            OutW = (int32)W->GetWidth();
            OutH = (int32)W->GetHeight();
            TArray<uint8> Raw;
            if (W->GetBitDepth() >= 16)
            {
                if (!W->GetRaw(ERGBFormat::Gray, 16, Raw)) throw std::runtime_error("Could not decode the 16-bit PNG");
                Out.SetNumUninitialized(OutW * OutH);
                FMemory::Memcpy(Out.GetData(), Raw.GetData(), FMath::Min<int64>(Raw.Num(), (int64)Out.Num() * 2));
            }
            else
            {
                if (!W->GetRaw(ERGBFormat::Gray, 8, Raw)) throw std::runtime_error("Could not decode the PNG");
                Out.SetNumUninitialized(OutW * OutH);
                for (int32 i = 0; i < Out.Num(); ++i) Out[i] = (uint16)(Raw[i] * 257);
            }
        }
        else if (Ext == TEXT("r16") || Ext == TEXT("raw"))
        {
            const int32 Count = Bytes.Num() / 2;
            OutW = InW; OutH = InH;
            if (OutW <= 0 || OutH <= 0)
            {
                const int32 Side = FMath::RoundToInt(FMath::Sqrt((double)Count));
                if (Side * Side != Count) throw std::runtime_error("RAW heightmap is not square: pass width and height");
                OutW = OutH = Side;
            }
            if (OutW * OutH != Count)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("RAW size mismatch: %d samples, %dx%d expected"), Count, OutW, OutH)));
            Out.SetNumUninitialized(Count);
            FMemory::Memcpy(Out.GetData(), Bytes.GetData(), (SIZE_T)Count * 2);   // little-endian 16-bit
        }
        else
        {
            throw std::runtime_error("Unsupported heightmap format: use .png (16-bit grayscale) or .r16/.raw");
        }
    }
}

void FMCPLandscapeCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_landscape
    Router->Register(TEXT("create_landscape"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPLandscapeHelpers;
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        const int32 Sections = GetInt(Params, TEXT("sections_per_component"), 1);
        const int32 Quads    = GetInt(Params, TEXT("quads_per_section"), 63);
        const int32 CompX    = GetInt(Params, TEXT("components_x"), 8);
        const int32 CompY    = GetInt(Params, TEXT("components_y"), 8);
        if (Sections != 1 && Sections != 2) throw std::runtime_error("sections_per_component must be 1 or 2");
        if (Quads != 7 && Quads != 15 && Quads != 31 && Quads != 63 && Quads != 127 && Quads != 255)
            throw std::runtime_error("quads_per_section must be 7, 15, 31, 63, 127 or 255");
        if (CompX < 1 || CompY < 1 || CompX > 32 || CompY > 32)
            throw std::runtime_error("components_x/components_y must be 1-32");

        const FVector Center = HasParam(Params, TEXT("location")) ? MCPTypeParser::ParseVector(GetStr(Params, TEXT("location"))) : FVector::ZeroVector;
        const FVector Scale  = HasParam(Params, TEXT("scale"))    ? MCPTypeParser::ParseVector(GetStr(Params, TEXT("scale")))    : FVector(100.0);
        UMaterialInterface* Material = nullptr;
        const FString MatPath = GetStr(Params, TEXT("material"));
        if (!MatPath.IsEmpty())
        {
            Material = LoadObject<UMaterialInterface>(nullptr, *MatPath);
            if (!Material) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Material not found: %s"), *MatPath)));
        }

        const int32 SizeX = CompX * Sections * Quads + 1;
        const int32 SizeY = CompY * Sections * Quads + 1;
        TArray<uint16> Heights;
        Heights.Init((uint16)LandscapeDataAccess::MidValue, SizeX * SizeY);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateLandscape", "MCP Create Landscape"));
        ALandscape* Landscape = SpawnLandscape(World, Center, Scale, Sections, Quads, CompX, CompY, Heights, Material, GetStr(Params, TEXT("label")));

        TSharedPtr<FJsonObject> Data = Describe(Landscape);
        Data->SetNumberField(TEXT("components_x"), (double)CompX);
        Data->SetNumberField(TEXT("components_y"), (double)CompY);
        Data->SetNumberField(TEXT("component_count"), (double)Landscape->LandscapeComponents.Num());
        return SuccessWithData(Data);
    }));

    // sculpt_landscape
    Router->Register(TEXT("sculpt_landscape"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPLandscapeHelpers;
        ThrowIfPIE();
        ALandscape* Landscape = FindLandscape(GetStr(Params, TEXT("label")));
        ULandscapeInfo* Info = Landscape->GetLandscapeInfo();
        if (!Info) throw std::runtime_error("Landscape has no LandscapeInfo");

        FVector2D XY; ParseXY(GetStr(Params, TEXT("position")), XY);
        const float Radius = GetFloat(Params, TEXT("radius"), 0.f);
        if (Radius <= 0.f) throw std::runtime_error("radius must be > 0");
        const double Strength = FMath::Clamp((double)GetFloat(Params, TEXT("strength"), 0.5f), 0.0, 1.0);
        const double FalloffFrac = GetFloat(Params, TEXT("falloff"), 0.5f);
        FString Tool = GetStr(Params, TEXT("tool"), TEXT("Raise"));
        if (Tool == TEXT("Sculpt")) Tool = TEXT("Raise");
        if (Tool != TEXT("Raise") && Tool != TEXT("Lower") && Tool != TEXT("Smooth") && Tool != TEXT("Flatten"))
            throw std::runtime_error("tool must be Raise, Lower, Smooth or Flatten");

        const FBrushRegion Reg = MakeRegion(Landscape, Info, XY, Radius);
        const FTransform LtoW = Landscape->LandscapeActorToWorld();
        const double ZScale = FMath::Max(1e-3, (double)LtoW.GetScale3D().Z) * LANDSCAPE_ZSCALE;   // world units per height step

        const FGuid Layer = TargetEditLayer(Landscape);
        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SculptLandscape", "MCP Sculpt Landscape"));
        int32 Changed = 0;
        double MaxDelta = 0.0;
        {
            FScopedSetLandscapeEditingLayer Scope(Landscape, Layer, [Landscape] { Landscape->RequestLayersContentUpdate(ELandscapeLayerUpdateMode::Update_All); });
            FLandscapeEditDataInterface Edit(Info);

            int32 X1 = Reg.X1, Y1 = Reg.Y1, X2 = Reg.X2, Y2 = Reg.Y2;
            const int32 W = X2 - X1 + 1, H = Y2 - Y1 + 1;
            TArray<uint16> Data;
            Data.SetNumZeroed(W * H);
            Edit.GetHeightData(X1, Y1, X2, Y2, Data.GetData(), 0);
            const TArray<uint16> Orig = Data;

            const int32 CIx = FMath::Clamp(FMath::RoundToInt(Reg.CX) - Reg.X1, 0, W - 1);
            const int32 CIy = FMath::Clamp(FMath::RoundToInt(Reg.CY) - Reg.Y1, 0, H - 1);
            double Target = Orig[CIy * W + CIx];
            if (Tool == TEXT("Flatten") && HasParam(Params, TEXT("target_height")))
                Target = (GetFloat(Params, TEXT("target_height")) - LtoW.GetLocation().Z) / ZScale + LandscapeDataAccess::MidValue;
            const double Step = (double)GetFloat(Params, TEXT("height"), 500.f) / ZScale;   // height steps at strength 1

            for (int32 y = 0; y < H; ++y)
            {
                for (int32 x = 0; x < W; ++x)
                {
                    const double Dist = FVector2D::Distance(FVector2D(Reg.X1 + x, Reg.Y1 + y), FVector2D(Reg.CX, Reg.CY));
                    const double Wt = Falloff(Dist, Reg.R, FalloffFrac) * Strength;
                    if (Wt <= 0.0) continue;
                    const int32 i = y * W + x;
                    double V = Orig[i];
                    if (Tool == TEXT("Raise"))        V += Step * Wt;
                    else if (Tool == TEXT("Lower"))   V -= Step * Wt;
                    else if (Tool == TEXT("Flatten")) V = FMath::Lerp(V, Target, Wt);
                    else
                    {
                        double Sum = 0.0; int32 N = 0;
                        for (int32 dy = -1; dy <= 1; ++dy)
                            for (int32 dx = -1; dx <= 1; ++dx)
                            {
                                const int32 xx = x + dx, yy = y + dy;
                                if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                                Sum += Orig[yy * W + xx]; ++N;
                            }
                        V = FMath::Lerp(V, Sum / FMath::Max(1, N), Wt);
                    }
                    const uint16 NewV = (uint16)FMath::Clamp(FMath::RoundToInt(V), 0, 65535);
                    if (NewV != Data[i])
                    {
                        MaxDelta = FMath::Max(MaxDelta, FMath::Abs((double)NewV - (double)Orig[i]) * ZScale);
                        Data[i] = NewV;
                        ++Changed;
                    }
                }
            }
            if (Changed > 0)
                Edit.SetHeightData(X1, Y1, X2, Y2, Data.GetData(), 0, true);
            Edit.Flush();
        }

        TSharedPtr<FJsonObject> Out = Describe(Landscape);
        Out->SetStringField(TEXT("tool"), Tool);
        Out->SetNumberField(TEXT("vertices_changed"), (double)Changed);
        Out->SetNumberField(TEXT("max_height_change"), MaxDelta);
        Out->SetStringField(TEXT("edit_layer"), Layer.ToString());
        return SuccessWithData(Out);
    }));

    // paint_landscape_layer
    Router->Register(TEXT("paint_landscape_layer"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPLandscapeHelpers;
        ThrowIfPIE();
        ALandscape* Landscape = FindLandscape(GetStr(Params, TEXT("label")));
        ULandscapeInfo* Info = Landscape->GetLandscapeInfo();
        if (!Info) throw std::runtime_error("Landscape has no LandscapeInfo");
        const FString LayerName = GetStr(Params, TEXT("layer_name"));
        if (LayerName.IsEmpty()) throw std::runtime_error("layer_name is required");
        ULandscapeLayerInfoObject* LayerInfo = Info->GetLayerInfoByName(FName(*LayerName));
        if (!LayerInfo)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Landscape has no layer info for '%s'. Create it with add_landscape_layer first."), *LayerName)));

        FVector2D XY; ParseXY(GetStr(Params, TEXT("position")), XY);
        const float Radius = GetFloat(Params, TEXT("radius"), 0.f);
        if (Radius <= 0.f) throw std::runtime_error("radius must be > 0");
        const double Strength = FMath::Clamp((double)GetFloat(Params, TEXT("strength"), 1.f), 0.0, 1.0);
        const double FalloffFrac = GetFloat(Params, TEXT("falloff"), 0.5f);
        const FBrushRegion Reg = MakeRegion(Landscape, Info, XY, Radius);

        const FGuid Layer = TargetEditLayer(Landscape);
        FScopedTransaction Transaction(NSLOCTEXT("MCP", "PaintLandscape", "MCP Paint Landscape Layer"));
        int32 Changed = 0;
        {
            FScopedSetLandscapeEditingLayer Scope(Landscape, Layer, [Landscape] { Landscape->RequestLayersContentUpdate(ELandscapeLayerUpdateMode::Update_All); });
            FLandscapeEditDataInterface Edit(Info);
            int32 X1 = Reg.X1, Y1 = Reg.Y1, X2 = Reg.X2, Y2 = Reg.Y2;
            const int32 W = X2 - X1 + 1, H = Y2 - Y1 + 1;
            TArray<uint8> Data;
            Data.SetNumZeroed(W * H);
            Edit.GetWeightData(LayerInfo, X1, Y1, X2, Y2, Data.GetData(), 0);
            for (int32 y = 0; y < H; ++y)
            {
                for (int32 x = 0; x < W; ++x)
                {
                    const double Dist = FVector2D::Distance(FVector2D(Reg.X1 + x, Reg.Y1 + y), FVector2D(Reg.CX, Reg.CY));
                    const double Wt = Falloff(Dist, Reg.R, FalloffFrac) * Strength;
                    if (Wt <= 0.0) continue;
                    const int32 i = y * W + x;
                    const uint8 NewV = (uint8)FMath::Clamp(FMath::RoundToInt(FMath::Lerp((double)Data[i], 255.0, Wt)), 0, 255);
                    if (NewV != Data[i]) { Data[i] = NewV; ++Changed; }
                }
            }
            if (Changed > 0)
                Edit.SetAlphaData(LayerInfo, X1, Y1, X2, Y2, Data.GetData(), 0);
            Edit.Flush();
        }

        TSharedPtr<FJsonObject> Out = Describe(Landscape);
        Out->SetStringField(TEXT("layer_name"), LayerName);
        Out->SetNumberField(TEXT("vertices_changed"), (double)Changed);
        return SuccessWithData(Out);
    }));

    // add_landscape_layer
    Router->Register(TEXT("add_landscape_layer"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPLandscapeHelpers;
        ThrowIfPIE();
        const FString LayerName = GetStr(Params, TEXT("layer_name"), TEXT(""));
        if (LayerName.IsEmpty()) throw std::runtime_error("layer_name is required");
        ALandscape* Landscape = FindLandscape(GetStr(Params, TEXT("label")));
        ULandscapeInfo* Info = Landscape->GetLandscapeInfo();
        if (!Info) throw std::runtime_error("Landscape has no LandscapeInfo");

        if (ULandscapeLayerInfoObject* Existing = Info->GetLayerInfoByName(FName(*LayerName)))
        {
            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetStringField(TEXT("layer_name"), LayerName);
            Data->SetStringField(TEXT("layer_info"), Existing->GetPathName());
            Data->SetBoolField(TEXT("already_existed"), true);
            return SuccessWithData(Data);
        }

        FString Folder = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Landscape/LayerInfos"));
        while (Folder.EndsWith(TEXT("/"))) Folder.LeftChopInline(1);
        const FString FileName = LayerName + TEXT("_LayerInfo");
        ULandscapeLayerInfoObject* LayerInfo = LoadObject<ULandscapeLayerInfoObject>(nullptr,
            *(Folder / FileName + TEXT(".") + FileName), nullptr, LOAD_NoWarn | LOAD_Quiet);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddLandscapeLayer", "MCP Add Landscape Layer"));
        bool bCreated = false;
        if (!LayerInfo)
        {
            LayerInfo = UE::Landscape::CreateTargetLayerInfo(FName(*LayerName), Folder, FileName);
            bCreated = LayerInfo != nullptr;
        }
        if (!LayerInfo) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Could not create layer info at %s/%s"), *Folder, *FileName)));

        Landscape->Modify();
        Landscape->AddTargetLayer(FName(*LayerName), FLandscapeTargetLayerSettings(LayerInfo));
        Info->UpdateLayerInfoMap(Landscape);
        const int32 Idx = Info->GetLayerInfoIndex(FName(*LayerName));
        if (Idx != INDEX_NONE && !Info->Layers[Idx].LayerInfoObj)
            Info->Layers[Idx].LayerInfoObj = LayerInfo;

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("layer_name"), LayerName);
        Data->SetStringField(TEXT("layer_info"), LayerInfo->GetPathName());
        Data->SetBoolField  (TEXT("created_asset"), bCreated);
        Data->SetBoolField  (TEXT("registered"), Info->GetLayerInfoByName(FName(*LayerName)) != nullptr);
        return SuccessWithData(Data);
    }));

    // import_heightmap
    Router->Register(TEXT("import_heightmap"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPLandscapeHelpers;
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");
        const FString FilePath = GetStr(Params, TEXT("file_path"));
        if (FilePath.IsEmpty()) throw std::runtime_error("file_path is required");

        TArray<uint16> Heights;
        int32 W = 0, H = 0;
        LoadHeightmap(FilePath, GetInt(Params, TEXT("width"), 0), GetInt(Params, TEXT("height"), 0), Heights, W, H);

        const FString Label = GetStr(Params, TEXT("label"));
        ALandscape* Target = nullptr;
        if (!GetBool(Params, TEXT("create_new"), false))
        {
            for (TActorIterator<ALandscape> It(World); It; ++It)
            {
                if (Label.IsEmpty() || It->GetActorLabel() == Label) { Target = *It; break; }
            }
            if (!Label.IsEmpty() && !Target)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Landscape '%s' not found"), *Label)));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "ImportHeightmap", "MCP Import Heightmap"));
        TSharedPtr<FJsonObject> Data;
        if (Target)
        {
            ULandscapeInfo* Info = Target->GetLandscapeInfo();
            int32 MinX, MinY, MaxX, MaxY;
            if (!Info || !Info->GetLandscapeExtent(MinX, MinY, MaxX, MaxY))
                throw std::runtime_error("Target landscape has no extent");
            const int32 LW = MaxX - MinX + 1, LH = MaxY - MinY + 1;
            if (LW != W || LH != H)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("Heightmap is %dx%d but landscape '%s' is %dx%d vertices. Resize the file, or pass create_new=true."),
                    W, H, *Target->GetActorLabel(), LW, LH)));
            {
                FScopedSetLandscapeEditingLayer Scope(Target, TargetEditLayer(Target), [Target] { Target->RequestLayersContentUpdate(ELandscapeLayerUpdateMode::Update_All); });
                FLandscapeEditDataInterface Edit(Info);
                Edit.SetHeightData(MinX, MinY, MaxX, MaxY, Heights.GetData(), 0, true);
                Edit.Flush();
            }
            Data = Describe(Target);
            Data->SetStringField(TEXT("mode"), TEXT("replaced_heights"));
        }
        else
        {
            int32 Sections, Quads, CompX, CompY;
            if (!FindLayout(W, H, Sections, Quads, CompX, CompY))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("%dx%d is not a valid landscape size. Use N*63+1 (e.g. 505, 1009, 2017), N*127+1 (e.g. 1017, 2033) or N*255+1 vertices per side."), W, H)));
            const FVector Center = HasParam(Params, TEXT("location")) ? MCPTypeParser::ParseVector(GetStr(Params, TEXT("location"))) : FVector::ZeroVector;
            const FVector Scale  = HasParam(Params, TEXT("scale"))    ? MCPTypeParser::ParseVector(GetStr(Params, TEXT("scale")))    : FVector(100.0);
            ALandscape* Landscape = SpawnLandscape(World, Center, Scale, Sections, Quads, CompX, CompY, Heights, nullptr, Label);
            Landscape->ReimportHeightmapFilePath = FilePath;
            Data = Describe(Landscape);
            Data->SetStringField(TEXT("mode"), TEXT("created_landscape"));
            Data->SetNumberField(TEXT("sections_per_component"), (double)Sections);
            Data->SetNumberField(TEXT("quads_per_section"), (double)Quads);
        }
        Data->SetNumberField(TEXT("width"),  (double)W);
        Data->SetNumberField(TEXT("height"), (double)H);
        Data->SetStringField(TEXT("file"),   FilePath);
        return SuccessWithData(Data);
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
