#include "MCPPythonBridge.h"
#include "IPythonScriptPlugin.h"
#include "PythonScriptTypes.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Base64.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include <stdexcept>

namespace
{
    const TCHAR* ResultMarker = TEXT("__MCP_RESULT__");
    const TCHAR* ErrorMarker  = TEXT("__MCP_ERROR__");

    FString JsonToString(const TSharedPtr<FJsonObject>& Obj)
    {
        FString Out;
        TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
            TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Out);
        FJsonSerializer::Serialize((Obj.IsValid() ? Obj : MakeShared<FJsonObject>()).ToSharedRef(), Writer);
        return Out;
    }

    TSharedPtr<FJsonObject> StringToJson(const FString& Str)
    {
        TSharedPtr<FJsonObject> Obj;
        TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Str);
        if (!FJsonSerializer::Deserialize(Reader, Obj)) return nullptr;
        return Obj;
    }

    [[noreturn]] void Fail(const FString& Message)
    {
        throw std::runtime_error(TCHAR_TO_UTF8(*Message));
    }
}

namespace MCPPythonBridge
{
    bool IsAvailable()
    {
        IPythonScriptPlugin* Py = IPythonScriptPlugin::Get();
        return Py && Py->IsPythonAvailable();
    }

    void RequireAvailable(const TCHAR* ToolName)
    {
        if (!IsAvailable())
        {
            Fail(FString::Printf(
                TEXT("%s needs the Python Editor Script Plugin (PythonScriptPlugin). Enable it in Edit > Plugins and restart the editor."),
                ToolName));
        }
    }

    FString GetPluginPythonDir()
    {
        TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UnrealMCPPro"));
        if (!Plugin.IsValid()) return FString();
        FString Dir = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Content") / TEXT("Python"));
        FPaths::NormalizeDirectoryName(Dir);
        return Dir;
    }

    static bool RunPython(const FString& Code, TArray<FPythonLogOutputEntry>& OutLog)
    {
        IPythonScriptPlugin* Py = IPythonScriptPlugin::Get();
        if (!Py) return false;

        FPythonCommandEx Cmd;
        Cmd.Command            = Code;
        Cmd.ExecutionMode      = EPythonCommandExecutionMode::ExecuteFile;
        Cmd.FileExecutionScope = EPythonFileExecutionScope::Private;
        Cmd.Flags              = EPythonCommandFlags::Unattended;
        const bool bOk = Py->ExecPythonCommandEx(Cmd);
        OutLog = MoveTemp(Cmd.LogOutput);
        if (!bOk && !Cmd.CommandResult.IsEmpty())
        {
            // ExecuteFile mode reports the exception/traceback in CommandResult
            FPythonLogOutputEntry Entry;
            Entry.Type = EPythonLogOutputType::Error;
            Entry.Output = Cmd.CommandResult;
            OutLog.Add(Entry);
        }
        return bOk;
    }

    bool ExecCode(const FString& Code, FString& OutOutput, FString& OutErrors)
    {
        // Run the user code inside a wrapper that prints the traceback to stdout with a marker:
        // the engine logs uncaught exceptions but does not return them in LogOutput.
        FTCHARToUTF8 Utf8(*Code);
        const FString CodeB64 = FBase64::Encode(TArray<uint8>((const uint8*)Utf8.Get(), Utf8.Length()));
        const FString Wrapped = FString::Printf(
            TEXT("import base64 as _mcp_b64, traceback as _mcp_tb\n")
            TEXT("_mcp_src = _mcp_b64.b64decode('%s').decode('utf-8')\n")
            TEXT("_mcp_ok = True\n")
            TEXT("try:\n")
            TEXT("    exec(compile(_mcp_src, '<mcp>', 'exec'), {'__name__': '__main__'})\n")
            TEXT("except BaseException:\n")
            TEXT("    _mcp_ok = False\n")
            TEXT("    print('__MCP_PYERR__' + _mcp_tb.format_exc())\n")
            TEXT("print('__MCP_PYDONE__' + str(_mcp_ok))\n"), *CodeB64);

        TArray<FPythonLogOutputEntry> Log;
        bool bOk = RunPython(Wrapped, Log);
        bool bUserOk = true;
        for (const FPythonLogOutputEntry& Entry : Log)
        {
            FString Text = Entry.Output;
            int32 Idx = Text.Find(TEXT("__MCP_PYDONE__"));
            if (Idx != INDEX_NONE)
            {
                bUserOk = Text.Mid(Idx + 14).TrimStartAndEnd() == TEXT("True");
                continue;
            }
            Idx = Text.Find(TEXT("__MCP_PYERR__"));
            if (Idx != INDEX_NONE)
            {
                OutErrors += Text.Mid(Idx + 13);
                continue;
            }
            FString& Dest = (Entry.Type == EPythonLogOutputType::Info) ? OutOutput : OutErrors;
            Dest += Text;
            if (!Text.EndsWith(TEXT("\n"))) Dest += TEXT("\n");
        }
        return bOk && bUserOk;
    }

    TSharedPtr<FJsonObject> RunTool(const FString& ToolName, const TSharedPtr<FJsonObject>& Params)
    {
        RequireAvailable(*ToolName);

        const FString PyDir = GetPluginPythonDir();
        if (PyDir.IsEmpty() || !FPaths::FileExists(PyDir / TEXT("mcp_pro_tools.py")))
            Fail(FString::Printf(TEXT("Plugin Python module missing: %s/mcp_pro_tools.py (reinstall the UnrealMCPPro plugin)"), *PyDir));

        // Params travel as base64(UTF-8 JSON) so no quoting/escaping issues reach Python source.
        const FString ParamsJson = JsonToString(Params);
        FTCHARToUTF8 Utf8(*ParamsJson);
        TArray<uint8> Bytes((const uint8*)Utf8.Get(), Utf8.Length());
        const FString ParamsB64 = FBase64::Encode(Bytes);

        const FString Code = FString::Printf(
            TEXT("import sys, importlib\n")
            TEXT("_mcp_dir = r'%s'\n")
            TEXT("if _mcp_dir not in sys.path:\n")
            TEXT("    sys.path.insert(0, _mcp_dir)\n")
            TEXT("import mcp_pro_tools\n")
            TEXT("importlib.reload(mcp_pro_tools)\n")
            TEXT("mcp_pro_tools.dispatch('%s', '%s')\n"),
            *PyDir, *ToolName, *ParamsB64);

        TArray<FPythonLogOutputEntry> Log;
        const bool bOk = RunPython(Code, Log);

        FString ResultJson, ErrorJson, Errors;
        for (const FPythonLogOutputEntry& Entry : Log)
        {
            int32 Idx = Entry.Output.Find(ResultMarker);
            if (Idx != INDEX_NONE)
            {
                ResultJson = Entry.Output.Mid(Idx + FCString::Strlen(ResultMarker)).TrimEnd();
                continue;
            }
            Idx = Entry.Output.Find(ErrorMarker);
            if (Idx != INDEX_NONE)
            {
                ErrorJson = Entry.Output.Mid(Idx + FCString::Strlen(ErrorMarker)).TrimEnd();
                continue;
            }
            if (Entry.Type == EPythonLogOutputType::Error)
                Errors += Entry.Output + TEXT("\n");
        }

        if (!ErrorJson.IsEmpty())
        {
            TSharedPtr<FJsonObject> Err = StringToJson(ErrorJson);
            FString Message = Err.IsValid() ? Err->GetStringField(TEXT("error")) : ErrorJson;
            Fail(FString::Printf(TEXT("%s failed: %s"), *ToolName, *Message));
        }
        if (ResultJson.IsEmpty())
        {
            Fail(FString::Printf(TEXT("%s: Python returned no result%s%s"), *ToolName,
                Errors.IsEmpty() ? TEXT("") : TEXT(": "), *Errors.Left(2000)));
        }
        TSharedPtr<FJsonObject> Data = StringToJson(ResultJson);
        if (!Data.IsValid())
            Fail(FString::Printf(TEXT("%s: could not parse Python result: %s"), *ToolName, *ResultJson.Left(500)));
        if (!bOk && !Errors.IsEmpty())
            Data->SetStringField(TEXT("python_warnings"), Errors.Left(2000));
        return Data;
    }
}
