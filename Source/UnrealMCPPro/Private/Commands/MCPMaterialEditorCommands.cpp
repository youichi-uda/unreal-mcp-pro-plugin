#include "Commands/MCPMaterialEditorCommands.h"
#include "Editor.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionConstant4Vector.h"
#include "Materials/MaterialExpressionTextureSample.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialFunction.h"
#include "MaterialEditingLibrary.h"
#include "ScopedTransaction.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Factories/MaterialFunctionFactoryNew.h"
#include "AssetRegistry/AssetRegistryModule.h"

void FMCPMaterialEditorCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // add_material_expression
    // -------------------------------------------------------------------------
    Router->Register(TEXT("add_material_expression"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString MaterialPath  = GetStr(Params, TEXT("material_path"), TEXT(""));
        const FString ExprType      = GetStr(Params, TEXT("expression_type"), TEXT("Constant"));
        const float   NodeX         = GetFloat(Params, TEXT("node_x"), 0.f);
        const float   NodeY         = GetFloat(Params, TEXT("node_y"), 0.f);

        if (MaterialPath.IsEmpty())
            throw std::runtime_error("material_path is required");

        UMaterial* Material = LoadObject<UMaterial>(nullptr, *MaterialPath);
        if (!Material)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Material not found: %s"), *MaterialPath)));

        // Map expression type name to class
        UClass* ExprClass = nullptr;
        if      (ExprType == TEXT("Constant"))         ExprClass = UMaterialExpressionConstant::StaticClass();
        else if (ExprType == TEXT("Constant3Vector"))  ExprClass = UMaterialExpressionConstant3Vector::StaticClass();
        else if (ExprType == TEXT("Constant4Vector"))  ExprClass = UMaterialExpressionConstant4Vector::StaticClass();
        else if (ExprType == TEXT("TextureSample"))    ExprClass = UMaterialExpressionTextureSample::StaticClass();
        else if (ExprType == TEXT("Multiply"))         ExprClass = UMaterialExpressionMultiply::StaticClass();
        else if (ExprType == TEXT("Add"))              ExprClass = UMaterialExpressionAdd::StaticClass();
        else if (ExprType == TEXT("ScalarParameter"))  ExprClass = UMaterialExpressionScalarParameter::StaticClass();
        else if (ExprType == TEXT("VectorParameter"))  ExprClass = UMaterialExpressionVectorParameter::StaticClass();
        else
        {
            // Try dynamic class lookup
            ExprClass = FindObject<UClass>(nullptr, *FString::Printf(TEXT("/Script/Engine.MaterialExpression%s"), *ExprType));
            if (!ExprClass)
                ExprClass = FindObject<UClass>(nullptr, *ExprType);
        }
        if (!ExprClass || !ExprClass->IsChildOf(UMaterialExpression::StaticClass()))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown expression type: %s"), *ExprType)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AddMaterialExpression", "MCP Add Material Expression"));
        Material->Modify();

        UMaterialExpression* Expr = UMaterialEditingLibrary::CreateMaterialExpression(Material, ExprClass, (int32)NodeX, (int32)NodeY);
        if (!Expr)
            throw std::runtime_error("CreateMaterialExpression returned null");

        UMaterialEditingLibrary::RecompileMaterial(Material);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("expression_name"), Expr->GetName());
        Data->SetStringField(TEXT("expression_type"), ExprType);
        Data->SetStringField(TEXT("material_path"),   MaterialPath);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // connect_material_nodes
    // -------------------------------------------------------------------------
    Router->Register(TEXT("connect_material_nodes"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString MaterialPath  = GetStr(Params, TEXT("material_path"), TEXT(""));
        const FString FromExpr      = GetStr(Params, TEXT("from_expression"), TEXT(""));
        const FString FromPin       = GetStr(Params, TEXT("from_pin"), TEXT(""));
        const FString ToExpr        = GetStr(Params, TEXT("to_expression"), TEXT(""));
        const FString ToPin         = GetStr(Params, TEXT("to_pin"), TEXT(""));

        // Target may be the material's output node: to_property="BaseColor", or to_expression="Material"/"Output"
        FString ToProperty = GetStr(Params, TEXT("to_property"), TEXT(""));
        if (ToProperty.IsEmpty() && (ToExpr.Equals(TEXT("Material"), ESearchCase::IgnoreCase)
            || ToExpr.Equals(TEXT("Output"), ESearchCase::IgnoreCase)
            || ToExpr.Equals(TEXT("MaterialOutput"), ESearchCase::IgnoreCase)))
        {
            ToProperty = ToPin;
        }

        if (MaterialPath.IsEmpty()) throw std::runtime_error("material_path is required");
        if (FromExpr.IsEmpty())     throw std::runtime_error("from_expression is required");
        if (ToExpr.IsEmpty() && ToProperty.IsEmpty())
            throw std::runtime_error("to_expression (or to_property for a material output pin such as BaseColor) is required");

        UMaterial* Material = LoadObject<UMaterial>(nullptr, *MaterialPath);
        if (!Material)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Material not found: %s"), *MaterialPath)));

        if (!ToProperty.IsEmpty())
        {
            static const TMap<FString, EMaterialProperty> PropMap = {
                { TEXT("basecolor"),           MP_BaseColor },
                { TEXT("metallic"),            MP_Metallic },
                { TEXT("specular"),            MP_Specular },
                { TEXT("roughness"),           MP_Roughness },
                { TEXT("anisotropy"),          MP_Anisotropy },
                { TEXT("emissive"),            MP_EmissiveColor },
                { TEXT("emissivecolor"),       MP_EmissiveColor },
                { TEXT("opacity"),             MP_Opacity },
                { TEXT("opacitymask"),         MP_OpacityMask },
                { TEXT("normal"),              MP_Normal },
                { TEXT("tangent"),             MP_Tangent },
                { TEXT("worldpositionoffset"), MP_WorldPositionOffset },
                { TEXT("subsurfacecolor"),     MP_SubsurfaceColor },
                { TEXT("customdata0"),         MP_CustomData0 },
                { TEXT("clearcoat"),           MP_CustomData0 },
                { TEXT("customdata1"),         MP_CustomData1 },
                { TEXT("clearcoatroughness"),  MP_CustomData1 },
                { TEXT("ambientocclusion"),    MP_AmbientOcclusion },
                { TEXT("refraction"),          MP_Refraction },
                { TEXT("pixeldepthoffset"),    MP_PixelDepthOffset },
                { TEXT("shadingmodel"),        MP_ShadingModel },
            };
            FString Key = ToProperty.ToLower();
            Key.ReplaceInline(TEXT(" "), TEXT(""));
            Key.ReplaceInline(TEXT("_"), TEXT(""));
            if (Key.StartsWith(TEXT("mp"))) Key.RightChopInline(2);
            const EMaterialProperty* Prop = PropMap.Find(Key);
            if (!Prop)
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("Unknown material output '%s'. Valid: BaseColor, Metallic, Specular, Roughness, Anisotropy, EmissiveColor, Opacity, OpacityMask, Normal, Tangent, WorldPositionOffset, SubsurfaceColor, CustomData0, CustomData1, AmbientOcclusion, Refraction, PixelDepthOffset, ShadingModel"),
                    *ToProperty)));

            UMaterialExpression* SrcOnly = nullptr;
            for (UMaterialExpression* Expr : Material->GetExpressions())
            {
                if (Expr && Expr->GetName() == FromExpr) { SrcOnly = Expr; break; }
            }
            if (!SrcOnly) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Expression not found: %s"), *FromExpr)));

            FScopedTransaction PropTransaction(NSLOCTEXT("MCP", "ConnectMaterialProperty", "MCP Connect Material Output"));
            Material->Modify();
            if (!UMaterialEditingLibrary::ConnectMaterialProperty(SrcOnly, FromPin, *Prop))
                throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(
                    TEXT("ConnectMaterialProperty failed (output pin '%s' on %s; is '%s' used by this material's shading model/domain?)"),
                    *FromPin, *FromExpr, *ToProperty)));

            UMaterialEditingLibrary::RecompileMaterial(Material);

            TSharedPtr<FJsonObject> PData = MakeShared<FJsonObject>();
            PData->SetStringField(TEXT("from"),     FromExpr);
            PData->SetStringField(TEXT("from_pin"), FromPin);
            PData->SetStringField(TEXT("to"),       TEXT("Material"));
            PData->SetStringField(TEXT("to_property"), ToProperty);
            return SuccessWithData(PData);
        }

        // Find source and destination expressions by name
        UMaterialExpression* SrcExpr = nullptr;
        UMaterialExpression* DstExpr = nullptr;
        for (UMaterialExpression* Expr : Material->GetExpressions())
        {
            if (Expr && Expr->GetName() == FromExpr) SrcExpr = Expr;
            if (Expr && Expr->GetName() == ToExpr)   DstExpr = Expr;
        }
        if (!SrcExpr) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Expression not found: %s"), *FromExpr)));
        if (!DstExpr) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Expression not found: %s"), *ToExpr)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "ConnectMaterialNodes", "MCP Connect Material Nodes"));
        Material->Modify();

        const bool bOk = UMaterialEditingLibrary::ConnectMaterialExpressions(
            SrcExpr, FromPin,
            DstExpr, ToPin);

        if (!bOk)
            throw std::runtime_error("ConnectMaterialExpressions failed - check pin names");

        UMaterialEditingLibrary::RecompileMaterial(Material);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("from"), FromExpr);
        Data->SetStringField(TEXT("to"),   ToExpr);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_expression_value
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_expression_value"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString MaterialPath  = GetStr(Params, TEXT("material_path"), TEXT(""));
        const FString ExprName      = GetStr(Params, TEXT("expression_name"), TEXT(""));

        if (MaterialPath.IsEmpty()) throw std::runtime_error("material_path is required");
        if (ExprName.IsEmpty())     throw std::runtime_error("expression_name is required");

        UMaterial* Material = LoadObject<UMaterial>(nullptr, *MaterialPath);
        if (!Material)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Material not found: %s"), *MaterialPath)));

        UMaterialExpression* FoundExpr = nullptr;
        for (UMaterialExpression* Expr : Material->GetExpressions())
        {
            if (Expr && Expr->GetName() == ExprName)
            {
                FoundExpr = Expr;
                break;
            }
        }
        if (!FoundExpr)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Expression not found: %s"), *ExprName)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetExpressionValue", "MCP Set Expression Value"));
        FoundExpr->Modify();

        // Handle Constant (scalar)
        if (UMaterialExpressionConstant* Const = Cast<UMaterialExpressionConstant>(FoundExpr))
        {
            Const->R = GetFloat(Params, TEXT("value"), 0.f);
        }
        // Handle Constant3Vector (RGB color)
        else if (UMaterialExpressionConstant3Vector* Const3 = Cast<UMaterialExpressionConstant3Vector>(FoundExpr))
        {
            Const3->Constant.R = GetFloat(Params, TEXT("r"), 0.f);
            Const3->Constant.G = GetFloat(Params, TEXT("g"), 0.f);
            Const3->Constant.B = GetFloat(Params, TEXT("b"), 0.f);
        }
        // Handle Constant4Vector (RGBA)
        else if (UMaterialExpressionConstant4Vector* Const4 = Cast<UMaterialExpressionConstant4Vector>(FoundExpr))
        {
            Const4->Constant.R = GetFloat(Params, TEXT("r"), 0.f);
            Const4->Constant.G = GetFloat(Params, TEXT("g"), 0.f);
            Const4->Constant.B = GetFloat(Params, TEXT("b"), 0.f);
            Const4->Constant.A = GetFloat(Params, TEXT("a"), 1.f);
        }
        // Handle ScalarParameter
        else if (UMaterialExpressionScalarParameter* ScalarParam = Cast<UMaterialExpressionScalarParameter>(FoundExpr))
        {
            ScalarParam->DefaultValue = GetFloat(Params, TEXT("value"), 0.f);
            const FString ParamName = GetStr(Params, TEXT("parameter_name"), TEXT(""));
            if (!ParamName.IsEmpty()) ScalarParam->ParameterName = FName(*ParamName);
        }
        else
        {
            throw std::runtime_error("set_expression_value: unsupported expression type. Supported: Constant, Constant3Vector, Constant4Vector, ScalarParameter");
        }

        FoundExpr->MarkPackageDirty();
        UMaterialEditingLibrary::RecompileMaterial(Material);

        return Success(FString::Printf(TEXT("Expression '%s' value updated"), *ExprName));
    }));

    // -------------------------------------------------------------------------
    // get_material_graph
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_material_graph"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString MaterialPath = GetStr(Params, TEXT("material_path"), TEXT(""));
        if (MaterialPath.IsEmpty()) throw std::runtime_error("material_path is required");

        UMaterial* Material = LoadObject<UMaterial>(nullptr, *MaterialPath);
        if (!Material)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Material not found: %s"), *MaterialPath)));

        TArray<TSharedPtr<FJsonValue>> ExprArr;
        for (UMaterialExpression* Expr : Material->GetExpressions())
        {
            if (!Expr) continue;
            TSharedPtr<FJsonObject> E = MakeShared<FJsonObject>();
            E->SetStringField(TEXT("name"),  Expr->GetName());
            E->SetStringField(TEXT("class"), Expr->GetClass()->GetName());
            E->SetNumberField(TEXT("node_x"), (double)Expr->MaterialExpressionEditorX);
            E->SetNumberField(TEXT("node_y"), (double)Expr->MaterialExpressionEditorY);

            // Desc if available
            if (!Expr->Desc.IsEmpty())
                E->SetStringField(TEXT("desc"), Expr->Desc);

            ExprArr.Add(MakeShared<FJsonValueObject>(E));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("material_path"),  MaterialPath);
        Data->SetStringField(TEXT("material_name"),  Material->GetName());
        Data->SetNumberField(TEXT("expression_count"), (double)ExprArr.Num());
        Data->SetArrayField (TEXT("expressions"),    ExprArr);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // create_material_function
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_material_function"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT("/Game/Materials"));

        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");

        IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>("AssetTools").Get();

        UMaterialFunctionFactoryNew* Factory = NewObject<UMaterialFunctionFactoryNew>();

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "CreateMatFunc", "MCP Create Material Function"));
        UObject* NewAsset = AssetTools.CreateAsset(AssetName, AssetPath, UMaterialFunction::StaticClass(), Factory);
        if (!NewAsset)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Failed to create material function: %s"), *AssetName)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"), AssetName);
        Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
        return SuccessWithData(Data);
    }));
}
