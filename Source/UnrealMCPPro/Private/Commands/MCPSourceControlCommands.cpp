#include "Commands/MCPSourceControlCommands.h"
#include "MCPCommandRouter.h"
#include "ISourceControlModule.h"
#include "ISourceControlProvider.h"
#include "ISourceControlOperation.h"
#include "SourceControlOperations.h"
#include "SourceControlHelpers.h"
#include "Misc/Paths.h"
#include <stdexcept>

// Helper to ensure source control is available
static ISourceControlProvider& GetSCProvider()
{
    ISourceControlModule& SCModule = ISourceControlModule::Get();
    if (!SCModule.IsEnabled())
        throw std::runtime_error("Source control is not enabled. Configure it in Editor Preferences > Source Control.");

    ISourceControlProvider& Provider = SCModule.GetProvider();
    if (!Provider.IsAvailable())
        throw std::runtime_error("Source control provider is not available. Check your Perforce/SVN/Git connection settings.");

    return Provider;
}

void FMCPSourceControlCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // get_sc_status
    Router->Register(TEXT("get_sc_status"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ISourceControlModule& SCModule = ISourceControlModule::Get();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("source_control_enabled"), SCModule.IsEnabled());

        if (!SCModule.IsEnabled())
        {
            Data->SetStringField(TEXT("note"), TEXT("Source control is not enabled. Configure it in Source Control settings (Revision Control menu at the bottom of the editor)."));
            return SuccessWithData(Data);
        }

        ISourceControlProvider& Provider = SCModule.GetProvider();
        Data->SetBoolField  (TEXT("provider_available"), Provider.IsAvailable());
        Data->SetStringField(TEXT("provider_name"),      Provider.GetName().ToString());

        if (!Provider.IsAvailable())
        {
            Data->SetStringField(TEXT("note"), TEXT("Source control provider is configured but not available. Check your connection settings."));
            return SuccessWithData(Data);
        }

        // Get status for the file if specified
        const FString FilePath = GetStr(Params, TEXT("file_path"), TEXT(""));
        if (!FilePath.IsEmpty())
        {
            FString AbsPath = FPaths::IsRelative(FilePath)
                ? FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), FilePath)
                : FilePath;

            TSharedRef<FUpdateStatus> UpdateOp = ISourceControlOperation::Create<FUpdateStatus>();
            ECommandResult::Type Result = Provider.Execute(UpdateOp, AbsPath);

            FSourceControlStatePtr State = Provider.GetState(AbsPath, EStateCacheUsage::Use);
            if (State.IsValid())
            {
                TSharedPtr<FJsonObject> FileData = MakeShared<FJsonObject>();
                FileData->SetStringField(TEXT("file_path"),     AbsPath);
                FileData->SetBoolField  (TEXT("is_checked_out"), State->IsCheckedOut());
                FileData->SetBoolField  (TEXT("is_modified"),    State->IsModified());
                FileData->SetBoolField  (TEXT("is_added"),       State->IsAdded());
                FileData->SetBoolField  (TEXT("is_deleted"),     State->IsDeleted());
                FileData->SetBoolField  (TEXT("is_source_controlled"), State->IsSourceControlled());
                FileData->SetBoolField  (TEXT("can_checkout"),   State->CanCheckout());
                FileData->SetStringField(TEXT("state_string"),   State->GetDisplayName().ToString());

                TArray<TSharedPtr<FJsonValue>> FArr;
                FArr.Add(MakeShared<FJsonValueObject>(FileData));
                Data->SetArrayField (TEXT("files"),      FArr);
                Data->SetNumberField(TEXT("file_count"), 1.0);
            }
        }
        else
        {
            Data->SetStringField(TEXT("note"), TEXT("Specify file_path to get status of a specific file."));
        }

        return SuccessWithData(Data);
    }));

    // checkout_file
    Router->Register(TEXT("checkout_file"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString FilePath = GetStr(Params, TEXT("file_path"), TEXT(""));
        if (FilePath.IsEmpty()) throw std::runtime_error("file_path is required");

        ISourceControlProvider& Provider = GetSCProvider();

        FString AbsPath = FPaths::IsRelative(FilePath)
            ? FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), FilePath)
            : FilePath;

        // Check out the file
        TSharedRef<FCheckOut> CheckoutOp = ISourceControlOperation::Create<FCheckOut>();
        ECommandResult::Type Result = Provider.Execute(CheckoutOp, AbsPath);

        const bool bOk = (Result == ECommandResult::Succeeded);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("file_path"), AbsPath);
        Data->SetBoolField  (TEXT("checked_out"), bOk);
        if (!bOk)
            Data->SetStringField(TEXT("error"), TEXT("Checkout failed. Check the Output Log for source control errors."));
        return SuccessWithData(Data);
    }));

    // revert_file
    Router->Register(TEXT("revert_file"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString FilePath = GetStr(Params, TEXT("file_path"), TEXT(""));
        if (FilePath.IsEmpty()) throw std::runtime_error("file_path is required");

        ISourceControlProvider& Provider = GetSCProvider();

        FString AbsPath = FPaths::IsRelative(FilePath)
            ? FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), FilePath)
            : FilePath;

        TSharedRef<FRevert> RevertOp = ISourceControlOperation::Create<FRevert>();
        ECommandResult::Type Result = Provider.Execute(RevertOp, AbsPath);

        const bool bOk = (Result == ECommandResult::Succeeded);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("file_path"), AbsPath);
        Data->SetBoolField  (TEXT("reverted"),  bOk);
        if (!bOk)
            Data->SetStringField(TEXT("error"), TEXT("Revert failed. Check the Output Log for source control errors."));
        return SuccessWithData(Data);
    }));

    // get_changelist
    Router->Register(TEXT("get_changelist"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ISourceControlModule& SCModule = ISourceControlModule::Get();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("source_control_enabled"), SCModule.IsEnabled());

        if (!SCModule.IsEnabled() || !SCModule.GetProvider().IsAvailable())
        {
            Data->SetStringField(TEXT("note"), TEXT("Source control is not enabled or available."));
            return SuccessWithData(Data);
        }

        ISourceControlProvider& Provider = SCModule.GetProvider();

        // In UE 5.7, Provider.GetState(TArray&) overload is removed.
        // Return provider info and instruct user to query individual files via get_sc_status.
        Data->SetStringField(TEXT("provider"),  Provider.GetName().ToString());
        Data->SetStringField(TEXT("note"),
            TEXT("get_changelist: Bulk state enumeration API removed in UE 5.7. "
                 "Use get_sc_status with a specific file_path to query individual file states, "
                 "or use the Source Control panel (Window > Revision Control) in the editor."));
        Data->SetArrayField (TEXT("pending_files"), TArray<TSharedPtr<FJsonValue>>());
        Data->SetNumberField(TEXT("file_count"),    0.0);

        return SuccessWithData(Data);
    }));
}
