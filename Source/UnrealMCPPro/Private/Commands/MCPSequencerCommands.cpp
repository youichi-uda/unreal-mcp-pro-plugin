#include "Commands/MCPSequencerCommands.h"
#include "MCPPropertyUtils.h"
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
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "Tracks/MovieSceneAudioTrack.h"
#include "Tracks/MovieSceneFadeTrack.h"
#include "Sections/MovieSceneFadeSection.h"
#include "Sections/MovieSceneCameraCutSection.h"
#include "Channels/MovieSceneChannelProxy.h"
#include "Channels/MovieSceneDoubleChannel.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "MovieSceneObjectBindingID.h"
#include "Animation/AnimSequenceBase.h"
#include "Sound/SoundBase.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Components/SkeletalMeshComponent.h"

namespace MCPSequencerHelpers
{
    static ULevelSequence* LoadSequence(const FString& Path)
    {
        if (Path.IsEmpty()) throw std::runtime_error("sequence_path is required");
        ULevelSequence* Seq = LoadObject<ULevelSequence>(nullptr, *Path);
        if (!Seq) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Level Sequence not found: %s"), *Path)));
        if (!Seq->GetMovieScene()) throw std::runtime_error("Sequence has no MovieScene");
        return Seq;
    }

    /** Display-rate frame -> tick-resolution frame number. */
    static FFrameNumber DisplayToTick(UMovieScene* MS, double DisplayFrame)
    {
        return FFrameRate::TransformTime(FFrameTime::FromDecimal(DisplayFrame), MS->GetDisplayRate(), MS->GetTickResolution()).RoundToFrame();
    }

    static double TickToDisplay(UMovieScene* MS, FFrameNumber Tick)
    {
        return FFrameRate::TransformTime(FFrameTime(Tick), MS->GetTickResolution(), MS->GetDisplayRate()).AsDecimal();
    }

    /** Existing possessable for the actor (matched by label), or a new binding. */
    static FGuid FindOrBindActor(ULevelSequence* Seq, AActor* Actor, bool bCreate = true)
    {
        UMovieScene* MS = Seq->GetMovieScene();
        const FString Label = Actor->GetActorLabel();
        for (int32 i = 0; i < MS->GetPossessableCount(); ++i)
        {
            const FMovieScenePossessable& P = MS->GetPossessable(i);
            if (P.GetName() == Label) return P.GetGuid();
        }
        if (!bCreate) return FGuid();
        MS->Modify();
        const FGuid Guid = MS->AddPossessable(Label, Actor->GetClass());
        Seq->BindPossessableObject(Guid, *Actor, Actor->GetWorld());
        return Guid;
    }

    static UMovieSceneSection* EnsureSection(UMovieScene* MS, UMovieSceneTrack* Track)
    {
        const TArray<UMovieSceneSection*>& Sections = Track->GetAllSections();
        if (Sections.Num() > 0) return Sections[0];
        UMovieSceneSection* Section = Track->CreateNewSection();
        if (!Section) throw std::runtime_error("Track could not create a section");
        Section->SetRange(MS->GetPlaybackRange());
        Track->AddSection(*Section);
        return Section;
    }

    static bool ParseTriple(const TSharedPtr<FJsonValue>& V, FVector& Out)
    {
        if (!V.IsValid()) return false;
        FString Str;
        const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
        if (V->TryGetString(Str))
        {
            TArray<float> N = MCPTypeParser::ExtractNumbers(Str);
            if (N.Num() != 3) return false;
            Out = FVector(N[0], N[1], N[2]);
            return true;
        }
        if (V->TryGetArray(Arr) && Arr)
            return Arr->Num() == 3 && (*Arr)[0]->TryGetNumber(Out.X) && (*Arr)[1]->TryGetNumber(Out.Y) && (*Arr)[2]->TryGetNumber(Out.Z);
        const TSharedPtr<FJsonObject>* Obj = nullptr;
        if (V->TryGetObject(Obj) && Obj && Obj->IsValid())
            return (*Obj)->TryGetNumberField(TEXT("x"), Out.X) && (*Obj)->TryGetNumberField(TEXT("y"), Out.Y) && (*Obj)->TryGetNumberField(TEXT("z"), Out.Z);
        return false;
    }

    template<typename ChannelType, typename ValueType>
    static void SetKey(ChannelType* Channel, FFrameNumber Tick, ValueType Value, const FString& Interp)
    {
        auto Data = Channel->GetData();
        const int32 Existing = Data.FindKey(Tick);
        if (Existing != INDEX_NONE)
        {
            Data.GetValues()[Existing].Value = Value;
            Channel->AutoSetTangents();
            return;
        }
        if (Interp == TEXT("Linear"))        Channel->AddLinearKey(Tick, Value);
        else if (Interp == TEXT("Constant")) Channel->AddConstantKey(Tick, Value);
        else                                 Channel->AddCubicKey(Tick, Value);
    }
}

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
        const bool bHasLength = HasParam(Params, TEXT("length_frames"));
        const double Length   = GetFloat(Params, TEXT("length_frames"));
        if (bHasLength && Length < 1) throw std::runtime_error("length must be at least 1 frame");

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
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(ULevelSequence::StaticClass(), AssetName, AssetPath, SequenceFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create level sequence: %s"), *AssetName)));

        ULevelSequence* Sequence = Cast<ULevelSequence>(NewAsset);
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        if (Sequence && Sequence->GetMovieScene())
        {
            UMovieScene* MS = Sequence->GetMovieScene();
            FFrameRate TickRes = MS->GetTickResolution();
            if (bHasLength)
            {
                const TRange<FFrameNumber> Default = MS->GetPlaybackRange();
                const FFrameNumber Start = Default.HasLowerBound() ? Default.GetLowerBoundValue() : FFrameNumber(0);
                const FFrameNumber End   = Start + MCPSequencerHelpers::DisplayToTick(MS, FMath::RoundToDouble(Length));
                MS->SetPlaybackRange(TRange<FFrameNumber>(Start, End));
                const double StartSec = TickRes.AsSeconds(FFrameTime(Start)), EndSec = TickRes.AsSeconds(FFrameTime(End));
                MS->SetWorkingRange(StartSec, EndSec);
                MS->SetViewRange(StartSec, EndSec);
                Sequence->MarkPackageDirty();
            }
            const TRange<FFrameNumber> Now = MS->GetPlaybackRange();
            if (Now.HasLowerBound() && Now.HasUpperBound())
            {
                Data->SetNumberField(TEXT("start_frame"), MCPSequencerHelpers::TickToDisplay(MS, Now.GetLowerBoundValue()));
                Data->SetNumberField(TEXT("end_frame"),   MCPSequencerHelpers::TickToDisplay(MS, Now.GetUpperBoundValue()));
            }
            Data->SetNumberField(TEXT("display_rate"), MS->GetDisplayRate().AsDecimal());
            Data->SetNumberField(TEXT("tick_resolution_numerator"),   (double)TickRes.Numerator);
            Data->SetNumberField(TEXT("tick_resolution_denominator"), (double)TickRes.Denominator);
        }
        return SuccessWithData(Data);
    }));

    // add_sequence_track
    Router->Register(TEXT("add_sequence_track"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPSequencerHelpers;
        ThrowIfPIE();
        ULevelSequence* Seq = LoadSequence(GetStr(Params, TEXT("sequence_path")));
        UMovieScene* MS = Seq->GetMovieScene();
        FString TrackType = GetStr(Params, TEXT("track_type"));
        if (TrackType == TEXT("Camera")) TrackType = TEXT("CameraCut");
        const FString ActorLabel = GetStr(Params, TEXT("label"));
        const FString AssetPath  = GetStr(Params, TEXT("asset"));

        const FFrameNumber StartTick = HasParam(Params, TEXT("start_frame"))
            ? DisplayToTick(MS, GetFloat(Params, TEXT("start_frame")))
            : MS->GetPlaybackRange().GetLowerBoundValue();

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddSeqTrack", "MCP Add Sequence Track"));
        MS->Modify();

        AActor* Actor = ActorLabel.IsEmpty() ? nullptr : RequireActor(ActorLabel);
        FGuid Binding;
        UMovieSceneTrack* Track = nullptr;
        UMovieSceneSection* Section = nullptr;
        bool bExisting = false;

        if (TrackType == TEXT("Transform"))
        {
            if (!Actor) throw std::runtime_error("Transform tracks need 'actor'");
            Binding = FindOrBindActor(Seq, Actor);
            Track = MS->FindTrack<UMovieScene3DTransformTrack>(Binding);
            bExisting = Track != nullptr;
            if (!Track) Track = MS->AddTrack<UMovieScene3DTransformTrack>(Binding);
            Section = EnsureSection(MS, Track);
        }
        else if (TrackType == TEXT("Skeletal"))
        {
            if (!Actor) throw std::runtime_error("Skeletal animation tracks need 'actor'");
            if (!Actor->FindComponentByClass<USkeletalMeshComponent>())
                throw std::runtime_error("Actor has no SkeletalMeshComponent");
            Binding = FindOrBindActor(Seq, Actor);
            UMovieSceneSkeletalAnimationTrack* AnimTrack = MS->FindTrack<UMovieSceneSkeletalAnimationTrack>(Binding);
            bExisting = AnimTrack != nullptr;
            if (!AnimTrack) AnimTrack = MS->AddTrack<UMovieSceneSkeletalAnimationTrack>(Binding);
            Track = AnimTrack;
            if (!AssetPath.IsEmpty())
            {
                UAnimSequenceBase* Anim = LoadObject<UAnimSequenceBase>(nullptr, *AssetPath);
                if (!Anim) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Animation not found: %s"), *AssetPath)));
                Section = AnimTrack->AddNewAnimation(StartTick, Anim);
            }
        }
        else if (TrackType == TEXT("CameraCut"))
        {
            UMovieSceneTrack* CutTrack = MS->GetCameraCutTrack();
            bExisting = CutTrack != nullptr;
            if (!CutTrack) CutTrack = MS->AddCameraCutTrack(UMovieSceneCameraCutTrack::StaticClass());
            Track = CutTrack;
            if (Actor)
            {
                Binding = FindOrBindActor(Seq, Actor);
                if (UMovieSceneCameraCutTrack* Cut = Cast<UMovieSceneCameraCutTrack>(CutTrack))
                    Section = Cut->AddNewCameraCut(UE::MovieScene::FRelativeObjectBindingID(Binding), StartTick);
            }
        }
        else if (TrackType == TEXT("Audio"))
        {
            UMovieSceneAudioTrack* AudioTrack = MS->FindTrack<UMovieSceneAudioTrack>();
            bExisting = AudioTrack != nullptr;
            if (!AudioTrack) AudioTrack = MS->AddTrack<UMovieSceneAudioTrack>();
            Track = AudioTrack;
            if (!AssetPath.IsEmpty())
            {
                USoundBase* Sound = LoadObject<USoundBase>(nullptr, *AssetPath);
                if (!Sound) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Sound not found: %s"), *AssetPath)));
                Section = AudioTrack->AddNewSound(Sound, StartTick);
            }
        }
        else if (TrackType == TEXT("Event"))
        {
            if (Actor)
            {
                Binding = FindOrBindActor(Seq, Actor);
                Track = MS->FindTrack<UMovieSceneEventTrack>(Binding);
                bExisting = Track != nullptr;
                if (!Track) Track = MS->AddTrack<UMovieSceneEventTrack>(Binding);
            }
            else
            {
                Track = MS->FindTrack<UMovieSceneEventTrack>();
                bExisting = Track != nullptr;
                if (!Track) Track = MS->AddTrack<UMovieSceneEventTrack>();
            }
            Section = EnsureSection(MS, Track);
        }
        else if (TrackType == TEXT("Fade"))
        {
            Track = MS->FindTrack<UMovieSceneFadeTrack>();
            bExisting = Track != nullptr;
            if (!Track) Track = MS->AddTrack<UMovieSceneFadeTrack>();
            Section = EnsureSection(MS, Track);
        }
        else
        {
            throw std::runtime_error("track_type must be Transform, Skeletal, CameraCut, Audio, Event or Fade");
        }

        if (!Track) throw std::runtime_error("Failed to create the track");
        Seq->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("track_type"),  TrackType);
        Data->SetStringField(TEXT("track_class"), Track->GetClass()->GetName());
        Data->SetStringField(TEXT("track_name"),  Track->GetDisplayName().ToString());
        Data->SetBoolField  (TEXT("already_existed"), bExisting);
        Data->SetNumberField(TEXT("section_count"), (double)Track->GetAllSections().Num());
        if (Binding.IsValid()) Data->SetStringField(TEXT("binding_guid"), Binding.ToString());
        if (Section) Data->SetStringField(TEXT("section_class"), Section->GetClass()->GetName());
        return SuccessWithData(Data);
    }));

    // add_sequence_keyframe
    Router->Register(TEXT("add_sequence_keyframe"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPSequencerHelpers;
        ThrowIfPIE();
        ULevelSequence* Seq = LoadSequence(GetStr(Params, TEXT("sequence_path")));
        UMovieScene* MS = Seq->GetMovieScene();
        const FString TrackName  = GetStr(Params, TEXT("track_name"));
        const FString ActorLabel = GetStr(Params, TEXT("label"));
        const FString Interp     = GetStr(Params, TEXT("interpolation"), TEXT("Cubic"));
        if (!HasParam(Params, TEXT("time"))) throw std::runtime_error("time (display-rate frame) is required");
        const double Frame = GetFloat(Params, TEXT("time"));
        const FFrameNumber Tick = DisplayToTick(MS, Frame);
        const TSharedPtr<FJsonValue> Value = Params->TryGetField(TEXT("value"));
        if (!Value.IsValid()) throw std::runtime_error("value is required");

        // Read before anything is made
        double Fade = 0.0;
        FVector Loc = FVector::ZeroVector, Rot = FVector::ZeroVector, Scale = FVector::OneVector;
        bool bLoc = false, bRot = false, bScale = false;
        if (TrackName.Equals(TEXT("Transform"), ESearchCase::IgnoreCase))
        {
            const TSharedPtr<FJsonObject>* Obj = nullptr;
            if (Value->TryGetObject(Obj) && Obj && Obj->IsValid())
            {
                // One part that cannot be read stops all of it: the other keys would look like the whole job
                auto Part = [&](const TCHAR* Name, FVector& Out)
                {
                    const TSharedPtr<FJsonValue> V = (*Obj)->TryGetField(Name);
                    if (!V.IsValid() || V->IsNull()) return false;
                    if (!ParseTriple(V, Out)) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' must be three numbers. No key was added"), Name)));
                    return true;
                };
                bLoc   = Part(TEXT("location"), Loc);
                bRot   = Part(TEXT("rotation"), Rot);   // pitch,yaw,roll
                bScale = Part(TEXT("scale"),    Scale);
            }
            else
            {
                bLoc = ParseTriple(Value, Loc);
            }
            if (!bLoc && !bRot && !bScale)
                throw std::runtime_error("Transform value must be x,y,z (location) or {location, rotation (pitch,yaw,roll), scale}");
        }
        else if (TrackName.Equals(TEXT("Fade"), ESearchCase::IgnoreCase) && !Value->TryGetNumber(Fade)) throw std::runtime_error("Fade value must be a number 0-1");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddSeqKey", "MCP Add Sequence Keyframe"));
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        TArray<TSharedPtr<FJsonValue>> Keyed;

        if (TrackName.Equals(TEXT("Transform"), ESearchCase::IgnoreCase))
        {
            if (ActorLabel.IsEmpty()) throw std::runtime_error("Transform keys need 'actor'");
            AActor* Actor = RequireActor(ActorLabel);
            const FGuid Binding = FindOrBindActor(Seq, Actor);
            UMovieScene3DTransformTrack* Track = MS->FindTrack<UMovieScene3DTransformTrack>(Binding);
            if (!Track)
            {
                MS->Modify();
                Track = MS->AddTrack<UMovieScene3DTransformTrack>(Binding);
            }
            UMovieSceneSection* Section = EnsureSection(MS, Track);
            Section->Modify();
            TArrayView<FMovieSceneDoubleChannel*> Ch = Section->GetChannelProxy().GetChannels<FMovieSceneDoubleChannel>();
            if (Ch.Num() < 9) throw std::runtime_error("Unexpected transform section layout");

            if (bLoc)
            {
                SetKey(Ch[0], Tick, (double)Loc.X, Interp); SetKey(Ch[1], Tick, (double)Loc.Y, Interp); SetKey(Ch[2], Tick, (double)Loc.Z, Interp);
                Keyed.Add(MakeShared<FJsonValueString>(TEXT("location")));
            }
            if (bRot)
            {
                // Channel order is Roll (X), Pitch (Y), Yaw (Z)
                SetKey(Ch[3], Tick, (double)Rot.Z, Interp); SetKey(Ch[4], Tick, (double)Rot.X, Interp); SetKey(Ch[5], Tick, (double)Rot.Y, Interp);
                Keyed.Add(MakeShared<FJsonValueString>(TEXT("rotation")));
            }
            if (bScale)
            {
                SetKey(Ch[6], Tick, (double)Scale.X, Interp); SetKey(Ch[7], Tick, (double)Scale.Y, Interp); SetKey(Ch[8], Tick, (double)Scale.Z, Interp);
                Keyed.Add(MakeShared<FJsonValueString>(TEXT("scale")));
            }
            if (!Section->GetRange().Contains(Tick)) Section->ExpandToFrame(Tick);
            Data->SetStringField(TEXT("binding_guid"), Binding.ToString());
        }
        else if (TrackName.Equals(TEXT("Fade"), ESearchCase::IgnoreCase))
        {
            UMovieSceneFadeTrack* Track = MS->FindTrack<UMovieSceneFadeTrack>();
            if (!Track)
            {
                MS->Modify();
                Track = MS->AddTrack<UMovieSceneFadeTrack>();
            }
            UMovieSceneSection* Section = EnsureSection(MS, Track);
            Section->Modify();
            FMovieSceneFloatChannel* C = Section->GetChannelProxy().GetChannel<FMovieSceneFloatChannel>(0);
            if (!C) throw std::runtime_error("Fade section has no float channel");
            SetKey(C, Tick, (float)Fade, Interp);
            if (!Section->GetRange().Contains(Tick)) Section->ExpandToFrame(Tick);
            Keyed.Add(MakeShared<FJsonValueString>(TEXT("fade")));
        }
        else
        {
            throw std::runtime_error("track must be Transform or Fade");
        }

        Seq->MarkPackageDirty();
        Data->SetStringField(TEXT("track"), TrackName);
        Data->SetNumberField(TEXT("frame"), Frame);
        Data->SetNumberField(TEXT("tick"),  (double)Tick.Value);
        Data->SetStringField(TEXT("interpolation"), Interp);
        Data->SetArrayField (TEXT("keyed"), Keyed);
        return SuccessWithData(Data);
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
        using namespace MCPSequencerHelpers;
        ThrowIfPIE();
        const FString SequencePath = GetStr(Params, TEXT("sequence_path"));
        ULevelSequence* Seq = LoadSequence(SequencePath);
        UMovieScene* MS = Seq->GetMovieScene();

        const FFrameRate DisplayRate = MS->GetDisplayRate();
        const FFrameRate TickRes     = MS->GetTickResolution();
        const TRange<FFrameNumber> Current = MS->GetPlaybackRange();

        // Times are seconds (start_time/end_time) or display-rate frames (start_frame/end_frame).
        auto Resolve = [&](const TCHAR* SecKey, const TCHAR* FrameKey, FFrameNumber Fallback) -> FFrameNumber
        {
            if (HasParam(Params, SecKey))
            {
                const double Seconds = GetFloat(Params, SecKey);
                const int32 DisplayFrame = FMath::RoundToInt(Seconds * DisplayRate.AsDecimal());
                return DisplayToTick(MS, DisplayFrame);
            }
            if (HasParam(Params, FrameKey))
                return DisplayToTick(MS, FMath::RoundToDouble(GetFloat(Params, FrameKey)));
            return Fallback;
        };
        const FFrameNumber StartFN = Resolve(TEXT("start_time"), TEXT("start_frame"),
            Current.HasLowerBound() ? Current.GetLowerBoundValue() : FFrameNumber(0));
        const FFrameNumber EndFN   = Resolve(TEXT("end_time"),   TEXT("end_frame"),
            Current.HasUpperBound() ? Current.GetUpperBoundValue() : StartFN);
        if (EndFN <= StartFN) throw std::runtime_error("end must be after start");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetSeqRange", "MCP Set Sequence Range"));
        MS->Modify();
        MS->SetPlaybackRange(TRange<FFrameNumber>(StartFN, EndFN));
#if WITH_EDITORONLY_DATA
        const double StartSec = TickRes.AsSeconds(FFrameTime(StartFN));
        const double EndSec   = TickRes.AsSeconds(FFrameTime(EndFN));
        MS->SetWorkingRange(StartSec, EndSec);
        MS->SetViewRange(StartSec, EndSec);
#endif
        Seq->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("sequence_path"), SequencePath);
        Data->SetNumberField(TEXT("start_time"),  TickRes.AsSeconds(FFrameTime(StartFN)));
        Data->SetNumberField(TEXT("end_time"),    TickRes.AsSeconds(FFrameTime(EndFN)));
        Data->SetNumberField(TEXT("start_frame"), TickToDisplay(MS, StartFN));
        Data->SetNumberField(TEXT("end_frame"),   TickToDisplay(MS, EndFN));
        Data->SetNumberField(TEXT("display_rate"), DisplayRate.AsDecimal());
        return SuccessWithData(Data);
    }));

    // play_sequence
    Router->Register(TEXT("play_sequence"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        using namespace MCPSequencerHelpers;
        ULevelSequence* Seq = LoadSequence(GetStr(Params, TEXT("sequence_path")));
        const FString Action = GetStr(Params, TEXT("action"), TEXT("Play"));

        if (!ULevelSequenceEditorBlueprintLibrary::OpenLevelSequence(Seq))
            throw std::runtime_error("Could not open the sequence in Sequencer");

        UMovieScene* MS = Seq->GetMovieScene();
        if (HasParam(Params, TEXT("frame")))
            ULevelSequenceEditorBlueprintLibrary::SetCurrentTime(GetInt(Params, TEXT("frame")));

        if (Action == TEXT("Play"))
        {
            ULevelSequenceEditorBlueprintLibrary::Play();
        }
        else if (Action == TEXT("Pause"))
        {
            ULevelSequenceEditorBlueprintLibrary::Pause();
        }
        else if (Action == TEXT("Stop"))
        {
            ULevelSequenceEditorBlueprintLibrary::Pause();
            ULevelSequenceEditorBlueprintLibrary::SetCurrentTime(
                FMath::RoundToInt(TickToDisplay(MS, MS->GetPlaybackRange().GetLowerBoundValue())));
        }
        else
        {
            throw std::runtime_error("action must be Play, Pause or Stop");
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("sequence"), Seq->GetPathName());
        Data->SetStringField(TEXT("action"),   Action);
        Data->SetBoolField  (TEXT("is_playing"), ULevelSequenceEditorBlueprintLibrary::IsPlaying());
        Data->SetNumberField(TEXT("current_frame"), (double)ULevelSequenceEditorBlueprintLibrary::GetCurrentTime());
        return SuccessWithData(Data);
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
