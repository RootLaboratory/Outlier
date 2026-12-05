// Fill out your copyright notice in the Description page of Project Settings.


#include "OutlierGameInstance.h"
#include "Logging/OutlierLog.h"
#include "OutlierArenaSettings.h"
#include "OutlierGameMode.h"
#include "AbilitySystemGlobals.h"
#include "Cinematic/OutlierCinematicSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Engine/NetDriver.h"
#include "Engine/NetConnection.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Misc/CommandLine.h"
#include "Network/OutlierArenaProcessSubsystem.h"
#include "Network/OutlierArenaSubsystem.h"
#include "UI/LoadingWidget.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ConfigCacheIni.h"
#include "HAL/FileManager.h"
#include "Containers/Ticker.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Text/STextBlock.h"

void UOutlierGameInstance::Init()
{
	Super::Init();
	if (!IsRunningDedicatedServer())
	{
		const FString IdentityPath = FPaths::Combine(
			FPaths::ProjectSavedDir(), TEXT("Checkpoint"), TEXT("LocalIdentity.txt"));
		FString IdentityText;
		TArray<FString> Lines;
		if (FFileHelper::LoadFileToString(IdentityText, *IdentityPath))
		{
			IdentityText.ParseIntoArrayLines(Lines);
			if (Lines.Num() >= 1)
			{
				FGuid::Parse(Lines[0], LocalPlayerId);
			}
			if (Lines.Num() >= 3)
			{
				FGuid::Parse(Lines[1], LocalSaveId);
				FGuid::Parse(Lines[2], LocalResumeKey);
			}
		}
		if (!LocalPlayerId.IsValid())
		{
			LocalPlayerId = FGuid::NewGuid();
			LocalSaveId.Invalidate();
			LocalResumeKey.Invalidate();
			if (!SaveLocalIdentity())
			{
				LocalPlayerId.Invalidate();
			}
		}
	}

	// GAS 전역 초기화. GameplayCue 매니저를 만들고 GameplayCueNotifyPaths( DefaultGame.ini )를
	// 스캔해 Notify 클래스를 로드하는 지점이다. 이 호출이 없으면 매니저가 아무 데서나 지연 생성되고,
	// 그 타이밍에 따라 큐 노티파이 로드가 통째로 누락된다 ( 매핑표에는 있는데 클래스는 0개인 상태 ).
	// Attribute / Effect / Ability 는 이것 없이도 돌기 때문에 GameplayCue 를 붙이기 전까지는 드러나지 않는다.
	UAbilitySystemGlobals::Get().InitGlobalData();

	FCoreUObjectDelegates::PreLoadMapWithContext.AddUObject(this, &UOutlierGameInstance::HandlePreLoadMap);
	FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UOutlierGameInstance::HandlePostLoadMap);
	if (GEngine)
	{
		NetworkFailureHandle = GEngine->OnNetworkFailure().AddUObject(
			this,
			&UOutlierGameInstance::HandleNetworkFailure);
		TravelFailureHandle = GEngine->OnTravelFailure().AddUObject(
			this, &UOutlierGameInstance::HandleTravelFailure);
	}
}

bool UOutlierGameInstance::GetLocalPlayerId(FGuid& OutPlayerId) const
{
	OutPlayerId = LocalPlayerId;
	return OutPlayerId.IsValid();
}

bool UOutlierGameInstance::GetLocalSaveCredentials(
	FGuid& OutSaveId, FGuid& OutResumeKey) const
{
	OutSaveId = LocalSaveId;
	OutResumeKey = LocalResumeKey;
	return LocalSaveId.IsValid() && LocalResumeKey.IsValid();
}

bool UOutlierGameInstance::SaveLocalIdentity() const
{
	if (!LocalPlayerId.IsValid())
	{
		return false;
	}
	const FString Directory = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Checkpoint"));
	IFileManager& Files = IFileManager::Get();
	if (!Files.DirectoryExists(*Directory) && !Files.MakeDirectory(*Directory, true))
	{
		return false;
	}
	const FString Path = FPaths::Combine(Directory, TEXT("LocalIdentity.txt"));
	const FString Pending = Path + TEXT(".tmp");
	const FString Contents = FString::Printf(TEXT("%s\n%s\n%s\n"),
		*LocalPlayerId.ToString(EGuidFormats::Digits),
		*LocalSaveId.ToString(EGuidFormats::Digits),
		*LocalResumeKey.ToString(EGuidFormats::Digits));
	if (!FFileHelper::SaveStringToFile(Contents, *Pending))
	{
		return false;
	}
	if (!Files.Move(*Path, *Pending, true))
	{
		Files.Delete(*Pending);
		return false;
	}
	return true;
}

bool UOutlierGameInstance::StoreLocalSaveCredentials(
	const FGuid& SaveId, const FGuid& ResumeKey)
{
	if (!LocalPlayerId.IsValid() || !SaveId.IsValid() || !ResumeKey.IsValid())
	{
		return false;
	}
	const FGuid PreviousSaveId = LocalSaveId;
	const FGuid PreviousResumeKey = LocalResumeKey;
	LocalSaveId = SaveId;
	LocalResumeKey = ResumeKey;
	if (SaveLocalIdentity())
	{
		return true;
	}
	LocalSaveId = PreviousSaveId;
	LocalResumeKey = PreviousResumeKey;
	return false;
}

void UOutlierGameInstance::Shutdown()
{
	RemoveArenaRecoveryFailureNotice();
	if (ArenaWorkerBootstrapTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaWorkerBootstrapTickerHandle);
		ArenaWorkerBootstrapTickerHandle.Reset();
	}
	if (ArenaReconnectTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaReconnectTickerHandle);
		ArenaReconnectTickerHandle.Reset();
	}

	if (GEngine && NetworkFailureHandle.IsValid())
	{
		GEngine->OnNetworkFailure().Remove(NetworkFailureHandle);
		NetworkFailureHandle.Reset();
	}
	if (GEngine && TravelFailureHandle.IsValid())
	{
		GEngine->OnTravelFailure().Remove(TravelFailureHandle);
		TravelFailureHandle.Reset();
	}

	Super::Shutdown();
}

void UOutlierGameInstance::NotifyArenaHandoffStarted(const FString& ArenaUrl)
{
	ResetTitleReturn();
	ArenaRecoveryFailureReason.Reset();
	RemoveArenaRecoveryFailureNotice();
	bArenaRecoveryExitRequested = false;
	bLobbyReturnInFlight = false;
	LobbyReturnDeadlineSeconds = 0.0;
	bArenaHandoffActive = true;
	bLobbyRecoveryQueued = false;
	bLobbyRecoveryAttempted = false;
	// 재접속도 처음 Handoff와 같은 MatchId/PlayerId/Role 옵션을 보내야 Worker가
	// 시작된 매치의 원래 자리에 다시 받아주므로 주소 전체를 보관한다.
	LastArenaHandoffUrl = ArenaUrl;
	CompleteArenaReconnectAttempt();
}

void UOutlierGameInstance::NotifyListenReconnectToken(const FGuid& Token)
{
	const UWorld* World = GetWorld();
	const UNetDriver* NetDriver = World ? World->GetNetDriver() : nullptr;
	UNetConnection* ServerConnection = NetDriver ? NetDriver->ServerConnection : nullptr;
	if (!Token.IsValid() || !World || World->GetNetMode() != NM_Client || !ServerConnection)
	{
		return;
	}

	const FString Address = ServerConnection->LowLevelGetRemoteAddress(true);
	if (Address.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("[ListenReconnect] Could not capture host address"));
		return;
	}
	LastListenReconnectUrl = FString::Printf(TEXT("%s?ListenReconnect=%s"),
		*Address, *Token.ToString());
	bArenaRecoveryExitRequested = false;
	// Listen은 별도 Arena 월드가 아닌 스트리밍 인스턴스이므로 맵 이름 대신
	// 새 서버 Controller의 이 RPC 수신을 재접속 성공 신호로 사용한다.
	CompleteArenaReconnectAttempt();
	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ListenReconnect] Guest reconnect route is ready"));
}

void UOutlierGameInstance::PrepareForExplicitLeave()
{
	ResetTitleReturn();
	// 사용자가 직접 나가는 경우에는 뒤이어 발생하는 연결 종료를 장애로 오인해
	// 이전 Worker URL로 재접속하면 안 된다. Travel 전에 Handoff 수명을 여기서 끝낸다.
	ResetArenaHandoffState();
	ResetListenReconnectState();
	bLobbyReturnInFlight = false;
	LobbyReturnDeadlineSeconds = 0.0;
}

void UOutlierGameInstance::ResetTitleReturn()
{
	bTitleReturnPending = false;
	bTitleReturnTravelRequested = false;
	TitleReturnDeadlineSeconds = 0.0;
}

void UOutlierGameInstance::PrepareForTitleReturn(bool bWaitForServerTravel)
{
	if (bTitleReturnPending)
	{
		return;
	}
	PrepareForExplicitLeave();
	bQuitAfterExplicitLeave = false;
	bTitleReturnPending = true;
	// -Connect 실행 인자가 있어도 타이틀 도착 후 이전 서버로 자동 접속하지 않는다.
	bTriedConnect = true;
	if (bWaitForServerTravel)
	{
		TitleReturnDeadlineSeconds = FPlatformTime::Seconds() + 30.0;
		EnsureArenaReconnectTicker();
	}
	else
	{
		FinishTitleReturn();
	}
}

void UOutlierGameInstance::FinishTitleReturn()
{
	if (!bTitleReturnPending || bTitleReturnTravelRequested || !GetWorld())
	{
		return;
	}
	// 로비 도착/연결 실패/시간 초과가 경합해도 로컬 타이틀 Travel은 한 번만 요청한다.
	bTitleReturnTravelRequested = true;
	CompleteArenaReconnectAttempt();
	ReturnToMainMenu();
}

void UOutlierGameInstance::HandleArenaRecoveryFailure(const FString& Reason)
{
	SetArenaRecoveryFailureReason(Reason);
	UE_LOG(LogTemp, Warning, TEXT("[ArenaReturn] Recovery failed: %s"), *Reason);
	ReturnAfterArenaRecoveryFailure(bArenaHandoffActive);
}

void UOutlierGameInstance::SetArenaRecoveryFailureReason(const FString& Reason)
{
	ArenaRecoveryFailureReason = Reason;
}

void UOutlierGameInstance::RemoveArenaRecoveryFailureNotice()
{
	if (ArenaRecoveryFailureNotice.IsValid() && ArenaRecoveryFailureViewport.IsValid())
	{
		ArenaRecoveryFailureViewport->RemoveViewportWidgetContent(ArenaRecoveryFailureNotice.ToSharedRef());
	}
	ArenaRecoveryFailureNotice.Reset();
	ArenaRecoveryFailureViewport.Reset();
}

void UOutlierGameInstance::ShowArenaRecoveryFailureNotice()
{
	UGameViewportClient* Viewport = GetGameViewportClient();
	if (ArenaRecoveryFailureReason.IsEmpty() || !Viewport || ArenaRecoveryFailureNotice.IsValid())
	{
		return;
	}
	const TWeakObjectPtr<UOutlierGameInstance> WeakThis(this);
	// 기존 GameOver UI가 없어도 복귀한 화면에서 실패 이유를 확인할 수 있다.
	// 명시적 이탈 정리는 이 문구를 지우지 않고, 확인하거나 새 매치에 진입할 때만 끝낸다.
	ArenaRecoveryFailureNotice = SNew(SBorder)
		.Padding(24.0f)
		.HAlign(HAlign_Center).VAlign(VAlign_Center)
		.BorderBackgroundColor(FLinearColor(0.0f, 0.0f, 0.0f, 0.9f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 16.0f)
			[
				SNew(STextBlock).Text(FText::FromString(ArenaRecoveryFailureReason)).WrapTextAt(640.0f)
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SNew(SButton).Text(NSLOCTEXT("Outlier", "RecoveryFailureDismiss", "확인"))
				.OnClicked_Lambda([WeakThis]()
				{
					if (UOutlierGameInstance* Instance = WeakThis.Get())
					{
						Instance->ArenaRecoveryFailureReason.Reset();
						Instance->RemoveArenaRecoveryFailureNotice();
					}
					return FReply::Handled();
				})
			]
		];
	ArenaRecoveryFailureViewport = Viewport;
	// AddToViewport는 메뉴 루트의 ZOrder에 10을 더한다. 안내를 그 위에 배치해 확인 버튼이 클릭을 받게 한다.
	constexpr int32 RecoveryNoticeZOrder = 2000;
	Viewport->AddViewportWidgetContent(ArenaRecoveryFailureNotice.ToSharedRef(), RecoveryNoticeZOrder);
}

void UOutlierGameInstance::ReturnAfterArenaRecoveryFailure(bool bReturnToLobby)
{
	if (bArenaRecoveryExitRequested) return;
	bArenaRecoveryExitRequested = true;
	// 실패 안내나 서버 RPC가 다시 들어와도 이전 매치 재접속은 이 경계에서 끝난다.
	PrepareForExplicitLeave();
	if (bReturnToLobby && TravelToLobby(GetWorld())) return;
	if (GetWorld()) ReturnToMainMenu();
}

void UOutlierGameInstance::RequestQuitAfterExplicitLeave()
{
	PrepareForExplicitLeave();
	bQuitAfterExplicitLeave = true;
}

void UOutlierGameInstance::HandlePostLoadMap(UWorld* LoadedWorld)
{
	if (!LoadedWorld || LoadedWorld->GetGameInstance() != this)
	{
		return;
	}
	if (IsIpListenHostStarting())
	{
		FinalizeIpListenHostAfterMapLoad(LoadedWorld);
		return;
	}

#if WITH_EDITOR
	RememberPieListenHost(LoadedWorld);
#endif
	if (bPieListenJoinPending)
	{
		if (!IsTitleWorld(LoadedWorld) || LoadedWorld->GetNetMode() != NM_Client)
		{
			FailPieListenHostRejoin();
		}
		// 클라이언트의 컨트롤러와 타이틀 위젯은 맵 로드보다 늦게 생성될 수 있다.
		return;
	}

	if (LoadedWorld->GetNetMode() == NM_DedicatedServer)
	{
		TryBootstrapArenaWorker(LoadedWorld);
		return;
	}

	if (bTitleReturnPending)
	{
		if (IsTitleWorld(LoadedWorld))
		{
			ResetTitleReturn();
			CompleteArenaReconnectAttempt();
		}
		else
		{
			// Worker는 기존 로비 경유를 마친 뒤 이곳에서 최종 타이틀로 이동한다.
			FinishTitleReturn();
		}
		return;
	}

	if (bQuitAfterExplicitLeave)
	{
		// 리슨 호스트도 상대에게 복귀 RPC를 보내고 기존 NetDriver를 정리한 뒤 종료한다.
		bQuitAfterExplicitLeave = false;
		UKismetSystemLibrary::QuitGame(
			LoadedWorld, LoadedWorld->GetFirstPlayerController(), EQuitPreference::Quit, false);
		return;
	}

	if (bLobbyRecoveryQueued)
	{
		bLobbyRecoveryQueued = false;
		if (!TravelToLobby(LoadedWorld)) HandleArenaRecoveryFailure(TEXT("Lobby recovery unavailable"));
		return;
	}
	if (bLobbyReturnInFlight && LoadedWorld->GetNetMode() == NM_Client
		&& LoadedWorld->GetNetDriver() && LoadedWorld->GetNetDriver()->ServerConnection)
	{
		bLobbyReturnInFlight = false;
		CompleteArenaReconnectAttempt();
	}

	if (bArenaHandoffActive)
	{
		const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
		if (Settings && Settings->IsArenaWorld(LoadedWorld) && LoadedWorld->GetNetMode() == NM_Client
			&& LoadedWorld->GetNetDriver() && LoadedWorld->GetNetDriver()->ServerConnection)
		{
			// 접속에 성공하면 현재 재시도만 끝낸다. Handoff 표식과 URL은 Worker에 머무는 동안
			// 유지해야 이후 다시 연결이 끊겨도 같은 매치로 재접속할 수 있다.
			CompleteArenaReconnectAttempt();
		}
		else if (!bArenaReconnectActive)
		{
			ResetArenaHandoffState();
		}
	}
	// 재시도 중 잠시 Standalone 월드를 거칠 수 있으므로, 재시도가 끝난 뒤에만 경로를 지운다.
	if (!LastListenReconnectUrl.IsEmpty()
		&& LoadedWorld->GetNetMode() == NM_Standalone
		&& !bArenaReconnectActive)
	{
		ResetListenReconnectState();
	}

	ShowArenaRecoveryFailureNotice();
	if (bTriedConnect)
	{
		return;
	}

	FString ConnectAddress;
	if (!FParse::Value(FCommandLine::Get(), TEXT("Connect="), ConnectAddress))
	{
		return;
	}

	if (ConnectAddress.IsEmpty())
	{
		return;
	}

	bTriedConnect = true;

	if (APlayerController* PC = LoadedWorld->GetFirstPlayerController())
	{
		PC->ClientTravel(ConnectAddress, TRAVEL_Absolute);
	}
}

void UOutlierGameInstance::HandleNetworkFailure(
	UWorld* World,
	UNetDriver* NetDriver,
	ENetworkFailure::Type FailureType,
	const FString& ErrorString)
{
	if (World && World->GetGameInstance() != this)
	{
		return;
	}
	if (World && IsIpListenHostStarting()
		&& (FailureType == ENetworkFailure::NetDriverCreateFailure
			|| FailureType == ENetworkFailure::NetDriverListenFailure
			|| FailureType == ENetworkFailure::NetDriverAlreadyExists))
	{
		// UWorld::Listen은 PostLoadMap보다 먼저 실패를 보고한다.
		FailIpListenHost(ErrorString.IsEmpty()
			? FText::FromString(ENetworkFailure::ToString(FailureType))
			: FText::FromString(ErrorString));
		return;
	}
	if (bPieListenJoinPending && (World || (GEngine && NetDriver && GetWorldContext()
		&& GEngine->GetWorldContextFromPendingNetGameNetDriver(NetDriver) == GetWorldContext())))
	{
		FailPieListenHostRejoin();
		return;
	}
	if (bTitleReturnPending)
	{
		FinishTitleReturn();
		return;
	}
	if ((bArenaReconnectTravelInFlight || bLobbyReturnInFlight)
		&& NetDriver && NetDriver == ArenaReconnectPreviousNetDriver.Get()) return;
	if (bLobbyReturnInFlight)
	{
		bLobbyReturnInFlight = false;
		CompleteArenaReconnectAttempt();
		if (GetWorld()) ReturnToMainMenu();
		return;
	}
	if (bArenaRecoveryExitRequested) return;
	if (bArenaReconnectTravelInFlight)
	{
		bArenaReconnectTravelInFlight = false;
		const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
		ArenaReconnectNextAttemptSeconds = FPlatformTime::Seconds()
			+ (Settings ? FMath::Max(Settings->ArenaWorkerReconnectRetrySeconds, 0.1f) : 2.0f);
	}
	// 명시적 이탈은 미리 재접속 정보를 지운다. 네트워크 장애만 원래 자리로 재시도한다.
	if (bArenaHandoffActive && !LastArenaHandoffUrl.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReconnect] Arena connection lost. Retrying within grace period Type=%s"),
			ENetworkFailure::ToString(FailureType));
		ScheduleArenaReconnect();
		return;
	}
	if (!LastListenReconnectUrl.IsEmpty()
		&& (bArenaReconnectActive || (World && World->GetNetMode() == NM_Client)))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ListenReconnect] Connection lost. Retrying within grace period Type=%s"),
			ENetworkFailure::ToString(FailureType));
		ScheduleArenaReconnect();
		return;
	}
	if (!bArenaHandoffActive && World && World->GetNetMode() == NM_Client)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReturn] Listen host connection ended. Returning client to Title Type=%s"),
			ENetworkFailure::ToString(FailureType));
		ReturnToMainMenu();
		return;
	}

	if (!TryQueueLobbyRecovery())
	{
		return;
	}

	UE_LOG(LogTemp, Warning,
		TEXT("[ArenaReturn] Arena connection failed. Lobby recovery queued Type=%s"),
		ENetworkFailure::ToString(FailureType));
}

void UOutlierGameInstance::HandleTravelFailure(
	UWorld* World, ETravelFailure::Type FailureType, const FString& ErrorString)
{
	(void)ErrorString;
	if (World && World->GetGameInstance() != this)
	{
		return;
	}
	if (!bArenaReconnectActive)
	{
		// 로드가 중단되면 가림을 넘겨받을 Arena Controller가 없다.
		for (ULocalPlayer* Local : GetLocalPlayers())
		{
			if (UOutlierCinematicSubsystem* Cinematic = Local->GetSubsystem<UOutlierCinematicSubsystem>())
			{
				Cinematic->EndInitialIntroBlackout();
			}
		}
	}
	if (World && IsIpListenHostStarting())
	{
		FailIpListenHost(FText::FromString(ETravelFailure::ToString(FailureType)));
		return;
	}
	if (World && bPieListenJoinPending)
	{
		FailPieListenHostRejoin();
		return;
	}
	if (bTitleReturnPending)
	{
		FinishTitleReturn();
		return;
	}
	if (bLobbyReturnInFlight)
	{
		bLobbyReturnInFlight = false;
		CompleteArenaReconnectAttempt();
		if (GetWorld()) ReturnToMainMenu();
		return;
	}
	if (!bArenaReconnectActive || bArenaRecoveryExitRequested) return;
	// Engine 오류 문자열에는 접속 URL 옵션이 포함될 수 있으므로 재접속 키를 로그에 복사하지 않는다.
	UE_LOG(LogTemp, Warning, TEXT("[ArenaReconnect] Travel failed Type=%s"), ETravelFailure::ToString(FailureType));
	if (bArenaReconnectTravelInFlight)
	{
		bArenaReconnectTravelInFlight = false;
		const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
		ArenaReconnectNextAttemptSeconds = FPlatformTime::Seconds()
			+ (Settings ? FMath::Max(Settings->ArenaWorkerReconnectRetrySeconds, 0.1f) : 2.0f);
	}
}

void UOutlierGameInstance::EnsureArenaReconnectTicker()
{
	if (!ArenaReconnectTickerHandle.IsValid())
	{
		// 월드 Pause/Travel 중에도 최초 장애의 전체 제한을 감시한다.
		ArenaReconnectTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateUObject(this, &UOutlierGameInstance::HandleArenaReconnectTick), 0.1f);
	}
}

void UOutlierGameInstance::CompleteArenaReconnectAttempt()
{
	bArenaReconnectActive = false;
	bArenaReconnectTravelInFlight = false;
	ArenaReconnectDeadlineSeconds = 0.0;
	ArenaReconnectNextAttemptSeconds = 0.0;
	ArenaReconnectPreviousNetDriver.Reset();
	if (!bLobbyReturnInFlight && ArenaReconnectTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaReconnectTickerHandle);
		ArenaReconnectTickerHandle.Reset();
	}
}

void UOutlierGameInstance::ScheduleArenaReconnect()
{
	if (bArenaRecoveryExitRequested || (LastArenaHandoffUrl.IsEmpty() && LastListenReconnectUrl.IsEmpty())) return;
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	// 연속 NetworkFailure마다 마감 시간을 다시 늘리면 Worker보다 오래 재시도하게 된다.
	// 최초 실패에서만 Deadline을 잡는다. 서버도 같은 유예 설정을 쓰지만 Logout 감지 시점은 다를 수 있다.
	if (!bArenaReconnectActive)
	{
		bArenaReconnectActive = true;
		ArenaReconnectDeadlineSeconds = FPlatformTime::Seconds()
			+ (Settings ? FMath::Max(Settings->ArenaWorkerReconnectGraceSeconds, 1.0f) : 30.0f);
		ArenaReconnectNextAttemptSeconds = FPlatformTime::Seconds()
			+ (Settings ? FMath::Max(Settings->ArenaWorkerReconnectRetrySeconds, 0.1f) : 2.0f);
	}
	EnsureArenaReconnectTicker();
}

bool UOutlierGameInstance::HandleArenaReconnectTick(float DeltaTime)
{
	(void)DeltaTime;
	const double Now = FPlatformTime::Seconds();
	if (bTitleReturnPending)
	{
		if (Now < TitleReturnDeadlineSeconds)
		{
			return true;
		}
		ArenaReconnectTickerHandle.Reset();
		FinishTitleReturn();
		return false;
	}
	if (bLobbyReturnInFlight)
	{
		if (Now < LobbyReturnDeadlineSeconds) return true;
		bLobbyReturnInFlight = false;
		ArenaReconnectTickerHandle.Reset();
		if (GetWorld()) ReturnToMainMenu();
		return false;
	}
	const bool bWorkerReconnect = bArenaHandoffActive && !LastArenaHandoffUrl.IsEmpty();
	const FString& ReconnectUrl = bWorkerReconnect ? LastArenaHandoffUrl : LastListenReconnectUrl;
	if (!bArenaReconnectActive || ReconnectUrl.IsEmpty())
	{
		ArenaReconnectTickerHandle.Reset();
		return false;
	}

	UWorld* World = GetWorld();
	if (Now >= ArenaReconnectDeadlineSeconds)
	{
		UE_LOG(LogTemp, Warning, TEXT("[ArenaReconnect] Grace expired; ending the previous match"));
		SetArenaRecoveryFailureReason(TEXT("연결을 복구하지 못해 매치를 종료했습니다."));
		ReturnAfterArenaRecoveryFailure(bWorkerReconnect);
		return false;
	}
	// Travel이 멈춰도 위의 Deadline은 계속 검사한다. 완료/실패 전에는 새 Travel을 겹치지 않는다.
	if (bArenaReconnectTravelInFlight || Now < ArenaReconnectNextAttemptSeconds) return true;

	APlayerController* PlayerController = World ? World->GetFirstPlayerController() : nullptr;
	if (!PlayerController)
	{
		return true;
	}

	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[%s] Retrying connection"),
		bWorkerReconnect ? TEXT("ArenaReconnect") : TEXT("ListenReconnect"));
	bArenaReconnectTravelInFlight = true;
	ArenaReconnectPreviousNetDriver = World->GetNetDriver();
	PlayerController->ClientTravel(ReconnectUrl, TRAVEL_Absolute);
	return bArenaReconnectActive;
}

void UOutlierGameInstance::TryBootstrapArenaWorker(UWorld* LoadedWorld)
{
	if (!LoadedWorld
		|| !FParse::Param(FCommandLine::Get(), TEXT("OutlierArenaWorker")))
	{
		return;
	}

	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	if (!Settings || Settings->ArenaLevel.IsNull())
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaWorker] ArenaLevel is not configured"));
		return;
	}

	if (Settings->IsArenaWorld(LoadedWorld))
	{
		ArenaWorkerBootstrapWorld = LoadedWorld;
		if (!ArenaWorkerBootstrapTickerHandle.IsValid())
		{
			ArenaWorkerReadyStableFrames = 0;
			ArenaWorkerBootstrapTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
				FTickerDelegate::CreateUObject(this, &UOutlierGameInstance::HandleArenaWorkerBootstrapTick));
			OUTLIER_LOG(Core, LogTemp, Display,
				TEXT("[ArenaWorker] Waiting for configured gameplay sublevels before Ready"));
		}
		return;
	}

	if (bArenaWorkerTravelRequested)
	{
		return;
	}

	// ServerDefaultMap으로 시작할 수 있으므로 Arena 할당 전에 최초 한 번만 설정된 맵으로 이동.
	bArenaWorkerTravelRequested = true;
	const FString ArenaPackageName = Settings->GetArenaPackageName();
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaWorker] Traveling to configured arena map %s"),
		*ArenaPackageName);
	LoadedWorld->ServerTravel(ArenaPackageName, true);
}

bool UOutlierGameInstance::HandleArenaWorkerBootstrapTick(float DeltaTime)
{
	constexpr int32 RequiredReadyStableFrames = 3;

	(void)DeltaTime;
	UWorld* World = ArenaWorkerBootstrapWorld.Get();
	if (!World || !FParse::Param(FCommandLine::Get(), TEXT("OutlierArenaWorker")))
	{
		ArenaWorkerBootstrapTickerHandle.Reset();
		return false;
	}

	UOutlierArenaSubsystem* ArenaSubsystem =
		World->GetSubsystem<UOutlierArenaSubsystem>();
	AOutlierGameMode* ArenaGameMode = World->GetAuthGameMode<AOutlierGameMode>();
	const bool bContentReady = ArenaGameMode
		&& ArenaGameMode->IsArenaWorkerPreloadReady()
		&& ArenaSubsystem
		&& ArenaSubsystem->IsArenaContentReady();
	if (!bContentReady)
	{
		ArenaWorkerReadyStableFrames = 0;
		return true;
	}

	++ArenaWorkerReadyStableFrames;
	if (ArenaWorkerReadyStableFrames < RequiredReadyStableFrames)
	{
		return true;
	}

	ArenaWorkerBootstrapTickerHandle.Reset();
	// 월드가 틱하는 동안 설정된 서브레벨의 표시를 끝낸 뒤 Pause한다.
	ArenaGameMode->PauseArenaWorkerWorld();
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaWorker] Gameplay sublevels stable for %d frames; notifying Worker Ready"),
		RequiredReadyStableFrames);
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaWorker] Ready on persistent arena map %s"),
		Settings ? *Settings->GetArenaPackageName() : TEXT("None"));
	if (UOutlierArenaProcessSubsystem* ProcessSubsystem =
		GetSubsystem<UOutlierArenaProcessSubsystem>())
	{
		ProcessSubsystem->NotifyArenaWorldReady(World);
	}
	return false;
}

void UOutlierGameInstance::HandlePreLoadMap(const FWorldContext& LoadingWorldContext, const FString& MapName)
{
	if (LoadingWorldContext.OwningGameInstance != this)
	{
		return;
	}

	RemoveArenaRecoveryFailureNotice();
	if (!LoadingWorldContext.PendingNetGame || !GetDefault<UOutlierArenaSettings>()->MatchesArenaPackageName(MapName))
	{
		return;
	}

	// 직접 접속도 첫 Arena 프레임 전에 가린다. 이후 첫 Possess 또는 체크포인트 배치 해제가 가림을 넘겨받는다.
	for (ULocalPlayer* Local : GetLocalPlayers())
	{
		if (UOutlierCinematicSubsystem* Cinematic = Local->GetSubsystem<UOutlierCinematicSubsystem>())
		{
			Cinematic->BeginInitialIntroBlackout(true);
		}
	}
}

bool UOutlierGameInstance::TryQueueLobbyRecovery()
{
	if (!bArenaHandoffActive || bLobbyRecoveryAttempted)
	{
		return false;
	}

	bLobbyRecoveryQueued = true;
	bLobbyRecoveryAttempted = true;
	return true;
}

bool UOutlierGameInstance::TravelToLobby(UWorld* World)
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const FString LobbyAddress = Settings
		? Settings->ResolveLobbyAddress(true)
		: FString();
	APlayerController* PlayerController = World
		? World->GetFirstPlayerController()
		: nullptr;
	if (!Settings
		|| !Settings->bReturnToLobbyOnMatchEnd
		|| LobbyAddress.IsEmpty()
		|| !PlayerController)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReturn] Lobby recovery is not configured"));
		return false;
	}

	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReturn] Traveling to Lobby %s"),
		*LobbyAddress);
	bArenaRecoveryExitRequested = true;
	bLobbyReturnInFlight = true;
	LobbyReturnDeadlineSeconds = FPlatformTime::Seconds() + 30.0;
	// 기존 매치 연결의 종료 통보가 로비 연결 실패로 처리되지 않게 분리한다.
	ArenaReconnectPreviousNetDriver = World->GetNetDriver();
	EnsureArenaReconnectTicker();
	PlayerController->ClientTravel(LobbyAddress, TRAVEL_Absolute);
	return true;
}

void UOutlierGameInstance::ResetArenaHandoffState()
{
	// 명시적 이탈/복구 실패로 이동을 취소하면 월드 간 인계 중인 화면 가림도 끝낸다.
	for (ULocalPlayer* Local : GetLocalPlayers())
		if (auto* Cinematic = Local ? Local->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
			Cinematic->EndInitialIntroBlackout();
	if (ArenaReconnectTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaReconnectTickerHandle);
		ArenaReconnectTickerHandle.Reset();
	}
	bArenaHandoffActive = false;
	bLobbyRecoveryQueued = false;
	bLobbyRecoveryAttempted = false;
	bArenaReconnectActive = false;
	bArenaReconnectTravelInFlight = false;
	ArenaReconnectDeadlineSeconds = 0.0;
	ArenaReconnectNextAttemptSeconds = 0.0;
	LastArenaHandoffUrl.Reset();
	ArenaReconnectPreviousNetDriver.Reset();
}

void UOutlierGameInstance::ResetListenReconnectState()
{
	LastListenReconnectUrl.Reset();
	if (!bArenaHandoffActive)
	{
		if (ArenaReconnectTickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(ArenaReconnectTickerHandle);
			ArenaReconnectTickerHandle.Reset();
		}
		bArenaReconnectActive = false;
		bArenaReconnectTravelInFlight = false;
		ArenaReconnectDeadlineSeconds = 0.0;
		ArenaReconnectNextAttemptSeconds = 0.0;
		ArenaReconnectPreviousNetDriver.Reset();
	}
}
