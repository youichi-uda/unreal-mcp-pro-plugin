#include "Commands/MCPActorCommands.h"
#include "Editor.h"
#include "UnrealEdGlobals.h"
#include "Editor/UnrealEdEngine.h"
#include "EditorActorFolders.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "Engine/Selection.h"
#include "GameFramework/Actor.h"
#include "Subsystems/EditorActorSubsystem.h"
#include "Layers/LayersSubsystem.h"
#include "ActorGroupingUtils.h"
// GroupActor not available in UE 5.7
#include "ScopedTransaction.h"
#include "ActorFactories/ActorFactory.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Kismet2/ComponentEditorUtils.h"
#include "GameFramework/Volume.h"
#include "MCPPropertyUtils.h"
#include "Engine/Blueprint.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/SkeletalMeshActor.h"
#include "Components/StaticMeshComponent.h"
#include "Components/MeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Components/SkeletalMeshComponent.h"

void FMCPActorCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // spawn_actor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("spawn_actor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        const FString ClassName    = GetStr(Params, TEXT("class"), TEXT(""));
        const FString TemplatePath = GetStr(Params, TEXT("template"), TEXT(""));
        if (ClassName.IsEmpty() && TemplatePath.IsEmpty())
            throw std::runtime_error("class or template is required");

        // Resolve class (short name, full path, or Blueprint asset path)
        UClass* SpawnClass = nullptr;
        if (!ClassName.IsEmpty())
        {
            for (TObjectIterator<UClass> It; It; ++It)
            {
                if (It->GetName() == ClassName || It->GetPathName() == ClassName)
                {
                    SpawnClass = *It;
                    break;
                }
            }
            if (!SpawnClass && ClassName.StartsWith(TEXT("/")))
            {
                if (UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *ClassName))
                    SpawnClass = BP->GeneratedClass;
                else
                    SpawnClass = LoadObject<UClass>(nullptr, *ClassName);
            }
            if (!SpawnClass || !SpawnClass->IsChildOf(AActor::StaticClass()))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown actor class: %s"), *ClassName)));
        }

        // Resolve template asset: Blueprint -> its generated class,
        // StaticMesh -> StaticMeshActor with that mesh, SkeletalMesh -> SkeletalMeshActor.
        UStaticMesh*   TemplateStaticMesh   = nullptr;
        USkeletalMesh* TemplateSkeletalMesh = nullptr;
        if (!TemplatePath.IsEmpty())
        {
            UObject* TemplateObj = LoadObject<UObject>(nullptr, *TemplatePath);
            if (!TemplateObj)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Template asset not found: %s"), *TemplatePath)));

            if (UBlueprint* BP = Cast<UBlueprint>(TemplateObj))
            {
                if (!BP->GeneratedClass || !BP->GeneratedClass->IsChildOf(AActor::StaticClass()))
                    throw std::runtime_error("Template Blueprint is not an Actor Blueprint (or is not compiled)");
                SpawnClass = BP->GeneratedClass;
            }
            else if (UClass* AsClass = Cast<UClass>(TemplateObj))
            {
                if (!AsClass->IsChildOf(AActor::StaticClass()))
                    throw std::runtime_error("Template class is not an Actor class");
                SpawnClass = AsClass;
            }
            else if (UStaticMesh* SM = Cast<UStaticMesh>(TemplateObj))
            {
                TemplateStaticMesh = SM;
                if (!SpawnClass) SpawnClass = AStaticMeshActor::StaticClass();
            }
            else if (USkeletalMesh* SK = Cast<USkeletalMesh>(TemplateObj))
            {
                TemplateSkeletalMesh = SK;
                if (!SpawnClass) SpawnClass = ASkeletalMeshActor::StaticClass();
            }
            else
            {
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("Unsupported template asset type '%s'. Use a Blueprint, Actor class, StaticMesh or SkeletalMesh."),
                    *TemplateObj->GetClass()->GetName())));
            }
        }

        FVector Loc(
            GetFloat(Params, TEXT("x"), 0.f),
            GetFloat(Params, TEXT("y"), 0.f),
            GetFloat(Params, TEXT("z"), 0.f));
        FRotator Rot(
            GetFloat(Params, TEXT("pitch"), 0.f),
            GetFloat(Params, TEXT("yaw"),   0.f),
            GetFloat(Params, TEXT("roll"),  0.f));
        FVector Scale(
            GetFloat(Params, TEXT("scale_x"), 1.f),
            GetFloat(Params, TEXT("scale_y"), 1.f),
            GetFloat(Params, TEXT("scale_z"), 1.f));

        const FString Label = GetStr(Params, TEXT("label"), TEXT(""));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SpawnActor", "MCP Spawn Actor"));

        FActorSpawnParameters SpawnParams;
        SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

        AActor* NewActor = World->SpawnActor<AActor>(SpawnClass, Loc, Rot, SpawnParams);
        if (!NewActor) throw std::runtime_error("SpawnActor returned null");

        MCPPropertyUtils::FinishSpawn(NewActor, FTransform(Rot, Loc));
        NewActor->SetActorScale3D(Scale);
        if (!Label.IsEmpty())
        {
            NewActor->SetActorLabel(Label);
        }

        FString AppliedMesh;
        if (TemplateStaticMesh)
        {
            UStaticMeshComponent* SMC = NewActor->FindComponentByClass<UStaticMeshComponent>();
            if (!SMC)
            {
                NewActor->Destroy();
                throw std::runtime_error("Spawned actor has no StaticMeshComponent to receive the template mesh");
            }
            SMC->Modify();
            SMC->SetStaticMesh(TemplateStaticMesh);
            AppliedMesh = TemplateStaticMesh->GetPathName();
        }
        else if (TemplateSkeletalMesh)
        {
            USkeletalMeshComponent* SKC = NewActor->FindComponentByClass<USkeletalMeshComponent>();
            if (!SKC)
            {
                NewActor->Destroy();
                throw std::runtime_error("Spawned actor has no SkeletalMeshComponent to receive the template mesh");
            }
            SKC->Modify();
            SKC->SetSkeletalMeshAsset(TemplateSkeletalMesh);
            AppliedMesh = TemplateSkeletalMesh->GetPathName();
        }

        // Mark package dirty
        NewActor->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), NewActor->GetActorLabel());
        Data->SetStringField(TEXT("actor_path"),  NewActor->GetPathName());
        Data->SetStringField(TEXT("class"),       NewActor->GetClass()->GetName());
        if (!NewActor->GetRootComponent())
            Data->SetStringField(TEXT("note"), TEXT("This class has no root component, so the actor has no position"));
        if (NewActor->IsA<AVolume>())
            Data->SetStringField(TEXT("size"), Text(NewActor->GetComponentsBoundingBox(true).GetSize()));
        const FString MaterialPath = GetStr(Params, TEXT("material"));
        if (!MaterialPath.IsEmpty())
        {
            UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, *MaterialPath);
            if (!Mat) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Actor spawned but material not found: %s"), *MaterialPath)));
            TInlineComponentArray<UMeshComponent*> Meshes;
            NewActor->GetComponents(Meshes);
            if (Meshes.Num() == 0) throw std::runtime_error("Actor spawned but it has no mesh component for the material");
            for (UMeshComponent* MC : Meshes)
            {
                MC->Modify();
                for (int32 Slot = 0; Slot < FMath::Max(1, MC->GetNumMaterials()); ++Slot)
                    MC->SetMaterial(Slot, Mat);
            }
            Data->SetStringField(TEXT("material"), Mat->GetPathName());
        }
        if (!TemplatePath.IsEmpty()) Data->SetStringField(TEXT("template"), TemplatePath);
        if (!AppliedMesh.IsEmpty())  Data->SetStringField(TEXT("mesh"), AppliedMesh);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // delete_actor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("delete_actor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();

        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));

        UEditorActorSubsystem* Sub = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
        if (!Sub) throw std::runtime_error("EditorActorSubsystem unavailable");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "DeleteActor", "MCP Delete Actor"));
        const bool bOk = Sub->DestroyActor(Actor);
        if (!bOk) throw std::runtime_error("DestroyActor failed");

        return Success();
    }));

    // -------------------------------------------------------------------------
    // rename_actor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("rename_actor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const FString NewLabel = GetStr(Params, TEXT("new_label"), TEXT(""));
        if (NewLabel.IsEmpty()) throw std::runtime_error("new_label is required");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "RenameActor", "MCP Rename Actor"));
        Actor->Modify();
        Actor->SetActorLabel(NewLabel);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), Actor->GetActorLabel());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // find_actors
    // -------------------------------------------------------------------------
    Router->Register(TEXT("find_actors"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);
        const FString NameFilter  = GetStr(Params, TEXT("name_filter"),  TEXT(""));
        const FString ClassFilter = GetStr(Params, TEXT("class_filter"), TEXT(""));
        const FString TagFilter   = GetStr(Params, TEXT("tag_filter"),   TEXT(""));
        const int32   MaxResults  = GetInt(Params, TEXT("max_results"),  1000);

        TArray<TSharedPtr<FJsonValue>> ActorArr;

        for (TActorIterator<AActor> It(World); It && ActorArr.Num() < MaxResults; ++It)
        {
            AActor* Actor = *It;
            if (!Actor || Actor->IsPendingKillPending()) continue;

            if (!NameFilter.IsEmpty()  && !Actor->GetActorLabel().Contains(NameFilter))  continue;
            if (!ClassFilter.IsEmpty() && !Actor->GetClass()->GetName().Contains(ClassFilter)) continue;
            if (!TagFilter.IsEmpty()   && !Actor->ActorHasTag(FName(*TagFilter)))         continue;

            TSharedPtr<FJsonObject> A = MakeShared<FJsonObject>();
            A->SetStringField(TEXT("label"), Actor->GetActorLabel());
            A->SetStringField(TEXT("class"), Actor->GetClass()->GetName());
            A->SetStringField(TEXT("path"),  Actor->GetPathName());

            const FVector Loc = Actor->GetActorLocation();
            A->SetNumberField(TEXT("x"), Loc.X);
            A->SetNumberField(TEXT("y"), Loc.Y);
            A->SetNumberField(TEXT("z"), Loc.Z);

            ActorArr.Add(MakeShared<FJsonValueObject>(A));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("actors"), ActorArr);
        Data->SetNumberField(TEXT("count"),  (double)ActorArr.Num());
        return SuccessWithData(MarkWorld(Data, World));
    }));

    // -------------------------------------------------------------------------
    // get_actor_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_actor_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")), World);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("label"),    Actor->GetActorLabel());
        Data->SetStringField(TEXT("class"),    Actor->GetClass()->GetName());
        Data->SetStringField(TEXT("path"),     Actor->GetPathName());
        Data->SetBoolField  (TEXT("hidden"),   Actor->IsHidden());
        Data->SetBoolField  (TEXT("hidden_in_editor"), Actor->IsTemporarilyHiddenInEditor(true));
        Data->SetBoolField  (TEXT("selected"), Actor->IsSelected());

        const FTransform T = Actor->GetActorTransform();
        TSharedPtr<FJsonObject> Loc = MakeShared<FJsonObject>();
        Loc->SetNumberField(TEXT("x"), T.GetLocation().X);
        Loc->SetNumberField(TEXT("y"), T.GetLocation().Y);
        Loc->SetNumberField(TEXT("z"), T.GetLocation().Z);
        Data->SetObjectField(TEXT("location"), Loc);

        TSharedPtr<FJsonObject> Rot = MakeShared<FJsonObject>();
        Rot->SetNumberField(TEXT("pitch"), T.GetRotation().Rotator().Pitch);
        Rot->SetNumberField(TEXT("yaw"),   T.GetRotation().Rotator().Yaw);
        Rot->SetNumberField(TEXT("roll"),  T.GetRotation().Rotator().Roll);
        Data->SetObjectField(TEXT("rotation"), Rot);

        TSharedPtr<FJsonObject> Scale = MakeShared<FJsonObject>();
        Scale->SetNumberField(TEXT("x"), T.GetScale3D().X);
        Scale->SetNumberField(TEXT("y"), T.GetScale3D().Y);
        Scale->SetNumberField(TEXT("z"), T.GetScale3D().Z);
        Data->SetObjectField(TEXT("scale"), Scale);

        // Tags
        TArray<TSharedPtr<FJsonValue>> TagArr;
        for (const FName& Tag : Actor->Tags)
            TagArr.Add(MakeShared<FJsonValueString>(Tag.ToString()));
        Data->SetArrayField(TEXT("tags"), TagArr);

        // Components
        TArray<TSharedPtr<FJsonValue>> CompArr;
        TArray<UActorComponent*> Components;
        Actor->GetComponents(Components);
        for (UActorComponent* Comp : Components)
        {
            TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
            C->SetStringField(TEXT("name"),  Comp->GetName());
            C->SetStringField(TEXT("class"), Comp->GetClass()->GetName());
            CompArr.Add(MakeShared<FJsonValueObject>(C));
        }
        Data->SetArrayField(TEXT("components"), CompArr);

        return SuccessWithData(MarkWorld(Data, World));
    }));

    // -------------------------------------------------------------------------
    // select_actor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("select_actor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const bool bSelect    = GetBool(Params, TEXT("select"),     true);
        const bool bExclusive = GetBool(Params, TEXT("exclusive"),  true);

        if (bExclusive && bSelect)
        {
            GEditor->SelectNone(true, true, false);
        }
        GEditor->SelectActor(Actor, bSelect, /*bNotify=*/true, /*bSelectEvenIfHidden=*/true);

        return Success();
    }));

    // -------------------------------------------------------------------------
    // duplicate_actor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("duplicate_actor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));

        UEditorActorSubsystem* Sub = GEditor->GetEditorSubsystem<UEditorActorSubsystem>();
        if (!Sub) throw std::runtime_error("EditorActorSubsystem unavailable");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "DuplicateActor", "MCP Duplicate Actor"));

        // Select only this actor then duplicate
        GEditor->SelectNone(false, false, false);
        GEditor->SelectActor(Actor, true, false);

        FVector Offset(
            GetFloat(Params, TEXT("offset_x"), 100.f),
            GetFloat(Params, TEXT("offset_y"), 0.f),
            GetFloat(Params, TEXT("offset_z"), 0.f));

        AActor* Duplicate = Sub->DuplicateActor(Actor, nullptr, Offset);
        if (!Duplicate) throw std::runtime_error("DuplicateActor returned null");
        const FString NewLabel = GetStr(Params, TEXT("new_label"));
        if (!NewLabel.IsEmpty()) Duplicate->SetActorLabel(NewLabel);   // in the same undo step

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), Duplicate->GetActorLabel());
        Data->SetStringField(TEXT("actor_path"),  Duplicate->GetPathName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // move_actor
    // -------------------------------------------------------------------------
    Router->Register(TEXT("move_actor"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));

        MCPPropertyUtils::RequirePlace(Actor);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "MoveActor", "MCP Move Actor"));
        Actor->Modify();

        FVector NewLoc(
            GetFloat(Params, TEXT("x"), Actor->GetActorLocation().X),
            GetFloat(Params, TEXT("y"), Actor->GetActorLocation().Y),
            GetFloat(Params, TEXT("z"), Actor->GetActorLocation().Z));

        Actor->SetActorLocation(NewLoc, /*bSweep=*/false, nullptr, ETeleportType::TeleportPhysics);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        const FVector Now = Actor->GetActorLocation();
        Data->SetNumberField(TEXT("x"), Now.X);
        Data->SetNumberField(TEXT("y"), Now.Y);
        Data->SetNumberField(TEXT("z"), Now.Z);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_actor_tag
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_actor_tag"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const FString Tag    = GetStr (Params, TEXT("tag"),    TEXT(""));
        const bool    bAdd   = GetBool(Params, TEXT("add"),    true);

        if (Tag.IsEmpty()) throw std::runtime_error("tag is required");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetActorTag", "MCP Set Actor Tag"));
        Actor->Modify();

        FName TagName(*Tag);
        if (bAdd)
        {
            Actor->Tags.AddUnique(TagName);
        }
        else
        {
            Actor->Tags.Remove(TagName);
        }

        return Success();
    }));

    // -------------------------------------------------------------------------
    // set_actor_visibility
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_actor_visibility"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor   = RequireActor(GetStr(Params, TEXT("label")));
        const bool bHidden = GetBool(Params, TEXT("hidden"), false);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetActorVisibility", "MCP Set Actor Visibility"));
        Actor->Modify();
        Actor->SetIsTemporarilyHiddenInEditor(bHidden);
        const bool bInGame = GetBool(Params, TEXT("in_game"), false);
        if (bInGame)
        {
            Actor->SetActorHiddenInGame(bHidden);
            Actor->MarkPackageDirty();
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("hidden_in_editor"), Actor->IsTemporarilyHiddenInEditor(true));
        Data->SetBoolField(TEXT("hidden_in_game"),   Actor->IsHidden());
        if (!bInGame)
            Data->SetStringField(TEXT("note"), TEXT("Only the editor viewport changed, for this session. Pass in_game=true to change the game too"));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // group_actors
    // -------------------------------------------------------------------------
    Router->Register(TEXT("group_actors"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        UWorld* World = GetEditorWorld();

        TArray<FString> Labels = GetStrArray(Params, TEXT("actor_labels"));
        if (Labels.Num() < 2) throw std::runtime_error("group_actors requires at least 2 actor_labels");

        TArray<AActor*> ToGroup;
        for (const FString& Lbl : Labels)
        {
            AActor* Found = FindActor(Lbl);
            if (!Found) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Actor not found: %s"), *Lbl)));
            ToGroup.Add(Found);
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "GroupActors", "MCP Group Actors"));

        // Select actors
        GEditor->SelectNone(false, false, false);
        for (AActor* A : ToGroup)
            GEditor->SelectActor(A, true, false);

        UActorGroupingUtils::Get()->GroupSelected();

        return Success();
    }));
}
