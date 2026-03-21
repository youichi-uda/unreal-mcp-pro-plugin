#include "Commands/MCPUndoCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "Engine/Engine.h"
#include <stdexcept>

void FMCPUndoCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // undo
    // -------------------------------------------------------------------------
    Router->Register(TEXT("undo"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor not available");

        const bool bSuccess = GEditor->UndoTransaction();
        if (!bSuccess) throw std::runtime_error("Nothing to undo or undo failed");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("undone"), true);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // redo
    // -------------------------------------------------------------------------
    Router->Register(TEXT("redo"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor not available");

        const bool bSuccess = GEditor->RedoTransaction();
        if (!bSuccess) throw std::runtime_error("Nothing to redo or redo failed");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField(TEXT("redone"), true);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_undo_history
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_undo_history"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        if (!GEditor) throw std::runtime_error("GEditor not available");

        const int32 MaxCount = GetInt(Params, TEXT("count"), 20);

        TArray<TSharedPtr<FJsonValue>> HistoryArr;

        // Access the transaction buffer via GEditor's transaction system
        UTransBuffer* TransBuffer = Cast<UTransBuffer>(GEditor->Trans);
        if (TransBuffer)
        {
            // UndoCount on UTransBuffer is the number of undoable transactions
            // Redo count = number of transactions that have been undone (UTransBuffer::UndoCount data member)
            const int32 TotalQueue = TransBuffer->GetQueueLength();
            const int32 NumRedos   = TransBuffer->UndoCount;    // public data member
            const int32 NumUndos   = TotalQueue - NumRedos;

            // Build undo stack (most recent = index TotalQueue-1-NumRedos)
            const int32 UndoLimit = FMath::Min(NumUndos, MaxCount);
            for (int32 i = 0; i < UndoLimit; ++i)
            {
                // Most-recent undoable transaction is at index (TotalQueue - NumRedos - 1 - i)
                const int32 QueueIdx = TotalQueue - NumRedos - 1 - i;
                const FTransaction* Trans = TransBuffer->GetTransaction(QueueIdx);
                if (!Trans) continue;

                TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
                Entry->SetStringField(TEXT("title"), Trans->GetTitle().ToString());
                Entry->SetStringField(TEXT("type"),  TEXT("undo"));
                Entry->SetNumberField(TEXT("index"),  (double)i);
                HistoryArr.Add(MakeShared<FJsonValueObject>(Entry));
            }

            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetArrayField (TEXT("history"),    HistoryArr);
            Data->SetNumberField(TEXT("undo_count"), (double)NumUndos);
            Data->SetNumberField(TEXT("redo_count"), (double)NumRedos);
            Data->SetNumberField(TEXT("count"),      (double)HistoryArr.Num());
            return SuccessWithData(Data);
        }

        // Fallback if TransBuffer is not a UTransBuffer
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("history"),    HistoryArr);
        Data->SetStringField(TEXT("note"),       TEXT("Transaction buffer is not a UTransBuffer; history unavailable."));
        Data->SetNumberField(TEXT("count"),      0.0);
        return SuccessWithData(Data);
    }));
}
