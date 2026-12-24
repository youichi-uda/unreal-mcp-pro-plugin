#include "Commands/MCPStaticMeshCommands.h"
#include "MCPPropertyUtils.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "StaticMeshAttributes.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "AssetImportTask.h"
#include "Factories/FbxFactory.h"
#include "Factories/FbxImportUI.h"
#include "Factories/FbxStaticMeshImportData.h"
#include "ScopedTransaction.h"
#include "PhysicsEngine/BodySetup.h"
#include "Rendering/NaniteResources.h"
#include "MeshDescription.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Misc/Paths.h"

void FMCPStaticMeshCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_mesh_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_mesh_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        // TS sends "asset" key
        FString AssetPath = GetStr(Params, TEXT("asset"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *AssetPath);
        if (!Mesh)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("StaticMesh not found: %s"), *AssetPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("name"),         Mesh->GetName());
        Data->SetStringField(TEXT("package_name"), Mesh->GetOutermost()->GetName());

        // LOD info
        int32 LODCount = Mesh->GetNumLODs();
        Data->SetNumberField(TEXT("lod_count"), (double)LODCount);

        // Source mesh data from LOD 0
        if (LODCount > 0)
        {
            const FStaticMeshLODResources& LOD0 = Mesh->GetRenderData()->LODResources[0];
            Data->SetNumberField(TEXT("vertex_count"),   (double)LOD0.GetNumVertices());
            Data->SetNumberField(TEXT("triangle_count"), (double)(LOD0.IndexBuffer.GetNumIndices() / 3));

            // Section / material slots
            TArray<TSharedPtr<FJsonValue>> SectionArr;
            for (int32 i = 0; i < LOD0.Sections.Num(); ++i)
            {
                const FStaticMeshSection& Section = LOD0.Sections[i];
                TSharedPtr<FJsonObject> S = MakeShared<FJsonObject>();
                S->SetNumberField(TEXT("material_index"), (double)Section.MaterialIndex);
                S->SetNumberField(TEXT("num_triangles"),  (double)Section.NumTriangles);
                SectionArr.Add(MakeShared<FJsonValueObject>(S));
            }
            Data->SetArrayField(TEXT("sections"), SectionArr);
        }

        // Material slots
        TArray<TSharedPtr<FJsonValue>> MatArr;
        for (int32 i = 0; i < Mesh->GetStaticMaterials().Num(); ++i)
        {
            const FStaticMaterial& MatSlot = Mesh->GetStaticMaterials()[i];
            TSharedPtr<FJsonObject> M = MakeShared<FJsonObject>();
            M->SetNumberField(TEXT("slot_index"), (double)i);
            M->SetStringField(TEXT("slot_name"),  MatSlot.MaterialSlotName.ToString());
            if (MatSlot.MaterialInterface)
                M->SetStringField(TEXT("material"), MatSlot.MaterialInterface->GetPathName());
            else
                M->SetStringField(TEXT("material"), TEXT("None"));
            MatArr.Add(MakeShared<FJsonValueObject>(M));
        }
        Data->SetArrayField(TEXT("materials"), MatArr);

        // Bounds
        FBoxSphereBounds Bounds = Mesh->GetBounds();
        TSharedPtr<FJsonObject> BoundsObj = MakeShared<FJsonObject>();
        BoundsObj->SetNumberField(TEXT("sphere_radius"), Bounds.SphereRadius);
        BoundsObj->SetNumberField(TEXT("box_extent_x"),  Bounds.BoxExtent.X);
        BoundsObj->SetNumberField(TEXT("box_extent_y"),  Bounds.BoxExtent.Y);
        BoundsObj->SetNumberField(TEXT("box_extent_z"),  Bounds.BoxExtent.Z);
        Data->SetObjectField(TEXT("bounds"), BoundsObj);

        // Nanite
PRAGMA_DISABLE_DEPRECATION_WARNINGS
        Data->SetBoolField(TEXT("nanite_enabled"), Mesh->NaniteSettings.bEnabled);
PRAGMA_ENABLE_DEPRECATION_WARNINGS

        // Collision complexity
        if (Mesh->GetBodySetup())
        {
            ECollisionTraceFlag CollTrace = Mesh->GetBodySetup()->CollisionTraceFlag;
            FString CollStr;
            switch (CollTrace)
            {
                case CTF_UseDefault:                CollStr = TEXT("UseDefault");              break;
                case CTF_UseSimpleAndComplex:       CollStr = TEXT("UseSimpleAndComplex");     break;
                case CTF_UseSimpleAsComplex:        CollStr = TEXT("UseSimpleAsComplex");      break;
                case CTF_UseComplexAsSimple:        CollStr = TEXT("UseComplexAsSimple");      break;
                default:                            CollStr = TEXT("UseDefault");              break;
            }
            Data->SetStringField(TEXT("collision_complexity"), CollStr);

            int32 NumConvexElems = Mesh->GetBodySetup()->AggGeom.ConvexElems.Num();
            int32 NumBoxElems    = Mesh->GetBodySetup()->AggGeom.BoxElems.Num();
            int32 NumSphereElems = Mesh->GetBodySetup()->AggGeom.SphereElems.Num();
            int32 NumCapsuleElems= Mesh->GetBodySetup()->AggGeom.SphylElems.Num();
            Data->SetNumberField(TEXT("collision_convex_count"), (double)NumConvexElems);
            Data->SetNumberField(TEXT("collision_box_count"),    (double)NumBoxElems);
            Data->SetNumberField(TEXT("collision_sphere_count"), (double)NumSphereElems);
            Data->SetNumberField(TEXT("collision_capsule_count"),(double)NumCapsuleElems);
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_mesh_lod
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_mesh_lod"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("set_mesh_lod"));

        // TS sends "asset" key
        FString AssetPath = GetStr(Params, TEXT("asset"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        const int32 LODIndex       = GetInt  (Params, TEXT("lod_index"),        0);
        const float ScreenSize     = GetFloat(Params, TEXT("screen_size"),      -1.f);
        const float ReductionPct   = GetFloat(Params, TEXT("reduction_percent"), -1.f);

        UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *AssetPath);
        if (!Mesh)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("StaticMesh not found: %s"), *AssetPath)));

        int32 LODCount = Mesh->GetNumLODs();

        if (LODIndex < 0 || LODIndex >= LODCount)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("lod_index %d is out of range (mesh has %d LODs)"), LODIndex, LODCount)));

        if (!Mesh->IsSourceModelValid(LODIndex))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("LOD %d has no source model, so it has no settings of its own"), LODIndex)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetMeshLOD", "MCP Set Mesh LOD"));
        Mesh->Modify();

        bool bAutoOff = false;
        // Apply screen size threshold if provided
        if (ScreenSize >= 0.f)
        {
            // While the engine computes the sizes it ignores the written ones. Keep its values for the other LODs.
            if (Mesh->GetAutoComputeLODScreenSize())
            {
                for (int32 i = 0; i < LODCount; ++i)
                    if (Mesh->IsSourceModelValid(i) && Mesh->GetRenderData())
                        Mesh->GetSourceModel(i).ScreenSize.Default = Mesh->GetRenderData()->ScreenSize[i].Default;
                Mesh->SetAutoComputeLODScreenSize(false);
                bAutoOff = true;
            }
            FStaticMeshSourceModel& SourceModel = Mesh->GetSourceModel(LODIndex);
            SourceModel.ScreenSize.Default = ScreenSize;
        }

        // Apply reduction settings if provided
        if (ReductionPct >= 0.f)
        {
            FStaticMeshSourceModel& SourceModel = Mesh->GetSourceModel(LODIndex);
            SourceModel.ReductionSettings.PercentTriangles = FMath::Clamp(
                1.f - (ReductionPct / 100.f), 0.f, 1.f);
        }

        Mesh->PostEditChange();
        Mesh->MarkPackageDirty();

        // Return current LOD info
        TArray<TSharedPtr<FJsonValue>> LODArr;
        for (int32 i = 0; i < LODCount; ++i)
        {
            TSharedPtr<FJsonObject> L = MakeShared<FJsonObject>();
            L->SetNumberField(TEXT("lod_index"), (double)i);
            if (Mesh->IsSourceModelValid(i))
            {
                const FStaticMeshSourceModel& SM = Mesh->GetSourceModel(i);
                L->SetNumberField(TEXT("screen_size"),         SM.ScreenSize.Default);
                L->SetNumberField(TEXT("reduction_percent"),
                    (1.f - SM.ReductionSettings.PercentTriangles) * 100.f);
            }
            const FStaticMeshLODResources& LODRes = Mesh->GetRenderData()->LODResources[i];
            L->SetNumberField(TEXT("vertex_count"),   (double)LODRes.GetNumVertices());
            L->SetNumberField(TEXT("triangle_count"), (double)(LODRes.IndexBuffer.GetNumIndices() / 3));
            LODArr.Add(MakeShared<FJsonValueObject>(L));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset"),      Mesh->GetPathName());
        Data->SetNumberField(TEXT("lod_count"),  (double)LODCount);
        Data->SetArrayField (TEXT("lods"),       LODArr);
        if (bAutoOff) Data->SetStringField(TEXT("note"), TEXT("Auto Compute LOD Distances was on and is off now; the other LODs keep the values it had computed"));
        for (int32 i = 1; ScreenSize >= 0.f && i < LODCount; ++i)
            if (Mesh->IsSourceModelValid(i) && Mesh->IsSourceModelValid(i - 1)
                && Mesh->GetSourceModel(i).ScreenSize.Default >= Mesh->GetSourceModel(i - 1).ScreenSize.Default)
            {
                Data->SetStringField(TEXT("warning"), FString::Printf(TEXT("The screen size of LOD %d is not smaller than that of LOD %d, so one of them is never shown"), i, i - 1));
                break;
            }
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_collision
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_collision"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("set_collision"));

        // TS sends "asset" key
        FString AssetPath = GetStr(Params, TEXT("asset"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        const FString CollisionType  = GetStr (Params, TEXT("collision_type"),     TEXT("NoCollision"));
        const bool    bComplexSimple = GetBool(Params, TEXT("complex_as_simple"),  false);

        UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *AssetPath);
        if (!Mesh)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("StaticMesh not found: %s"), *AssetPath)));

        UBodySetup* BodySetup = Mesh->GetBodySetup();
        if (!BodySetup)
            throw std::runtime_error("StaticMesh has no BodySetup");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetCollision", "MCP Set Collision"));
        Mesh->Modify();
        BodySetup->Modify();

        int32 Removed = 0;
        FString TypeLower = CollisionType.ToLower();
        if (TypeLower == TEXT("nocollision") || TypeLower == TEXT("none"))
        {
            BodySetup->CollisionTraceFlag = CTF_UseDefault;
            BodySetup->DefaultInstance.SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Removed = BodySetup->AggGeom.GetElementCount();
            // Clear all simple shapes
            BodySetup->RemoveSimpleCollision();
        }
        else if (TypeLower == TEXT("blockall"))
        {
            BodySetup->CollisionTraceFlag = CTF_UseSimpleAndComplex;
            BodySetup->DefaultInstance.SetCollisionProfileName(FName(TEXT("BlockAll")));
        }
        else if (TypeLower == TEXT("overlapall"))
        {
            BodySetup->CollisionTraceFlag = CTF_UseSimpleAndComplex;
            BodySetup->DefaultInstance.SetCollisionProfileName(FName(TEXT("OverlapAll")));
        }
        else if (TypeLower == TEXT("custom"))
        {
            BodySetup->CollisionTraceFlag = CTF_UseSimpleAndComplex;
        }
        else
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Unknown collision_type '%s'. Valid: NoCollision, BlockAll, OverlapAll, Custom"),
                *CollisionType)));
        }
        if (bComplexSimple) BodySetup->CollisionTraceFlag = CTF_UseComplexAsSimple;

        Mesh->PostEditChange();
        Mesh->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset"),          Mesh->GetPathName());
        Data->SetStringField(TEXT("collision_type"),  CollisionType);
        Data->SetBoolField  (TEXT("complex_as_simple"), BodySetup->CollisionTraceFlag == CTF_UseComplexAsSimple);
        const int32 Shapes = BodySetup->AggGeom.GetElementCount();
        Data->SetNumberField(TEXT("simple_shapes"), (double)Shapes);
        if (Removed) Data->SetNumberField(TEXT("simple_shapes_removed"), (double)Removed);
        if (Shapes == 0 && !bComplexSimple && TypeLower != TEXT("nocollision") && TypeLower != TEXT("none"))
            Data->SetStringField(TEXT("warning"), TEXT("The mesh has no simple collision shape, so characters and physics bodies pass through it. Use complex_as_simple, or add a shape in the mesh editor"));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // enable_nanite
    // -------------------------------------------------------------------------
    Router->Register(TEXT("enable_nanite"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("enable_nanite"));

        // TS sends "asset" key
        FString AssetPath = GetStr(Params, TEXT("asset"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        const bool bEnabled = GetBool(Params, TEXT("enabled"), true);

        UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *AssetPath);
        if (!Mesh)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("StaticMesh not found: %s"), *AssetPath)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "EnableNanite", "MCP Enable Nanite"));
        Mesh->Modify();

PRAGMA_DISABLE_DEPRECATION_WARNINGS
        Mesh->NaniteSettings.bEnabled = bEnabled;
PRAGMA_ENABLE_DEPRECATION_WARNINGS

        Mesh->PostEditChange();
        Mesh->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset"),          Mesh->GetPathName());
PRAGMA_DISABLE_DEPRECATION_WARNINGS
        Data->SetBoolField  (TEXT("nanite_enabled"),  Mesh->NaniteSettings.bEnabled);
PRAGMA_ENABLE_DEPRECATION_WARNINGS
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // import_static_mesh
    // -------------------------------------------------------------------------
    Router->Register(TEXT("import_static_mesh"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("import_static_mesh"));

        const FString FilePath    = GetStr(Params, TEXT("file_path"),   TEXT(""));
        const FString Destination = GetStr(Params, TEXT("destination"), TEXT(""));
        // TS uses "name", task description says "asset_name" - accept both
        FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        if (AssetName.IsEmpty())
            AssetName = GetStr(Params, TEXT("name"), TEXT(""));

        if (FilePath.IsEmpty())    throw std::runtime_error("file_path is required");
        if (Destination.IsEmpty()) throw std::runtime_error("destination is required");

        // Derive asset name from file if not provided
        if (AssetName.IsEmpty())
        {
            AssetName = FPaths::GetBaseFilename(FilePath);
        }

        // Build import task
        // Here, just before the import: two calls at once both passed the server's look
        const bool bReplace = GetBool(Params, TEXT("replace_existing"), false);
        if (!bReplace) MCPPropertyUtils::RequireFreeImport(Destination, AssetName, FilePath, /*bMeshes=*/true);
        UAssetImportTask* Task = NewObject<UAssetImportTask>();
        Task->Filename          = FilePath;
        Task->DestinationPath   = Destination;
        Task->DestinationName   = AssetName;
        Task->bSave             = true;
        Task->bAutomated        = true;
        Task->bReplaceExisting  = bReplace;

        // Configure FBX factory for static mesh
        UFbxFactory* Factory = NewObject<UFbxFactory>();
        UFbxImportUI* ImportUI = NewObject<UFbxImportUI>(Factory);
        ImportUI->bImportMesh            = true;
        ImportUI->bImportAsSkeletal      = false;
        ImportUI->bImportAnimations      = false;
        ImportUI->bImportMaterials       = true;
        ImportUI->bImportTextures        = true;
        ImportUI->bCreatePhysicsAsset    = false;
        // ImportTranslationX/Y/Z removed in UE 5.x; translation handled via FTransform
        Factory->ImportUI = ImportUI;
        Task->Factory = Factory;

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
        AssetTools.ImportAssetTasks({ Task });

        if (Task->ImportedObjectPaths.Num() == 0)
            throw std::runtime_error("Import failed: no objects imported. Check the file path and format.");

        UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *Task->ImportedObjectPaths[0]);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"), Task->ImportedObjectPaths[0]);
        if (Mesh)
        {
            Data->SetStringField(TEXT("asset_name"), Mesh->GetName());
            Data->SetNumberField(TEXT("lod_count"),  (double)Mesh->GetNumLODs());
        }
        TArray<TSharedPtr<FJsonValue>> ImportedArr;
        for (const FString& Path : Task->ImportedObjectPaths)
            ImportedArr.Add(MakeShared<FJsonValueString>(Path));
        Data->SetArrayField(TEXT("imported_objects"), ImportedArr);
        return SuccessWithData(Data);
    }));
}
