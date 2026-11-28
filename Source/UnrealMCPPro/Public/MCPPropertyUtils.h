#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

class UFactory;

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
     * Apply every field of Values to Obj. Returns { applied: {name: exported value}, errors: [..] }.
     * Use HasErrors() to decide whether to fail the command.
     */
    TSharedPtr<FJsonObject> ApplyJson(UObject* Obj, const TSharedPtr<FJsonObject>& Values);
    bool HasErrors(const TSharedPtr<FJsonObject>& ApplyResult);
    FString ErrorsToString(const TSharedPtr<FJsonObject>& ApplyResult);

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

    /** Find an asset of AssetClass by short name in the asset registry (prefers RootHint, e.g. "/Niagara/"). */
    UObject* FindAssetByName(UClass* AssetClass, const FString& Name, const FString& RootHint = FString());
}
