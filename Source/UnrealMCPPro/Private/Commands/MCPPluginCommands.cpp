#include "Commands/MCPPluginCommands.h"
#include "MCPCommandRouter.h"
#include "Interfaces/IPluginManager.h"
#include "Interfaces/IProjectManager.h"
#include "ProjectDescriptor.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include <stdexcept>

void FMCPPluginCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // -------------------------------------------------------------------------
    // get_plugin_info
    // -------------------------------------------------------------------------
    Router->Register(TEXT("get_plugin_info"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString PluginName = GetStr(Params, TEXT("plugin_name"), TEXT(""));
        if (PluginName.IsEmpty()) throw std::runtime_error("plugin_name is required");

        IPluginManager& PluginManager = IPluginManager::Get();
        TSharedPtr<IPlugin> Plugin = PluginManager.FindPlugin(PluginName);
        if (!Plugin.IsValid())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Plugin not found: %s"), *PluginName)));

        const FPluginDescriptor& Desc = Plugin->GetDescriptor();

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("name"),         Plugin->GetName());
        Data->SetStringField(TEXT("friendly_name"), Desc.FriendlyName);
        Data->SetStringField(TEXT("description"),   Desc.Description);
        Data->SetStringField(TEXT("version"),       Desc.VersionName);
        Data->SetStringField(TEXT("category"),      Desc.Category);
        Data->SetStringField(TEXT("author"),        Desc.CreatedBy);
        Data->SetStringField(TEXT("author_url"),    Desc.CreatedByURL);
        Data->SetBoolField  (TEXT("enabled"),       Plugin->IsEnabled());
        Data->SetBoolField  (TEXT("is_engine_plugin"), Plugin->GetType() == EPluginType::Engine);
        Data->SetStringField(TEXT("base_dir"),      Plugin->GetBaseDir());
        Data->SetStringField(TEXT("plugin_file"),   Plugin->GetDescriptorFileName());
        Data->SetNumberField(TEXT("version_number"), (double)Desc.Version);

        // Modules list
        TArray<TSharedPtr<FJsonValue>> ModuleArr;
        for (const FModuleDescriptor& Mod : Desc.Modules)
        {
            TSharedPtr<FJsonObject> M = MakeShared<FJsonObject>();
            M->SetStringField(TEXT("name"), Mod.Name.ToString());
            ModuleArr.Add(MakeShared<FJsonValueObject>(M));
        }
        Data->SetArrayField(TEXT("modules"), ModuleArr);

        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // list_plugins
    // -------------------------------------------------------------------------
    Router->Register(TEXT("list_plugins"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const bool bEnabledOnly = GetBool(Params, TEXT("enabled_only"), false);

        IPluginManager& PluginManager = IPluginManager::Get();
        TArray<TSharedRef<IPlugin>> Plugins = PluginManager.GetDiscoveredPlugins();

        TArray<TSharedPtr<FJsonValue>> PluginArr;
        for (const TSharedRef<IPlugin>& Plugin : Plugins)
        {
            if (bEnabledOnly && !Plugin->IsEnabled()) continue;

            const FPluginDescriptor& Desc = Plugin->GetDescriptor();
            TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
            P->SetStringField(TEXT("name"),         Plugin->GetName());
            P->SetStringField(TEXT("friendly_name"), Desc.FriendlyName);
            P->SetStringField(TEXT("version"),      Desc.VersionName);
            P->SetStringField(TEXT("category"),     Desc.Category);
            P->SetBoolField  (TEXT("enabled"),      Plugin->IsEnabled());
            P->SetBoolField  (TEXT("is_engine"),    Plugin->GetType() == EPluginType::Engine);
            PluginArr.Add(MakeShared<FJsonValueObject>(P));
        }

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetArrayField (TEXT("plugins"), PluginArr);
        Data->SetNumberField(TEXT("count"),   (double)PluginArr.Num());
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // enable_plugin
    // -------------------------------------------------------------------------
    Router->Register(TEXT("enable_plugin"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString PluginName = GetStr(Params, TEXT("plugin_name"), TEXT(""));
        if (PluginName.IsEmpty()) throw std::runtime_error("plugin_name is required");

        IPluginManager& PluginManager = IPluginManager::Get();
        TSharedPtr<IPlugin> Plugin = PluginManager.FindPlugin(PluginName);
        if (!Plugin.IsValid())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Plugin not found: %s"), *PluginName)));

        if (Plugin->IsEnabled())
        {
            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetStringField(TEXT("plugin"),  PluginName);
            Data->SetBoolField  (TEXT("enabled"), true);
            Data->SetStringField(TEXT("note"),    TEXT("Plugin was already enabled"));
            return SuccessWithData(Data);
        }

        // Modify the project descriptor to enable the plugin
        FText FailReason;
        bool bRequiresRestart = false;
        bool bSuccess = IProjectManager::Get().SetPluginEnabled(
            *PluginName, true, FailReason);

        if (!bSuccess)
            throw std::runtime_error(TCHAR_TO_UTF8(*FailReason.ToString()));

        // Persist the .uproject change
        IProjectManager::Get().SaveCurrentProjectToDisk(FailReason);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("plugin"),           PluginName);
        Data->SetBoolField  (TEXT("enabled"),          true);
        Data->SetStringField(TEXT("note"),             TEXT("Plugin enabled. A restart may be required for module changes to take effect."));
        return SuccessWithData(Data);
    }));

    // -------------------------------------------------------------------------
    // disable_plugin
    // -------------------------------------------------------------------------
    Router->Register(TEXT("disable_plugin"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString PluginName = GetStr(Params, TEXT("plugin_name"), TEXT(""));
        if (PluginName.IsEmpty()) throw std::runtime_error("plugin_name is required");

        IPluginManager& PluginManager = IPluginManager::Get();
        TSharedPtr<IPlugin> Plugin = PluginManager.FindPlugin(PluginName);
        if (!Plugin.IsValid())
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Plugin not found: %s"), *PluginName)));

        if (!Plugin->IsEnabled())
        {
            TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
            Data->SetStringField(TEXT("plugin"),  PluginName);
            Data->SetBoolField  (TEXT("enabled"), false);
            Data->SetStringField(TEXT("note"),    TEXT("Plugin was already disabled"));
            return SuccessWithData(Data);
        }

        FText FailReason;
        bool bSuccess = IProjectManager::Get().SetPluginEnabled(
            *PluginName, false, FailReason);

        if (!bSuccess)
            throw std::runtime_error(TCHAR_TO_UTF8(*FailReason.ToString()));

        IProjectManager::Get().SaveCurrentProjectToDisk(FailReason);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("plugin"),  PluginName);
        Data->SetBoolField  (TEXT("enabled"), false);
        Data->SetStringField(TEXT("note"),    TEXT("Plugin disabled. A restart may be required."));
        return SuccessWithData(Data);
    }));
}
