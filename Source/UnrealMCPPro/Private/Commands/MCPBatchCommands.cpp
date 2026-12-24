#include "Commands/MCPBatchCommands.h"
#include "MCPPropertyUtils.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "ScopedTransaction.h"
#include "EngineUtils.h"
#include "UObject/UnrealType.h"
#include "UObject/PropertyPortFlags.h"
#include "Subsystems/EditorActorSubsystem.h"
#include <stdexcept>

// Helper: find actor by label or name within a world
static AActor* BatchFindActor(UWorld* World, const FString& Label)
{
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor = *It;
        if (Actor->GetActorLabel() == Label || Actor->GetName() == Label)
            return Actor;
    }
    return nullptr;
}

// Helper: parse "X,Y,Z" string into FVector
static FVector ParseVec(const FString& S, const FVector& Default = FVector::ZeroVector)
{
    TArray<FString> Parts;
    S.ParseIntoArray(Parts, TEXT(","));
    if (Parts.Num() >= 3)
    {
        return FVector(FCString::Atof(*Parts[0]), FCString::Atof(*Parts[1]), FCString::Atof(*Parts[2]));
    }
    return Default;
}

// Helper: parse "Pitch,Yaw,Roll" string into FRotator
static FRotator ParseRot(const FString& S)
{
    TArray<FString> Parts;
    S.ParseIntoArray(Parts, TEXT(","));
    if (Parts.Num() >= 3)
    {
        return FRotator(FCString::Atof(*Parts[0]), FCString::Atof(*Parts[1]), FCString::Atof(*Parts[2]));
    }
    return FRotator::ZeroRotator;
}

/** A batch in which nothing worked is a failure, not a success with a list of errors. */
static void RequireAny(int32 Done, const TArray<FString>& Errors)
{
    if (!Done)
        throw std::runtime_error(TCHAR_TO_UTF8(*(TEXT("Nothing was changed. ") + (Errors.Num() ? FString::Join(Errors, TEXT("; ")) : FString(TEXT("The list is empty"))))));
}

void FMCPBatchCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // batch_spawn_actors
    // -------------------------------------------------------------------------
    Router->Register(TEXT("batch_spawn_actors"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("batch_spawn_actors"));
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("Editor world not available");

        // Expect "actors" array
        const TArray<TSharedPtr<FJsonValue>>* ActorsArr = nullptr;
        if (!Params.IsValid() || !Params->TryGetArrayField(TEXT("actors"), ActorsArr) || !ActorsArr)
            throw std::runtime_error("actors array is required");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "BatchSpawnActors", "MCP Batch Spawn Actors"));

        TArray<TSharedPtr<FJsonValue>> SpawnedArr;
        TArray<FString> Errors;

        for (const TSharedPtr<FJsonValue>& Val : *ActorsArr)
        {
            const TSharedPtr<FJsonObject>* EntryObj = nullptr;
            if (!Val->TryGetObject(EntryObj) || !EntryObj) continue;

            const FString ClassName = (*EntryObj)->GetStringField(TEXT("class"));
            const FString Label     = (*EntryObj)->GetStringField(TEXT("label"));

            // Parse location (can be "x,y,z" string or individual x/y/z fields)
            FVector Loc = FVector::ZeroVector;
            FString LocStr;
            if ((*EntryObj)->TryGetStringField(TEXT("location"), LocStr))
            {
                Loc = ParseVec(LocStr);
            }
            else
            {
                double X = 0, Y = 0, Z = 0;
                (*EntryObj)->TryGetNumberField(TEXT("x"), X);
                (*EntryObj)->TryGetNumberField(TEXT("y"), Y);
                (*EntryObj)->TryGetNumberField(TEXT("z"), Z);
                Loc = FVector((float)X, (float)Y, (float)Z);
            }

            // Parse rotation
            FRotator Rot = FRotator::ZeroRotator;
            FString RotStr;
            if ((*EntryObj)->TryGetStringField(TEXT("rotation"), RotStr))
            {
                Rot = ParseRot(RotStr);
            }

            // Resolve class
            UClass* SpawnClass = nullptr;
            for (TObjectIterator<UClass> It; It; ++It)
            {
                if (It->GetName() == ClassName || It->GetPathName() == ClassName)
                {
                    SpawnClass = *It;
                    break;
                }
            }

            if (!SpawnClass || !SpawnClass->IsChildOf(AActor::StaticClass()))
            {
                Errors.Add(FString::Printf(TEXT("Unknown class '%s' for label '%s'"), *ClassName, *Label));
                continue;
            }

            FActorSpawnParameters SpawnP;
            SpawnP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

            AActor* NewActor = World->SpawnActor<AActor>(SpawnClass, Loc, Rot, SpawnP);
            if (!NewActor)
            {
                Errors.Add(FString::Printf(TEXT("SpawnActor failed for class '%s'"), *ClassName));
                continue;
            }

            MCPPropertyUtils::FinishSpawn(NewActor, FTransform(Rot, Loc));
            if (!Label.IsEmpty())
                NewActor->SetActorLabel(Label);
            NewActor->MarkPackageDirty();

            TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
            R->SetStringField(TEXT("label"), NewActor->GetActorLabel());
            R->SetStringField(TEXT("path"),  NewActor->GetPathName());
            R->SetStringField(TEXT("class"), NewActor->GetClass()->GetName());
            SpawnedArr.Add(MakeShared<FJsonValueObject>(R));
        }

        RequireAny(SpawnedArr.Num(), Errors);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("spawned"), SpawnedArr);
        Data->SetNumberField(TEXT("count"),   (double)SpawnedArr.Num());

        if (Errors.Num() > 0)
        {
            TArray<TSharedPtr<FJsonValue>> ErrArr;
            for (const FString& E : Errors)
                ErrArr.Add(MakeShared<FJsonValueString>(E));
            Data->SetArrayField(TEXT("errors"), ErrArr);
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // batch_set_property
    // -------------------------------------------------------------------------
    Router->Register(TEXT("batch_set_property"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("batch_set_property"));
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("Editor world not available");

        TArray<FString> Labels = GetStrArray(Params, TEXT("labels"));
        if (Labels.Num() == 0) throw std::runtime_error("labels array is required and must not be empty");

        const FString PropertyName = GetStr(Params, TEXT("property"), TEXT(""));
        if (PropertyName.IsEmpty()) throw std::runtime_error("property is required");

        const TSharedPtr<FJsonValue> Value = Params->TryGetField(TEXT("value"));
        if (!Value.IsValid()) throw std::runtime_error("value is required");

        // Optional component name
        const FString ComponentName = GetStr(Params, TEXT("component"), TEXT(""));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "BatchSetProperty", "MCP Batch Set Property"));

        TArray<FString> Applied;
        TArray<FString> Errors;

        for (const FString& Lbl : Labels)
        {
            AActor* Actor = BatchFindActor(World, Lbl);
            if (!Actor)
            {
                Errors.Add(FString::Printf(TEXT("Actor not found: %s"), *Lbl));
                continue;
            }

            UObject* Target = Actor;
            if (!ComponentName.IsEmpty())
            {
                Target = nullptr;
                TArray<UActorComponent*> Comps;
                Actor->GetComponents(Comps);
                for (UActorComponent* C : Comps)
                {
                    if (C->GetName() == ComponentName || C->GetClass()->GetName() == ComponentName)
                    {
                        Target = C;
                        break;
                    }
                }
                if (!Target)
                {
                    Errors.Add(FString::Printf(TEXT("'%s' has no component '%s'"), *Lbl, *ComponentName));
                    continue;
                }
            }

            FString Error;
            if (!MCPPropertyUtils::SetPropertyFromJson(Target, PropertyName, Value, Error))
            {
                Errors.Add(FString::Printf(TEXT("'%s': %s"), *Lbl, *Error));
                continue;
            }
            Actor->MarkPackageDirty();
            Applied.Add(Lbl);
        }
        if (Applied.Num() == 0)
            throw std::runtime_error(TCHAR_TO_UTF8(*(TEXT("Nothing was changed. ") + FString::Join(Errors, TEXT("; ")).Left(2000))));

        RequireAny(Applied.Num(), Errors);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetNumberField(TEXT("applied_count"), (double)Applied.Num());

        TArray<TSharedPtr<FJsonValue>> AppliedArr;
        for (const FString& S : Applied) AppliedArr.Add(MakeShared<FJsonValueString>(S));
        Data->SetArrayField(TEXT("applied"), AppliedArr);

        if (Errors.Num() > 0)
        {
            TArray<TSharedPtr<FJsonValue>> ErrArr;
            for (const FString& E : Errors) ErrArr.Add(MakeShared<FJsonValueString>(E));
            Data->SetArrayField(TEXT("errors"), ErrArr);
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // batch_transform
    // -------------------------------------------------------------------------
    Router->Register(TEXT("batch_transform"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE(TEXT("batch_transform"));
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("Editor world not available");

        // Expect "transforms" array: [{label, location?, rotation?, scale?}]
        const TArray<TSharedPtr<FJsonValue>>* TransformsArr = nullptr;
        if (!Params.IsValid() || !Params->TryGetArrayField(TEXT("transforms"), TransformsArr) || !TransformsArr)
            throw std::runtime_error("transforms array is required");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "BatchTransform", "MCP Batch Transform"));

        TArray<TSharedPtr<FJsonValue>> Results;
        TArray<FString> Errors;

        for (const TSharedPtr<FJsonValue>& Val : *TransformsArr)
        {
            const TSharedPtr<FJsonObject>* EntryObj = nullptr;
            if (!Val->TryGetObject(EntryObj) || !EntryObj) continue;

            FString Label;
            (*EntryObj)->TryGetStringField(TEXT("label"), Label);
            if (Label.IsEmpty()) { Errors.Add(TEXT("Entry missing label")); continue; }

            AActor* Actor = BatchFindActor(World, Label);
            if (!Actor)
            {
                Errors.Add(FString::Printf(TEXT("Actor not found: %s"), *Label));
                continue;
            }

            if (!Actor->GetRootComponent())
            {
                Errors.Add(FString::Printf(TEXT("'%s' has no root component, so it has no position"), *Label));
                continue;
            }

            bool bAny = false;
            for (const TCHAR* Key : { TEXT("location"), TEXT("x"), TEXT("y"), TEXT("z"), TEXT("rotation"), TEXT("scale"), TEXT("scale_x"), TEXT("scale_y"), TEXT("scale_z") })
                bAny |= (*EntryObj)->HasField(Key);
            if (!bAny)
            {
                Errors.Add(FString::Printf(TEXT("'%s': no location, rotation or scale was given"), *Label));
                continue;
            }

            Actor->Modify();

            // Location
            FString LocStr;
            if ((*EntryObj)->TryGetStringField(TEXT("location"), LocStr))
            {
                Actor->SetActorLocation(ParseVec(LocStr), false, nullptr, ETeleportType::TeleportPhysics);
            }
            else
            {
                double X, Y, Z;
                bool bHasX = (*EntryObj)->TryGetNumberField(TEXT("x"), X);
                bool bHasY = (*EntryObj)->TryGetNumberField(TEXT("y"), Y);
                bool bHasZ = (*EntryObj)->TryGetNumberField(TEXT("z"), Z);
                if (bHasX || bHasY || bHasZ)
                {
                    FVector Loc = Actor->GetActorLocation();
                    if (bHasX) Loc.X = (float)X;
                    if (bHasY) Loc.Y = (float)Y;
                    if (bHasZ) Loc.Z = (float)Z;
                    Actor->SetActorLocation(Loc, false, nullptr, ETeleportType::TeleportPhysics);
                }
            }

            // Rotation
            FString RotStr;
            if ((*EntryObj)->TryGetStringField(TEXT("rotation"), RotStr))
            {
                Actor->SetActorRotation(ParseRot(RotStr));
            }

            // Scale
            FString ScaleStr;
            if ((*EntryObj)->TryGetStringField(TEXT("scale"), ScaleStr))
            {
                Actor->SetActorScale3D(ParseVec(ScaleStr, FVector::OneVector));
            }
            else
            {
                double SX, SY, SZ;
                bool bHasSX = (*EntryObj)->TryGetNumberField(TEXT("scale_x"), SX);
                bool bHasSY = (*EntryObj)->TryGetNumberField(TEXT("scale_y"), SY);
                bool bHasSZ = (*EntryObj)->TryGetNumberField(TEXT("scale_z"), SZ);
                if (bHasSX || bHasSY || bHasSZ)
                {
                    FVector S = Actor->GetActorScale3D();
                    if (bHasSX) S.X = (float)SX;
                    if (bHasSY) S.Y = (float)SY;
                    if (bHasSZ) S.Z = (float)SZ;
                    Actor->SetActorScale3D(S);
                }
            }

            Actor->MarkPackageDirty();

            TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
            R->SetStringField(TEXT("label"), Actor->GetActorLabel());
            const FVector Loc = Actor->GetActorLocation();
            R->SetNumberField(TEXT("x"), Loc.X);
            R->SetNumberField(TEXT("y"), Loc.Y);
            R->SetNumberField(TEXT("z"), Loc.Z);
            Results.Add(MakeShared<FJsonValueObject>(R));
        }

        RequireAny(Results.Num(), Errors);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("results"), Results);
        Data->SetNumberField(TEXT("count"),   (double)Results.Num());

        if (Errors.Num() > 0)
        {
            TArray<TSharedPtr<FJsonValue>> ErrArr;
            for (const FString& E : Errors) ErrArr.Add(MakeShared<FJsonValueString>(E));
            Data->SetArrayField(TEXT("errors"), ErrArr);
        }

        return SuccessWithData(Data);
    }));
}
