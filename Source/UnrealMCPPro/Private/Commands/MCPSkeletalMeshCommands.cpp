#include "Commands/MCPSkeletalMeshCommands.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/Skeleton.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "AssetImportTask.h"
#include "Factories/FbxFactory.h"
#include "Factories/FbxImportUI.h"
#include "Factories/FbxSkeletalMeshImportData.h"
#include "ScopedTransaction.h"
#include "BoneContainer.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Misc/Paths.h"
#include "AssetRegistry/AssetRegistryModule.h"

void FMCPSkeletalMeshCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_skeleton_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_skeleton_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        // TS sends "asset" key
        FString AssetPath = GetStr(Params, TEXT("asset"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        // Try loading as USkeleton first, then as USkeletalMesh
        USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, *AssetPath);
        USkeletalMesh* SkelMesh = nullptr;

        if (!Skeleton)
        {
            SkelMesh = LoadObject<USkeletalMesh>(nullptr, *AssetPath);
            if (SkelMesh)
            {
                Skeleton = SkelMesh->GetSkeleton();
            }
        }

        if (!Skeleton)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Skeleton or SkeletalMesh not found: %s"), *AssetPath)));

        const FReferenceSkeleton& RefSkel = Skeleton->GetReferenceSkeleton();
        int32 BoneCount = RefSkel.GetNum();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("skeleton_name"),    Skeleton->GetName());
        Data->SetStringField(TEXT("skeleton_path"),    Skeleton->GetPathName());
        Data->SetNumberField(TEXT("bone_count"),       (double)BoneCount);

        // Build bone hierarchy
        TArray<TSharedPtr<FJsonValue>> BoneArr;
        for (int32 i = 0; i < BoneCount; ++i)
        {
            TSharedPtr<FJsonObject> Bone = MakeShared<FJsonObject>();
            Bone->SetNumberField(TEXT("index"),       (double)i);
            Bone->SetStringField(TEXT("name"),        RefSkel.GetBoneName(i).ToString());
            Bone->SetNumberField(TEXT("parent_index"), (double)RefSkel.GetParentIndex(i));

            const FString ParentName = (RefSkel.GetParentIndex(i) >= 0)
                ? RefSkel.GetBoneName(RefSkel.GetParentIndex(i)).ToString()
                : TEXT("");
            Bone->SetStringField(TEXT("parent_name"), ParentName);

            // Reference pose transform
            if (i < RefSkel.GetRefBonePose().Num())
            {
                const FTransform& BoneTM = RefSkel.GetRefBonePose()[i];
                TSharedPtr<FJsonObject> TMLoc = MakeShared<FJsonObject>();
                TMLoc->SetNumberField(TEXT("x"), BoneTM.GetLocation().X);
                TMLoc->SetNumberField(TEXT("y"), BoneTM.GetLocation().Y);
                TMLoc->SetNumberField(TEXT("z"), BoneTM.GetLocation().Z);
                Bone->SetObjectField(TEXT("ref_pose_location"), TMLoc);
            }

            BoneArr.Add(MakeShared<FJsonValueObject>(Bone));
        }
        Data->SetArrayField(TEXT("bones"), BoneArr);

        // Sockets on the skeleton
        TArray<TSharedPtr<FJsonValue>> SocketArr;
        const TArray<USkeletalMeshSocket*>& Sockets = Skeleton->Sockets;
        for (USkeletalMeshSocket* Socket : Sockets)
        {
            if (!Socket) continue;
            TSharedPtr<FJsonObject> S = MakeShared<FJsonObject>();
            S->SetStringField(TEXT("name"),      Socket->SocketName.ToString());
            S->SetStringField(TEXT("bone_name"), Socket->BoneName.ToString());
            SocketArr.Add(MakeShared<FJsonValueObject>(S));
        }
        Data->SetArrayField (TEXT("sockets"),      SocketArr);
        Data->SetNumberField(TEXT("socket_count"),  (double)SocketArr.Num());

        // If we have the skeletal mesh, include extra info
        if (SkelMesh)
        {
            Data->SetStringField(TEXT("skeletal_mesh_name"), SkelMesh->GetName());
            Data->SetNumberField(TEXT("lod_count"),          (double)SkelMesh->GetLODNum());

            // Materials
            TArray<TSharedPtr<FJsonValue>> MatArr;
            for (int32 i = 0; i < SkelMesh->GetMaterials().Num(); ++i)
            {
                const FSkeletalMaterial& Mat = SkelMesh->GetMaterials()[i];
                TSharedPtr<FJsonObject> M = MakeShared<FJsonObject>();
                M->SetNumberField(TEXT("slot_index"), (double)i);
                M->SetStringField(TEXT("slot_name"),  Mat.MaterialSlotName.ToString());
                if (Mat.MaterialInterface)
                    M->SetStringField(TEXT("material"), Mat.MaterialInterface->GetPathName());
                else
                    M->SetStringField(TEXT("material"), TEXT("None"));
                MatArr.Add(MakeShared<FJsonValueObject>(M));
            }
            Data->SetArrayField(TEXT("materials"), MatArr);
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // import_skeletal_mesh
    // -------------------------------------------------------------------------
    Router->Register(TEXT("import_skeletal_mesh"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("import_skeletal_mesh"));

        const FString FilePath    = GetStr(Params, TEXT("file_path"),   TEXT(""));
        const FString Destination = GetStr(Params, TEXT("destination"), TEXT(""));
        // TS uses "name", task description says "asset_name" - accept both
        FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        if (AssetName.IsEmpty())
            AssetName = GetStr(Params, TEXT("name"), TEXT(""));
        // Optional existing skeleton to reuse
        const FString SkeletonPath = GetStr(Params, TEXT("skeleton"), TEXT(""));

        if (FilePath.IsEmpty())    throw std::runtime_error("file_path is required");
        if (Destination.IsEmpty()) throw std::runtime_error("destination is required");

        if (AssetName.IsEmpty())
        {
            AssetName = FPaths::GetBaseFilename(FilePath);
        }

        // Optionally load existing skeleton
        USkeleton* ExistingSkeleton = nullptr;
        if (!SkeletonPath.IsEmpty())
        {
            ExistingSkeleton = LoadObject<USkeleton>(nullptr, *SkeletonPath);
            if (!ExistingSkeleton)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("Skeleton not found: %s"), *SkeletonPath)));
        }

        UAssetImportTask* Task = NewObject<UAssetImportTask>();
        Task->Filename          = FilePath;
        Task->DestinationPath   = Destination;
        Task->DestinationName   = AssetName;
        Task->bSave             = true;
        Task->bAutomated        = true;
        Task->bReplaceExisting  = true;

        UFbxFactory* Factory = NewObject<UFbxFactory>();
        UFbxImportUI* ImportUI = NewObject<UFbxImportUI>(Factory);
        ImportUI->bImportMesh            = true;
        ImportUI->bImportAsSkeletal      = true;
        ImportUI->bImportAnimations      = false;
        ImportUI->bImportMaterials       = true;
        ImportUI->bImportTextures        = true;
        ImportUI->bCreatePhysicsAsset    = true;
        if (ExistingSkeleton)
        {
            ImportUI->Skeleton = ExistingSkeleton;
            ImportUI->bCreatePhysicsAsset = false;
        }
        Factory->ImportUI = ImportUI;
        Task->Factory = Factory;

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
        AssetTools.ImportAssetTasks({ Task });

        if (Task->ImportedObjectPaths.Num() == 0)
            throw std::runtime_error("Import failed: no objects imported. Check the file path and format.");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"), Task->ImportedObjectPaths[0]);

        USkeletalMesh* SkelMesh = LoadObject<USkeletalMesh>(nullptr, *Task->ImportedObjectPaths[0]);
        if (SkelMesh)
        {
            Data->SetStringField(TEXT("asset_name"), SkelMesh->GetName());
            Data->SetNumberField(TEXT("lod_count"),  (double)SkelMesh->GetLODNum());
            if (SkelMesh->GetSkeleton())
                Data->SetStringField(TEXT("skeleton"), SkelMesh->GetSkeleton()->GetPathName());
        }

        TArray<TSharedPtr<FJsonValue>> ImportedArr;
        for (const FString& Path : Task->ImportedObjectPaths)
            ImportedArr.Add(MakeShared<FJsonValueString>(Path));
        Data->SetArrayField(TEXT("imported_objects"), ImportedArr);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // add_socket
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_socket"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("add_socket"));

        // TS sends "asset" key
        FString AssetPath = GetStr(Params, TEXT("asset"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        const FString BoneName   = GetStr(Params, TEXT("bone_name"),   TEXT(""));
        const FString SocketName = GetStr(Params, TEXT("socket_name"), TEXT(""));

        if (BoneName.IsEmpty())   throw std::runtime_error("bone_name is required");
        if (SocketName.IsEmpty()) throw std::runtime_error("socket_name is required");

        // Location: "x,y,z" string or separate x/y/z params
        FVector Location = FVector::ZeroVector;
        FRotator Rotation = FRotator::ZeroRotator;

        const FString LocStr = GetStr(Params, TEXT("location"), TEXT(""));
        if (!LocStr.IsEmpty())
        {
            TArray<FString> Parts;
            LocStr.ParseIntoArray(Parts, TEXT(","));
            if (Parts.Num() >= 3)
            {
                Location.X = FCString::Atof(*Parts[0].TrimStartAndEnd());
                Location.Y = FCString::Atof(*Parts[1].TrimStartAndEnd());
                Location.Z = FCString::Atof(*Parts[2].TrimStartAndEnd());
            }
        }

        const FString RotStr = GetStr(Params, TEXT("rotation"), TEXT(""));
        if (!RotStr.IsEmpty())
        {
            TArray<FString> Parts;
            RotStr.ParseIntoArray(Parts, TEXT(","));
            if (Parts.Num() >= 3)
            {
                Rotation.Pitch = FCString::Atof(*Parts[0].TrimStartAndEnd());
                Rotation.Yaw   = FCString::Atof(*Parts[1].TrimStartAndEnd());
                Rotation.Roll  = FCString::Atof(*Parts[2].TrimStartAndEnd());
            }
        }

        // Try loading as USkeleton first
        USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, *AssetPath);
        if (!Skeleton)
        {
            USkeletalMesh* SkelMesh = LoadObject<USkeletalMesh>(nullptr, *AssetPath);
            if (SkelMesh) Skeleton = SkelMesh->GetSkeleton();
        }
        if (!Skeleton)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Skeleton or SkeletalMesh not found: %s"), *AssetPath)));

        // Verify the bone exists
        const FReferenceSkeleton& RefSkel = Skeleton->GetReferenceSkeleton();
        int32 BoneIdx = RefSkel.FindBoneIndex(FName(*BoneName));
        if (BoneIdx == INDEX_NONE)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Bone '%s' not found in skeleton"), *BoneName)));

        // Check if socket already exists
        if (Skeleton->FindSocket(FName(*SocketName)))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Socket '%s' already exists on skeleton"), *SocketName)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddSocket", "MCP Add Socket"));
        Skeleton->Modify();

        USkeletalMeshSocket* NewSocket = NewObject<USkeletalMeshSocket>(Skeleton);
        NewSocket->SocketName         = FName(*SocketName);
        NewSocket->BoneName           = FName(*BoneName);
        NewSocket->RelativeLocation   = Location;
        NewSocket->RelativeRotation   = Rotation;
        NewSocket->RelativeScale      = FVector(1.f, 1.f, 1.f);

        Skeleton->Sockets.Add(NewSocket);
        Skeleton->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("socket_name"), SocketName);
        Data->SetStringField(TEXT("bone_name"),   BoneName);
        Data->SetStringField(TEXT("skeleton"),    Skeleton->GetPathName());

        TSharedPtr<FJsonObject> LocObj = MakeShared<FJsonObject>();
        LocObj->SetNumberField(TEXT("x"), Location.X);
        LocObj->SetNumberField(TEXT("y"), Location.Y);
        LocObj->SetNumberField(TEXT("z"), Location.Z);
        Data->SetObjectField(TEXT("location"), LocObj);

        TSharedPtr<FJsonObject> RotObj = MakeShared<FJsonObject>();
        RotObj->SetNumberField(TEXT("pitch"), Rotation.Pitch);
        RotObj->SetNumberField(TEXT("yaw"),   Rotation.Yaw);
        RotObj->SetNumberField(TEXT("roll"),  Rotation.Roll);
        Data->SetObjectField(TEXT("rotation"), RotObj);

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_physics_asset
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_physics_asset"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("set_physics_asset"));

        const FString MeshAssetPath    = GetStr(Params, TEXT("mesh_asset"),    TEXT(""));
        const FString PhysicsAssetPath = GetStr(Params, TEXT("physics_asset"), TEXT(""));

        if (MeshAssetPath.IsEmpty())    throw std::runtime_error("mesh_asset is required");
        if (PhysicsAssetPath.IsEmpty()) throw std::runtime_error("physics_asset is required");

        USkeletalMesh* SkelMesh = LoadObject<USkeletalMesh>(nullptr, *MeshAssetPath);
        if (!SkelMesh)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("SkeletalMesh not found: %s"), *MeshAssetPath)));

        UPhysicsAsset* PhysAsset = LoadObject<UPhysicsAsset>(nullptr, *PhysicsAssetPath);
        if (!PhysAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("PhysicsAsset not found: %s"), *PhysicsAssetPath)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetPhysicsAsset", "MCP Set Physics Asset"));
        SkelMesh->Modify();

        SkelMesh->SetPhysicsAsset(PhysAsset);
        SkelMesh->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("skeletal_mesh"),  SkelMesh->GetPathName());
        Data->SetStringField(TEXT("physics_asset"),  PhysAsset->GetPathName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // retarget_skeleton
    // -------------------------------------------------------------------------
    Router->Register(TEXT("retarget_skeleton"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        // Skeleton retargeting in UE5 requires the IKRetargeter plugin and
        // involves creating IKRig and IKRetargeter assets with manual bone
        // chain setup. This cannot be automated through C++ editor API alone
        // without substantial user input for bone mapping.
        //
        // Use the Unreal Editor's IK Retargeter workflow instead:
        // 1. Create an IKRig asset for the source skeleton
        // 2. Create an IKRig asset for the target skeleton
        // 3. Create an IKRetargeter asset referencing both
        // 4. Map bone chains in the Retargeter editor
        // retarget_skeleton is not directly automatable; return a descriptive error response
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"),
            TEXT("retarget_skeleton is not supported via MCP. "
                 "Use the Unreal Editor IK Retargeter: create IKRig assets for source and target "
                 "skeletons, then create an IKRetargeter asset and map bone chains manually. "
                 "This process requires interactive bone chain setup that cannot be automated."));
        return R;
    }));
}
