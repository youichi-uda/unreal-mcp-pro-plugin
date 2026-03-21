#include "Commands/MCPUICommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Widget.h"
#include "Components/TextBlock.h"
#include "Components/Button.h"
#include "Components/Image.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "AssetToolsModule.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "WidgetBlueprint.h"

void FMCPUICommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // create_widget_blueprint
    Router->Register(TEXT("create_widget_blueprint"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/UI"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        // Find WidgetBlueprint factory
        UFactory* WBFactory = nullptr;
        for (UFactory* Factory : AssetTools.GetNewAssetFactories())
        {
            if (Factory && Factory->GetSupportedClass() &&
                Factory->GetSupportedClass()->IsChildOf(UWidgetBlueprint::StaticClass()))
            {
                WBFactory = Factory;
                break;
            }
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateWidgetBP", "MCP Create Widget Blueprint"));
        UObject* NewAsset = AssetTools.CreateAsset(AssetName, AssetPath, UWidgetBlueprint::StaticClass(), WBFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create Widget Blueprint: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        return SuccessWithData(Data);
    }));

    // add_widget_child
    Router->Register(TEXT("add_widget_child"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString WidgetPath  = GetStr(Params, TEXT("widget_path"), TEXT(""));
        const FString WidgetType  = GetStr(Params, TEXT("widget_type"), TEXT("TextBlock"));
        const FString WidgetName  = GetStr(Params, TEXT("widget_name"), TEXT(""));

        if (WidgetPath.IsEmpty()) throw std::runtime_error("widget_path is required");

        UWidgetBlueprint* WB = LoadObject<UWidgetBlueprint>(nullptr, *WidgetPath);
        if (!WB)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget Blueprint not found: %s"), *WidgetPath)));

        UWidgetTree* Tree = WB->WidgetTree;
        if (!Tree)
            throw std::runtime_error("Widget Blueprint has no WidgetTree");

        // Determine widget class
        UClass* WidgetClass = nullptr;
        if      (WidgetType == TEXT("TextBlock"))   WidgetClass = UTextBlock::StaticClass();
        else if (WidgetType == TEXT("Button"))       WidgetClass = UButton::StaticClass();
        else if (WidgetType == TEXT("Image"))        WidgetClass = UImage::StaticClass();
        else if (WidgetType == TEXT("CanvasPanel"))  WidgetClass = UCanvasPanel::StaticClass();
        else
        {
            WidgetClass = FindObject<UClass>(nullptr, *WidgetType);
            if (!WidgetClass)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown widget type: %s"), *WidgetType)));
        }

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddWidgetChild", "MCP Add Widget Child"));
        WB->Modify();

        FName NewName = WidgetName.IsEmpty() ? FName(*WidgetType) : FName(*WidgetName);
        UWidget* NewWidget = Tree->ConstructWidget<UWidget>(WidgetClass, NewName);
        if (!NewWidget)
            throw std::runtime_error("Failed to construct widget");

        // Attach to root canvas panel if root is a panel
        UCanvasPanel* Canvas = Cast<UCanvasPanel>(Tree->RootWidget);
        if (Canvas)
        {
            Canvas->AddChild(NewWidget);
        }
        else if (!Tree->RootWidget)
        {
            Tree->RootWidget = NewWidget;
        }

        WB->MarkPackageDirty();
        FKismetEditorUtilities::CompileBlueprint(WB);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("widget_name"), NewWidget->GetName());
        Data->SetStringField(TEXT("widget_type"), WidgetType);
        Data->SetStringField(TEXT("widget_path"), WidgetPath);
        return SuccessWithData(Data);
    }));

    // set_widget_property
    Router->Register(TEXT("set_widget_property"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString WidgetPath  = GetStr(Params, TEXT("widget_path"), TEXT(""));
        const FString WidgetName  = GetStr(Params, TEXT("widget_name"), TEXT(""));
        const FString PropName    = GetStr(Params, TEXT("property"),    TEXT(""));
        const FString PropValue   = GetStr(Params, TEXT("value"),       TEXT(""));

        if (WidgetPath.IsEmpty())  throw std::runtime_error("widget_path is required");
        if (WidgetName.IsEmpty())  throw std::runtime_error("widget_name is required");
        if (PropName.IsEmpty())    throw std::runtime_error("property is required");

        UWidgetBlueprint* WB = LoadObject<UWidgetBlueprint>(nullptr, *WidgetPath);
        if (!WB)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget Blueprint not found: %s"), *WidgetPath)));

        UWidgetTree* Tree = WB->WidgetTree;
        if (!Tree) throw std::runtime_error("Widget Blueprint has no WidgetTree");

        UWidget* TargetWidget = Tree->FindWidget(FName(*WidgetName));
        if (!TargetWidget)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget not found: %s"), *WidgetName)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetWidgetProp", "MCP Set Widget Property"));
        TargetWidget->Modify();

        // Handle common properties
        if (UTextBlock* TB = Cast<UTextBlock>(TargetWidget))
        {
            if (PropName == TEXT("text") || PropName == TEXT("Text"))
            {
                TB->SetText(FText::FromString(PropValue));
            }
            else if (PropName == TEXT("font_size"))
            {
                FSlateFontInfo FontInfo = TB->GetFont();
                FontInfo.Size = FCString::Atoi(*PropValue);
                TB->SetFont(FontInfo);
            }
        }
        else if (UImage* Img = Cast<UImage>(TargetWidget))
        {
            if (PropName == TEXT("color_r") || PropName == TEXT("color_g") || PropName == TEXT("color_b") || PropName == TEXT("color_a"))
            {
                FLinearColor Col = Img->GetColorAndOpacity();
                if (PropName == TEXT("color_r")) Col.R = FCString::Atof(*PropValue);
                if (PropName == TEXT("color_g")) Col.G = FCString::Atof(*PropValue);
                if (PropName == TEXT("color_b")) Col.B = FCString::Atof(*PropValue);
                if (PropName == TEXT("color_a")) Col.A = FCString::Atof(*PropValue);
                Img->SetColorAndOpacity(Col);
            }
        }
        else
        {
            // Generic property via reflection
            FProperty* Prop = TargetWidget->GetClass()->FindPropertyByName(FName(*PropName));
            if (!Prop)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Property '%s' not found on widget class %s"), *PropName, *TargetWidget->GetClass()->GetName())));
            // Note: generic string-to-property import requires ImportText
            Prop->ImportText_Direct(*PropValue, Prop->ContainerPtrToValuePtr<void>(TargetWidget), TargetWidget, PPF_None);
        }

        WB->MarkPackageDirty();
        FKismetEditorUtilities::CompileBlueprint(WB);

        return Success(FString::Printf(TEXT("Property '%s' set on widget '%s'"), *PropName, *WidgetName));
    }));

    // set_widget_binding
    Router->Register(TEXT("set_widget_binding"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> R = MakeShared<FJsonObject>();
        R->SetBoolField(TEXT("success"), false);
        R->SetStringField(TEXT("error"), TEXT("set_widget_binding: Widget property bindings require creating Blueprint function nodes in the widget graph editor (UMG). Use the Widget Blueprint editor 'Bind' button or Python: unreal.WidgetBlueprintLibrary."));
        return R;
    }));

    // get_widget_info
    Router->Register(TEXT("get_widget_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString WidgetPath = GetStr(Params, TEXT("widget_path"), TEXT(""));
        if (WidgetPath.IsEmpty()) throw std::runtime_error("widget_path is required");

        UWidgetBlueprint* WB = LoadObject<UWidgetBlueprint>(nullptr, *WidgetPath);
        if (!WB)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget Blueprint not found: %s"), *WidgetPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_path"),   WidgetPath);
        Data->SetStringField(TEXT("asset_name"),   WB->GetName());
        Data->SetStringField(TEXT("parent_class"), WB->ParentClass ? WB->ParentClass->GetName() : TEXT("UserWidget"));

        // Enumerate widgets in the tree
        UWidgetTree* Tree = WB->WidgetTree;
        TArray<TSharedPtr<FJsonValue>> WidgetArr;
        if (Tree)
        {
            Tree->ForEachWidget([&](UWidget* Widget)
            {
                if (!Widget) return;
                TSharedPtr<FJsonObject> W = MakeShared<FJsonObject>();
                W->SetStringField(TEXT("name"),  Widget->GetName());
                W->SetStringField(TEXT("class"), Widget->GetClass()->GetName());
                W->SetBoolField  (TEXT("is_visible"), Widget->GetIsEnabled());

                // Parent info
                UWidget* Parent = Widget->GetParent();
                if (Parent)
                    W->SetStringField(TEXT("parent"), Parent->GetName());

                WidgetArr.Add(MakeShared<FJsonValueObject>(W));
            });
        }

        Data->SetArrayField (TEXT("widgets"),      WidgetArr);
        Data->SetNumberField(TEXT("widget_count"), (double)WidgetArr.Num());

        if (Tree && Tree->RootWidget)
            Data->SetStringField(TEXT("root_widget"), Tree->RootWidget->GetName());

        return SuccessWithData(Data);
    }));
}
