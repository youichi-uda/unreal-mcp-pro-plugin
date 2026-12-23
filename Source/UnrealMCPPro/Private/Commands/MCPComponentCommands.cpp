#include "Commands/MCPComponentCommands.h"
#include "Editor.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Components/ActorComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "ScopedTransaction.h"
#include "Kismet2/ComponentEditorUtils.h"
#include "UObject/PropertyIterator.h"
#include "UObject/UnrealType.h"
#include "MCPPropertyUtils.h"

void FMCPComponentCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // list_components
    // -------------------------------------------------------------------------
    Router->Register(TEXT("list_components"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")), World);
        const FString ClassFilter = GetStr(Params, TEXT("class_filter"), TEXT(""));

        TArray<UActorComponent*> Components;
        Actor->GetComponents(Components);

        TArray<TSharedPtr<FJsonValue>> CompArr;
        for (UActorComponent* Comp : Components)
        {
            if (!Comp) continue;
            if (!ClassFilter.IsEmpty() && !Comp->GetClass()->GetName().Contains(ClassFilter)) continue;

            TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
            C->SetStringField(TEXT("name"),  Comp->GetName());
            C->SetStringField(TEXT("class"), Comp->GetClass()->GetName());
            C->SetBoolField  (TEXT("is_scene_component"), Comp->IsA<USceneComponent>());
            C->SetBoolField  (TEXT("active"),             Comp->IsActive());

            if (USceneComponent* SC = Cast<USceneComponent>(Comp))
            {
                const FVector Loc = SC->GetRelativeLocation();
                TSharedPtr<FJsonObject> RL = MakeShared<FJsonObject>();
                RL->SetNumberField(TEXT("x"), Loc.X);
                RL->SetNumberField(TEXT("y"), Loc.Y);
                RL->SetNumberField(TEXT("z"), Loc.Z);
                C->SetObjectField(TEXT("relative_location"), RL);
            }
            CompArr.Add(MakeShared<FJsonValueObject>(C));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("components"), CompArr);
        Data->SetNumberField(TEXT("count"),      (double)CompArr.Num());
        return SuccessWithData(MarkWorld(Data, World));
    }));

    // -------------------------------------------------------------------------
    // add_component
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_component"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const FString ClassName  = GetStr(Params, TEXT("component_class"), TEXT(""));
        const FString CompName   = GetStr(Params, TEXT("component_name"),  TEXT(""));
        if (ClassName.IsEmpty()) throw std::runtime_error("component_class is required");

        // Resolve class
        UClass* CompClass = nullptr;
        for (TObjectIterator<UClass> It; It; ++It)
        {
            if ((It->GetName() == ClassName || It->GetPathName() == ClassName)
                && It->IsChildOf(UActorComponent::StaticClass()))
            {
                CompClass = *It;
                break;
            }
        }
        if (!CompClass) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Component class not found: %s"), *ClassName)));

        if (CompClass->HasAnyClassFlags(CLASS_Abstract))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s is abstract and cannot be added; use one of its child classes"), *CompClass->GetName())));
        const FName FinalName = MCPPropertyUtils::FreeObjectName(Actor, CompClass, CompName);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddComponent", "MCP Add Component"));
        Actor->Modify();

        UActorComponent* NewComp = NewObject<UActorComponent>(Actor, CompClass, FinalName, RF_Transactional);
        if (!NewComp) throw std::runtime_error("NewObject returned null for component");

        // The first scene component of an actor without a place becomes its root
        USceneComponent* const OldRoot = Actor->GetRootComponent();
        if (USceneComponent* SC = OldRoot ? nullptr : Cast<USceneComponent>(NewComp)) Actor->SetRootComponent(SC);

        Actor->AddInstanceComponent(NewComp);
        NewComp->OnComponentCreated();
        NewComp->RegisterComponent();

        USceneComponent* SC = Cast<USceneComponent>(NewComp);
        if (SC && OldRoot)
        {
            SC->AttachToComponent(OldRoot, FAttachmentTransformRules::KeepRelativeTransform);
        }

        Actor->RerunConstructionScripts();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("component_name"),  NewComp->GetName());
        Data->SetStringField(TEXT("component_class"), NewComp->GetClass()->GetName());
        if (!CompName.IsEmpty() && NewComp->GetFName() != FName(*CompName))
            Data->SetStringField(TEXT("note"), FString::Printf(TEXT("'%s' was just removed and its name is not free yet"), *CompName));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // remove_component
    // -------------------------------------------------------------------------
    Router->Register(TEXT("remove_component"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const FString CompName = GetStr(Params, TEXT("component_name"), TEXT(""));
        if (CompName.IsEmpty()) throw std::runtime_error("component_name is required");

        TArray<UActorComponent*> Components;
        Actor->GetComponents(Components);

        UActorComponent* Target = nullptr;
        for (UActorComponent* C : Components)
        {
            if (C && C->GetName() == CompName) { Target = C; break; }
        }
        if (!Target) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Component not found: %s"), *CompName)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "RemoveComponent", "MCP Remove Component"));
        Actor->Modify();
        Target->DestroyComponent();

        return Success();
    }));

    // -------------------------------------------------------------------------
    // get_component_properties
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_component_properties"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetReadWorld(Params);
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")), World);
        const FString CompName = GetStr(Params, TEXT("component_name"), TEXT(""));
        if (CompName.IsEmpty()) throw std::runtime_error("component_name is required");

        const FString PropertyFilter = GetStr(Params, TEXT("property"), TEXT(""));

        TArray<UActorComponent*> Components;
        Actor->GetComponents(Components);

        UActorComponent* Target = nullptr;
        for (UActorComponent* C : Components)
        {
            if (C && C->GetName() == CompName) { Target = C; break; }
        }
        if (!Target) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Component not found: %s"), *CompName)));

        TArray<TSharedPtr<FJsonValue>> PropArr;
        for (TFieldIterator<FProperty> PropIt(Target->GetClass()); PropIt; ++PropIt)
        {
            FProperty* Prop = *PropIt;
            if (!Prop->HasAnyPropertyFlags(CPF_Edit)) continue;
            if (!PropertyFilter.IsEmpty() && !Prop->GetName().Equals(PropertyFilter, ESearchCase::IgnoreCase))
                continue;

            TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
            P->SetStringField(TEXT("name"),     Prop->GetName());
            P->SetStringField(TEXT("type"),     Prop->GetCPPType());

            // Export value to string
            FString ValStr;
            const void* ValAddr = Prop->ContainerPtrToValuePtr<void>(Target);
            Prop->ExportTextItem_Direct(ValStr, ValAddr, nullptr, Target, PPF_None);
            P->SetStringField(TEXT("value"), ValStr);

            PropArr.Add(MakeShared<FJsonValueObject>(P));
        }

        if (!PropertyFilter.IsEmpty() && PropArr.Num() == 0)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Property not found on component: %s"), *PropertyFilter)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField(TEXT("properties"), PropArr);
        return SuccessWithData(MarkWorld(Data, World));
    }));

    // -------------------------------------------------------------------------
    // set_component_property
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_component_property"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor = RequireActor(GetStr(Params, TEXT("label")));
        const FString CompName  = GetStr(Params, TEXT("component_name"),  TEXT(""));
        const FString PropName  = GetStr(Params, TEXT("property_name"),   TEXT(""));
        const TSharedPtr<FJsonValue> PropValue = Params->TryGetField(TEXT("property_value"));

        if (CompName.IsEmpty())  throw std::runtime_error("component_name is required");
        if (PropName.IsEmpty())  throw std::runtime_error("property_name is required");

        TArray<UActorComponent*> Components;
        Actor->GetComponents(Components);

        UActorComponent* Target = nullptr;
        for (UActorComponent* C : Components)
        {
            if (C && C->GetName() == CompName) { Target = C; break; }
        }
        if (!Target) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Component not found: %s"), *CompName)));

        FProperty* Prop = MCPPropertyUtils::FindPropertyLoose(Target->GetClass(), PropName);
        if (!Prop) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Property not found: %s"), *PropName)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetComponentProperty", "MCP Set Component Property"));
        FString Error;
        if (!MCPPropertyUtils::SetPropertyFromJson(Target, PropName, PropValue, Error))
            throw std::runtime_error(TCHAR_TO_UTF8(*Error));
        Actor->MarkPackageDirty();

        // The change can rebuild the components of a Blueprint actor: read from the one that is there now
        Target = nullptr;
        Actor->GetComponents(Components);
        for (UActorComponent* C : Components)
            if (C && C->GetName() == CompName) { Target = C; break; }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("property"), Prop->GetName());
        if (Target)
        {
            Target->MarkRenderStateDirty();
            Data->SetStringField(TEXT("value"), MCPPropertyUtils::ExportValue(Target, Prop));
        }
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_component_classes
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_component_classes"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString BaseFilter = GetStr(Params, TEXT("base_class_filter"), TEXT(""));

        TArray<TSharedPtr<FJsonValue>> ClassArr;
        for (TObjectIterator<UClass> It; It; ++It)
        {
            UClass* C = *It;
            if (!C->IsChildOf(UActorComponent::StaticClass())) continue;
            if (C->HasAnyClassFlags(CLASS_Abstract))           continue;
            if (!BaseFilter.IsEmpty() && !C->GetName().Contains(BaseFilter)) continue;

            TSharedPtr<FJsonObject> Obj = MakeShared<FJsonObject>();
            Obj->SetStringField(TEXT("name"),      C->GetName());
            Obj->SetStringField(TEXT("path"),      C->GetPathName());
            Obj->SetStringField(TEXT("parent"),    C->GetSuperClass() ? C->GetSuperClass()->GetName() : TEXT(""));
            ClassArr.Add(MakeShared<FJsonValueObject>(Obj));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("classes"), ClassArr);
        Data->SetNumberField(TEXT("count"),   (double)ClassArr.Num());
        return SuccessWithData(Data);
    }));
}
