// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "Network/OutlierGameOverStreaming.h"
#include "Network/ArenaTransitionPlacement.h"
#include "WorldPartition/WorldPartitionStreamingSource.h"

#include "CoreMinimal.h"
#include "Components/SlateWrapperTypes.h"
#include "GameFramework/PlayerController.h"
#include "GameplayTagContainer.h"
#include "Audio/OutlierAudioTypes.h"
#include "Cinematic/OutlierCinematicTypes.h"
#include "OutlierPlayerState.h"
#include "PlayerUIProvider.h"
#include "Save/OutlierCheckpointRestartVote.h"
#include "UI/UILayerTypes.h"
#include "UI/GameOverPendingTypes.h"
#include "UI/DeveloperConvenienceTypes.h"
#include "UI/PairPositionMarkerTypes.h"
#include "Upgrade/OutlierUpgradeTypes.h"
#include "Containers/Ticker.h"
#include "PostProcess/OutlierPostProcessVolume.h"
#include "VitalityPresentationTypes.h"
#include "FirstPersonPlayerController.generated.h"

class UOutlierAbilitySystemComponent;
class UInputMappingContext;
class UInputAction;
class UControllerInputConfig;
class UInGameSettingWidget;
class UDeveloperConvenienceWidget;
class UUpgradeMachineWidget;
class ULocalPlayerUILayerSubsystem;
class UPairPositionMarkerWidget;
class UTargetPointHudWidget;
class UDamageFeedbackLayer;
class UCameraShakeBase;
class UOutlierUpgradeSetData;
class UGameOverWidget;
class UOutlierEndingWidget;
class UGameOverPendingWidget;
class UWidget;
class SWidget;
class UGameViewportClient;
class AActor;
class AFirstPersonCharacter;
class UOutlierArenaSubsystem;
class AGameStateBase;
class AShooterCharacter;
class ATuto_EventTriggerVolume;
class ATuto_PassageTransitionVolume;
class AElevatorShaftController;
class ULocalPlayerPostProcessSubsystem;
enum class ESuitTransitionPhase : uint8;

// HUD 위젯을 숨길 사유가 생기는 순간의 Visibility를 저장했다가, 사유가 모두 풀리면 그 값으로 되돌린다.
struct FHudWidgetCollapseState
{
	ESlateVisibility VisibilityBeforeCollapse = ESlateVisibility::Visible;
	bool bCollapsed = false;

	void Apply(UWidget* Widget, bool bShow);
	void Reset() { bCollapsed = false; }
};

// Controller 단 카메라 암전 사유. 하나라도 남아 있으면 월드 렌더링을 검게 덮는다.
// 프리셋 전환은 별도의 최상단 Slate 가림과 오디오 차단도 함께 소유한다.
enum class ECameraBlackoutReason : uint8
{
	LevelLoad = 1 << 0, // 레벨 진입 후 인트로 재생(또는 인트로 없는 첫 Possess)까지
	GameOver = 1 << 1,  // GameOver 위젯 표시부터 리스폰 Possess까지
	PresetTransition = 1 << 2, // 레벨 선택 승인부터 새 강화 UI 표시까지
};

namespace FirstPersonInputModeTags
{
	inline FGameplayTag EMP()
	{
		static const FGameplayTag Tag =
			FGameplayTag::RequestGameplayTag(FName(TEXT("Input.Mode.EMP")));
		return Tag;
	}

	inline FGameplayTag Hack()
	{
		static const FGameplayTag Tag =
			FGameplayTag::RequestGameplayTag(FName(TEXT("Input.Mode.Hack")));
		return Tag;
	}

	inline FGameplayTag UI()
	{
		static const FGameplayTag Tag =
			FGameplayTag::RequestGameplayTag(FName(TEXT("Input.Mode.UI")));
		return Tag;
	}
}

DECLARE_MULTICAST_DELEGATE_OneParam(
	FOnCheckpointRestartVoteViewChanged,
	EOutlierCheckpointRestartVoteView);

DECLARE_MULTICAST_DELEGATE_FourParams(
	FOnUpgradePurchaseResult, uint32, AActor*, FName, bool);

/**
 * 
 */
UCLASS()
class OUTLIER_API AFirstPersonPlayerController : public APlayerController ,  public IPlayerUIProvider
{
	GENERATED_BODY()
	friend class FOutlierSuitTransitionTest;
	friend class FOutlierClientReloadRecoveryTest;
	friend class FPresentationProtectionPairRestoreTest;
	friend class FDeveloperConvenienceSessionTest;
	friend class FDeveloperConvenienceWidgetLifecycleTest;
	friend class FDeveloperConvenienceHitPresentationTest;
	friend class FPresetUpgradeClientReadinessTest;
	friend class ATuto_PassageTransitionVolume;
	friend struct FUpgradeNodeInteractionTestAccess;
	
public:
	AFirstPersonPlayerController();

	UFUNCTION(BlueprintPure, Category = "Developer Convenience")
	const FDeveloperConvenienceSnapshot& GetDeveloperConvenienceState() const { return DeveloperConvenienceState; }
	UFUNCTION(BlueprintCallable, Category = "Developer Convenience")
	FGuid RequestDeveloperConvenienceSession(bool bOpen, const FDeveloperConvenienceSnapshot& ExpectedState);
	UPROPERTY(BlueprintAssignable, Category = "Developer Convenience")
	FOnDeveloperConvenienceSessionResult OnDeveloperConvenienceSessionResult;
	UFUNCTION(Server, Reliable)
	void ServerRequestDeveloperConvenienceSession(FDeveloperConvenienceSessionRequest Request);
	UFUNCTION(Client, Reliable)
	void ClientDeveloperConvenienceSessionResult(FDeveloperConvenienceSessionResult Result);
	UFUNCTION(Server, Reliable)
	void ServerDeveloperConvenienceUIUnavailable(FGuid SessionId);
	bool HandleDeveloperConvenienceKey(const FKey& Key, bool bShiftDown, bool bRepeat);
	bool HasDeveloperConvenienceWidgetClass(bool bOperator) const;
	UFUNCTION(Client, Reliable)
	void ClientShowDeveloperConvenienceHit(APawn* DamagedPawn, FVector_NetQuantize DamageOrigin);
	bool HasActivePresentationProtection() const { return !PresentationProtectionRequests.IsEmpty(); }

	// 화면을 구성할 때 보관한 Snapshot을 전달한다. 오래된 화면의 클릭이 새 세션을 조작하면 안 된다.
	UFUNCTION(BlueprintCallable, Category = "Developer Convenience")
	FGuid RequestDeveloperConvenienceOption(EDeveloperConvenienceOption Option, bool bEnabled,
		const FDeveloperConvenienceSnapshot& ExpectedState);

	UPROPERTY(BlueprintAssignable, Category = "Developer Convenience")
	FOnDeveloperConvenienceStateChanged OnDeveloperConvenienceStateChanged;
	UPROPERTY(BlueprintAssignable, Category = "Developer Convenience")
	FOnDeveloperConvenienceOptionResult OnDeveloperConvenienceOptionResult;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	void SetDeveloperConvenienceStateFromServer(const FDeveloperConvenienceSnapshot& Snapshot);

	UFUNCTION(Server, Reliable)
	void ServerRequestDeveloperConvenienceOption(FDeveloperConvenienceOptionRequest Request);
	UFUNCTION(Client, Reliable)
	void ClientDeveloperConvenienceOptionResult(FDeveloperConvenienceOptionResult Result);
	// 회복 버튼에는 현재 화면의 Snapshot을 전달한다. 결과의 요청/세션 ID로 해당 클릭을 식별한다.
	UFUNCTION(BlueprintCallable, Category = "Developer Convenience")
	FGuid RequestDeveloperConvenienceTeamRecovery(const FDeveloperConvenienceSnapshot& ExpectedState);
	UPROPERTY(BlueprintAssignable, Category = "Developer Convenience")
	FOnDeveloperConvenienceRecoveryResult OnDeveloperConvenienceRecoveryResult;
	UFUNCTION(Server, Reliable)
	void ServerRequestDeveloperConvenienceTeamRecovery(FDeveloperConvenienceRecoveryRequest Request);
	UFUNCTION(Client, Reliable)
	void ClientDeveloperConvenienceRecoveryResult(FDeveloperConvenienceRecoveryResult Result);
	// 기존 레벨 선택 모듈의 OnPresetStageConfirmed(StageId)를 이 요청에 연결한다.
	UFUNCTION(BlueprintCallable, Category = "Developer Convenience")
	FGuid RequestDeveloperConveniencePreset(FName StageId, const FDeveloperConvenienceSnapshot& ExpectedState);
	UPROPERTY(BlueprintAssignable, Category = "Developer Convenience")
	FOnDeveloperConveniencePresetResult OnDeveloperConveniencePresetResult;
	UFUNCTION(Server, Reliable)
	void ServerRequestDeveloperConveniencePreset(FDeveloperConveniencePresetRequest Request);
	UFUNCTION(Client, Reliable)
	void ClientDeveloperConveniencePresetResult(FDeveloperConveniencePresetResult Result);
	UFUNCTION(Client, Reliable)
	void ClientPreparePresetUpgradeUI(FGuid RequestId, uint32 GameplayGeneration, int32 PairId,
		TSubclassOf<UUpgradeMachineWidget> WidgetClass);
	UFUNCTION(Server, Reliable)
	void ServerPresetUpgradeUIReady(FGuid RequestId, uint32 GameplayGeneration, bool bAvailable);
	UFUNCTION(Client, Reliable)
	void ClientOpenPresetUpgradeUI(FGuid RequestId, uint32 GameplayGeneration, const FUILayerPushRequest& Request);
	UFUNCTION(Client, Reliable)
	void ClientCancelPresetUpgradeUI(FGuid RequestId);
	UFUNCTION(Client, Reliable)
	void ClientBeginPresetTransition(FGuid RequestId, uint32 GameplayGeneration);
	UFUNCTION(BlueprintCallable, Category = "Developer Convenience")
	FGuid RequestDeveloperConvenienceReturnToTitle(const FDeveloperConvenienceSnapshot& ExpectedState);
	UPROPERTY(BlueprintAssignable, Category = "Developer Convenience")
	FOnDeveloperConvenienceTitleResult OnDeveloperConvenienceTitleResult;
	UFUNCTION(Server, Reliable)
	void ServerRequestDeveloperConvenienceReturnToTitle(FDeveloperConvenienceTitleRequest Request);
	UFUNCTION(Client, Reliable)
	void ClientDeveloperConvenienceTitleResult(FDeveloperConvenienceTitleResult Result);
	UFUNCTION(Client, Reliable)
	void ClientPrepareForTitleReturn(bool bWaitForServerTravel);
	// 보호는 연출 Actor 대신 Controller가 소유한다. 원본 Actor가 종료돼도 화면 복구까지 유지한다.
	bool BeginPresentationProtection(const FGuid& ExecutionId, AFirstPersonCharacter* Participant,
		AFirstPersonPlayerController* Peer = nullptr);
	void ReleasePresentationProtection(const FGuid& ExecutionId);
	bool IsPresentationProtectionCurrent(const FGuid& ExecutionId, const APawn* Participant) const;
	void AwaitPresentationProtectionRestore(const FGuid& ExecutionId, float MinimumDuration);
	void RecoverPresentationProtection(const FGuid& ExecutionId, float CleanupRevealDuration, bool bRevealScreen = true);
	UFUNCTION(Server, Reliable)
	void ServerNotifyPresentationRestored(FGuid ExecutionId, APawn* Participant, bool bRecovery = false);
	UFUNCTION(Client, Reliable)
	void ClientStartPassageFade(ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId, FOutlierScreenTransitionTiming Timing);
	UFUNCTION(Client, Reliable)
	void ClientRevealPassage(ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId, FVector Destination);
	UFUNCTION(Client, Reliable)
	void ClientClearPassageFade(ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId);
	UFUNCTION(Server, Reliable)
	void ServerNotifyPassageCovered(ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId);
	virtual void SetPawn(APawn* InPawn) override;
	virtual void ReceivedPlayer() override;
	virtual void FlushPressedKeys() override;

	/** 로컬 볼륨 진입은 레벨 액터의 RPC가 아닌 이 소유 transport를 사용한다. */
	bool NotifyTutorialVolumeEntered(ATuto_EventTriggerVolume* Volume);

	UFUNCTION(Server, Reliable)
	void ServerNotifyTutorialVolumeEntered(ATuto_EventTriggerVolume* Volume);

	UFUNCTION(Client, Reliable)
	void ClientTutorialVolumeEntryResult(ATuto_EventTriggerVolume* Volume, bool bAccepted);

	/** 에디터/콘솔 미리보기: 같은 서버 transport로 두 플레이어에게 EventID 하나를 요청한다. */
	bool RequestTutorialEvent(FGameplayTag EventTag, const FString& Source);

	UFUNCTION(Server, Reliable)
	void ServerRequestTutorialEvent(FGameplayTag EventTag);

	/** NonShipping WorldGuide 콘솔 transport. 변경은 항상 서버에서 실행한다. */
	UFUNCTION(Server, Reliable)
	void ServerDebugWorldGuide(FName Command, FGameplayTag WidgetID, FGameplayTag NextWidgetID);

	// Tester에서 호출하는 서버 헬퍼다. 게임플레이 키에는 연결하지 않는다.
	UFUNCTION(Server, Reliable)
	void ServerDebugTogglePairInvulnerability();

	// 은신 강화 검증용 서버 헬퍼다. 게임플레이 키에는 연결하지 않는다.
	UFUNCTION(Server, Reliable)
	void ServerDebugGrantStealthUpgrades();

	// 서버가 시작 당시 확보한 두 Controller에만 전달한다. Listen Host도 같은 로컬 처리 함수를 사용한다.
	void SendSuitTransitionPhaseFromServer(AShooterCharacter* Shooter, const FGuid& TransitionId,
		ESuitTransitionPhase Phase, const FOutlierScreenTransitionTiming& Timing);

	// 실제 연출 완료 콜백에서 요청받은 ID를 전달한다. 요청 수신/타이머만으로 호출하지 않는다.
	void NotifySuitFadeOutFinished(const FGuid& TransitionId);
	void NotifySuitPresentationReady(const FGuid& TransitionId);
	void NotifySuitFadeInFinished(const FGuid& TransitionId);

	// 서버 요청을 소유 클라이언트의 실제 암전 완료 콜백과 연결한다.
	void SendElevatorFadeFromServer(AElevatorShaftController* Shaft, const FGuid& ExecutionId,
		bool bReveal, float Duration);
	void SendElevatorArrivalPreparationFromServer(AElevatorShaftController* Shaft, const FGuid& ExecutionId);
	void SendElevatorScheduledRevealFromServer(AElevatorShaftController* Shaft, const FGuid& ExecutionId,
		double StartServerTime, float Duration);
	void ClearElevatorFadeFromServer(AElevatorShaftController* Shaft, const FGuid& ExecutionId);

	/** Client-owned transport for relevant AtLocation audio requests. */
	UFUNCTION(Server, Unreliable)
	void ServerRequestRelevantAudioAtLocation(const FOutlierAudioPlayRequest& Request);

	/** Delivers an already resolved Owner/Relevant sound to this client. */
	UFUNCTION(Client, Unreliable)
	void ClientPlayResolvedAudio(const FOutlierResolvedAudioPlay& ResolvedPlay);

	/** Stops a server-started persistent audio instance on this client. */
	UFUNCTION(Client, Unreliable)
	void ClientStopResolvedAudio(int32 AudioInstanceId);

	UFUNCTION(Client, Reliable)
	void ClientArenaLoad(FVector InSpawnLocation, uint32 ReconnectRequestId, uint32 GameplayGeneration = 0);

	UFUNCTION(Client, Reliable)
	void ClientAdmitListenArena(FVector InSpawnLocation, uint32 GameplayGeneration, const FGuid& MatchId,
		bool bUseStageBootstrap);

	UFUNCTION(Client, Reliable)
	void ClientPushUILayer(const FUILayerPushRequest& Request);

	UFUNCTION(Client, Reliable)
	void ClientShowEnding(TSubclassOf<UOutlierEndingWidget> EndingWidgetClass);
	bool IsEndingPresentationActive() const;

	UFUNCTION(Client, Reliable)
	void ClientShowGameOverPending(const FGameOverPendingRequest& Request, bool bIsRequester);

	UFUNCTION(Client, Reliable)
	void ClientCloseGameOverPending();

	UFUNCTION(Client, Reliable)
	void BeginGameOverRespawnTransition();

	// 체크포인트 재시작이 확정된 뒤 GameOver 이어하기와 같은 암막으로 덮는다. 해제는 새 Pawn Possess에서 한다.
	UFUNCTION(Client, Reliable)
	void ClientBeginCheckpointRestartTransition();

	UFUNCTION(Client, Reliable)
	void ClientRestoreGameOverSelection(const FGuid& RoundId, const FGuid& StreamingScopeId);

	UFUNCTION(Client, Reliable)
	void ClientRefreshGameOverStreaming(const FGuid& RoundId, const FGuid& ScopeId);

	UFUNCTION(Client, Reliable)
	void ClientStopGameOverStreaming(const FGuid& RoundId, bool bKeepSources);
	void FreezeGameOverStreamingSources(const FGuid& RoundId);
	void ReleaseGameOverStreamingSources(const FGuid& RoundId);

	UFUNCTION(BlueprintCallable, Category = "UI|InGame Setting")
	void RequestOpenInGameSetting();

	UFUNCTION(BlueprintCallable, Category = "UI|InGame Setting")
	void RequestCloseInGameSetting();
	void ShowInGameSettingFromServer(AActor* LayerOwner, bool bShowSettings);

	void RequestLeaveGame(bool bQuitAfterLeave = false);
	bool HasRequestedExplicitLeave() const { return bExplicitLeaveRequested; }
	FSimpleMulticastDelegate OnExplicitLeaveStateChanged;
	void ConfirmExplicitLeaveFromServer(bool bAccepted, bool bQuitAfterLeave);

	void RequestGameOverPendingChoice(const FGameOverPendingRequest& Request);
	void RequestGameOverPendingResponse(const FGameOverPendingRequest& Request, bool bApprove);
	void ShowGameOverPendingFromServer(const FGameOverPendingRequest& Request, bool bIsRequester);
	void CloseGameOverPendingFromServer();
	bool HasGameOverPendingWidgetClass() const;

	void RequestCheckpointRestart();
	void RequestCheckpointRestartResponse(bool bApprove);
	void RequestCancelCheckpointRestart();
	bool CanRequestCheckpointRestart() const { return bCanRequestCheckpointRestart; }
	EOutlierCheckpointRestartVoteView GetCheckpointRestartVoteView() const
	{
		return CheckpointRestartVoteView;
	}

	FOnCheckpointRestartVoteViewChanged OnCheckpointRestartVoteViewChanged;

	UFUNCTION(Client, Reliable)
	void ClientPopInGameSettingLayer(UObject* RequestOwner);

	UFUNCTION(Server, Reliable)
	void ServerTryActivateUpgradeNode(
		AActor* UpgradeOwner,
		FName NodeIdOrRowName,
		UOutlierUpgradeSetData* UpgradeSetData,
		uint32 RequestId);

	// 위젯이 다시 만들어져도 이전 응답과 새 요청의 ID가 겹치지 않게 컨트롤러가 발급한다.
	uint32 AllocateUpgradeRequestId();
	FOnUpgradePurchaseResult OnUpgradePurchaseResult;

	UFUNCTION(Client, Reliable)
	void ClientUpgradePurchaseResult(uint32 RequestId, AActor* UpgradeOwner, FName RowName, bool bSucceeded);

	UFUNCTION(Server, Reliable)
	void ServerNotifyArenaReady(uint32 GameplayGeneration, uint32 ReconnectRequestId = 0);

	UFUNCTION(Client, Reliable)
	void ClientReceiveArenaPlacement(uint32 Generation, const FArenaTransitionPlacementSnapshot& Snapshot);

	UFUNCTION(Server, Reliable)
	void ServerNotifyArenaPlacement(uint32 Generation, uint32 ReconnectRequestId, uint32 Revision,
		bool bReady, APawn* ConfirmedPawn);

	UFUNCTION(Client, Reliable)
	void ClientReleaseArenaPlacement(uint32 Generation, uint32 Revision);

	UFUNCTION(Server, Reliable)
	void ServerNotifyArenaPlacementReleased(uint32 Generation, uint32 ReconnectRequestId,
		uint32 Revision, APawn* ReleasedPawn);

	bool IsArenaPlacementInputLocked() const;

	UFUNCTION(Server, Reliable)
	void ServerNotifyArenaGameplayUnloaded(uint32 GameplayGeneration);

	UFUNCTION(Server, Reliable)
	void ServerNotifyArenaGameplayReloadFailed(uint32 GameplayGeneration);

	UFUNCTION(Client, Reliable)
	void ClientActivateArenaGameplayLevels(uint32 GameplayGeneration);

	UFUNCTION(Client, Reliable)
	void ClientRetryArenaGameplayReload(uint32 GameplayGeneration);

	UFUNCTION(Server, Reliable)
	void ServerOpenInGameSetting();

	UFUNCTION(Server, Reliable)
	void ServerCloseInGameSetting();

	UFUNCTION(Server, Reliable)
	void ServerRequestLeaveGame(bool bQuitAfterLeave);

	UFUNCTION(Client, Reliable)
	void ClientConfirmExplicitLeave(bool bAccepted, bool bQuitAfterLeave);

	UFUNCTION(Server, Reliable)
	void ServerRequestCheckpointRestart();

	UFUNCTION(Server, Reliable)
	void ServerRespondCheckpointRestart(bool bApprove);

	UFUNCTION(Server, Reliable)
	void ServerCancelCheckpointRestart();

	UFUNCTION(Client, Reliable)
	void ClientConfigureCheckpointRestart(bool bCanRequest);

	UFUNCTION(Client, Reliable)
	void ClientSetCheckpointRestartVoteView(EOutlierCheckpointRestartVoteView VoteView);

	UFUNCTION(Client, Reliable)
	void ClientPrepareForArenaExit();

	UFUNCTION(Client, Reliable)
	void ClientArenaRecoveryFailed(bool bReturnToLobby, const FString& Reason);

	UFUNCTION(Client, Reliable)
	void ClientConfigureListenReconnect(FGuid ReconnectToken);

	// Listen Host의 로컬 Controller에는 Client RPC가 전송되지 않으므로 서버가 같은 적용 함수를 직접 호출한다.
	void ConfigureCheckpointRestartFromServer(bool bCanRequest);
	void SetCheckpointRestartVoteViewFromServer(EOutlierCheckpointRestartVoteView VoteView);
	void CloseCheckpointRestartVoteUIFromServer(UObject* RequestOwner);

	// ArenaWorker(dedi)는 서버에서 Possess한 뒤 클라이언트가 설정된 서브레벨을
	// 표시할 때까지 기다린다. 스폰 좌표는 준비 완료 뒤의 위치 확인에도 사용한다.
	UFUNCTION(Client, Reliable)
	void ClientPrepareForArenaStart(FVector InSpawnLocation);

	UFUNCTION(Client, Reliable)
	void ClientPrepareForInitialCheckpointRestore();

	// 로딩 ACK는 빙의를 진행하고, 시네마틱 ACK는 별도로 최초 게임 시작 조건을 제어한다.
	UFUNCTION(Client, Reliable)
	void ClientPrepareArenaIntro(const FGuid& IntroId);
	UFUNCTION(Client, Reliable)
	void ClientStartArenaIntro(const FGuid& IntroId);
	UFUNCTION(Client, Reliable)
	void ClientCompleteArenaIntro(const FGuid& IntroId);
	UFUNCTION(Client, Reliable)
	void ClientReleaseArenaIntro(const FGuid& IntroId);
	UFUNCTION(Server, Reliable)
	void ServerNotifyCinematic(const FOutlierCinematicContext& Context);

	// 서버에서 계산한 폭발 충격을 소유 클라이언트의 CameraManager에 전달한다.
	UFUNCTION(Client, Unreliable)
	void ClientPlayExplosionCameraShake(
		TSubclassOf<UCameraShakeBase> CameraShakeClass,
		float Scale,
		bool bAllowInactivePawn);

	// 디버그: 요청한 페어의 arena를 서버 권위로 리로드
	// UFUNCTION(Server, Reliable)
	// void Server_RequestArenaReload();

	// 리로드 RPC에는 서버가 선택한 실제 리스폰 위치를 함께 전달한다.

	UFUNCTION(Client, Reliable)
	void ClientArenaGameplayReload(uint32 GameplayGeneration, FVector InSpawnLocation);

	// 클라이언트 콘솔에서 현재 스트리밍 상태와 레벨별 액터를 확인한다.
	// UFUNCTION(Exec)
	// void ArenaDumpClientGameplayReload();

	// UFUNCTION(Exec)
	// void ArenaDumpClientGameplayActors();

	// 사망 시 게임오버 화면을 띄운다 (페어 양쪽 컨트롤러에 각각 호출됨).
	UFUNCTION(Client, Reliable)
	void Client_ShowPresetSelect(const FGuid& RoundId, const FGuid& StreamingScopeId, bool bImmediateSelections = false);

	UFUNCTION(Server, Reliable)
	void ServerNotifyGameOverReady(const FGuid& RoundId);

	UFUNCTION(Server, Reliable)
	void ServerNotifyGameOverStreaming(const FGuid& RoundId, const FGuid& ScopeId, uint32 Generation,
		bool bReady, bool bFailed, const FString& PendingContent);

	UFUNCTION(Server, Reliable)
	void ServerNotifyGameOverUnavailable(const FGuid& RoundId);

	UFUNCTION(Server, Reliable)
	void ServerNotifyGameOverPendingUnavailable(const FGuid& RoundId, const FGuid& ProposalId);

	UFUNCTION(Server, Reliable)
	void ServerRequestGameOverPendingChoice(const FGameOverPendingRequest& Request);

	UFUNCTION(Server, Reliable)
	void ServerRespondGameOverPending(const FGuid& RoundId, const FGuid& ProposalId, bool bApprove);

	UFUNCTION()
	void HandleArenaShown();
	void HandleClientArenaLoad(FVector InSpawnLocation, uint32 ReconnectRequestId, uint32 GameplayGeneration,
		const FGuid& MatchId, bool bUseStageBootstrap = false);
	void HandleArenaGameplayReady(uint32 GameplayGeneration);
	void HandleArenaGameplayUnloaded(uint32 GameplayGeneration);
	void ControlMainWidget(bool InFlag) const;
	// 사망 사유를 켜고 끈다. 실제 표시 여부는 RefreshHudVisibility가 다른 사유와 합쳐서 정한다.
	void CollapseMainWidgetForDeath();
	void RestoreMainWidgetAfterDeath();
	// 서버가 소유 클라이언트에 예약한다. 실제 암전/HUD 해제는 새 Pawn을 잡을 때 실행한다.
	UFUNCTION(Client, Reliable)
	void ArmDeathTransitionReleaseOnPossess();

	// 사유별로 카메라 암전을 켜고 끈다. 로컬 Controller에서만 동작한다.
	void AddCameraBlackoutReason(ECameraBlackoutReason Reason);
	void RemoveCameraBlackoutReason(ECameraBlackoutReason Reason);
	void SetInitialCheckpointRestoreBlackout(bool bEnabled);
	void SetViewportTransitionCover(bool bEnabled, TSharedPtr<SWidget>& Cover,
		TWeakObjectPtr<UGameViewportClient>& Viewport);
	// 인트로의 Fade/시점을 정리한 뒤 로딩·GameOver 등 현재 암전 사유를 다시 적용한다.
	void RestoreCameraAfterCinematic();
	bool HasCameraBlackoutReason(ECameraBlackoutReason Reason) const
	{
		return (CameraBlackoutReasons & static_cast<uint8>(Reason)) != 0;
	}

	UFUNCTION(BlueprintCallable, Category = "Input|Input Mode")
	bool SetFirstPersonInputMode(FGameplayTag NewInputMode);

	UFUNCTION(BlueprintCallable, Category = "Input|Input Mode")
	bool TryRestoreFirstPersonDefaultInputMode(FGameplayTag ExpectedInputMode);

	UFUNCTION(BlueprintCallable, Category = "Input|Input Mode")
	bool RestoreFirstPersonDefaultInputMode();

	UFUNCTION(BlueprintPure, Category = "Input|Input Mode")
	FGameplayTag GetFirstPersonInputMode()const; 

	UFUNCTION(BlueprintPure, Category = "Input|Input Mode")
	bool IsFirstPersonInputMode(FGameplayTag InputMode) const;
	
protected:

	/** Input Mapping Contexts */
	UPROPERTY(EditAnywhere, Category = "Input|Input Mappings")
	TArray<UInputMappingContext*> DefaultMappingContexts;

	UPROPERTY(EditDefaultsOnly, Category = "Input")
	TObjectPtr<UControllerInputConfig> ControllerInputConfig;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair")
	EOutlierPlayerRole DefaultPlayerRole = EOutlierPlayerRole::None;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair")
	int32 DefaultPairId = 0;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Input|Input Mode")
	FGameplayTag CurrentFirstPersonInputMode;

	virtual void BeginPlay() override;
	virtual void Destroyed() override;
	virtual void PawnLeavingGame() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual bool GetStreamingSourcesInternal(TArray<FWorldPartitionStreamingSource>& OutStreamingSources) const override;
	virtual void AcknowledgePossession(APawn* P) override;
	virtual bool IsMoveInputIgnored() const override;
	virtual bool IsLookInputIgnored() const override;

	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnRep_PlayerState() override;

	// Input Mapping Context Setup
	virtual void SetupInputComponent() override;
	virtual bool InputKey(const FInputKeyEventArgs& Params) override;
	void HandleWidgetEscapeInput();
	void PlayWidgetEscapeLocal2DAudio();

	virtual TSubclassOf<UMainUIBase> GetMainUIClass_Implementation() const;

	virtual void BindMainUI();
	virtual void BindPostProcessSubSystem();

	void InitializeOutlierPlayerState();
	void RegisterCurrentPawnWithPlayerState();
	// SwapPlayerControllers 타이밍에 최초 ServerUpdateLevelVisibility 보고가 씹히는 경우를
	// 대비해, Possess 확정 후 현재 로드된 서브레벨 visibility를 서버에 다시 보고한다.
	void ReportLoadedLevelsVisibilityToServer();
	void TryNotifyArenaStartReady();
	// 리로드 RPC가 실어 보낸 새 스폰 위치를 기록한다.
	void ApplyServerArenaSpawnLocation(const FVector& InSpawnLocation);
	bool TickClientArenaContentReady(float DeltaTime);
	void StartClientGameOverStreaming(const FGuid& RoundId, const FGuid& ScopeId);
	void StopClientGameOverStreaming();
	bool TickClientGameOverStreaming(float DeltaTime);
	void ClearClientArenaContentWait();
	void ContinueClientGameplayReload();
	void ClearClientArenaGameplayReadyBinding(UOutlierArenaSubsystem& ArenaSubsystem);
	bool TickClientGameplayReloadWatchdog(float DeltaTime);
	void ClearClientGameplayReloadWatchdog();
	void FailClientGameplayReload(const FString& Reason);
	virtual void RefreshPostProcessState();

	virtual bool ShouldShowMainWidget() const;

public:
	// 숨김 사유(사망, Partner 빙의/인트로)를 합친다. 시네마틱 상태 전환에서도 갱신한다.
	virtual void RefreshHudVisibility();

	// 읽기 전용. 상호작용 위젯 디버그 로그(InteractableComponent)에서도 읽는다.
	bool IsHudHiddenForDeath() const { return bHudHiddenForDeath; }
	UMainUIBase* GetMainUIInstance() const { return ShooterUIInstance; }

protected:

	// 사망 연출의 Black Noise 텍스처가 나타날 때 GameOverWidget을 띄운다.
	void HandleDeathBlackNoiseStarted();
	void PushGameOverWidget();
	void NotifyGameOverUIUnavailable();
	UGameOverWidget* FindGameOverWidget() const;

	// Suit 전환 연출 지점. 암전은 LocalPlayer PP의 Screen Blackout(HUD 포함)으로 그리고, 완료 콜백에서 서버에 알린다.
	// Outlier.SuitTransition.BypassPresentation 1이면 PIE에서 연출 없이 바로 응답한다.
	virtual void RequestSuitFadeOut(const FGuid& TransitionId, float Duration);
	virtual void RequestSuitPresentationReady(const FGuid& TransitionId);
	virtual void RequestSuitFadeIn(const FGuid& TransitionId, float Duration);
	virtual void RequestSuitTransitionCleanup(const FGuid& TransitionId);

	void RefreshPairMarkerPresentation();

private:
	friend class FPairPositionMarkerLifecycleTest;
	friend class FPairPositionMarkerDamageTest;
	virtual void UpdateCameraManager(float DeltaSeconds) override;
	void BindPairMarkerSources(AOutlierPlayerState* State);
	void ClearPairMarkerSources();
	void BindPairMarkerPeer(AOutlierPlayerState* Peer);
	void HandlePairMarkerLinksChanged(AOutlierPlayerState* State);
	void HandlePairMarkerReload(uint32 GameplayGeneration);
	void HandlePairMarkerReady(uint32 GameplayGeneration);
	UFUNCTION()
	void HandlePairMarkerTargetDestroyed(AActor* Actor);
	void RefreshPairMarkerTarget();
	void SamplePairMarkerPosition();
	void SetPairMarkerTarget(AFirstPersonCharacter* Target, const AOutlierPlayerState* Peer);
	void BindPairMarkerDamageSource(APawn* Target);
	void HandlePairMarkerDamageApplied();
	UFUNCTION(Client, Reliable)
	void ClientShowPairMarkerHit(const FPairPositionMarkerHit& Hit);
	void UpdatePairMarkerDamageAvailability(bool bAvailable);
	bool QueuePairMarkerHit(const FPairPositionMarkerHit& Hit, double ServerTime, double Duration);
	void ApplyPendingPairMarkerHit();
	UFUNCTION()
	void OnRep_PairMarkerState();
	void UpdatePairMarkerPlacement();
	void ReleasePairMarkerHud();
	bool CanPresentPairMarker() const;
	bool ResolvePairMarkerPosition(FVector& OutPosition) const;
	bool IsPairMarkerTargetVisible() const;

	UPROPERTY(ReplicatedUsing = OnRep_PairMarkerState)
	FPairPositionMarkerSnapshot PairMarkerSnapshot;
	UPROPERTY(ReplicatedUsing = OnRep_PairMarkerState)
	FPairPositionMarkerTarget PairMarkerTarget;
	UPROPERTY(Transient)
	TObjectPtr<UTargetPointHudWidget> PairMarkerHud;
	UPROPERTY(Transient)
	TObjectPtr<UPairPositionMarkerWidget> PairMarkerWidget;
	UPROPERTY(EditDefaultsOnly, Category = "UI|Pair Marker")
	TSubclassOf<UPairPositionMarkerWidget> PairMarkerWidgetClass;
	TWeakObjectPtr<AOutlierPlayerState> PairMarkerPlayerState;
	TWeakObjectPtr<AOutlierPlayerState> PairMarkerPeer;
	TWeakObjectPtr<const AOutlierPlayerState> PairMarkerTargetPeer;
	TWeakObjectPtr<UOutlierAbilitySystemComponent> PairMarkerDamageSource;
	TWeakObjectPtr<UOutlierArenaSubsystem> PairMarkerArena;
	TWeakObjectPtr<ULocalPlayerUILayerSubsystem> PairMarkerLayers;
	FDelegateHandle PairMarkerCharactersHandle;
	FDelegateHandle PairMarkerRoleHandle;
	FDelegateHandle PairMarkerPeerCharactersHandle;
	FDelegateHandle PairMarkerPeerRoleHandle;
	FDelegateHandle PairMarkerReloadHandle;
	FDelegateHandle PairMarkerReadyHandle;
	FDelegateHandle PairMarkerDamageHandle;
	FTimerHandle PairMarkerSampleTimer;
	bool bPairMarkerReloading = false;
	bool bPairMarkerDamageHudAvailable = false;
	uint32 PairMarkerHitSequence = 0;
	uint32 LastPairMarkerHitSequence = 0;
	uint32 PresentedPairMarkerGeneration = 0;
	double PairMarkerDamageAcceptAfter = 0.0;
	FPairPositionMarkerHit PendingPairMarkerHit;
	// 두 역할의 Controller가 같은 서버 연출 스트림을 사용한다. Pawn 빙의와 원래 Partner HP는 별개다.
	void RefreshVitalitySources(AOutlierPlayerState* ChangedPlayerState);
	void ClearVitalitySources();
	void QueueVitalityPresentation(const FOutlierVitalityPresentationUpdate& Update);
	void FlushVitalityPresentation();
	UFUNCTION(Server, Reliable)
	void ServerRequestVitalitySnapshot();
	UFUNCTION(Client, Reliable)
	void ClientApplyVitalityPresentation(const TArray<FOutlierVitalityPresentationUpdate>& Updates);
	TWeakObjectPtr<AOutlierPlayerState> VitalityPlayerState;
	TWeakObjectPtr<UOutlierAbilitySystemComponent> VitalitySources[2];
	FDelegateHandle VitalitySourceHandles[2];
	FDelegateHandle VitalityCharactersHandle;
	uint32 VitalityGenerations[3] = {};
	uint32 VitalitySequences[3] = {};
	UPROPERTY(Transient)
	TArray<FOutlierVitalityPresentationUpdate> PendingVitalityUpdates;
	FTimerHandle VitalityFlushTimer;

	UFUNCTION(Client, Reliable)
	void ClientSetElevatorFade(AElevatorShaftController* Shaft, FGuid ExecutionId, bool bReveal, float Duration);

	UFUNCTION(Client, Reliable)
	void ClientClearElevatorFade(AElevatorShaftController* Shaft, FGuid ExecutionId);

	UFUNCTION(Server, Reliable)
	void ServerNotifyElevatorFadeFinished(AElevatorShaftController* Shaft, FGuid ExecutionId, bool bReveal);

	UFUNCTION(Client, Reliable)
	void ClientPrepareElevatorArrival(AElevatorShaftController* Shaft, FGuid ExecutionId);

	UFUNCTION(Server, Reliable)
	void ServerNotifyElevatorArrivalReady(AElevatorShaftController* Shaft, FGuid ExecutionId);

	UFUNCTION(Client, Reliable)
	void ClientScheduleElevatorReveal(AElevatorShaftController* Shaft, FGuid ExecutionId,
		double StartServerTime, float Duration);

	void ApplyLocalElevatorFade(AElevatorShaftController* Shaft, const FGuid& ExecutionId,
		bool bReveal, float Duration);
	void PollElevatorArrivalReady(FGuid ExecutionId);
	void PollElevatorScheduledReveal(FGuid ExecutionId);
	void HandleElevatorFadeFinished(FGuid ExecutionId, bool bReveal);
	void ClearLocalElevatorFade();
	void UnbindElevatorFadeCallbacks();

	TWeakObjectPtr<AElevatorShaftController> LocalElevatorShaft;
	TWeakObjectPtr<APawn> LocalElevatorFadePawn;
	TWeakObjectPtr<ULocalPlayerPostProcessSubsystem> ElevatorPostProcessSubsystem;
	FGuid LocalElevatorExecutionId;
	FDelegateHandle ElevatorCoveredHandle;
	FDelegateHandle ElevatorRevealedHandle;
	FTimerHandle ElevatorArrivalPollTimer;
	FTimerHandle ElevatorRevealTimer;
	TWeakObjectPtr<AGameStateBase> ElevatorServerClock;
	double ElevatorRevealStartServerTime = 0.0;
	float ElevatorRevealDuration = 0.0f;
	bool bLocalElevatorArrivalReadySent = false;
	// 0.02초 도착 준비 검사에서는 조건이 달라질 때만 대기 사유를 기록한다.
	FString LastElevatorArrivalWaitDiagnostic;
	bool bLocalElevatorRevealScheduled = false;
	bool bLocalElevatorRevealing = false;
	bool bLocalElevatorFadeReadySent = false;
	bool bElevatorOwnsLookInputBlock = false;

	bool TryActivateUpgradeNodeForRequest(AActor* UpgradeOwner, FName RowName, UOutlierUpgradeSetData* UpgradeSetData);
	uint32 LastUpgradeRequestId = 0;

	UFUNCTION(Client, Reliable)
	void ClientSetSuitTransitionPhase(AShooterCharacter* Shooter, FGuid TransitionId,
		ESuitTransitionPhase Phase, FOutlierScreenTransitionTiming Timing, FVector PartnerDestination);

	UFUNCTION(Server, Reliable)
	void ServerNotifySuitTransitionPhaseFinished(AShooterCharacter* Shooter, FGuid TransitionId,
		ESuitTransitionPhase Phase);

	void ApplyLocalSuitTransitionPhase(AShooterCharacter* Shooter, const FGuid& TransitionId,
		ESuitTransitionPhase Phase, const FOutlierScreenTransitionTiming& Timing, const FVector& PartnerDestination);
	void NotifySuitTransitionPhaseFinished(const FGuid& TransitionId, ESuitTransitionPhase Phase);
	void ClearLocalSuitTransition();

	struct FPresentationProtectionRequest
	{
		TWeakObjectPtr<AFirstPersonCharacter> Participant;
		TWeakObjectPtr<AFirstPersonPlayerController> Peer;
		uint32 Generation = 0;
		double Deadline = 0.0;
		double MinimumFinishTime = 0.0;
		bool bAwaitingRestore = false;
		bool bRestored = false;
		bool bRecoveryRequested = false;
	};
	TMap<FGuid, FPresentationProtectionRequest> PresentationProtectionRequests;
	TWeakObjectPtr<UOutlierArenaSubsystem> PresentationProtectionArena;
	FTSTicker::FDelegateHandle PresentationProtectionWatchdog;
	TMap<FGuid, FDelegateHandle> PresentationRecoveryCallbacks;
	TWeakObjectPtr<ULocalPlayerPostProcessSubsystem> PresentationRecoveryPostProcess;
	struct FPresentationLocalRestore
	{
		TWeakObjectPtr<APawn> Participant;
		double Deadline = 0.0;
	};
	TMap<FGuid, FPresentationLocalRestore> PresentationRestoredParticipants;
	TWeakObjectPtr<ATuto_PassageTransitionVolume> LocalPassageTransitionVolume;
	FTSTicker::FDelegateHandle PresentationRestoreWatchdog;
	bool TickPresentationRestore(float DeltaTime);
	bool TickPresentationProtection(float DeltaTime);
	void TryFinishPresentationProtection(const FGuid& ExecutionId);
	void ClearPresentationProtection();
	void HandlePresentationRecoveryFinished(FGuid ExecutionId, TWeakObjectPtr<APawn> Participant);
	void QueuePresentationRestore(FGuid ExecutionId, TWeakObjectPtr<APawn> Participant);
	UFUNCTION(Client, Reliable)
	void ClientRecoverPresentationProtection(FGuid ExecutionId, APawn* Participant, float Duration, bool bRevealScreen);

	// Screen Blackout 완료 콜백. 요청 ID를 값으로 받고, 현재 ID/단계 검증은 Notify가 맡는다.
	void HandleSuitScreenBlackoutCovered(FGuid TransitionId);
	void HandleSuitScreenBlackoutRevealed(FGuid TransitionId);
	void PollSuitPresentationReady(FGuid TransitionId);
	bool IsSuitPresentationReady() const;
	bool IsSuitPartnerArrivalReady() const;

	TWeakObjectPtr<AShooterCharacter> LocalSuitTransitionShooter;
	TWeakObjectPtr<APawn> LocalSuitTransitionPawn;
	FGuid LocalSuitTransitionId;
	FVector LocalSuitPartnerDestination = FVector::ZeroVector;
	float LocalSuitCleanupRevealDuration = 0.0f;
	FTimerHandle SuitPresentationPollTimer;
	// 조건이 처음 맞은 폴링에서는 새 ABP가 포즈를 한 번 평가하도록 다음 폴링까지 기다린다.
	bool bSuitPresentationReadyObserved = false;
	int32 SuitPresentationPollCount = 0;
	ESuitTransitionPhase LocalSuitTransitionPhase;
	bool bLocalSuitTransitionReadySent = false;


protected:

	bool bHasPendingArenaRequest = false;
	bool bUseListenStageBootstrapForAck = false;
	uint32 PendingGameplayGeneration = 0;
	uint32 PendingArenaReconnectRequestId = 0;
	double ClientGameplayReloadStartedAt = 0.0;
	bool bClientReloadBootstrapPending = false;
	bool bClientGameplayLoadAuthorized = false;
	bool bClientArenaReadyReported = false;
	FArenaTransitionPlacementSnapshot ClientArenaPlacement;
	TArray<TWeakObjectPtr<AActor>> ClientArenaPlacementInstances;
	bool bClientArenaPlacementReady = false;
	bool bClientArenaPlacementPossessionSent = false;
	bool bClientArenaPlacementInputLocked = false;
	uint32 ClientArenaPlacementReleaseRevision = 0;
	double ClientArenaPlacementOriginalStartAt = 0.0;
	TWeakObjectPtr<APawn> ClientArenaPlacementPawn;
	FString ClientArenaPlacementPendingReason;
	void UpdateClientArenaPlacement(bool bFromWatchdog = false);
	void ResetClientArenaPlacement();
	void ApplyLocalArenaPossessionPresentation(APawn* Pawn);
	bool bClientGameplayReloadFailed = false;
	bool bClientArenaExitPrepared = false;
	bool bClientAwaitingInitialCheckpointPlacement = false;
	TSharedPtr<SWidget> InitialCheckpointRestoreCover;
	TWeakObjectPtr<UGameViewportClient> InitialCheckpointRestoreViewport;
	FTSTicker::FDelegateHandle ClientGameplayReloadWatchdogHandle;
	FDelegateHandle ClientArenaGameplayReadyHandle;
	// 서버가 계산한 실제 스폰 위치. 클라이언트 준비 진단에도 사용한다.
	FVector PendingArenaSpawnLocation = FVector::ZeroVector;
	bool bWaitingForArenaStart = false;
	int32 ClientArenaReadyStableFrames = 0;
	FTSTicker::FDelegateHandle ClientArenaContentTickerHandle;

	// 서브레벨 로드 정체 진단. 완료로 강제 전환하지 않는다.
	double ClientArenaWaitSeconds = 0.0;

	UPROPERTY()
	TObjectPtr<UMainUIBase> ShooterUIInstance;
	FHudWidgetCollapseState MainWidgetCollapseState;
	bool bHudHiddenForDeath = false;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "UI")
	TSubclassOf<UMainUIBase> MainUIClass;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "UI|InGame Setting")
	TSubclassOf<UInGameSettingWidget> InGameSettingWidgetClass;

	// S3의 UI layer 진입에서 사용한다. 화면 제작과 버튼 배치는 프로젝트 WBP가 담당한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "UI|Developer Convenience")
	TSubclassOf<UUserWidget> DeveloperConvenienceWidgetClass;
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "UI|Developer Convenience")
	TSubclassOf<UUserWidget> DeveloperConvenienceWaitingWidgetClass;

	UPROPERTY(ReplicatedUsing = OnRep_DeveloperConvenienceState)
	FDeveloperConvenienceSnapshot DeveloperConvenienceState;
	UFUNCTION()
	void OnRep_DeveloperConvenienceState();
	void RefreshDeveloperConveniencePresentation();
	void ClearDeveloperConveniencePresentation();
	FUILayerHandle DeveloperConvenienceLayer;
	bool bClientTitleReturnPrepared = false;
	void TryReportPresetUpgradeUIReady();
	bool IsPresetUpgradeUIReady() const;
	void ClearPendingPresetUpgradeUI();
	void EndPresetTransition(const FGuid& RequestId);
	// 리로드에서 UI 레이어와 후처리를 초기화해도 유지되는 최상단 화면 가림이다.
	TSharedPtr<SWidget> PresetTransitionCover;
	TWeakObjectPtr<UGameViewportClient> PresetTransitionViewport;
	FGuid PresetTransitionRequestId;
	uint32 PresetTransitionGeneration = 0;
	FGuid PendingPresetUpgradeRequestId;
	FGuid LastOpenedPresetUpgradeRequestId;
	uint32 PendingPresetUpgradeGeneration = 0;
	int32 PendingPresetUpgradePairId = INDEX_NONE;
	bool bPresetUpgradeUIReadyReported = false;
	double PresetUpgradeUIWaitStartedAt = 0.0;
	FTimerHandle PresetUpgradeUIReadyTimer;
	TWeakObjectPtr<UOutlierArenaSubsystem> PresetUpgradeArena;
	TWeakObjectPtr<ULocalPlayerUILayerSubsystem> PresetUpgradeLayers;
	UPROPERTY(Transient)
	TSubclassOf<UUpgradeMachineWidget> PendingPresetUpgradeWidgetClass;
	UPROPERTY(Transient)
	TObjectPtr<UDeveloperConvenienceWidget> DeveloperConvenienceWidget;
	FGuid PresentedDeveloperConvenienceSession;
	bool bDeveloperConvenienceInputBlocked = false;
	UPROPERTY(Transient)
	TObjectPtr<UDamageFeedbackLayer> DeveloperHitWidget;
	FUILayerHandle DeveloperHitLayer;
	void ClearDeveloperHitPresentation();
	UFUNCTION()
	void HandleDeveloperHitPawnChanged(APawn* PreviousPawn, APawn* NewPawn);

	UPROPERTY(EditDefaultsOnly, Category = "UI|Game Over")
	TSubclassOf<UGameOverWidget> GameOverWidgetClass;

	FGameOverPendingRequest QueuedGameOverPendingRequest;
	bool bHasQueuedGameOverPendingRequest = false;
	bool bGameOverImmediateSelections = false;
	FGuid GameOverRoundId;
	FGuid GameOverStreamingSourceRound;
	FGuid GameOverClientStreamingScopeId;
	TArray<FWorldPartitionStreamingSource> GameOverStreamingSources;
	FGameOverStreamingReadiness GameOverClientStreaming;
	FTSTicker::FDelegateHandle GameOverClientStreamingTicker;
	TOptional<uint32> GameOverLastReportedGeneration;
	double GameOverNextStreamingDiagnosticTime = 0.0;
	bool bGameOverWasUsingStreamingVolumes = false;
	bool bGameOverStreamingReportedReady = false;
	bool bGameOverStreamingReportedFailure = false;
	bool bGameOverReadySent = false;
	bool bQueuedGameOverPendingRequester = false;

	bool bCanRequestCheckpointRestart = false;
	bool bExplicitLeaveRequested = false;

	// 리로드(리스폰) RPC를 받은 뒤 첫 Possess에서 사망 연출을 즉시 끊는다. Possess만으로 판단하면
	// 연출 도중의 다른 Possess(Partner의 적 해킹 등)까지 연출을 끊어서 위젯이 안 뜨게 된다.
	bool bReleaseDeathTransitionOnPossess = false;

	// ECameraBlackoutReason 비트 집합. 이 Controller가 켠 Fade만 끄도록 적용 여부를 따로 기록한다.
	uint8 CameraBlackoutReasons = 0;
	bool bCameraBlackoutApplied = false;
	void ApplyCameraBlackout();
	// 인트로를 준비 중이 아니면 레벨 로드 암전을 해제한다. 인트로가 있으면 시네마틱이 해제한다.
	void ReleaseLevelLoadBlackoutIfNoIntroPending();

	EOutlierCheckpointRestartVoteView CheckpointRestartVoteView =
		EOutlierCheckpointRestartVoteView::None;
};
