#include "Commands/MCPMaterialCommands.h"
#include "MCPPropertyUtils.h"
#include "Editor.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "MaterialEditingLibrary.h"
#include "Components/MeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Factories/MaterialFactoryNew.h"
#include "Factories/MaterialInstanceConstantFactoryNew.h"
#include "ScopedTransaction.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "UObject/SavePackage.h"

void FMCPMaterialCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // create_material
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_material"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetPath = GetStr(Params, TEXT("asset_path"), TEXT(""));
        const FString AssetName = GetStr(Params, TEXT("asset_name"), TEXT(""));
        if (AssetPath.IsEmpty()) throw std::runtime_error("asset_path is required");
        if (AssetName.IsEmpty()) throw std::runtime_error("asset_name is required");
        // Read before anything is made
        for (const TCHAR* Key : { TEXT("base_color"), TEXT("emissive_color") })
            if (!GetStr(Params, Key).IsEmpty()) MCPTypeParser::ParseColor(GetStr(Params, Key));

        UMaterialFactoryNew* Factory = NewObject<UMaterialFactoryNew>();

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UMaterial::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset) throw std::runtime_error("CreateAsset returned null for Material");

        UMaterial* Mat = CastChecked<UMaterial>(NewAsset);

        // Optionally set blend mode
        const FString BlendMode = GetStr(Params, TEXT("blend_mode"), TEXT("opaque"));
        if (BlendMode == TEXT("translucent"))    Mat->BlendMode = BLEND_Translucent;
        else if (BlendMode == TEXT("masked"))    Mat->BlendMode = BLEND_Masked;
        else if (BlendMode == TEXT("additive"))  Mat->BlendMode = BLEND_Additive;
        else                                     Mat->BlendMode = BLEND_Opaque;

        // Optional PBR inputs, built as named parameters so material instances can override them
        TArray<TSharedPtr<FJsonValue>> Inputs;
        int32 NodeY = 0;
        auto AddVector = [&](const TCHAR* Key, const TCHAR* ParamName, EMaterialProperty Prop, float Multiplier)
        {
            const FString Str = GetStr(Params, Key);
            if (Str.IsEmpty()) return;
            const FLinearColor Color = MCPTypeParser::ParseColor(Str);
            UMaterialExpressionVectorParameter* VP = Cast<UMaterialExpressionVectorParameter>(
                UMaterialEditingLibrary::CreateMaterialExpression(Mat, UMaterialExpressionVectorParameter::StaticClass(), -400, NodeY));
            VP->ParameterName = ParamName;
            VP->DefaultValue = Color;
            UMaterialExpression* Out = VP;
            if (Multiplier != 1.f)
            {
                UMaterialExpressionMultiply* Mul = Cast<UMaterialExpressionMultiply>(
                    UMaterialEditingLibrary::CreateMaterialExpression(Mat, UMaterialExpressionMultiply::StaticClass(), -200, NodeY));
                Mul->ConstB = Multiplier;
                UMaterialEditingLibrary::ConnectMaterialExpressions(VP, TEXT(""), Mul, TEXT("A"));
                Out = Mul;
            }
            UMaterialEditingLibrary::ConnectMaterialProperty(Out, TEXT(""), Prop);
            Inputs.Add(MakeShared<FJsonValueString>(ParamName));
            NodeY += 200;
        };
        auto AddScalar = [&](const TCHAR* Key, const TCHAR* ParamName, EMaterialProperty Prop)
        {
            if (!HasParam(Params, Key)) return;
            UMaterialExpressionScalarParameter* SP = Cast<UMaterialExpressionScalarParameter>(
                UMaterialEditingLibrary::CreateMaterialExpression(Mat, UMaterialExpressionScalarParameter::StaticClass(), -400, NodeY));
            SP->ParameterName = ParamName;
            SP->DefaultValue = GetFloat(Params, Key);
            UMaterialEditingLibrary::ConnectMaterialProperty(SP, TEXT(""), Prop);
            Inputs.Add(MakeShared<FJsonValueString>(ParamName));
            NodeY += 150;
        };
        AddVector(TEXT("base_color"), TEXT("BaseColor"), MP_BaseColor, 1.f);
        AddScalar(TEXT("metallic"),   TEXT("Metallic"),  MP_Metallic);
        AddScalar(TEXT("roughness"),  TEXT("Roughness"), MP_Roughness);
        AddScalar(TEXT("specular"),   TEXT("Specular"),  MP_Specular);
        AddVector(TEXT("emissive_color"), TEXT("EmissiveColor"), MP_EmissiveColor,
                  HasParam(Params, TEXT("emissive_strength")) ? GetFloat(Params, TEXT("emissive_strength")) : 1.f);
        if (Mat->BlendMode == BLEND_Translucent || Mat->BlendMode == BLEND_Additive)
            AddScalar(TEXT("opacity"), TEXT("Opacity"), MP_Opacity);
        else if (Mat->BlendMode == BLEND_Masked)
            AddScalar(TEXT("opacity"), TEXT("OpacityMask"), MP_OpacityMask);
        if (GetBool(Params, TEXT("two_sided"), false)) Mat->TwoSided = true;

        if (Inputs.Num() > 0) UMaterialEditingLibrary::RecompileMaterial(Mat);
        Mat->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),   Mat->GetName());
        Data->SetStringField(TEXT("package_name"), Mat->GetOutermost()->GetName());
        Data->SetStringField(TEXT("asset_path"),   Mat->GetPathName());
        Data->SetArrayField (TEXT("parameters"),   Inputs);
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // create_material_instance
    // -------------------------------------------------------------------------
    Router->Register(TEXT("create_material_instance"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString AssetPath    = GetStr(Params, TEXT("asset_path"),    TEXT(""));
        const FString AssetName    = GetStr(Params, TEXT("asset_name"),    TEXT(""));
        const FString ParentPath   = GetStr(Params, TEXT("parent_path"),   TEXT(""));
        if (AssetPath.IsEmpty())  throw std::runtime_error("asset_path is required");
        if (AssetName.IsEmpty())  throw std::runtime_error("asset_name is required");

        UMaterial* ParentMat = nullptr;
        if (!ParentPath.IsEmpty())
        {
            ParentMat = LoadObject<UMaterial>(nullptr, *ParentPath);
            if (!ParentMat) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Parent material not found: %s"), *ParentPath)));
        }

        UMaterialInstanceConstantFactoryNew* Factory = NewObject<UMaterialInstanceConstantFactoryNew>();
        Factory->InitialParent = ParentMat;

        UObject* NewAsset = MCPPropertyUtils::CreateAsset(UMaterialInstanceConstant::StaticClass(), AssetName, AssetPath, Factory);
        if (!NewAsset) throw std::runtime_error("CreateAsset returned null for MaterialInstanceConstant");

        UMaterialInstanceConstant* MIC = CastChecked<UMaterialInstanceConstant>(NewAsset);
        MIC->MarkPackageDirty();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("asset_name"),   MIC->GetName());
        Data->SetStringField(TEXT("package_name"), MIC->GetOutermost()->GetName());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_material_parameter
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_material_parameter"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        const FString MatPath   = GetStr(Params, TEXT("material_path"),   TEXT(""));
        const FString ParamName = GetStr(Params, TEXT("parameter_name"),  TEXT(""));
        FString ParamType = GetStr(Params, TEXT("parameter_type"), TEXT(""));
        if (MatPath.IsEmpty())   throw std::runtime_error("material_path is required");
        if (ParamName.IsEmpty()) throw std::runtime_error("parameter_name is required");

        UMaterialInstanceConstant* MIC = LoadObject<UMaterialInstanceConstant>(nullptr, *MatPath);
        if (!MIC) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("MaterialInstanceConstant not found: %s"), *MatPath)));

        // The engine takes any name and type without a word, and an override that the material does not have changes nothing
        TArray<FString> Known;
        FString KnownType;
        FName Param(*ParamName);
        auto Look = [&](const TCHAR* Type, void (UMaterialInterface::*Get)(TArray<FMaterialParameterInfo>&, TArray<FGuid>&) const)
        {
            TArray<FMaterialParameterInfo> Infos;
            TArray<FGuid> Guids;
            (MIC->*Get)(Infos, Guids);
            for (const FMaterialParameterInfo& Info : Infos)
            {
                Known.Add(FString::Printf(TEXT("%s (%s)"), *Info.Name.ToString(), Type));
                if (Info.Name == Param && (KnownType.IsEmpty() || ParamType == Type)) KnownType = Type;
            }
        };
        Look(TEXT("scalar"),  &UMaterialInterface::GetAllScalarParameterInfo);
        Look(TEXT("vector"),  &UMaterialInterface::GetAllVectorParameterInfo);
        Look(TEXT("texture"), &UMaterialInterface::GetAllTextureParameterInfo);
        if (KnownType.IsEmpty())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s has no scalar, vector or texture parameter '%s'. It has: %s. Nothing was changed"),
                *MIC->GetName(), *ParamName, Known.Num() ? *FString::Join(Known, TEXT(", ")).Left(2000) : TEXT("none"))));
        if (ParamType.IsEmpty()) ParamType = KnownType;
        if (ParamType != KnownType)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("'%s' is a %s parameter, and the value is a %s. Nothing was changed"), *ParamName, *KnownType, *ParamType)));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "SetMatParam", "MCP Set Material Parameter"));
        MIC->Modify();
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("parameter"), ParamName);
        Data->SetStringField(TEXT("type"), ParamType);

        if (ParamType == TEXT("scalar"))
        {
            const TSharedPtr<FJsonValue> V = Params->TryGetField(TEXT("value"));
            FString Text;
            double Value = 0;
            if (!V.IsValid() || !V->TryGetString(Text) || !MCPTypeParser::ReadNumber(Text, Value))
                throw std::runtime_error("A scalar parameter needs a number as value. Nothing was changed");
            UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(MIC, Param, (float)Value);
            float Now = 0.f;
            MIC->GetScalarParameterValue(FMaterialParameterInfo(Param), Now);
            Data->SetNumberField(TEXT("value"), Now);
        }
        else if (ParamType == TEXT("vector"))
        {
            // Accept `value` as "r,g,b[,a]" / "#RRGGBB" / [r,g,b,a] / {r,g,b,a},
            // or the individual r/g/b/a fields (legacy).
            FLinearColor Color(1.f, 1.f, 1.f, 1.f);
            bool bHaveColor = false;
            const TSharedPtr<FJsonValue> V = Params->TryGetField(TEXT("value"));
            if (V.IsValid())
            {
                FString Str;
                const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
                const TSharedPtr<FJsonObject>* Obj = nullptr;
                if (V->TryGetString(Str) && !Str.IsEmpty())
                {
                    Color = MCPTypeParser::ParseColor(Str);
                    bHaveColor = true;
                }
                else if (V->TryGetArray(Arr) && Arr && Arr->Num() >= 3)
                {
                    Color = FLinearColor(
                        (float)(*Arr)[0]->AsNumber(), (float)(*Arr)[1]->AsNumber(), (float)(*Arr)[2]->AsNumber(),
                        Arr->Num() >= 4 ? (float)(*Arr)[3]->AsNumber() : 1.f);
                    bHaveColor = true;
                }
                else if (V->TryGetObject(Obj) && Obj && Obj->IsValid())
                {
                    Color = FLinearColor(
                        GetFloat(*Obj, TEXT("r"), 0.f), GetFloat(*Obj, TEXT("g"), 0.f),
                        GetFloat(*Obj, TEXT("b"), 0.f), GetFloat(*Obj, TEXT("a"), 1.f));
                    bHaveColor = true;
                }
            }
            if (!bHaveColor)
            {
                if (!HasParam(Params, TEXT("r")) && !HasParam(Params, TEXT("g")) && !HasParam(Params, TEXT("b")))
                    throw std::runtime_error("vector parameter needs value as 'r,g,b[,a]', '#RRGGBB', [r,g,b,a] or {r,g,b,a}");
                Color = FLinearColor(
                    GetFloat(Params, TEXT("r"), 0.f),
                    GetFloat(Params, TEXT("g"), 0.f),
                    GetFloat(Params, TEXT("b"), 0.f),
                    GetFloat(Params, TEXT("a"), 1.f));
            }
            UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(MIC, Param, Color);
            FLinearColor Now = FLinearColor::Black;
            MIC->GetVectorParameterValue(FMaterialParameterInfo(Param), Now);
            Data->SetStringField(TEXT("value"), Now.ToString());
        }
        else if (ParamType == TEXT("texture"))
        {
            const FString TexPath = GetStr(Params, TEXT("texture_path"), GetStr(Params, TEXT("value")));
            UTexture* Tex = LoadObject<UTexture>(nullptr, *TexPath);
            if (!Tex) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Texture not found: %s"), *TexPath)));
            UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(MIC, Param, Tex);
            UTexture* Now = nullptr;
            MIC->GetTextureParameterValue(FMaterialParameterInfo(Param), Now);
            Data->SetStringField(TEXT("value"), Now ? Now->GetPathName() : TEXT("None"));
        }
        else
        {
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Unknown parameter_type: %s"), *ParamType)));
        }

        MIC->MarkPackageDirty();
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_material_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_material_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString MatPath = GetStr(Params, TEXT("material_path"), TEXT(""));
        if (MatPath.IsEmpty()) throw std::runtime_error("material_path is required");

        UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, *MatPath);
        if (!Mat) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Material not found: %s"), *MatPath)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("name"),         Mat->GetName());
        Data->SetStringField(TEXT("package_name"), Mat->GetOutermost()->GetName());
        Data->SetStringField(TEXT("class"),        Mat->GetClass()->GetName());

        if (UMaterial* BaseMat = Cast<UMaterial>(Mat))
        {
            const TCHAR* BlendStr =
                BaseMat->BlendMode == BLEND_Translucent ? TEXT("translucent") :
                BaseMat->BlendMode == BLEND_Masked      ? TEXT("masked")      :
                BaseMat->BlendMode == BLEND_Additive    ? TEXT("additive")    :
                TEXT("opaque");
            Data->SetStringField(TEXT("blend_mode"), BlendStr);
            Data->SetBoolField  (TEXT("two_sided"),  BaseMat->TwoSided);
        }

        // Scalar parameters
        TArray<FMaterialParameterInfo> ScalarInfos;
        TArray<FGuid> ScalarGuids;
        Mat->GetAllScalarParameterInfo(ScalarInfos, ScalarGuids);

        TArray<TSharedPtr<FJsonValue>> ScalarArr;
        for (const FMaterialParameterInfo& Info : ScalarInfos)
        {
            float Val = 0.f;
            Mat->GetScalarParameterValue(Info, Val);
            TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
            P->SetStringField(TEXT("name"),  Info.Name.ToString());
            P->SetNumberField(TEXT("value"), Val);
            ScalarArr.Add(MakeShared<FJsonValueObject>(P));
        }
        Data->SetArrayField(TEXT("scalar_parameters"), ScalarArr);

        // Vector parameters
        TArray<FMaterialParameterInfo> VecInfos;
        TArray<FGuid> VecGuids;
        Mat->GetAllVectorParameterInfo(VecInfos, VecGuids);

        TArray<TSharedPtr<FJsonValue>> VecArr;
        for (const FMaterialParameterInfo& Info : VecInfos)
        {
            FLinearColor Color;
            Mat->GetVectorParameterValue(Info, Color);
            TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
            P->SetStringField(TEXT("name"), Info.Name.ToString());
            P->SetNumberField(TEXT("r"),    Color.R);
            P->SetNumberField(TEXT("g"),    Color.G);
            P->SetNumberField(TEXT("b"),    Color.B);
            P->SetNumberField(TEXT("a"),    Color.A);
            VecArr.Add(MakeShared<FJsonValueObject>(P));
        }
        Data->SetArrayField(TEXT("vector_parameters"), VecArr);

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // assign_material
    // -------------------------------------------------------------------------
    Router->Register(TEXT("assign_material"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        ThrowIfPIE();
        AActor* Actor       = RequireActor(GetStr(Params, TEXT("label")));
        const FString MatPath  = GetStr(Params, TEXT("material_path"), TEXT(""));
        const int32   SlotIdx  = GetInt (Params, TEXT("slot_index"),   0);
        const FString CompName = GetStr (Params, TEXT("component_name"), TEXT(""));
        if (MatPath.IsEmpty()) throw std::runtime_error("material_path is required");

        UMaterialInterface* Mat = LoadObject<UMaterialInterface>(nullptr, *MatPath);
        if (!Mat) throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Material not found: %s"), *MatPath)));

        // Find mesh component
        UMeshComponent* MeshComp = nullptr;
        if (!CompName.IsEmpty())
        {
            TArray<UMeshComponent*> Comps;
            Actor->GetComponents<UMeshComponent>(Comps);
            for (UMeshComponent* C : Comps)
            {
                if (C && C->GetName() == CompName) { MeshComp = C; break; }
            }
        }
        else
        {
            MeshComp = Actor->FindComponentByClass<UMeshComponent>();
        }

        if (!MeshComp) throw std::runtime_error("No MeshComponent found on actor");
        if (SlotIdx < 0 || SlotIdx >= MeshComp->GetNumMaterials())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("There is no material slot %d: %s has %d (0 is the first). Nothing was changed"),
                SlotIdx, *MeshComp->GetName(), MeshComp->GetNumMaterials())));

        FScopedTransaction Transaction(NSLOCTEXT("MCP", "AssignMaterial", "MCP Assign Material"));
        MeshComp->Modify();
        MeshComp->SetMaterial(SlotIdx, Mat);

        return Success();
    }));

    // -------------------------------------------------------------------------
    // list_materials
    // -------------------------------------------------------------------------
    Router->Register(TEXT("list_materials"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString PathFilter    = GetStr (Params, TEXT("path_filter"),    TEXT(""));
        const bool    bInstancesOnly = GetBool(Params, TEXT("instances_only"), false);

        IAssetRegistry& AR = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();

        TArray<FAssetData> Assets;
        if (bInstancesOnly)
            AR.GetAssetsByClass(UMaterialInstanceConstant::StaticClass()->GetClassPathName(), Assets);
        else
            AR.GetAssetsByClass(UMaterial::StaticClass()->GetClassPathName(), Assets);

        TArray<TSharedPtr<FJsonValue>> MatArr;
        for (const FAssetData& A : Assets)
        {
            if (!PathFilter.IsEmpty() && !A.PackageName.ToString().Contains(PathFilter)) continue;

            TSharedPtr<FJsonObject> M = MakeShared<FJsonObject>();
            M->SetStringField(TEXT("name"),         A.AssetName.ToString());
            M->SetStringField(TEXT("package_name"), A.PackageName.ToString());
            M->SetStringField(TEXT("package_path"), A.PackagePath.ToString());
            MatArr.Add(MakeShared<FJsonValueObject>(M));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("materials"), MatArr);
        Data->SetNumberField(TEXT("count"),     (double)MatArr.Num());
        return SuccessWithData(Data);
    }));
}
