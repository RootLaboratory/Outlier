#include "Network/OutlierArenaProcessSubsystem.h"
#include "Logging/OutlierLog.h"

#include "Common/TcpSocketBuilder.h"
#include "Containers/Ticker.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "IPAddress.h"
#include "Interfaces/IPv4/IPv4Address.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "OutlierArenaSettings.h"
#include "SocketSubsystem.h"
#include "Sockets.h"
#include "UObject/UObjectGlobals.h"

namespace
{
constexpr float ControlPollIntervalSeconds = 0.1f;
constexpr double WorkerConnectRetrySeconds = 0.5;
constexpr int32 SocketReadChunkSize = 4096;
}

bool UOutlierArenaProcessSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer) || !IsRunningDedicatedServer())
	{
		return false;
	}

	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const bool bIsWorker = FParse::Param(FCommandLine::Get(), TEXT("OutlierArenaWorker"));
	return Settings
		&& ((bIsWorker && Settings->bUseArenaControlChannel)
			|| (!bIsWorker && Settings->bUseProcessManager));
}

void UOutlierArenaProcessSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	bWorkerMode = FParse::Param(FCommandLine::Get(), TEXT("OutlierArenaWorker"));

	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	if (!Settings)
	{
		return;
	}

	ControlPort = Settings->ArenaControlPort;
	if (bWorkerMode)
	{
		FParse::Value(FCommandLine::Get(), TEXT("ArenaSlot="), WorkerSlotId);
		FParse::Value(FCommandLine::Get(), TEXT("ArenaControlPort="), ControlPort);
		FParse::Value(FCommandLine::Get(), TEXT("port="), WorkerListenPort);
		if (WorkerSlotId < 0 || ControlPort <= 0)
		{
			UE_LOG(LogTemp, Error, TEXT("[ArenaProcess] Invalid Worker control arguments"));
			return;
		}

		const double CurrentTime = FPlatformTime::Seconds();
		LastLobbyContactAt = CurrentTime;
		LastWorkerHeartbeatSentAt = CurrentTime;
		ConnectWorkerControl();
	}
	else if (Settings->bUseArenaControlChannel)
	{
		// GameInstance 서브시스템은 Lobby가 게임 포트를 바인딩하기 전에 초기화된다.
		FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UOutlierArenaProcessSubsystem::HandleLobbyMapLoaded);
	}
	else
	{
		return;
	}

	TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &UOutlierArenaProcessSubsystem::Tick),
		ControlPollIntervalSeconds);
}

void UOutlierArenaProcessSubsystem::Deinitialize()
{
	bShuttingDown = true;
	FCoreUObjectDelegates::PostLoadMapWithWorld.RemoveAll(this);
	if (TickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		TickerHandle.Reset();
	}

	DestroySocket(WorkerControlSocket);
	for (int32 ConnectionIndex = LobbyConnections.Num() - 1; ConnectionIndex >= 0; --ConnectionIndex)
	{
		CloseLobbyConnection(ConnectionIndex);
	}
	DestroySocket(ListenerSocket);

	if (bLobbyManagerActive)
	{
		for (FWorkerRuntime& Runtime : WorkerRuntimes)
		{
			if (Runtime.ProcessHandle.IsValid())
			{
				FPlatformProcess::TerminateProc(Runtime.ProcessHandle, true);
				FPlatformProcess::CloseProc(Runtime.ProcessHandle);
			}
		}
	}

	WorkerRuntimes.Reset();
	Super::Deinitialize();
}

void UOutlierArenaProcessSubsystem::HandleLobbyMapLoaded(UWorld* LobbyWorld)
{
	if (!LobbyWorld || LobbyWorld->GetGameInstance() != GetGameInstance()
		|| LobbyWorld->GetNetMode() != NM_DedicatedServer)
	{
		return;
	}

	FCoreUObjectDelegates::PostLoadMapWithWorld.RemoveAll(this);
	UNetDriver* NetDriver = LobbyWorld->GetNetDriver();
	const TSharedPtr<const FInternetAddr> LocalAddress = NetDriver ? NetDriver->GetLocalAddr() : nullptr;
	if (!LocalAddress || LocalAddress->GetPort() <= 0)
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaProcess] Lobby game port unavailable; no Arena Workers started"));
		return;
	}

	StartLobbyManager(LocalAddress->GetPort());
}

void UOutlierArenaProcessSubsystem::StartLobbyManager(int32 LobbyPort)
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const int32 BasePort = Settings->ArenaBasePort;
	if (BasePort < 1 || BasePort > MAX_uint16 || ControlPort < 1 || ControlPort > MAX_uint16)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaProcess] Invalid ArenaBasePort=%d or ArenaControlPort=%d; ports must be in 1..65535"),
			BasePort, ControlPort);
		return;
	}

	SlotRegistry.Initialize(
		Settings->ResolveArenaWorkerHost(),
		BasePort,
		Settings->StaticArenaSlots);
	const int32 Count = SlotRegistry.Num();
	const int32 LastPort = BasePort + Count - 1;
	OUTLIER_LOG(Network, LogTemp, Display, TEXT("[ArenaProcess] RequestedCount=%d AppliedCount=%d GamePorts=%d..%d SupportedCount=%d..%d"),
		Settings->StaticArenaSlots, Count, BasePort, LastPort,
		FOutlierArenaSlotRegistry::MinSlotCount, FOutlierArenaSlotRegistry::MaxSlotCount);
	if (LastPort > MAX_uint16)
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaProcess] Arena game port range %d..%d exceeds 65535"), BasePort, LastPort);
		return;
	}
	if (LobbyPort >= BasePort && LobbyPort <= LastPort)
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaProcess] Arena game port range %d..%d overlaps Lobby game port %d"),
			BasePort, LastPort, LobbyPort);
		return;
	}
	if (!StartControlListener())
	{
		return;
	}

	WorkerRuntimes.SetNum(Count);
	bLobbyManagerActive = true;
	for (int32 SlotId = 0; SlotId < Count; ++SlotId)
	{
		LaunchWorker(SlotId);
	}
}

bool UOutlierArenaProcessSubsystem::StartControlListener()
{
	ListenerSocket = FTcpSocketBuilder(TEXT("OutlierArenaControlListener"))
		.AsReusable()
		.BoundToAddress(FIPv4Address::InternalLoopback)
		.BoundToPort(ControlPort)
		.Listening(FMath::Max(8, SlotRegistry.Num()))
		.AsNonBlocking();
	if (!ListenerSocket)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaProcess] Failed to listen on 127.0.0.1:%d"),
			ControlPort);
		return false;
	}

	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaProcess] Control listener ready on 127.0.0.1:%d"),
		ControlPort);
	return true;
}

bool UOutlierArenaProcessSubsystem::LaunchWorker(int32 SlotId)
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	FOutlierArenaSlotRecord* Slot = SlotRegistry.FindSlot(SlotId);
	if (!Settings || !Slot || !WorkerRuntimes.IsValidIndex(SlotId))
	{
		return false;
	}

	FWorkerRuntime& Runtime = WorkerRuntimes[SlotId];
	Runtime.bControlConnectedOnce = false;
	Runtime.bTerminationRequested = false;
	const FString Executable = ResolveWorkerExecutable();
	const FString Arguments = BuildWorkerArguments(SlotId, Slot->Port);
	uint32 ProcessId = 0;
	Runtime.ProcessHandle = FPlatformProcess::CreateProc(
		*Executable,
		*Arguments,
		false,
		true,
		true,
		&ProcessId,
		0,
		*FPaths::GetPath(Executable),
		nullptr,
		nullptr);

	const double CurrentTime = FPlatformTime::Seconds();
	Runtime.StateChangedAt = CurrentTime;
	if (!Runtime.ProcessHandle.IsValid() || ProcessId == 0)
	{
		++Runtime.RestartAttempts;
		Runtime.RestartAt = CurrentTime + Settings->ArenaWorkerRestartDelaySeconds;
		SlotRegistry.MarkFailed(SlotId);
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaProcess] Failed to launch Worker Slot=%d Executable=%s"),
			SlotId,
			*Executable);
		return false;
	}

	SlotRegistry.MarkStarting(SlotId, ProcessId);
	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaProcess] Worker launched Slot=%d PID=%u Address=%s"),
		SlotId,
		ProcessId,
		*Slot->Address);
	return true;
}

bool UOutlierArenaProcessSubsystem::Tick(float DeltaTime)
{
	(void)DeltaTime;
	if (bShuttingDown)
	{
		return false;
	}

	const double CurrentTime = FPlatformTime::Seconds();
	if (bWorkerMode)
	{
		PollWorker(CurrentTime);
	}
	else if (bLobbyManagerActive)
	{
		PollLobby(CurrentTime);
	}
	return true;
}

void UOutlierArenaProcessSubsystem::PollLobby(double CurrentTime)
{
	AcceptControlConnections();
	PollControlConnections();
	PollWorkerProcesses(CurrentTime);
}

void UOutlierArenaProcessSubsystem::AcceptControlConnections()
{
	if (!ListenerSocket)
	{
		return;
	}

	bool bHasPendingConnection = false;
	while (ListenerSocket->HasPendingConnection(bHasPendingConnection) && bHasPendingConnection)
	{
		FSocket* AcceptedSocket = ListenerSocket->Accept(
			TEXT("OutlierArenaWorkerControl"));
		if (!AcceptedSocket)
		{
			return;
		}

		AcceptedSocket->SetNonBlocking(true);
		AcceptedSocket->SetNoDelay(true);
		FControlConnection& Connection = LobbyConnections.AddDefaulted_GetRef();
		Connection.Socket = AcceptedSocket;
	}
}

void UOutlierArenaProcessSubsystem::PollControlConnections()
{
	for (int32 ConnectionIndex = LobbyConnections.Num() - 1;
		ConnectionIndex >= 0;
		--ConnectionIndex)
	{
		FControlConnection& Connection = LobbyConnections[ConnectionIndex];
		if (!Connection.Socket
			|| Connection.Socket->GetConnectionState() != SCS_Connected
			|| !ReceiveMessages(
				Connection.Socket,
				Connection.ReceiveBuffer,
				[this, &Connection](const FOutlierArenaControlMessage& Message)
				{
					HandleLobbyMessage(Connection, Message);
				}))
		{
			CloseLobbyConnection(ConnectionIndex);
		}
	}
}

void UOutlierArenaProcessSubsystem::PollWorkerProcesses(double CurrentTime)
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	if (!Settings)
	{
		return;
	}

	for (int32 SlotId = 0; SlotId < WorkerRuntimes.Num(); ++SlotId)
	{
		FWorkerRuntime& Runtime = WorkerRuntimes[SlotId];
		const FOutlierArenaSlotRecord* Slot = SlotRegistry.FindSlot(SlotId);
		if (!Slot)
		{
			continue;
		}

		if (Runtime.ProcessHandle.IsValid()
			&& !FPlatformProcess::IsProcRunning(Runtime.ProcessHandle))
		{
			HandleWorkerStopped(SlotId, CurrentTime);
			continue;
		}

		if (Runtime.ProcessHandle.IsValid())
		{
			if (Runtime.bTerminationRequested)
			{
				continue;
			}

			const double TimeInState = CurrentTime - Runtime.StateChangedAt;
			const TCHAR* TerminationReason = nullptr;
			if (Slot->State == EOutlierArenaSlotState::Releasing)
			{
				// 클라이언트의 Lobby 이동 시간과 Worker가 프로세스를 정리할 유예 시간을 준다.
				const double ReleaseTimeout = FMath::Max(Settings->ArenaWorkerExitTimeoutSeconds, 0.1f)
					+ FMath::Max(Settings->ArenaWorkerHeartbeatTimeoutSeconds, 1.0f);
				if (TimeInState >= ReleaseTimeout)
				{
					TerminationReason = TEXT("Worker release timeout");
				}
			}
			else if (!Runtime.ControlSocket && Runtime.bControlConnectedOnce)
			{
				TerminationReason = TEXT("Worker control connection closed");
			}
			else if (Slot->State == EOutlierArenaSlotState::Starting
				&& TimeInState > Settings->ArenaWorkerReadyTimeoutSeconds)
			{
				TerminationReason = TEXT("Worker Ready timeout");
			}

			if (TerminationReason)
			{
				UE_LOG(LogTemp, Warning, TEXT("[ArenaProcess] %s Slot=%d PID=%u"),
					TerminationReason, SlotId, Slot->ProcessId);
				// 실제 종료가 확인될 때까지 핸들을 유지해 교체 Worker가 같은 포트를 선점하지 않게 한다.
				Runtime.bTerminationRequested = true;
				FPlatformProcess::TerminateProc(Runtime.ProcessHandle, true);
			}
			continue;
		}

		if (Slot->State == EOutlierArenaSlotState::Failed
			&& Runtime.RestartAttempts <= Settings->MaxArenaWorkerRestartAttempts
			&& CurrentTime >= Runtime.RestartAt)
		{
			LaunchWorker(SlotId);
		}
	}
}

void UOutlierArenaProcessSubsystem::HandleLobbyMessage(
	FControlConnection& Connection,
	const FOutlierArenaControlMessage& Message)
{
	FOutlierArenaSlotRecord* Slot = SlotRegistry.FindSlot(Message.SlotId);
	if (!Slot || !WorkerRuntimes.IsValidIndex(Message.SlotId)
		|| Message.ProcessId != Slot->ProcessId)
	{
		UE_LOG(LogTemp, Warning, TEXT("[ArenaProcess] Rejected unknown Worker control message"));
		return;
	}

	FWorkerRuntime& Runtime = WorkerRuntimes[Message.SlotId];
	if (Runtime.bTerminationRequested)
	{
		return;
	}

	switch (Message.Type)
	{
	case EOutlierArenaControlMessageType::Starting:
		if (Slot->State != EOutlierArenaSlotState::Starting)
		{
			return;
		}
		Connection.SlotId = Message.SlotId;
		Runtime.ControlSocket = Connection.Socket;
		Runtime.bControlConnectedOnce = true;
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaProcess] Worker Starting connected Slot=%d PID=%u"),
			Message.SlotId,
			Message.ProcessId);
		break;

	case EOutlierArenaControlMessageType::Ready:
		if (!SlotRegistry.MarkReady(Message.SlotId, Message.ProcessId))
		{
			return;
		}
		Connection.SlotId = Message.SlotId;
		Runtime.ControlSocket = Connection.Socket;
		Runtime.bControlConnectedOnce = true;
		Runtime.RestartAttempts = 0;
		Runtime.StateChangedAt = FPlatformTime::Seconds();
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaProcess] Worker Ready Slot=%d PID=%u"),
			Message.SlotId,
			Message.ProcessId);
		OnSlotReady.Broadcast();
		break;

	case EOutlierArenaControlMessageType::InMatch:
		if (SlotRegistry.MarkInMatch(Message.SlotId, Message.MatchId))
		{
			Runtime.StateChangedAt = FPlatformTime::Seconds();
		}
		break;

	case EOutlierArenaControlMessageType::Releasing:
		if (SlotRegistry.MarkReleasing(Message.SlotId, Message.MatchId))
		{
			Runtime.StateChangedAt = FPlatformTime::Seconds();
			OUTLIER_LOG(Network, LogTemp, Display,
				TEXT("[ArenaProcess] Worker Releasing Slot=%d PID=%u Match=%s"),
				Message.SlotId, Message.ProcessId, *Message.MatchId.ToString());
		}
		break;

	case EOutlierArenaControlMessageType::Heartbeat:
		// 그대로 되돌려준다. Worker는 이 응답이 끊기면 스스로 종료한다.
		SendMessage(Connection.Socket, Message);
		break;

	default:
		break;
	}
}

void UOutlierArenaProcessSubsystem::HandleWorkerStopped(
	int32 SlotId,
	double CurrentTime)
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	FOutlierArenaSlotRecord* Slot = SlotRegistry.FindSlot(SlotId);
	if (!Settings || !Slot || !WorkerRuntimes.IsValidIndex(SlotId))
	{
		return;
	}

	FWorkerRuntime& Runtime = WorkerRuntimes[SlotId];
	const bool bExpectedExit = Slot->State == EOutlierArenaSlotState::Releasing;
	if (Runtime.ProcessHandle.IsValid())
	{
		FPlatformProcess::CloseProc(Runtime.ProcessHandle);
	}

	for (int32 ConnectionIndex = LobbyConnections.Num() - 1;
		ConnectionIndex >= 0;
		--ConnectionIndex)
	{
		if (LobbyConnections[ConnectionIndex].Socket == Runtime.ControlSocket)
		{
			CloseLobbyConnection(ConnectionIndex);
			break;
		}
	}
	Runtime.ControlSocket = nullptr;
	Runtime.bControlConnectedOnce = false;
	Runtime.RestartAttempts = bExpectedExit ? 0 : Runtime.RestartAttempts + 1;
	Runtime.RestartAt = CurrentTime + Settings->ArenaWorkerRestartDelaySeconds;
	Runtime.StateChangedAt = CurrentTime;
	SlotRegistry.MarkFailed(SlotId);

	if (bExpectedExit)
	{
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaProcess] Worker stopped Slot=%d Expected=true RestartAttempt=%d"),
			SlotId,
			Runtime.RestartAttempts);
	}
	else
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaProcess] Worker stopped Slot=%d Expected=false RestartAttempt=%d"),
			SlotId,
			Runtime.RestartAttempts);
	}
}

void UOutlierArenaProcessSubsystem::CloseLobbyConnection(int32 ConnectionIndex)
{
	if (!LobbyConnections.IsValidIndex(ConnectionIndex))
	{
		return;
	}

	FControlConnection& Connection = LobbyConnections[ConnectionIndex];
	if (WorkerRuntimes.IsValidIndex(Connection.SlotId)
		&& WorkerRuntimes[Connection.SlotId].ControlSocket == Connection.Socket)
	{
		WorkerRuntimes[Connection.SlotId].ControlSocket = nullptr;
	}
	DestroySocket(Connection.Socket);
	LobbyConnections.RemoveAtSwap(ConnectionIndex, 1, EAllowShrinking::No);
}

bool UOutlierArenaProcessSubsystem::TryAllocateReadySlot(
	const FGuid& MatchId,
	FString& OutAddress,
	int32& OutSlotId,
	const FOutlierMatchSaveContext& SaveContext)
{
	OutAddress.Reset();
	OutSlotId = INDEX_NONE;
	if (!bLobbyManagerActive)
	{
		return false;
	}

	FOutlierArenaSlotRecord Slot;
	if (!SlotRegistry.TryAllocate(MatchId, Slot)
		|| !WorkerRuntimes.IsValidIndex(Slot.SlotId))
	{
		return false;
	}
	if (!WorkerRuntimes[Slot.SlotId].ControlSocket)
	{
		SlotRegistry.ReleaseAllocation(MatchId);
		return false;
	}

	FOutlierArenaControlMessage Message;
	Message.Type = EOutlierArenaControlMessageType::Allocate;
	Message.SlotId = Slot.SlotId;
	Message.MatchId = MatchId;
	Message.SaveContext = SaveContext;
	if (!SendMessage(WorkerRuntimes[Slot.SlotId].ControlSocket, Message))
	{
		SlotRegistry.ReleaseAllocation(MatchId);
		return false;
	}

	OutAddress = Slot.Address;
	OutSlotId = Slot.SlotId;
	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaProcess] Slot allocated Slot=%d Match=%s Address=%s"),
		OutSlotId,
		*MatchId.ToString(),
		*OutAddress);
	return true;
}

bool UOutlierArenaProcessSubsystem::TryGetAssignedSaveContext(
	const FGuid& MatchId, FOutlierMatchSaveContext& OutContext) const
{
	OutContext = FOutlierMatchSaveContext();
	if (!MatchId.IsValid() || WorkerExpectedMatchId != MatchId
		|| !WorkerSaveContext.IsValid())
	{
		return false;
	}
	OutContext = WorkerSaveContext;
	return true;
}

void UOutlierArenaProcessSubsystem::ReleaseAllocation(const FGuid& MatchId)
{
	for (const FOutlierArenaSlotRecord& Slot : SlotRegistry.GetSlots())
	{
		if (Slot.MatchId != MatchId || !WorkerRuntimes.IsValidIndex(Slot.SlotId))
		{
			continue;
		}

		FOutlierArenaControlMessage Message;
		Message.Type = EOutlierArenaControlMessageType::Release;
		Message.SlotId = Slot.SlotId;
		Message.MatchId = MatchId;
		SendMessage(WorkerRuntimes[Slot.SlotId].ControlSocket, Message);
		break;
	}
	SlotRegistry.ReleaseAllocation(MatchId);
	OnSlotReady.Broadcast();
}

void UOutlierArenaProcessSubsystem::NotifyArenaWorldReady(UWorld* ArenaWorld)
{
	if (!bWorkerMode || bArenaWorldReady)
	{
		return;
	}

	// 요청한 포트를 실제로 잡지 못했다면 Lobby가 이 Slot의 주소로 안내한 클라이언트는
	// 영영 도착하지 못한다. 조용히 살아 있으면서 포트만 점유하는 대신 즉시 종료한다.
	if (!VerifyWorkerListenPort(ArenaWorld))
	{
		ShutdownWorker(TEXT("Arena Worker failed to bind its assigned port"));
		return;
	}

	bArenaWorldReady = true;
	if (WorkerControlSocket)
	{
		if (!SendWorkerMessage(EOutlierArenaControlMessageType::Ready))
		{
			DestroySocket(WorkerControlSocket);
		}
	}
	else
	{
		ConnectWorkerControl();
	}
}

void UOutlierArenaProcessSubsystem::NotifyWorkerInMatch(const FGuid& MatchId)
{
	if (bWorkerMode && WorkerExpectedMatchId == MatchId)
	{
		SendWorkerMessage(EOutlierArenaControlMessageType::InMatch, MatchId);
	}
}

void UOutlierArenaProcessSubsystem::NotifyWorkerReleasing(const FGuid& MatchId)
{
	if (bWorkerMode && WorkerExpectedMatchId == MatchId)
	{
		SendWorkerMessage(EOutlierArenaControlMessageType::Releasing, MatchId);
	}
}

bool UOutlierArenaProcessSubsystem::CanWorkerAcceptMatch(const FGuid& MatchId) const
{
	// 제어 채널 없이 직접 실행한 Worker는 기존 수동 QA 경로를 유지한다.
	return !bWorkerMode
		|| !WorkerControlSocket
		|| (WorkerExpectedMatchId.IsValid() && WorkerExpectedMatchId == MatchId);
}

bool UOutlierArenaProcessSubsystem::VerifyWorkerListenPort(UWorld* ArenaWorld) const
{
	if (WorkerListenPort <= 0)
	{
		// -port 인자가 없으면 검증할 기준이 없다. 수동 QA 실행 경로를 막지 않는다.
		return true;
	}

	// GetLocalAddr()가 non-const라 NetDriver도 non-const로 받는다.
	UNetDriver* NetDriver = ArenaWorld ? ArenaWorld->GetNetDriver() : nullptr;
	if (!NetDriver)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaProcess] Worker Slot=%d has no NetDriver on the arena world"),
			WorkerSlotId);
		return false;
	}

	const TSharedPtr<const FInternetAddr> LocalAddr = NetDriver->GetLocalAddr();
	if (!LocalAddr.IsValid())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaProcess] Worker Slot=%d could not resolve its local address"),
			WorkerSlotId);
		return false;
	}

	const int32 ActualPort = LocalAddr->GetPort();
	if (ActualPort != WorkerListenPort)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaProcess] Worker Slot=%d bound port %d but %d was requested. ")
			TEXT("Another process is likely holding the port."),
			WorkerSlotId,
			ActualPort,
			WorkerListenPort);
		return false;
	}

	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaProcess] Worker Slot=%d listening on requested port %d"),
		WorkerSlotId,
		ActualPort);
	return true;
}

void UOutlierArenaProcessSubsystem::ShutdownWorker(const FString& Reason)
{
	UE_LOG(LogTemp, Error, TEXT("[ArenaProcess] %s"), *Reason);
	DestroySocket(WorkerControlSocket);
	RequestEngineExit(Reason);
}

void UOutlierArenaProcessSubsystem::PollWorker(double CurrentTime)
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const double HeartbeatTimeout = Settings
		? FMath::Max(Settings->ArenaWorkerHeartbeatTimeoutSeconds, 1.0f)
		: 15.0;

	if (!WorkerControlSocket)
	{
		// 재연결도 못 하는 상태가 타임아웃만큼 이어지면 Lobby가 사라진 것으로 본다.
		if (CurrentTime - LastLobbyContactAt >= HeartbeatTimeout)
		{
			ShutdownWorker(TEXT("Arena Worker could not reach the Lobby control channel"));
			return;
		}

		if (CurrentTime - LastWorkerConnectAttempt >= WorkerConnectRetrySeconds)
		{
			ConnectWorkerControl();
		}
		return;
	}

	if (WorkerControlSocket->GetConnectionState() != SCS_Connected
		|| !ReceiveMessages(
			WorkerControlSocket,
			WorkerReceiveBuffer,
			[this](const FOutlierArenaControlMessage& Message)
			{
				HandleWorkerMessage(Message);
			}))
	{
		DestroySocket(WorkerControlSocket);
		ShutdownWorker(TEXT("Arena Worker control connection lost"));
		return;
	}

	// TCP는 이쪽에서 송신하기 전까지 Peer 소멸을 알려주지 않는다. Heartbeat 송신 실패와
	// 응답 타임아웃이 Lobby가 죽었는지 확인하는 유일한 수단이다.
	const double HeartbeatInterval = Settings
		? FMath::Max(Settings->ArenaWorkerHeartbeatIntervalSeconds, 0.5f)
		: 2.0;
	if (CurrentTime - LastWorkerHeartbeatSentAt >= HeartbeatInterval)
	{
		LastWorkerHeartbeatSentAt = CurrentTime;
		if (!SendWorkerMessage(EOutlierArenaControlMessageType::Heartbeat))
		{
			DestroySocket(WorkerControlSocket);
			ShutdownWorker(TEXT("Arena Worker failed to send heartbeat to the Lobby"));
			return;
		}
	}

	if (CurrentTime - LastLobbyContactAt >= HeartbeatTimeout)
	{
		ShutdownWorker(TEXT("Arena Worker heartbeat timed out. Lobby is gone"));
	}
}

bool UOutlierArenaProcessSubsystem::ConnectWorkerControl()
{
	LastWorkerConnectAttempt = FPlatformTime::Seconds();
	DestroySocket(WorkerControlSocket);

	bool bValidAddress = false;
	TSharedRef<FInternetAddr> Address = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)
		->CreateInternetAddr();
	Address->SetIp(TEXT("127.0.0.1"), bValidAddress);
	Address->SetPort(ControlPort);
	if (!bValidAddress)
	{
		return false;
	}

	WorkerControlSocket = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->CreateSocket(
		NAME_Stream,
		TEXT("OutlierArenaWorkerControl"),
		false);
	if (!WorkerControlSocket)
	{
		return false;
	}

	WorkerControlSocket->SetNoDelay(true);
	WorkerControlSocket->SetNonBlocking(false);
	if (!WorkerControlSocket->Connect(*Address))
	{
		DestroySocket(WorkerControlSocket);
		return false;
	}
	WorkerControlSocket->SetNonBlocking(true);

	const EOutlierArenaControlMessageType InitialMessageType = bArenaWorldReady
		? EOutlierArenaControlMessageType::Ready
		: EOutlierArenaControlMessageType::Starting;
	if (!SendWorkerMessage(InitialMessageType))
	{
		DestroySocket(WorkerControlSocket);
		return false;
	}

	// 연결에 성공한 순간은 Lobby가 살아 있다는 증거이므로 타임아웃 기준을 갱신한다.
	LastLobbyContactAt = FPlatformTime::Seconds();
	LastWorkerHeartbeatSentAt = LastLobbyContactAt;
	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaProcess] Worker control connected Slot=%d State=%s"),
		WorkerSlotId,
		bArenaWorldReady ? TEXT("Ready") : TEXT("Starting"));
	return true;
}

void UOutlierArenaProcessSubsystem::HandleWorkerMessage(
	const FOutlierArenaControlMessage& Message)
{
	if (Message.SlotId != WorkerSlotId)
	{
		return;
	}

	// 어떤 메시지든 Lobby가 살아 있다는 증거다.
	LastLobbyContactAt = FPlatformTime::Seconds();

	if (Message.Type == EOutlierArenaControlMessageType::Allocate)
	{
		if (!WorkerExpectedMatchId.IsValid())
		{
			WorkerExpectedMatchId = Message.MatchId;
			WorkerSaveContext = Message.SaveContext;
		}
	}
	else if (Message.Type == EOutlierArenaControlMessageType::Release
		&& WorkerExpectedMatchId == Message.MatchId)
	{
		WorkerExpectedMatchId.Invalidate();
		WorkerSaveContext = FOutlierMatchSaveContext();
	}
}

bool UOutlierArenaProcessSubsystem::SendWorkerMessage(
	EOutlierArenaControlMessageType Type,
	const FGuid& MatchId)
{
	FOutlierArenaControlMessage Message;
	Message.Type = Type;
	Message.SlotId = WorkerSlotId;
	Message.ProcessId = FPlatformProcess::GetCurrentProcessId();
	Message.MatchId = MatchId;
	return SendMessage(WorkerControlSocket, Message);
}

bool UOutlierArenaProcessSubsystem::SendMessage(
	FSocket* Socket,
	const FOutlierArenaControlMessage& Message) const
{
	if (!Socket)
	{
		return false;
	}

	TArray<uint8> Frame;
	if (!OutlierArenaControl::EncodeFrame(Message, Frame))
	{
		return false;
	}

	int32 TotalSent = 0;
	while (TotalSent < Frame.Num())
	{
		int32 Sent = 0;
		if (!Socket->Send(Frame.GetData() + TotalSent, Frame.Num() - TotalSent, Sent)
			|| Sent <= 0)
		{
			return false;
		}
		TotalSent += Sent;
	}
	return true;
}

bool UOutlierArenaProcessSubsystem::ReceiveMessages(
	FSocket* Socket,
	TArray<uint8>& ReceiveBuffer,
	TFunctionRef<void(const FOutlierArenaControlMessage&)> Handler) const
{
	uint32 PendingBytes = 0;
	while (Socket->HasPendingData(PendingBytes) && PendingBytes > 0)
	{
		const int32 BytesToRead = FMath::Min<int32>(PendingBytes, SocketReadChunkSize);
		const int32 Offset = ReceiveBuffer.AddUninitialized(BytesToRead);
		int32 BytesRead = 0;
		if (!Socket->Recv(ReceiveBuffer.GetData() + Offset, BytesToRead, BytesRead)
			|| BytesRead <= 0)
		{
			ReceiveBuffer.SetNum(Offset, EAllowShrinking::No);
			return false;
		}
		ReceiveBuffer.SetNum(Offset + BytesRead, EAllowShrinking::No);
	}

	while (!ReceiveBuffer.IsEmpty())
	{
		FOutlierArenaControlMessage Message;
		FString Error;
		const EOutlierArenaFrameDecodeResult Result = OutlierArenaControl::TryDecodeFrame(
			ReceiveBuffer,
			Message,
			Error);
		if (Result == EOutlierArenaFrameDecodeResult::NeedMoreData)
		{
			break;
		}
		if (Result == EOutlierArenaFrameDecodeResult::Invalid)
		{
			UE_LOG(LogTemp, Warning, TEXT("[ArenaProcess] %s"), *Error);
			return false;
		}
		Handler(Message);
	}
	return true;
}

void UOutlierArenaProcessSubsystem::DestroySocket(FSocket*& Socket) const
{
	if (!Socket)
	{
		return;
	}

	Socket->Close();
	ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
	Socket = nullptr;
}

FString UOutlierArenaProcessSubsystem::ResolveWorkerExecutable() const
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const FString ConfiguredPath = Settings
		? Settings->ArenaWorkerExecutablePath.TrimStartAndEnd()
		: FString();
	return ConfiguredPath.IsEmpty()
		? FPlatformProcess::ExecutablePath()
		: FPaths::ConvertRelativePathToFull(ConfiguredPath);
}

FString UOutlierArenaProcessSubsystem::BuildWorkerArguments(
	int32 SlotId,
	int32 WorkerPort) const
{
	FString Arguments;
#if WITH_EDITOR
	FString ProjectFile = FPaths::GetProjectFilePath();
	if (ProjectFile.IsEmpty())
	{
		ProjectFile = FPaths::ConvertRelativePathToFull(
			FString::Printf(TEXT("%s.uproject"), FApp::GetProjectName()));
	}
	Arguments += FString::Printf(TEXT("\"%s\" "), *ProjectFile);
#endif

	const FString LogDirectory = FPaths::ConvertRelativePathToFull(
		FPaths::Combine(FPaths::ProjectLogDir(), TEXT("ArenaWorkers")));
	IFileManager::Get().MakeDirectory(*LogDirectory, true);
	const FString WorkerLogPath = FPaths::Combine(
		LogDirectory,
		FString::Printf(TEXT("ArenaWorker%d.log"), SlotId));
	Arguments += FString::Printf(
		TEXT("-server -unattended -log -stdout -FullStdOutLogOutput ")
		TEXT("-abslog=\"%s\" -port=%d -OutlierArenaWorker ")
		TEXT("-ArenaSlot=%d -ArenaControlPort=%d"),
		*WorkerLogPath,
		WorkerPort,
		SlotId,
		ControlPort);

	// 포트가 이미 사용 중이면 해당 Slot만 기동에 실패하도록 할당된 포트만 시도한다.
	Arguments += TEXT(" -ini:Engine:[/Script/OnlineSubsystemUtils.IpNetDriver]:MaxPortCountToTry=0");

	// 자식 프로세스에도 실제 Lobby 복귀 주소를 전달한다.
	Arguments += FString::Printf(TEXT(" -LobbyAddress=\"%s\""),
		*GetDefault<UOutlierArenaSettings>()->ResolveLobbyAddress());

	float AutoCompleteSeconds = 0.0f;
	if (FParse::Value(
		FCommandLine::Get(),
		TEXT("OutlierArenaAutoCompleteSeconds="),
		AutoCompleteSeconds)
		&& AutoCompleteSeconds > 0.0f)
	{
		Arguments += FString::Printf(
			TEXT(" -OutlierArenaAutoCompleteSeconds=%.3f"),
			AutoCompleteSeconds);
	}
	return Arguments;
}
