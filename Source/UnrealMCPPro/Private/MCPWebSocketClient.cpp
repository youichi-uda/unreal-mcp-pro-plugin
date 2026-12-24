#include "MCPWebSocketClient.h"
#include "MCPCommandRouter.h"
#include "MCPJsonRpc.h"
#include "WebSocketsModule.h"
#include "IWebSocket.h"
#include "Misc/App.h"
#include "Containers/Ticker.h"
#include "Async/Async.h"

FMCPWebSocketClient::FMCPWebSocketClient(TSharedRef<FMCPCommandRouter> InRouter)
    : Router(InRouter)
    , TimeSinceLastReconnect(RECONNECT_INTERVAL) // connect immediately on first tick
    , bRunning(false)
{
}

FMCPWebSocketClient::~FMCPWebSocketClient()
{
    Stop();
}

void FMCPWebSocketClient::Start()
{
    if (bRunning) return;
    bRunning = true;

    FModuleManager::LoadModuleChecked<FWebSocketsModule>(TEXT("WebSockets"));

    TickHandle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateLambda([this](float DeltaTime) -> bool
        {
            OnTick(DeltaTime);
            return true;
        }),
        0.0f // every frame: commands are drained here
    );

    UE_LOG(LogTemp, Log, TEXT("[MCP] WebSocket client started, scanning ports %d-%d"), BASE_PORT, MAX_PORT);
}

void FMCPWebSocketClient::Stop()
{
    bRunning = false;

    if (TickHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
        TickHandle.Reset();
    }

    for (auto& Pair : Connections)
    {
        if (Pair.Value.IsValid() && Pair.Value->IsConnected())
        {
            Pair.Value->Close();
        }
    }
    Connections.Empty();
}

bool FMCPWebSocketClient::IsConnected() const
{
    for (const auto& Pair : Connections)
    {
        if (Pair.Value.IsValid() && Pair.Value->IsConnected())
            return true;
    }
    return false;
}

void FMCPWebSocketClient::OnTick(float DeltaTime)
{
    TPair<int32, FString> Msg;
    int32 Budget = 64;
    while (Budget-- > 0 && PendingMessages.Dequeue(Msg))
    {
        ProcessMessage(Msg.Key, Msg.Value);
    }

    TimeSinceLastReconnect += DeltaTime;
    if (TimeSinceLastReconnect >= RECONNECT_INTERVAL)
    {
        TimeSinceLastReconnect = 0.0f;
        TryConnect();
    }
}

void FMCPWebSocketClient::TryConnect()
{
    for (int32 Port = BASE_PORT; Port <= MAX_PORT; Port++)
    {
        // Skip already connected ports
        if (TSharedPtr<IWebSocket>* Existing = Connections.Find(Port))
        {
            if (Existing->IsValid() && (*Existing)->IsConnected())
                continue;
        }

        FString Url = FString::Printf(TEXT("ws://127.0.0.1:%d"), Port);
        // libwebsockets sends "Origin: http://127.0.0.1"; this header (which browsers cannot set
        // on a WebSocket) tells the MCP server the connection comes from the editor plugin.
        TMap<FString, FString> UpgradeHeaders;
        UpgradeHeaders.Add(TEXT("X-Unreal-MCP-Client"), TEXT("UnrealMCPPro"));
        // Which editor this is: the server keeps to the first one, and takes the same one back at once
        UpgradeHeaders.Add(TEXT("X-Unreal-MCP-Editor"), FApp::GetInstanceId().ToString());
        TSharedPtr<IWebSocket> WebSocket = FWebSocketsModule::Get().CreateWebSocket(Url, TEXT("ws"), UpgradeHeaders);

        int32 CapturedPort = Port;

        WebSocket->OnConnected().AddLambda([this, CapturedPort]()
        {
            OnConnected(CapturedPort);
        });

        WebSocket->OnConnectionError().AddLambda([this, CapturedPort](const FString& Error)
        {
            OnConnectionError(CapturedPort, Error);
        });

        WebSocket->OnClosed().AddLambda([this, CapturedPort](int32 StatusCode, const FString& Reason, bool bWasClean)
        {
            OnClosed(CapturedPort, StatusCode, Reason, bWasClean);
        });

        WebSocket->OnMessage().AddLambda([this, CapturedPort](const FString& Message)
        {
            OnMessage(CapturedPort, Message);
        });

        Connections.Add(Port, WebSocket);
        WebSocket->Connect();
    }
}

void FMCPWebSocketClient::OnConnected(int32 Port)
{
    UE_LOG(LogTemp, Log, TEXT("[MCP] Connected to MCP server on port %d"), Port);
}

void FMCPWebSocketClient::OnConnectionError(int32 Port, const FString& Error)
{
    // Silent - server not running on this port is expected
    Connections.Remove(Port);
}

void FMCPWebSocketClient::OnClosed(int32 Port, int32 StatusCode, const FString& Reason, bool bWasClean)
{
    UE_LOG(LogTemp, Log, TEXT("[MCP] Disconnected from port %d (code=%d, reason=%s)"), Port, StatusCode, *Reason);
    Connections.Remove(Port);
}

void FMCPWebSocketClient::OnMessage(int32 Port, const FString& Message)
{
    // Executed in OnTick from the core ticker, never in the middle of a world tick
    PendingMessages.Enqueue(TPair<int32, FString>(Port, Message));
}

void FMCPWebSocketClient::ProcessMessage(int32 Port, const FString& Message)
{
    FMCPJsonRpcRequest Request;
    if (!FMCPJsonRpcRequest::Parse(Message, Request))
    {
        UE_LOG(LogTemp, Warning, TEXT("[MCP] Failed to parse JSON-RPC request: %s"), *Message);
        return;
    }

    // Handle ping
    if (Request.Method == TEXT("ping"))
    {
        SendText(Port, MCPJsonRpc::CreatePongResponse());
        return;
    }

    FString Response = Router->Dispatch(Request);
    SendText(Port, Response);
}

void FMCPWebSocketClient::SendText(int32 Port, const FString& Text)
{
    TSharedPtr<IWebSocket>* WS = Connections.Find(Port);
    if (WS && WS->IsValid() && (*WS)->IsConnected())
    {
        (*WS)->Send(Text);
    }
}
