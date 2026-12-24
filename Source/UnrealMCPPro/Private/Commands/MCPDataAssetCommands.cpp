#include "Commands/MCPDataAssetCommands.h"
#include "MCPPropertyUtils.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/DataTable.h"
#include "Engine/DataAsset.h"
#include "Curves/CurveFloat.h"
#include "Curves/CurveVector.h"
#include "Curves/CurveLinearColor.h"
#include "Factories/DataTableFactory.h"
#include "Factories/DataAssetFactory.h"
#include "Factories/CurveFactory.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/StructOnScope.h"
#include "UObject/UnrealType.h"
#include "Misc/FileHelper.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "JsonObjectConverter.h"
#include <stdexcept>

void FMCPDataAssetCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_data_table
    Router->Register(TEXT("create_data_table"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName    = GetStr(Params, TEXT("asset_name"),  TEXT(""));
        const FString AssetPath    = GetStr(Params, TEXT("asset_path"),  TEXT("/Game/Data"));
        const FString RowStructPath = GetStr(Params, TEXT("row_struct"), TEXT(""));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        // Find row struct
        UScriptStruct* RowStruct = nullptr;
        if (!RowStructPath.IsEmpty())
        {
            RowStruct = FindObject<UScriptStruct>(nullptr, *RowStructPath);
            if (!RowStruct)
                RowStruct = LoadObject<UScriptStruct>(nullptr, *RowStructPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
            if (!RowStruct)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("Row struct not found: %s. Use /Script/Module.Struct (without the F) or the path of a struct asset. Nothing was created"), *RowStructPath)));
        }

        UDataTableFactory* Factory = NewObject<UDataTableFactory>();
        Factory->Struct = RowStruct; // May be null; editor will prompt

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateDT", "MCP Create Data Table"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UDataTable::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create DataTable: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        if (RowStruct)
            Data->SetStringField(TEXT("row_struct"), RowStruct->GetPathName());
        else
            Data->SetStringField(TEXT("note"), TEXT("No row_struct specified. The DataTable was created without a row structure. Set row_struct to a valid UScriptStruct path."));
        return SuccessWithData(Data);
    }));

    // add_data_table_row
    Router->Register(TEXT("add_data_table_row"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString TablePath = GetStr(Params, TEXT("table_path"), TEXT(""));
        const FString RowName   = GetStr(Params, TEXT("row_name"),   TEXT(""));
        const FString RowJson   = GetStr(Params, TEXT("row_data"),   TEXT("{}"));

        if (TablePath.IsEmpty()) throw std::runtime_error("table_path is required");
        if (RowName.IsEmpty())   throw std::runtime_error("row_name is required");

        UDataTable* Table = LoadObject<UDataTable>(nullptr, *TablePath);
        if (!Table)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("DataTable not found: %s"), *TablePath)));

        if (!Table->GetRowStruct())
            throw std::runtime_error("DataTable has no RowStruct defined. Set a row struct first.");

        const UScriptStruct* RowStruct = Table->GetRowStruct();
        TSharedPtr<FJsonObject> JsonObj;
        TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(RowJson.IsEmpty() ? FString(TEXT("{}")) : RowJson);
        if (!FJsonSerializer::Deserialize(Reader, JsonObj) || !JsonObj.IsValid())
            throw std::runtime_error("row_data is not a JSON object. Nothing was changed");

        // The converter passes over fields it does not know
        TArray<FString> Unknown, Known;
        for (TFieldIterator<FProperty> It(RowStruct); It; ++It) Known.Add(RowStruct->GetAuthoredNameForField(*It));
        for (const auto& Pair : JsonObj->Values)
        {
            const FString Key(*Pair.Key);
            if (!Known.ContainsByPredicate([&Key](const FString& K) { return K.Equals(Key, ESearchCase::IgnoreCase); })) Unknown.Add(Key);
        }
        if (Unknown.Num())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s has no field %s. It has: %s. Nothing was changed"),
                *RowStruct->GetName(), *FString::Join(Unknown, TEXT(", ")), *FString::Join(Known, TEXT(", ")))));

        const FString Problem = MCPPropertyUtils::JsonProblem(RowStruct, JsonObj);
        if (!Problem.IsEmpty()) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("row_data: %s. Nothing was changed"), *Problem)));

        // Start from the row that is there: AddRow() deletes it, and fields that were not given would fall back to defaults
        FStructOnScope Row(RowStruct);
        const uint8* const* Old = Table->GetRowMap().Find(FName(*RowName));
        const bool bUpdated = Old && *Old;
        if (bUpdated) RowStruct->CopyScriptStruct(Row.GetStructMemory(), *Old);

        FText Reason;
        if (!FJsonObjectConverter::JsonObjectToUStruct(JsonObj.ToSharedRef(), RowStruct, Row.GetStructMemory(), 0, 0, false, &Reason))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("row_data does not fit %s: %s. Nothing was changed"), *RowStruct->GetName(), *Reason.ToString())));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddDTRow", "MCP Add Data Table Row"));
        Table->Modify();
        Table->AddRow(FName(*RowName), *reinterpret_cast<const FTableRowBase*>(Row.GetStructMemory()));
        Table->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("table_path"),  TablePath);
        Data->SetStringField(TEXT("row_name"),    RowName);
        Data->SetBoolField  (TEXT("updated_existing_row"), bUpdated);
        Data->SetNumberField(TEXT("total_rows"),  (double)Table->GetRowMap().Num());
        return SuccessWithData(Data);
    }));

    // get_data_table
    Router->Register(TEXT("get_data_table"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString TablePath  = GetStr(Params, TEXT("table_path"), TEXT(""));
        const FString RowFilter  = GetStr(Params, TEXT("row_name"),   TEXT(""));

        if (TablePath.IsEmpty()) throw std::runtime_error("table_path is required");

        UDataTable* Table = LoadObject<UDataTable>(nullptr, *TablePath);
        if (!Table)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("DataTable not found: %s"), *TablePath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("table_path"),  TablePath);
        Data->SetStringField(TEXT("table_name"),  Table->GetName());
        if (Table->GetRowStruct())
            Data->SetStringField(TEXT("row_struct"), Table->GetRowStruct()->GetPathName());

        const TMap<FName, uint8*>& RowMap = Table->GetRowMap();
        Data->SetNumberField(TEXT("row_count"), (double)RowMap.Num());

        // Export rows as JSON using the built-in DataTable export
        TArray<TSharedPtr<FJsonValue>> RowArr;
        const int32 MaxRows = GetInt(Params, TEXT("max_rows"), 100);
        int32 Count = 0;

        for (auto& RowPair : RowMap)
        {
            if (!RowFilter.IsEmpty() && RowPair.Key.ToString() != RowFilter) continue;
            if (Count++ >= MaxRows) break;

            TSharedPtr<FJsonObject> RowObj = MakeShared<FJsonObject>();
            RowObj->SetStringField(TEXT("row_name"), RowPair.Key.ToString());

            // Export struct to JSON
            if (Table->GetRowStruct())
            {
                TSharedPtr<FJsonObject> RowData = MakeShared<FJsonObject>();
                FJsonObjectConverter::UStructToJsonObject(Table->GetRowStruct(), RowPair.Value, RowData.ToSharedRef(), 0, 0);
                RowObj->SetObjectField(TEXT("data"), RowData);
            }

            RowArr.Add(MakeShared<FJsonValueObject>(RowObj));
        }

        Data->SetArrayField(TEXT("rows"), RowArr);
        return SuccessWithData(Data);
    }));

    // create_data_asset
    Router->Register(TEXT("create_data_asset"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName      = GetStr(Params, TEXT("asset_name"),   TEXT(""));
        const FString AssetPath      = GetStr(Params, TEXT("asset_path"),   TEXT("/Game/Data"));
        const FString DataAssetClass = GetStr(Params, TEXT("asset_class"),  TEXT("PrimaryDataAsset"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        // An asset of an abstract class is empty after saving, and so is not saved at all
        UClass* DAClass = MCPPropertyUtils::RequireClass(DataAssetClass, UDataAsset::StaticClass());
        if (DAClass->HasAnyClassFlags(CLASS_Abstract))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("%s is abstract, so an asset of it cannot be saved. Pass a class derived from it: a C++ class (/Script/Module.Class) or a Blueprint based on PrimaryDataAsset"),
                *DAClass->GetName())));

        UDataAssetFactory* Factory = NewObject<UDataAssetFactory>();
        Factory->DataAssetClass = DAClass;

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateDataAsset", "MCP Create Data Asset"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(DAClass, AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create DataAsset: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),  AssetName);
        Data->SetStringField(TEXT("asset_path"),  NewAsset->GetPathName());
        Data->SetStringField(TEXT("asset_class"), NewAsset->GetClass()->GetPathName());
        return SuccessWithData(Data);
    }));

    // create_curve
    Router->Register(TEXT("create_curve"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName  = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath  = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Curves"));
        const FString CurveType  = GetStr(Params, TEXT("curve_type"), TEXT("Float"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        UClass* CurveClass = nullptr;
        UFactory* CurveFactory = nullptr;

        if (CurveType == TEXT("Float"))
        {
            CurveClass = UCurveFloat::StaticClass();
            UCurveFloatFactory* F = NewObject<UCurveFloatFactory>();
            CurveFactory = F;
        }
        else if (CurveType == TEXT("Vector"))
        {
            CurveClass = UCurveVector::StaticClass();
            UCurveVectorFactory* F = NewObject<UCurveVectorFactory>();
            CurveFactory = F;
        }
        else if (CurveType == TEXT("LinearColor") || CurveType == TEXT("Color"))
        {
            CurveClass = UCurveLinearColor::StaticClass();
            UCurveLinearColorFactory* F = NewObject<UCurveLinearColorFactory>();
            CurveFactory = F;
        }
        else
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown curve type: %s. Valid: Float, Vector, LinearColor"), *CurveType)));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateCurve", "MCP Create Curve"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(CurveClass, AssetName, AssetPath, CurveFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create Curve asset: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        Data->SetStringField(TEXT("curve_type"), CurveType);
        return SuccessWithData(Data);
    }));
}
