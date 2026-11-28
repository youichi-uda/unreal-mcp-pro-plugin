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
        const float   FloatVal    = GetFloat(Params, TEXT("value"), 0.f);

        if (ActorLabel.IsEmpty())  throw std::runtime_error("label is required");
        if (ParamName.IsEmpty())   throw std::runtime_error("parameter_name is required");

        AActor* Actor = RequireActor(ActorLabel);

        UNiagaraComponent* NC = Actor->FindComponentByClass<UNiagaraComponent>();
        if (!NC) throw std::runtime_error("Actor has no NiagaraComponent");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetNiagaraParam", "MCP Set Niagara Parameter"));
        NC->Modify();

        // Try as float first; also support vector if r/g/b supplied
        if (HasParam(Params, TEXT("r")) || HasParam(Params, TEXT("g")) || HasParam(Params, TEXT("b")))
        {
            FVector Vec(
                GetFloat(Params, TEXT("r"), 0.f),
                GetFloat(Params, TEXT("g"), 0.f),
                GetFloat(Params, TEXT("b"), 0.f));
            NC->SetVariableVec3(FName(*ParamName), Vec);
        }
        else
        {
            NC->SetVariableFloat(FName(*ParamName), FloatVal);
        }

        return Success(FString::Printf(TEXT("Parameter '%s' set on Niagara component of '%s'"), *ParamName, *ActorLabel));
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
            AActor* Actor = RequireActor(ActorLabel);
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
            UWorld* World = GetEditorWorld();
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

        return SuccessWithData(Data);
    }));
}
