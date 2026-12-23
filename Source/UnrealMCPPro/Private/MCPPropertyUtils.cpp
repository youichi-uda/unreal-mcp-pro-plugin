#include "MCPPropertyUtils.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Factories/Factory.h"
#include "JsonObjectConverter.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include <stdexcept>

namespace MCPPropertyUtils
{
    static FString Squash(const FString& In)
    {
        FString Out = In.Replace(TEXT(" "), TEXT("")).Replace(TEXT("_"), TEXT(""));
        return Out.ToLower();
    }

    FProperty* FindPropertyLoose(const UStruct* Struct, const FString& Name)
    {
        if (!Struct || Name.IsEmpty()) return nullptr;
        if (FProperty* Exact = Struct->FindPropertyByName(FName(*Name))) return Exact;

        const FString Want = Squash(Name);
        const FString WantB = TEXT("b") + Want;
        for (TFieldIterator<FProperty> It(Struct); It; ++It)
        {
            FProperty* P = *It;
            const FString N = Squash(P->GetName());
            if (N == Want || N == WantB) return P;
#if WITH_EDITOR
            if (Squash(P->GetDisplayNameText().ToString()) == Want) return P;
#endif
        }
        return nullptr;
    }

    FString ExportValue(UObject* Obj, FProperty* Prop)
    {
        FString Out;
        if (Obj && Prop)
            Prop->ExportTextItem_Direct(Out, Prop->ContainerPtrToValuePtr<void>(Obj), nullptr, Obj, PPF_None);
        return Out;
    }

    bool SetPropertyFromJson(UObject* Obj, const FString& Name, const TSharedPtr<FJsonValue>& Value, FString& OutError)
    {
        if (!Obj) { OutError = TEXT("null object"); return false; }
        FProperty* Prop = FindPropertyLoose(Obj->GetClass(), Name);
        if (!Prop)
        {
            OutError = FString::Printf(TEXT("%s: no property '%s'"), *Obj->GetClass()->GetName(), *Name);
            return false;
        }
        if (!Value.IsValid())
        {
            OutError = FString::Printf(TEXT("%s: missing value"), *Name);
            return false;
        }

        Obj->Modify();
#if WITH_EDITOR
        Obj->PreEditChange(Prop);
#endif
        FProperty* const OuterProp = Prop;
        void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(Obj);
        bool bOk = false;
        FString Str;
        // Wrapper structs such as FValueOrBBKey_Float (BT node values in 5.5+): a plain number/bool/string
        // sets their DefaultValue member.
        if (FStructProperty* SP = CastField<FStructProperty>(Prop))
        {
            FProperty* Inner = SP->Struct->FindPropertyByName(TEXT("DefaultValue"));
            const bool bScalarJson = Value->Type == EJson::Number || Value->Type == EJson::Boolean
                || (Value->Type == EJson::String && !Value->AsString().StartsWith(TEXT("(")));
            if (Inner && bScalarJson)
            {
                Prop = Inner;
                ValuePtr = Inner->ContainerPtrToValuePtr<void>(ValuePtr);
            }
        }
        const bool bIsTextLike = Prop->IsA<FStrProperty>() || Prop->IsA<FNameProperty>() || Prop->IsA<FTextProperty>();
        if (!bIsTextLike && Value->TryGetString(Str))
        {
            bOk = Prop->ImportText_Direct(*Str, ValuePtr, Obj, PPF_None) != nullptr;
            if (!bOk) OutError = FString::Printf(TEXT("%s: could not parse '%s' as %s"), *Name, *Str, *Prop->GetCPPType());
        }
        else
        {
            FText Reason;
            bOk = FJsonObjectConverter::JsonValueToUProperty(Value, Prop, ValuePtr, 0, 0, false, &Reason);
            if (!bOk) OutError = FString::Printf(TEXT("%s: %s"), *Name,
                Reason.IsEmpty() ? *FString::Printf(TEXT("value does not fit %s"), *Prop->GetCPPType()) : *Reason.ToString());
        }
#if WITH_EDITOR
        FPropertyChangedEvent Event(OuterProp, EPropertyChangeType::ValueSet);
        Obj->PostEditChangeProperty(Event);
#endif
        return bOk;
    }

    TSharedPtr<FJsonObject> ApplyJson(UObject* Obj, const TSharedPtr<FJsonObject>& Values)
    {
        TSharedPtr<FJsonObject> Applied = MakeShared<FJsonObject>();
        TArray<TSharedPtr<FJsonValue>> Errors;
        if (Values.IsValid())
        {
            for (const auto& Pair : Values->Values)
            {
                FString Err;
                const FString Key(*Pair.Key);   // FString (5.7) or FSharedString (5.8) keys
                if (SetPropertyFromJson(Obj, Key, Pair.Value, Err))
                {
                    FProperty* Prop = FindPropertyLoose(Obj->GetClass(), Key);
                    Applied->SetStringField(Prop ? Prop->GetName() : Key, ExportValue(Obj, Prop));
                }
                else
                {
                    Errors.Add(MakeShared<FJsonValueString>(Err));
                }
            }
        }
        TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
        Result->SetObjectField(TEXT("applied"), Applied);
        Result->SetArrayField(TEXT("errors"), Errors);
        return Result;
    }

    bool HasErrors(const TSharedPtr<FJsonObject>& ApplyResult)
    {
        const TArray<TSharedPtr<FJsonValue>>* Errors = nullptr;
        return ApplyResult.IsValid() && ApplyResult->TryGetArrayField(TEXT("errors"), Errors) && Errors && Errors->Num() > 0;
    }

    FString ErrorsToString(const TSharedPtr<FJsonObject>& ApplyResult)
    {
        TArray<FString> Parts;
        const TArray<TSharedPtr<FJsonValue>>* Errors = nullptr;
        if (ApplyResult.IsValid() && ApplyResult->TryGetArrayField(TEXT("errors"), Errors) && Errors)
            for (const TSharedPtr<FJsonValue>& E : *Errors) Parts.Add(E->AsString());
        return FString::Join(Parts, TEXT("; "));
    }

    UFactory* FindNewAssetFactory(UClass* AssetClass)
    {
        if (!AssetClass) return nullptr;
        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
        for (UFactory* Factory : AssetTools.GetNewAssetFactories())
        {
            if (Factory && Factory->GetSupportedClass() == AssetClass)
                return Factory;
        }
        return nullptr;
    }

    UObject* CreateAsset(UClass* AssetClass, const FString& Name, const FString& FolderPath, UFactory* Factory)
    {
        if (!AssetClass) throw std::runtime_error("Asset class is not available (is the owning plugin enabled?)");
        if (Name.IsEmpty()) throw std::runtime_error("asset name is required");
        FString Folder = FolderPath.IsEmpty() ? TEXT("/Game") : FolderPath;
        while (Folder.EndsWith(TEXT("/"))) Folder.LeftChopInline(1);
        if (!Folder.StartsWith(TEXT("/")))
            throw std::runtime_error("path must be a content folder such as /Game/MyFolder");

        const FString PackageName = Folder / Name;
        if (FindPackage(nullptr, *PackageName) || FPackageName::DoesPackageExist(PackageName))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("An asset already exists at %s"), *PackageName)));

        if (!Factory) Factory = FindNewAssetFactory(AssetClass);

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();
        UObject* NewAsset = AssetTools.CreateAsset(Name, Folder, AssetClass, Factory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create %s at %s"), *AssetClass->GetName(), *PackageName)));
        return NewAsset;
    }

    FName FreeObjectName(UObject* Outer, UClass* Class, const FString& Wanted)
    {
        if (Wanted.IsEmpty()) return MakeUniqueObjectName(Outer, Class, Class->GetFName());
        const FName Name(*Wanted);
        UObject* Old = StaticFindObjectFast(nullptr, Outer, Name);
        if (!Old) return Name;
        if (IsValid(Old))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' already exists in %s (%s). Use another name"),
                *Wanted, *Outer->GetName(), *Old->GetClass()->GetName())));
        return MakeUniqueObjectName(Outer, Class, Name);
    }

    UObject* FindAssetByName(UClass* AssetClass, const FString& Name, const FString& RootHint)
    {
        if (!AssetClass) return nullptr;
        IAssetRegistry& AR = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
        TArray<FAssetData> Assets;
        AR.GetAssetsByClass(AssetClass->GetClassPathName(), Assets, true);
        const FAssetData* Best = nullptr;
        for (const FAssetData& AD : Assets)
        {
            if (!AD.AssetName.ToString().Equals(Name, ESearchCase::IgnoreCase)) continue;
            if (!Best) Best = &AD;
            if (!RootHint.IsEmpty() && AD.PackagePath.ToString().StartsWith(RootHint)) { Best = &AD; break; }
        }
        return Best ? Best->GetAsset() : nullptr;
    }
}
