#include "Commands/MCPFoliageCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "InstancedFoliageActor.h"
#include "FoliageType.h"
#include "FoliageType_InstancedStaticMesh.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/Package.h"
#include "Misc/PackageName.h"
#include "Math/RandomStream.h"
#include "CollisionQueryParams.h"

namespace MCPFoliageHelpers
{
    static UStaticMesh* LoadMesh(const FString& Path)
    {
        if (Path.IsEmpty()) throw std::runtime_error("mesh is required");
        UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *Path);
        if (!Mesh) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Static mesh not found: %s"), *Path)));
        return Mesh;
    }

    /** A foliage type already used in the level for this mesh. */
    static UFoliageType* FindRegisteredType(UWorld* World, UStaticMesh* Mesh)
    {
        for (TActorIterator<AInstancedFoliageActor> It(World); It; ++It)
        {
            for (auto& Pair : It->GetAllInstancesFoliageType())
            {
                UFoliageType_InstancedStaticMesh* ISM = Cast<UFoliageType_InstancedStaticMesh>(Pair.Key);
                if (ISM && ISM->GetStaticMesh() == Mesh) return ISM;
            }
        }
        return nullptr;
    }

    /** FT_<Mesh> asset in Folder (created when missing). */
    static UFoliageType_InstancedStaticMesh* FindOrCreateTypeAsset(UStaticMesh* Mesh, const FString& InFolder, bool& bOutCreated)
    {
        bOutCreated = false;
        FString Folder = InFolder.IsEmpty() ? TEXT("/Game/Foliage") : InFolder;
        while (Folder.EndsWith(TEXT("/"))) Folder.LeftChopInline(1);
        const FString AssetName   = TEXT("FT_") + Mesh->GetName();
        const FString PackageName = Folder / AssetName;
        const FString ObjectPath  = PackageName + TEXT(".") + AssetName;

        if (UFoliageType_InstancedStaticMesh* Existing = LoadObject<UFoliageType_InstancedStaticMesh>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
            return Existing;

        UPackage* Package = CreatePackage(*PackageName);
        if (!Package) throw std::runtime_error("Could not create the FoliageType package");
        UFoliageType_InstancedStaticMesh* FT = NewObject<UFoliageType_InstancedStaticMesh>(
            Package, *AssetName, RF_Public | RF_Standalone | RF_Transactional);
        FT->SetStaticMesh(Mesh);
        FAssetRegistryModule::AssetCreated(FT);
        Package->MarkPackageDirty();
        bOutCreated = true;
        return FT;
    }

    static UFoliageType* ResolveType(UWorld* World, UStaticMesh* Mesh, const FString& Folder, bool& bOutCreated)
    {
        bOutCreated = false;
        if (UFoliageType* Registered = FindRegisteredType(World, Mesh)) return Registered;
        return FindOrCreateTypeAsset(Mesh, Folder, bOutCreated);
    }
}

void FMCPFoliageCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // add_foliage_type
    Router->Register(TEXT("add_foliage_type"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPFoliageHelpers;
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");
        UStaticMesh* Mesh = LoadMesh(GetStr(Params, TEXT("mesh")));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddFoliageType", "MCP Add Foliage Type"));
        bool bCreated = false;
        UFoliageType_InstancedStaticMesh* FT = FindOrCreateTypeAsset(Mesh, GetStr(Params, TEXT("asset_path")), bCreated);
        FT->Modify();
        if (HasParam(Params, TEXT("density")))
            FT->Density = FMath::Max(0.f, GetFloat(Params, TEXT("density")));
        if (HasParam(Params, TEXT("scale_min")) || HasParam(Params, TEXT("scale_max")))
        {
            const float Min = GetFloat(Params, TEXT("scale_min"), FT->ScaleX.Min);
            const float Max = GetFloat(Params, TEXT("scale_max"), FMath::Max(Min, FT->ScaleX.Max));
            FT->Scaling = EFoliageScaling::Uniform;
            FT->ScaleX = FFloatInterval(FMath::Min(Min, Max), FMath::Max(Min, Max));
        }
        FT->MarkPackageDirty();

        AInstancedFoliageActor* IFA = AInstancedFoliageActor::GetInstancedFoliageActorForCurrentLevel(World, true);
        if (!IFA) throw std::runtime_error("Could not get or create the InstancedFoliageActor for the current level");
        IFA->Modify();
        IFA->AddFoliageType(FT);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("foliage_type"), FT->GetPathName());
        Data->SetStringField(TEXT("mesh"),         Mesh->GetPathName());
        Data->SetBoolField  (TEXT("created_asset"), bCreated);
        Data->SetNumberField(TEXT("density"),      FT->Density);
        Data->SetNumberField(TEXT("scale_min"),    FT->ScaleX.Min);
        Data->SetNumberField(TEXT("scale_max"),    FT->ScaleX.Max);
        Data->SetStringField(TEXT("foliage_actor"), IFA->GetName());
        return SuccessWithData(Data);
    }));

    // paint_foliage
    Router->Register(TEXT("paint_foliage"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPFoliageHelpers;
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");
        UStaticMesh* Mesh = LoadMesh(GetStr(Params, TEXT("mesh")));
        if (!HasParam(Params, TEXT("center"))) throw std::runtime_error("center (x,y,z) is required");
        const FVector Center = MCPTypeParser::ParseVector(GetStr(Params, TEXT("center")));
        const float Radius = GetFloat(Params, TEXT("radius"), 0.f);
        if (Radius <= 0.f) throw std::runtime_error("radius must be > 0");
        const int32 Count = FMath::Clamp(GetInt(Params, TEXT("count"), 10), 1, 10000);
        const bool bAlign     = GetBool(Params, TEXT("align_to_normal"), false);
        const bool bRandomYaw = GetBool(Params, TEXT("random_yaw"), true);
        FRandomStream Rng(HasParam(Params, TEXT("seed")) ? GetInt(Params, TEXT("seed")) : FMath::Rand());

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "PaintFoliage", "MCP Paint Foliage"));
        bool bCreated = false;
        UFoliageType* FT = ResolveType(World, Mesh, TEXT(""), bCreated);

        FCollisionQueryParams QP(SCENE_QUERY_STAT(MCPPaintFoliage), true);
        for (TActorIterator<AInstancedFoliageActor> It(World); It; ++It)
            QP.AddIgnoredActor(*It);   // never stack foliage on foliage

        const float TraceHalf = FMath::Max(50000.f, Radius * 4.f);
        TArray<FFoliageInstance> Instances;
        int32 Attempts = 0;
        while (Instances.Num() < Count && Attempts < Count * 8)
        {
            ++Attempts;
            const float R = Radius * FMath::Sqrt(Rng.FRand());
            const float A = Rng.FRand() * 2.f * PI;
            const FVector XY(Center.X + R * FMath::Cos(A), Center.Y + R * FMath::Sin(A), Center.Z);
            FHitResult Hit;
            if (!World->LineTraceSingleByChannel(Hit, XY + FVector(0, 0, TraceHalf), XY - FVector(0, 0, TraceHalf), ECC_Visibility, QP))
                continue;

            FFoliageInstance Inst;
            Inst.Location = Hit.ImpactPoint;
            FQuat Rot = FRotator(0.f, bRandomYaw ? Rng.FRandRange(0.f, 360.f) : 0.f, 0.f).Quaternion();
            if (bAlign)
                Rot = FQuat::FindBetweenNormals(FVector::UpVector, Hit.ImpactNormal) * Rot;
            Inst.Rotation = Rot.Rotator();
            const float S = Rng.FRandRange(FT->ScaleX.Min, FMath::Max(FT->ScaleX.Min, FT->ScaleX.Max));
            Inst.DrawScale3D = decltype(Inst.DrawScale3D)(S, S, S);
            Instances.Add(Inst);
        }
        if (Instances.Num() == 0)
            throw std::runtime_error("No surface found under the brush (traces hit nothing within the radius)");

        // Same as AInstancedFoliageActor::AddInstances: route each instance to the IFA that owns its location
        TMap<AInstancedFoliageActor*, TArray<const FFoliageInstance*>> PerActor;
        for (const FFoliageInstance& Inst : Instances)
        {
            AInstancedFoliageActor* IFA = AInstancedFoliageActor::Get(World, true, World->PersistentLevel, Inst.Location);
            if (IFA) PerActor.FindOrAdd(IFA).Add(&Inst);
        }
        if (PerActor.Num() == 0) throw std::runtime_error("Could not get or create an InstancedFoliageActor");
        for (auto& Pair : PerActor)
        {
            Pair.Key->Modify();
            FFoliageInfo* TypeInfo = nullptr;
            if (UFoliageType* Registered = Pair.Key->AddFoliageType(FT, &TypeInfo))
                TypeInfo->AddInstances(Registered, Pair.Value);
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("foliage_type"), FT->GetPathName());
        Data->SetBoolField  (TEXT("created_foliage_type"), bCreated);
        Data->SetNumberField(TEXT("requested"), (double)Count);
        Data->SetNumberField(TEXT("placed"),    (double)Instances.Num());
        return SuccessWithData(Data);
    }));

    // remove_foliage
    Router->Register(TEXT("remove_foliage"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");
        if (!HasParam(Params, TEXT("center"))) throw std::runtime_error("center (x,y,z) is required");
        const FVector Center = MCPTypeParser::ParseVector(GetStr(Params, TEXT("center")));
        const float Radius = GetFloat(Params, TEXT("radius"), 0.f);
        if (Radius <= 0.f) throw std::runtime_error("radius must be > 0");
        const FString MeshPath = GetStr(Params, TEXT("mesh"));
        UStaticMesh* OnlyMesh = nullptr;
        if (!MeshPath.IsEmpty())
        {
            OnlyMesh = LoadObject<UStaticMesh>(nullptr, *MeshPath);
            if (!OnlyMesh) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Static mesh not found: %s"), *MeshPath)));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "RemoveFoliage", "MCP Remove Foliage"));
        const double R2 = (double)Radius * Radius;
        int32 Removed = 0;
        TArray<TSharedPtr<FJsonValue>> PerType;
        for (TActorIterator<AInstancedFoliageActor> It(World); It; ++It)
        {
            AInstancedFoliageActor* IFA = *It;
            for (auto& Pair : IFA->GetAllInstancesFoliageType())
            {
                UFoliageType* FT = Pair.Key;
                FFoliageInfo* Info = Pair.Value;
                if (!FT || !Info) continue;
                if (OnlyMesh)
                {
                    UFoliageType_InstancedStaticMesh* ISM = Cast<UFoliageType_InstancedStaticMesh>(FT);
                    if (!ISM || ISM->GetStaticMesh() != OnlyMesh) continue;
                }
                TArray<int32> Indices;
                for (int32 i = 0; i < Info->Instances.Num(); ++i)
                {
                    if (FVector::DistSquared(Info->Instances[i].Location, Center) <= R2)
                        Indices.Add(i);
                }
                if (Indices.Num() == 0) continue;
                IFA->Modify();
                Info->RemoveInstances(Indices, true);
                Removed += Indices.Num();
                TSharedPtr<FJsonObject> E = MakeShared<FJsonObject>();
                E->SetStringField(TEXT("foliage_type"), FT->GetPathName());
                E->SetNumberField(TEXT("removed"), (double)Indices.Num());
                PerType.Add(MakeShared<FJsonValueObject>(E));
            }
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetNumberField(TEXT("removed"), (double)Removed);
        Data->SetArrayField (TEXT("by_type"), PerType);
        return SuccessWithData(Data);
    }));

    // get_foliage_info
    Router->Register(TEXT("get_foliage_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        TArray<TSharedPtr<FJsonValue>> FoliageActorArr;

        for (TActorIterator<AInstancedFoliageActor> It(World); It; ++It)
        {
            AInstancedFoliageActor* IFA = *It;
            if (!IFA) continue;

            TSharedPtr<FJsonObject> IFAData = MakeShared<FJsonObject>();
            IFAData->SetStringField(TEXT("actor_label"), IFA->GetActorLabel());
            IFAData->SetStringField(TEXT("actor_path"),  IFA->GetPathName());

            TArray<TSharedPtr<FJsonValue>> TypeArr;

            // Iterate foliage mesh infos via the component map
            for (auto& Pair : IFA->GetAllInstancesFoliageType())
            {
                UFoliageType* FoliageType = Pair.Key;
                FFoliageInfo* FoliageInfo = Pair.Value;
                if (!FoliageType || !FoliageInfo) continue;

                TSharedPtr<FJsonObject> TypeObj = MakeShared<FJsonObject>();
                TypeObj->SetStringField(TEXT("foliage_type"),    FoliageType->GetName());
                TypeObj->SetStringField(TEXT("foliage_type_path"), FoliageType->GetPathName());
                TypeObj->SetNumberField(TEXT("instance_count"),  (double)FoliageInfo->GetPlacedInstanceCount());

                // If it's an ISM foliage type, get the mesh
                if (UFoliageType_InstancedStaticMesh* ISMType = Cast<UFoliageType_InstancedStaticMesh>(FoliageType))
                {
                    if (ISMType->GetStaticMesh())
                        TypeObj->SetStringField(TEXT("mesh"), ISMType->GetStaticMesh()->GetPathName());
                }

                TypeArr.Add(MakeShared<FJsonValueObject>(TypeObj));
            }

            IFAData->SetArrayField (TEXT("foliage_types"),  TypeArr);
            IFAData->SetNumberField(TEXT("type_count"),     (double)TypeArr.Num());
            FoliageActorArr.Add(MakeShared<FJsonValueObject>(IFAData));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("foliage_actors"), FoliageActorArr);
        Data->SetNumberField(TEXT("count"),          (double)FoliageActorArr.Num());
        return SuccessWithData(Data);
    }));
}
