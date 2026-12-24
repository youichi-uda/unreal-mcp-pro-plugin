#include "MCPPropertyUtils.h"
#include "MCPTypeParser.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "ActorFactories/ActorFactory.h"
#include "Builders/CubeBuilder.h"
#include "Engine/Blueprint.h"
#include "Engine/Level.h"
#include "GameFramework/Volume.h"
#include "Components/SceneComponent.h"
#include "Factories/Factory.h"
#include "JsonObjectConverter.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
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

    /**
     * Vectors, rotators and colors in the short forms "1,2,3", [1,2,3] and "#RRGGBB" as Unreal text "(X=1,Y=2,Z=3)",
     * which is the only form that the engine reads. False if this is no such struct or the value has another form.
     */
    static bool ShortStructText(const FStructProperty* SP, const TSharedPtr<FJsonValue>& Value, FString& OutText)
    {
        const FString Struct = SP->Struct->GetName();
        TArray<const TCHAR*> Names;
        const bool bColor = Struct == TEXT("LinearColor") || Struct == TEXT("Color");
        if (Struct == TEXT("Vector"))        Names = { TEXT("X"), TEXT("Y"), TEXT("Z") };
        else if (Struct == TEXT("Vector2D")) Names = { TEXT("X"), TEXT("Y") };
        else if (Struct == TEXT("Rotator"))  Names = { TEXT("Pitch"), TEXT("Yaw"), TEXT("Roll") };
        else if (bColor)                     Names = { TEXT("R"), TEXT("G"), TEXT("B"), TEXT("A") };
        else return false;

        TArray<FString> Parts;
        const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
        FString Str;
        if (Value->TryGetArray(Arr) && Arr)
        {
            for (const TSharedPtr<FJsonValue>& V : *Arr)
            {
                FString Part;
                if (!V.IsValid() || !V->TryGetString(Part)) return false;
                Parts.Add(Part);
            }
        }
        else if (Value->Type == EJson::String && Value->TryGetString(Str))
        {
            Str.TrimStartAndEndInline();
            if (bColor && Str.StartsWith(TEXT("#")))
            {
                const FLinearColor Linear = MCPTypeParser::ParseColor(Str);
                OutText = Struct == TEXT("Color") ? FColor::FromHex(Str).ToString() : Linear.ToString();
                return true;
            }
            if (Str.StartsWith(TEXT("("))) return false;
            Str.ParseIntoArray(Parts, TEXT(","), false);
        }
        if (Parts.Num() != Names.Num() && !(bColor && Parts.Num() == 3)) return false;

        TArray<FString> Fields;
        for (int32 i = 0; i < Parts.Num(); ++i)
        {
            double Num = 0;
            if (!MCPTypeParser::ReadNumber(Parts[i], Num)) return false;
            Fields.Add(FString(Names[i]) + TEXT("=") + Parts[i].TrimStartAndEnd());
        }
        if (bColor && Parts.Num() == 3) Fields.Add(Struct == TEXT("Color") ? TEXT("A=255") : TEXT("A=1"));
        OutText = TEXT("(") + FString::Join(Fields, TEXT(",")) + TEXT(")");
        return true;
    }

    /**
     * Is a reference empty although an object was named? The engine clears it when there is no such object and calls that read.
     * Soft references keep the path they were given.
     */
    static bool NamesNoObject(const FProperty* Prop, const void* ValuePtr, const TSharedPtr<FJsonValue>& Value)
    {
        if (!Value.IsValid()) return false;
        const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
        if (const FArrayProperty* List = CastField<FArrayProperty>(Prop))
        {
            if (!Value->TryGetArray(Items) || !Items) return false;
            FScriptArrayHelper Helper(List, ValuePtr);
            for (int32 i = 0; i < Items->Num() && i < Helper.Num(); ++i)
                if (NamesNoObject(List->Inner, Helper.GetRawPtr(i), (*Items)[i])) return true;
            return false;
        }
        const FObjectPropertyBase* Ref = CastField<FObjectPropertyBase>(Prop);
        if (!Ref || Ref->IsA<FSoftObjectProperty>() || Ref->IsA<FLazyObjectProperty>() || Value->Type != EJson::String) return false;
        const FString Named = Value->AsString().TrimStartAndEnd();
        return !Named.IsEmpty() && !Named.Equals(TEXT("None"), ESearchCase::IgnoreCase) && !Named.Equals(TEXT("null"), ESearchCase::IgnoreCase)
            && !Ref->GetObjectPropertyValue(ValuePtr);
    }

    /** Is it a whole number that fits in the property? */
    static bool FitsInteger(const FNumericProperty* Num, double D)
    {
        if (D != FMath::FloorToDouble(D)) return false;
        const bool bSigned = Num->IsA<FInt8Property>() || Num->IsA<FInt16Property>() || Num->IsA<FIntProperty>() || Num->IsA<FInt64Property>();
        const double End = FMath::Pow(2.0, (double)(8 * Num->GetSize() / Num->ArrayDim - (bSigned ? 1 : 0)));
        return D < End && D >= (bSigned ? -End : 0.0);
    }

    static FString ValueProblem(const FProperty* Prop, const TSharedPtr<FJsonValue>& Value, const FString& Where)
    {
        if (!Prop || !Value.IsValid() || Value->Type == EJson::Null) return FString();
        const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
        const TSharedPtr<FJsonObject>* Object = nullptr;
        const FArrayProperty* List = CastField<FArrayProperty>(Prop);
        const FSetProperty* Set = CastField<FSetProperty>(Prop);
        if (List || Set)
        {
            if (Value->TryGetArray(Items) && Items)
                for (int32 i = 0; i < Items->Num(); ++i)
                {
                    const FString Why = ValueProblem(List ? List->Inner : Set->ElementProp, (*Items)[i], FString::Printf(TEXT("%s[%d]"), *Where, i));
                    if (!Why.IsEmpty()) return Why;
                }
            return FString();   // the converter refuses the rest
        }
        if (const FMapProperty* Map = CastField<FMapProperty>(Prop))
        {
            if (Value->TryGetObject(Object) && Object)
                for (const auto& Pair : (*Object)->Values)
                {
                    const FString Why = ValueProblem(Map->ValueProp, Pair.Value, Where + TEXT(".") + FString(*Pair.Key));
                    if (!Why.IsEmpty()) return Why;
                }
            return FString();
        }
        if (const FStructProperty* SP = CastField<FStructProperty>(Prop))
        {
            // These two take any field
            const FString Name = SP->Struct->GetName();
            if (Name == TEXT("InstancedStruct") || Name == TEXT("JsonObjectWrapper")) return FString();
            if (!Value->TryGetObject(Object) || !Object) return FString();
            const FString Why = JsonProblem(SP->Struct, *Object);
            return Why.IsEmpty() ? Why : Where + TEXT(": ") + Why;
        }

        const FNumericProperty* Num = CastField<FNumericProperty>(Prop);
        const FBoolProperty* Bool = CastField<FBoolProperty>(Prop);
        const FEnumProperty* Enum = CastField<FEnumProperty>(Prop);
        if (!Num && !Bool && !Enum) return FString();
        FString Text;
        const bool bText = Value->Type == EJson::String;
        const auto Wrong = [&](const TCHAR* What)
        {
            if (!Value->TryGetString(Text)) Text = TEXT("the value");
            return FString::Printf(TEXT("%s: '%s' is not %s"), *Where, *Text.Left(200), What);
        };
        if (Value->Type == EJson::Array || Value->Type == EJson::Object) return Wrong(TEXT("a single value"));
        if (Bool)
        {
            double D = 0;
            if (Value->Type == EJson::Number) return Value->TryGetNumber(D) && (D == 0 || D == 1) ? FString() : Wrong(TEXT("true or false"));
            if (!bText) return FString();
            Text = Value->AsString().TrimStartAndEnd();
            return Text.Equals(TEXT("true"), ESearchCase::IgnoreCase) || Text.Equals(TEXT("false"), ESearchCase::IgnoreCase) || Text == TEXT("0") || Text == TEXT("1")
                ? FString() : Wrong(TEXT("true or false"));
        }
        // The name of an enum value: the converter knows them, and says so if not
        if (bText && (Enum || Num->IsEnum())) return FString();
        double D = 0;
        if (Value->Type == EJson::Boolean || !(bText ? MCPTypeParser::ReadNumber(Value->AsString(), D) : Value->TryGetNumber(D))) return Wrong(TEXT("a number"));
        if (Enum)
            return Enum->GetEnum()->IsValidEnumValue((int64)D) && D == FMath::FloorToDouble(D) ? FString() : Wrong(*(TEXT("a value of ") + Enum->GetEnum()->GetName()));
        if (Num->IsInteger() && !FitsInteger(Num, D)) return Wrong(*FString::Printf(TEXT("a whole number that fits in %s"), *Num->GetCPPType()));
        return FString();
    }

    FString JsonProblem(const UStruct* Struct, const TSharedPtr<FJsonObject>& Values)
    {
        if (!Struct || !Values.IsValid()) return FString();
        for (const auto& Pair : Values->Values)
        {
            const FString Key(*Pair.Key);
            const FProperty* Field = nullptr;
            TArray<FString> Known;
            for (TFieldIterator<FProperty> It(Struct); It && !Field; ++It)
            {
                // The converter compares with this name
                const FString Name = Struct->GetAuthoredNameForField(*It);
                if (Name.Equals(Key, ESearchCase::IgnoreCase) || It->GetName().Equals(Key, ESearchCase::IgnoreCase)) Field = *It;
                Known.Add(Name);
            }
            if (!Field) return FString::Printf(TEXT("%s has no field %s. It has: %s"), *Struct->GetName(), *Key, *FString::Join(Known, TEXT(", ")).Left(2000));
            const FString Why = ValueProblem(Field, Pair.Value, Key);
            if (!Why.IsEmpty()) return Why;
        }
        return FString();
    }

    void RequireFreeAsset(const FString& FolderPath, const FString& Name)
    {
        FString Folder = FolderPath.IsEmpty() ? TEXT("/Game") : FolderPath;
        while (Folder.EndsWith(TEXT("/"))) Folder.LeftChopInline(1);
        const FString PackageName = Folder / Name;
        if (!FPackageName::IsValidLongPackageName(PackageName))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' is not a content path such as /Game/Meshes/Rock. Nothing was done"), *PackageName)));
        if (FPackageName::DoesPackageExist(PackageName) || IsValid(FindObject<UObject>(nullptr, *(PackageName + TEXT(".") + Name))))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s already exists. Pass another name, or replace_existing=true. Nothing was done"), *PackageName)));
    }

    /** Writes the value; may leave a part of it behind when it fails. */
    static bool WriteValue(UObject* Obj, FProperty* Prop, void* ValuePtr, TSharedPtr<FJsonValue> Value, FText& OutReason)
    {
        const bool bIsTextLike = Prop->IsA<FStrProperty>() || Prop->IsA<FNameProperty>() || Prop->IsA<FTextProperty>();
        const bool bScalar = Prop->IsA<FNumericProperty>() || Prop->IsA<FBoolProperty>() || Prop->IsA<FEnumProperty>();
        const FStructProperty* SP = CastField<FStructProperty>(Prop);
        FString Str;

        // Many clients hand on arrays and objects as text
        if (!bIsTextLike && Value->Type == EJson::String)
        {
            const FString Json = Value->AsString().TrimStartAndEnd();
            if (Json.StartsWith(TEXT("[")) || Json.StartsWith(TEXT("{")))
            {
                TSharedPtr<FJsonValue> Parsed;
                TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
                if (FJsonSerializer::Deserialize(Reader, Parsed) && Parsed.IsValid()) Value = Parsed;
            }
        }
        if (Value->Type == EJson::Null)
        {
            if (!Prop->IsA<FObjectPropertyBase>()) return false;
            Value = MakeShared<FJsonValueString>(TEXT("None"));
        }
        // The converter turns these into 0, false or an empty text
        if ((bIsTextLike && !Prop->IsA<FTextProperty>()) || bScalar)
            if (Value->Type == EJson::Array || Value->Type == EJson::Object) return false;

        if (bIsTextLike && Value->Type != EJson::String && Value->TryGetString(Str))
            Value = MakeShared<FJsonValueString>(Str);

        if (SP && ShortStructText(SP, Value, Str))
            return Prop->ImportText_Direct(*Str, ValuePtr, Obj, PPF_None) != nullptr;

        if (bIsTextLike || !Value->TryGetString(Str) || Value->Type != EJson::String)
        {
            const FString Why = ValueProblem(Prop, Value, Prop->GetName());
            if (!Why.IsEmpty()) { OutReason = FText::FromString(Why); return false; }
            return FJsonObjectConverter::JsonValueToUProperty(Value, Prop, ValuePtr, 0, 0, false, &OutReason);
        }

        Str.TrimStartAndEndInline();
        if (bScalar)
        {
            FNumericProperty* Num = CastField<FNumericProperty>(Prop);
            if (Num && Num->IsFloatingPoint())
            {
                double D = 0;
                if (!MCPTypeParser::ReadNumber(Str, D)) return false;
                Num->SetFloatingPointPropertyValue(ValuePtr, D);
                return true;
            }
            // The engine takes an unknown word for the enum value None, and writes 0
            if (Num && !Num->IsEnum() && !Str.IsEmpty() && FChar::IsAlpha(Str[0])) return false;
            // "3.5" for a whole number and "10 cm" are read as far as they go
            const TCHAR* End = Str.IsEmpty() ? nullptr : Prop->ImportText_Direct(*Str, ValuePtr, Obj, PPF_None);
            if (!End) return false;
            if (Num && FChar::IsAlpha(Str[0])) return true;   // the name of an enum value
            double D = 0;
            if (Num && MCPTypeParser::ReadNumber(Str, D) && !FitsInteger(Num, D)) return false;
            while (FChar::IsWhitespace(*End)) ++End;
            return *End == 0;
        }
        return Prop->ImportText_Direct(*Str, ValuePtr, Obj, PPF_None) != nullptr;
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

        FProperty* const OuterProp = Prop;
        void* ValuePtr = Prop->ContainerPtrToValuePtr<void>(Obj);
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
        // Read into a copy. A value that cannot be read leaves the old one (a wrong asset path clears the reference), and
        // the object is not touched at all: no unsaved mark, no undo step, no construction script
        void* New = Prop->AllocateAndInitializeValue();
        Prop->CopyCompleteValue(New, ValuePtr);
        FText Reason;
        bool bOk = false;
        try
        {
            bOk = WriteValue(Obj, Prop, New, Value, Reason) && !NamesNoObject(Prop, New, Value);
        }
        catch (const std::exception& E)
        {
            Reason = FText::FromString(UTF8_TO_TCHAR(E.what()));
        }
        if (bOk)
        {
            Obj->Modify();
#if WITH_EDITOR
            Obj->PreEditChange(OuterProp);
#endif
            Prop->CopyCompleteValue(ValuePtr, New);
#if WITH_EDITOR
            FPropertyChangedEvent Event(OuterProp, EPropertyChangeType::ValueSet);
            Obj->PostEditChangeProperty(Event);
#endif
        }
        else
        {
            FString Given;
            if (!Value->TryGetString(Given)) Given = TEXT("the value");
            FString Hint;
            if (const FObjectPropertyBase* OP = CastField<FObjectPropertyBase>(Prop))
                Hint = FString::Printf(TEXT(" (no such %s)"), OP->PropertyClass ? *OP->PropertyClass->GetName() : TEXT("object"));
            OutError = FString::Printf(TEXT("%s: could not read '%s' as %s%s%s. The old value was kept"), *Name, *Given.Left(200), *Prop->GetCPPType(), *Hint,
                Reason.IsEmpty() ? TEXT("") : *(TEXT(": ") + Reason.ToString()));
        }
        Prop->DestroyAndFreeValue(New);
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

    bool SetDefaultFromJson(UObject* Template, const FString& Name, const TSharedPtr<FJsonValue>& Value, FString& OutError,
        int32& OutUpdated, int32& OutOwnValue)
    {
        OutUpdated = OutOwnValue = 0;
        FProperty* Prop = Template ? FindPropertyLoose(Template->GetClass(), Name) : nullptr;
        TArray<TWeakObjectPtr<UObject>> Followers;
        const auto IsPlaced = [](const UObject* O) { return !O->IsTemplate() && O->GetTypedOuter<ULevel>() != nullptr; };
        if (Prop)
        {
            TArray<UObject*> Instances;
            Template->GetArchetypeInstances(Instances);
            for (UObject* O : Instances)
            {
                bool bSame = true;
                for (int32 i = 0; i < Prop->ArrayDim && bSame; ++i) bSame = Prop->Identical_InContainer(O, Template, i);
                if (bSame) Followers.Add(O);
                else if (IsPlaced(O)) ++OutOwnValue;
            }
        }
        if (!SetPropertyFromJson(Template, Name, Value, OutError)) return false;

        // A copy would share the sub-objects of the template
        if (Prop->HasAnyPropertyFlags(CPF_InstancedReference | CPF_ContainsInstancedReference)) return true;
        for (const TWeakObjectPtr<UObject>& Weak : Followers)
        {
            UObject* O = Weak.Get();
            if (!O) continue; // rebuilt from the template in the meantime
            const bool bPlaced = IsPlaced(O);
            O->Modify();
#if WITH_EDITOR
            O->PreEditChange(Prop);
#endif
            Prop->CopyCompleteValue_InContainer(O, Template);
#if WITH_EDITOR
            FPropertyChangedEvent Event(Prop, EPropertyChangeType::ValueSet);
            O->PostEditChangeProperty(Event);
#endif
            if (bPlaced) ++OutUpdated;
        }
        return true;
    }

    void FinishSpawn(AActor* Actor, const FTransform& Transform, const FVector& HalfExtent)
    {
        if (!Actor->GetRootComponent() && Actor->GetClass() == AActor::StaticClass())
        {
            USceneComponent* Root = NewObject<USceneComponent>(Actor, USceneComponent::GetDefaultSceneRootVariableName(), RF_Transactional);
            Root->Mobility = EComponentMobility::Movable;
            Root->bVisualizeComponent = true;
            Root->SetWorldTransform(Transform);
            Actor->SetRootComponent(Root);
            Actor->AddInstanceComponent(Root);
            Root->RegisterComponent();
        }
        if (AVolume* Volume = Cast<AVolume>(Actor)) BuildBox(Volume, HalfExtent);
    }

    void RequirePlace(const AActor* Actor)
    {
        if (!Actor->GetRootComponent())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("'%s' (%s) has no root component, so it has no position. Give it one with add_component (SceneComponent)"),
                *Actor->GetActorLabel(), *Actor->GetClass()->GetName())));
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
