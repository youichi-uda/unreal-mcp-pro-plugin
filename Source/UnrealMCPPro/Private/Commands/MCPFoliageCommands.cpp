#include "Commands/MCPFoliageCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "InstancedFoliageActor.h"
#include "FoliageType.h"
#include "FoliageType_InstancedStaticMesh.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "Engine/StaticMesh.h"

void FMCPFoliageCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // add_foliage_type
    Router->Register(TEXT("add_foliage_type"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("add_foliage_type: Use the Foliage tool in the editor or Python: unreal.EditorLevelLibrary. Programmatic foliage type registration requires the FoliageEdMode subsystem which runs within the Foliage editor mode."));
        return R;
    }));

    // paint_foliage
    Router->Register(TEXT("paint_foliage"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("paint_foliage: Foliage painting requires the FoliageEdMode editor mode which interacts with brush-based painting. Use the Foliage Paint tool in the editor or place foliage instances via Python: unreal.FoliageEditorSubsystem."));
        return R;
    }));

    // remove_foliage
    Router->Register(TEXT("remove_foliage"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("remove_foliage: Use AInstancedFoliageActor::RemoveInstances or the Foliage tool erase brush in the editor."));
        return R;
    }));

    // get_foliage_info
    Router->Register(TEXT("get_foliage_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        TArray<TSharedPtr<FJsonValue>> FoliageActorArr;

        for (TActorIterator<AInstancedFoliageActor> It(World); It; ++It)
        {
            AInstancedFoliageActor* IFA = *It;
            if (!IFA) continue;

            TSharedPtr<FJsonObject> IFAData = MakeShared<FJsonObject>();
            IFAData->SetStringField(TEXT("actor_label"), IFA->GetActorLabel());
            IFAData->SetStringField(TEXT("actor_path"),  IFA->GetPathName());

            TArray<TSharedPtr<FJsonValue>> TypeArr;

            // Iterate foliage mesh infos via the component map
            for (auto& Pair : IFA->GetAllInstancesFoliageType())
            {
                UFoliageType* FoliageType = Pair.Key;
                FFoliageInfo* FoliageInfo = Pair.Value;
                if (!FoliageType || !FoliageInfo) continue;

                TSharedPtr<FJsonObject> TypeObj = MakeShared<FJsonObject>();
                TypeObj->SetStringField(TEXT("foliage_type"),    FoliageType->GetName());
                TypeObj->SetStringField(TEXT("foliage_type_path"), FoliageType->GetPathName());
                TypeObj->SetNumberField(TEXT("instance_count"),  (double)FoliageInfo->GetPlacedInstanceCount());

                // If it's an ISM foliage type, get the mesh
                if (UFoliageType_InstancedStaticMesh* ISMType = Cast<UFoliageType_InstancedStaticMesh>(FoliageType))
                {
                    if (ISMType->GetStaticMesh())
                        TypeObj->SetStringField(TEXT("mesh"), ISMType->GetStaticMesh()->GetPathName());
                }

                TypeArr.Add(MakeShared<FJsonValueObject>(TypeObj));
            }

            IFAData->SetArrayField (TEXT("foliage_types"),  TypeArr);
            IFAData->SetNumberField(TEXT("type_count"),     (double)TypeArr.Num());
            FoliageActorArr.Add(MakeShared<FJsonValueObject>(IFAData));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("foliage_actors"), FoliageActorArr);
        Data->SetNumberField(TEXT("count"),          (double)FoliageActorArr.Num());
        return SuccessWithData(Data);
    }));
}
