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
#include "WidgetBlueprintFactory.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/FieldPath.h"
#include "Components/PanelWidget.h"
#include "MCPPropertyUtils.h"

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

        UClass* ParentClass = MCPPropertyUtils::RequireClass(GetStr(Params, TEXT("parent_class"), TEXT("UserWidget")), UUserWidget::StaticClass());
        // The factory asks the same and answers with a dialog
        if (!FKismetEditorUtilities::CanCreateBlueprintOfClass(ParentClass))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("A Widget Blueprint cannot be based on %s"), *ParentClass->GetName())));
        UWidgetBlueprintFactory* WBFactory = NewObject<UWidgetBlueprintFactory>();
        WBFactory->ParentClass = ParentClass;

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateWidgetBP", "MCP Create Widget Blueprint"));
        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UWidgetBlueprint::StaticClass(), AssetName, AssetPath, WBFactory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create Widget Blueprint: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        if (const UBlueprint* BP = Cast<UBlueprint>(NewAsset))
            Data->SetStringField(TEXT("parent_class"), GetPathNameSafe(BP->ParentClass));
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
            if (!WidgetClass->IsChildOf(UWidget::StaticClass()) || WidgetClass->HasAnyClassFlags(CLASS_Abstract))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s is not a widget that can be placed"), *WidgetClass->GetName())));
        }

        // Where it goes: into the root. A first widget that is no panel gets a CanvasPanel around it, or the next
        // one would have no place to go.
        UPanelWidget* Panel = Cast<UPanelWidget>(Tree->RootWidget);
        if (Tree->RootWidget && !Panel)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("The root '%s' (%s) cannot hold other widgets. Nothing was added"),
                *Tree->RootWidget->GetName(), *Tree->RootWidget->GetClass()->GetName())));
        if (Panel && !Panel->CanAddMoreChildren())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("The root '%s' (%s) holds only one widget and has one. Nothing was added"),
                *Panel->GetName(), *Panel->GetClass()->GetName())));
        const FName NewName = MCPPropertyUtils::FreeObjectName(Tree, WidgetClass, WidgetName);

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddWidgetChild", "MCP Add Widget Child"));
        WB->Modify();
        Tree->SetFlags(RF_Transactional);
        Tree->Modify();

        UWidget* NewWidget = Tree->ConstructWidget<UWidget>(WidgetClass, NewName);
        if (!NewWidget)
            throw std::runtime_error("Failed to construct widget");
        // After it: the name made for the canvas could be the one that was asked for
        if (!Panel && !WidgetClass->IsChildOf(UPanelWidget::StaticClass()))
        {
            Panel = Tree->ConstructWidget<UPanelWidget>(UCanvasPanel::StaticClass(), MCPPropertyUtils::FreeObjectName(Tree, UCanvasPanel::StaticClass(), FString()));
            Tree->RootWidget = Panel;
        }

        if (Panel)
        {
            Panel->Modify();
            if (!Panel->AddChild(NewWidget))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' did not take the new widget"), *Panel->GetName())));
        }
        else
        {
            Tree->RootWidget = NewWidget;
        }

        // Each widget has an ID; the compiler gives them by itself only while the Blueprint has none at all
        if (WB->WidgetVariableNameToGuidMap.Num() > 0)
            for (const UWidget* Added : { Cast<UWidget>(Panel), NewWidget })
                if (Added && !WB->WidgetVariableNameToGuidMap.Contains(Added->GetFName()))
                    WB->OnVariableAdded(Added->GetFName());

        WB->MarkPackageDirty();
        FKismetEditorUtilities::CompileBlueprint(WB);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("widget_name"), NewWidget->GetName());
        Data->SetStringField(TEXT("widget_type"), WidgetType);
        Data->SetStringField(TEXT("parent"), Panel ? Panel->GetName() : TEXT("(root)"));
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
        const TSharedPtr<FJsonValue> Value = Params->TryGetField(TEXT("value"));

        if (WidgetPath.IsEmpty())  throw std::runtime_error("widget_path is required");
        if (WidgetName.IsEmpty())  throw std::runtime_error("widget_name is required");
        if (PropName.IsEmpty())    throw std::runtime_error("property is required");
        if (!Value.IsValid())      throw std::runtime_error("value is required");

        UWidgetBlueprint* WB = LoadObject<UWidgetBlueprint>(nullptr, *WidgetPath);
        if (!WB)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget Blueprint not found: %s"), *WidgetPath)));

        UWidgetTree* Tree = WB->WidgetTree;
        if (!Tree) throw std::runtime_error("Widget Blueprint has no WidgetTree");

        UWidget* TargetWidget = Tree->FindWidget(FName(*WidgetName));
        if (!TargetWidget)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget not found: %s"), *WidgetName)));

        auto Number = [&]() -> float
        {
            FString Text;
            double Num = 0;
            if (!Value->TryGetString(Text) || !MCPTypeParser::ReadNumber(Text, Num))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s needs a number. Nothing was changed"), *PropName)));
            return (float)Num;
        };

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetWidgetProp", "MCP Set Widget Property"));
        FString NewValue;
        UTextBlock* TB  = Cast<UTextBlock>(TargetWidget);
        UImage*     Img = Cast<UImage>(TargetWidget);

        // Names of our own; every other name is a property of the widget
        if (TB && PropName == TEXT("font_size"))
        {
            const float Size = Number();
            if (Size <= 0.f) throw std::runtime_error("font_size must be greater than 0. Nothing was changed");
            TB->Modify();
            FSlateFontInfo FontInfo = TB->GetFont();
            FontInfo.Size = Size;
            TB->SetFont(FontInfo);
            NewValue = FString::SanitizeFloat(TB->GetFont().Size);
        }
        else if (Img && (PropName == TEXT("color_r") || PropName == TEXT("color_g") || PropName == TEXT("color_b") || PropName == TEXT("color_a")))
        {
            const float Channel = Number();
            Img->Modify();
            FLinearColor Col = Img->GetColorAndOpacity();
            if (PropName == TEXT("color_r")) Col.R = Channel;
            if (PropName == TEXT("color_g")) Col.G = Channel;
            if (PropName == TEXT("color_b")) Col.B = Channel;
            if (PropName == TEXT("color_a")) Col.A = Channel;
            Img->SetColorAndOpacity(Col);
            NewValue = Img->GetColorAndOpacity().ToString();
        }
        else
        {
            FString Error;
            if (!MCPPropertyUtils::SetPropertyFromJson(TargetWidget, PropName, Value, Error))
                throw std::runtime_error(TCHAR_TO_UTF8(*Error));
            NewValue = MCPPropertyUtils::ExportValue(TargetWidget, MCPPropertyUtils::FindPropertyLoose(TargetWidget->GetClass(), PropName));
        }

        WB->MarkPackageDirty();
        FKismetEditorUtilities::CompileBlueprint(WB);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("widget"),   WidgetName);
        Data->SetStringField(TEXT("property"), PropName);
        Data->SetStringField(TEXT("value"),    NewValue);
        return SuccessWithData(Data);
    }));

    // set_widget_binding
    Router->Register(TEXT("set_widget_binding"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString WBPath       = GetStr(Params, TEXT("widget_path"));
        const FString WidgetName   = GetStr(Params, TEXT("widget_name"));
        const FString PropertyName = GetStr(Params, TEXT("property"));
        const FString FunctionName = GetStr(Params, TEXT("function_name"));
        const FString VariableName = GetStr(Params, TEXT("variable_name"));
        if (WBPath.IsEmpty() || WidgetName.IsEmpty() || PropertyName.IsEmpty())
            throw std::runtime_error("widget, target and property are required");
        if (FunctionName.IsEmpty() == VariableName.IsEmpty())
            throw std::runtime_error("pass exactly one of function_name or variable_name");

        UWidgetBlueprint* WB = LoadObject<UWidgetBlueprint>(nullptr, *WBPath);
        if (!WB) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget Blueprint not found: %s"), *WBPath)));
        if (!WB->WidgetTree) throw std::runtime_error("Widget Blueprint has no WidgetTree");
        UWidget* Widget = WB->WidgetTree->FindWidget(FName(*WidgetName));
        if (!Widget) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Widget '%s' not found in %s"), *WidgetName, *WBPath)));

        // Bindable properties are backed by a "<Property>Delegate" delegate (e.g. Text -> TextDelegate)
        if (!FindFProperty<FDelegateProperty>(Widget->GetClass(), FName(*(PropertyName + TEXT("Delegate")))))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("%s.%s is not bindable (no %sDelegate). Typical bindable properties: Text, Visibility, ColorAndOpacity, ToolTipText, Percent, IsEnabled"),
                *Widget->GetClass()->GetName(), *PropertyName, *PropertyName)));

        if (!WB->SkeletonGeneratedClass) FKismetEditorUtilities::CompileBlueprint(WB);
        UClass* Skeleton = WB->SkeletonGeneratedClass ? WB->SkeletonGeneratedClass : WB->GeneratedClass;
        if (!Skeleton) throw std::runtime_error("Widget Blueprint has no generated class; compile it first");

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetWidgetBinding", "MCP Set Widget Binding"));
        WB->Modify();

        FDelegateEditorBinding Binding;
        Binding.ObjectName   = Widget->GetName();
        Binding.PropertyName = FName(*PropertyName);
        TArray<FFieldVariant> Chain;
        if (!FunctionName.IsEmpty())
        {
            UFunction* Func = Skeleton->FindFunctionByName(FName(*FunctionName));
            if (!Func) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Function '%s' not found in %s"), *FunctionName, *WBPath)));
            Chain.Add(FFieldVariant(Func));
            Binding.FunctionName = Func->GetFName();
            UBlueprint::GetGuidFromClassByFieldName<UFunction>(Func->GetOwnerClass(), Func->GetFName(), Binding.MemberGuid);
            Binding.Kind = EBindingKind::Function;
        }
        else
        {
            FProperty* Prop = Skeleton->FindPropertyByName(FName(*VariableName));
            if (!Prop) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Variable '%s' not found in %s"), *VariableName, *WBPath)));
            Chain.Add(FFieldVariant(Prop));
            Binding.SourceProperty = Prop->GetFName();
            UBlueprint::GetGuidFromClassByFieldName<FProperty>(Skeleton, Prop->GetFName(), Binding.MemberGuid);
            Binding.Kind = EBindingKind::Property;
        }
        Binding.SourcePath = FEditorPropertyPath(Chain);

        WB->Bindings.Remove(Binding);
        WB->Bindings.AddUnique(Binding);
        FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(WB);
        FKismetEditorUtilities::CompileBlueprint(WB);

        // The compiler drops bindings it cannot resolve (wrong signature/type)
        const bool bKept = WB->Bindings.ContainsByPredicate([&](const FDelegateEditorBinding& B)
            { return B.ObjectName == Binding.ObjectName && B.PropertyName == Binding.PropertyName; });
        if (!bKept || WB->Status == BS_Error)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                TEXT("Binding %s.%s -> %s was rejected by the Widget Blueprint compiler (check that its type/signature matches the property)"),
                *WidgetName, *PropertyName, FunctionName.IsEmpty() ? *VariableName : *FunctionName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("widget"),   WidgetName);
        Data->SetStringField(TEXT("property"), PropertyName);
        Data->SetStringField(TEXT("kind"),     FunctionName.IsEmpty() ? TEXT("variable") : TEXT("function"));
        Data->SetStringField(TEXT("source"),   FunctionName.IsEmpty() ? VariableName : FunctionName);
        Data->SetNumberField(TEXT("binding_count"), (double)WB->Bindings.Num());
        return SuccessWithData(Data);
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
