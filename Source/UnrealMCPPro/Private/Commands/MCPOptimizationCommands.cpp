#include "Commands/MCPOptimizationCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EditorViewportClient.h"
#include "LevelEditorViewport.h"
#include "SceneView.h"
#include "EngineUtils.h"
#include "Engine/StaticMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Texture.h"
#include "Scalability.h"
#include "HAL/IConsoleManager.h"
#include <stdexcept>

// Helper to set a float console variable
static void SetCVarFloat(const TCHAR* VarName, float Value)
{
    IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(VarName);
    if (CVar) CVar->Set(Value, ECVF_SetByCode);
}

static void SetCVarInt(const TCHAR* VarName, int32 Value)
{
    IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(VarName);
    if (CVar) CVar->Set(Value, ECVF_SetByCode);
}

void FMCPOptimizationCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // get_scene_stats
    Router->Register(TEXT("get_scene_stats"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        int32 TotalActors = 0;
        int32 StaticMeshActors = 0;
        int32 TotalTriangles = 0;
        int32 TotalInstances = 0;

        for (TActorIterator<AActor> It(World); It; ++It)
        {
            ++TotalActors;
            AStaticMeshActor* SMA = Cast<AStaticMeshActor>(*It);
            if (SMA)
            {
                ++StaticMeshActors;
                UStaticMeshComponent* SMC = SMA->GetStaticMeshComponent();
                if (SMC && SMC->GetStaticMesh())
                {
                    ++TotalInstances;
                    if (SMC->GetStaticMesh()->GetRenderData() &&
                        SMC->GetStaticMesh()->GetRenderData()->LODResources.Num() > 0)
                    {
                        TotalTriangles += SMC->GetStaticMesh()->GetRenderData()->LODResources[0].GetNumTriangles();
                    }
                }
            }
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetNumberField(TEXT("total_actors"),           (double)TotalActors);
        Data->SetNumberField(TEXT("static_mesh_actors"),     (double)StaticMeshActors);
        Data->SetNumberField(TEXT("total_triangles_lod0"),   (double)TotalTriangles);
        Data->SetNumberField(TEXT("static_mesh_instances"),  (double)TotalInstances);
        Data->SetStringField(TEXT("level"),                  World->GetCurrentLevel()
            ? World->GetCurrentLevel()->GetPathName() : TEXT("None"));
        return SuccessWithData(Data);
    }));

    // get_texture_stats
    Router->Register(TEXT("get_texture_stats"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        const int32 MaxTextures = GetInt(Params, TEXT("max_results"), 100);

        // Count them all first: the totals are about the project, only the list is cut
        TArray<TPair<UTexture2D*, int64>> All;
        int64 TotalSizeBytes = 0;
        for (TObjectIterator<UTexture2D> It; It; ++It)
        {
            if (It->GetOutermost() == GetTransientPackage()) continue;
            const int64 Size = It->CalcTextureMemorySizeEnum(TMC_AllMips);
            TotalSizeBytes += Size;
            All.Emplace(*It, Size);
        }
        All.Sort([](const TPair<UTexture2D*, int64>& A, const TPair<UTexture2D*, int64>& B) { return A.Value > B.Value; });
        const int32 TotalTextures = All.Num();

        TArray<TSharedPtr<FJsonValue>> TexArr;
        for (const auto& Pair : All)
        {
            if (TexArr.Num() >= MaxTextures) break;
            UTexture2D* Tex = Pair.Key;
            const int64 MemSize = Pair.Value;

            TSharedPtr<FJsonObject> TexData = MakeShared<FJsonObject>();
            TexData->SetStringField(TEXT("name"),        Tex->GetName());
            TexData->SetStringField(TEXT("path"),        Tex->GetPathName());
            // Pixel format info
            if (UTexture2D* T2D = Cast<UTexture2D>(Tex))
            {
                TexData->SetStringField(TEXT("format"), GPixelFormats[T2D->GetPixelFormat()].Name);
            }
            TexData->SetNumberField(TEXT("size_bytes"),  (double)MemSize);
            TexData->SetNumberField(TEXT("size_kb"),     (double)(MemSize / 1024));

            if (UTexture2D* Tex2D = Cast<UTexture2D>(Tex))
            {
                TexData->SetNumberField(TEXT("width"),        (double)Tex2D->GetSizeX());
                TexData->SetNumberField(TEXT("height"),       (double)Tex2D->GetSizeY());
                TexData->SetNumberField(TEXT("mip_count"),    (double)Tex2D->GetNumMips());
                TexData->SetBoolField  (TEXT("has_nanite"),   false); // textures don't have nanite
            }

            TexArr.Add(MakeShared<FJsonValueObject>(TexData));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("textures"),              TexArr);
        Data->SetNumberField(TEXT("shown_count"),           (double)TexArr.Num());
        Data->SetBoolField  (TEXT("truncated"),             TexArr.Num() < TotalTextures);
        Data->SetStringField(TEXT("order"),                 TEXT("largest first; loaded textures only, the engine's own included"));
        Data->SetNumberField(TEXT("total_texture_count"),   (double)TotalTextures);
        Data->SetNumberField(TEXT("total_size_bytes"),      (double)TotalSizeBytes);
        Data->SetNumberField(TEXT("total_size_mb"),         (double)(TotalSizeBytes / (1024 * 1024)));
        return SuccessWithData(Data);
    }));

    // set_scalability
    Router->Register(TEXT("set_scalability"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Group  = GetStr(Params, TEXT("group"), TEXT(""));
        const int32   Level  = GetInt(Params, TEXT("level"), 3);

        // Set scalability via Scalability::FQualityLevels
        Scalability::FQualityLevels Levels = Scalability::GetQualityLevels();

        if (Group == TEXT("overall") || Group.IsEmpty())
        {
            Levels.SetFromSingleQualityLevel(FMath::Clamp(Level, 0, 4));
        }
        else if (Group == TEXT("resolution"))      Levels.ResolutionQuality     = Level * 25.f; // 0=25%, 4=100%
        else if (Group == TEXT("view_distance"))   Levels.ViewDistanceQuality   = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("anti_aliasing"))   Levels.AntiAliasingQuality   = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("shadows"))         Levels.ShadowQuality         = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("global_illumination")) Levels.GlobalIlluminationQuality = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("reflections"))     Levels.ReflectionQuality     = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("post_process"))    Levels.PostProcessQuality    = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("textures"))        Levels.TextureQuality        = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("effects"))         Levels.EffectsQuality        = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("foliage"))         Levels.FoliageQuality        = FMath::Clamp(Level, 0, 4);
        else if (Group == TEXT("shading"))         Levels.ShadingQuality        = FMath::Clamp(Level, 0, 4);
        else
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown scalability group: %s. Valid: overall, resolution, view_distance, anti_aliasing, shadows, global_illumination, reflections, post_process, textures, effects, foliage, shading"), *Group)));

        Scalability::SetQualityLevels(Levels);
        Scalability::SaveState(GGameUserSettingsIni);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("group"),  Group.IsEmpty() ? TEXT("overall") : Group);
        Data->SetNumberField(TEXT("level"),  (double)Level);
        Data->SetStringField(TEXT("note"),   TEXT("Scalability settings applied. These affect the editor viewport quality."));
        return SuccessWithData(Data);
    }));

    // profile_scene
    Router->Register(TEXT("profile_scene"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        const FString Mode = GetStr(Params, TEXT("mode"), TEXT("stat"));

        if (Mode == TEXT("gpu"))
        {
            GEditor->Exec(World, TEXT("profilegpu"));
            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetStringField(TEXT("mode"),   TEXT("gpu"));
            Data->SetStringField(TEXT("result"), TEXT("GPU profile capture requested. Check the Output Log and the GPU Profile Visualizer (Window > Developer Tools > GPU Visualizer)."));
            return SuccessWithData(Data);
        }
        else if (Mode == TEXT("stat"))
        {
            // Get basic stat info
            int32 TotalActors = 0;
            int32 TotalComps  = 0;
            for (TActorIterator<AActor> It(World); It; ++It)
            {
                ++TotalActors;
                TArray<UActorComponent*> Comps;
                (*It)->GetComponents(Comps);
                TotalComps += Comps.Num();
            }

            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetNumberField(TEXT("actor_count"),     (double)TotalActors);
            Data->SetNumberField(TEXT("component_count"), (double)TotalComps);
            Data->SetStringField(TEXT("note"),            TEXT("For full performance profiling, use Unreal Insights (UnrealInsights.exe) or stat GPU / stat RHI in the editor viewport."));
            return SuccessWithData(Data);
        }
        else
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown profile mode: %s. Valid: stat, gpu"), *Mode)));
        }
    }));
}
