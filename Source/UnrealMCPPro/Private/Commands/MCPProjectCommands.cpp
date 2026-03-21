#include "Commands/MCPProjectCommands.h"
#include "Editor.h"
#include "UnrealEdGlobals.h"
#include "Editor/UnrealEdEngine.h"
#include "Misc/App.h"
#include "Misc/Paths.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/EngineVersion.h"
#include "Interfaces/IPluginManager.h"
#include "Interfaces/IProjectManager.h"
#include "ProjectDescriptor.h"
// GameProjectGenerationModule not needed

void FMCPProjectCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_project_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_project_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        Data->SetStringField(TEXT("project_name"),   FApp::GetProjectName());
        Data->SetStringField(TEXT("project_file"),   FPaths::GetProjectFilePath());
        Data->SetStringField(TEXT("engine_version"), FEngineVersion::Current().ToString());
        Data->SetStringField(TEXT("build_version"),  FApp::GetBuildVersion());
        Data->SetStringField(TEXT("build_date"),     FApp::GetBuildDate());
        Data->SetStringField(TEXT("content_dir"),    FPaths::ProjectContentDir());
        Data->SetStringField(TEXT("saved_dir"),      FPaths::ProjectSavedDir());
        Data->SetBoolField  (TEXT("is_game"),        FApp::IsGame());
        Data->SetBoolField  (TEXT("has_editor"),     GIsEditor);

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_project_settings
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_project_settings"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Section  = GetStr(Params, TEXT("section"),  TEXT("/Script/EngineSettings.GeneralProjectSettings"));
        const FString Key      = GetStr(Params, TEXT("key"),      TEXT(""));
        const FString IniFile  = GetStr(Params, TEXT("ini_file"), TEXT("DefaultGame"));

        // Resolve ini file path
        FString ResolvedIni;
        if (IniFile.StartsWith(TEXT("/")))
        {
            ResolvedIni = IniFile;
        }
        else
        {
            ResolvedIni = FPaths::ProjectConfigDir() / IniFile + TEXT(".ini");
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        if (!Key.IsEmpty())
        {
            FString Value;
            if (GConfig->GetString(*Section, *Key, Value, ResolvedIni))
            {
                Data->SetStringField(TEXT("value"), Value);
            }
            else
            {
                Data->SetStringField(TEXT("value"), TEXT(""));
                Data->SetBoolField  (TEXT("found"),  false);
            }
        }
        else
        {
            // Return all keys in section
            TArray<FString> SectionKeys;
            GConfig->GetSection(*Section, SectionKeys, ResolvedIni);
            TArray<TSharedPtr<FJsonValue>> Entries;
            for (const FString& Raw : SectionKeys)
            {
                FString K, V;
                if (Raw.Split(TEXT("="), &K, &V))
                {
                    TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
                    Entry->SetStringField(TEXT("key"),   K.TrimStartAndEnd());
                    Entry->SetStringField(TEXT("value"), V.TrimStartAndEnd());
                    Entries.Add(MakeShared<FJsonValueObject>(Entry));
                }
            }
            Data->SetArrayField(TEXT("settings"), Entries);
        }

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // set_project_setting
    // -------------------------------------------------------------------------
    Router->Register(TEXT("set_project_setting"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Section = GetStr(Params, TEXT("section"), TEXT(""));
        const FString Key     = GetStr(Params, TEXT("key"),     TEXT(""));
        const FString Value   = GetStr(Params, TEXT("value"),   TEXT(""));
        const FString IniFile = GetStr(Params, TEXT("ini_file"),TEXT("DefaultGame"));

        if (Section.IsEmpty()) throw std::runtime_error("section is required");
        if (Key.IsEmpty())     throw std::runtime_error("key is required");

        FString ResolvedIni;
        if (IniFile.StartsWith(TEXT("/")))
        {
            ResolvedIni = IniFile;
        }
        else
        {
            ResolvedIni = FPaths::ProjectConfigDir() / IniFile + TEXT(".ini");
        }

        GConfig->SetString(*Section, *Key, *Value, ResolvedIni);
        GConfig->Flush(false, ResolvedIni);

        return Success();
    }));

    // -------------------------------------------------------------------------
    // list_plugins
    // -------------------------------------------------------------------------
    Router->Register(TEXT("list_plugins"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const bool bEnabledOnly = GetBool(Params, TEXT("enabled_only"), true);

        TArray<TSharedPtr<FJsonValue>> PluginArray;

        TArray<TSharedRef<IPlugin>> Plugins = bEnabledOnly
            ? IPluginManager::Get().GetEnabledPlugins()
            : IPluginManager::Get().GetDiscoveredPlugins();

        for (const TSharedRef<IPlugin>& Plugin : Plugins)
        {
            const FPluginDescriptor& Desc = Plugin->GetDescriptor();
            TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
            P->SetStringField(TEXT("name"),         Plugin->GetName());
            P->SetStringField(TEXT("friendly_name"),Desc.FriendlyName);
            P->SetStringField(TEXT("version"),      FString::Printf(TEXT("%d"), Desc.Version));
            P->SetStringField(TEXT("description"),  Desc.Description);
            P->SetStringField(TEXT("category"),     Desc.Category);
            P->SetStringField(TEXT("base_dir"),     Plugin->GetBaseDir());
            P->SetBoolField  (TEXT("enabled"),      Plugin->IsEnabled());
            P->SetBoolField  (TEXT("engine_plugin"), Plugin->GetLoadedFrom() == EPluginLoadedFrom::Engine);
            PluginArray.Add(MakeShared<FJsonValueObject>(P));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("plugins"), PluginArray);
        Data->SetNumberField(TEXT("count"),   PluginArray.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // get_engine_version
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_engine_version"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FEngineVersion& Ver = FEngineVersion::Current();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("full"),         Ver.ToString());
        Data->SetNumberField(TEXT("major"),        Ver.GetMajor());
        Data->SetNumberField(TEXT("minor"),        Ver.GetMinor());
        Data->SetNumberField(TEXT("patch"),        Ver.GetPatch());
        Data->SetNumberField(TEXT("changelist"),   (double)Ver.GetChangelist());
        Data->SetStringField(TEXT("branch"),       Ver.GetBranch());
        Data->SetStringField(TEXT("build_date"),   FApp::GetBuildDate());
        Data->SetStringField(TEXT("build_version"),FApp::GetBuildVersion());
        return SuccessWithData(Data);
    }));
}
