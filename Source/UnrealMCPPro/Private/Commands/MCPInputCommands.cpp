#include "Commands/MCPInputCommands.h"
#include "MCPPropertyUtils.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "EnhancedInputSubsystems.h"
#include "GameFramework/InputSettings.h"
#include "EnhancedInputLibrary.h"
#include "InputTriggers.h"

void FMCPInputCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_input_action
    Router->Register(TEXT("create_input_action"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName  = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath  = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Input"));
        const FString ValueType  = GetStr(Params, TEXT("value_type"), TEXT("Axis1D"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        // Find InputAction factory
        UFactory* IAFactory = nullptr;
        for (UFactory* Factory : AssetTools.GetNewAssetFactories())
        {
            if (Factory && Factory->GetSupportedClass() == UInputAction::StaticClass())
            {
                IAFactory = Factory;
                break;
            }
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateInputAction", "MCP Create Input Action"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UInputAction::StaticClass(), AssetName, AssetPath, IAFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create InputAction: %s"), *AssetName)));

        // Set the value type
        UInputAction* IA = Cast<UInputAction>(NewAsset);
        if (IA)
        {
            if      (ValueType == TEXT("Boolean") || ValueType == TEXT("Digital"))
                IA->ValueType = EInputActionValueType::Boolean;
            else if (ValueType == TEXT("Axis1D")  || ValueType == TEXT("Float"))
                IA->ValueType = EInputActionValueType::Axis1D;
            else if (ValueType == TEXT("Axis2D")  || ValueType == TEXT("Vector2D"))
                IA->ValueType = EInputActionValueType::Axis2D;
            else if (ValueType == TEXT("Axis3D")  || ValueType == TEXT("Vector"))
                IA->ValueType = EInputActionValueType::Axis3D;
            IA->MarkPackageDirty();
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        Data->SetStringField(TEXT("value_type"), ValueType);
        return SuccessWithData(Data);
    }));

    // create_input_mapping_context
    Router->Register(TEXT("create_input_mapping_context"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Input"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        UFactory* IMCFactory = nullptr;
        for (UFactory* Factory : AssetTools.GetNewAssetFactories())
        {
            if (Factory && Factory->GetSupportedClass() == UInputMappingContext::StaticClass())
            {
                IMCFactory = Factory;
                break;
            }
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateIMC", "MCP Create Input Mapping Context"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UInputMappingContext::StaticClass(), AssetName, AssetPath, IMCFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create InputMappingContext: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        return SuccessWithData(Data);
    }));

    // add_action_mapping
    Router->Register(TEXT("add_action_mapping"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString IMCPath    = GetStr(Params, TEXT("context_path"), TEXT(""));
        const FString ActionPath = GetStr(Params, TEXT("action_path"),  TEXT(""));
        const FString KeyName    = GetStr(Params, TEXT("key"),          TEXT(""));

        if (IMCPath.IsEmpty())    throw std::runtime_error("context_path is required");
        if (ActionPath.IsEmpty()) throw std::runtime_error("action_path is required");
        if (KeyName.IsEmpty())    throw std::runtime_error("key is required");

        UInputMappingContext* IMC = LoadObject<UInputMappingContext>(nullptr, *IMCPath);
        if (!IMC)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("InputMappingContext not found: %s"), *IMCPath)));

        UInputAction* IA = LoadObject<UInputAction>(nullptr, *ActionPath);
        if (!IA)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("InputAction not found: %s"), *ActionPath)));

        FKey KeyObj(*KeyName);
        if (!KeyObj.IsValid())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Invalid key name: %s. Use FKey names like 'W', 'Gamepad_LeftX', etc."), *KeyName)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddActionMapping", "MCP Add Action Mapping"));
        IMC->Modify();

        IMC->MapKey(IA, KeyObj);
        IMC->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("context_path"), IMCPath);
        Data->SetStringField(TEXT("action_path"),  ActionPath);
        Data->SetStringField(TEXT("key"),          KeyName);
        return SuccessWithData(Data);
    }));

    // set_input_trigger
    Router->Register(TEXT("set_input_trigger"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString IMCPath     = GetStr(Params, TEXT("context_path"));
        const FString ActionPath  = GetStr(Params, TEXT("action_path"));
        const FString TriggerType = GetStr(Params, TEXT("trigger_type"));
        const FString KeyName     = GetStr(Params, TEXT("key"));
        const bool bReplace       = GetBool(Params, TEXT("replace"), true);

        if (IMCPath.IsEmpty())    throw std::runtime_error("context_path is required");
        if (ActionPath.IsEmpty()) throw std::runtime_error("action_path is required");

        UInputMappingContext* IMC = LoadObject<UInputMappingContext>(nullptr, *IMCPath);
        if (!IMC) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("InputMappingContext not found: %s"), *IMCPath)));
        UInputAction* IA = LoadObject<UInputAction>(nullptr, *ActionPath);
        if (!IA) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("InputAction not found: %s"), *ActionPath)));

        UClass* TriggerClass = nullptr;
        if      (TriggerType == TEXT("Down"))           TriggerClass = UInputTriggerDown::StaticClass();
        else if (TriggerType == TEXT("Pressed"))        TriggerClass = UInputTriggerPressed::StaticClass();
        else if (TriggerType == TEXT("Released"))       TriggerClass = UInputTriggerReleased::StaticClass();
        else if (TriggerType == TEXT("Hold"))           TriggerClass = UInputTriggerHold::StaticClass();
        else if (TriggerType == TEXT("HoldAndRelease")) TriggerClass = UInputTriggerHoldAndRelease::StaticClass();
        else if (TriggerType == TEXT("Tap"))            TriggerClass = UInputTriggerTap::StaticClass();
        else if (TriggerType == TEXT("Pulse"))          TriggerClass = UInputTriggerPulse::StaticClass();
        else throw std::runtime_error("trigger_type must be Down, Pressed, Released, Hold, HoldAndRelease, Tap or Pulse");

        FKey FilterKey;
        if (!KeyName.IsEmpty())
        {
            FilterKey = FKey(*KeyName);
            if (!FilterKey.IsValid())
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Invalid key name: %s"), *KeyName)));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetInputTrigger", "MCP Set Input Trigger"));
        IMC->Modify();

        TArray<TSharedPtr<FJsonValue>> ChangedKeys;
        const int32 Num = IMC->GetMappings().Num();
        for (int32 i = 0; i < Num; ++i)
        {
            FEnhancedActionKeyMapping& Mapping = IMC->GetMapping(i);
            if (Mapping.Action != IA) continue;
            if (FilterKey.IsValid() && Mapping.Key != FilterKey) continue;

            UInputTrigger* Trigger = NewObject<UInputTrigger>(IMC, TriggerClass, NAME_None, RF_Transactional);
            if (UInputTriggerHold* Hold = Cast<UInputTriggerHold>(Trigger))
            {
                if (HasParam(Params, TEXT("hold_time"))) Hold->HoldTimeThreshold = GetFloat(Params, TEXT("hold_time"));
            }
            else if (UInputTriggerHoldAndRelease* HR = Cast<UInputTriggerHoldAndRelease>(Trigger))
            {
                if (HasParam(Params, TEXT("hold_time"))) HR->HoldTimeThreshold = GetFloat(Params, TEXT("hold_time"));
            }
            else if (UInputTriggerTap* Tap = Cast<UInputTriggerTap>(Trigger))
            {
                if (HasParam(Params, TEXT("tap_time"))) Tap->TapReleaseTimeThreshold = GetFloat(Params, TEXT("tap_time"));
            }
            else if (UInputTriggerPulse* Pulse = Cast<UInputTriggerPulse>(Trigger))
            {
                if (HasParam(Params, TEXT("interval"))) Pulse->Interval = GetFloat(Params, TEXT("interval"));
            }

            if (bReplace) Mapping.Triggers.Reset();
            Mapping.Triggers.Add(Trigger);
            ChangedKeys.Add(MakeShared<FJsonValueString>(Mapping.Key.ToString()));
        }

        if (ChangedKeys.Num() == 0)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("No mapping of %s%s in %s. Add one with add_action_mapping first."),
                *IA->GetName(), KeyName.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" on key %s"), *KeyName), *IMC->GetName())));

        IMC->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("context"),      IMC->GetPathName());
        Data->SetStringField(TEXT("action"),       IA->GetPathName());
        Data->SetStringField(TEXT("trigger_type"), TriggerType);
        Data->SetBoolField  (TEXT("replaced"),     bReplace);
        Data->SetArrayField (TEXT("mappings_changed"), ChangedKeys);
        return SuccessWithData(Data);
    }));

    // get_input_info
    Router->Register(TEXT("get_input_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        // Report Enhanced Input assets from the Asset Registry
        IAssetRegistry& AR = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

        // Input Actions
        TArray<FAssetData> IAAssets;
        AR.GetAssetsByClass(UInputAction::StaticClass()->GetClassPathName(), IAAssets, /*bSearchSubClasses=*/true);

        TArray<TSharedPtr<FJsonValue>> IAArr;
        for (const FAssetData& Asset : IAAssets)
        {
            TSharedPtr<FJsonObject> E = MakeShared<FJsonObject>();
            E->SetStringField(TEXT("name"), Asset.AssetName.ToString());
            E->SetStringField(TEXT("path"), Asset.GetObjectPathString());
            IAArr.Add(MakeShared<FJsonValueObject>(E));
        }
        Data->SetArrayField (TEXT("input_actions"),       IAArr);
        Data->SetNumberField(TEXT("input_action_count"),  (double)IAArr.Num());

        // Input Mapping Contexts
        TArray<FAssetData> IMCAssets;
        AR.GetAssetsByClass(UInputMappingContext::StaticClass()->GetClassPathName(), IMCAssets, true);

        TArray<TSharedPtr<FJsonValue>> IMCArr;
        for (const FAssetData& Asset : IMCAssets)
        {
            TSharedPtr<FJsonObject> E = MakeShared<FJsonObject>();
            E->SetStringField(TEXT("name"), Asset.AssetName.ToString());
            E->SetStringField(TEXT("path"), Asset.GetObjectPathString());

            // Load and enumerate mappings
            UInputMappingContext* IMC = Cast<UInputMappingContext>(Asset.GetAsset());
            if (IMC)
            {
                TArray<TSharedPtr<FJsonValue>> MappingArr;
                for (const FEnhancedActionKeyMapping& Mapping : IMC->GetMappings())
                {
                    TSharedPtr<FJsonObject> M = MakeShared<FJsonObject>();
                    if (Mapping.Action)
                        M->SetStringField(TEXT("action"), Mapping.Action->GetName());
                    M->SetStringField(TEXT("key"), Mapping.Key.ToString());
                    MappingArr.Add(MakeShared<FJsonValueObject>(M));
                }
                E->SetArrayField (TEXT("mappings"),       MappingArr);
                E->SetNumberField(TEXT("mapping_count"),  (double)MappingArr.Num());
            }
            IMCArr.Add(MakeShared<FJsonValueObject>(E));
        }
        Data->SetArrayField (TEXT("mapping_contexts"),      IMCArr);
        Data->SetNumberField(TEXT("mapping_context_count"), (double)IMCArr.Num());

        return SuccessWithData(Data);
    }));
}
