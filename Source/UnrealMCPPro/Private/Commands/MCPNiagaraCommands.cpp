#include "Commands/MCPNiagaraCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "NiagaraSystem.h"
#include "NiagaraComponent.h"
#include "NiagaraEmitter.h"
#include "NiagaraScript.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "NiagaraEditorUtilities.h"
#include "NiagaraSystemFactoryNew.h"
#include "NiagaraEmitterFactoryNew.h"
#include "NiagaraEmitterHandle.h"
#include "MCPPropertyUtils.h"
#include "Misc/Paths.h"

namespace MCPNiagaraHelpers
{
    /** Emitter by asset path, or by engine template name (e.g. "Fountain") under /Niagara. */
    static UNiagaraEmitter* ResolveEmitter(const FString& PathOrName)
    {
        if (PathOrName.IsEmpty()) throw std::runtime_error("emitter is required");
        UNiagaraEmitter* E = nullptr;
        if (PathOrName.StartsWith(TEXT("/")))
            E = LoadObject<UNiagaraEmitter>(nullptr, *PathOrName);
        if (!E)
            E = Cast<UNiagaraEmitter>(MCPPropertyUtils::FindAssetByName(UNiagaraEmitter::StaticClass(), FPaths::GetBaseFilename(PathOrName), TEXT("/Niagara/")));
        if (!E)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Niagara emitter not found: %s (use an asset path or a template name such as Fountain, SimpleSpriteBurst, DirectionalBurst)"), *PathOrName)));
        return E;
    }

    static UNiagaraSystem* ResolveSystem(const FString& PathOrName)
    {
        UNiagaraSystem* S = nullptr;
        if (PathOrName.StartsWith(TEXT("/")))
            S = LoadObject<UNiagaraSystem>(nullptr, *PathOrName);
        if (!S)
            S = Cast<UNiagaraSystem>(MCPPropertyUtils::FindAssetByName(UNiagaraSystem::StaticClass(), FPaths::GetBaseFilename(PathOrName), TEXT("/Niagara/")));
        if (!S) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Niagara system not found: %s"), *PathOrName)));
        return S;
    }

    static TSharedPtr<FJsonObject> DescribeSystem(UNiagaraSystem* System)
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"), System->GetPathName());
        TArray<TSharedPtr<FJsonValue>> Emitters;
        for (const FNiagaraEmitterHandle& H : System->GetEmitterHandles())
            Emitters.Add(MakeShared<FJsonValueString>(H.GetName().ToString()));
        Data->SetArrayField(TEXT("emitters"), Emitters);
        Data->SetNumberField(TEXT("emitter_count"), (double)Emitters.Num());
        return Data;
    }
}

void FMCPNiagaraCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_niagara_system
    Router->Register(TEXT("create_niagara_system"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPNiagaraHelpers;
        ThrowIfPIE();
        const FString Name     = GetStr(Params, TEXT("name"));
        const FString Path     = GetStr(Params, TEXT("path"), TEXT("/Game/FX"));
        const FString Template = GetStr(Params, TEXT("template"));
        const TArray<FString> EmitterNames = GetStrArray(Params, TEXT("emitters"));
        if (Name.IsEmpty()) throw std::runtime_error("name is required");
        if (!Template.IsEmpty() && EmitterNames.Num() > 0)
            throw std::runtime_error("pass either template or emitters, not both (add emitters afterwards with add_niagara_emitter)");

        UFactory* Factory = MCPPropertyUtils::FindNewAssetFactory(UNiagaraSystem::StaticClass());
        if (!Factory || Factory->GetClass()->GetName() != TEXT("NiagaraSystemFactoryNew"))
            throw std::runtime_error("NiagaraSystemFactoryNew not available (is the Niagara plugin enabled?)");
        UNiagaraSystemFactoryNew* SysFactory = static_cast<UNiagaraSystemFactoryNew*>(Factory);
        SysFactory->SystemToCopy = nullptr;
        SysFactory->EmittersToAddToNewSystem.Reset();

        if (!Template.IsEmpty())
            SysFactory->SystemToCopy = ResolveSystem(Template);
        for (const FString& E : EmitterNames)
        {
            UNiagaraEmitter* Emitter = ResolveEmitter(E);
            SysFactory->EmittersToAddToNewSystem.Add(FVersionedNiagaraEmitter(Emitter, Emitter->GetExposedVersion().VersionGuid));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateNiagaraSystem", "MCP Create Niagara System"));
        UObject* NewAsset = nullptr;
        try
        {
            NewAsset = MCPPropertyUtils::CreateAsset(UNiagaraSystem::StaticClass(), Name, Path, Factory);
        }
        catch (...)
        {
            SysFactory->SystemToCopy = nullptr;
            SysFactory->EmittersToAddToNewSystem.Reset();
            throw;
        }
        SysFactory->SystemToCopy = nullptr;
        SysFactory->EmittersToAddToNewSystem.Reset();

        UNiagaraSystem* System = Cast<UNiagaraSystem>(NewAsset);
        if (!System) throw std::runtime_error("Created asset is not a Niagara system");
        TSharedPtr<FJsonObject> Data = DescribeSystem(System);
        if (!Template.IsEmpty()) Data->SetStringField(TEXT("copied_from"), Template);
        return SuccessWithData(Data);
    }));

    // create_niagara_emitter
    Router->Register(TEXT("create_niagara_emitter"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPNiagaraHelpers;
        ThrowIfPIE();
        const FString Name     = GetStr(Params, TEXT("name"));
        const FString Path     = GetStr(Params, TEXT("path"), TEXT("/Game/FX"));
        const FString Template = GetStr(Params, TEXT("template"));
        if (Name.IsEmpty()) throw std::runtime_error("name is required");

        UNiagaraEmitterFactoryNew* Factory = Cast<UNiagaraEmitterFactoryNew>(
            MCPPropertyUtils::FindNewAssetFactory(UNiagaraEmitter::StaticClass()));
        if (!Factory) throw std::runtime_error("NiagaraEmitterFactoryNew not available (is the Niagara plugin enabled?)");
        Factory->EmitterToCopy = Template.IsEmpty() ? nullptr : ResolveEmitter(Template);
        Factory->bUseInheritance = false;

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateNiagaraEmitter", "MCP Create Niagara Emitter"));
        UObject* NewAsset = nullptr;
        try
        {
            NewAsset = MCPPropertyUtils::CreateAsset(UNiagaraEmitter::StaticClass(), Name, Path, Factory);
        }
        catch (...)
        {
            Factory->EmitterToCopy = nullptr;
            throw;
        }
        Factory->EmitterToCopy = nullptr;

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        if (!Template.IsEmpty()) Data->SetStringField(TEXT("copied_from"), Template);
        return SuccessWithData(Data);
    }));

    // add_niagara_emitter
    Router->Register(TEXT("add_niagara_emitter"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPNiagaraHelpers;
        ThrowIfPIE();
        const FString SystemPath = GetStr(Params, TEXT("system"));
        if (SystemPath.IsEmpty()) throw std::runtime_error("system is required");
        UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *SystemPath);
        if (!System) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Niagara system not found: %s"), *SystemPath)));
        UNiagaraEmitter* Emitter = ResolveEmitter(GetStr(Params, TEXT("emitter")));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddNiagaraEmitter", "MCP Add Niagara Emitter"));
        const FGuid HandleId = FNiagaraEditorUtilities::AddEmitterToSystem(*System, *Emitter, Emitter->GetExposedVersion().VersionGuid);
        if (!HandleId.IsValid()) throw std::runtime_error("AddEmitterToSystem failed");
        System->RequestCompile(false);
        System->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = DescribeSystem(System);
        Data->SetStringField(TEXT("added_emitter"), Emitter->GetPathName());
        Data->SetStringField(TEXT("handle_id"), HandleId.ToString());
        for (const FNiagaraEmitterHandle& H : System->GetEmitterHandles())
            if (H.GetId() == HandleId) Data->SetStringField(TEXT("handle_name"), H.GetName().ToString());
        return SuccessWithData(Data);
    }));

    // set_niagara_parameter
    Router->Register(TEXT("set_niagara_parameter"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString ActorLabel  = GetStr(Params, TEXT("label"), TEXT(""));
        const FString ParamName   = GetStr(Params, TEXT("parameter_name"), TEXT(""));

        if (ActorLabel.IsEmpty())  throw std::runtime_error("label is required");
        if (ParamName.IsEmpty())   throw std::runtime_error("parameter_name is required");

        AActor* Actor = RequireActor(ActorLabel);

        UNiagaraComponent* NC = Actor->FindComponentByClass<UNiagaraComponent>();
        if (!NC) throw std::runtime_error("Actor has no NiagaraComponent");

        // The component takes any name and type without a word, and one that the system does not have changes nothing
        UNiagaraSystem* System = NC->GetAsset();
        if (!System) throw std::runtime_error("The NiagaraComponent has no system");
        FString Wanted = ParamName;
        Wanted.RemoveFromStart(TEXT("User."));
        TArray<FNiagaraVariable> Vars;
        System->GetExposedParameters().GetUserParameters(Vars);
        const FNiagaraVariable* Var = nullptr;
        TArray<FString> Known;
        for (const FNiagaraVariable& V : Vars)
        {
            FString Name = V.GetName().ToString();
            Name.RemoveFromStart(TEXT("User."));
            Known.Add(FString::Printf(TEXT("%s (%s)"), *Name, *V.GetType().GetName()));
            if (Name.Equals(Wanted, ESearchCase::IgnoreCase)) { Var = &V; Wanted = Name; }
        }
        if (!Var)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s has no user parameter '%s'. It has: %s. Nothing was changed"),
                *System->GetName(), *ParamName, Known.Num() ? *FString::Join(Known, TEXT(", ")).Left(2000) : TEXT("none"))));

        const FNiagaraTypeDefinition Type = Var->GetType();
        const bool bValue = HasParam(Params, TEXT("value"));
        const bool bR = HasParam(Params, TEXT("r")), bG = HasParam(Params, TEXT("g")), bB = HasParam(Params, TEXT("b")), bA = HasParam(Params, TEXT("a"));
        const float R = GetFloat(Params, TEXT("r")), G = GetFloat(Params, TEXT("g")), B = GetFloat(Params, TEXT("b"));
        const bool bNumber = Type == FNiagaraTypeDefinition::GetFloatDef() || Type == FNiagaraTypeDefinition::GetIntDef() || Type == FNiagaraTypeDefinition::GetBoolDef();
        const bool bVec2   = Type == FNiagaraTypeDefinition::GetVec2Def();
        const bool bVec3   = Type == FNiagaraTypeDefinition::GetVec3Def() || Type == FNiagaraTypeDefinition::GetPositionDef();
        const bool bVec4   = Type == FNiagaraTypeDefinition::GetVec4Def();
        const bool bColor  = Type == FNiagaraTypeDefinition::GetColorDef();
        FString Needs;
        if (bNumber)     { if (!bValue || bR || bG || bB || bA)  Needs = TEXT("value"); }
        else if (bVec2)  { if (bValue || !bR || !bG || bB || bA) Needs = TEXT("r and g (x and y)"); }
        else if (bVec3)  { if (bValue || !bR || !bG || !bB || bA) Needs = TEXT("r, g and b (x, y and z)"); }
        else if (bVec4)  { if (bValue || !bR || !bG || !bB || !bA) Needs = TEXT("r, g, b and a (x, y, z and w)"); }
        else if (bColor) { if (bValue || !bR || !bG || !bB)      Needs = TEXT("r, g and b, and a if it is not 1"); }
        else throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' is of the type %s, which this tool cannot set"), *Wanted, *Type.GetName())));
        if (!Needs.IsEmpty())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' is of the type %s and needs %s. Nothing was changed"), *Wanted, *Type.GetName(), *Needs)));

        // As it was sent: a float has no room for whole numbers above 16,777,216
        double Exact = 0;
        if (bNumber && !Params->TryGetNumberField(TEXT("value"), Exact)) throw std::runtime_error("value is not a number. Nothing was changed");
        if (Type == FNiagaraTypeDefinition::GetIntDef() && (Exact != FMath::FloorToDouble(Exact) || Exact < MIN_int32 || Exact > MAX_int32))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' is a whole number (int32), and %s is not. Nothing was changed"), *Wanted, *FString::SanitizeFloat(Exact))));
        if (Type == FNiagaraTypeDefinition::GetBoolDef() && Exact != 0 && Exact != 1)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' is a bool: value is 0 or 1. Nothing was changed"), *Wanted)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetNiagaraParam", "MCP Set Niagara Parameter"));
        NC->Modify();
        const FName Name(*Wanted);
        const float Value = GetFloat(Params, TEXT("value")), A = GetFloat(Params, TEXT("a"), 1.f);
        FString Now;
        if      (Type == FNiagaraTypeDefinition::GetFloatDef()) { NC->SetVariableFloat(Name, Value); Now = FString::SanitizeFloat(Value); }
        else if (Type == FNiagaraTypeDefinition::GetIntDef())   { NC->SetVariableInt(Name, (int32)Exact); Now = FString::FromInt((int32)Exact); }
        else if (Type == FNiagaraTypeDefinition::GetBoolDef())  { NC->SetVariableBool(Name, Exact != 0); Now = Exact != 0 ? TEXT("true") : TEXT("false"); }
        else if (bVec2)  { NC->SetVariableVec2(Name, FVector2D(R, G)); Now = FVector2D(R, G).ToString(); }
        else if (bVec4)  { NC->SetVariableVec4(Name, FVector4(R, G, B, A)); Now = FVector4(R, G, B, A).ToString(); }
        else if (bColor) { NC->SetVariableLinearColor(Name, FLinearColor(R, G, B, A)); Now = FLinearColor(R, G, B, A).ToString(); }
        else if (Type == FNiagaraTypeDefinition::GetPositionDef()) { NC->SetVariablePosition(Name, FVector(R, G, B)); Now = FVector(R, G, B).ToString(); }
        else             { NC->SetVariableVec3(Name, FVector(R, G, B)); Now = FVector(R, G, B).ToString(); }
        Actor->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("parameter"), Wanted);
        Data->SetStringField(TEXT("type"),      Type.GetName());
        Data->SetStringField(TEXT("value"),     Now);
        return SuccessWithData(Data);
    }));

    // activate_niagara
    Router->Register(TEXT("activate_niagara"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString ActorLabel = GetStr(Params, TEXT("label"), TEXT(""));
        const bool    bActivate  = GetBool(Params, TEXT("activate"), true);

        if (ActorLabel.IsEmpty()) throw std::runtime_error("label is required");

        AActor* Actor = RequireActor(ActorLabel);

        UNiagaraComponent* NC = Actor->FindComponentByClass<UNiagaraComponent>();
        if (!NC) throw std::runtime_error("Actor has no NiagaraComponent");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "ActivateNiagara", "MCP Activate Niagara"));
        NC->Modify();

        if (bActivate)
        {
            NC->Activate(/*bReset=*/true);
        }
        else
        {
            NC->Deactivate();
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), ActorLabel);
        Data->SetBoolField  (TEXT("activated"),   bActivate);
        return SuccessWithData(Data);
    }));

    // get_niagara_info
    Router->Register(TEXT("get_niagara_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString AssetPath  = GetStr(Params, TEXT("asset_path"), TEXT(""));
        const FString ActorLabel = GetStr(Params, TEXT("label"), TEXT(""));

        UWorld* World = GetReadWorld(Params);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        // Mode 1: query a Niagara system asset
        if (!AssetPath.IsEmpty())
        {
            UNiagaraSystem* System = LoadObject<UNiagaraSystem>(nullptr, *AssetPath);
            if (!System)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Niagara system not found: %s"), *AssetPath)));

            Data->SetStringField(TEXT("asset_path"), AssetPath);
            Data->SetStringField(TEXT("asset_name"), System->GetName());

            // Emitter count
            int32 EmitterCount = 0;
            for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
            {
                if (Handle.GetIsEnabled()) ++EmitterCount;
            }
            Data->SetNumberField(TEXT("enabled_emitter_count"), (double)EmitterCount);
            Data->SetNumberField(TEXT("total_emitter_count"),   (double)System->GetEmitterHandles().Num());
        }
        // Mode 2: query a Niagara component on an actor
        else if (!ActorLabel.IsEmpty())
        {
            AActor* Actor = RequireActor(ActorLabel, World);
            UNiagaraComponent* NC = Actor->FindComponentByClass<UNiagaraComponent>();
            if (!NC) throw std::runtime_error("Actor has no NiagaraComponent");

            Data->SetStringField(TEXT("actor_label"),    ActorLabel);
            Data->SetStringField(TEXT("component_name"), NC->GetName());
            Data->SetBoolField  (TEXT("is_active"),      NC->IsActive());
            Data->SetBoolField  (TEXT("auto_activate"),  NC->bAutoActivate);

            if (UNiagaraSystem* Sys = NC->GetAsset())
            {
                Data->SetStringField(TEXT("system_asset"), Sys->GetPathName());
                Data->SetStringField(TEXT("system_name"),  Sys->GetName());
            }
        }
        else
        {
            // List all Niagara components in the level
            TArray<TSharedPtr<FJsonValue>> NcArr;
            for (TActorIterator<AActor> It(World); It; ++It)
            {
                AActor* Actor = *It;
                UNiagaraComponent* NC = Actor->FindComponentByClass<UNiagaraComponent>();
                if (!NC) continue;

                TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
                Entry->SetStringField(TEXT("actor_label"), Actor->GetActorLabel());
                Entry->SetStringField(TEXT("component"),   NC->GetName());
                Entry->SetBoolField  (TEXT("is_active"),   NC->IsActive());
                if (UNiagaraSystem* Sys = NC->GetAsset())
                    Entry->SetStringField(TEXT("system"), Sys->GetPathName());
                NcArr.Add(MakeShared<FJsonValueObject>(Entry));
            }
            Data->SetArrayField (TEXT("niagara_components"), NcArr);
            Data->SetNumberField(TEXT("count"),              (double)NcArr.Num());
        }

        return SuccessWithData(MarkWorld(Data, World));
    }));
}
