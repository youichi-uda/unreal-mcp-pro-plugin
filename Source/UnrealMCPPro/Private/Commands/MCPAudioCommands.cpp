#include "Commands/MCPAudioCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "Components/AudioComponent.h"
#include "Sound/SoundCue.h"
#include "Sound/SoundNodeWavePlayer.h"
#include "Sound/SoundWave.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "AssetToolsModule.h"
#include "Factories/SoundCueFactoryNew.h"
#include "Factories/SoundAttenuationFactory.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Kismet2/ComponentEditorUtils.h"
#include "MCPPropertyUtils.h"

void FMCPAudioCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // add_audio_component
    Router->Register(TEXT("add_audio_component"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString ActorLabel  = GetStr(Params, TEXT("label"), TEXT(""));
        const FString SoundPath   = GetStr(Params, TEXT("sound_asset"), TEXT(""));
        const FString CompName    = GetStr(Params, TEXT("component_name"), TEXT(""));
        const bool    bAutoActivate = GetBool(Params, TEXT("auto_activate"), false);

        if (ActorLabel.IsEmpty()) throw std::runtime_error("label is required");

        AActor* Actor = RequireActor(ActorLabel);

        USoundBase* Sound = nullptr;
        if (!SoundPath.IsEmpty())
        {
            Sound = LoadObject<USoundBase>(nullptr, *SoundPath);
            if (!Sound)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Sound not found: %s. No component was added"), *SoundPath)));
        }
        const FName FreeName = MCPPropertyUtils::FreeObjectName(Actor, UAudioComponent::StaticClass(), CompName);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddAudioComp", "MCP Add Audio Component"));
        Actor->Modify();

        UAudioComponent* AudioComp = NewObject<UAudioComponent>(Actor, FreeName, RF_Transactional);
        if (!AudioComp) throw std::runtime_error("Failed to create AudioComponent");

        AudioComp->bAutoActivate = bAutoActivate;

        if (Sound) AudioComp->SetSound(Sound);

        if (USceneComponent* Root = Actor->GetRootComponent()) AudioComp->SetupAttachment(Root);
        else                                                   Actor->SetRootComponent(AudioComp);
        // Only instance components are saved with the level and shown in the Details panel
        Actor->AddInstanceComponent(AudioComp);
        AudioComp->RegisterComponent();
        Actor->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"),     ActorLabel);
        Data->SetStringField(TEXT("component_name"),  AudioComp->GetName());
        if (AudioComp->Sound)
            Data->SetStringField(TEXT("sound_asset"), AudioComp->Sound->GetPathName());
        return SuccessWithData(Data);
    }));

    // create_sound_cue
    Router->Register(TEXT("create_sound_cue"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Audio"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        // Load every wave before the asset is made: a cue without its sounds is of no use
        const TArray<FString> WavePaths = GetStrArray(Params, TEXT("waves"));
        if (WavePaths.Num() > USoundNode::MAX_ALLOWED_CHILD_NODES)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("A random node takes at most %d waves, got %d"),
                (int32)USoundNode::MAX_ALLOWED_CHILD_NODES, WavePaths.Num())));
        USoundCueFactoryNew* Factory = NewObject<USoundCueFactoryNew>();
        for (const FString& WavePath : WavePaths)
        {
            USoundWave* Wave = LoadObject<USoundWave>(nullptr, *WavePath);
            if (!Wave)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Sound Wave not found: %s. Nothing was created"), *WavePath)));
            Factory->InitialSoundWaves.Add(Wave);
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateSoundCue", "MCP Create Sound Cue"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(USoundCue::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create SoundCue: %s"), *AssetName)));

        // One wave is a player; several are players under a Random node. Report what the cue plays now.
        USoundCue* Cue = CastChecked<USoundCue>(NewAsset);
        TArray<USoundNodeWavePlayer*> Players;
        Cue->RecursiveFindNode<USoundNodeWavePlayer>(Cue->FirstNode, Players);
        TArray<TSharedPtr<FJsonValue>> Added;
        for (USoundNodeWavePlayer* Player : Players)
            if (USoundWave* Wave = Player->GetSoundWave())
                Added.Add(MakeShared<FJsonValueString>(Wave->GetPathName()));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        Data->SetArrayField (TEXT("waves_added"), Added);
        return SuccessWithData(Data);
    }));

    // set_attenuation
    Router->Register(TEXT("set_attenuation"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString ActorLabel = GetStr(Params, TEXT("label"), TEXT(""));
        if (ActorLabel.IsEmpty()) throw std::runtime_error("label is required");

        AActor* Actor = RequireActor(ActorLabel);

        UAudioComponent* AC = Actor->FindComponentByClass<UAudioComponent>();
        if (!AC) throw std::runtime_error("Actor has no AudioComponent");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetAttenuation", "MCP Set Attenuation"));
        AC->Modify();

        // Build an inline attenuation settings override
        FSoundAttenuationSettings AttSettings;

        if (HasParam(Params, TEXT("inner_radius")))
        {
            AttSettings.AttenuationShape = EAttenuationShape::Sphere;
            AttSettings.AttenuationShapeExtents.X = GetFloat(Params, TEXT("inner_radius"), 400.f);
        }
        if (HasParam(Params, TEXT("falloff_distance")))
        {
            AttSettings.FalloffDistance = GetFloat(Params, TEXT("falloff_distance"), 3600.f);
        }
        if (HasParam(Params, TEXT("volume_attenuation")))
        {
            AttSettings.dBAttenuationAtMax = GetFloat(Params, TEXT("volume_attenuation"), -60.f);
        }

        AC->AdjustAttenuation(AttSettings);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), ActorLabel);
        Data->SetStringField(TEXT("component"),   AC->GetName());
        return SuccessWithData(Data);
    }));

    // create_metasound
    Router->Register(TEXT("create_metasound"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString Name = GetStr(Params, TEXT("name"));
        const FString Path = GetStr(Params, TEXT("path"), TEXT("/Game/Audio"));
        const FString Type = GetStr(Params, TEXT("type"), TEXT("Source"));
        if (Name.IsEmpty()) throw std::runtime_error("name is required");

        // Resolved by path so the plugin has no link dependency on MetasoundEngine
        const TCHAR* ClassPath = Type.Equals(TEXT("Patch"), ESearchCase::IgnoreCase)
            ? TEXT("/Script/MetasoundEngine.MetaSoundPatch")
            : TEXT("/Script/MetasoundEngine.MetaSoundSource");
        UClass* MSClass = FindObject<UClass>(nullptr, ClassPath);
        if (!MSClass) throw std::runtime_error("MetaSound classes not found: enable the Metasound plugin");

        UFactory* Factory = MCPPropertyUtils::FindNewAssetFactory(MSClass);
        if (!Factory) throw std::runtime_error("MetaSound factory not found: the MetasoundEditor module is not loaded");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateMetaSound", "MCP Create MetaSound"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(MSClass, Name, Path, Factory);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        Data->SetStringField(TEXT("class"),      NewAsset->GetClass()->GetName());
        return SuccessWithData(Data);
    }));

    // get_audio_info
    Router->Register(TEXT("get_audio_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString ActorLabel = GetStr(Params, TEXT("label"), TEXT(""));
        if (ActorLabel.IsEmpty()) throw std::runtime_error("label is required");

        UWorld* World = GetReadWorld(Params);
        AActor* Actor = RequireActor(ActorLabel, World);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("actor_label"), ActorLabel);
        Data->SetStringField(TEXT("actor_class"), Actor->GetClass()->GetName());

        TArray<TSharedPtr<FJsonValue>> AudioCompArr;
        TArray<UActorComponent*> Components;
        Actor->GetComponents(Components);

        for (UActorComponent* Comp : Components)
        {
            UAudioComponent* AC = Cast<UAudioComponent>(Comp);
            if (!AC) continue;

            TSharedPtr<FJsonObject> ACData = MakeShared<FJsonObject>();
            ACData->SetStringField(TEXT("component_name"), AC->GetName());
            ACData->SetBoolField  (TEXT("is_active"),      AC->IsActive());
            ACData->SetBoolField  (TEXT("auto_activate"),  AC->bAutoActivate);
            ACData->SetNumberField(TEXT("volume_multiplier"), AC->VolumeMultiplier);
            ACData->SetNumberField(TEXT("pitch_multiplier"),  AC->PitchMultiplier);

            if (USoundBase* Sound = AC->Sound)
            {
                ACData->SetStringField(TEXT("sound_asset"), Sound->GetPathName());
                ACData->SetStringField(TEXT("sound_name"),  Sound->GetName());
                ACData->SetStringField(TEXT("sound_class"), Sound->GetClass()->GetName());
            }

            // Relative location
            const FVector RelLoc = AC->GetRelativeLocation();
            TSharedPtr<FJsonObject> LocObj = MakeShared<FJsonObject>();
            LocObj->SetNumberField(TEXT("x"), RelLoc.X);
            LocObj->SetNumberField(TEXT("y"), RelLoc.Y);
            LocObj->SetNumberField(TEXT("z"), RelLoc.Z);
            ACData->SetObjectField(TEXT("relative_location"), LocObj);

            AudioCompArr.Add(MakeShared<FJsonValueObject>(ACData));
        }

        Data->SetArrayField (TEXT("audio_components"), AudioCompArr);
        Data->SetNumberField(TEXT("component_count"),  (double)AudioCompArr.Num());
        return SuccessWithData(MarkWorld(Data, World));
    }));
}
