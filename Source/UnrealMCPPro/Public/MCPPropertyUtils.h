#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

class UFactory;
class AVolume;
class AActor;

/** Reflection helpers shared by commands that set arbitrary properties from JSON. */
namespace MCPPropertyUtils
{
    /**
     * Find a property by name: exact, case-insensitive, with/without the bool "b" prefix,
     * or by its editor display name ("Points Per Squared Meter").
     */
    FProperty* FindPropertyLoose(const UStruct* Struct, const FString& Name);

    /**
     * Set one property on Obj from a JSON value. Strings are imported with Unreal text
     * syntax (enums, structs like (X=1,Y=2), object paths); numbers, bools, arrays and
     * objects go through FJsonObjectConverter. Calls Pre/PostEditChange.
     */
    bool SetPropertyFromJson(UObject* Obj, const FString& Name, const TSharedPtr<FJsonValue>& Value, FString& OutError);

    /**
     * Apply every field of Values to Obj, or none if one of them cannot be read. Returns { applied: {name: exported value}, errors: [..] }.
     * Use HasErrors() to decide whether to fail the command.
     */
    TSharedPtr<FJsonObject> ApplyJson(UObject* Obj, const TSharedPtr<FJsonObject>& Values);
    bool HasErrors(const TSharedPtr<FJsonObject>& ApplyResult);
    FString ErrorsToString(const TSharedPtr<FJsonObject>& ApplyResult);

    /**
     * As SetPropertyFromJson, for a default (a class default object or a component template): the objects that still
     * had the old default get the new one, as in the Details panel. Without this, placed actors keep the old value
     * and are saved with it as their own. Counts the placed ones that followed, and those with a value of their own.
     */
    bool SetDefaultFromJson(UObject* Template, const FString& Name, const TSharedPtr<FJsonValue>& Value, FString& OutError,
        int32& OutUpdated, int32& OutOwnValue);

    /**
     * What the engine's JSON converter would pass over or change without a word: a field that the struct does not have,
     * 3.5 or 300 for a byte, "abc" for a number, at any depth. Empty if there is nothing.
     */
    FString JsonProblem(const UStruct* Struct, const TSharedPtr<FJsonObject>& Values);

    /** What ApplyJson() would answer for a new object of this class: ask before the node is made. Empty if there is nothing. */
    FString NewObjectProblem(UClass* Class, const TSharedPtr<FJsonObject>& Values);

    /** Export a property value as Unreal text. */
    FString ExportValue(UObject* Obj, FProperty* Prop);

    /** First factory (from AssetTools' "new asset" factories) whose SupportedClass is exactly AssetClass. */
    UFactory* FindNewAssetFactory(UClass* AssetClass);

    /**
     * Create a new asset via its editor factory (falls back to the asset class's default factory
     * resolution in AssetTools). Throws if the asset already exists or creation fails.
     * Factory may be passed pre-configured (e.g. a "copy from" property set).
     */
    UObject* CreateAsset(UClass* AssetClass, const FString& Name, const FString& FolderPath, UFactory* Factory = nullptr);

    /** Throws if there is an asset of this name in the folder, saved or not. */
    void RequireFreeAsset(const FString& FolderPath, const FString& Name);
    /** The same for a file to import, also for its other meshes, or its other animations (Name_Part). */
    void RequireFreeImport(const FString& FolderPath, const FString& Name, const FString& File, bool bMeshes);

    /**
     * The name for NewObject(). NewObject() with a name that is in use rebuilds the old object in place,
     * and ends the editor if the class differs. Throws if a living object has the name; takes another
     * name if the old object was deleted and only waits for garbage collection, or if Wanted is empty.
     */
    FName FreeObjectName(UObject* Outer, UClass* Class, const FString& Wanted);

    /** Give a volume its box. SpawnActor() alone leaves a volume without any shape, and it then does nothing. */
    void BuildBox(AVolume* Volume, const FVector& HalfExtent);

    /**
     * What the editor does after placing an actor and SpawnActor() does not: a plain Actor gets a root
     * component (without one it has no position), a volume gets its box (200 units, or 2 x HalfExtent).
     */
    void FinishSpawn(AActor* Actor, const FTransform& Transform, const FVector& HalfExtent = FVector(100.0));

    /** Throws if the actor has no root component: every move of it would be lost. */
    void RequirePlace(const AActor* Actor);

    /**
     * A class by class path, Blueprint path or short name (with or without the A/U prefix; a Blueprint's
     * asset name works too). Throws if it is not found or is not a Base.
     */
    UClass* RequireClass(const FString& Name, UClass* Base);

    /** Find an asset of AssetClass by short name in the asset registry (prefers RootHint, e.g. "/Niagara/"). */
    UObject* FindAssetByName(UClass* AssetClass, const FString& Name, const FString& RootHint = FString());
}
