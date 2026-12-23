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
#include <stdexcept>
// GameProjectGenerationModule not needed

/** "DefaultGame", "DefaultGame.ini" or "Game" -> "Game": the project's Config/Default<Type>.ini. */
static FString IniType(const FString& IniFile)
{
    FString Type = IniFile;
    if (Type.EndsWith(TEXT(".ini"))) Type.LeftChopInline(4);
    if (Type.StartsWith(TEXT("Default"))) Type.RightChopInline(7);
    if (Type.IsEmpty() || Type.Contains(TEXT("/")) || Type.Contains(TEXT("\\")) || Type.Contains(TEXT(".")))
        throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("ini_file '%s': use the name of a file in the project's Config folder, such as DefaultGame or DefaultEngine"), *IniFile)));
    return Type;
}

static FString IniPath(const FString& Type) { return FPaths::ProjectConfigDir() / FString::Printf(TEXT("Default%s.ini"), *Type); }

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

        // Straight from the disk. The copy GConfig keeps of such a file shows values that were never written.
        const FString Type = IniType(IniFile);
        const FString ResolvedIni = IniPath(Type);
        FConfigFile File;
        if (FPaths::FileExists(ResolvedIni)) File.Read(ResolvedIni);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        if (!Key.IsEmpty())
        {
            FString Value;
            if (File.GetString(*Section, *Key, Value))
            {
                Data->SetStringField(TEXT("value"), Value);
                Data->SetBoolField  (TEXT("found"),  true);
            }
            else
            {
                Data->SetStringField(TEXT("value"), TEXT(""));
                Data->SetBoolField  (TEXT("found"),  false);
            }
            // With the engine's defaults and the other layers
            FString InUse;
            if (GConfig->GetString(*Section, *Key, InUse, GConfig->GetConfigFilename(*Type)))
                Data->SetStringField(TEXT("value_in_use"), InUse);
        }
        else
        {
            // Return all keys in section
            TArray<TSharedPtr<FJsonValue>> Entries;
            if (const FConfigSection* Found = File.FindSection(Section))
            {
                for (const auto& Pair : *Found)
                {
                    TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
                    Entry->SetStringField(TEXT("key"),   Pair.Key.ToString());
                    Entry->SetStringField(TEXT("value"), Pair.Value.GetValue());
                    Entries.Add(MakeShared<FJsonValueObject>(Entry));
                }
            }
            else
            {
                Data->SetBoolField(TEXT("found"), false);
            }
            Data->SetArrayField(TEXT("settings"), Entries);
        }
        Data->SetStringField(TEXT("file"), ResolvedIni);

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

        const FString Type = IniType(IniFile);
        const FString ResolvedIni = IniPath(Type);

        // SetString() + Flush() on the path of a Default*.ini changes only a copy in memory: the engine marks such files
        // "do not save", and Flush() still returns true. This call edits the file and keeps its other lines.
        const bool bSet = GConfig->SetInSectionOfStaticLayer(*Section, FName(*Key), Value, GConfig->GetConfigFilename(*Type),
            FString::Printf(TEXT("/Config/Default%s.ini"), *Type), /*bWriteFile=*/true);
        if (!bSet)
        {
            // The engine has not loaded this file: it is new, or belongs to a plugin
            FConfigFile One;
            One.SetString(*Section, *Key, *Value);
            One.UpdateSinglePropertyInSection(*ResolvedIni, *Key, *Section);
        }

        // Believe the disk only
        FConfigFile OnDisk;
        if (FPaths::FileExists(ResolvedIni)) OnDisk.Read(ResolvedIni);
        FString Now;
        const bool bThere = OnDisk.GetString(*Section, *Key, Now);
        if (!bThere || Now != Value)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("%s was not written: it has %s for [%s] %s (is the file read-only or not checked out?)"),
                *ResolvedIni, bThere ? *(TEXT("'") + Now + TEXT("'")) : TEXT("no value"), *Section, *Key)));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("file"),  ResolvedIni);
        Data->SetStringField(TEXT("value"), Now);
        Data->SetStringField(TEXT("note"),  TEXT("Written to the file. Most settings are read when the editor starts, so restart it to use the new value"));
        return SuccessWithData(Data);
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
