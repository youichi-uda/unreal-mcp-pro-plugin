#include "Commands/MCPPythonCommands.h"
#include "MCPCommandRouter.h"
#include "Editor.h"
#include "ScopedTransaction.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"
#include "Modules/ModuleManager.h"
#include "Engine/World.h"
#include "MCPPythonBridge.h"
#include "Misc/Base64.h"

// IPythonScriptPlugin interface for executing Python code
// Loaded dynamically to avoid hard compile dependency
namespace MCPPythonHelper
{
    static IModuleInterface* GetPythonModule()
    {
        return FModuleManager::Get().GetModule(TEXT("PythonScriptPlugin"));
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
        MCPPythonBridge::RequireAvailable(TEXT("execute_python"));

        FString Output, Errors;
        const bool bOk = MCPPythonBridge::ExecCode(Script, Output, Errors);
        if (!bOk)
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Python error:\n%s%s"),
                *Errors.Left(4000), Output.IsEmpty() ? TEXT("") : *(TEXT("\nOutput:\n") + Output.Left(2000)))));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField  (TEXT("executed"), true);
        Data->SetStringField(TEXT("output"),   Output.Left(20000));
        if (!Errors.IsEmpty()) Data->SetStringField(TEXT("warnings"), Errors.Left(4000));
        return SuccessWithData(Data);
    }));

    // run_python_script
    Router->Register(TEXT("run_python_script"), FMCPCommandHandler::CreateLambda(
        [](const TSharedPtr<FJsonObject>& Params) -> TSharedPtr<FJsonObject>
    {
        const FString Given = GetStr(Params, TEXT("file_path"), TEXT(""));
        if (Given.IsEmpty()) throw std::runtime_error("file_path is required");
        MCPPythonBridge::RequireAvailable(TEXT("run_python_script"));

        const FString FilePath = FPaths::ConvertRelativePathToFull(Given);
        if (!IFileManager::Get().FileExists(*FilePath))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("Script file not found: %s"), *FilePath)));

        // The "py" console command says yes even if the script fails, so the file runs as execute_python runs code.
        // The path and the arguments travel as base64 of UTF-8: no quoting reaches the Python source.
        const auto Encode = [](const FString& Text)
        {
            FTCHARToUTF8 Utf8(*Text);
            return FString(TEXT("_mcp_b64.b64decode('")) + FBase64::Encode(TArray<uint8>((const uint8*)Utf8.Get(), Utf8.Length())) + TEXT("').decode('utf-8')");
        };
        TArray<FString> Argv = { Encode(FilePath) };
        for (const FString& Arg : GetStrArray(Params, TEXT("args"))) Argv.Add(Encode(Arg));
        const FString Code = FString::Printf(
            TEXT("import sys, os, base64 as _mcp_b64\n")
            TEXT("_argv, _path = sys.argv, list(sys.path)\n")
            TEXT("sys.argv = [%s]\n")
            TEXT("sys.path.insert(0, os.path.dirname(sys.argv[0]))\n")
            TEXT("try:\n")
            TEXT("    with open(sys.argv[0], 'rb') as _f:\n")
            TEXT("        _code = compile(_f.read(), sys.argv[0], 'exec')\n")
            TEXT("    exec(_code, {'__name__': '__main__', '__file__': sys.argv[0], '__builtins__': __builtins__})\n")
            TEXT("except SystemExit as _e:\n")
            TEXT("    if _e.code not in (None, 0):\n")
            TEXT("        raise\n")
            TEXT("finally:\n")
            TEXT("    sys.argv, sys.path[:] = _argv, _path\n"), *FString::Join(Argv, TEXT(", ")));

        FString Output, Errors;
        if (!MCPPythonBridge::ExecCode(Code, Output, Errors))
            throw std::runtime_error(TCHAR_TO_UTF8(*FString::Printf(TEXT("The script stopped with an error:\n%s%s"),
                *Errors.Right(4000), Output.IsEmpty() ? TEXT("") : *(TEXT("\nOutput:\n") + Output.Left(2000)))));

        TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
        Data->SetBoolField  (TEXT("executed"),  true);
        Data->SetStringField(TEXT("file_path"), FilePath);
        Data->SetStringField(TEXT("output"),    Output.Left(20000));
        if (!Errors.IsEmpty()) Data->SetStringField(TEXT("warnings"), Errors.Left(4000));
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
