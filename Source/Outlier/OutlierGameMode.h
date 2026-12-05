#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameMode.h"
#include "Network/OutlierMatchRequest.h"
#include "Network/OutlierGameOverStreaming.h"
#include "Network/OutlierArenaProcessTypes.h"
#include "Network/ArenaTransitionPlacement.h"
#include "OutlierPlayerState.h"
#include "Room/RoomCombatSubsystem.h"
#include "Save/OutlierCheckpointRestartVote.h"
#include "UI/GameOverPendingTypes.h"
#include "UI/DeveloperConvenienceTypes.h"
#include "OutlierGameMode.generated.h"

class APlayerController;
class AShooterPlayerController;
class APartnerPlayerController;
class AFirstPersonPlayerController;
class AFirstPersonCharacter;
class AShooterCharacter;
class APartnerCharacter;
class ALaserWeapon;
class ARangedWeaponBase;
class AOutlierCheckpoint;
class AOutlierPlayerState;
class AOutlierArenaPausePlayerState;
class UDataTable;
class UPlayer;
class UUpgradeMachineWidget;
enum class EOutlierPlayerRole : uint8;
enum class EOutlierGameplayReloadPhase : uint8;
enum class EOutlierGameplayReloadFailure : uint8;
struct FOutlierCheckpointData;
struct FOutlierCheckpointSnapshot;
struct FOutlierCinematicContext;

DECLARE_MULTICAST_DELEGATE_OneParam(FOnPairGameplayReady, uint32 /*GameplayGeneration*/);

struct FGameOverPendingServerState
{
	TWeakObjectPtr<AFirstPersonPlayerController> Requester;
	TWeakObjectPtr<AFirstPersonPlayerController> Responder;
	FGameOverPendingRequest Request;
};

// 현재 사망 흐름의 UI 준비와 정지 소유권을 함께 보관한다.
struct FGameOverWorldPauseState
{
	bool Begin(const TArray<APlayerController*>& Controllers);
	bool NotifyReady(APlayerController* Controller, const FGuid& InRoundId, UWorld* World);
	void SetServerStreamingReady(uint32 Generation, bool bReady);
	void InvalidatePlayerStreaming() { StreamingReadyControllers.Reset(); }
	bool SetPlayerStreamingReady(APlayerController* Controller, const FGuid& InRoundId, uint32 Generation, bool bReady);
	bool IsStreamingReady() const;
	bool CanMonitorStreaming() const { return IsActive() && !bTransitioning && bPauseAllowed && !PauseOwner.IsValid(); }
	void CancelStreamingWait();
	bool NotifyUnavailable(APlayerController* Controller, const FGuid& InRoundId);
	bool AreAllUIsUnavailable() const { return IsActive() && UnavailableControllers.Num() == ExpectedControllers.Num(); }
	bool HasUnavailableUI() const { return !UnavailableControllers.IsEmpty(); }
	bool HasReadyUI() const { return !ReadyControllers.IsEmpty(); }
	bool AreAllUIsReady() const { return IsActive() && ReadyControllers.Num() == ExpectedControllers.Num(); }
	bool IsUIReady(const APlayerController* Controller) const { return ReadyControllers.Contains(Controller); }
	bool TryPause(UWorld* World);
	bool CanSelect(const AController* Controller, const FGuid& InRoundId) const;
	bool BeginTransition(UWorld* World);
	bool RestoreSelection();
	void RemoveDisconnectedController(AController* Controller, UWorld* World);
	bool IsTransitioning() const { return bTransitioning; }
	const TSet<TWeakObjectPtr<APlayerController>>& GetControllers() const { return ExpectedControllers; }
	void Reset(UWorld* World);
	bool Contains(const AController* Controller) const;
	bool IsActive() const { return RoundId.IsValid(); }
	const FGuid& GetRoundId() const { return RoundId; }

private:
	FGuid RoundId;
	TSet<TWeakObjectPtr<APlayerController>> ExpectedControllers;
	TSet<TWeakObjectPtr<APlayerController>> ReadyControllers;
	TSet<TWeakObjectPtr<APlayerController>> UnavailableControllers;
	TSet<TWeakObjectPtr<APlayerController>> StreamingReadyControllers;
	TWeakObjectPtr<APlayerState> PauseOwner;
	uint32 StreamingGeneration = 0;
	bool bServerStreamingReady = false;
	bool bTransitioning = false;
	bool bPauseAllowed = true;
};

/**
 *  Simple GameMode for a third person game
 */
UCLASS(abstract)
class AOutlierGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:

	/** Constructor */
	AOutlierGameMode();
	// 프리셋 선택 시에만 사용할 고정 지급 무기 BP. 이어하기는 저장 장비를 복원한다.
	UPROPERTY(EditDefaultsOnly, Category = "Loadout|Restore")
	TSubclassOf<AWeaponBase> RestoreRifleClass;

	UPROPERTY(EditDefaultsOnly, Category = "Loadout|Restore")
	TSubclassOf<AWeaponBase> RestorePistolClass;

	UPROPERTY(EditDefaultsOnly, Category = "Loadout|Restore")
	TSubclassOf<ARangedWeaponBase> RestorePartnerPistolClass;

	UPROPERTY(EditDefaultsOnly, Category = "Loadout|Restore")
	TSubclassOf<ALaserWeapon> RestorePartnerLaserClass;

	// 이전 GameMode Blueprint의 단일 무기 설정과 호환한다.
	UPROPERTY()
	TSubclassOf<ARangedWeaponBase> RestorePartnerWeaponClass;
	virtual void InitGame(const FString& MapName, const FString& Options, FString& ErrorMessage) override;
	// 서버와 클라이언트가 같은 맵의 GameMode 설정으로 PIE 테스트 여부를 판단한다.
	static bool IsDirectPairTestWorld(const UWorld* World);
	bool IsArenaWorkerPreloadReady() const;
	void PauseArenaWorkerWorld();

	bool RegisterCheckpoint(AController* Controller, AOutlierCheckpoint* Checkpoint, bool bRefreshSnapshot = false);
	bool CommitCombatPhaseCheckpoint(FGameplayTag RoomTag, int32 NextPhaseIndex,
		bool bEncounterCleared, int32 GameplayGeneration);
	// 레벨 로드뿐 아니라 현재 페어의 Possess/재접속 대기까지 끝난 서버 준비 상태다.
	bool IsPairGameplayReady() const;
	const TCHAR* GetCombatPhaseCompletionBlockReason() const;
	bool IsGameplayReloadInProgress(uint32 Generation) const
	{
		return bArenaReloadInProgress && Generation != 0 && Generation == PendingGameplayGeneration;
	}
	FOnPairGameplayReady OnPairGameplayReady;
	bool IsRestoringClearedEncounter(FGameplayTag RoomTag) const;
	void RefreshPairLinks(AOutlierPlayerState* TriggeringPlayerState);
	AOutlierPlayerState* FindPairedPlayerState(const AOutlierPlayerState& State) const;

	UFUNCTION()
	void HandlePlayerDeath(AShooterCharacter* Character);

	// StageId에 대응하는 APresetPlayerStart 위치로 페어를 리스폰시킨다 (레벨 리셋 + 업그레이드 노드 플러시 포함).
	bool RequestPresetRespawn(AController* Requester, FName StageId, TFunction<bool()> BeforeReload = {});
	// 장치 사용 자격/회복과 분리된 공통 UI 열기다. 자동 표시는 현재 세대 준비 확인 후에만 호출한다.
	bool OpenPairUpgradeUI(AOutlierPlayerState* ShooterState, AOutlierPlayerState* PartnerState,
		TSubclassOf<UUpgradeMachineWidget> WidgetClass, AActor* RequestOwner, const FGuid& PresetRequestId = FGuid(),
		TFunction<void()> BeforeOpen = {});
	UPROPERTY(EditDefaultsOnly, Category = "Respawn|Upgrade UI")
	TSubclassOf<UUpgradeMachineWidget> PresetUpgradeWidgetClass;
	EDeveloperConvenienceRequestResult RequestDeveloperConveniencePreset(
		AFirstPersonPlayerController* Requester, const FDeveloperConveniencePresetRequest& Request);
	void OnClientPresetUpgradeUIReady(AFirstPersonPlayerController* Controller,
		const FGuid& RequestId, uint32 GameplayGeneration, bool bAvailable);
	bool RequestGameOverPendingChoice(
		AFirstPersonPlayerController* Requester,
		const FGameOverPendingRequest& Request);
	bool RespondGameOverPending(AFirstPersonPlayerController* Responder,
		const FGuid& RoundId, const FGuid& ProposalId, bool bApprove);
	void OnClientGameOverReady(AFirstPersonPlayerController* Controller, const FGuid& RoundId);
	void OnClientGameOverStreaming(AFirstPersonPlayerController* Controller, const FGuid& RoundId,
		const FGuid& ScopeId, uint32 Generation, bool bReady, bool bFailed, const FString& PendingContent);
	void OnClientGameOverUnavailable(AFirstPersonPlayerController* Controller, const FGuid& RoundId);
	void OnClientGameOverPendingUnavailable(AFirstPersonPlayerController* Controller,
		const FGuid& RoundId, const FGuid& ProposalId);
	bool IsGameOverSelectionActive() const { return GameOverWorldPause.IsActive(); }
	void CancelGameOverPendingForDisconnect(AController* Exiting);
	bool BeginSettingsPause(AFirstPersonPlayerController* Controller, AActor* LayerOwner,
		AFirstPersonPlayerController* OtherController);
	void EndSettingsPause(AFirstPersonPlayerController* Controller);

	const FDeveloperConvenienceOptions& GetDeveloperConvenienceOptions() const { return DeveloperConvenienceState.Options; }
	bool IsDeveloperConvenienceInvincible(const AActor* Target) const;
	bool IsDeveloperConvenienceCurrencyFreeFor(const AOutlierPlayerState* PlayerState) const;
	EDeveloperConvenienceRequestResult RequestDeveloperConvenienceTeamRecovery(
		AFirstPersonPlayerController* Requester, const FDeveloperConvenienceRecoveryRequest& Request);
	EDeveloperConvenienceRequestResult RequestDeveloperConvenienceOption(
		AFirstPersonPlayerController* Requester, const FDeveloperConvenienceOptionRequest& Request);
	EDeveloperConvenienceRequestResult RequestDeveloperConvenienceSession(
		AFirstPersonPlayerController* Requester, const FDeveloperConvenienceSessionRequest& Request);
	void OnDeveloperConvenienceUIUnavailable(AFirstPersonPlayerController* Controller, const FGuid& SessionId);

	void StartMatchedPair(
		AController* FirstController,
		AController* SecondController,
		int32 PairId,
		EOutlierPlayerRole FirstRole,
		EOutlierPlayerRole SecondRole,
		const FGuid& MatchId = FGuid());
	void SetMatchSaveContext(const FOutlierMatchSaveContext& Context)
	{
		ActiveMatchSaveContext = Context;
	}

	void OnClientArenaReady(APlayerController* PC, uint32 GameplayGeneration, uint32 ReconnectRequestId = 0);
	void OnClientArenaGameplayReloadFailed(APlayerController* PC, uint32 GameplayGeneration);
	bool PreserveGameplayPawnForReconnect(APlayerController* PlayerController);
	void HandleCinematicContext(AFirstPersonPlayerController* PC, const FOutlierCinematicContext& Context);
	void OnClientArenaGameplayUnloaded(APlayerController* PC, uint32 GameplayGeneration);

	// UFUNCTION(Exec)
	// void ArenaRetryGameplayReload();

	// UFUNCTION(Exec)
	// void ArenaDumpGameplayReload();
	// UFUNCTION(Exec)
	// void ArenaDumpGameplayActors();

	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Network|Arena")
	bool CompleteArenaMatch();

	// 디버그: 요청한 페어의 arena를 통째로 리로드하고 시작점에 재스폰
	// void DebugReloadArena(AController* Requester);

	bool CanControllerRequestCheckpointRestart(const APlayerController* Controller) const;
	bool RequestCheckpointRestart(AFirstPersonPlayerController* Requester);
	bool RespondCheckpointRestart(AFirstPersonPlayerController* Responder, bool bApprove);
	bool CancelCheckpointRestart(AFirstPersonPlayerController* Requester);
	bool HandleCheckpointRestartEscape(AFirstPersonPlayerController* Controller);
	bool HandleExplicitPlayerLeave(AFirstPersonPlayerController* Requester, bool bQuitAfterLeave = false,
		bool bReturnToTitle = false);
	EDeveloperConvenienceRequestResult RequestDeveloperConvenienceReturnToTitle(
		AFirstPersonPlayerController* Requester, const FDeveloperConvenienceTitleRequest& Request);
	EOutlierCheckpointRestartVoteState GetLastCheckpointRestartVoteResult() const
	{
		return LastCheckpointRestartVoteResult;
	}


private:
	friend class FDeveloperConvenienceStateTest;
	friend class FDeveloperConvenienceSessionTest;
	friend class FDeveloperConvenienceDamageTest;
	friend class FDeveloperConvenienceRecoveryTest;
	friend class FDeveloperConvenienceCurrencyTest;
	friend class FDeveloperConvenienceCooldownTest;
	friend class FDeveloperConveniencePresetTest;
	friend class FPresetUpgradeReadinessTest;
	friend class FDeveloperConvenienceTitleTest;
	FGuid PendingDeveloperTitleRequestId;
	void ArmPresetUpgradeUI(int32 PairId, uint32 GameplayGeneration);
	void ClearPendingPresetUpgradeUI();
	void TryPreparePresetUpgradeUI();
	bool IsPresetUpgradeContextCurrent() const;
	FGuid PendingPresetUpgradeRequestId;
	int32 PendingPresetUpgradePairId = INDEX_NONE;
	uint32 PendingPresetUpgradeGeneration = 0;
	TSet<TWeakObjectPtr<AFirstPersonPlayerController>> PresetUpgradePreparedControllers;
	TSet<TWeakObjectPtr<AFirstPersonPlayerController>> PresetUpgradeReadyControllers;
	EDeveloperConvenienceRequestResult ValidateDeveloperConvenienceAction(
		AFirstPersonPlayerController* Requester, const FGuid& RequestId, const FGuid& MatchId,
		const FGuid& SessionId, int64 GameplayGeneration) const;
	bool bDeveloperConvenienceRecoveryInProgress = false;
	bool IsDeveloperConvenienceParticipant(const AFirstPersonPlayerController* Controller) const;
	void ClearDeveloperConvenienceWorldPause();
	void RefreshDeveloperConveniencePair(AOutlierPlayerState* ShooterState, AOutlierPlayerState* PartnerState);
	void PublishDeveloperConvenienceState();
	void ApplyDeveloperConvenienceCooldownOption();
	void ResetDeveloperConvenienceState();
	void InvalidateDeveloperConvenienceSession();
	FDeveloperConvenienceSnapshot DeveloperConvenienceState;
	TWeakObjectPtr<AFirstPersonPlayerController> DeveloperConvenienceShooter;
	TWeakObjectPtr<AFirstPersonPlayerController> DeveloperConveniencePartner;
	TWeakObjectPtr<AFirstPersonPlayerController> DeveloperConvenienceOperator;
	TWeakObjectPtr<APlayerState> DeveloperConveniencePauseOwner;
	bool BuildFixedRestoreLoadout(FOutlierLoadoutSnapshot& Snapshot) const;
	friend class FOutlierGenerationNetworkProbe;
	friend class FOutlierGameOverPendingFailureTest;
	friend class FOutlierGameOverStreamingVisibilityTest;
	friend class FOutlierArenaGenerationTransitionTest;
	friend class FOutlierSettingsPauseTest;
	friend class FOutlierDirectPairTest;
	friend class FPresentationProtectionIntroPossessionTest;
	friend class FElevatorCheckpointIntegrationTest;
	friend class FRoomCheckpointSaveIntegrationTest;
	friend class FRoomPhaseRecoveryTest;
	friend class FOutlierPresetGuideLifecycleTest;
	void TryStartDirectPairTest();
	bool ResolveDirectPairTestSpawns(FTransform& ShooterSpawn, FTransform& PartnerSpawn) const;
	TArray<TWeakObjectPtr<APlayerController>> DirectPairTestPlayers;
	bool bDirectPairTestStarted = false;
	bool BeginGameOverTransition();
	void StartGameOverStreamingMonitor();
	void StopGameOverStreamingMonitor(bool bKeepSources = false);
	bool TickGameOverStreaming(float DeltaTime);
	void EvaluateGameOverPause();
	FGameOverStreamingStatus ObserveGameOverServerStreaming();
	bool IsCurrentGameOverParticipant(const AFirstPersonPlayerController* Controller) const;
	void RestoreGameOverSelection();
	void FinishGameOverFlow();
	void FailGameOverTransition();
	void ClearSettingsWorldPause();
	void FinishGameOverPending(const FGameOverPendingServerState& State, bool bApprove);
	bool ExecuteGameOverSelection(AFirstPersonPlayerController* Requester,
		AFirstPersonPlayerController* OtherController, const FGameOverPendingRequest& Request);
	TMap<int32, FGameOverPendingServerState> GameOverPendingByPair;
	TSet<int32> GameOverActivePairs;
	FGameOverWorldPauseState GameOverWorldPause;
	FGameOverStreamingReadiness GameOverServerStreaming;
	FTSTicker::FDelegateHandle GameOverStreamingTicker;
	FGuid GameOverStreamingScopeId;
	TMap<TWeakObjectPtr<APlayerController>, TWeakObjectPtr<UPlayer>> GameOverStreamingConnections;
	TMap<TWeakObjectPtr<APlayerController>, FString> GameOverStreamingDiagnostics;
	FGameOverStreamingWait GameOverStreamingWait;
	bool bGameOverStreamingWarningLogged = false;
	TWeakObjectPtr<APlayerState> SettingsPauseOwner;
	TWeakObjectPtr<AActor> SettingsPauseLayerOwner;
	TWeakObjectPtr<AFirstPersonPlayerController> SettingsPauseController;
	TWeakObjectPtr<AFirstPersonPlayerController> SettingsOtherController;
	// 월드 정지 소유자와 별개로, 현재 설정창을 사용하는 플레이어만 기록한다.
	TSet<TWeakObjectPtr<AFirstPersonPlayerController>> SettingsMenuUsers;

	UPROPERTY()
	TMap<TObjectPtr<APlayerController>, TObjectPtr<APawn>> PendingPossessions;

	// 설정된 게임플레이 서브레벨이 다시 표시된 뒤 possess할 로컬 PC들
	UPROPERTY()
	TMap<TObjectPtr<APlayerController>, TObjectPtr<APawn>> PendingLocalPossessions;

	void HandleServerArenaGameplayReady(uint32 GameplayGeneration);
	void HandleArenaGameplayReloadStalled(
		uint32 GameplayGeneration,
		EOutlierGameplayReloadPhase Phase,
		FString Diagnostic);
	void HandleArenaGameplayReloadResumed(uint32 GameplayGeneration);
	void HandleArenaGameplayReloadFailed(
		uint32 GameplayGeneration,
		EOutlierGameplayReloadFailure Failure);
	void HandleArenaWorkerReloadStallTimeout();
	bool StartGameOverCheckpointFallback(AController* Controller);
	void EnsureArenaRecoveryWatchdog();
	bool TickArenaRecovery(float DeltaTime);
	void MarkArenaReloadProgress();
	void RetryArenaReload();
	void TryCompleteArenaPossessions();
	bool bDispatchingArenaPossessions = false;
	void BeginArenaWorkerReleaseShutdown(
		AFirstPersonPlayerController* ExitRequester = nullptr, bool bQuitAfterLeave = false,
		bool bReturnToTitle = false);
	void ClearArenaGameplayReloadDelegates();
	void ClearPendingArenaReloadPawns();
	void CompleteServerArenaReload();
	// Preset/체크포인트 재로드와 즉시 리스폰이 공유하는 위치 기반 RoomTag 복구.
	void RefreshRoomOverlapAssignments();
	void ResetRuntimeCombatStateForRespawn();
	void TryFinishArenaReload();
	void BroadcastPairGameplayReadyIfReady();
	bool StartCheckpointRestart(AFirstPersonPlayerController* Requester,
		TFunction<bool()> BeforeReload = {});
	void FinishCheckpointRestart();
	void FinishCheckpointRestartVote(EOutlierCheckpointRestartVoteState Result);
	void CancelCheckpointRestartVoteForDisconnect(APlayerController* ExitingPlayer);

	bool bArenaReloadInProgress = false;
	bool bCheckpointCommitInProgress = false;
	bool bServerArenaReloadReady = false;
	bool bClearPresetGuidesAfterReload = false;
	bool bPresetGuideCleanupDeferred = false;
	FTimerHandle PresetGuideCleanupTimerHandle;
	bool bCheckpointRestartInProgress = false;
	bool bResumeRoomPhasesAfterReload = false;
	FDelegateHandle GameplayReadyHandle;
	FDelegateHandle ArenaReloadStalledHandle;
	FDelegateHandle ArenaReloadResumedHandle;
	FDelegateHandle ArenaReloadFailedHandle;
	uint32 PendingGameplayGeneration = 0;
	TSet<TWeakObjectPtr<APlayerController>> PendingGameplayUnloadPlayers;
	TSet<TWeakObjectPtr<APlayerController>> ReadyGameplayUnloadPlayers;
	TSet<TWeakObjectPtr<APlayerController>> ReadyGameplayPossessPlayers;
	FArenaTransitionPlacementSnapshot ArenaPlacementSnapshot;
	TArray<TWeakObjectPtr<AActor>> ArenaPlacementInstances;
	TSet<TWeakObjectPtr<APlayerController>> ReadyArenaPlacementPlayers;
	TMap<TWeakObjectPtr<APlayerController>, uint32> AwaitingArenaPlacementPossession;
	TSet<TWeakObjectPtr<APlayerController>> ConfirmedArenaPlacementPossession;
	TArray<TWeakObjectPtr<APlayerController>> ArenaPlacementReleasePlayers;
	TSet<TWeakObjectPtr<APlayerController>> AppliedArenaPlacementRelease;
	bool bArenaPlacementReleaseSent = false;
	uint32 ArenaPlacementRevision = 0;
	FString ArenaPlacementPendingReason;
	void UpdateArenaPlacementReadiness();
	void SendArenaPlacementSnapshot(APlayerController* Controller) const;
	void SendArenaPlacementRelease(AFirstPersonPlayerController* Controller) const;
	void ResetArenaPlacementReadiness();

public:
	void OnClientArenaPlacementReady(APlayerController* Controller, uint32 Generation,
		uint32 ReconnectRequestId, uint32 Revision, bool bReady, const APawn* ConfirmedPawn);
	void OnClientArenaPlacementReleased(APlayerController* Controller, uint32 Generation,
		uint32 ReconnectRequestId, uint32 Revision, const APawn* ReleasedPawn);
	bool IsArenaGameplayTransitionLocked() const { return bArenaReloadInProgress; }

private:
	// TMap<TWeakObjectPtr<APlayerController>, double> ClientUnloadRequestedAt;
	// TMap<TWeakObjectPtr<APlayerController>, double> ClientLoadAuthorizedAt;
	double ArenaReloadStartedAt = 0.0;
	double ArenaReloadLastProgressAt = 0.0;
	double ArenaReloadLastRecoveryAt = 0.0;
	double ArenaReconnectDeadline = 0.0;
	int32 ArenaReloadRecoveryAttempts = 0;
	EOutlierGameplayReloadPhase LastObservedReloadPhase{};
	FTSTicker::FDelegateHandle ArenaRecoveryTickerHandle;
	bool bArenaRecoveryEnding = false;
	friend class FOutlierArenaRecoveryWatchdogTest;
	friend class FOutlierReconnectPawnTeardownTest;
	FTimerHandle ArenaWorkerReloadFailureTimerHandle;
	FOutlierCheckpointRestartVote CheckpointRestartVote;
	TWeakObjectPtr<AActor> CheckpointRestartVoteLayerOwner;
	EOutlierCheckpointRestartVoteState LastCheckpointRestartVoteResult =
		EOutlierCheckpointRestartVoteState::Idle;

protected:
	UPROPERTY(EditDefaultsOnly, Category = "Testing", meta = (DisplayName = "Direct Pair Test (PIE Only)",
		ToolTip = "Start two PIE players as Shooter and Partner in the current map. Requires unique PlayerStart Tags Shooter and Partner; skips Lobby and Arena streaming. Duplicate the gameplay GameMode BP before enabling."))
	bool bDirectPairTest = false;

	// 새 매치의 최초 인트로 시퀀스가 끝나고 게임 플로우가 재개될 때 양측 PC에 한 번 보낸다.
	UPROPERTY(EditDefaultsOnly, Category = "Cinematic|Event", meta = (Categories = "Event"))
	FGameplayTag InitialIntroCompletedEventTag;

	UPROPERTY(EditDefaultsOnly, Category = "Respawn")
	TSubclassOf<AShooterCharacter> ShooterClass;

	UPROPERTY(EditDefaultsOnly, Category = "Respawn")
	TSubclassOf<APartnerCharacter> PartnerClass;

	UPROPERTY(EditDefaultsOnly, Category = "Controller")
	TSubclassOf<AShooterPlayerController> ShooterControllerClass;

	UPROPERTY(EditDefaultsOnly, Category = "Controller")
	TSubclassOf<APartnerPlayerController> PartnerControllerClass;

	// 프리셋별 노드 제공량 테이블(DT_PresetNode)은 UOutlierArenaSettings로 옮겼다.
	// GameMode BP가 3개(BP_OutlierGM / BP_LobbyGM / BP_BTestGM)라 어느 게 뜨느냐에 따라
	// 값이 있기도 없기도 했다 — Listen은 Title 맵의 BP_LobbyGM이 GameMode다.

protected:
	virtual void PreLogin(
		const FString& Options,
		const FString& Address,
		const FUniqueNetIdRepl& UniqueId,
		FString& ErrorMessage) override;

	// ArenaWorker는 접속 URL(?Role=Shooter)로 역할이 이미 확정된 상태로 들어온다.
	// 공용 PC로 받았다가 나중에 SwapPlayerControllers로 교체하면, 교체 창 동안 클라 월드에
	// 소유 커넥션 없는 PC가 남아 레벨 가시화 RPC가 폐기된다(재전송 없음 → 스트리밍 영구 정지).
	// 처음부터 역할별 PC로 스폰해서 그 창 자체를 없앤다.
	virtual APlayerController* SpawnPlayerController(
		ENetRole InRemoteRole,
		const FString& Options) override;
	virtual FString InitNewPlayer(
		APlayerController* NewPlayerController,
		const FUniqueNetIdRepl& UniqueId,
		const FString& Options,
		const FString& Portal = TEXT("")) override;
	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;
	virtual void Logout(AController* Exiting) override;
	virtual void PostLogin(APlayerController* NewPlayer) override;
	virtual void InitGameState() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	// false는 기존 Pawn을 유지한 사전 실패다. true는 리스폰 또는 복구 불가능한 실패의 종료를 처리했다.
	bool RespawnPairAtCheckpoint(AController* Controller);
	bool ResolveCheckpointTransform(AController* Controller, FTransform& OutTransform) const;
	FString GetPlayerSaveId(AController* Controller) const;

	// 사망한 컨트롤러의 페어 양쪽에 PreSetLoadWidget을 띄운다. 실제 사람 컨트롤러가 하나도 없으면
	// (봇/아레나워커) 기존 RespawnPairAtCheckpoint 즉시 리스폰으로 폴백한다.
	void BeginPresetRespawnSelection(AController* Controller);

	// StageId를 가진 단일 Arena 소속 APresetPlayerStart를 찾아 스폰 위치를 돌려준다.
	bool ResolvePresetStageSpawn(
		FName StageId,
		FTransform& OutShooterSpawn,
		FTransform& OutPartnerSpawn) const;
	int32 ResolvePresetNodeCount(FName StageId) const;
	void FlushUpgradeNodesForPair(AOutlierPlayerState* TriggeringPlayerState, int32 NewNodeCount);

	// RequestPresetRespawn이 사용하는 "아레나 리로드 대기 후 페어 스폰/possess" 공통 로직.
	bool ReloadArenaAndRespawnPair(
		AOutlierPlayerState* ShooterPlayerState,
		AOutlierPlayerState* PartnerPlayerState,
		const FTransform& ShooterSpawn,
		const FTransform& PartnerSpawn,
		bool bRestoreCheckpointSnapshot = false, int32 PresetNodeCount = INDEX_NONE,
		TFunction<bool()> BeforeRespawn = {}, TFunction<void()> ApplyRestore = {},
		FName PresetId = NAME_None, const FOutlierCheckpointSnapshot* RestoreSnapshot = nullptr);
	bool ResolveArenaPlacementTargets(FName PresetId, const FOutlierCheckpointSnapshot* RestoreSnapshot,
		TArray<FArenaTransitionPlacementTarget>& OutTargets) const;

	AOutlierPlayerState* FindPairPlayerState(int32 PairId, EOutlierPlayerRole PlayerRole) const;
	AController* GetControllerFromPlayerState(AOutlierPlayerState* PlayerState) const;
	void ApplyCheckpointToPair(AOutlierPlayerState* TriggeringPlayerState, const FOutlierCheckpointData& Data);
	bool BuildPairCheckpointSnapshot(
		AOutlierPlayerState* ShooterPlayerState,
		AOutlierPlayerState* PartnerPlayerState,
		FName CheckpointId,
		bool bInitialSnapshot,
		const FTransform& ShooterSpawn,
		const FTransform& PartnerSpawn,
		FOutlierCheckpointSnapshot& OutSnapshot) const;
	void CaptureInitialCheckpointSnapshot(
		AOutlierPlayerState* ShooterPlayerState,
		AOutlierPlayerState* PartnerPlayerState,
		AShooterCharacter* Shooter,
		APartnerCharacter* Partner);
	void TryStartInitialSaveRestore();
	void RegisterSpawnedPair(AOutlierPlayerState* ShooterPlayerState, AOutlierPlayerState* PartnerPlayerState, AShooterCharacter* Shooter, APartnerCharacter* Partner);
	// PlayerState 에 남아 있는 로드아웃 기록을 새로 스폰된 페어에 되살린다.
	// possess 는 필요 없다 (폰만 있으면 된다) 므로 possess 지점이 아니라
	// 스폰 직후 — RegisterSpawnedPair 호출 직후 — 에 부른다.
	// 최초 스폰 경로에서는 스냅샷이 비어 있어 스스로 빠져나간다.
	void RestorePairLoadout(
		AOutlierPlayerState* ShooterPlayerState,
		AShooterCharacter* Shooter,
		APartnerCharacter* Partner,
		bool bRestoreCheckpointAmmo = false);
	//APlayerController* SwapPlayerController(APlayerController* OldPC, TSubclassOf<APlayerController> NewClass);

	bool ResolveArenaSpawnTransforms(
		FTransform& OutShooterSpawn,
		FTransform& OutPartnerSpawn) const;

	// APresetPlayerStart를 못 찾았을 때의 스폰 위치 폴백. 아레나의 일반 PlayerStart →
	// 엔진 FindPlayerStart → 원점 순으로 내려가며, 항상 무언가를 채워준다.
	// 프리셋을 못 찾았다고 리스폰 자체를 포기하면 플레이어가 죽은 채로 방치되므로,
	// 최초 진입/디버그 리로드/프리셋 리스폰 세 경로가 같은 폴백을 공유한다.
	// FindPlayerStart가 non-const라 이 함수도 non-const다.
	void ResolveFallbackSpawnTransforms(
		AController* Requester,
		FTransform& OutShooterSpawn,
		FTransform& OutPartnerSpawn);

private:
	bool IsArenaWorkerProcess() const;
	bool TryAcquireInitialIntroProtection();
	void TryStartInitialIntro();
	void TryFinishInitialIntro();
	void ReleaseInitialIntroInput();
	bool IsInitialIntroParticipant(const AFirstPersonPlayerController* PC, const FGuid& IntroId) const;
	bool UsesStaticArenaHandoff() const;
	void ClearArenaWorkerWorldPause();
	void ScheduleArenaWorkerPairSetup();
	bool HandleArenaWorkerPairSetupTick(float DeltaTime);
	void TryStartArenaWorkerPair();
	void ScheduleArenaWorkerGameplayStart();
	bool HandleArenaWorkerGameplayStartTick(float DeltaTime);
	void StartArenaWorkerGameplay();
	void PossessMatchedPawn(APlayerController* PlayerController, APawn* Pawn, const FVector& SpawnLocation,
		const FGuid& MatchId);
	void TryScheduleArenaWorkerAutoComplete();
	void HandleArenaWorkerAutoComplete();
	void RequestArenaWorkerExit();
	bool IsArenaWorkerReconnectRequest(const FOutlierArenaHandoffRequest& Request) const;
	void ScheduleArenaWorkerReconnectTimeout();
	void HandleArenaWorkerReconnectTimeout();
	void TryResumeArenaWorkerAfterReconnect(APlayerController* ReconnectedPlayer);
	void TryResumeListenGuestAfterReconnect(APlayerController* ReconnectedPlayer);
	bool IsListenReconnectRequest(const FString& Options) const;
	void ClearListenReconnectPawn();
	bool PrepareReconnectPawn(APlayerController* PlayerController,
		APawn* Pawn, AFirstPersonCharacter* Anchor);
	bool ValidateReconnectPawn(APlayerController* PlayerController, APawn* Pawn);
	bool MoveReconnectPawnToFallback(APlayerController* PlayerController,
		AFirstPersonCharacter* Player);
	void ClearArenaWorkerReconnectPawns();

	TArray<TWeakObjectPtr<APlayerController>> ArenaWorkerPlayers;
	FOutlierArenaAdmissionState ArenaWorkerAdmission;
	TWeakObjectPtr<APlayerController> ArenaWorkerShooterController;
	TWeakObjectPtr<APlayerController> ArenaWorkerPartnerController;
	TSet<TWeakObjectPtr<APlayerController>> ArenaWorkerReadyPlayers;
	// Controller 수명과 무관하게 재접속 대상과 리로드 대기 Pawn을 원래 PlayerId로 보관한다.
	TSet<FGuid> ArenaWorkerDisconnectedPlayerIds;
	UPROPERTY(Transient)
	TMap<FGuid, TObjectPtr<APawn>> ArenaWorkerReconnectPawns;
	TMap<FGuid, bool> ArenaWorkerReconnectDamageStates;
	TMap<TWeakObjectPtr<APlayerController>, FRoomCombatReconnectContext> PendingReconnectContexts;
	TMap<FGuid, FRoomCombatReconnectContext> ArenaWorkerDisconnectContexts;
	TMap<TWeakObjectPtr<APlayerController>, uint32> PendingReconnectRequestIds;
	uint32 NextReconnectRequestId = 0;
	UPROPERTY(Transient)
	FOutlierReconnectGameplayState ArenaWorkerReconnectGameplayState;
	bool bHasArenaWorkerReconnectGameplayState = false;
	UPROPERTY(Transient)
	TObjectPtr<AOutlierArenaPausePlayerState> ArenaWorkerPauseOwner;
	bool bArenaWorkerPairStartScheduled = false;
	bool bArenaWorkerPairStarted = false;
	bool bArenaWorkerGameplayStartScheduled = false;
	bool bArenaWorkerGameplayStarted = false;
	bool bArenaWorkerMatchCompleting = false;
	bool bArenaWorkerExitRequested = false;
	bool bListenHostReturnRequested = false;
	FOutlierMatchSaveContext ActiveMatchSaveContext;
	bool bPendingInitialSaveRestore = false;
	// 새 매치에만 적용한다. 저장 복원이나 재로딩 시 true로 되돌리지 않는다.
	bool bPendingInitialIntro = false;
	bool bInitialIntroStarted = false;
	bool bInitialIntroFailed = false;
	FGuid InitialIntroId;
	TWeakObjectPtr<AFirstPersonPlayerController> InitialIntroShooter;
	TWeakObjectPtr<AFirstPersonPlayerController> InitialIntroPartner;
	TSet<TWeakObjectPtr<AFirstPersonPlayerController>> InitialIntroPreparedPlayers;
	TSet<TWeakObjectPtr<AFirstPersonPlayerController>> InitialIntroReadyPlayers;
	int32 ActiveMatchPairId = INDEX_NONE;
	FGuid ListenGuestReconnectToken;
	FGuid ListenGuestPlayerId;
	EOutlierPlayerRole ListenGuestRole = EOutlierPlayerRole::None;
	int32 ListenGuestPairId = INDEX_NONE;
	UPROPERTY(Transient)
	TObjectPtr<APawn> ListenGuestReconnectPawn;
	bool bListenGuestDisconnected = false;
	FTimerHandle ArenaWorkerAutoCompleteTimerHandle;
	FTimerHandle ArenaWorkerReconnectTimerHandle;
	FTimerHandle ArenaWorkerExitTimerHandle;
	FTSTicker::FDelegateHandle ArenaWorkerPairSetupTickerHandle;
	FTSTicker::FDelegateHandle ArenaWorkerGameplayStartTickerHandle;
};
