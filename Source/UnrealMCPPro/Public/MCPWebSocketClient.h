#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "IWebSocket.h"
#include "Containers/Queue.h"

class FMCPCommandRouter;

class FMCPWebSocketClient
{
public:
    FMCPWebSocketClient(TSharedRef<FMCPCommandRouter> InRouter);
    ~FMCPWebSocketClient();

    void Start();
    void Stop();
    bool IsConnected() const;

private:
    void OnTick(float DeltaTime);
    void TryConnect();
    void OnConnected(int32 Port);
    void OnConnectionError(int32 Port, const FString& Error);
    void OnClosed(int32 Port, int32 StatusCode, const FString& Reason, bool bWasClean);
    void OnMessage(int32 Port, const FString& Message);
    void ProcessMessage(int32 Port, const FString& Message);
    void SendText(int32 Port, const FString& Text);

    static constexpr int32 BASE_PORT = 6705;
    static constexpr int32 MAX_PORT = 6709;
    static constexpr float RECONNECT_INTERVAL = 3.0f;

    /** Messages are executed from the core ticker (outside UWorld::Tick): map loads and
        actor/level changes are not safe from task-graph callbacks that can run mid-tick. */
    TQueue<TPair<int32, FString>, EQueueMode::Mpsc> PendingMessages;

    TSharedRef<FMCPCommandRouter> Router;
    TMap<int32, TSharedPtr<IWebSocket>> Connections;
    FTSTicker::FDelegateHandle TickHandle;
    float TimeSinceLastReconnect;
    bool bRunning;
};
