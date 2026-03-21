#include "Commands/MCPPythonCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "Modules/ModuleManager.h"
#include "Engine/World.h"

// IPythonScriptPlugin interface for executing Python code
// Loaded dynamically to avoid hard compile dependency
namespace MCPPythonHelper
{
    static IModuleInterface* GetPythonModule()
    {
        return FModuleManager::Get().GetModule(TEXT("PythonScriptPlugin"));
    }

    // Execute a Python string via GEngine->Exec which routes through the Python plugin
    static bool ExecPython(const FString& Script, UWorld* World)
    {
        if (!GEngine) return false;
        const FString Cmd = FString::Printf(TEXT("py \"%s\""), *Script.Replace(TEXT("\""), TEXT("'")));
        return GEngine->Exec(World, *Cmd);
    }

    static bool ExecPythonFile(const FString& FilePath, UWorld* World)
    {
        if (!GEngine) return false;
        const FString Cmd = FString::Printf(TEXT("py \"%s\""), *FilePath);
        return GEngine->Exec(World, *Cmd);
    }
}

void FMCPPythonCommands::Register(TSharedRef<FMCPCommandRouter> Router)
{
    // execute_python
    Router->Register(TEXT("execute_python"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Script = GetStr(Params, TEXT("script"), TEXT(""));
        if (Script.IsEmpty()) throw std::runtime_error("script is required");

        if (!MCPPythonHelper::GetPythonModule())
            throw std::runtime_error("PythonScriptPlugin is not loaded. Enable it in Plugins settings.");

        UWorld* World = GetEditorWorld();

        // Use GEditor->Exec for Python execution via the py command
        const FString PythonCmd = FString::Printf(TEXT("py %s"), *Script);
        bool bOk = GEditor->Exec(World, *PythonCmd);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField  (TEXT("executed"),    bOk);
        Data->SetStringField(TEXT("script"),      Script);
        Data->SetStringField(TEXT("note"),        TEXT("Output appears in the Unreal Output Log. Use get_output_log to see Python print() output."));
        return SuccessWithData(Data);
    }));

    // run_python_script
    Router->Register(TEXT("run_python_script"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString FilePath = GetStr(Params, TEXT("file_path"), TEXT(""));
        if (FilePath.IsEmpty()) throw std::runtime_error("file_path is required");

        if (!MCPPythonHelper::GetPythonModule())
            throw std::runtime_error("PythonScriptPlugin is not loaded. Enable it in Plugins settings.");

        // Verify file exists
        if (!IFileManager::Get().FileExists(*FilePath))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Script file not found: %s"), *FilePath)));

        UWorld* World = GetEditorWorld();

        const FString PythonCmd = FString::Printf(TEXT("py \"%s\""), *FilePath);
        bool bOk = GEditor->Exec(World, *PythonCmd);

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField  (TEXT("executed"),    bOk);
        Data->SetStringField(TEXT("file_path"),   FilePath);
        Data->SetStringField(TEXT("note"),        TEXT("Output appears in the Unreal Output Log. Use get_output_log to see Python print() output."));
        return SuccessWithData(Data);
    }));

    // get_python_paths
    Router->Register(TEXT("get_python_paths"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();

        const bool bPythonAvailable = MCPPythonHelper::GetPythonModule() != nullptr;
        Data->SetBoolField(TEXT("python_plugin_loaded"), bPythonAvailable);

        // Report standard Unreal Python search paths
        TArray<TSharedPtr<FJsonValue>> PathArr;

        // Engine Python scripts
        auto AddPath = [&](const FString& Path)
        {
            if (IFileManager::Get().DirectoryExists(*Path))
                PathArr.Add(MakeShared<FJsonValueString>(FPaths::ConvertRelativePathToFull(Path)));
        };

        AddPath(FPaths::EngineContentDir() / TEXT("Python"));
        AddPath(FPaths::ProjectContentDir() / TEXT("Python"));
        AddPath(FPaths::ProjectDir() / TEXT("Content/Python"));

        // Engine script paths
        AddPath(FPaths::EngineDir() / TEXT("Plugins/Experimental/PythonScriptPlugin/Content/Python"));

        // Project plugin paths
        const FString PluginsDir = FPaths::ProjectPluginsDir();
        if (IFileManager::Get().DirectoryExists(*PluginsDir))
        {
            TArray<FString> PluginDirs;
            IFileManager::Get().FindFiles(PluginDirs, *(PluginsDir / TEXT("*")), false, true);
            for (const FString& PluginDir : PluginDirs)
            {
                AddPath(PluginsDir / PluginDir / TEXT("Content/Python"));
            }
        }

        Data->SetArrayField (TEXT("python_paths"), PathArr);
        Data->SetNumberField(TEXT("path_count"),   (double)PathArr.Num());

        // Project Python directory (absolute)
        Data->SetStringField(TEXT("project_python_dir"),
            FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir() / TEXT("Python")));
        Data->SetStringField(TEXT("engine_python_dir"),
            FPaths::ConvertRelativePathToFull(FPaths::EngineContentDir() / TEXT("Python")));

        return SuccessWithData(Data);
    }));
}
