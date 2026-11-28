#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Runs editor Python inside the plugin and returns structured results.
 *
 * Tools whose editor APIs are only practical from Python live in
 * Content/Python/mcp_pro_tools.py. RunTool() calls mcp_pro_tools.dispatch(),
 * which prints a single "__MCP_RESULT__<json>" or "__MCP_ERROR__<json>" line;
 * that line is parsed back here. Failures throw std::runtime_error so the
 * router reports a JSON-RPC error (the MCP client then sees isError).
 */
namespace MCPPythonBridge
{
    /** True when the PythonScriptPlugin is loaded and initialized. */
    bool IsAvailable();

    /** Throws a descriptive error when Python is not available. */
    void RequireAvailable(const TCHAR* ToolName);

    /** Run mcp_pro_tools.dispatch(ToolName, Params) and return its result object ("data" payload). */
    TSharedPtr<FJsonObject> RunTool(const FString& ToolName, const TSharedPtr<FJsonObject>& Params);

    /**
     * Execute arbitrary Python (file-mode, multiple statements allowed).
     * Returns true on success. OutOutput receives stdout/info lines, OutErrors receives
     * warnings/errors (including tracebacks).
     */
    bool ExecCode(const FString& Code, FString& OutOutput, FString& OutErrors);

    /** Absolute path of the plugin's Content/Python directory. */
    FString GetPluginPythonDir();
}
