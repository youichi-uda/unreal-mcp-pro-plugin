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

void FMCPNiagaraCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_niagara_system
    Router->Register(TEXT("create_niagara_system"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("create_niagara_system: Creating a Niagara system requires UNiagaraSystemFactoryNew which depends on the NiagaraEditor module. Use the Content Browser right-click menu: Effects > Niagara System, or use Python: unreal.AssetToolsHelpers.get_asset_tools().create_asset()."));
        return R;
    }));

    // create_niagara_emitter
    Router->Register(TEXT("create_niagara_emitter"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("create_niagara_emitter: Creating standalone Niagara emitters requires UNiagaraEmitterFactoryNew from the NiagaraEditor module. Use the Content Browser to create a new Niagara Emitter asset."));
        return R;
    }));

    // add_niagara_emitter
    Router->Register(TEXT("add_niagara_emitter"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("add_niagara_emitter: Adding an emitter to a Niagara system requires UNiagaraEditorUtilities from the NiagaraEditor module. Open the Niagara System editor and use the 'Add Emitter' button."));
        return R;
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
