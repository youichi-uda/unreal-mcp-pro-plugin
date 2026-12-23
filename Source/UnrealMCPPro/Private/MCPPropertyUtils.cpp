#include "MCPPropertyUtils.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "ActorFactories/ActorFactory.h"
#include "Builders/CubeBuilder.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Volume.h"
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

    void BuildBox(AVolume* Volume, const FVector& HalfExtent)
    {
        if (HalfExtent.X <= 0 || HalfExtent.Y <= 0 || HalfExtent.Z <= 0)
            throw std::runtime_error("The box extent must be greater than 0 on every axis");
        UCubeBuilder* Builder = NewObject<UCubeBuilder>();
        Builder->X = HalfExtent.X * 2;
        Builder->Y = HalfExtent.Y * 2;
        Builder->Z = HalfExtent.Z * 2;
        UActorFactory::CreateBrushForVolumeActor(Volume, Builder);
    }

    UClass* RequireClass(const FString& InName, UClass* Base)
    {
        const FString Name = InName.TrimStartAndEnd();
        UClass* Found = nullptr;
        if (Name.StartsWith(TEXT("/")))
        {
            if (UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *Name, nullptr, LOAD_NoWarn | LOAD_Quiet))
                Found = BP->GeneratedClass;
            else
                Found = LoadObject<UClass>(nullptr, *Name, nullptr, LOAD_NoWarn | LOAD_Quiet);
        }
        else if (!Name.IsEmpty())
        {
            Found = FindFirstObject<UClass>(*Name, EFindFirstObjectOptions::NativeFirst);
            if (!Found && Name.Len() > 1 && (Name[0] == TEXT('U') || Name[0] == TEXT('A')))
                Found = FindFirstObject<UClass>(*Name.Mid(1), EFindFirstObjectOptions::NativeFirst);
            if (!Found)
                if (UBlueprint* BP = Cast<UBlueprint>(FindAssetByName(UBlueprint::StaticClass(), Name)))
                    Found = BP->GeneratedClass;
        }
        if (!Found)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Class not found: %s. Use a class path (/Script/Module.Class) or a Blueprint path"), *InName)));
        if (Base && !Found->IsChildOf(Base))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s is not a %s"), *Found->GetName(), *Base->GetName())));
        return Found;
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
