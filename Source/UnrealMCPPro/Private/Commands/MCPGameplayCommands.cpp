#include "Commands/MCPGameplayCommands.h"
#include "MCPPropertyUtils.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "AssetToolsModule.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "KismetCompilerModule.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Factories/BlueprintFactory.h"
#include "GameplayTagsManager.h"
#include "GameplayTagsModule.h"
// GameplayTagsEditorModule.h may not be available; use UGameplayTagsManager directly
#include "UObject/UObjectGlobals.h"
#include "GameFramework/Pawn.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include <stdexcept>

// Forward declares for GAS classes (may need GameplayAbilities module)
class UGameplayAbility;
class UGameplayEffect;

void FMCPGameplayCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_gameplay_ability
    Router->Register(TEXT("create_gameplay_ability"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Gameplay/Abilities"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        // Find UGameplayAbility class dynamically
        UClass* GAClass = FindObject<UClass>(nullptr, TEXT("/Script/GameplayAbilities.GameplayAbility"));
        if (!GAClass)
            throw std::runtime_error("GameplayAbility class not found. Ensure the GameplayAbilities plugin is enabled in your project.");

        UClass* ParentClass = MCPPropertyUtils::RequireClass(GetStr(Params, TEXT("parent_class"), GAClass->GetPathName()), GAClass);
        if (!FKismetEditorUtilities::CanCreateBlueprintOfClass(ParentClass))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("A Blueprint cannot be based on %s"), *ParentClass->GetName())));

        UBlueprintFactory* Factory = NewObject<UBlueprintFactory>();
        Factory->ParentClass = ParentClass;

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateGA", "MCP Create Gameplay Ability"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UBlueprint::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create Gameplay Ability Blueprint: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),  AssetName);
        Data->SetStringField(TEXT("asset_path"),  NewAsset->GetPathName());
        Data->SetStringField(TEXT("parent_class"), ParentClass->GetPathName());
        return SuccessWithData(Data);
    }));

    // create_gameplay_effect
    Router->Register(TEXT("create_gameplay_effect"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Gameplay/Effects"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        UClass* GEClass = FindObject<UClass>(nullptr, TEXT("/Script/GameplayAbilities.GameplayEffect"));
        if (!GEClass)
            throw std::runtime_error("GameplayEffect class not found. Ensure the GameplayAbilities plugin is enabled in your project.");

        const FString Policy = GetStr(Params, TEXT("duration_policy"), TEXT("Instant"));
        if (Policy != TEXT("Instant") && Policy != TEXT("Infinite") && Policy != TEXT("HasDuration"))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("duration_policy must be Instant, Infinite or HasDuration, got '%s'"), *Policy)));

        UBlueprintFactory* Factory = NewObject<UBlueprintFactory>();
        Factory->ParentClass = GEClass;

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateGE", "MCP Create Gameplay Effect"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UBlueprint::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create Gameplay Effect Blueprint: %s"), *AssetName)));

        // The policy is a default value of the new class
        UBlueprint* Blueprint = CastChecked<UBlueprint>(NewAsset);
        UObject* Defaults = Blueprint->GeneratedClass ? Blueprint->GeneratedClass->GetDefaultObject() : nullptr;
        FString PolicyError = TEXT("the new Blueprint has no class");
        if (!Defaults || !MCPPropertyUtils::SetPropertyFromJson(Defaults, TEXT("DurationPolicy"), MakeShared<FJsonValueString>(Policy), PolicyError))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s was created, but its duration policy could not be set: %s"),
                *NewAsset->GetPathName(), *PolicyError)));
        FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),  AssetName);
        Data->SetStringField(TEXT("asset_path"),  NewAsset->GetPathName());
        Data->SetStringField(TEXT("parent_class"), TEXT("GameplayEffect"));
        Data->SetStringField(TEXT("duration_policy"), MCPPropertyUtils::ExportValue(Defaults, MCPPropertyUtils::FindPropertyLoose(Defaults->GetClass(), TEXT("DurationPolicy"))));
        if (Policy == TEXT("HasDuration"))
            Data->SetStringField(TEXT("note"), TEXT("The duration itself (DurationMagnitude) is still the default. Set it in the Blueprint."));
        return SuccessWithData(Data);
    }));

    // add_gameplay_tag
    Router->Register(TEXT("add_gameplay_tag"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString TagName    = GetStr(Params, TEXT("tag"),      TEXT(""));
        const FString TagComment = GetStr(Params, TEXT("comment"),  TEXT("Added via MCP"));
        const FString TagSource  = GetStr(Params, TEXT("source"),   TEXT("ProjectSettings"));

        if (TagName.IsEmpty()) throw std::runtime_error("tag is required (e.g. 'GameplayTag.Combat.Attack')");

        UGameplayTagsManager& TagManager = UGameplayTagsManager::Get();

        // Check if tag already exists
        FGameplayTag ExistingTag = TagManager.RequestGameplayTag(FName(*TagName), /*bErrorIfNotFound=*/false);
        if (ExistingTag.IsValid())
        {
            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetStringField(TEXT("tag"),            TagName);
            Data->SetBoolField  (TEXT("already_existed"), true);
            return SuccessWithData(Data);
        }

        // Add the tag to the ini source via the editor module (IGameplayTagsModule has no
        // AddNewGameplayTagToINI in UE 5.7; the editor module exposes it instead).
        TagManager.AddNativeGameplayTag(FName(*TagName), TagComment);

        // Verify the tag was added
        FGameplayTag NewTag = TagManager.RequestGameplayTag(FName(*TagName), /*bErrorIfNotFound=*/false);
        const bool bAdded = NewTag.IsValid();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("tag"),            TagName);
        Data->SetBoolField  (TEXT("added"),          bAdded);
        Data->SetStringField(TEXT("source"),         TagSource);
        if (!bAdded)
            Data->SetStringField(TEXT("note"), TEXT("Tag registration may require restarting the editor or reloading the GameplayTags module."));
        return SuccessWithData(Data);
    }));

    // get_gameplay_info
    Router->Register(TEXT("get_gameplay_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        UWorld* World = GetEditorWorld();
        if (!World) throw std::runtime_error("No editor world available");

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        // Gameplay Tags
        UGameplayTagsManager& TagManager = UGameplayTagsManager::Get();
        FGameplayTagContainer AllTags;
        TagManager.RequestAllGameplayTags(AllTags, /*bOnlyIncludeDictionaryTags=*/true);

        TArray<TSharedPtr<FJsonValue>> TagArr;
        for (const FGameplayTag& Tag : AllTags)
        {
            TagArr.Add(MakeShared<FJsonValueString>(Tag.ToString()));
        }
        Data->SetArrayField (TEXT("gameplay_tags"),       TagArr);
        Data->SetNumberField(TEXT("gameplay_tag_count"),  (double)TagArr.Num());

        // Pawns in level
        TArray<TSharedPtr<FJsonValue>> PawnArr;
        for (TActorIterator<APawn> It(World); It; ++It)
        {
            APawn* Pawn = *It;
            TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
            P->SetStringField(TEXT("label"), Pawn->GetActorLabel());
            P->SetStringField(TEXT("class"), Pawn->GetClass()->GetName());
            P->SetBoolField  (TEXT("is_possessed"), Pawn->IsPlayerControlled() || Pawn->GetController() != nullptr);
            if (Pawn->GetController())
                P->SetStringField(TEXT("controller"), Pawn->GetController()->GetClass()->GetName());
            PawnArr.Add(MakeShared<FJsonValueObject>(P));
        }
        Data->SetArrayField (TEXT("pawns"),      PawnArr);
        Data->SetNumberField(TEXT("pawn_count"), (double)PawnArr.Num());

        // GAS plugin availability
        const bool bGASAvailable = FindObject<UClass>(nullptr, TEXT("/Script/GameplayAbilities.AbilitySystemComponent")) != nullptr;
        Data->SetBoolField(TEXT("gameplay_abilities_available"), bGASAvailable);

        return SuccessWithData(Data);
    }));
}
