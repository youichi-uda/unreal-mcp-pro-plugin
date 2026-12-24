#include "Commands/MCPAnimationCommands.h"
#include "MCPPropertyUtils.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimMontage.h"
#include "Animation/BlendSpace.h"
#include "Animation/Skeleton.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Factories/AnimBlueprintFactory.h"
#include "Factories/AnimMontageFactory.h"
#include "Factories/BlendSpaceFactory1D.h"
#include "Factories/BlendSpaceFactoryNew.h"
#include "AssetImportTask.h"
#include "Engine/SkeletalMesh.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimInstance.h"
#include "Factories/FbxFactory.h"
#include "Factories/FbxImportUI.h"
// FbxAnimSequenceImportData included via FbxImportUI.h transitively
#include "Misc/Paths.h"

void FMCPAnimationCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_animation_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_animation_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        // TS sends "asset" key
        FString AssetPath = GetStr(Params, TEXT("asset"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset is required");

        UAnimSequenceBase* AnimBase = LoadObject<UAnimSequenceBase>(nullptr, *AssetPath);
        if (!AnimBase)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Animation asset not found: %s"), *AssetPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("name"),         AnimBase->GetName());
        Data->SetStringField(TEXT("package_name"), AnimBase->GetOutermost()->GetName());
        Data->SetStringField(TEXT("class"),        AnimBase->GetClass()->GetName());

        // Duration and frame info
        Data->SetNumberField(TEXT("duration_seconds"), AnimBase->GetPlayLength());
        Data->SetNumberField(TEXT("frame_rate"),        AnimBase->GetSamplingFrameRate().AsDecimal());

        // Frame count (from AnimSequence)
        UAnimSequence* AnimSeq = Cast<UAnimSequence>(AnimBase);
        if (AnimSeq)
        {
            Data->SetNumberField(TEXT("num_frames"), (double)AnimSeq->GetNumberOfSampledKeys());
            Data->SetBoolField  (TEXT("root_motion_enabled"),
                AnimSeq->bEnableRootMotion);
            Data->SetStringField(TEXT("additive_anim_type"),
                StaticEnum<EAdditiveAnimationType>()->GetNameByValue(
                    (int64)AnimSeq->AdditiveAnimType).ToString());
        }

        // Skeleton
        if (USkeleton* Skel = AnimBase->GetSkeleton())
        {
            Data->SetStringField(TEXT("skeleton"),      Skel->GetPathName());
            Data->SetStringField(TEXT("skeleton_name"), Skel->GetName());
        }

        // Notify tracks
        TArray<TSharedPtr<FJsonValue>> NotifyArr;
        for (const FAnimNotifyEvent& Notify : AnimBase->Notifies)
        {
            TSharedPtr<FJsonObject> N = MakeShared<FJsonObject>();
            N->SetStringField(TEXT("name"),     Notify.NotifyName.ToString());
            N->SetNumberField(TEXT("time"),     Notify.GetTime());
            N->SetNumberField(TEXT("duration"), Notify.GetDuration());
            NotifyArr.Add(MakeShared<FJsonValueObject>(N));
        }
        Data->SetArrayField (TEXT("notifies"),       NotifyArr);
        Data->SetNumberField(TEXT("notify_count"),   (double)NotifyArr.Num());

        // Curve names (via data model in UE5)
        TArray<TSharedPtr<FJsonValue>> CurveArr;
        if (AnimSeq)
        {
            const IAnimationDataModel* DataModel = AnimSeq->GetDataModel();
            if (DataModel)
            {
                for (const FFloatCurve& Curve : DataModel->GetFloatCurves())
                {
                    TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
                    C->SetStringField(TEXT("name"),  Curve.GetName().ToString());
                    C->SetStringField(TEXT("type"),  TEXT("Float"));
                    C->SetNumberField(TEXT("keys"),  (double)Curve.FloatCurve.GetNumKeys());
                    CurveArr.Add(MakeShared<FJsonValueObject>(C));
                }
            }
        }
        Data->SetArrayField (TEXT("curves"),       CurveArr);
        Data->SetNumberField(TEXT("curve_count"),  (double)CurveArr.Num());

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // create_anim_blueprint
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_anim_blueprint"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("create_anim_blueprint"));

        // TS sends "name" and "path" keys
        FString AssetName = GetStr(Params, TEXT("name"), TEXT(""));
        if (AssetName.IsEmpty())
            AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        FString AssetPath = GetStr(Params, TEXT("path"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        const FString SkeletonPath = GetStr(Params, TEXT("skeleton"), TEXT(""));

        if (AssetName.IsEmpty())   throw std::runtime_error("name is required");
        if (AssetPath.IsEmpty())   throw std::runtime_error("path is required");
        if (SkeletonPath.IsEmpty()) throw std::runtime_error("skeleton is required");

        USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, *SkeletonPath);
        if (!Skeleton)
        {
            // Try as skeletal mesh - get its skeleton
            USkeletalMesh* SkelMesh = LoadObject<USkeletalMesh>(nullptr, *SkeletonPath);
            if (SkelMesh) Skeleton = SkelMesh->GetSkeleton();
        }
        if (!Skeleton)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Skeleton not found: %s"), *SkeletonPath)));

        // Optionally load parent class
        const FString ParentClassPath = GetStr(Params, TEXT("parent_class"), TEXT(""));

        UAnimBlueprintFactory* Factory = NewObject<UAnimBlueprintFactory>();
        Factory->TargetSkeleton = Skeleton;
        Factory->BlueprintType  = BPTYPE_Normal;

        if (!ParentClassPath.IsEmpty())
        {
            Factory->ParentClass = MCPPropertyUtils::RequireClass(ParentClassPath, UAnimInstance::StaticClass());
        }

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UAnimBlueprint::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error("CreateAsset returned null for AnimBlueprint");

        UAnimBlueprint* AnimBP = CastChecked<UAnimBlueprint>(NewAsset);
        AnimBP->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),   AnimBP->GetName());
        Data->SetStringField(TEXT("package_name"), AnimBP->GetOutermost()->GetName());
        Data->SetStringField(TEXT("asset_path"),   AnimBP->GetPathName());
        Data->SetStringField(TEXT("skeleton"),     Skeleton->GetPathName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_anim_blueprint
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_anim_blueprint"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("set_anim_blueprint"));

        const FString Label    = GetStr(Params, TEXT("label"),          TEXT(""));
        const FString AnimBPPath = GetStr(Params, TEXT("anim_blueprint"), TEXT(""));

        if (Label.IsEmpty())     throw std::runtime_error("label is required");
        if (AnimBPPath.IsEmpty()) throw std::runtime_error("anim_blueprint is required");

        AActor* Actor = RequireActor(Label);

        // Load the animation blueprint class
        // Try loading as UAnimBlueprint first, then get the generated class
        UAnimBlueprint* AnimBP = LoadObject<UAnimBlueprint>(nullptr, *AnimBPPath);
        UClass* AnimBPClass = nullptr;

        if (AnimBP)
        {
            AnimBPClass = AnimBP->GeneratedClass;
        }
        else
        {
            // Maybe the user passed the _C path directly
            AnimBPClass = LoadObject<UClass>(nullptr, *AnimBPPath);
            if (!AnimBPClass)
            {
                // Try appending _C
                FString ClassPath = AnimBPPath + TEXT("_C");
                AnimBPClass = LoadObject<UClass>(nullptr, *ClassPath);
            }
        }

        if (!AnimBPClass)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("AnimBlueprint class not found: %s"), *AnimBPPath)));

        if (!AnimBPClass->IsChildOf(UAnimInstance::StaticClass()))
            throw std::runtime_error("Loaded class is not a UAnimInstance subclass");

        // Find SkeletalMeshComponent on the actor
        USkeletalMeshComponent* SkelComp = Actor->FindComponentByClass<USkeletalMeshComponent>();
        if (!SkelComp)
            throw std::runtime_error("Actor has no SkeletalMeshComponent");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetAnimBlueprint", "MCP Set Anim Blueprint"));
        SkelComp->Modify();

        SkelComp->SetAnimInstanceClass(AnimBPClass);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor"),          Actor->GetActorLabel());
        Data->SetStringField(TEXT("component"),      SkelComp->GetName());
        Data->SetStringField(TEXT("anim_blueprint"), AnimBPClass->GetPathName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // create_anim_montage
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_anim_montage"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("create_anim_montage"));

        // TS sends "name", "path", "animation"
        FString AssetName = GetStr(Params, TEXT("name"), TEXT(""));
        if (AssetName.IsEmpty())
            AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        FString AssetPath = GetStr(Params, TEXT("path"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        const FString AnimationPath = GetStr(Params, TEXT("animation"), TEXT(""));

        if (AssetName.IsEmpty())    throw std::runtime_error("name is required");
        if (AssetPath.IsEmpty())    throw std::runtime_error("path is required");
        if (AnimationPath.IsEmpty()) throw std::runtime_error("animation is required");

        UAnimSequence* SourceAnim = LoadObject<UAnimSequence>(nullptr, *AnimationPath);
        if (!SourceAnim)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("AnimSequence not found: %s"), *AnimationPath)));

        UAnimMontageFactory* Factory = NewObject<UAnimMontageFactory>();
        Factory->SourceAnimation = SourceAnim;

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UAnimMontage::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error("CreateAsset returned null for AnimMontage");

        UAnimMontage* Montage = CastChecked<UAnimMontage>(NewAsset);
        Montage->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),    Montage->GetName());
        Data->SetStringField(TEXT("package_name"),  Montage->GetOutermost()->GetName());
        Data->SetStringField(TEXT("asset_path"),    Montage->GetPathName());
        Data->SetStringField(TEXT("source_animation"), SourceAnim->GetPathName());
        Data->SetNumberField(TEXT("duration"),      Montage->GetPlayLength());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // create_blend_space
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_blend_space"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("create_blend_space"));

        // TS sends "name", "path", "skeleton", "axis_x", "axis_y"
        FString AssetName = GetStr(Params, TEXT("name"), TEXT(""));
        if (AssetName.IsEmpty())
            AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        FString AssetPath = GetStr(Params, TEXT("path"), TEXT(""));
        if (AssetPath.IsEmpty())
            AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        const FString SkeletonPath = GetStr(Params, TEXT("skeleton"), TEXT(""));
        const FString AxisX = GetStr(Params, TEXT("axis_x"), TEXT("Speed"));
        const FString AxisY = GetStr(Params, TEXT("axis_y"), TEXT("Direction"));

        if (AssetName.IsEmpty())   throw std::runtime_error("name is required");
        if (AssetPath.IsEmpty())   throw std::runtime_error("path is required");
        if (SkeletonPath.IsEmpty()) throw std::runtime_error("skeleton is required");

        USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, *SkeletonPath);
        if (!Skeleton)
        {
            USkeletalMesh* SkelMesh = LoadObject<USkeletalMesh>(nullptr, *SkeletonPath);
            if (SkelMesh) Skeleton = SkelMesh->GetSkeleton();
        }
        if (!Skeleton)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Skeleton not found: %s"), *SkeletonPath)));

        // Use 2D blend space factory (BlendSpaceFactoryNew creates UBlendSpace)
        UBlendSpaceFactoryNew* Factory = NewObject<UBlendSpaceFactoryNew>();
        Factory->TargetSkeleton = Skeleton;

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UBlendSpace::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error("CreateAsset returned null for BlendSpace");

        UBlendSpace* BlendSpace = CastChecked<UBlendSpace>(NewAsset);

        // BlendParameters is protected, so it is reached through its property
        const FString AxisNames[2] = { AxisX, AxisY };
        const FStructProperty* AxisProp = CastField<FStructProperty>(UBlendSpace::StaticClass()->FindPropertyByName(TEXT("BlendParameters")));
        if (!AxisProp || AxisProp->Struct != FBlendParameter::StaticStruct() || AxisProp->ArrayDim < 2)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s was created, but this engine version does not let the axes be named"), *BlendSpace->GetPathName())));
        for (int32 Axis = 0; Axis < 2; ++Axis)
            AxisProp->ContainerPtrToValuePtr<FBlendParameter>(BlendSpace, Axis)->DisplayName = AxisNames[Axis];
        BlendSpace->PostEditChange();
        BlendSpace->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),   BlendSpace->GetName());
        Data->SetStringField(TEXT("package_name"), BlendSpace->GetOutermost()->GetName());
        Data->SetStringField(TEXT("asset_path"),   BlendSpace->GetPathName());
        Data->SetStringField(TEXT("skeleton"),     Skeleton->GetPathName());
        Data->SetStringField(TEXT("axis_x"),       BlendSpace->GetBlendParameter(0).DisplayName);
        Data->SetStringField(TEXT("axis_y"),       BlendSpace->GetBlendParameter(1).DisplayName);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // import_animation
    // -------------------------------------------------------------------------
    Router->Register(TEXT("import_animation"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("import_animation"));

        const FString FilePath     = GetStr(Params, TEXT("file_path"),   TEXT(""));
        const FString Destination  = GetStr(Params, TEXT("destination"), TEXT(""));
        const FString SkeletonPath = GetStr(Params, TEXT("skeleton"),    TEXT(""));
        // TS uses "name", task description says "asset_name" - accept both
        FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        if (AssetName.IsEmpty())
            AssetName = GetStr(Params, TEXT("name"), TEXT(""));

        if (FilePath.IsEmpty())     throw std::runtime_error("file_path is required");
        if (Destination.IsEmpty())  throw std::runtime_error("destination is required");
        if (SkeletonPath.IsEmpty()) throw std::runtime_error("skeleton is required");

        if (AssetName.IsEmpty())
        {
            AssetName = FPaths::GetBaseFilename(FilePath);
        }

        USkeleton* Skeleton = LoadObject<USkeleton>(nullptr, *SkeletonPath);
        if (!Skeleton)
        {
            USkeletalMesh* SkelMesh = LoadObject<USkeletalMesh>(nullptr, *SkeletonPath);
            if (SkelMesh) Skeleton = SkelMesh->GetSkeleton();
        }
        if (!Skeleton)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Skeleton not found: %s"), *SkeletonPath)));

        // Here, just before the import: two calls at once both passed the server's look
        const bool bReplace = GetBool(Params, TEXT("replace_existing"), false);
        if (!bReplace) MCPPropertyUtils::RequireFreeImport(Destination, AssetName, FilePath, /*bMeshes=*/false);
        UAssetImportTask* Task = NewObject<UAssetImportTask>();
        Task->Filename          = FilePath;
        Task->DestinationPath   = Destination;
        Task->DestinationName   = AssetName;
        Task->bSave             = true;
        Task->bAutomated        = true;
        Task->bReplaceExisting  = bReplace;

        UFbxFactory* Factory = NewObject<UFbxFactory>();
        UFbxImportUI* ImportUI = NewObject<UFbxImportUI>(Factory);
        ImportUI->bImportMesh            = false;
        ImportUI->bImportAsSkeletal      = true;
        ImportUI->bImportAnimations      = true;
        ImportUI->bImportMaterials       = false;
        ImportUI->bImportTextures        = false;
        ImportUI->bCreatePhysicsAsset    = false;
        ImportUI->Skeleton               = Skeleton;

        // Note: bImportMeshesInBoneHierarchy and bPreserveLocalTransform are omitted
        // because UFbxAnimSequenceImportData is an incomplete type in UE 5.7 without
        // the explicit header include; defaults are acceptable for animation import.

        Factory->ImportUI = ImportUI;
        Task->Factory = Factory;

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
        AssetTools.ImportAssetTasks({ Task });

        if (Task->ImportedObjectPaths.Num() == 0)
            throw std::runtime_error("Import failed: no animation objects imported. Check file path, format, and skeleton compatibility.");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"), Task->ImportedObjectPaths[0]);
        Data->SetStringField(TEXT("skeleton"),   Skeleton->GetPathName());

        UAnimSequence* AnimSeq = LoadObject<UAnimSequence>(nullptr, *Task->ImportedObjectPaths[0]);
        if (AnimSeq)
        {
            Data->SetStringField(TEXT("asset_name"),       AnimSeq->GetName());
            Data->SetNumberField(TEXT("duration_seconds"), AnimSeq->GetPlayLength());
            Data->SetNumberField(TEXT("num_frames"),       (double)AnimSeq->GetNumberOfSampledKeys());
            Data->SetNumberField(TEXT("frame_rate"),       AnimSeq->GetSamplingFrameRate().AsDecimal());
        }

        TArray<TSharedPtr<FJsonValue>> ImportedArr;
        for (const FString& Path : Task->ImportedObjectPaths)
            ImportedArr.Add(MakeShared<FJsonValueString>(Path));
        Data->SetArrayField(TEXT("imported_objects"), ImportedArr);
        return SuccessWithData(Data);
    }));
}
