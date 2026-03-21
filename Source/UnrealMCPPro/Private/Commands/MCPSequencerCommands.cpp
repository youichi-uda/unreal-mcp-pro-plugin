#include "Commands/MCPSequencerCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneSequence.h"
#include "MovieSceneTrack.h"
#include "MovieSceneSection.h"
#include "Tracks/MovieSceneFloatTrack.h"
#include "Tracks/MovieSceneEventTrack.h"
#include "Tracks/MovieScene3DTransformTrack.h"
#include "Sections/MovieScene3DTransformSection.h"
#include "AssetToolsModule.h"
// LevelSequenceFactoryNew.h removed in UE 5.x; use factory discovery via AssetTools
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "ISequencerModule.h"
#include "AssetRegistry/AssetRegistryModule.h"

void FMCPSequencerCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_level_sequence
    Router->Register(TEXT("create_level_sequence"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Sequences"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        // Find the LevelSequence factory dynamically (factory class renamed/moved in UE 5.x)
        UFactory* SequenceFactory = nullptr;
        for (UFactory* F : AssetTools.GetNewAssetFactories())
        {
            if (F && F->GetSupportedClass() == ULevelSequence::StaticClass())
            {
                SequenceFactory = F;
                break;
            }
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateLevelSeq", "MCP Create Level Sequence"));
        UObject* NewAsset = AssetTools.CreateAsset(AssetName, AssetPath, ULevelSequence::StaticClass(), SequenceFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create level sequence: %s"), *AssetName)));

        ULevelSequence* Sequence = Cast<ULevelSequence>(NewAsset);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        if (Sequence && Sequence->GetMovieScene())
        {
            FFrameRate TickRes = Sequence->GetMovieScene()->GetTickResolution();
            Data->SetNumberField(TEXT("tick_resolution_numerator"),   (double)TickRes.Numerator);
            Data->SetNumberField(TEXT("tick_resolution_denominator"), (double)TickRes.Denominator);
        }
        return SuccessWithData(Data);
    }));

    // add_sequence_track
    Router->Register(TEXT("add_sequence_track"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("add_sequence_track: Open the Level Sequence in the Sequencer editor and use 'Add Track'. Programmatic track addition requires ISequencer::AddTrack or ULevelSequence::GetMovieScene()->AddMasterTrack() with the full Sequencer editor module context."));
        return R;
    }));

    // add_sequence_keyframe
    Router->Register(TEXT("add_sequence_keyframe"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("add_sequence_keyframe: Keyframe editing requires the ISequencer editor interface or direct MovieSceneSection channel manipulation. Use Python: unreal.LevelSequenceEditorBlueprintLibrary or open the Sequencer editor."));
        return R;
    }));

    // bind_actor_to_sequence
    Router->Register(TEXT("bind_actor_to_sequence"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString SequencePath = GetStr(Params, TEXT("sequence_path"), TEXT(""));
        const FString ActorLabel   = GetStr(Params, TEXT("label"), TEXT(""));

        if (SequencePath.IsEmpty()) throw std::runtime_error("sequence_path is required");
        if (ActorLabel.IsEmpty())   throw std::runtime_error("label is required");

        ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *SequencePath);
        if (!Sequence)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Sequence not found: %s"), *SequencePath)));

        AActor* Actor = RequireActor(ActorLabel);
        UMovieScene* MovieScene = Sequence->GetMovieScene();
        if (!MovieScene) throw std::runtime_error("Sequence has no MovieScene");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "BindActorToSeq", "MCP Bind Actor To Sequence"));
        MovieScene->Modify();

        // Create a possessable binding
        FGuid Binding = MovieScene->AddPossessable(Actor->GetActorLabel(), Actor->GetClass());
        Sequence->BindPossessableObject(Binding, *Actor, Actor->GetWorld());

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("sequence_path"), SequencePath);
        Data->SetStringField(TEXT("actor_label"),   ActorLabel);
        Data->SetStringField(TEXT("binding_guid"),  Binding.ToString());
        return SuccessWithData(Data);
    }));

    // set_sequence_range
    Router->Register(TEXT("set_sequence_range"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString SequencePath = GetStr(Params, TEXT("sequence_path"), TEXT(""));
        const float   StartTime    = GetFloat(Params, TEXT("start_time"), 0.f);
        const float   EndTime      = GetFloat(Params, TEXT("end_time"),   5.f);

        if (SequencePath.IsEmpty()) throw std::runtime_error("sequence_path is required");

        ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *SequencePath);
        if (!Sequence)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Sequence not found: %s"), *SequencePath)));

        UMovieScene* MovieScene = Sequence->GetMovieScene();
        if (!MovieScene) throw std::runtime_error("Sequence has no MovieScene");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetSeqRange", "MCP Set Sequence Range"));
        MovieScene->Modify();

        const FFrameRate TickRes = MovieScene->GetTickResolution();
        const FFrameRate DisplayRate = MovieScene->GetDisplayRate();

        FFrameNumber StartFrame = FFrameRate::TransformTime(FFrameTime(FFrameNumber(0)), DisplayRate, TickRes).FrameNumber;
        // Convert seconds to frames at display rate
        const int32 StartFrameNum = FMath::RoundToInt(StartTime * DisplayRate.Numerator / DisplayRate.Denominator);
        const int32 EndFrameNum   = FMath::RoundToInt(EndTime   * DisplayRate.Numerator / DisplayRate.Denominator);

        FFrameNumber StartFN = FFrameRate::TransformTime(FFrameTime(FFrameNumber(StartFrameNum)), DisplayRate, TickRes).FrameNumber;
        FFrameNumber EndFN   = FFrameRate::TransformTime(FFrameTime(FFrameNumber(EndFrameNum)),   DisplayRate, TickRes).FrameNumber;

        MovieScene->SetPlaybackRange(TRange<FFrameNumber>(StartFN, EndFN));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("sequence_path"), SequencePath);
        Data->SetNumberField(TEXT("start_time"),    StartTime);
        Data->SetNumberField(TEXT("end_time"),       EndTime);
        return SuccessWithData(Data);
    }));

    // play_sequence
    Router->Register(TEXT("play_sequence"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("play_sequence: Playing a level sequence programmatically requires opening it in the Sequencer editor and calling ISequencer::Play(). Use 'play_in_editor' to test sequences during PIE via ALevelSequenceActor, or open the sequence asset and press Play in the Sequencer."));
        return R;
    }));

    // get_sequence_info
    Router->Register(TEXT("get_sequence_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString SequencePath = GetStr(Params, TEXT("sequence_path"), TEXT(""));
        if (SequencePath.IsEmpty()) throw std::runtime_error("sequence_path is required");

        ULevelSequence* Sequence = LoadObject<ULevelSequence>(nullptr, *SequencePath);
        if (!Sequence)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Sequence not found: %s"), *SequencePath)));

        UMovieScene* MovieScene = Sequence->GetMovieScene();
        if (!MovieScene) throw std::runtime_error("Sequence has no MovieScene");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"), SequencePath);
        Data->SetStringField(TEXT("asset_name"), Sequence->GetName());

        const FFrameRate TickRes    = MovieScene->GetTickResolution();
        const FFrameRate DisplayRate = MovieScene->GetDisplayRate();
        Data->SetNumberField(TEXT("display_rate_numerator"),   (double)DisplayRate.Numerator);
        Data->SetNumberField(TEXT("display_rate_denominator"), (double)DisplayRate.Denominator);

        const TRange<FFrameNumber> PlayRange = MovieScene->GetPlaybackRange();
        if (PlayRange.HasLowerBound() && PlayRange.HasUpperBound())
        {
            const float StartSecs = (float)PlayRange.GetLowerBoundValue().Value / (float)TickRes.Numerator * TickRes.Denominator;
            const float EndSecs   = (float)PlayRange.GetUpperBoundValue().Value / (float)TickRes.Numerator * TickRes.Denominator;
            Data->SetNumberField(TEXT("start_time_seconds"), StartSecs);
            Data->SetNumberField(TEXT("end_time_seconds"),   EndSecs);
            Data->SetNumberField(TEXT("duration_seconds"),   EndSecs - StartSecs);
        }

        // Tracks
        TArray<TSharedPtr<FJsonValue>> TrackArr;
        for (UMovieSceneTrack* Track : MovieScene->GetTracks())
        {
            if (!Track) continue;
            TSharedPtr<FJsonObject> T = MakeShared<FJsonObject>();
            T->SetStringField(TEXT("track_name"),  Track->GetTrackName().ToString());
            T->SetStringField(TEXT("track_class"), Track->GetClass()->GetName());
            T->SetNumberField(TEXT("section_count"), (double)Track->GetAllSections().Num());
            TrackArr.Add(MakeShared<FJsonValueObject>(T));
        }
        Data->SetArrayField (TEXT("tracks"),       TrackArr);
        Data->SetNumberField(TEXT("track_count"),  (double)TrackArr.Num());

        // Possessables
        TArray<TSharedPtr<FJsonValue>> PossArr;
        for (int32 i = 0; i < MovieScene->GetPossessableCount(); ++i)
        {
            const FMovieScenePossessable& Poss = MovieScene->GetPossessable(i);
            TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
            P->SetStringField(TEXT("name"), Poss.GetName());
            P->SetStringField(TEXT("guid"), Poss.GetGuid().ToString());
            PossArr.Add(MakeShared<FJsonValueObject>(P));
        }
        Data->SetArrayField (TEXT("possessables"),      PossArr);
        Data->SetNumberField(TEXT("possessable_count"), (double)PossArr.Num());

        return SuccessWithData(Data);
    }));
}
