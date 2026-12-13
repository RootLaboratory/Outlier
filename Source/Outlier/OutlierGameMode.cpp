#include "OutlierGameMode.h"
#include "Logging/OutlierLog.h"
#include "OutlierGameInstance.h"
#include "Network/OutlierArenaCapacityBots.h"
#include "Network/OutlierGenerationNetworkProbe.h"
#include "Outlier.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Drone/Partner/PartnerVitalityComponent.h"
#include "GAS/Attributes/OutlierVitalAttributeSet.h"
#include "GAS/Attributes/OutlierShieldAttributeSet.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "Shooter/ShooterCharacter.h"
#include "Shooter/ShooterInventoryComponent.h"
#include "Weapon/WeaponBase.h"
#include "Weapon/LaserWeapon.h"
#include "Weapon/RangedWeaponBase.h"
#include "OutlierPlayerState.h"
#include "Save/OutlierCheckpoint.h"
#include "Save/OutlierCheckpointSnapshot.h"
#include "Save/PresetPlayerStart.h"
#include "Tutorial/WorldGuide/OutlierWorldGuideManager.h"
#include "Upgrade/PresetNodeProvideRow.h"
#include "Upgrade/OutlierPresetStageIds.h"
#include "Engine/DataTable.h"
#include "Engine/GameInstance.h"
#include "OutlierGameState.h"
#include "FrontendPlayerController.h"
#include "Network/OutlierArenaSubsystem.h"
#include "Network/OutlierArenaPausePlayerState.h"
#include "Network/OutlierArenaProcessSubsystem.h"
#include "Engine/NetDriver.h"
#include "Network/OutlierMatchmakingSubsystem.h"
#include "Save/OutlierSaveSubSystem.h"
#include "GameFramework/GameStateBase.h"
#include "Shooter/ShooterPlayerController.h"
#include "Drone/Partner/PartnerPlayerController.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "FirstPerson/FirstPersonCharacter.h"
#include "Engine/LocalPlayer.h"
#include "Engine/NetConnection.h"
#include "Engine/Player.h"
#include "Enemy/EnemyAdaptationSubsystem.h"
#include "Enemy/EnemyBase.h"
#include "Enemy/EnemyRoomSubsystem.h"
#include "Room/RoomCombatSubsystem.h"
#include "Room/RoomVolume.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/OverlapResult.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/WorldSettings.h"
#include "OutlierLobbyIdentitySubsystem.h"
#include "OutlierArenaSettings.h"
#include "CoreGlobals.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Streaming/ServerStreamingLevelsVisibility.h"
#include "TimerManager.h"
#include "Containers/Ticker.h"

bool FGameOverWorldPauseState::Begin(const TArray<APlayerController*>& Controllers)
{
	if (IsActive() || Controllers.IsEmpty())
	{
		return false;
	}
	for (APlayerController* Controller : Controllers)
	{
		if (IsValid(Controller))
		{
			ExpectedControllers.Add(Controller);
		}
	}
	if (ExpectedControllers.IsEmpty())
	{
		return false;
	}
	RoundId = FGuid::NewGuid();
	return true;
}

bool FGameOverWorldPauseState::Contains(const AController* Controller) const
{
	for (const TWeakObjectPtr<APlayerController>& Expected : ExpectedControllers)
	{
		if (Expected.IsValid() && Expected.Get() == Controller)
		{
			return true;
		}
	}
	return false;
}

bool FGameOverWorldPauseState::NotifyReady(
	APlayerController* Controller, const FGuid& InRoundId, UWorld* World)
{
	// 이전 사망의 늦은 통보와 중복 통보는 다음 정지의 근거가 될 수 없다.
	if (!World || World->GetNetMode() == NM_Client || !IsActive()
		|| bTransitioning || InRoundId != RoundId || !Contains(Controller)
		|| ReadyControllers.Contains(Controller) || UnavailableControllers.Contains(Controller)
		|| Controller->GetWorld() != World)
	{
		return false;
	}
	ReadyControllers.Add(Controller);
	return true;
}

void FGameOverWorldPauseState::SetServerStreamingReady(uint32 Generation, bool bReady)
{
	if (StreamingGeneration != Generation)
	{
		StreamingGeneration = Generation;
		StreamingReadyControllers.Reset();
	}
	bServerStreamingReady = bReady;
}

bool FGameOverWorldPauseState::SetPlayerStreamingReady(
	APlayerController* Controller, const FGuid& InRoundId, uint32 Generation, bool bReady)
{
	if (!CanMonitorStreaming() || InRoundId != RoundId || Generation != StreamingGeneration
		|| !Contains(Controller) || UnavailableControllers.Contains(Controller))
	{
		return false;
	}
	if (bReady)
	{
		StreamingReadyControllers.Add(Controller);
	}
	else
	{
		StreamingReadyControllers.Remove(Controller);
	}
	return true;
}

bool FGameOverWorldPauseState::IsStreamingReady() const
{
	return bServerStreamingReady && ExpectedControllers.Num() == 2
		&& StreamingReadyControllers.Num() == ExpectedControllers.Num();
}

void FGameOverWorldPauseState::CancelStreamingWait()
{
	bPauseAllowed = false;
	bServerStreamingReady = false;
	StreamingReadyControllers.Reset();
}

bool FGameOverWorldPauseState::NotifyUnavailable(APlayerController* Controller, const FGuid& InRoundId)
{
	if (!IsActive() || bTransitioning || InRoundId != RoundId || !Contains(Controller)
		|| ReadyControllers.Contains(Controller) || UnavailableControllers.Contains(Controller))
	{
		return false;
	}
	UnavailableControllers.Add(Controller);
	CancelStreamingWait();
	return true;
}

bool FGameOverWorldPauseState::TryPause(UWorld* World)
{
	if (!World || World->GetNetMode() == NM_Client || !IsActive() || bTransitioning || !bPauseAllowed
		|| PauseOwner.IsValid() || World->IsPaused())
	{
		return false;
	}
	if (!IsStreamingReady() || !AreAllUIsReady())
	{
		return false;
	}
	APlayerState* Owner = nullptr;
	for (const TWeakObjectPtr<APlayerController>& Expected : ExpectedControllers)
	{
		if (!Expected.IsValid() || Expected->GetWorld() != World || !IsValid(Expected->PlayerState))
		{
			return false;
		}
		Owner = Expected->PlayerState;
	}

	AWorldSettings* WorldSettings = World->GetWorldSettings();
	if (!Owner || !WorldSettings || WorldSettings->GetPauserPlayerState())
	{
		return false;
	}

	// 필수 스트리밍과 UI 확인을 마친 뒤 네이티브 Pauser 복제로 서버와 클라이언트를 함께 멈춘다.
	PauseOwner = Owner;
	WorldSettings->SetPauserPlayerState(Owner);
	WorldSettings->ForceNetUpdate();
	return true;
}

bool FGameOverWorldPauseState::CanSelect(const AController* Controller, const FGuid& InRoundId) const
{
	return !bTransitioning && InRoundId == RoundId && Contains(Controller) && AreAllUIsReady();
}

bool FGameOverWorldPauseState::BeginTransition(UWorld* World)
{
	if (!World || World->GetNetMode() == NM_Client || !IsActive() || bTransitioning)
	{
		return false;
	}
	AWorldSettings* Settings = World->GetWorldSettings();
	if (!Settings || (Settings->GetPauserPlayerState()
		&& Settings->GetPauserPlayerState() != PauseOwner.Get()))
	{
		return false;
	}
	// 정지만 해제하고 대상과 식별자는 보존한다. 실패 복구 또는 완료까지 늦은 요청을 막는다.
	if (PauseOwner.IsValid() && Settings->GetPauserPlayerState() == PauseOwner.Get())
	{
		Settings->SetPauserPlayerState(nullptr);
		Settings->ForceNetUpdate();
	}
	PauseOwner.Reset();
	bTransitioning = true;
	CancelStreamingWait();
	return true;
}

bool FGameOverWorldPauseState::RestoreSelection()
{
	if (!IsActive() || !bTransitioning)
	{
		return false;
	}
	for (const TWeakObjectPtr<APlayerController>& Controller : ExpectedControllers)
	{
		if (!Controller.IsValid())
		{
			return false;
		}
	}
	// 복구 UI의 준비를 다시 확인한다. 실패 전 선택/응답은 새 식별자와 일치하지 않는다.
	RoundId = FGuid::NewGuid();
	ReadyControllers.Reset();
	UnavailableControllers.Reset();
	bTransitioning = false;
	bPauseAllowed = true;
	return true;
}

void FGameOverWorldPauseState::RemoveDisconnectedController(AController* Controller, UWorld* World)
{
	// 남은 플레이어는 선택할 수 있지만 연결 종료 이후에는 다시 정지하지 않는다.
	AWorldSettings* Settings = World ? World->GetWorldSettings() : nullptr;
	if (Settings && PauseOwner.IsValid() && Settings->GetPauserPlayerState() == PauseOwner.Get())
	{
		Settings->SetPauserPlayerState(nullptr);
		Settings->ForceNetUpdate();
	}
	PauseOwner.Reset();
	CancelStreamingWait();
	for (auto It = ExpectedControllers.CreateIterator(); It; ++It)
	{
		if (It->Get() == Controller)
		{
			ReadyControllers.Remove(*It);
			UnavailableControllers.Remove(*It);
			It.RemoveCurrent();
			break;
		}
	}
	if (ExpectedControllers.IsEmpty())
	{
		Reset(World);
	}
}

void FGameOverWorldPauseState::Reset(UWorld* World)
{
	AWorldSettings* WorldSettings = World ? World->GetWorldSettings() : nullptr;
	// 다른 Pause가 소유자를 바꿨다면 그 정지는 건드리지 않는다.
	if (WorldSettings && PauseOwner.IsValid()
		&& WorldSettings->GetPauserPlayerState() == PauseOwner.Get())
	{
		WorldSettings->SetPauserPlayerState(nullptr);
		WorldSettings->ForceNetUpdate();
	}
	PauseOwner.Reset();
	RoundId.Invalidate();
	ExpectedControllers.Reset();
	ReadyControllers.Reset();
	UnavailableControllers.Reset();
	StreamingReadyControllers.Reset();
	StreamingGeneration = 0;
	bServerStreamingReady = false;
	bTransitioning = false;
	bPauseAllowed = true;
}

AOutlierGameMode::AOutlierGameMode()
{
	InitialIntroCompletedEventTag = FGameplayTag::RequestGameplayTag(TEXT("Event.006_Broken_Wall"), false);
}

bool AOutlierGameMode::IsDeveloperConvenienceParticipant(const AFirstPersonPlayerController* Controller) const
{
	const auto* State = IsValid(Controller) ? Controller->GetPlayerState<AOutlierPlayerState>() : nullptr;
	return State && Controller->GetWorld() == GetWorld() && State->GetPairId() != INDEX_NONE
		&& State->GetPairId() == DeveloperConvenienceState.PairId
		&& ((DeveloperConvenienceShooter == Controller && State->IsShooterPlayer())
			|| (DeveloperConveniencePartner == Controller && State->IsPartnerPlayer()));
}

EDeveloperConvenienceRequestResult AOutlierGameMode::RequestDeveloperConvenienceSession(
	AFirstPersonPlayerController* Requester, const FDeveloperConvenienceSessionRequest& Request)
{
	if (!HasAuthority() || !IsDeveloperConvenienceParticipant(Requester))
		return EDeveloperConvenienceRequestResult::InvalidPair;
	const auto* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
	if (!Request.RequestId.IsValid() || !Request.MatchId.IsValid()
		|| Request.MatchId != DeveloperConvenienceState.MatchId || !Arena
		|| Request.GameplayGeneration != DeveloperConvenienceState.GameplayGeneration
		|| Request.GameplayGeneration != Arena->GetGameplayGeneration())
		return EDeveloperConvenienceRequestResult::StaleContext;

	if (!Request.bOpen)
	{
		if (!DeveloperConvenienceState.SessionId.IsValid()) return EDeveloperConvenienceRequestResult::NoSession;
		if (Request.SessionId != DeveloperConvenienceState.SessionId)
			return EDeveloperConvenienceRequestResult::StaleContext;
		if (DeveloperConvenienceOperator != Requester) return EDeveloperConvenienceRequestResult::NotOperator;
		if (DeveloperConvenienceState.bTransitioning) return EDeveloperConvenienceRequestResult::Transitioning;
		InvalidateDeveloperConvenienceSession();
		return EDeveloperConvenienceRequestResult::Accepted;
	}
	// 열기에는 아직 세션 ID가 없다. 이전 화면에서 지연된 열기는 Revision으로 구분한다.
	if (Request.SessionId.IsValid() || Request.Revision != DeveloperConvenienceState.Revision)
		return EDeveloperConvenienceRequestResult::StaleContext;
	if (DeveloperConvenienceState.SessionId.IsValid() || PendingPresetUpgradeRequestId.IsValid()
		|| bArenaReloadInProgress || bCheckpointRestartInProgress
		|| bListenHostReturnRequested || bArenaWorkerMatchCompleting || GameOverWorldPause.IsActive()
		|| !GameOverActivePairs.IsEmpty() || SettingsPauseOwner.IsValid()
		|| CheckpointRestartVote.GetState() != EOutlierCheckpointRestartVoteState::Idle
		|| !IsPairGameplayReady() || GetWorld()->IsPaused())
		return EDeveloperConvenienceRequestResult::Transitioning;

	for (auto* PC : { DeveloperConvenienceShooter.Get(), DeveloperConveniencePartner.Get() })
	{
		if (!IsDeveloperConvenienceParticipant(PC) || PC->HasActivePresentationProtection()
			|| PC->GetPlayerState<AOutlierPlayerState>()->IsStatAllocatorUIOpenForGeneration(Request.GameplayGeneration))
			return EDeveloperConvenienceRequestResult::Transitioning;
		if (!PC->HasDeveloperConvenienceWidgetClass(PC == Requester))
			return EDeveloperConvenienceRequestResult::UIUnavailable;
	}
	if (!SetPause(Requester)) return EDeveloperConvenienceRequestResult::Transitioning;
	DeveloperConveniencePauseOwner = GetWorld()->GetWorldSettings()->GetPauserPlayerState();
	GetWorld()->GetWorldSettings()->ForceNetUpdate();
	// Listen의 로컬 위젯 생성은 즉시 실패 보고할 수 있다. 알림 전에 전체 세션을 확정한다.
	DeveloperConvenienceOperator = Requester;
	DeveloperConvenienceState.SessionId = FGuid::NewGuid();
	PublishDeveloperConvenienceState();
	return DeveloperConvenienceState.SessionId.IsValid()
		? EDeveloperConvenienceRequestResult::Accepted : EDeveloperConvenienceRequestResult::UIUnavailable;
}

void AOutlierGameMode::ClearDeveloperConvenienceWorldPause()
{
	auto* Settings = GetWorld() ? GetWorld()->GetWorldSettings() : nullptr;
	// 편의성이 획득한 정지만 해제한다. 다른 흐름이 인계받은 Pauser는 보존한다.
	if (Settings && DeveloperConveniencePauseOwner.IsValid()
		&& Settings->GetPauserPlayerState() == DeveloperConveniencePauseOwner.Get())
	{
		ClearPause();
		Settings->ForceNetUpdate();
	}
	DeveloperConveniencePauseOwner.Reset();
}

void AOutlierGameMode::OnDeveloperConvenienceUIUnavailable(
	AFirstPersonPlayerController* Controller, const FGuid& SessionId)
{
	if (HasAuthority() && IsDeveloperConvenienceParticipant(Controller) && SessionId.IsValid()
		&& SessionId == DeveloperConvenienceState.SessionId) InvalidateDeveloperConvenienceSession();
}

void AOutlierGameMode::RefreshDeveloperConveniencePair(
	AOutlierPlayerState* ShooterState, AOutlierPlayerState* PartnerState)
{
	if (!HasAuthority() || !ShooterState || !PartnerState || !ShooterState->IsShooterPlayer()
		|| !PartnerState->IsPartnerPlayer() || ShooterState->GetPairId() == INDEX_NONE
		|| ShooterState->GetPairId() != PartnerState->GetPairId()
		|| bListenHostReturnRequested || bArenaWorkerMatchCompleting) return;
	auto* Shooter = Cast<AFirstPersonPlayerController>(GetControllerFromPlayerState(ShooterState));
	auto* Partner = Cast<AFirstPersonPlayerController>(GetControllerFromPlayerState(PartnerState));
	if (!Shooter || !Partner || Shooter == Partner) return;
	const UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
	const int64 Generation = Arena ? Arena->GetGameplayGeneration() : 0;
	const bool bNewPair = !DeveloperConvenienceState.MatchId.IsValid()
		|| DeveloperConvenienceState.PairId != ShooterState->GetPairId();
	if (!bNewPair && DeveloperConvenienceShooter == Shooter && DeveloperConveniencePartner == Partner
		&& DeveloperConvenienceState.GameplayGeneration == Generation)
	{
		ApplyDeveloperConvenienceCooldownOption();
		return;
	}
	if (bNewPair)
	{
		ResetDeveloperConvenienceState();
		DeveloperConvenienceState.PairId = ShooterState->GetPairId();
		DeveloperConvenienceState.MatchId = FGuid::NewGuid();
	}
	else
	{
		// 재접속/세대 교체는 옵션을 보존하되 이전 화면의 조작 권한은 승계하지 않는다.
		InvalidateDeveloperConvenienceSession();
	}
	DeveloperConvenienceShooter = Shooter;
	DeveloperConveniencePartner = Partner;
	DeveloperConvenienceState.GameplayGeneration = Generation;
	PublishDeveloperConvenienceState();
}

void AOutlierGameMode::ApplyDeveloperConvenienceCooldownOption()
{
	const AFirstPersonPlayerController* Shooter = DeveloperConvenienceShooter.Get();
	const AFirstPersonPlayerController* Partner = DeveloperConveniencePartner.Get();
	if (!HasAuthority() || !IsDeveloperConvenienceParticipant(Shooter) || !IsDeveloperConvenienceParticipant(Partner))
	{
		return;
	}
	const AOutlierPlayerState* ShooterState = Shooter->GetPlayerState<AOutlierPlayerState>();
	const AOutlierPlayerState* PartnerState = Partner->GetPlayerState<AOutlierPlayerState>();
	AShooterCharacter* ShooterPawn = ShooterState->GetShooterCharacter();
	APartnerCharacter* PartnerPawn = PartnerState->GetPartnerCharacter();
	// 빙의 Enemy가 아니라 원래 Partner ASC의 동결된 회차에도 옵션을 적용한다.
	if (ShooterPawn && ShooterPawn->GetOutlierAbilitySystemComponent())
	{
		ShooterPawn->GetOutlierAbilitySystemComponent()->SetDeveloperConvenienceFastCooldown(DeveloperConvenienceState.Options.bFastCooldown);
	}
	if (PartnerPawn && PartnerPawn->GetOutlierAbilitySystemComponent())
	{
		PartnerPawn->GetOutlierAbilitySystemComponent()->SetDeveloperConvenienceFastCooldown(DeveloperConvenienceState.Options.bFastCooldown);
	}
}

void AOutlierGameMode::PublishDeveloperConvenienceState()
{
	if (!HasAuthority()) return;
	ApplyDeveloperConvenienceCooldownOption();
	++DeveloperConvenienceState.Revision;
	for (AFirstPersonPlayerController* Controller :
		{ DeveloperConvenienceShooter.Get(), DeveloperConveniencePartner.Get() })
	{
		if (!IsValid(Controller)) continue;
		FDeveloperConvenienceSnapshot Snapshot = DeveloperConvenienceState;
		Snapshot.bIsOperator = Snapshot.SessionId.IsValid() && DeveloperConvenienceOperator == Controller;
		Controller->SetDeveloperConvenienceStateFromServer(Snapshot);
	}
}

void AOutlierGameMode::InvalidateDeveloperConvenienceSession()
{
	if (!HasAuthority()) return;
	ClearDeveloperConvenienceWorldPause();
	const bool bHadSession = DeveloperConvenienceState.SessionId.IsValid()
		|| DeveloperConvenienceState.bTransitioning || DeveloperConvenienceOperator.IsValid();
	DeveloperConvenienceState.SessionId.Invalidate();
	DeveloperConvenienceState.bTransitioning = false;
	DeveloperConvenienceOperator.Reset();
	if (bHadSession) PublishDeveloperConvenienceState();
}

void AOutlierGameMode::ResetDeveloperConvenienceState()
{
	if (!HasAuthority())
	{
		return;
	}
	PendingDeveloperTitleRequestId.Invalidate();
	ClearPendingPresetUpgradeUI();
	ClearDeveloperConvenienceWorldPause();
	// 페어 식별자를 지우기 전에 기존 ASC에도 기본 옵션을 반영한다.
	DeveloperConvenienceState.Options.bFastCooldown = false;
	ApplyDeveloperConvenienceCooldownOption();
	// 메뉴를 닫는 것과 매치를 끝내는 것을 구분한다. 기본값 복원은 이 매치 경계에서만 한다.
	const int64 PreviousRevision = DeveloperConvenienceState.Revision;
	DeveloperConvenienceState = FDeveloperConvenienceSnapshot();
	DeveloperConvenienceState.Revision = PreviousRevision;
	DeveloperConvenienceOperator.Reset();
	PublishDeveloperConvenienceState();
	DeveloperConvenienceShooter.Reset();
	DeveloperConveniencePartner.Reset();
}

bool AOutlierGameMode::IsDeveloperConvenienceCurrencyFreeFor(const AOutlierPlayerState* PlayerState) const
{
	if (!HasAuthority() || !IsValid(PlayerState) || PlayerState->GetWorld() != GetWorld()
		|| !DeveloperConvenienceState.MatchId.IsValid() || DeveloperConvenienceState.Options.bConsumeCurrency)
	{
		return false;
	}
	const AFirstPersonPlayerController* Shooter = DeveloperConvenienceShooter.Get();
	const AFirstPersonPlayerController* Partner = DeveloperConveniencePartner.Get();
	// 메뉴를 닫아도 옵션은 유지된다. 세션 대신 현재 페어의 PlayerState 소유 관계를 확인한다.
	return IsDeveloperConvenienceParticipant(Shooter) && IsDeveloperConvenienceParticipant(Partner)
		&& (PlayerState == Shooter->GetPlayerState<AOutlierPlayerState>()
			|| PlayerState == Partner->GetPlayerState<AOutlierPlayerState>());
}

bool AOutlierGameMode::IsDeveloperConvenienceInvincible(const AActor* Target) const
{
	if (!HasAuthority() || !IsValid(Target) || Target->GetWorld() != GetWorld()
		|| !DeveloperConvenienceState.MatchId.IsValid() || !DeveloperConvenienceState.Options.bInvincible)
	{
		return false;
	}
	const AFirstPersonPlayerController* Shooter = DeveloperConvenienceShooter.Get();
	const AFirstPersonPlayerController* Partner = DeveloperConveniencePartner.Get();
	if (!IsDeveloperConvenienceParticipant(Shooter) || !IsDeveloperConvenienceParticipant(Partner))
	{
		return false;
	}
	const AOutlierPlayerState* ShooterState = Shooter->GetPlayerState<AOutlierPlayerState>();
	const AOutlierPlayerState* PartnerState = Partner->GetPlayerState<AOutlierPlayerState>();
	if (Target == ShooterState->GetShooterCharacter() && Shooter->GetPawn() == Target)
	{
		return true;
	}
	// 원래 Partner 몸체는 빙의 중 Controller/PlayerState가 없어도 페어의 몸체로 남는다.
	if (Target == PartnerState->GetPartnerCharacter() && Target == ShooterState->GetPartnerCharacter())
	{
		return true;
	}
	const AEnemyBase* Enemy = Cast<AEnemyBase>(Target);
	// 현재 소유 관계로만 판정한다. 빙의 대기 대상이나 해제된 적에는 보호 효과를 남기지 않는다.
	return Enemy && Enemy->IsEnemyPossessed() && Cast<APartnerPlayerController>(Partner)
		&& Enemy->GetController() == Partner && Partner->GetPawn() == Enemy;
}

EDeveloperConvenienceRequestResult AOutlierGameMode::ValidateDeveloperConvenienceAction(
	AFirstPersonPlayerController* Requester, const FGuid& RequestId, const FGuid& MatchId,
	const FGuid& SessionId, int64 GameplayGeneration) const
{
	if (!HasAuthority() || !IsDeveloperConvenienceParticipant(Requester))
	{
		return EDeveloperConvenienceRequestResult::InvalidPair;
	}
	const UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
	if (!RequestId.IsValid() || !MatchId.IsValid() || MatchId != DeveloperConvenienceState.MatchId
		|| GameplayGeneration != DeveloperConvenienceState.GameplayGeneration
		|| !Arena || GameplayGeneration != Arena->GetGameplayGeneration())
	{
		return EDeveloperConvenienceRequestResult::StaleContext;
	}
	if (!DeveloperConvenienceState.SessionId.IsValid())
	{
		return EDeveloperConvenienceRequestResult::NoSession;
	}
	if (SessionId != DeveloperConvenienceState.SessionId)
	{
		return EDeveloperConvenienceRequestResult::StaleContext;
	}
	if (DeveloperConvenienceOperator != Requester)
	{
		return EDeveloperConvenienceRequestResult::NotOperator;
	}
	if (DeveloperConvenienceState.bTransitioning || bArenaReloadInProgress || bCheckpointRestartInProgress
		|| bListenHostReturnRequested || bArenaWorkerMatchCompleting || GameOverWorldPause.IsActive())
	{
		return EDeveloperConvenienceRequestResult::Transitioning;
	}
	return EDeveloperConvenienceRequestResult::Accepted;
}

EDeveloperConvenienceRequestResult AOutlierGameMode::RequestDeveloperConvenienceTeamRecovery(
	AFirstPersonPlayerController* Requester, const FDeveloperConvenienceRecoveryRequest& Request)
{
	const auto Validation = ValidateDeveloperConvenienceAction(Requester, Request.RequestId,
		Request.MatchId, Request.SessionId, Request.GameplayGeneration);
	if (Validation != EDeveloperConvenienceRequestResult::Accepted)
	{
		return Validation;
	}
	if (bDeveloperConvenienceRecoveryInProgress)
	{
		return EDeveloperConvenienceRequestResult::Transitioning;
	}
	auto* ShooterController = DeveloperConvenienceShooter.Get();
	auto* PartnerController = DeveloperConveniencePartner.Get();
	if (!IsDeveloperConvenienceParticipant(ShooterController) || !IsDeveloperConvenienceParticipant(PartnerController))
	{
		return EDeveloperConvenienceRequestResult::InvalidPair;
	}
	auto* ShooterState = ShooterController->GetPlayerState<AOutlierPlayerState>();
	auto* PartnerState = PartnerController->GetPlayerState<AOutlierPlayerState>();
	auto* Shooter = ShooterState->GetShooterCharacter();
	auto* Partner = PartnerState->GetPartnerCharacter();
	// 현재 페어의 몸체만 회복한다. 빙의 Enemy나 교체되기 전 Pawn을 회복 대상으로 사용하지 않는다.
	if (!IsValid(Shooter) || !IsValid(Partner) || Shooter->GetWorld() != GetWorld() || Partner->GetWorld() != GetWorld()
		|| ShooterController->GetPawn() != Shooter || PartnerState->GetShooterCharacter() != Shooter
		|| ShooterState->GetPartnerCharacter() != Partner || !IsValid(PartnerController->GetPawn()) || Shooter->IsDead())
	{
		return EDeveloperConvenienceRequestResult::TargetUnavailable;
	}
	auto* ShooterASC = Shooter->GetOutlierAbilitySystemComponent();
	auto* PartnerASC = Partner->GetOutlierAbilitySystemComponent();
	auto* Vitality = Partner->GetPartnerVitalityComponent();
	if (!ShooterASC || !PartnerASC || !Vitality || ShooterASC->GetAvatarActor() != Shooter
		|| PartnerASC->GetAvatarActor() != Partner || Shooter->GetMaxHealth() <= 0.0f || Shooter->GetCurHealth() <= 0.0f
		|| PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead())
		|| PartnerASC->GetNumericAttribute(UOutlierVitalAttributeSet::GetMaxHealthAttribute()) <= 0.0f
		|| (!Vitality->IsRebooting() && PartnerASC->GetNumericAttribute(UOutlierVitalAttributeSet::GetHealthAttribute()) <= 0.0f))
	{
		return EDeveloperConvenienceRequestResult::TargetUnavailable;
	}

	// 효과 제거는 동기 콜백을 실행한다. 복구 도중 들어온 요청이 같은 종료 경로를 재진입하지 못하게 한다.
	TGuardValue<bool> RecoveryGuard(bDeveloperConvenienceRecoveryInProgress, true);
	if (Vitality->IsRebooting())
	{
		// 정확한 Reboot 효과만 제거한다. 기존 콜백이 HP·행동·감지를 복구하며 다른 면역/쿨타임은 유지한다.
		if (!Vitality->RemoveRebootEffect())
		{
			return EDeveloperConvenienceRequestResult::TargetUnavailable;
		}
	}
	else if (!PartnerASC->RestoreHealthToMax())
	{
		return EDeveloperConvenienceRequestResult::TargetUnavailable;
	}
	if (!ShooterASC->RestoreHealthToMax())
	{
		return EDeveloperConvenienceRequestResult::TargetUnavailable;
	}
	const float MissingShield = ShooterASC->GetNumericAttribute(UOutlierShieldAttributeSet::GetMaxShieldAttribute())
		- ShooterASC->GetNumericAttribute(UOutlierShieldAttributeSet::GetShieldAttribute());
	// 기본 실드만 채운다. Partner 추가 실드의 수치·최대치·효과 수명에는 접근하지 않는다.
	if (Shooter->HasAcquiredSuit() && MissingShield > 0.0f
		&& !ShooterASC->ApplyShieldDeltaToSelf(MissingShield, EOutlierVitalityUpdatePolicy::Immediate))
	{
		return EDeveloperConvenienceRequestResult::TargetUnavailable;
	}
	return EDeveloperConvenienceRequestResult::Accepted;
}

EDeveloperConvenienceRequestResult AOutlierGameMode::RequestDeveloperConvenienceOption(
	AFirstPersonPlayerController* Requester, const FDeveloperConvenienceOptionRequest& Request)
{
	const auto Validation = ValidateDeveloperConvenienceAction(Requester, Request.RequestId,
		Request.MatchId, Request.SessionId, Request.GameplayGeneration);
	if (Validation != EDeveloperConvenienceRequestResult::Accepted)
	{
		return Validation;
	}

	bool* Value = nullptr;
	switch (Request.Option)
	{
	case EDeveloperConvenienceOption::Invincible: Value = &DeveloperConvenienceState.Options.bInvincible; break;
	case EDeveloperConvenienceOption::ConsumeCurrency: Value = &DeveloperConvenienceState.Options.bConsumeCurrency; break;
	case EDeveloperConvenienceOption::FastCooldown: Value = &DeveloperConvenienceState.Options.bFastCooldown; break;
	default: return EDeveloperConvenienceRequestResult::InvalidOption;
	}
	if (*Value != Request.bEnabled)
	{
		// 공유 값을 먼저 확정하고 ASC 적용과 양쪽 UI 게시를 같은 경로로 처리한다.
		*Value = Request.bEnabled;
		PublishDeveloperConvenienceState();
	}
	return EDeveloperConvenienceRequestResult::Accepted;
}

bool AOutlierGameMode::BeginSettingsPause(AFirstPersonPlayerController* Controller,
	AActor* LayerOwner, AFirstPersonPlayerController* OtherController)
{
	UWorld* World = GetWorld();
	if (!HasAuthority() || !Controller || !World || GameOverWorldPause.IsActive()
		|| DeveloperConvenienceState.SessionId.IsValid() || PendingPresetUpgradeRequestId.IsValid()
		|| bArenaReloadInProgress || bCheckpointRestartInProgress
		|| bListenHostReturnRequested || bArenaWorkerMatchCompleting)
	{
		return false;
	}
	// 이미 설정으로 정지한 페어는 자신의 대기창만 설정창으로 바꾼다.
	// 상대 화면을 다시 Push하지 않아 상세 설정과 현재 선택을 그대로 유지한다.
	if (SettingsPauseOwner.IsValid())
	{
		if ((Controller != SettingsPauseController.Get() && Controller != SettingsOtherController.Get())
			|| SettingsMenuUsers.Contains(Controller))
		{
			return false;
		}
		SettingsMenuUsers.Add(Controller);
		Controller->ShowInGameSettingFromServer(SettingsPauseLayerOwner.Get(), true);
		return true;
	}
	if (World->IsPaused() || !IsValid(LayerOwner))
	{
		return false;
	}
	// 데디 서버에는 로컬 PC가 없으므로 서버의 요청자 컨트롤러로 정지를 소유한다.
	if (!SetPause(Controller))
	{
		return false;
	}
	SettingsPauseOwner = World->GetWorldSettings()->GetPauserPlayerState();
	World->GetWorldSettings()->ForceNetUpdate();
	SettingsPauseController = Controller;
	SettingsOtherController = OtherController;
	SettingsPauseLayerOwner = LayerOwner;
	SettingsMenuUsers.Add(Controller);
	Controller->ShowInGameSettingFromServer(LayerOwner, true);
	if (OtherController && OtherController != Controller)
	{
		OtherController->ShowInGameSettingFromServer(LayerOwner, false);
	}
	return true;
}

void AOutlierGameMode::EndSettingsPause(AFirstPersonPlayerController* Controller)
{
	if (!HasAuthority() || GameOverWorldPause.IsActive()
		|| !Controller || (Controller != SettingsPauseController.Get()
			&& Controller != SettingsOtherController.Get()))
	{
		return;
	}
	if (SettingsMenuUsers.Remove(Controller) == 0)
	{
		return;
	}
	// 한 명이라도 설정 중이면 닫은 사람만 대기창으로 전환한다.
	// 마지막 사용자가 닫을 때 양쪽 UI와 월드 정지를 함께 정리한다.
	if (!SettingsMenuUsers.IsEmpty())
	{
		Controller->ShowInGameSettingFromServer(SettingsPauseLayerOwner.Get(), false);
		return;
	}
	ClearSettingsWorldPause();
}

void AOutlierGameMode::ClearSettingsWorldPause()
{
	AWorldSettings* Settings = GetWorld() ? GetWorld()->GetWorldSettings() : nullptr;
	// 소유자를 기록한 설정 정지만 해제한다. GameOver/매치 시작 전 정지는 이 경로의 대상이 아니다.
	if (Settings && SettingsPauseOwner.IsValid()
		&& Settings->GetPauserPlayerState() == SettingsPauseOwner.Get())
	{
		ClearPause();
		Settings->ForceNetUpdate();
	}
	for (AFirstPersonPlayerController* Controller : { SettingsPauseController.Get(), SettingsOtherController.Get() })
	{
		if (Controller && SettingsPauseLayerOwner.IsValid())
		{
			Controller->ClientPopInGameSettingLayer(SettingsPauseLayerOwner.Get());
		}
	}
	SettingsPauseOwner.Reset();
	SettingsPauseLayerOwner.Reset();
	SettingsPauseController.Reset();
	SettingsOtherController.Reset();
	SettingsMenuUsers.Reset();
	EvaluateGameOverPause();
}

bool AOutlierGameMode::CanControllerRequestCheckpointRestart(
	const APlayerController* Controller) const
{
	return Controller
		&& !bPendingInitialIntro
		&& !GameOverWorldPause.IsActive()
		&& !bArenaReloadInProgress
		&& !bCheckpointRestartInProgress
		&& !bListenHostReturnRequested
		&& !bArenaWorkerMatchCompleting
		&& CheckpointRestartVote.GetState() == EOutlierCheckpointRestartVoteState::Idle
		&& OutlierCheckpointRestartVote::CanRequest(
			GetNetMode(),
			Controller->IsLocalController());
}

bool AOutlierGameMode::RequestCheckpointRestart(
	AFirstPersonPlayerController* Requester)
{
	if (!HasAuthority() || !CanControllerRequestCheckpointRestart(Requester))
	{
		return false;
	}

	UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>()
		: nullptr;
	FOutlierCheckpointSnapshot RestoreSnapshot;
	if (!SaveSubsystem || !SaveSubsystem->GetRestoreSnapshot(RestoreSnapshot))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[Checkpoint.Restart] Request rejected: restore snapshot is unavailable Requester=%s"),
			*GetNameSafe(Requester));
		return false;
	}

	AOutlierPlayerState* RequesterPlayerState =
		Requester->GetPlayerState<AOutlierPlayerState>();
	if (!RequesterPlayerState)
	{
		return false;
	}

	const EOutlierPlayerRole ResponderRole = RequesterPlayerState->IsShooterPlayer()
		? EOutlierPlayerRole::Partner
		: RequesterPlayerState->IsPartnerPlayer()
			? EOutlierPlayerRole::Shooter
			: EOutlierPlayerRole::None;
	AOutlierPlayerState* ResponderPlayerState = ResponderRole != EOutlierPlayerRole::None
		? FindPairPlayerState(RequesterPlayerState->GetPairId(), ResponderRole)
		: nullptr;
	AFirstPersonPlayerController* Responder = Cast<AFirstPersonPlayerController>(
		GetControllerFromPlayerState(ResponderPlayerState));

	// 재시작은 상대 동의 없이 실행한다. 메뉴와 상대의 Pause 화면은 리로드가 확정된 뒤
	// 설정 정지 해제에서 함께 닫는다. 사전 실패는 GameOver처럼 메뉴와 정지를 그대로 둔다.
	LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Restarting;
	bCheckpointRestartInProgress = true;
	if (StartCheckpointRestart(Requester, [Requester, Responder]()
		{
			// 사전 검증을 모두 통과한 뒤에만 호출되므로 암막이 켜진 뒤 기존 Pawn으로 돌아가는 일은 없다.
			Requester->ClientBeginCheckpointRestartTransition();
			if (Responder && Responder != Requester)
			{
				Responder->ClientBeginCheckpointRestartTransition();
			}
			return true;
		}))
	{
		return true;
	}

	bCheckpointRestartInProgress = false;
	LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Rejected;
	return false;
}

bool AOutlierGameMode::RespondCheckpointRestart(
	AFirstPersonPlayerController* Responder,
	bool bApprove)
{
	if (!HasAuthority() || !CheckpointRestartVote.Respond(Responder, bApprove))
	{
		return false;
	}

	FinishCheckpointRestartVote(CheckpointRestartVote.GetState());
	return true;
}

bool AOutlierGameMode::CancelCheckpointRestart(
	AFirstPersonPlayerController* Requester)
{
	if (!HasAuthority() || !CheckpointRestartVote.Cancel(Requester))
	{
		return false;
	}

	FinishCheckpointRestartVote(EOutlierCheckpointRestartVoteState::Rejected);
	return true;
}

bool AOutlierGameMode::HandleCheckpointRestartEscape(
	AFirstPersonPlayerController* Controller)
{
	if (!CheckpointRestartVote.Contains(Controller))
	{
		return false;
	}

	if (CheckpointRestartVote.GetRequester() == Controller)
	{
		CancelCheckpointRestart(Controller);
	}
	else
	{
		RespondCheckpointRestart(Controller, false);
	}
	return true;
}

void AOutlierGameMode::FinishCheckpointRestartVote(
	EOutlierCheckpointRestartVoteState Result)
{
	AFirstPersonPlayerController* Requester = Cast<AFirstPersonPlayerController>(
		CheckpointRestartVote.GetRequester());
	AFirstPersonPlayerController* Responder = Cast<AFirstPersonPlayerController>(
		CheckpointRestartVote.GetResponder());
	UObject* LayerOwner = CheckpointRestartVoteLayerOwner.Get();

	if (Requester)
	{
		Requester->SetCheckpointRestartVoteViewFromServer(
			EOutlierCheckpointRestartVoteView::None);
		Requester->CloseCheckpointRestartVoteUIFromServer(LayerOwner);
	}
	if (Responder)
	{
		Responder->SetCheckpointRestartVoteViewFromServer(
			EOutlierCheckpointRestartVoteView::None);
		Responder->CloseCheckpointRestartVoteUIFromServer(LayerOwner);
	}

	if (Result == EOutlierCheckpointRestartVoteState::Approved)
	{
		if (CheckpointRestartVote.BeginRestart())
		{
			LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Restarting;
			bCheckpointRestartInProgress = true;
			if (StartCheckpointRestart(Requester))
			{
				if (bArenaReloadInProgress)
				{
					OUTLIER_LOG(Core, LogTemp, Log,
						TEXT("[Checkpoint.RestartVote] Approved; checkpoint reload started"));
				}
				return;
			}
		}

		// 파괴적인 리로드를 시작하기 전 검증 실패는 기존 Pawn을 유지한 채 투표만 닫는다.
		bCheckpointRestartInProgress = false;
		Result = EOutlierCheckpointRestartVoteState::Rejected;
	}

	LastCheckpointRestartVoteResult = Result;
	ClearSettingsWorldPause();
	CheckpointRestartVote.Reset();
	CheckpointRestartVoteLayerOwner.Reset();

	OUTLIER_LOG(Core, LogTemp, Log,
		TEXT("[Checkpoint.RestartVote] Finished Result=%d"),
		static_cast<int32>(Result));
}

bool AOutlierGameMode::StartCheckpointRestart(
	AFirstPersonPlayerController* Requester,
	TFunction<bool()> BeforeReload)
{
	UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>()
		: nullptr;
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr;
	AOutlierPlayerState* RequesterPlayerState = Requester
		? Requester->GetPlayerState<AOutlierPlayerState>()
		: nullptr;
	FOutlierCheckpointSnapshot Snapshot;
	if (!SaveSubsystem
		|| !ArenaSubsystem
		|| !RequesterPlayerState
		|| !ShooterClass
		|| !PartnerClass
		|| !ArenaSubsystem->IsGameplayLevelsReady()
		|| !SaveSubsystem->GetRestoreSnapshot(Snapshot))
	{
		UE_LOG(LogTemp, Error,
			TEXT("[Checkpoint.Restart] Preflight failed Requester=%s Save=%d Arena=%d ShooterClass=%d PartnerClass=%d"),
			*GetNameSafe(Requester),
			SaveSubsystem ? 1 : 0,
			ArenaSubsystem ? 1 : 0,
			ShooterClass ? 1 : 0,
			PartnerClass ? 1 : 0);
		return false;
	}

	const int32 PairId = RequesterPlayerState->GetPairId();
	AOutlierPlayerState* ShooterPlayerState = RequesterPlayerState->IsShooterPlayer()
		? RequesterPlayerState
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Shooter);
	AOutlierPlayerState* PartnerPlayerState = RequesterPlayerState->IsPartnerPlayer()
		? RequesterPlayerState
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Partner);
	if (!ShooterPlayerState || !PartnerPlayerState
		|| !GetControllerFromPlayerState(ShooterPlayerState)
		|| !GetControllerFromPlayerState(PartnerPlayerState)
		|| !ArenaSubsystem->GetArenaLoadedLevel())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[Checkpoint.Restart] Pair preflight failed PairId=%d ShooterPS=%s PartnerPS=%s"),
			PairId,
			*GetNameSafe(ShooterPlayerState),
			*GetNameSafe(PartnerPlayerState));
		return false;
	}
	for (AOutlierPlayerState* PlayerState : { ShooterPlayerState, PartnerPlayerState })
	{
		const APlayerController* Controller = Cast<APlayerController>(GetControllerFromPlayerState(PlayerState));
		if (!Controller || (!Controller->IsLocalController()
			&& !Controller->IsA<AFirstPersonPlayerController>()))
		{
			UE_LOG(LogTemp, Error,
				TEXT("[Checkpoint.Restart] Pair controller cannot receive reload RPC Player=%s"),
				*GetNameSafe(PlayerState));
			return false;
		}
	}

	// 리로드 세대 예약까지 성공한 뒤에만 정지를 해제하고 저장 상태를 적용한다.
	// 사전 실패는 현재 진행과 GameOver UI를 그대로 보존한다.
	return ReloadArenaAndRespawnPair(
		ShooterPlayerState, PartnerPlayerState,
		Snapshot.ShooterSpawnTransform, Snapshot.PartnerSpawnTransform,
		/*bRestoreCheckpointSnapshot=*/true, INDEX_NONE, MoveTemp(BeforeReload),
		[this, SaveSubsystem, ShooterPlayerState, PartnerPlayerState, Snapshot]()
		{
			if (UEnemyAdaptationSubsystem* EnemyAdaptationSubsystem =
				GetWorld()->GetSubsystem<UEnemyAdaptationSubsystem>())
			{
				const int32 StackBeforeRestore =
					OUTLIER_LOG_ACTIVE(Core, LogOutlier, Display)
						? EnemyAdaptationSubsystem->GetCurrentGunAdaptationStack() : 0;
				if (EnemyAdaptationSubsystem->SetGunAdaptationStack(
					Snapshot.GunAdaptationStack))
				{
					OUTLIER_LOG(Core,
						LogOutlier,
						Display,
						TEXT("[Checkpoint] Enemy adaptation restored Checkpoint=%s PreviousStack=%d RestoredStack=%d"),
						*Snapshot.CheckpointId.ToString(),
						StackBeforeRestore,
						EnemyAdaptationSubsystem->GetCurrentGunAdaptationStack());
				}
				else
				{
					UE_LOG(
						LogOutlier,
						Warning,
						TEXT("[Checkpoint] Enemy adaptation restore skipped Checkpoint=%s SavedStack=%d"),
						*Snapshot.CheckpointId.ToString(),
						Snapshot.GunAdaptationStack);
				}
			}

			// 새 Actor가 BeginPlay에서 읽는 월드 진행과 공유 내성 Stack을 먼저 되돌린 뒤
			// 설정된 게임플레이 서브레벨을 내린다. 순서를 뒤집으면 새 Actor가 재시작 직전 상태를 잠깐 적용한다.
			SaveSubsystem->RestoreCurrentWorldProgress(Snapshot.WorldProgress);
			SaveSubsystem->RestoreCurrentRoomPhaseProgress(Snapshot.RoomPhaseProgress);
			SaveSubsystem->RestoreCurrentDestroyedTurretIds(Snapshot.DestroyedTurretIds);
			SaveSubsystem->RestoreFiredTutorialEvents(Snapshot.FiredTutorialEvents);
			ShooterPlayerState->RestoreCheckpointProgress(
				Snapshot.ShooterProgress.NodeCount,
				EOutlierUpgradeRole::Shooter,
				Snapshot.ShooterProgress.ActivatedUpgradeNodeIds);
			PartnerPlayerState->RestoreCheckpointProgress(
				Snapshot.PartnerProgress.NodeCount,
				EOutlierUpgradeRole::Partner,
				Snapshot.PartnerProgress.ActivatedUpgradeNodeIds);
			ShooterPlayerState->SetSuitMeshes(
				Snapshot.SuitSnapshot.FirstPersonMesh,
				Snapshot.SuitSnapshot.ThirdPersonMesh);
			ShooterPlayerState->SetLoadoutSnapshot(Snapshot.LoadoutSnapshot);
			ShooterPlayerState->SetAcquiredSuit(Snapshot.SuitSnapshot.bAcquired);
			// 슈트는 페어 단위 획득이다. 획득 전 체크포인트로 돌아가면 양쪽 PS를 함께 되돌린다.
			PartnerPlayerState->SetAcquiredSuit(Snapshot.SuitSnapshot.bAcquired);

			ResetRuntimeCombatStateForRespawn();
		}, NAME_None, &Snapshot);
}

void AOutlierGameMode::FinishCheckpointRestart()
{
	if (!bCheckpointRestartInProgress)
	{
		return;
	}

	bCheckpointRestartInProgress = false;
	LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Idle;
	CheckpointRestartVote.Reset();
	CheckpointRestartVoteLayerOwner.Reset();
	ClearSettingsWorldPause();
	OUTLIER_LOG(Core, LogTemp, Log, TEXT("[Checkpoint.Restart] Reload completed; gameplay resumed"));
}

void AOutlierGameMode::CancelCheckpointRestartVoteForDisconnect(
	APlayerController* ExitingPlayer)
{
	if (CheckpointRestartVote.GetState() == EOutlierCheckpointRestartVoteState::VotePending
		&& CheckpointRestartVote.Contains(ExitingPlayer))
	{
		FinishCheckpointRestartVote(EOutlierCheckpointRestartVoteState::Rejected);
	}
}

void AOutlierGameMode::InitGame(
	const FString& MapName,
	const FString& Options,
	FString& ErrorMessage)
{
	// 역할을 못 읽는 경우의 폴백 클래스. 정상 경로에서는 SpawnPlayerController 오버라이드가
	// 접속 URL(?Role=Shooter)을 보고 역할별 Controller를 직접 스폰하므로 여기까지 오지 않는다.
	// 역할별 BP Controller를 바로 만들면 BeginPlay에서 역할 HUD가 먼저 뜨는 문제가 있어
	// 원래는 공통 Controller로 받았다가 교체했었는데, 그 교체가 dedi에서 레벨 가시화 RPC를
	// 폐기시키는 원인이라 제거했다.
	if (IsArenaWorkerProcess())
	{
		PlayerControllerClass = AFirstPersonPlayerController::StaticClass();
	}

	Super::InitGame(MapName, Options, ErrorMessage);
}

void AOutlierGameMode::InitGameState()
{
	Super::InitGameState();
}

void AOutlierGameMode::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ResetDeveloperConvenienceState();
	if (ArenaRecoveryTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaRecoveryTickerHandle);
		ArenaRecoveryTickerHandle.Reset();
	}
	StopGameOverStreamingMonitor();
	GameOverWorldPause.Reset(GetWorld());
	ClearSettingsWorldPause();
	CheckpointRestartVote.Reset();
	CheckpointRestartVoteLayerOwner.Reset();
	ClearArenaGameplayReloadDelegates();
	GetWorldTimerManager().ClearTimer(ArenaWorkerReloadFailureTimerHandle);
	GetWorldTimerManager().ClearTimer(ArenaWorkerReconnectTimerHandle);
	if (ArenaWorkerPairSetupTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaWorkerPairSetupTickerHandle);
		ArenaWorkerPairSetupTickerHandle.Reset();
	}
	if (ArenaWorkerGameplayStartTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaWorkerGameplayStartTickerHandle);
		ArenaWorkerGameplayStartTickerHandle.Reset();
	}

	ClearArenaWorkerWorldPause();
	ClearListenReconnectPawn();
	Super::EndPlay(EndPlayReason);
}

bool AOutlierGameMode::IsArenaWorkerProcess() const
{
	return !IsDirectPairTestWorld(GetWorld())
		&& FParse::Param(FCommandLine::Get(), TEXT("OutlierArenaWorker"));
}

bool AOutlierGameMode::UsesStaticArenaHandoff() const
{
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	return IsArenaWorkerProcess()
		&& Settings
		&& Settings->bUseStaticArenaHandoff;
}

bool AOutlierGameMode::IsArenaWorkerPreloadReady() const
{
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	return ArenaSubsystem && ArenaSubsystem->IsArenaContentReady();
}

void AOutlierGameMode::PauseArenaWorkerWorld()
{
	UWorld* World = GetWorld();
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	if (!HasAuthority()
		|| !IsArenaWorkerProcess()
		|| bArenaWorkerGameplayStarted
		|| !World
		|| !Settings
		|| !Settings->IsArenaWorld(World)
		|| World->IsPaused())
	{
		return;
	}

	APresetPlayerStart* StreamingStart = nullptr;
	TArray<AActor*> PresetStarts;
	UGameplayStatics::GetAllActorsOfClass(
		World, APresetPlayerStart::StaticClass(), PresetStarts);
	for (AActor* Actor : PresetStarts)
	{
		APresetPlayerStart* PresetStart = Cast<APresetPlayerStart>(Actor);
		if (PresetStart
			&& PresetStart->GetPresetId() == OutlierPresetStageIds::Start
			&& PresetStart->GetLevel() == World->PersistentLevel)
		{
			StreamingStart = PresetStart;
			break;
		}
	}

	if (!StreamingStart)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaWorker] Persistent PresetStart with PresetId=Start was not found; cannot create preload source"));
		return;
	}

	const FTransform StreamingStartTransform = StreamingStart->GetActorTransform();

	AOutlierArenaPausePlayerState* PauseOwner =
		World->SpawnActorDeferred<AOutlierArenaPausePlayerState>(
			AOutlierArenaPausePlayerState::StaticClass(),
			StreamingStartTransform,
		nullptr,
		nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!PauseOwner)
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaWorker] Failed to create the pre-match pause owner"));
		return;
	}

	PauseOwner->SetFlags(RF_Transient);
	UGameplayStatics::FinishSpawningActor(PauseOwner, StreamingStartTransform);

	ArenaWorkerPauseOwner = PauseOwner;

	World->GetWorldSettings()->SetPauserPlayerState(PauseOwner);

	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaWorker] Arena world paused until both clients are ready"));
}

void AOutlierGameMode::ClearArenaWorkerWorldPause()
{
	UWorld* World = GetWorld();
	if (World && World->GetWorldSettings()->GetPauserPlayerState() == ArenaWorkerPauseOwner)
	{
		World->GetWorldSettings()->SetPauserPlayerState(nullptr);
	}

	if (ArenaWorkerPauseOwner)
	{
		ArenaWorkerPauseOwner->Destroy();
		ArenaWorkerPauseOwner = nullptr;
	}
	EvaluateGameOverPause();
}

void AOutlierGameMode::ScheduleArenaWorkerPairSetup()
{
	if (bArenaWorkerPairStartScheduled || bArenaWorkerPairStarted)
	{
		return;
	}

	bArenaWorkerPairStartScheduled = true;
	ArenaWorkerPairSetupTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &AOutlierGameMode::HandleArenaWorkerPairSetupTick));
}

bool AOutlierGameMode::HandleArenaWorkerPairSetupTick(float DeltaTime)
{
	(void)DeltaTime;
	ArenaWorkerPairSetupTickerHandle.Reset();
	TryStartArenaWorkerPair();
	return false;
}

bool AOutlierGameMode::RegisterCheckpoint(AController* Controller, AOutlierCheckpoint* Checkpoint, bool bRefreshSnapshot)
{
	if (!HasAuthority() || bCheckpointCommitInProgress || !IsValid(Controller) || !IsValid(Checkpoint)
		|| Checkpoint->GetWorld() != GetWorld() || Checkpoint->GetCheckpointId().IsNone()
		|| !Checkpoint->CanCaptureSnapshot(Controller, bRefreshSnapshot))
	{
		return false;
	}

	AOutlierPlayerState* TriggeringPS = Controller->GetPlayerState<AOutlierPlayerState>();
	if (!TriggeringPS)
	{
		return false;
	}
	const int32 PairId = TriggeringPS->GetPairId();
	if (GameOverActivePairs.Contains(PairId))
	{
		return false;
	}
	AOutlierPlayerState* ShooterPS = TriggeringPS->IsShooterPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Shooter);
	AOutlierPlayerState* PartnerPS = TriggeringPS->IsPartnerPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Partner);
	if (!ShooterPS || !PartnerPS || PairId == INDEX_NONE || ShooterPS->GetPairId() != PairId
		|| PartnerPS->GetPairId() != PairId)
	{
		return false;
	}

	if (AController* PartnerController = GetControllerFromPlayerState(PartnerPS);
		PartnerController && Cast<AEnemyBase>(PartnerController->GetPawn()))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[Checkpoint] Commit rejected while Partner possesses an enemy Id=%s"),
			*Checkpoint->GetCheckpointId().ToString());
		return false;
	}
	TGuardValue<bool> CommitGuard(bCheckpointCommitInProgress, true);
	const UEnemyRoomSubsystem* EnemyRoomSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UEnemyRoomSubsystem>()
		: nullptr;
	URoomCombatSubsystem* RoomCombatSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<URoomCombatSubsystem>()
		: nullptr;

	UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>()
		: nullptr;
	if (!SaveSubsystem)
	{
		return false;
	}
	if (!SaveSubsystem->HasValidStableIds())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[Checkpoint] Commit rejected because stable Id validation failed"));
		return false;
	}
	const UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
	const int32 Generation = Arena ? static_cast<int32>(Arena->GetGameplayGeneration()) : INDEX_NONE;
	auto CanCapture = [&]()
	{
		AShooterCharacter* Shooter = ShooterPS->GetShooterCharacter();
		APartnerCharacter* Partner = PartnerPS->GetPartnerCharacter();
		AController* ShooterController = GetControllerFromPlayerState(ShooterPS);
		AController* PartnerController = GetControllerFromPlayerState(PartnerPS);
		return IsPairGameplayReady() && PairId == ActiveMatchPairId && IsValid(Checkpoint)
			&& Checkpoint->CanCaptureSnapshot(Controller, bRefreshSnapshot)
			&& SaveSubsystem->HasValidStableIds() && Arena
			&& static_cast<int32>(Arena->GetGameplayGeneration()) == Generation
			&& IsValid(Shooter) && !Shooter->IsDead() && IsValid(Partner)
			&& ShooterController && ShooterController->GetPawn() == Shooter
			&& PartnerController && PartnerController->GetPawn() == Partner;
	};
	FString CleanupReason;
	if (!CanCapture() || !RoomCombatSubsystem
		|| !RoomCombatSubsystem->CanFinishCombatForCheckpoint(CleanupReason))
	{
		UE_LOG(LogTemp, Warning, TEXT("[Checkpoint] Save/cleanup preflight rejected Id=%s Reason=%s"),
			*Checkpoint->GetCheckpointId().ToString(), *CleanupReason);
		return false;
	}

	FOutlierCheckpointSnapshot Snapshot;
	if (!BuildPairCheckpointSnapshot(
		ShooterPS,
		PartnerPS,
		Checkpoint->GetCheckpointId(),
		false,
		Checkpoint->GetSpawnTransform(),
		Checkpoint->GetPartnerSpawnTransform(),
		Snapshot) || !SaveSubsystem->CanCommitDurableCheckpointSnapshot(Snapshot, bRefreshSnapshot))
	{
		return false;
	}
	// 캡처 가능 여부까지 확인한 다음 제거한다. 완료 알림이 Reset/Reload하면 저장하지 않는다.
	if (!RoomCombatSubsystem->FinishCombatForCheckpoint() || !CanCapture()
		|| RoomCombatSubsystem->HasActiveCombatReservation()
		|| (EnemyRoomSubsystem && EnemyRoomSubsystem->HasActiveCombat())
		|| !BuildPairCheckpointSnapshot(ShooterPS, PartnerPS, Checkpoint->GetCheckpointId(), false,
			Checkpoint->GetSpawnTransform(), Checkpoint->GetPartnerSpawnTransform(), Snapshot))
	{
		UE_LOG(LogTemp, Warning, TEXT("[Checkpoint] Cleanup/final capture interrupted; previous save retained"));
		return false;
	}
	Snapshot.SaveReason = EOutlierCheckpointSaveReason::Trigger;
	Snapshot.RoomTag = Checkpoint->GetCombatRoomTag();
	Snapshot.NextPhaseIndex = Snapshot.RoomTag.IsValid() ? 0 : INDEX_NONE;
	if (SaveSubsystem->HasWorldProgress(EOutlierWorldProgressType::CompletedEncounter, Snapshot.RoomTag.GetTagName()))
	{
		Snapshot.NextPhaseIndex = INDEX_NONE;
	}
	// 업그레이드 추가 저장도 이미 완료한 차수를 보존한다. 입구 저장이라고 Phase0으로 되돌리지 않는다.
	if (const FOutlierRoomPhaseProgress* Progress = Snapshot.RoomPhaseProgress.Find(Snapshot.RoomTag))
	{
		Snapshot.NextPhaseIndex = Progress->NextPhaseIndex;
	}
	if (!SaveSubsystem->CommitDurableCheckpointSnapshot(Snapshot, bRefreshSnapshot))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[Checkpoint] Disk commit failed; trigger remains pending. Id=%s"),
			*Snapshot.CheckpointId.ToString());
		return false;
	}

	FOutlierCheckpointData Data;
	Data.LevelName = FName(*GetWorld()->GetMapName());
	Data.CheckpointId = Checkpoint->GetCheckpointId();
	ApplyCheckpointToPair(TriggeringPS, Data);
	return true;
}

bool AOutlierGameMode::CommitCombatPhaseCheckpoint(
	FGameplayTag RoomTag, int32 NextPhaseIndex,
	bool bEncounterCleared, int32 GameplayGeneration)
{
	const URoomCombatSubsystem* CheckpointCombat = GetWorld()
		? GetWorld()->GetSubsystem<URoomCombatSubsystem>() : nullptr;
	if (bCheckpointCommitInProgress || (CheckpointCombat && CheckpointCombat->IsCheckpointCleanupInProgress()))
	{
		return false;
	}
	UWorld* World = GetWorld();
	UOutlierSaveSubSystem* Saves = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr;
	AOutlierPlayerState* ShooterPS = FindPairPlayerState(ActiveMatchPairId, EOutlierPlayerRole::Shooter);
	AOutlierPlayerState* PartnerPS = FindPairPlayerState(ActiveMatchPairId, EOutlierPlayerRole::Partner);
	AController* ShooterController = GetControllerFromPlayerState(ShooterPS);
	AController* PartnerController = GetControllerFromPlayerState(PartnerPS);
	AShooterCharacter* Shooter = ShooterPS ? ShooterPS->GetShooterCharacter() : nullptr;
	APartnerCharacter* Partner = PartnerPS ? PartnerPS->GetPartnerCharacter() : nullptr;
	const UOutlierArenaSubsystem* Arena = World ? World->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	const TCHAR* FailureReason = GetCombatPhaseCompletionBlockReason();
	if (!FailureReason)
	{
		if (!HasAuthority() || !RoomTag.IsValid() || !Saves || !Arena || ActiveMatchPairId == INDEX_NONE)
		{
			FailureReason = TEXT("Invalid checkpoint context");
		}
		else if (!Saves->HasValidStableIds())
		{
			FailureReason = TEXT("Invalid stable IDs");
		}
		else if (GameplayGeneration != static_cast<int32>(Arena->GetGameplayGeneration()))
		{
			FailureReason = TEXT("Gameplay generation mismatch");
		}
		else if (!IsValid(Shooter) || Shooter->IsDead() || !ShooterController || ShooterController->GetPawn() != Shooter)
		{
			FailureReason = TEXT("Shooter is not ready");
		}
		else if (!IsValid(Partner) || !PartnerController || PartnerController->GetPawn() != Partner)
		{
			FailureReason = TEXT("Partner is not ready");
		}
		else if (bEncounterCleared && !Saves->HasWorldProgress(
			EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName()))
		{
			FailureReason = TEXT("Encounter completion is missing");
		}
	}
	if (FailureReason)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Checkpoint] Phase save preflight failed Room=%s NextPhase=%d Generation=%d Reason=%s"),
			*RoomTag.ToString(), NextPhaseIndex, GameplayGeneration, FailureReason);
		return false;
	}

	// 운행 중 차수만 진행하고 입장 전 확정 저장은 유지한다. 최종 완료 저장은 이 제한을 거치지 않는다.
	const URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	if (!bEncounterCleared && Combat && Combat->IsCombatPhaseCheckpointDeferred(RoomTag, GameplayGeneration))
	{
		OUTLIER_LOG(Core, LogTemp, Verbose, TEXT("[Checkpoint] Elevator phase save deferred Room=%s NextPhase=%d"),
			*RoomTag.ToString(), NextPhaseIndex);
		return true;
	}

	// 직접 실행하는 PIE 페어는 저장 소유권을 만들지 않는다. 위의 서버/페어/완료 검증은
	// 그대로 거친 뒤 디스크 저장만 생략하여, 전투 완료 후 출구 전환을 시험할 수 있게 한다.
	if (IsDirectPairTestWorld(World))
	{
		return true;
	}

	const FName SaveEventId(*FString::Printf(TEXT("Room.%s.%s.%d"),
		*RoomTag.ToString(), bEncounterCleared ? TEXT("Cleared") : TEXT("Phase"),
		NextPhaseIndex));
	FOutlierCheckpointSnapshot ExistingSnapshot;
	// RoomCleared 직후 전환 호출자가 저장을 재확인할 수 있다. 이미 확정된 같은
	// 완료 스냅샷은 성공으로 처리하고, 출구 이동 뒤 위치로 덮어쓰지 않는다.
	if (bEncounterCleared && Saves->GetRestoreSnapshot(ExistingSnapshot)
		&& ExistingSnapshot.CheckpointId == SaveEventId
		&& ExistingSnapshot.SaveReason == EOutlierCheckpointSaveReason::EncounterCleared
		&& ExistingSnapshot.RoomTag == RoomTag)
	{
		return true;
	}
	FOutlierCheckpointSnapshot Snapshot;
	if (!BuildPairCheckpointSnapshot(ShooterPS, PartnerPS, SaveEventId, false,
		Shooter->GetActorTransform(), Partner->GetActorTransform(), Snapshot))
	{
		return false;
	}
	Snapshot.SaveReason = bEncounterCleared
		? EOutlierCheckpointSaveReason::EncounterCleared
		: EOutlierCheckpointSaveReason::PhaseTransition;
	Snapshot.RoomTag = RoomTag;
	Snapshot.NextPhaseIndex = bEncounterCleared ? INDEX_NONE : NextPhaseIndex;
	if (!Saves->CommitDurableCheckpointSnapshot(Snapshot))
	{
		UE_LOG(LogTemp, Warning, TEXT("[Checkpoint] Phase save failed; previous save retained Room=%s NextPhase=%d"),
			*RoomTag.ToString(), NextPhaseIndex);
		return false;
	}
	return true;
}

const TCHAR* AOutlierGameMode::GetCombatPhaseCompletionBlockReason() const
{
	// 사망 등록은 월드 정지보다 먼저 시작하고, 리로드 상태는 양쪽 배치 해제 응답까지 유지한다.
	if (GameOverActivePairs.Contains(ActiveMatchPairId))
	{
		return TEXT("Pair game over");
	}
	if (bPendingInitialSaveRestore || bArenaReloadInProgress)
	{
		return TEXT("Arena recovery in progress");
	}
	return nullptr;
}

bool AOutlierGameMode::IsPairGameplayReady() const
{
	const UOutlierArenaSubsystem* Arena = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	const bool bGameplayReady = Arena && (Arena->UsesListenStageBootstrap()
		? Arena->IsArenaStartContentReady() : Arena->IsGameplayLevelsReady());
	if (!HasAuthority() || !bGameplayReady
		|| ActiveMatchPairId == INDEX_NONE || bPendingInitialSaveRestore || bArenaReloadInProgress
		|| bPendingInitialIntro
		|| bListenGuestDisconnected || bListenHostReturnRequested || bArenaWorkerMatchCompleting
		|| !PendingPossessions.IsEmpty() || !PendingLocalPossessions.IsEmpty()
		|| !ReadyGameplayPossessPlayers.IsEmpty() || !ArenaWorkerDisconnectedPlayerIds.IsEmpty()
		|| !ArenaWorkerReconnectPawns.IsEmpty()
		|| (IsArenaWorkerProcess() && !bArenaWorkerGameplayStarted))
	{
		return false;
	}
	const AController* ShooterController = GetControllerFromPlayerState(
		FindPairPlayerState(ActiveMatchPairId, EOutlierPlayerRole::Shooter));
	const AController* PartnerController = GetControllerFromPlayerState(
		FindPairPlayerState(ActiveMatchPairId, EOutlierPlayerRole::Partner));
	// 사망 Pawn은 리스폰 전까지 Possess 상태로 남으므로 살아 있는지도 확인한다.
	const AShooterCharacter* ShooterPawn = ShooterController
		? Cast<AShooterCharacter>(ShooterController->GetPawn()) : nullptr;
	return ShooterController && PartnerController && ShooterController != PartnerController
		&& IsValid(ShooterController->GetPawn()) && IsValid(PartnerController->GetPawn())
		&& !(ShooterPawn && ShooterPawn->IsDead());
}

void AOutlierGameMode::BroadcastPairGameplayReadyIfReady()
{
	if (bPendingInitialIntro)
	{
		TryStartInitialIntro();
		return;
	}
	if (IsPairGameplayReady())
	{
		const UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
		OnPairGameplayReady.Broadcast(Arena->GetGameplayGeneration());
		TryPreparePresetUpgradeUI();
	}
}

bool AOutlierGameMode::IsRestoringClearedEncounter(FGameplayTag RoomTag) const
{
	const UOutlierSaveSubSystem* Saves = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr;
	FOutlierCheckpointSnapshot Snapshot;
	// 누적 CompletedEncounter만 보면 이후 체크포인트에서도 옛 출구로 되돌아간다.
	// 현재 복원 스냅샷 자체가 이 Room의 완료 저장일 때만 출구 재배치를 허용한다.
	return HasAuthority() && RoomTag.IsValid() && Saves && Saves->GetRestoreSnapshot(Snapshot)
		&& Snapshot.SaveReason == EOutlierCheckpointSaveReason::EncounterCleared
		&& Snapshot.RoomTag == RoomTag
		&& Snapshot.WorldProgress.CompletedEncounterIds.Contains(RoomTag.GetTagName());
}

void AOutlierGameMode::RefreshPairLinks(AOutlierPlayerState* TriggeringPlayerState)
{
	if (!TriggeringPlayerState)
	{
		return;
	}

	AOutlierPlayerState* ShooterPlayerState = TriggeringPlayerState->IsShooterPlayer()
		? TriggeringPlayerState
		: FindPairPlayerState(TriggeringPlayerState->GetPairId(), EOutlierPlayerRole::Shooter);

	AOutlierPlayerState* PartnerPlayerState = TriggeringPlayerState->IsPartnerPlayer()
		? TriggeringPlayerState
		: FindPairPlayerState(TriggeringPlayerState->GetPairId(), EOutlierPlayerRole::Partner);

	AShooterCharacter* Shooter = ShooterPlayerState
		? ShooterPlayerState->GetShooterCharacter()
		: nullptr;

	APartnerCharacter* Partner = PartnerPlayerState
		? PartnerPlayerState->GetPartnerCharacter()
		: nullptr;

	if (!Shooter && PartnerPlayerState)
	{
		Shooter = PartnerPlayerState->GetShooterCharacter();
	}

	if (!Partner && ShooterPlayerState)
	{
		Partner = ShooterPlayerState->GetPartnerCharacter();
	}

	RegisterSpawnedPair(ShooterPlayerState, PartnerPlayerState, Shooter, Partner);
}

void AOutlierGameMode::ApplyCheckpointToPair(AOutlierPlayerState* TriggeringPlayerState, const FOutlierCheckpointData& Data)
{
	if (!TriggeringPlayerState)
	{
		return;
	}

	const int32 PairId = TriggeringPlayerState->GetPairId();

	if (PairId == INDEX_NONE || !GameState)
	{
		TriggeringPlayerState->SetCheckpointData(Data);

		if (AController* Controller = GetControllerFromPlayerState(TriggeringPlayerState))
		{
			if (UOutlierSaveSubSystem* SaveSubsystem =
				GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>())
			{
				SaveSubsystem->SavePlayerCheckpoint(GetPlayerSaveId(Controller), Data);
			}
		}

		return;
	}

	for (APlayerState* RawPlayerState : GameState->PlayerArray)
	{
		AOutlierPlayerState* PairPlayerState = Cast<AOutlierPlayerState>(RawPlayerState);
		if (!PairPlayerState || PairPlayerState->GetPairId() != PairId)
		{
			continue;
		}

		PairPlayerState->SetCheckpointData(Data);

		if (AController* Controller = GetControllerFromPlayerState(PairPlayerState))
		{
			if (UOutlierSaveSubSystem* SaveSubsystem =
				GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>())
			{
				SaveSubsystem->SavePlayerCheckpoint(GetPlayerSaveId(Controller), Data);
			}
		}
	}
}

void AOutlierGameMode::HandlePlayerDeath(AShooterCharacter* Character)
{
	if (!Character)
	{
		return;
	}

	AController* Controller = Character->GetController();
	if (AOutlierPlayerState* PS = Controller
		? Controller->GetPlayerState<AOutlierPlayerState>()
		: nullptr)
	{
		if (!PS->GetShooterCharacter())
		{
			PS->SetShooterCharacter(Character);
		}

		PS->SetSuitDisabledByPartnerBoundary(false);

		// 사망 연출 동안 Partner가 비행/부스트를 이어가지 않도록 진행 중인 행동을 정리한다.
		APartnerCharacter* Partner = PS->GetPartnerCharacter();
		if (!Partner)
		{
			if (const AOutlierPlayerState* PartnerPS = FindPairPlayerState(PS->GetPairId(), EOutlierPlayerRole::Partner))
			{
				Partner = PartnerPS->GetPartnerCharacter();
			}
		}
		if (IsValid(Partner))
		{
			Partner->StopActionsForPairDeath();
		}
	}

	// 사망 Pawn을 Controller에서 분리하지 않는다. 분리하면 시점이 Controller로 넘어가 3인칭 메시가
	// 드러나고 사망 PP가 그 위에 재생된다. 입력·이동·전투·AI 타겟은 IsDead()로 막히고,
	// 정리는 HandleDeadTagChanged가 처리한다. 리스폰 시 기존 Pawn 파괴/새 Possess로 교체된다.

#if !UE_BUILD_SHIPPING
	// The benchmark owns the next gameplay generation for its connectionless fixture.
	if (ArenaCapacityBots::ManagesProxyDeath(*Character)) return;
#endif

	// 프로세스 종류로 미리 자르지 않는다. ArenaWorker는 이제 실제 두 플레이어가 플레이하는
	// 프로세스라, IsArenaWorkerProcess()로 끊으면 dedi에서만 PreSetLoadWidget이 안 뜨고
	// 즉시 리스폰으로 폴백한다. 사람이 없는 경우(봇 전용)는 BeginPresetRespawnSelection이
	// "알릴 컨트롤러가 하나도 없으면 RespawnPairAtCheckpoint"로 이미 처리한다.
	BeginPresetRespawnSelection(Controller);
}

void AOutlierGameMode::BeginPresetRespawnSelection(AController* Controller)
{
	if (!Controller)
	{
		return;
	}

	AOutlierPlayerState* TriggeringPS = Controller->GetPlayerState<AOutlierPlayerState>();
	if (!TriggeringPS)
	{
		FailGameOverTransition();
		return;
	}

	const int32 PairId = TriggeringPS->GetPairId();
	if (GameOverActivePairs.Contains(PairId))
	{
		return;
	}
	GameOverActivePairs.Add(PairId);
	if (CheckpointRestartVote.GetState() == EOutlierCheckpointRestartVoteState::VotePending)
	{
		FinishCheckpointRestartVote(EOutlierCheckpointRestartVoteState::Rejected);
	}
	InvalidateDeveloperConvenienceSession();
	// 설정 UI의 정지를 끝내고 사망 연출을 진행한다. 이후 양쪽 GameOver 준비가 정지를 인계받는다.
	ClearSettingsWorldPause();
	AOutlierPlayerState* ShooterPS = TriggeringPS->IsShooterPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Shooter);
	AOutlierPlayerState* PartnerPS = TriggeringPS->IsPartnerPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Partner);

	TArray<APlayerController*> Controllers;
	if (AFirstPersonPlayerController* ShooterFPC = Cast<AFirstPersonPlayerController>(GetControllerFromPlayerState(ShooterPS)))
	{
		Controllers.Add(ShooterFPC);
	}
	AFirstPersonPlayerController* PartnerFPC = Cast<AFirstPersonPlayerController>(GetControllerFromPlayerState(PartnerPS));
	if (PartnerFPC)
	{
		Controllers.AddUnique(PartnerFPC);
	}

	if (Controllers.IsEmpty())
	{
		if (!StartGameOverCheckpointFallback(Controller)) FailGameOverTransition();
		return;
	}

	// Listen 로컬 UI는 즉시 응답할 수 있으므로 전체 대상을 먼저 등록한다.
	if (GameOverWorldPause.Begin(Controllers))
	{
		const FGuid RoundId = GameOverWorldPause.GetRoundId();
		StartGameOverStreamingMonitor();
		for (APlayerController* Target : Controllers)
		{
			// Listen 로컬 UI 실패는 이 호출 안에서 즉시 리스폰할 수 있다. 종료된 흐름을 더 보내지 않는다.
			if (!GameOverWorldPause.IsActive() || GameOverWorldPause.GetRoundId() != RoundId)
			{
				break;
			}
			CastChecked<AFirstPersonPlayerController>(Target)->Client_ShowPresetSelect(
				RoundId, GameOverStreamingScopeId, GetNetMode() == NM_ListenServer);
		}
		if (APartnerPlayerController* PartnerController = Cast<APartnerPlayerController>(PartnerFPC);
			PartnerController && GameOverWorldPause.GetRoundId() == RoundId && !GameOverWorldPause.IsTransitioning())
		{
			// 서버와 원격 PC가 빙의 중이던 시점의 소스를 먼저 잡는다. 이후 공격 및 지연 빙의를 함께 정리한다.
			PartnerController->RestorePartnerForWorldTransition();
		}
	}
}

void AOutlierGameMode::StartGameOverStreamingMonitor()
{
	if (GameOverWorldPause.GetControllers().Num() != 2)
	{
		GameOverWorldPause.CancelStreamingWait();
		return;
	}
	const FGuid RoundId = GameOverWorldPause.GetRoundId();
	GameOverStreamingScopeId = FGuid::NewGuid();
	GameOverServerStreaming = {};
	GameOverStreamingConnections.Reset();
	GameOverStreamingDiagnostics.Reset();
	// 사망과 볼륨 진입이 같은 프레임이면 현재 게임플레이 위치의 비동기 요청까지 반영한 뒤 보존한다.
	GetWorld()->ProcessLevelStreamingVolumes();
	for (const TWeakObjectPtr<APlayerController>& Target : GameOverWorldPause.GetControllers())
	{
		if (AFirstPersonPlayerController* Controller = Cast<AFirstPersonPlayerController>(Target.Get()))
		{
			GameOverStreamingConnections.Add(Target, Controller->Player);
			Controller->FreezeGameOverStreamingSources(RoundId);
		}
	}
	GameOverStreamingWait = FGameOverStreamingWait(FPlatformTime::Seconds());
	bGameOverStreamingWarningLogged = false;
	ObserveGameOverServerStreaming();
	GameOverStreamingTicker = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &AOutlierGameMode::TickGameOverStreaming));
}

void AOutlierGameMode::StopGameOverStreamingMonitor(bool bKeepSources)
{
	if (GameOverStreamingTicker.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(GameOverStreamingTicker);
		GameOverStreamingTicker.Reset();
	}
	GameOverStreamingConnections.Reset();
	GameOverStreamingDiagnostics.Reset();
	GameOverStreamingScopeId.Invalidate();
	const FGuid RoundId = GameOverWorldPause.GetRoundId();
	if (!RoundId.IsValid())
	{
		return;
	}
	for (const TWeakObjectPtr<APlayerController>& Target : GameOverWorldPause.GetControllers())
	{
		if (AFirstPersonPlayerController* Controller = Cast<AFirstPersonPlayerController>(Target.Get()))
		{
			// 정지 확정 후에도 소스는 유지한다. 전환·실패·연결 종료 때 정지와 함께 정리한다.
			Controller->ClientStopGameOverStreaming(RoundId, bKeepSources);
			if (!bKeepSources)
			{
				Controller->ReleaseGameOverStreamingSources(RoundId);
			}
		}
	}
}

bool AOutlierGameMode::IsCurrentGameOverParticipant(const AFirstPersonPlayerController* Controller) const
{
	if (!IsValid(Controller) || Controller->GetWorld() != GetWorld())
	{
		return false;
	}
	const TWeakObjectPtr<UPlayer>* Connection = GameOverStreamingConnections.Find(Controller);
	AOutlierPlayerState* State = Controller->GetPlayerState<AOutlierPlayerState>();
	return Connection && Connection->IsValid() && Connection->Get() == Controller->Player
		&& State && GameOverActivePairs.Contains(State->GetPairId())
		&& GetControllerFromPlayerState(State) == Controller;
}

FGameOverStreamingStatus AOutlierGameMode::ObserveGameOverServerStreaming()
{
	FGameOverStreamingStatus Status;
	const UOutlierArenaSubsystem* Arena = GetWorld() ? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!Arena)
	{
		Status.PendingContent.Add(TEXT("Arena subsystem"));
	}
	else
	{
		TArray<FWorldPartitionStreamingSource> Sources;
		for (const TWeakObjectPtr<APlayerController>& Target : GameOverWorldPause.GetControllers())
		{
			if (Target.IsValid())
			{
				Target->GetStreamingSources(Sources);
			}
		}
		Status = Arena->GetGameOverStreamingStatus(Sources);
	}
	const uint32 Generation = Arena ? Arena->GetGameplayGeneration() : 0;
	const bool bReplaceScope = GameOverStreamingTicker.IsValid() && !GameOverServerStreaming.HasSameScope(Generation, Status);
	const bool bReady = GameOverServerStreaming.Observe(Generation, Status, GFrameCounter);
	GameOverWorldPause.SetServerStreamingReady(Generation, bReady);
	if (bReplaceScope)
	{
		// 서버 쪽 필수 대상이 바뀌면 이미 전송 중인 ACK도 이전 범위에만 속한다.
		GameOverWorldPause.InvalidatePlayerStreaming();
		GameOverStreamingDiagnostics.Reset();
		GameOverStreamingScopeId = FGuid::NewGuid();
		for (const TWeakObjectPtr<APlayerController>& Target : GameOverWorldPause.GetControllers())
		{
			if (AFirstPersonPlayerController* Controller = Cast<AFirstPersonPlayerController>(Target.Get()))
			{
				Controller->ClientRefreshGameOverStreaming(GameOverWorldPause.GetRoundId(), GameOverStreamingScopeId);
			}
		}
	}
	return Status;
}

bool AOutlierGameMode::TickGameOverStreaming(float DeltaTime)
{
	if (!GameOverWorldPause.CanMonitorStreaming())
	{
		StopGameOverStreamingMonitor();
		return false;
	}
	const FGameOverStreamingStatus Status = ObserveGameOverServerStreaming();
	// 준비된 채 UI를 기다린 시간은 제외한다. 준비가 철회되면 남은 스트리밍 대기 시간을 사용한다.
	GameOverStreamingWait.Observe(FPlatformTime::Seconds(), GameOverWorldPause.IsStreamingReady());
	const bool bStopWaiting = Status.bFailed || GameOverStreamingWait.HasExpired();
	if (bStopWaiting || (!bGameOverStreamingWarningLogged && GameOverStreamingWait.ShouldWarn()))
	{
		bGameOverStreamingWarningLogged = true;
		const UOutlierArenaSubsystem* Arena = GetWorld() ? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
		UE_LOG(LogTemp, Warning,
			TEXT("[GameOver] Streaming %s Round=%s Gen=%u Wait=%.1fs ServerReady=%d AllUIReady=%d Pending=%s"),
			bStopWaiting ? TEXT("abandoned") : TEXT("delayed"), *GameOverWorldPause.GetRoundId().ToString(),
			Arena ? Arena->GetGameplayGeneration() : 0, GameOverStreamingWait.GetWaitSeconds(),
			GameOverServerStreaming.IsReady(), GameOverWorldPause.AreAllUIsReady(),
			*FString::Join(Status.PendingContent, TEXT(", ")));
		for (const TWeakObjectPtr<APlayerController>& Target : GameOverWorldPause.GetControllers())
		{
			const FString* Diagnostic = GameOverStreamingDiagnostics.Find(Target);
			UE_LOG(LogTemp, Warning, TEXT("[GameOver] Streaming peer Controller=%s UIReady=%d Status=%s"),
				*GetNameSafe(Target.Get()), GameOverWorldPause.IsUIReady(Target.Get()),
				Diagnostic ? **Diagnostic : TEXT("no report"));
		}
	}
	if (bStopWaiting)
	{
		GameOverWorldPause.CancelStreamingWait();
		StopGameOverStreamingMonitor();
		return false;
	}
	EvaluateGameOverPause();
	return GameOverStreamingTicker.IsValid();
}

void AOutlierGameMode::EvaluateGameOverPause()
{
	if (!GameOverStreamingTicker.IsValid() || !GameOverWorldPause.CanMonitorStreaming())
	{
		return;
	}
	GameOverStreamingWait.Observe(FPlatformTime::Seconds(), GameOverWorldPause.IsStreamingReady());
	if (GameOverStreamingWait.HasExpired() || !GameOverWorldPause.AreAllUIsReady() || !GameOverWorldPause.IsStreamingReady())
	{
		return;
	}
	for (const TWeakObjectPtr<APlayerController>& Target : GameOverWorldPause.GetControllers())
	{
		if (!IsCurrentGameOverParticipant(Cast<AFirstPersonPlayerController>(Target.Get())))
		{
			GameOverWorldPause.CancelStreamingWait();
			StopGameOverStreamingMonitor();
			return;
		}
	}

	// 마지막 UI 또는 원격 ACK가 도착한 프레임에서 서버의 준비가 바뀌었는지 다시 확인한다.
	const FGameOverStreamingStatus Status = ObserveGameOverServerStreaming();
	GameOverStreamingWait.Observe(FPlatformTime::Seconds(), GameOverWorldPause.IsStreamingReady());
	if (Status.bFailed)
	{
		return;
	}
	if (GameOverWorldPause.TryPause(GetWorld()))
	{
		OUTLIER_LOG(Core, LogTemp, Display, TEXT("[GameOver] Streaming and UI ready; world paused Round=%s"),
			*GameOverWorldPause.GetRoundId().ToString());
		StopGameOverStreamingMonitor(true);
	}
}

void AOutlierGameMode::OnClientGameOverStreaming(AFirstPersonPlayerController* Controller, const FGuid& RoundId,
	const FGuid& ScopeId, uint32 Generation, bool bReady, bool bFailed, const FString& PendingContent)
{
	const UOutlierArenaSubsystem* Arena = GetWorld() ? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!HasAuthority() || !Arena || ScopeId != GameOverStreamingScopeId || Generation != Arena->GetGameplayGeneration()
		|| !IsCurrentGameOverParticipant(Controller)
		|| !GameOverWorldPause.SetPlayerStreamingReady(Controller, RoundId, Generation, bReady && !bFailed))
	{
		return;
	}
	GameOverStreamingDiagnostics.Add(Controller, bReady ? TEXT("ready") : PendingContent.Left(1024));
	if (bFailed)
	{
		UE_LOG(LogTemp, Warning, TEXT("[GameOver] Client streaming failed Round=%s Gen=%u Controller=%s Pending=%s"),
			*RoundId.ToString(), Generation, *GetNameSafe(Controller), *PendingContent.Left(1024));
		GameOverWorldPause.CancelStreamingWait();
		StopGameOverStreamingMonitor();
		return;
	}
	EvaluateGameOverPause();
}

void AOutlierGameMode::OnClientGameOverReady(
	AFirstPersonPlayerController* Controller, const FGuid& RoundId)
{
	if (!HasAuthority())
	{
		return;
	}
	if (GameOverWorldPause.NotifyReady(Controller, RoundId, GetWorld()))
	{
		EvaluateGameOverPause();
	}
	if (GameOverWorldPause.GetRoundId() == RoundId && GameOverWorldPause.HasReadyUI()
		&& GameOverWorldPause.HasUnavailableUI())
	{
		FailGameOverTransition();
	}
}

void AOutlierGameMode::OnClientGameOverUnavailable(
	AFirstPersonPlayerController* Controller, const FGuid& RoundId)
{
	if (!HasAuthority() || !GameOverWorldPause.NotifyUnavailable(Controller, RoundId))
	{
		return;
	}
	StopGameOverStreamingMonitor();
	UE_LOG(LogTemp, Warning, TEXT("[GameOver] UI unavailable Controller=%s"),
		*GetNameSafe(Controller));
	// 한쪽의 UI 실패 통보만으로 상대 동의를 우회하지 않는다. 양쪽 모두 UI가 없을 때만 폴백한다.
	if (GameOverWorldPause.AreAllUIsUnavailable())
	{
		if (!StartGameOverCheckpointFallback(Controller))
		{
			FailGameOverTransition();
		}
	}
	else if (GameOverWorldPause.HasReadyUI())
	{
		FailGameOverTransition();
	}
}

bool AOutlierGameMode::StartGameOverCheckpointFallback(AController* Controller)
{
	// UI가 없어도 정상 Continue의 스냅샷 사전 검증과 세대 전환을 그대로 사용한다.
	// 저장/소유권이 잘못된 경우 Pawn만 부활시키거나 새 게임으로 대체하지 않는다.
	bCheckpointRestartInProgress = true;
	LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Restarting;
	if (StartCheckpointRestart(Cast<AFirstPersonPlayerController>(Controller), [this]()
		{ return !GameOverWorldPause.IsActive() || BeginGameOverTransition(); }))
	{
		return true;
	}
	bCheckpointRestartInProgress = false;
	LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Rejected;
	return false;
}

void AOutlierGameMode::OnClientGameOverPendingUnavailable(
	AFirstPersonPlayerController* Controller, const FGuid& RoundId, const FGuid& ProposalId)
{
	if (!HasAuthority() || !Controller || !GameOverWorldPause.Contains(Controller)
		|| GameOverWorldPause.IsTransitioning() || GameOverWorldPause.GetRoundId() != RoundId)
	{
		return;
	}
	const AOutlierPlayerState* PlayerState = Controller->GetPlayerState<AOutlierPlayerState>();
	FGameOverPendingServerState* State = PlayerState
		? GameOverPendingByPair.Find(PlayerState->GetPairId()) : nullptr;
	if (!State || !State->Request.MatchesProposal(RoundId, ProposalId)
		|| (State->Requester.Get() != Controller && State->Responder.Get() != Controller))
	{
		return;
	}
	// 표시 실패는 현재 제안만 거절한다. 사망 흐름과 정지는 유지해 양쪽이 다시 선택할 수 있다.
	const FGameOverPendingServerState FailedState = *State;
	GameOverPendingByPair.Remove(PlayerState->GetPairId());
	UE_LOG(LogTemp, Warning, TEXT("[GameOver] Pending UI unavailable; proposal cancelled Round=%s Proposal=%s"),
		*RoundId.ToString(), *ProposalId.ToString());
	FinishGameOverPending(FailedState, false);
}

bool AOutlierGameMode::RequestGameOverPendingChoice(
	AFirstPersonPlayerController* Requester,
	const FGameOverPendingRequest& Request)
{
	if (!HasAuthority() || !Requester || bArenaReloadInProgress
		|| bCheckpointRestartInProgress || bListenHostReturnRequested || bArenaWorkerMatchCompleting
		|| !GameOverWorldPause.CanSelect(Requester, Request.RoundId))
	{
		return false;
	}

	if (Request.Choice == EGameOverPendingChoice::PresetLevel)
	{
		if (Request.LevelIndex < 1 || Request.LevelIndex > 4)
		{
			return false;
		}
	}
	else if (Request.Choice != EGameOverPendingChoice::Continue
		&& Request.Choice != EGameOverPendingChoice::MainMenu
		&& !(Request.Choice == EGameOverPendingChoice::QuitGame && GetNetMode() == NM_ListenServer))
	{
		return false;
	}

	AOutlierPlayerState* RequesterPS = Requester->GetPlayerState<AOutlierPlayerState>();
	if (!RequesterPS || RequesterPS->GetPairId() == INDEX_NONE
		|| !GameOverActivePairs.Contains(RequesterPS->GetPairId())
		|| GameOverPendingByPair.Contains(RequesterPS->GetPairId()))
	{
		return false;
	}

	const EOutlierPlayerRole ResponderRole = RequesterPS->IsShooterPlayer()
		? EOutlierPlayerRole::Partner
		: RequesterPS->IsPartnerPlayer()
			? EOutlierPlayerRole::Shooter
			: EOutlierPlayerRole::None;
	AOutlierPlayerState* ResponderPS = ResponderRole != EOutlierPlayerRole::None
		? FindPairPlayerState(RequesterPS->GetPairId(), ResponderRole)
		: nullptr;
	AFirstPersonPlayerController* Responder = Cast<AFirstPersonPlayerController>(
		GetControllerFromPlayerState(ResponderPS));
	if (GetNetMode() == NM_ListenServer)
	{
		// 호스트와 게스트 모두 서버에서 즉시 실행한다. Pending 상태/위젯은 만들지 않는다.
		return ExecuteGameOverSelection(Requester, Responder, Request);
	}
	if (Responder
		&& (!Requester->HasGameOverPendingWidgetClass()
			|| !Responder->HasGameOverPendingWidgetClass()))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[GameOver] Pending request rejected: GameOverPendingWidgetClass is missing"));
		return false;
	}

	FGameOverPendingServerState State;
	State.Requester = Requester;
	State.Responder = Responder;
	State.Request = Request;
	State.Request.ProposalId = FGuid::NewGuid();

	if (!Responder)
	{
		// 단독 플레이나 봇 페어에는 응답할 클라이언트가 없다.
		FinishGameOverPending(State, true);
		return true;
	}

	GameOverPendingByPair.Add(RequesterPS->GetPairId(), State);
	Requester->ShowGameOverPendingFromServer(State.Request, true);
	// 로컬 RPC의 실패 통보는 즉시 돌아올 수 있다. 이미 취소한 제안은 상대에게 표시하지 않는다.
	if (const FGameOverPendingServerState* Current = GameOverPendingByPair.Find(RequesterPS->GetPairId());
		Current && Current->Request.MatchesProposal(State.Request.RoundId, State.Request.ProposalId))
	{
		Responder->ShowGameOverPendingFromServer(State.Request, false);
	}
	return true;
}

bool AOutlierGameMode::RespondGameOverPending(
	AFirstPersonPlayerController* Responder,
	const FGuid& RoundId, const FGuid& ProposalId, bool bApprove)
{
	if (!HasAuthority() || !Responder || !ProposalId.IsValid()
		|| !GameOverWorldPause.CanSelect(Responder, RoundId))
	{
		return false;
	}

	AOutlierPlayerState* ResponderPS = Responder->GetPlayerState<AOutlierPlayerState>();
	FGameOverPendingServerState* State = ResponderPS
		? GameOverPendingByPair.Find(ResponderPS->GetPairId())
		: nullptr;
	if (!State || State->Responder.Get() != Responder || !State->Requester.IsValid()
		|| !State->Request.MatchesProposal(RoundId, ProposalId))
	{
		OUTLIER_LOG(Core, LogTemp, Log,
			TEXT("[GameOverPending][Input] ServerRejectResponse Responder=%s Pair=%d Pending=%d"),
			*GetNameSafe(Responder), ResponderPS ? ResponderPS->GetPairId() : INDEX_NONE,
			State ? 1 : 0);
		return false;
	}
	OUTLIER_LOG(Core, LogTemp, Log,
		TEXT("[GameOverPending][Input] ServerResolve Responder=%s Pair=%d Approve=%d Choice=%d Level=%d"),
		*GetNameSafe(Responder), ResponderPS->GetPairId(), bApprove ? 1 : 0,
		static_cast<int32>(State->Request.Choice), State->Request.LevelIndex);

	const FGameOverPendingServerState FinishedState = *State;
	GameOverPendingByPair.Remove(ResponderPS->GetPairId());
	FinishGameOverPending(FinishedState, bApprove);
	return true;
}

void AOutlierGameMode::FinishGameOverPending(
	const FGameOverPendingServerState& State,
	bool bApprove)
{
	AFirstPersonPlayerController* Requester = State.Requester.Get();
	AFirstPersonPlayerController* Responder = State.Responder.Get();
	if (Requester)
	{
		Requester->CloseGameOverPendingFromServer();
	}
	if (Responder)
	{
		Responder->CloseGameOverPendingFromServer();
	}
	if (!bApprove || !Requester)
	{
		return;
	}
	ExecuteGameOverSelection(Requester, Responder, State.Request);
}

bool AOutlierGameMode::ExecuteGameOverSelection(
	AFirstPersonPlayerController* Requester,
	AFirstPersonPlayerController* OtherController,
	const FGameOverPendingRequest& Request)
{
	AOutlierPlayerState* RequesterPS = Requester
		? Requester->GetPlayerState<AOutlierPlayerState>() : nullptr;
	if (!HasAuthority() || !RequesterPS || bArenaReloadInProgress
		|| bCheckpointRestartInProgress || bListenHostReturnRequested || bArenaWorkerMatchCompleting
		|| !GameOverActivePairs.Contains(RequesterPS->GetPairId())
		|| !GameOverWorldPause.CanSelect(Requester, Request.RoundId))
	{
		return false;
	}
	FName PresetStageId = NAME_None;
	if (Request.Choice == EGameOverPendingChoice::PresetLevel)
	{
		const UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
		if (Request.LevelIndex < 1 || Request.LevelIndex > 4 || !ShooterClass || !PartnerClass
			|| !ArenaSubsystem || !ArenaSubsystem->IsGameplayLevelsReady())
		{
			return false;
		}
		const FName StageIds[] = {
			OutlierPresetStageIds::Level1,
			OutlierPresetStageIds::Level2,
			OutlierPresetStageIds::Level3,
			OutlierPresetStageIds::Level4
		};
		PresetStageId = StageIds[Request.LevelIndex - 1];
	}
	else if (Request.Choice == EGameOverPendingChoice::Continue)
	{
		if (!ShooterClass || !PartnerClass)
		{
			return false;
		}
	}
	else if (Request.Choice != EGameOverPendingChoice::MainMenu
		&& !(Request.Choice == EGameOverPendingChoice::QuitGame && GetNetMode() == NM_ListenServer))
	{
		return false;
	}
	// 이탈을 지원하지 않는 실행 환경은 UI나 재접속 상태를 변경하기 전에 거절한다.
	if ((Request.Choice == EGameOverPendingChoice::MainMenu
		|| Request.Choice == EGameOverPendingChoice::QuitGame)
		&& !IsArenaWorkerProcess() && GetNetMode() != NM_Standalone && GetNetMode() != NM_ListenServer)
	{
		return false;
	}
	const bool bCheckpointRestart = Request.Choice == EGameOverPendingChoice::Continue;
	if (bCheckpointRestart && CheckpointRestartVote.GetState() != EOutlierCheckpointRestartVoteState::Idle)
	{
		return false;
	}
	if (bCheckpointRestart)
	{
		// 이어하기도 기존 체크포인트 리로드를 사용한다. 저장 상태와 Door/전투 Actor를 함께 복원한다.
		// GameOver 선택은 이미 확정됐으므로 추가 투표 없이, 사전 검증 후에만 정지를 해제한다.
		bCheckpointRestartInProgress = true;
		LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Restarting;
		if (!StartCheckpointRestart(Requester, [this]() { return BeginGameOverTransition(); }))
		{
			bCheckpointRestartInProgress = false;
			LastCheckpointRestartVoteResult = EOutlierCheckpointRestartVoteState::Rejected;
			RestoreGameOverSelection();
			return false;
		}
		return true;
	}
	if (!BeginGameOverTransition())
	{
		return false;
	}

	switch (Request.Choice)
	{
	case EGameOverPendingChoice::PresetLevel:
		if (!RequestPresetRespawn(Requester, PresetStageId))
		{
			RestoreGameOverSelection();
			return false;
		}
		break;
	case EGameOverPendingChoice::MainMenu:
	case EGameOverPendingChoice::QuitGame:
		// 기존 자발적 이탈 경로가 로컬 재접속 상태를 정리하던 단계를 양쪽에 적용한다.
		for (AFirstPersonPlayerController* Controller : { Requester, OtherController })
		{
			if (!Controller)
			{
				continue;
			}
			if (Controller->IsLocalController())
			{
				Controller->ClientPrepareForArenaExit_Implementation();
			}
			else
			{
				Controller->ClientPrepareForArenaExit();
			}
		}
		if (!HandleExplicitPlayerLeave(Requester, Request.Choice == EGameOverPendingChoice::QuitGame))
		{
			RestoreGameOverSelection();
			return false;
		}
		break;
	default:
		break;
	}
	return true;
}

bool AOutlierGameMode::BeginGameOverTransition()
{
	if (!GameOverWorldPause.BeginTransition(GetWorld()))
	{
		return false;
	}
	StopGameOverStreamingMonitor();
	// 전환 중에는 상태를 소비하지 않는다. 복구에 필요한 대상은 보존하고 UI 입력만 닫는다.
	const TSet<TWeakObjectPtr<APlayerController>> Targets = GameOverWorldPause.GetControllers();
	for (const TWeakObjectPtr<APlayerController>& Target : Targets)
	{
		if (AFirstPersonPlayerController* Controller = Cast<AFirstPersonPlayerController>(Target.Get()))
		{
			Controller->BeginGameOverRespawnTransition();
			Controller->ClientPopInGameSettingLayer(Controller->PlayerState);
		}
	}
	return true;
}

void AOutlierGameMode::RestoreGameOverSelection()
{
	if (!GameOverWorldPause.IsTransitioning())
	{
		return;
	}
	if (!GameOverWorldPause.RestoreSelection())
	{
		FailGameOverTransition();
		return;
	}
	GameOverPendingByPair.Reset();
	StartGameOverStreamingMonitor();
	// Listen 로컬 복구 RPC는 즉시 준비 응답을 보낼 수 있으므로 식별자는 루프 밖에서 고정한다.
	const FGuid RoundId = GameOverWorldPause.GetRoundId();
	const TSet<TWeakObjectPtr<APlayerController>> Targets = GameOverWorldPause.GetControllers();
	for (const TWeakObjectPtr<APlayerController>& Target : Targets)
	{
		if (!GameOverWorldPause.IsActive() || GameOverWorldPause.GetRoundId() != RoundId
			|| GameOverWorldPause.IsTransitioning())
		{
			break;
		}
		if (AFirstPersonPlayerController* Controller = Cast<AFirstPersonPlayerController>(Target.Get()))
		{
			Controller->ClientRestoreGameOverSelection(RoundId, GameOverStreamingScopeId);
		}
	}
}

void AOutlierGameMode::FinishGameOverFlow()
{
	StopGameOverStreamingMonitor();
	GameOverWorldPause.Reset(GetWorld());
	GameOverActivePairs.Reset();
	GameOverPendingByPair.Reset();
}

void AOutlierGameMode::FailGameOverTransition()
{
	ClearPendingPresetUpgradeUI();
	if (bArenaRecoveryEnding) return;
	bArenaRecoveryEnding = true;
	// Pawn 제거 후 실패나 한쪽 UI 부재는 선택 화면만 복구해도 정상 합의를 할 수 없다. 세션을 종료한다.
	UE_LOG(LogTemp, Error, TEXT("[GameOver] Unrecoverable arena state; leaving arena"));
	ClearArenaGameplayReloadDelegates();
	ClearPendingArenaReloadPawns();
	PendingGameplayUnloadPlayers.Reset();
	ReadyGameplayUnloadPlayers.Reset();
	ReadyGameplayPossessPlayers.Reset();
	bArenaReloadInProgress = false;
	bServerArenaReloadReady = false;
	bResumeRoomPhasesAfterReload = false;
	ArenaReconnectDeadline = 0.0;
	ClearListenReconnectPawn();
	FinishCheckpointRestart();
	FinishGameOverFlow();
	ClearSettingsWorldPause();
	if (IsArenaWorkerProcess())
	{
		BeginArenaWorkerReleaseShutdown();
	}
	else
	{
		bListenHostReturnRequested = true;
		if (UOutlierGameInstance* GI = GetGameInstance<UOutlierGameInstance>())
		{
			GI->SetArenaRecoveryFailureReason(TEXT("매치 복구에 실패하여 타이틀로 돌아갑니다."));
		}
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			if (AFirstPersonPlayerController* PC = Cast<AFirstPersonPlayerController>(It->Get()))
			{
				if (PC->IsLocalController()) PC->ClientPrepareForArenaExit();
				else PC->ClientArenaRecoveryFailed(false, TEXT("매치 복구에 실패하여 타이틀로 돌아갑니다."));
			}
		}
		ReturnToMainMenuHost();
	}
}

void AOutlierGameMode::CancelGameOverPendingForDisconnect(AController* Exiting)
{
	if (Exiting == DeveloperConvenienceShooter.Get() || Exiting == DeveloperConveniencePartner.Get())
	{
		InvalidateDeveloperConvenienceSession();
	}
	if (GameOverWorldPause.Contains(Exiting))
	{
		StopGameOverStreamingMonitor();
		// 연결 종료는 복구 UI로 돌아가지 않는다. 남은 위젯의 이전 제안도 함께 닫는다.
		for (const TWeakObjectPtr<APlayerController>& Target : GameOverWorldPause.GetControllers())
		{
			if (AFirstPersonPlayerController* Other = Cast<AFirstPersonPlayerController>(Target.Get());
				Other && Other != Exiting)
			{
				Other->CloseGameOverPendingFromServer();
			}
		}
		GameOverPendingByPair.Reset();
		GameOverWorldPause.RemoveDisconnectedController(Exiting, GetWorld());
		if (!GameOverWorldPause.IsActive())
		{
			GameOverActivePairs.Reset();
		}
	}
	if (SettingsPauseController.Get() == Exiting || SettingsOtherController.Get() == Exiting)
	{
		ClearSettingsWorldPause();
	}
}

int32 AOutlierGameMode::ResolvePresetNodeCount(FName StageId) const
{
	// 테이블은 GameMode BP가 아니라 프로젝트 설정에서 읽는다. GameMode 파생 BP가 3개라
	// (BP_OutlierGM / BP_LobbyGM / BP_BTestGM) 실행 형태마다 다른 BP가 떠서, 한 곳만 꽂아두면
	// 다른 쪽에서는 조용히 0이 됐다. 특히 Listen은 Title 맵을 열고 아레나를 스트리밍으로 얹으므로
	// GameMode가 BP_LobbyGM이고, 아레나 맵의 World Settings에 꽂은 값은 쓰이지 않는다.
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	if (!Settings || Settings->PresetNodeProvideTable.IsNull())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[PresetNode] PresetNodeProvideTable is not set (Project Settings > Outlier Arena) — Stage=%s NodeCount=0"),
			*StageId.ToString());
		return 0;
	}

	const UDataTable* NodeProvideTable = Settings->PresetNodeProvideTable.LoadSynchronous();
	if (!NodeProvideTable)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[PresetNode] Failed to load %s — Stage=%s NodeCount=0"),
			*Settings->PresetNodeProvideTable.ToSoftObjectPath().ToString(), *StageId.ToString());
		return 0;
	}

	static const FString ContextString(TEXT("ResolvePresetNodeCount"));
	if (const FPresetNodeProvideRow* Row = NodeProvideTable->FindRow<FPresetNodeProvideRow>(StageId, ContextString))
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[PresetNode] Stage=%s Count=%d"),
			*StageId.ToString(), Row->Count);
		return Row->Count;
	}

	// DT_PresetNode의 행은 Level1~Level4다(PresetNodeProvideRow.h 주석). Start처럼 행이 없는
	// StageId로 들어오면 여기로 떨어져 NodeCount가 0이 된다 — 의도한 것인지 확인할 것.
	UE_LOG(LogTemp, Warning,
		TEXT("[PresetNode] Row not found in %s for Stage=%s — NodeCount=0"),
		*GetNameSafe(NodeProvideTable), *StageId.ToString());
	return 0;
}

void AOutlierGameMode::FlushUpgradeNodesForPair(AOutlierPlayerState* TriggeringPlayerState, int32 NewNodeCount)
{
	if (!TriggeringPlayerState)
	{
		return;
	}

	const int32 PairId = TriggeringPlayerState->GetPairId();

	if (PairId == INDEX_NONE || !GameState)
	{
		TriggeringPlayerState->FlushActivatedUpgradeNodes(NewNodeCount);
		return;
	}

	for (APlayerState* RawPlayerState : GameState->PlayerArray)
	{
		AOutlierPlayerState* PairPlayerState = Cast<AOutlierPlayerState>(RawPlayerState);
		if (!PairPlayerState || PairPlayerState->GetPairId() != PairId)
		{
			continue;
		}

		PairPlayerState->FlushActivatedUpgradeNodes(NewNodeCount);
	}
}

bool AOutlierGameMode::ResolvePresetStageSpawn(
	FName StageId,
	FTransform& OutShooterSpawn,
	FTransform& OutPartnerSpawn) const
{
	if (StageId == NAME_None)
	{
		return false;
	}

	UWorld* World = GetWorld();
	UOutlierArenaSubsystem* ArenaSubsystem = World ? World->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ArenaSubsystem)
	{
		return false;
	}

	TArray<AActor*> PresetStarts;
	UGameplayStatics::GetAllActorsOfClass(World, APresetPlayerStart::StaticClass(), PresetStarts);

	bool bFoundMatchingId = false;

	for (AActor* Actor : PresetStarts)
	{
		const APresetPlayerStart* PresetStart = Cast<APresetPlayerStart>(Actor);
		if (!PresetStart || PresetStart->GetPresetId() != StageId)
		{
			continue;
		}

		bFoundMatchingId = true;

		if (!ArenaSubsystem->IsActorOwnedByArena(PresetStart))
		{
			// Title 등 다른 맵에 배치된 시작점을 Arena 위치로 사용하지 않는다.
			UE_LOG(LogTemp, Warning,
				TEXT("[PresetRespawn] APresetPlayerStart '%s' (PresetId=%s) is not owned by the Arena"),
				*GetNameSafe(PresetStart), *StageId.ToString());
			continue;
		}

		OutShooterSpawn = PresetStart->GetActorTransform();
		OutPartnerSpawn = OutShooterSpawn;
		OutPartnerSpawn.AddToTranslation(OutShooterSpawn.GetRotation().GetRightVector() * 150.0f);

		return true;
	}

	if (!bFoundMatchingId)
	{
		UE_LOG(LogTemp, Warning, TEXT("[PresetRespawn] No APresetPlayerStart with PresetId=%s exists in the world"), *StageId.ToString());
	}

	return false;
}

bool AOutlierGameMode::RequestPresetRespawn(AController* Requester, FName StageId, TFunction<bool()> BeforeReload)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}

	AOutlierPlayerState* TriggeringPS = Requester->GetPlayerState<AOutlierPlayerState>();
	if (!TriggeringPS)
	{
		return false;
	}

	if (UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
		Arena && Arena->UsesListenStageBootstrap() && !Arena->IsGameplayLevelsReady())
	{
		if (StageId == OutlierPresetStageIds::Level3)
		{
			Arena->PrioritizeListenStage(3);
		}
		else if (StageId == OutlierPresetStageIds::Level4)
		{
			Arena->PrioritizeListenStage(4);
		}
		// 아직 등록되지 않은 목적지에서 기본 스폰으로 떨어지지 않도록 리로드 사전 검증을 기다린다.
		return false;
	}

	const int32 PairId = TriggeringPS->GetPairId();
	AOutlierPlayerState* ShooterPS = TriggeringPS->IsShooterPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Shooter);
	AOutlierPlayerState* PartnerPS = TriggeringPS->IsPartnerPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Partner);
	if (!ShooterPS)
	{
		ShooterPS = TriggeringPS;
	}

	FTransform ShooterSpawn;
	FTransform PartnerSpawn;
	if (!ResolvePresetStageSpawn(StageId, ShooterSpawn, PartnerSpawn))
	{
		// 프리셋을 못 찾았다고 리스폰을 포기하면 플레이어가 죽은 채로 방치된다.
		UE_LOG(LogTemp, Warning,
			TEXT("[PresetRespawn] No APresetPlayerStart for StageId=%s; falling back to a PlayerStart"),
			*StageId.ToString());
		ResolveFallbackSpawnTransforms(Requester, ShooterSpawn, PartnerSpawn);
	}

	const int32 NewNodeCount = ResolvePresetNodeCount(StageId);
	return ReloadArenaAndRespawnPair(ShooterPS, PartnerPS, ShooterSpawn, PartnerSpawn, false, NewNodeCount,
		MoveTemp(BeforeReload), {}, StageId);
}

void AOutlierGameMode::StartMatchedPair(AController* FirstController, AController* SecondController,
	int32 PairId, EOutlierPlayerRole FirstRole, EOutlierPlayerRole SecondRole, const FGuid& MatchId)
{
	if (!FirstController || !SecondController)
	{
		return;
	}
	FTransform ShooterSpawn;
	FTransform PartnerSpawn;
	const bool bDirectTest = IsDirectPairTestWorld(GetWorld());
	if (bDirectTest && !ResolveDirectPairTestSpawns(ShooterSpawn, PartnerSpawn))
	{
		return;
	}
	if (GameOverActivePairs.Contains(PairId))
	{
		StopGameOverStreamingMonitor();
		GameOverWorldPause.Reset(GetWorld());
	}
	GameOverActivePairs.Remove(PairId);

	if (AFrontendPlayerController* FrontendShooterPC = Cast<AFrontendPlayerController>(FirstController))
	{
		FrontendShooterPC->ClientPrepareForMatch();
	}

	if (AFrontendPlayerController* FrontendPartnerPC = Cast<AFrontendPlayerController>(SecondController))
	{
		FrontendPartnerPC->ClientPrepareForMatch();
	}

	AOutlierPlayerState* FirstPS = FirstController->GetPlayerState<AOutlierPlayerState>();
	AOutlierPlayerState* SecondPS = SecondController->GetPlayerState<AOutlierPlayerState>();

	if (!FirstPS || !SecondPS)
	{
		return;
	}

	UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>()
		: nullptr;
	if (SaveSubsystem)
	{
		SaveSubsystem->ResetRuntimeCheckpointState();
	}
	FOutlierCheckpointSnapshot ResumeSnapshot;
	const bool bResuming = ActiveMatchSaveContext.IsValid()
		&& ActiveMatchSaveContext.bContinue;
	if (ActiveMatchSaveContext.IsValid())
	{
		const bool bSaveReady = SaveSubsystem
			&& (bResuming
				? SaveSubsystem->LoadLatestSave(
					ActiveMatchSaveContext.OwnerId,
					ActiveMatchSaveContext.SaveId,
					ActiveMatchSaveContext.KeyVerifier)
				: SaveSubsystem->ConfigureNewSave(
					ActiveMatchSaveContext.OwnerId,
					ActiveMatchSaveContext.SaveId,
					ActiveMatchSaveContext.KeyVerifier));
		if (!bSaveReady || (bResuming && !SaveSubsystem->GetRestoreSnapshot(ResumeSnapshot)))
		{
			UE_LOG(LogTemp, Error,
				TEXT("[Checkpoint] Match save setup failed SaveId=%s Continue=%d"),
				*ActiveMatchSaveContext.SaveId.ToString(), bResuming ? 1 : 0);
			if (IsArenaWorkerProcess())
			{
				BeginArenaWorkerReleaseShutdown();
			}
			return;
		}
		if (bResuming)
		{
			// 최초 매치에서는 복원 위치에 임시 Pawn을 만들기 전에 같은 배치 규칙으로 저장을 검증한다.
			TArray<FArenaTransitionPlacementTarget> PlacementTargets;
			if (!ResolveArenaPlacementTargets(NAME_None, &ResumeSnapshot, PlacementTargets))
			{
				FailGameOverTransition();
				return;
			}
		}
	}

	ResetDeveloperConvenienceState();
	FirstPS->SetPairId(PairId);
	ActiveMatchPairId = PairId;
	FirstPS->SetPlayerRole(FirstRole);
	FirstPS->ClearPendingLobbyState();

	SecondPS->SetPairId(PairId);
	SecondPS->SetPlayerRole(SecondRole);
	SecondPS->ClearPendingLobbyState();

	AController* ShooterController =
		FirstRole == EOutlierPlayerRole::Shooter
		? FirstController
		: SecondController;

	AController* PartnerController =
		SecondRole == EOutlierPlayerRole::Partner
		? SecondController
		: FirstController;

	AOutlierPlayerState* ShooterPS =
		ShooterController->GetPlayerState<AOutlierPlayerState>();

	AOutlierPlayerState* PartnerPS =
		PartnerController->GetPlayerState<AOutlierPlayerState>();

	// 로비 -> Arena 최초 진입은 이제 이 아레나 인스턴스 소속의 PresetId=Start APresetPlayerStart를 우선 찾는다.
	// 아직 레벨에 안 놔뒀으면(구 맵) 기존 ResolveArenaSpawnTransforms/FindPlayerStart 폴백으로 내려간다.
	if (!bDirectTest && bResuming)
	{
		ShooterSpawn = ResumeSnapshot.ShooterSpawnTransform;
		PartnerSpawn = ResumeSnapshot.PartnerSpawnTransform;
	}
	else if (!bDirectTest && !ResolvePresetStageSpawn(OutlierPresetStageIds::Start, ShooterSpawn, PartnerSpawn))
	{
		ResolveFallbackSpawnTransforms(ShooterController, ShooterSpawn, PartnerSpawn);
	}

	UOutlierLobbyIdentitySubsystem* Identity =
		GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierLobbyIdentitySubsystem>()
		: nullptr;

	FGuid ShooterPlayerId;
	FGuid PartnerPlayerId;

	const bool bHasShooterPlayerId =
		Identity && Identity->TryGetPlayerId(ShooterController, ShooterPlayerId);

	const bool bHasPartnerPlayerId =
		Identity && Identity->TryGetPlayerId(PartnerController, PartnerPlayerId);

	FActorSpawnParameters PawnSpawnParams;
	if (bDirectTest)
	{
		// PlayerStart와 실제 캐릭터의 캡슐 크기가 다를 수 있으므로 가벼운 겹침은 엔진이 보정한다.
		PawnSpawnParams.SpawnCollisionHandlingOverride =
			ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding;
	}
	AShooterCharacter* Shooter = GetWorld()->SpawnActor<AShooterCharacter>(
		ShooterClass,
		ShooterSpawn,
		PawnSpawnParams
	);
	if (Shooter)
	{
		Shooter->ArmReloadShieldFillOnPossess();
	}

	APartnerCharacter* Partner = GetWorld()->SpawnActor<APartnerCharacter>(
		PartnerClass,
		PartnerSpawn,
		PawnSpawnParams
	);
	if (bDirectTest && (!Shooter || !Partner))
	{
		// 보정할 공간도 없으면 강제로 생성하지 않고 시작 위치를 막는 컴포넌트를 기록한다.
		auto LogSpawnBlockers = [this](const ACharacter* Defaults, const FTransform& Spawn)
		{
			const UCapsuleComponent* Capsule = Defaults->GetCapsuleComponent();
			TArray<FOverlapResult> Overlaps;
			GetWorld()->OverlapMultiByChannel(Overlaps, Spawn.GetLocation(), Spawn.GetRotation(),
				Capsule->GetCollisionObjectType(), Capsule->GetCollisionShape(),
				FCollisionQueryParams(SCENE_QUERY_STAT(DirectPairTestSpawn)),
				FCollisionResponseParams(Capsule->GetCollisionResponseToChannels()));
			for (const FOverlapResult& Overlap : Overlaps)
			{
				if (Overlap.bBlockingHit)
				{
					UE_LOG(LogTemp, Warning,
						TEXT("[DirectPairTest] Spawn blocked: Character=%s Location=%s Actor=%s Component=%s"),
						*Defaults->GetClass()->GetName(), *Spawn.GetLocation().ToString(),
						*GetPathNameSafe(Overlap.GetActor()), *GetPathNameSafe(Overlap.GetComponent()));
				}
			}
		};
		if (!Shooter) LogSpawnBlockers(ShooterClass->GetDefaultObject<AShooterCharacter>(), ShooterSpawn);
		if (!Partner) LogSpawnBlockers(PartnerClass->GetDefaultObject<APartnerCharacter>(), PartnerSpawn);
		if (Shooter) Shooter->Destroy();
		if (Partner) Partner->Destroy();
		FirstPS->SetPairId(INDEX_NONE);
		SecondPS->SetPairId(INDEX_NONE);
		ActiveMatchPairId = INDEX_NONE;
		UE_LOG(LogTemp, Error, TEXT("[DirectPairTest] Character spawn failed after collision adjustment. Check Spawn blocked entries and PlayerStart clearance, then restart PIE."));
		return;
	}

	// 바닥과 시작 지점은 재로드하지 않는 Arena 지형 레벨에 배치한다.

	APlayerController* NewShooterPC = nullptr;
	APlayerController* NewPartnerPC = nullptr;

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	// ArenaWorker는 로그인 시점에 이미 역할별 PC로 들어온다(SpawnPlayerController 오버라이드).
	// 그 경우 교체하지 않고 그대로 쓴다. 교체하면 교체 창 동안 클라 월드에 소유 커넥션 없는
	// 옛 PC가 남고, 하필 그 PC로 레벨 가시화 RPC가 나가 폐기된다. 엔진에 재전송이 없어서
	// (LevelStreaming.cpp의 ClientPendingRequestIndex 대기) 클라 스트리밍이 영구 정지한다.
	// 로비(Frontend PC)에서 시작하는 경로는 여전히 교체가 필요하므로 클래스로 판정한다.
	APlayerController* ExistingShooterPC = Cast<APlayerController>(ShooterController);
	APlayerController* ExistingPartnerPC = Cast<APlayerController>(PartnerController);

	const bool bShooterAlreadyCorrect =
		ExistingShooterPC && ShooterControllerClass && ExistingShooterPC->IsA(ShooterControllerClass);
	const bool bPartnerAlreadyCorrect =
		ExistingPartnerPC && PartnerControllerClass && ExistingPartnerPC->IsA(PartnerControllerClass);

	if (bShooterAlreadyCorrect)
	{
		NewShooterPC = ExistingShooterPC;
	}
	else if (ShooterControllerClass)
	{
		NewShooterPC = GetWorld()->SpawnActor<APlayerController>(ShooterControllerClass, ShooterSpawn, SpawnParams);
	}

	if (bPartnerAlreadyCorrect)
	{
		NewPartnerPC = ExistingPartnerPC;
	}
	else if (PartnerControllerClass)
	{
		NewPartnerPC = GetWorld()->SpawnActor<APlayerController>(PartnerControllerClass, PartnerSpawn, SpawnParams);
	}

	if (bShooterAlreadyCorrect && bPartnerAlreadyCorrect)
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[GameMode] Controllers already match their roles; skipping SwapPlayerControllers"));
	}

	if (!bShooterAlreadyCorrect && ExistingShooterPC && NewShooterPC)
	{
		SwapPlayerControllers(ExistingShooterPC, NewShooterPC);

		if (bHasShooterPlayerId &&
			!Identity->RebindPlayer(ShooterPlayerId, NewShooterPC))
		{
			UE_LOG(LogTemp, Error,
				TEXT("[LobbyIdentity] Shooter rebind failed: %s"),
				*ShooterPlayerId.ToString());
		}
	}

	if (!bPartnerAlreadyCorrect && ExistingPartnerPC && NewPartnerPC)
	{
		SwapPlayerControllers(ExistingPartnerPC, NewPartnerPC);

		if (bHasPartnerPlayerId &&
			!Identity->RebindPlayer(PartnerPlayerId, NewPartnerPC))
		{
			UE_LOG(LogTemp, Error,
				TEXT("[LobbyIdentity] Failed to rebind Partner PlayerId=%s"),
				*PartnerPlayerId.ToString());
		}
	}

	AOutlierPlayerState* NewShooterPS = NewShooterPC ? NewShooterPC->GetPlayerState<AOutlierPlayerState>() : nullptr;
	AOutlierPlayerState* NewPartnerPS = NewPartnerPC ? NewPartnerPC->GetPlayerState<AOutlierPlayerState>() : nullptr;

	if (NewShooterPS)
	{
		NewShooterPS->SetPairId(PairId);
		NewShooterPS->SetPlayerRole(EOutlierPlayerRole::Shooter);
		NewShooterPS->ClearPendingLobbyState();
	}

	if (NewPartnerPS)
	{
		NewPartnerPS->SetPairId(PairId);
		NewPartnerPS->SetPlayerRole(EOutlierPlayerRole::Partner);
		NewPartnerPS->ClearPendingLobbyState();
	}
	if (bResuming && SaveSubsystem && NewShooterPS && NewPartnerPS)
	{
		// 새 Pawn과 Gameplay Actor가 읽기 전에 저장 시점의 플레이어/월드 기준을 되돌린다.
		SaveSubsystem->RestoreCurrentWorldProgress(ResumeSnapshot.WorldProgress);
		SaveSubsystem->RestoreCurrentRoomPhaseProgress(ResumeSnapshot.RoomPhaseProgress);
		SaveSubsystem->RestoreCurrentDestroyedTurretIds(ResumeSnapshot.DestroyedTurretIds);
		NewShooterPS->RestoreCheckpointProgress(
			ResumeSnapshot.ShooterProgress.NodeCount,
			EOutlierUpgradeRole::Shooter,
			ResumeSnapshot.ShooterProgress.ActivatedUpgradeNodeIds);
		NewPartnerPS->RestoreCheckpointProgress(
			ResumeSnapshot.PartnerProgress.NodeCount,
			EOutlierUpgradeRole::Partner,
			ResumeSnapshot.PartnerProgress.ActivatedUpgradeNodeIds);
		NewShooterPS->SetSuitMeshes(ResumeSnapshot.SuitSnapshot.FirstPersonMesh,
			ResumeSnapshot.SuitSnapshot.ThirdPersonMesh);
		NewShooterPS->SetLoadoutSnapshot(ResumeSnapshot.LoadoutSnapshot);
		NewShooterPS->SetAcquiredSuit(ResumeSnapshot.SuitSnapshot.bAcquired);
		NewPartnerPS->SetAcquiredSuit(ResumeSnapshot.SuitSnapshot.bAcquired);
		if (UEnemyAdaptationSubsystem* Adaptation = GetWorld()->GetSubsystem<UEnemyAdaptationSubsystem>())
		{
			Adaptation->SetGunAdaptationStack(ResumeSnapshot.GunAdaptationStack);
		}
	}

	if (IsArenaWorkerProcess())
	{
		ArenaWorkerShooterController = NewShooterPC;
		ArenaWorkerPartnerController = NewPartnerPC;
	}

	RegisterSpawnedPair(NewShooterPS, NewPartnerPS, Shooter, Partner);
	if (SaveSubsystem)
	{
		SaveSubsystem->SyncCurrentSuitState(NewShooterPS);
		SaveSubsystem->SyncCurrentLoadoutState(NewShooterPS);
	}
	if (!bResuming)
	{
		// 역할 연결 후 기본 장비를 먼저 확정한다. 이어하기는 저장된 장비/현재 슬롯을 그대로 복원한다.
		if (UShooterInventoryComponent* Inventory = Shooter ? Shooter->GetInventoryComponent() : nullptr)
		{
			Inventory->InitializeDefaultMeleeWeapon(NewShooterPS);
		}
		CaptureInitialCheckpointSnapshot(NewShooterPS, NewPartnerPS, Shooter, Partner);
	}
	if (GetNetMode() == NM_ListenServer && Identity)
	{
		APlayerController* GuestController = NewShooterPC && !NewShooterPC->IsLocalController()
			? NewShooterPC : NewPartnerPC;
		AOutlierPlayerState* GuestState = GuestController
			? GuestController->GetPlayerState<AOutlierPlayerState>() : nullptr;
		if (GuestState && GuestState->HasValidTemporaryPlayerId())
		{
			ListenGuestReconnectToken = FGuid::NewGuid();
			ListenGuestPlayerId = GuestState->GetTemporaryPlayerId();
			ListenGuestRole = GuestState->GetPlayerRole();
			ListenGuestPairId = PairId;
			if (AFirstPersonPlayerController* Guest = Cast<AFirstPersonPlayerController>(GuestController))
			{
				Guest->ClientConfigureListenReconnect(ListenGuestReconnectToken);
			}
		}
	}

	bPendingInitialSaveRestore = bResuming;
	bPendingInitialIntro = !bResuming;
	bInitialIntroStarted = false;
	bInitialIntroFailed = false;
	InitialIntroPreparedPlayers.Reset();
	InitialIntroReadyPlayers.Reset();
	InitialIntroId = bPendingInitialIntro ? FGuid::NewGuid() : FGuid();
	InitialIntroShooter = Cast<AFirstPersonPlayerController>(NewShooterPC);
	InitialIntroPartner = Cast<AFirstPersonPlayerController>(NewPartnerPC);
	if (bPendingInitialIntro)
	{
		// 기존 화면 준비 순서를 유지한다. Possess가 로딩 암전을 풀기 전에 인트로 대기를 알린다.
		// 이 RPC는 준비 대기만 시작하며, 실제 재생은 양쪽 Pawn의 보호 획득 뒤에 허용한다.
		if (InitialIntroShooter.IsValid()) InitialIntroShooter->ClientPrepareArenaIntro(InitialIntroId);
		if (InitialIntroPartner.IsValid()) InitialIntroPartner->ClientPrepareArenaIntro(InitialIntroId);
	}
	else
	{
		// 같은 Controller의 첫 Possess 알림보다 먼저 복원 대기를 전달한다.
		for (AFirstPersonPlayerController* Controller : { InitialIntroShooter.Get(), InitialIntroPartner.Get() })
		{
			if (Controller)
			{
				Controller->ClientPrepareForInitialCheckpointRestore();
			}
		}
	}
	if (bDirectTest && Shooter && Partner)
	{
		// DirectPair PIE에서만 서버가 무기한 무적을 부여한다. 개별 능력의 보호 효과와
		// 별도 수명으로 유지하여 도약/빙의 종료가 테스트 무적을 해제하지 않게 한다.
		for (UAbilitySystemComponent* AbilitySystem :
			{ Shooter->GetAbilitySystemComponent(), Partner->GetAbilitySystemComponent() })
		{
			UOutlierAbilitySystemComponent* OutlierASC = Cast<UOutlierAbilitySystemComponent>(AbilitySystem);
			if (OutlierASC)
			{
				const bool bApplied = OutlierASC->ApplyDamageImmuneStateToSelf().IsValid();
				OUTLIER_LOG(Core, LogTemp, Display, TEXT("[DirectPairTest] Start invulnerability: Character=%s Applied=%d"),
					*GetNameSafe(OutlierASC->GetAvatarActor()), bApplied ? 1 : 0);
			}
		}
	}
	PossessMatchedPawn(NewShooterPC, Shooter, ShooterSpawn.GetLocation(), MatchId);
	PossessMatchedPawn(NewPartnerPC, Partner, PartnerSpawn.GetLocation(), MatchId);
	TryStartInitialSaveRestore();

	if (!bResuming && NewShooterPC && NewPartnerPC && Shooter && Partner)
	{
		TryScheduleArenaWorkerAutoComplete();
	}
	BroadcastPairGameplayReadyIfReady();
}

bool AOutlierGameMode::CompleteArenaMatch()
{
	if (!HasAuthority()
		|| !IsArenaWorkerProcess()
		|| !bArenaWorkerPairStarted
		|| !bArenaWorkerGameplayStarted
		|| bArenaWorkerMatchCompleting)
	{
		return false;
	}

	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const FString LobbyAddress = Settings
		? Settings->ResolveLobbyAddress()
		: FString();
	if (!Settings
		|| !Settings->bReturnToLobbyOnMatchEnd
		|| LobbyAddress.IsEmpty())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReturn] Lobby return is not configured"));
		return false;
	}

	ResetDeveloperConvenienceState();
	bArenaWorkerMatchCompleting = true;
	GetWorldTimerManager().ClearTimer(ArenaWorkerAutoCompleteTimerHandle);
	GetWorldTimerManager().ClearTimer(ArenaWorkerReconnectTimerHandle);
	ArenaWorkerDisconnectedPlayerIds.Reset();
	ClearArenaWorkerReconnectPawns();
	if (UOutlierArenaProcessSubsystem* ProcessSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierArenaProcessSubsystem>()
		: nullptr)
	{
		ProcessSubsystem->NotifyWorkerReleasing(ArenaWorkerAdmission.MatchId);
	}

	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReturn] Match completed. Returning players to %s"),
		*LobbyAddress);

	if (APlayerController* ShooterController = ArenaWorkerShooterController.Get())
	{
		if (AFirstPersonPlayerController* FirstPersonController =
			Cast<AFirstPersonPlayerController>(ShooterController))
		{
			FirstPersonController->ClientPrepareForArenaExit();
		}
		ShooterController->ClientTravel(LobbyAddress, TRAVEL_Absolute);
	}
	if (APlayerController* PartnerController = ArenaWorkerPartnerController.Get())
	{
		if (AFirstPersonPlayerController* FirstPersonController =
			Cast<AFirstPersonPlayerController>(PartnerController))
		{
			FirstPersonController->ClientPrepareForArenaExit();
		}
		PartnerController->ClientTravel(LobbyAddress, TRAVEL_Absolute);
	}

	const float ExitTimeout = FMath::Max(
		Settings->ArenaWorkerExitTimeoutSeconds,
		0.1f);
	GetWorldTimerManager().SetTimer(
		ArenaWorkerExitTimerHandle,
		this,
		&AOutlierGameMode::RequestArenaWorkerExit,
		ExitTimeout,
		false);
	return true;
}

void AOutlierGameMode::TryStartInitialSaveRestore()
{
	if (!bPendingInitialSaveRestore || bArenaReloadInProgress || ActiveMatchPairId == INDEX_NONE)
	{
		return;
	}
	AOutlierPlayerState* ShooterPS = FindPairPlayerState(
		ActiveMatchPairId, EOutlierPlayerRole::Shooter);
	AOutlierPlayerState* PartnerPS = FindPairPlayerState(
		ActiveMatchPairId, EOutlierPlayerRole::Partner);
	AController* ShooterController = GetControllerFromPlayerState(ShooterPS);
	AController* PartnerController = GetControllerFromPlayerState(PartnerPS);
	const UOutlierArenaSubsystem* Arena = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ShooterController || !PartnerController || !ShooterController->GetPawn()
		|| !PartnerController->GetPawn() || !PendingPossessions.IsEmpty()
		|| !Arena || !Arena->IsGameplayLevelsReady()
		|| (IsArenaWorkerProcess()
			&& (!ArenaWorkerReadyPlayers.Contains(ArenaWorkerShooterController)
				|| !ArenaWorkerReadyPlayers.Contains(ArenaWorkerPartnerController))))
	{
		return;
	}
	FOutlierCheckpointSnapshot Snapshot;
	UOutlierSaveSubSystem* Saves = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr;
	if (!Saves || !Saves->GetRestoreSnapshot(Snapshot))
	{
		return;
	}

	// 최초 Arena 준비 뒤에만 Generation 리로드를 시작해 클라이언트의 ArenaLoaded 선행 조건을 지킨다.
	bPendingInitialSaveRestore = false;
	if (!ReloadArenaAndRespawnPair(ShooterPS, PartnerPS,
		Snapshot.ShooterSpawnTransform, Snapshot.PartnerSpawnTransform, true, INDEX_NONE, {}, {},
		NAME_None, &Snapshot))
	{
		UE_LOG(LogTemp, Error, TEXT("[Checkpoint] Initial save restore failed to start"));
		// 최초 준비 화면에는 복귀할 선택 UI가 없다. 기존 복구 실패 안내와 복귀 경로를 사용한다.
		FailGameOverTransition();
	}
}

EDeveloperConvenienceRequestResult AOutlierGameMode::RequestDeveloperConvenienceReturnToTitle(
	AFirstPersonPlayerController* Requester, const FDeveloperConvenienceTitleRequest& Request)
{
	const auto Validation = ValidateDeveloperConvenienceAction(Requester, Request.RequestId,
		Request.MatchId, Request.SessionId, Request.GameplayGeneration);
	if (Validation != EDeveloperConvenienceRequestResult::Accepted)
	{
		return Validation;
	}
	if (!IsDeveloperConvenienceParticipant(DeveloperConvenienceShooter.Get())
		|| !IsDeveloperConvenienceParticipant(DeveloperConveniencePartner.Get()))
	{
		return EDeveloperConvenienceRequestResult::InvalidPair;
	}
	PendingDeveloperTitleRequestId = Request.RequestId;
	DeveloperConvenienceState.bTransitioning = true;
	PublishDeveloperConvenienceState();
	ClearDeveloperConvenienceWorldPause();
	const TWeakObjectPtr<AFirstPersonPlayerController> Operator = Requester;
	const TWeakObjectPtr<AFirstPersonPlayerController> Other = Requester == DeveloperConvenienceShooter.Get()
		? DeveloperConveniencePartner : DeveloperConvenienceShooter;
	// 수락 결과를 먼저 보낸 뒤 Travel한다. Listen 호스트도 응답 전 Controller가 사라지지 않는다.
	GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this, Request, Operator, Other]()
	{
		if (PendingDeveloperTitleRequestId != Request.RequestId || DeveloperConvenienceState.MatchId != Request.MatchId)
		{
			return;
		}
		PendingDeveloperTitleRequestId.Invalidate();
		auto* ExitController = Operator.IsValid() ? Operator.Get() : Other.Get();
		if (!ExitController || !HandleExplicitPlayerLeave(ExitController, false, true))
		{
			ResetDeveloperConvenienceState();
		}
	}));
	return EDeveloperConvenienceRequestResult::Accepted;
}

bool AOutlierGameMode::HandleExplicitPlayerLeave(
	AFirstPersonPlayerController* Requester, bool bQuitAfterLeave, bool bReturnToTitle)
{
	if (!HasAuthority() || !Requester)
	{
		return false;
	}
	const ENetMode NetMode = GetNetMode();
	if (!IsArenaWorkerProcess() && NetMode != NM_Standalone && NetMode != NM_ListenServer
		&& !(bReturnToTitle && NetMode == NM_DedicatedServer))
	{
		return false;
	}

	// Reset이 페어 참조를 비우기 전에 타이틀 복귀 대상을 고정한다.
	const TArray<TWeakObjectPtr<AFirstPersonPlayerController>> TitleControllers = {
		DeveloperConvenienceShooter, DeveloperConveniencePartner };
	CancelCheckpointRestartVoteForDisconnect(Requester);
	FinishGameOverFlow();
	ClearSettingsWorldPause();
	ResetDeveloperConvenienceState();

	if (IsArenaWorkerProcess())
	{
		if (bArenaWorkerMatchCompleting)
		{
			Requester->ConfirmExplicitLeaveFromServer(true, bQuitAfterLeave);
			return true;
		}

		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaReturn] Explicit leave requested; releasing Worker Match=%s Player=%s"),
			*ArenaWorkerAdmission.MatchId.ToString(),
			*GetNameSafe(Requester));
		// MatchCompleting을 실제 연결 종료보다 먼저 세워 Logout의 재접속 유예 경로를 막는다.
		BeginArenaWorkerReleaseShutdown(Requester, bQuitAfterLeave, bReturnToTitle);
		return true;
	}
	if (bReturnToTitle && NetMode == NM_DedicatedServer)
	{
		// 일반 Dedicated는 프로세스를 계속 운영한다. 클라이언트만 연결을 정리해 로컬 타이틀로 이동한다.
		ActiveMatchPairId = INDEX_NONE;
		for (const auto& Controller : TitleControllers)
		{
			if (Controller.IsValid())
			{
				Controller->ClientPrepareForTitleReturn(false);
			}
		}
		return true;
	}

	if (bListenHostReturnRequested)
	{
		Requester->ConfirmExplicitLeaveFromServer(true, bQuitAfterLeave);
		return true;
	}

	// 2인 Listen Match에서는 Host와 Guest 어느 쪽의 명시적 이탈이든 Match 전체를 끝낸다.
	// Standalone도 같은 엔진 경로를 사용하며 GameDefaultMap인 Title로 돌아간다.
	bListenHostReturnRequested = true;
	// 확인 처리가 GameInstance의 일반 이탈 상태를 정리하므로 최종 타이틀 의도보다 먼저 보낸다.
	Requester->ConfirmExplicitLeaveFromServer(true, bQuitAfterLeave);
	if (bReturnToTitle)
	{
		for (const auto& Controller : TitleControllers)
		{
			if (Controller.IsValid())
			{
				Controller->ClientPrepareForTitleReturn(true);
			}
		}
	}
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReturn] Explicit leave requested; returning session to Title Player=%s NetMode=%d"),
		*GetNameSafe(Requester),
		static_cast<int32>(NetMode));
	if (NetMode == NM_ListenServer && !bReturnToTitle)
	{
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			if (AFirstPersonPlayerController* Guest = Cast<AFirstPersonPlayerController>(It->Get());
				Guest && !Guest->IsLocalController())
			{
				Guest->ClientPrepareForArenaExit();
			}
		}
	}
	ReturnToMainMenuHost();
	return true;
}

void AOutlierGameMode::PossessMatchedPawn(
	APlayerController* PlayerController,
	APawn* Pawn,
	const FVector& SpawnLocation, const FGuid& MatchId)
{
	if (!PlayerController || !Pawn)
	{
		return;
	}

	if (IsArenaWorkerProcess() || PlayerController->IsLocalController())
	{
		if (IsArenaWorkerProcess())
		{
			if (AFirstPersonPlayerController* FirstPersonController =
				Cast<AFirstPersonPlayerController>(PlayerController))
			{
				// ArenaWorker는 여기서 바로 Possess해버리므로 클라는 한동안 Pawn이 없다.
				// listen의 ClientArenaLoad와 동일하게 서버가 계산한 스폰 위치를 같이 넘겨야
				// 클라가 실제 리스폰 위치를 알 수 있다.
				FirstPersonController->ClientPrepareForArenaStart(SpawnLocation);
			}
		}
		PlayerController->Possess(Pawn);
		return;
	}

	PendingPossessions.Add(PlayerController, Pawn);
	if (AFirstPersonPlayerController* FirstPersonController =
		Cast<AFirstPersonPlayerController>(PlayerController))
	{
		// Possess 전이라 클라는 아직 자기 Pawn 위치를 모른다. 서버가 이미 계산해둔
		// 실제 스폰 위치를 같이 넘겨서, 클라가 레벨 액터를 추측해서 찾지 않게 한다.
		const UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
		const uint32 Generation = Arena->GetGameplayGeneration();
		if (GetNetMode() == NM_ListenServer && MatchId.IsValid())
		{
			const bool bUseStageBootstrap = Arena->UsesListenStageBootstrap() && !ActiveMatchSaveContext.bContinue;
			FirstPersonController->ClientAdmitListenArena(SpawnLocation, Generation, MatchId, bUseStageBootstrap);
		}
		else
		{
			FirstPersonController->ClientArenaLoad(SpawnLocation, 0, Generation);
		}
	}
}



void AOutlierGameMode::OnClientArenaReady(APlayerController* PC, uint32 GameplayGeneration, uint32 ReconnectRequestId)
{
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
	if (OutlierGenerationTesting::ShouldHoldAck(PC, false)) return;
#endif
	if (!PC)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][Server] RejectReadyACK NullPC Gen=%u"), GameplayGeneration);
		return;
	}
	if (bArenaReloadInProgress && GameplayGeneration != PendingGameplayGeneration)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][Server] RejectReadyACK PC=%s Gen=%u Expected=%u"),
			*GetNameSafe(PC), GameplayGeneration, PendingGameplayGeneration);
		return;
	}
	const uint32 ExpectedRequest = PendingReconnectRequestIds.FindRef(PC);
	if (ExpectedRequest != ReconnectRequestId)
	{
		UE_LOG(LogTemp, Warning, TEXT("[ArenaReload] Reject ready request PC=%s Request=%u Expected=%u"),
			*GetNameSafe(PC), ReconnectRequestId, ExpectedRequest);
		return;
	}
	if (!bArenaReloadInProgress && GameplayGeneration != 0)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][Server] RejectReadyACK PC=%s Gen=%u NoActiveReload"),
			*GetNameSafe(PC), GameplayGeneration);
		return;
	}
	if (IsArenaWorkerProcess())
	{
		if (!bArenaWorkerPairStarted
			|| (PC != ArenaWorkerShooterController.Get()
				&& PC != ArenaWorkerPartnerController.Get()))
		{
			return;
		}

		// 최초 입장 시에만 Worker 매치 시작 ready를 집계한다.
		// 이미 게임이 시작된 뒤의 ready는 reload 후 새 Pawn의 possess를 위해
		// 아래 PendingPossessions 처리 경로로 내려간다.
		if (!bArenaWorkerGameplayStarted && !bArenaReloadInProgress)
		{
			ArenaWorkerReadyPlayers.Add(PC);
			if (ArenaWorkerReadyPlayers.Contains(ArenaWorkerShooterController)
				&& ArenaWorkerReadyPlayers.Contains(ArenaWorkerPartnerController))
			{
				if (bPendingInitialSaveRestore)
				{
					TryStartInitialSaveRestore();
				}
				else
				{
					ScheduleArenaWorkerGameplayStart();
				}
			}
			return;
		}
	}

	if (bArenaReloadInProgress)
	{
		if (PC->IsLocalController() || !PendingPossessions.Contains(PC)
			|| PendingGameplayUnloadPlayers.Contains(PC))
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[ArenaReload][Server] RejectReadyACK PC=%s Gen=%u Local=%d PendingPawn=%d WaitingUnloadACK=%d"),
				*GetNameSafe(PC), GameplayGeneration, PC->IsLocalController() ? 1 : 0,
				PendingPossessions.Contains(PC) ? 1 : 0,
				PendingGameplayUnloadPlayers.Contains(PC) ? 1 : 0);
			return;
		}
		/* const double Now = FPlatformTime::Seconds();
		const double* ActivatedAt = ClientLoadAuthorizedAt.Find(PC);
		UE_LOG(LogTemp, Display,
			TEXT("[ArenaReload][Server] ReadyACK PC=%s Gen=%u LoadRoundTripMs=%.1f TotalMs=%.1f ServerReady=%d"),
			*GetNameSafe(PC), GameplayGeneration,
			ActivatedAt ? (Now - *ActivatedAt) * 1000.0 : -1.0,
			ArenaReloadStartedAt > 0.0 ? (Now - ArenaReloadStartedAt) * 1000.0 : -1.0,
			bServerArenaReloadReady ? 1 : 0); */
	}
	if (bArenaReloadInProgress && !bDispatchingArenaPossessions)
	{
		if (!ReadyGameplayPossessPlayers.Contains(PC)) MarkArenaReloadProgress();
		ReadyGameplayPossessPlayers.Add(PC);
		if (!ReadyArenaPlacementPlayers.Contains(PC))
		{
			SendArenaPlacementSnapshot(PC);
		}
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaReload][Server] HoldPossessUntilServerReady PC=%s Gen=%u"),
			*GetNameSafe(PC), GameplayGeneration);
		TryCompleteArenaPossessions();
		return;
	}
	ReadyGameplayPossessPlayers.Remove(PC);
	TObjectPtr<APawn>* PendingPawn = PendingPossessions.Find(PC);
	if (!PendingPawn || !(*PendingPawn))
	{
		UE_LOG(LogTemp, Warning, TEXT("[Arena] OnClientArenaReady: no pending pawn for PC=%s"), *GetNameSafe(PC));
		PendingPossessions.Remove(PC);
		return;
	}

	APawn* Pawn = PendingPawn->Get();
	if (!ValidateReconnectPawn(PC, Pawn))
	{
		return;
	}
	if (bArenaReloadInProgress)
	{
		AwaitingArenaPlacementPossession.Add(PC, ExpectedRequest);
		ArenaPlacementReleasePlayers.AddUnique(PC);
	}
	PendingPossessions.Remove(PC);
	PendingReconnectRequestIds.Remove(PC);

	PC->Possess(Pawn);
	MarkArenaReloadProgress();
	if (Pawn == ListenGuestReconnectPawn.Get())
	{
		bListenGuestDisconnected = false;
		ListenGuestReconnectPawn = nullptr;
	}
	TryStartInitialSaveRestore();
	if (bArenaReloadInProgress)
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaReload][Server] PossessedRemote PC=%s Pawn=%s Gen=%u TotalMs=%.1f"),
			*GetNameSafe(PC), *GetNameSafe(Pawn), GameplayGeneration,
			(FPlatformTime::Seconds() - ArenaReloadStartedAt) * 1000.0);
	}
	TryFinishArenaReload();
	BroadcastPairGameplayReadyIfReady();
}

void AOutlierGameMode::OnClientArenaGameplayUnloaded(APlayerController* PC, uint32 GameplayGeneration)
{
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
	if (OutlierGenerationTesting::ShouldHoldAck(PC, true)) return;
#endif
	// 클라이언트의 서브레벨 언로드/옛 Actor GC 완료를 세대별로 집계한다.
	if (!bArenaReloadInProgress || !PC || PC->IsLocalController()
		|| GameplayGeneration == 0 || GameplayGeneration != PendingGameplayGeneration
		|| !PendingGameplayUnloadPlayers.Contains(PC))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][Server] RejectUnloadACK PC=%s Gen=%u Expected=%u Active=%d Local=%d Pending=%d"),
			*GetNameSafe(PC), GameplayGeneration, PendingGameplayGeneration,
			bArenaReloadInProgress ? 1 : 0, PC && PC->IsLocalController() ? 1 : 0,
			PC && PendingGameplayUnloadPlayers.Contains(PC) ? 1 : 0);
		return;
	}
	if (ReadyGameplayUnloadPlayers.Contains(PC))
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaReload][Server] DuplicateUnloadACK PC=%s Gen=%u"),
			*GetNameSafe(PC), GameplayGeneration);
		return;
	}

	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ArenaSubsystem)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReload][Server] RejectUnloadACK: arena subsystem missing Gen=%u PC=%s"),
			GameplayGeneration, *GetNameSafe(PC));
		return;
	}
	ReadyGameplayUnloadPlayers.Add(PC);
	MarkArenaReloadProgress();
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReload][Server] UnloadACK PC=%s Gen=%u ACK=%d/%d ServerUnloaded=%d TotalMs=%.1f"),
		*GetNameSafe(PC), GameplayGeneration, ReadyGameplayUnloadPlayers.Num(),
		PendingGameplayUnloadPlayers.Num(),
		ArenaSubsystem->IsGameplayReloadUnloaded(GameplayGeneration) ? 1 : 0,
		ArenaReloadStartedAt > 0.0
			? (FPlatformTime::Seconds() - ArenaReloadStartedAt) * 1000.0 : -1.0);
	if (ReadyGameplayUnloadPlayers.Num() < PendingGameplayUnloadPlayers.Num())
	{
		return;
	}

	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaLevels] All remote clients unloaded Generation=%u; loading configured gameplay levels"),
		GameplayGeneration);

	ArenaSubsystem->AllowGameplayLevelLoad(GameplayGeneration);
	for (const TWeakObjectPtr<APlayerController>& Player : PendingGameplayUnloadPlayers)
	{
		if (AFirstPersonPlayerController* FirstPersonController =
			Cast<AFirstPersonPlayerController>(Player.Get()))
		{
			// ClientLoadAuthorizedAt.Add(FirstPersonController, FPlatformTime::Seconds());
			OUTLIER_LOG(Core, LogTemp, Display,
				TEXT("[ArenaReload][Server] ActivateClientLevels PC=%s Gen=%u TotalMs=%.1f"),
				*GetNameSafe(FirstPersonController), GameplayGeneration,
				(FPlatformTime::Seconds() - ArenaReloadStartedAt) * 1000.0);
			FirstPersonController->ClientActivateArenaGameplayLevels(GameplayGeneration);
		}
		else
		{
			UE_LOG(LogTemp, Error,
				TEXT("[ArenaReload][Server] Missing client controller during activation Gen=%u"),
				GameplayGeneration);
		}
	}

	PendingGameplayUnloadPlayers.Reset();
	ReadyGameplayUnloadPlayers.Reset();
}

/*
void AOutlierGameMode::ArenaRetryGameplayReload()
{
	if (!HasAuthority())
	{
		return;
	}

	if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr)
	{
		if (ArenaSubsystem->RetryStalledGameplayReload(PendingGameplayGeneration))
		{
			for (const TWeakObjectPtr<APlayerController>& Player : PendingGameplayUnloadPlayers)
			{
				if (AFirstPersonPlayerController* FirstPersonController =
					Cast<AFirstPersonPlayerController>(Player.Get()))
				{
					FirstPersonController->ClientRetryArenaGameplayReload(PendingGameplayGeneration);
				}
			}
		}
	}
}

void AOutlierGameMode::ArenaDumpGameplayReload()
{
	UE_LOG(LogTemp, Display,
		TEXT("[ArenaReload][Server] Dump Gen=%u Active=%d ServerReady=%d UnloadACK=%d/%d PendingPossess=%d LocalPossess=%d ReadyPossess=%d TotalMs=%.1f"),
		PendingGameplayGeneration, bArenaReloadInProgress ? 1 : 0,
		bServerArenaReloadReady ? 1 : 0, ReadyGameplayUnloadPlayers.Num(),
		PendingGameplayUnloadPlayers.Num(), PendingPossessions.Num(),
		PendingLocalPossessions.Num(), ReadyGameplayPossessPlayers.Num(),
		ArenaReloadStartedAt > 0.0
			? (FPlatformTime::Seconds() - ArenaReloadStartedAt) * 1000.0 : 0.0);
	for (const TWeakObjectPtr<APlayerController>& Player : PendingGameplayUnloadPlayers)
	{
		UE_LOG(LogTemp, Display,
			TEXT("[ArenaReload][Server] PendingUnloadACK PC=%s Received=%d"),
			*GetNameSafe(Player.Get()), ReadyGameplayUnloadPlayers.Contains(Player) ? 1 : 0);
	}
	for (const TPair<TWeakObjectPtr<APlayerController>, double>& Entry : ClientUnloadRequestedAt)
	{
		UE_LOG(LogTemp, Display,
			TEXT("[ArenaReload][Server] ClientTiming PC=%s UnloadRequestAgeMs=%.1f LoadAuthorized=%d"),
			*GetNameSafe(Entry.Key.Get()),
			(FPlatformTime::Seconds() - Entry.Value) * 1000.0,
			ClientLoadAuthorizedAt.Contains(Entry.Key) ? 1 : 0);
	}
	if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr)
	{
		ArenaSubsystem->DumpGameplayReloadState();
	}
}

void AOutlierGameMode::ArenaDumpGameplayActors()
{
	if (const UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		ArenaSubsystem->DumpGameplayActorState();
	}
}
*/

APlayerController* AOutlierGameMode::SpawnPlayerController(
	ENetRole InRemoteRole,
	const FString& Options)
{
	if (IsDirectPairTestWorld(GetWorld()))
	{
		// 로그인부터 역할별 PC를 써서 Controller 교체 중 HUD/네트워크 연결이 끊기지 않게 한다.
		const TSubclassOf<APlayerController> RoleClass = DirectPairTestPlayers.IsEmpty()
			? ShooterControllerClass : PartnerControllerClass;
		if (!RoleClass || DirectPairTestPlayers.Num() >= 2 || bDirectPairTestStarted)
		{
			UE_LOG(LogTemp, Error, TEXT("[DirectPairTest] Requires two players and configured role controller classes"));
			return nullptr;
		}
		return SpawnPlayerControllerCommon(InRemoteRole, FVector::ZeroVector, FRotator::ZeroRotator, RoleClass);
	}
	if (IsListenReconnectRequest(Options))
	{
		const TSubclassOf<APlayerController> RoleClass = ListenGuestRole == EOutlierPlayerRole::Shooter
			? ShooterControllerClass : PartnerControllerClass;
		if (RoleClass)
		{
			return SpawnPlayerControllerCommon(InRemoteRole, FVector::ZeroVector,
				FRotator::ZeroRotator, RoleClass);
		}
	}
	// 역할은 로비가 정해서 접속 URL에 실어 보낸다(OutlierArenaHandoff::BuildTravelURL).
	// 여기서 바로 역할별 PC를 스폰하면 StartMatchedPair의 컨트롤러 교체가 불필요해진다.
	if (IsArenaWorkerProcess())
	{
		FOutlierArenaHandoffRequest Request;
		FString ParseError;
		if (OutlierArenaHandoff::TryParseOptions(Options, Request, ParseError))
		{
			TSubclassOf<APlayerController> RoleControllerClass = nullptr;
			if (Request.Role == EOutlierPlayerRole::Shooter)
			{
				RoleControllerClass = ShooterControllerClass;
			}
			else if (Request.Role == EOutlierPlayerRole::Partner)
			{
				RoleControllerClass = PartnerControllerClass;
			}

			if (RoleControllerClass)
			{
				OUTLIER_LOG(Core, LogTemp, Display,
					TEXT("[ArenaWorker] Spawning role controller at login Role=%d Class=%s"),
					static_cast<int32>(Request.Role),
					*RoleControllerClass->GetName());

				return SpawnPlayerControllerCommon(
					InRemoteRole,
					FVector::ZeroVector,
					FRotator::ZeroRotator,
					RoleControllerClass);
			}

			UE_LOG(LogTemp, Warning,
				TEXT("[ArenaWorker] Role controller class is not set (Role=%d); falling back to %s"),
				static_cast<int32>(Request.Role),
				*GetNameSafe(PlayerControllerClass));
		}
		else
		{
			// 역할을 못 읽으면 기존 공용 PC로 폴백한다. 이 경우 예전처럼 교체 경로가 필요하다.
			UE_LOG(LogTemp, Warning,
				TEXT("[ArenaWorker] Could not resolve role from login options (%s); falling back to %s"),
				*ParseError,
				*GetNameSafe(PlayerControllerClass));
		}
	}

	return Super::SpawnPlayerController(InRemoteRole, Options);
}

void AOutlierGameMode::PreLogin(
	const FString& Options,
	const FString& Address,
	const FUniqueNetIdRepl& UniqueId,
	FString& ErrorMessage)
{
	Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
	if (IsDirectPairTestWorld(GetWorld()))
	{
		if (GetNumPlayers() >= 2 || bDirectPairTestStarted)
		{
			ErrorMessage = TEXT("Direct pair test already has two players. Restart PIE to test again.");
		}
		return;
	}
	if (ErrorMessage.IsEmpty() && GetNetMode() == NM_ListenServer
		&& ListenGuestReconnectToken.IsValid()
		&& !IsListenReconnectRequest(Options))
	{
		ErrorMessage = TEXT("Listen match is reserved for its original guest");
		return;
	}

	if (!ErrorMessage.IsEmpty() || !IsArenaWorkerProcess())
	{
		return;
	}

	if (GetNumPlayers() >= 2)
	{
		ErrorMessage = TEXT("Arena worker already has two players");
		return;
	}

	if (!UsesStaticArenaHandoff())
	{
		return;
	}

	FOutlierArenaHandoffRequest Request;
	if (!OutlierArenaHandoff::TryParseOptions(Options, Request, ErrorMessage))
	{
		return;
	}
	if (IsArenaWorkerReconnectRequest(Request))
	{
		const bool bRoleStillConnected = Request.Role == EOutlierPlayerRole::Shooter
			? ArenaWorkerShooterController.IsValid()
			: ArenaWorkerPartnerController.IsValid();
		if (bRoleStillConnected)
		{
			ErrorMessage = TEXT("Arena player is already connected");
			return;
		}
	}

	if (const UOutlierArenaProcessSubsystem* ProcessSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierArenaProcessSubsystem>()
		: nullptr;
		ProcessSubsystem && !ProcessSubsystem->CanWorkerAcceptMatch(Request.MatchId))
	{
		ErrorMessage = TEXT("Arena worker is reserved for another match");
		return;
	}

	ArenaWorkerAdmission.CanAccept(Request, ErrorMessage);
}

FString AOutlierGameMode::InitNewPlayer(
	APlayerController* NewPlayerController,
	const FUniqueNetIdRepl& UniqueId,
	const FString& Options,
	const FString& Portal)
{
	FString ErrorMessage = Super::InitNewPlayer(
		NewPlayerController,
		UniqueId,
		Options,
		Portal);
	if (ErrorMessage.IsEmpty() && IsListenReconnectRequest(Options))
	{
		UOutlierLobbyIdentitySubsystem* Identity = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierLobbyIdentitySubsystem>() : nullptr;
		AOutlierPlayerState* State = NewPlayerController
			? NewPlayerController->GetPlayerState<AOutlierPlayerState>() : nullptr;
		if (!Identity || !State || !Identity->RebindPlayer(ListenGuestPlayerId, NewPlayerController))
		{
			return TEXT("Failed to restore listen guest identity");
		}
		State->SetPlayerRole(ListenGuestRole);
		State->SetPairId(ListenGuestPairId);
		return FString();
	}
	if (!ErrorMessage.IsEmpty() || !UsesStaticArenaHandoff())
	{
		return ErrorMessage;
	}

	FOutlierArenaHandoffRequest Request;
	if (!OutlierArenaHandoff::TryParseOptions(Options, Request, ErrorMessage)
		|| !ArenaWorkerAdmission.CanAccept(Request, ErrorMessage))
	{
		return ErrorMessage;
	}

	if (const UOutlierArenaProcessSubsystem* ProcessSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierArenaProcessSubsystem>()
		: nullptr;
		ProcessSubsystem && !ProcessSubsystem->CanWorkerAcceptMatch(Request.MatchId))
	{
		return TEXT("Arena worker is reserved for another match");
	}

	UOutlierLobbyIdentitySubsystem* Identity = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierLobbyIdentitySubsystem>()
		: nullptr;
	AOutlierPlayerState* PlayerState = NewPlayerController
		? NewPlayerController->GetPlayerState<AOutlierPlayerState>()
		: nullptr;
	if (!Identity || !PlayerState
		|| !Identity->RebindPlayer(Request.PlayerId, NewPlayerController))
	{
		return TEXT("Failed to restore arena player identity");
	}

	PlayerState->SetPlayerRole(Request.Role);
	PlayerState->SetPairId(0);
	if (!ArenaWorkerAdmission.Commit(Request, ErrorMessage))
	{
		Identity->UnregisterPlayer(NewPlayerController);
		return ErrorMessage;
	}

	if (Request.Role == EOutlierPlayerRole::Shooter)
	{
		ArenaWorkerShooterController = NewPlayerController;
	}
	else
	{
		ArenaWorkerPartnerController = NewPlayerController;
	}

	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaWorker] Admitted Match=%s Player=%s Role=%s"),
		*Request.MatchId.ToString(),
		*Request.PlayerId.ToString(),
		Request.Role == EOutlierPlayerRole::Shooter
			? TEXT("Shooter")
			: TEXT("Partner"));
	return FString();
}

void AOutlierGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	if (IsDirectPairTestWorld(GetWorld()))
	{
		// 테스트도 페어 생성이 Pawn을 소유한다. DefaultPawn/PlayerStartPIE를 먼저 만들지 않는다.
		return;
	}
	const AOutlierPlayerState* State = NewPlayer
		? NewPlayer->GetPlayerState<AOutlierPlayerState>() : nullptr;
	if (bListenGuestDisconnected && State
		&& State->GetTemporaryPlayerId() == ListenGuestPlayerId)
	{
		// 기존 Pawn을 스트리밍 ACK 뒤에 돌려주므로 기본 PlayerStart Spawn은 건너뛴다.
		return;
	}
	if (IsArenaWorkerProcess())
	{
		// StartMatchedPair에서 Pawn 생성과 Possess를 처리하므로 기본 Spawn은 생략.
		return;
	}

	Super::HandleStartingNewPlayer_Implementation(NewPlayer);
}

bool AOutlierGameMode::PreserveGameplayPawnForReconnect(APlayerController* PlayerController)
{
	// 리로드 중에는 이전 세대 Pawn을 보존하지 않는다. 새 Pawn은 Logout에서
	// PendingPossessions의 항목을 옮기므로 두 경로가 서로 덮어쓰지 않는다.
	if (!HasAuthority() || bArenaReloadInProgress || !PlayerController) return false;
	const AOutlierPlayerState* State = PlayerController->GetPlayerState<AOutlierPlayerState>();
	if (!State || !State->GetTemporaryPlayerId().IsValid()) return false;
	const FGuid PlayerId = State->GetTemporaryPlayerId();
	const bool bWorkerReconnect = IsArenaWorkerProcess() && bArenaWorkerPairStarted
		&& !bArenaWorkerMatchCompleting && ArenaWorkerAdmission.MatchId.IsValid()
		&& (PlayerController == ArenaWorkerShooterController.Get()
			|| PlayerController == ArenaWorkerPartnerController.Get());
	const bool bListenReconnect = GetNetMode() == NM_ListenServer && !bListenHostReturnRequested
		&& !PlayerController->IsLocalController() && ListenGuestReconnectToken.IsValid()
		&& PlayerId == ListenGuestPlayerId;
	if (!bWorkerReconnect && !bListenReconnect) return false;

	// 빙의 중인 적은 AI로 돌려보내고 원래 Partner를 보존한다.
	if (APartnerPlayerController* Partner = Cast<APartnerPlayerController>(PlayerController);
		Partner && Cast<AEnemyBase>(Partner->GetPawn()))
	{
		Partner->ReleaseEnemyPossessionForDisconnect();
	}
	AFirstPersonCharacter* Pawn = Cast<AFirstPersonCharacter>(PlayerController->GetPawn());
	if (!IsValid(Pawn) || Pawn->IsActorBeingDestroyed()) return false;
	if (AShooterCharacter* Shooter = Cast<AShooterCharacter>(Pawn))
	{
		Shooter->ClearInputIntent();
	}
	ArenaWorkerReconnectDamageStates.Add(PlayerId, Pawn->CanBeDamaged());
	Pawn->SetCanBeDamaged(false);
	PlayerController->UnPossess();
	if (bWorkerReconnect) ArenaWorkerReconnectPawns.Add(PlayerId, Pawn);
	else ListenGuestReconnectPawn = Pawn;
	return true;
}
void AOutlierGameMode::Logout(AController* Exiting)
{
	APlayerController* ExitingPlayer = Cast<APlayerController>(Exiting);
	if (ExitingPlayer && bArenaReloadInProgress && AwaitingArenaPlacementPossession.Contains(ExitingPlayer))
	{
		// 빙의 확인 단계에 끊겨도 기존 재접속 경로에 같은 Pawn을 돌려준다.
		if (APawn* Pawn = ExitingPlayer->GetPawn())
		{
			ExitingPlayer->UnPossess();
			PendingPossessions.Add(ExitingPlayer, Pawn);
		}
		AwaitingArenaPlacementPossession.Remove(ExitingPlayer);
		ConfirmedArenaPlacementPossession.Remove(ExitingPlayer);
		ArenaPlacementReleasePlayers.Remove(ExitingPlayer);
		AppliedArenaPlacementRelease.Remove(ExitingPlayer);
		bArenaPlacementReleaseSent = false;
	}
	ReadyArenaPlacementPlayers.Remove(ExitingPlayer);
	if (bPendingInitialIntro && (Exiting == InitialIntroShooter.Get() || Exiting == InitialIntroPartner.Get()))
	{
		// 연결이 끊긴 Controller의 늦은 ACK로 이번 라운드가 완료되지 않게 한다.
		bInitialIntroFailed = true;
		UE_LOG(LogTemp, Error, TEXT("[Cinematic] Initial Intro interrupted by disconnect: %s"), *GetNameSafe(Exiting));
	}
	CancelCheckpointRestartVoteForDisconnect(ExitingPlayer);
	CancelGameOverPendingForDisconnect(Exiting);
	// Frontend PC가 역할별 Gameplay PC로 교체될 때도 Logout이 호출된다. 실제 플레이 중인
	// 로컬 FirstPerson PC만 Host 이탈로 봐야 정상적인 Listen 시작을 세션 종료로 오인하지 않는다.
	const bool bListenHostLeaving = GetNetMode() == NM_ListenServer
		&& !bListenHostReturnRequested
		&& ExitingPlayer
		&& ExitingPlayer->IsLocalController()
		&& Cast<AFirstPersonPlayerController>(ExitingPlayer);
	FGuid ExitingArenaPlayerId;
	const bool bWaitForArenaWorkerReconnect = IsArenaWorkerProcess()
		&& bArenaWorkerPairStarted
		&& !bArenaWorkerMatchCompleting
		&& ExitingPlayer
		&& (ExitingPlayer == ArenaWorkerShooterController.Get()
			|| ExitingPlayer == ArenaWorkerPartnerController.Get())
		&& ArenaWorkerAdmission.MatchId.IsValid()
		&& (ExitingArenaPlayerId = ExitingPlayer->GetPlayerState<AOutlierPlayerState>()
			? ExitingPlayer->GetPlayerState<AOutlierPlayerState>()->GetTemporaryPlayerId()
			: FGuid()).IsValid();
	const AOutlierPlayerState* LeavingState = ExitingPlayer
		? ExitingPlayer->GetPlayerState<AOutlierPlayerState>() : nullptr;
	const bool bKeepListenGuest = GetNetMode() == NM_ListenServer
		&& !bListenHostReturnRequested && !bListenHostLeaving
		&& ListenGuestReconnectToken.IsValid() && LeavingState
		&& LeavingState->GetTemporaryPlayerId() == ListenGuestPlayerId;

	if (bArenaReloadInProgress && !bWaitForArenaWorkerReconnect && !bKeepListenGuest)
	{
		if (ExitingPlayer && (PendingGameplayUnloadPlayers.Contains(ExitingPlayer)
			|| PendingPossessions.Contains(ExitingPlayer)))
		{
			if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
				? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
				: nullptr)
			{
				ArenaSubsystem->FailGameplayReload(
					PendingGameplayGeneration,
					EOutlierGameplayReloadFailure::RequiredClientDisconnected);
			}
		}
	}
	if (bWaitForArenaWorkerReconnect)
	{
		// 시작된 Worker 매치는 좌석과 MatchId를 해제하지 않는다. 유예 시간 동안 같은 신원이
		// 돌아오면 새 Controller를 원래 Role에 다시 연결하고, 다른 참가자는 계속 거부한다.
		// 진행 정보와 Room 수명을 기록한 다음 Pawn을 분리한다. 순서를 바꾸면
		// Logout에서 사라지는 PlayerState 또는 Controller의 정보를 놓칠 수 있다.
		AOutlierPlayerState* ExitingPlayerState = ExitingPlayer->GetPlayerState<AOutlierPlayerState>();
		AOutlierPlayerState* RemainingPlayerState = ExitingPlayerState
			? FindPairPlayerState(
				ExitingPlayerState->GetPairId(),
				ExitingPlayerState->IsShooterPlayer()
					? EOutlierPlayerRole::Partner
					: EOutlierPlayerRole::Shooter)
			: nullptr;
		if (RemainingPlayerState && ExitingPlayerState->IsShooterPlayer())
		{
			// 진행 정보의 원본인 Shooter PS가 먼저 사라지는 경우 Partner PS를 임시 보관소로 쓴다.
			// 반대 순서는 살아 있는 Shooter PS가 이미 같은 정보를 가지고 있으므로 복사가 필요 없다.
			RemainingPlayerState->CopyReconnectGameplayStateFrom(*ExitingPlayerState);
		}
		if (AOutlierPlayerState* ProgressSource = RemainingPlayerState
			? RemainingPlayerState : ExitingPlayerState)
		{
			ArenaWorkerReconnectGameplayState = ProgressSource->CaptureReconnectGameplayState();
			bHasArenaWorkerReconnectGameplayState = true;
		}
		ArenaWorkerDisconnectedPlayerIds.Add(ExitingArenaPlayerId);
		if (URoomCombatSubsystem* Combat = GetWorld()->GetSubsystem<URoomCombatSubsystem>())
		{
			FRoomCombatReconnectContext Context;
			if (Combat->GetReconnectContext(Context))
			{
				ArenaWorkerDisconnectContexts.Add(ExitingArenaPlayerId, Context);
			}
		}
		if (TObjectPtr<APawn>* PendingPawn = PendingPossessions.Find(ExitingPlayer))
		{
			// 리로드 중 Pawn은 아직 Possess되지 않아 Controller Map에만 매달려 있다.
			// 이전 Controller가 파괴되기 전에 PlayerId 키로 옮겨둬야 재접속 PC에 다시 연결할 수 있다.
			ArenaWorkerReconnectPawns.Add(ExitingArenaPlayerId, *PendingPawn);
			PendingPossessions.Remove(ExitingPlayer);
		}
		else if (!bArenaReloadInProgress)
		{
			PreserveGameplayPawnForReconnect(ExitingPlayer);
		}
		PendingLocalPossessions.Remove(ExitingPlayer);
		// ClientUnloadRequestedAt.Remove(ExitingPlayer);
		// ClientLoadAuthorizedAt.Remove(ExitingPlayer);
	}
	if (bKeepListenGuest)
	{
		// 네트워크 장애는 게임 나가기와 다르다. Host의 진행 상태와 Guest Pawn을 보존하고
		// 새 Controller의 Room/WP 준비가 끝날 때까지 피해와 입력만 잠시 멈춘다.
		AOutlierPlayerState* HostState = FindPairPlayerState(ListenGuestPairId,
			ListenGuestRole == EOutlierPlayerRole::Shooter
				? EOutlierPlayerRole::Partner : EOutlierPlayerRole::Shooter);
		if (HostState && ListenGuestRole == EOutlierPlayerRole::Shooter)
		{
			HostState->CopyReconnectGameplayStateFrom(*LeavingState);
		}
		if (URoomCombatSubsystem* Combat = GetWorld()->GetSubsystem<URoomCombatSubsystem>())
		{
			FRoomCombatReconnectContext Context;
			if (Combat->GetReconnectContext(Context))
			{
				ArenaWorkerDisconnectContexts.Add(ListenGuestPlayerId, Context);
			}
		}
		// Reload 도중이면 새 Pawn이 Possess 대기 목록에 있고, 평소에는 기존 Pawn을 분리한다.
		if (TObjectPtr<APawn>* PendingPawn = PendingPossessions.Find(ExitingPlayer))
		{
			ListenGuestReconnectPawn = *PendingPawn;
			if (AFirstPersonCharacter* Character = Cast<AFirstPersonCharacter>(PendingPawn->Get()))
			{
				ArenaWorkerReconnectDamageStates.Add(ListenGuestPlayerId, Character->CanBeDamaged());
				Character->SetCanBeDamaged(false);
			}
			PendingPossessions.Remove(ExitingPlayer);
		}
		else if (!bArenaReloadInProgress)
		{
			PreserveGameplayPawnForReconnect(ExitingPlayer);
		}
		bListenGuestDisconnected = IsValid(ListenGuestReconnectPawn.Get());
		if (bListenGuestDisconnected) ScheduleArenaWorkerReconnectTimeout();
		// 이전 연결의 unload/possess ACK는 새 연결을 대신할 수 없다.
		PendingGameplayUnloadPlayers.Remove(ExitingPlayer);
		ReadyGameplayUnloadPlayers.Remove(ExitingPlayer);
		ReadyGameplayPossessPlayers.Remove(ExitingPlayer);
		OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ListenReconnect] Guest disconnected. PawnPreserved=%d"),
			bListenGuestDisconnected);
	}

	ArenaWorkerPlayers.Remove(ExitingPlayer);
	ArenaWorkerReadyPlayers.Remove(ExitingPlayer);

	if (UsesStaticArenaHandoff() && !bArenaWorkerPairStarted && Exiting)
	{
		if (AOutlierPlayerState* PlayerState =
			Exiting->GetPlayerState<AOutlierPlayerState>())
		{
			ArenaWorkerAdmission.Release(PlayerState->GetTemporaryPlayerId());
		}
	}

	if (ArenaWorkerShooterController.Get() == Exiting)
	{
		ArenaWorkerShooterController.Reset();
	}
	if (ArenaWorkerPartnerController.Get() == Exiting)
	{
		ArenaWorkerPartnerController.Reset();
	}

	if (Exiting && !bKeepListenGuest && !ArenaWorkerReconnectPawns.Contains(ExitingArenaPlayerId))
	{
		if (AShooterCharacter* ShooterCharacter = Cast<AShooterCharacter>(Exiting->GetPawn()))
		{
			ShooterCharacter->CleanupOwnedWeapons();
		}

		if (APartnerPlayerController* PartnerController = Cast<APartnerPlayerController>(Exiting))
		{
			if (AEnemyBase* EnemyPawn = Cast<AEnemyBase>(Exiting->GetPawn()))
			{
				// 캐시를 먼저 비워야 한다. 아래 Destroy()가 트리거하는 PawnPendingDestroy() 안전장치가
				// 이미 지워질 캐시된 Partner로 복원하려고 시도하는 걸 막기 위함.
				// AI에게 돌려주지 않고 바로 지우는 건, 일반 Shooter/Partner 로그아웃과 동일하게
				// 빙의 중이던 Pawn과 원래 Pawn이 둘 다 사라지는 쪽이 자연스럽다는 판단.
				APartnerCharacter* CachedPartner = PartnerController->ExtractCachedPartnerCharacterForLogout();

				EnemyPawn->ClearPossessedPlayerState();
				EnemyPawn->Destroy();

				if (CachedPartner)
				{
					CachedPartner->Destroy();
				}
			}
		}
	}

	if (Cast<AFrontendPlayerController>(Exiting))
	{
		if (UOutlierMatchmakingSubsystem* Matchmaking = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierMatchmakingSubsystem>()
			: nullptr)
		{
			Matchmaking->Cancel(Exiting);
		}
	}

	if (UOutlierLobbyIdentitySubsystem* Identity = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierLobbyIdentitySubsystem>()
		: nullptr)
	{
		Identity->UnregisterPlayer(Exiting);
	}

	if (bListenHostLeaving)
	{
		bListenHostReturnRequested = true;
		UE_LOG(LogTemp, Warning, TEXT("[Arena] Listen host left; returning the session to Title"));
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			if (AFirstPersonPlayerController* Guest = Cast<AFirstPersonPlayerController>(It->Get());
				Guest && !Guest->IsLocalController())
			{
				Guest->ClientPrepareForArenaExit();
			}
		}
		// Super::Logout이 연결을 정리하기 전에 호출해야 남아 있는 Remote PC에도
		// ReturnToMainMenu RPC를 보내고 Host 자신도 같은 흐름으로 Title에 돌아갈 수 있다.
		ReturnToMainMenuHost();
	}

	Super::Logout(Exiting);
	PendingReconnectContexts.Remove(ExitingPlayer);
	PendingReconnectRequestIds.Remove(ExitingPlayer);

	if (bListenHostLeaving)
	{
		return;
	}

	if (bWaitForArenaWorkerReconnect)
	{
		ScheduleArenaWorkerReconnectTimeout();
	}

	if (bArenaWorkerMatchCompleting
		&& !ArenaWorkerShooterController.IsValid()
		&& !ArenaWorkerPartnerController.IsValid())
	{
		RequestArenaWorkerExit();
	}
}


bool AOutlierGameMode::RespawnPairAtCheckpoint(AController* Controller)
{
	if (!HasAuthority() || !Controller || (!ShooterClass && !DefaultPawnClass) || !PartnerClass)
	{
		return false;
	}

	AOutlierPlayerState* TriggeringPlayerState = Controller->GetPlayerState<AOutlierPlayerState>();
	if (!TriggeringPlayerState)
	{
		return false;
	}

	AOutlierPlayerState* ShooterPlayerState = TriggeringPlayerState->IsShooterPlayer()
		? TriggeringPlayerState
		: FindPairPlayerState(TriggeringPlayerState->GetPairId(), EOutlierPlayerRole::Shooter);

	AOutlierPlayerState* PartnerPlayerState = TriggeringPlayerState->IsPartnerPlayer()
		? TriggeringPlayerState
		: FindPairPlayerState(TriggeringPlayerState->GetPairId(), EOutlierPlayerRole::Partner);

	if (!ShooterPlayerState)
	{
		ShooterPlayerState = TriggeringPlayerState;
	}

	FTransform SpawnTransform;
	FTransform PartnerSpawnTransform;

	if (ResolveCheckpointTransform(GetControllerFromPlayerState(ShooterPlayerState), SpawnTransform))
	{
		PartnerSpawnTransform = SpawnTransform;
		PartnerSpawnTransform.AddToTranslation(
			SpawnTransform.GetRotation().GetRightVector() * 150.0f
		);
	}
	else if (ResolveArenaSpawnTransforms(SpawnTransform, PartnerSpawnTransform))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[Respawn] Checkpoint missing. Fallback to arena start. Spawn=%s PartnerSpawn=%s"),
			*SpawnTransform.ToHumanReadableString(),
			*PartnerSpawnTransform.ToHumanReadableString());
	}
	else
	{
		AActor* PlayerStart = FindPlayerStart(Controller);
		SpawnTransform = PlayerStart
			? PlayerStart->GetActorTransform()
			: FTransform::Identity;

		PartnerSpawnTransform = SpawnTransform;
		PartnerSpawnTransform.AddToTranslation(
			SpawnTransform.GetRotation().GetRightVector() * 150.0f
		);

		UE_LOG(LogTemp, Warning,
			TEXT("[Respawn] Arena fallback failed. Fallback to FindPlayerStart. PlayerStart=%s Spawn=%s"),
			*GetNameSafe(PlayerStart),
			*SpawnTransform.ToHumanReadableString());
	}


	AShooterCharacter* OldShooter = ShooterPlayerState->GetShooterCharacter();
	APartnerCharacter* OldPartner = ShooterPlayerState->GetPartnerCharacter();

	if (!OldPartner && PartnerPlayerState)
	{
		OldPartner = PartnerPlayerState->GetPartnerCharacter();
	}

	// 직접 리스폰 호출도 GameOver 소유 정지를 먼저 해제한다. 실패는 기존 UI에서 재선택할 수 있다.
	if (GameOverWorldPause.IsActive() && !GameOverWorldPause.IsTransitioning()
		&& !BeginGameOverTransition())
	{
		return false;
	}
	ClearSettingsWorldPause();
	if (APartnerPlayerController* PartnerController = Cast<APartnerPlayerController>(GetControllerFromPlayerState(PartnerPlayerState)))
	{
		if (Cast<AEnemyBase>(PartnerController->GetPawn()))
		{
			PartnerController->ReleaseEnemyPossessionForCleanup();
		}
	}
	ResetRuntimeCombatStateForRespawn();

	ShooterPlayerState->SetShooterCharacter(nullptr);
	ShooterPlayerState->SetPartnerCharacter(nullptr);
	ShooterPlayerState->SetSuitDisabledByPartnerBoundary(false);

	if (PartnerPlayerState)
	{
		PartnerPlayerState->SetShooterCharacter(nullptr);
		PartnerPlayerState->SetPartnerCharacter(nullptr);
		PartnerPlayerState->SetSuitDisabledByPartnerBoundary(false);
	}

	if (UEnemyRoomSubsystem* EnemyRoomSubsystem = GetWorld()->GetSubsystem<UEnemyRoomSubsystem>())
	{
		EnemyRoomSubsystem->NotifyTargetActorRemoved(OldShooter);
		EnemyRoomSubsystem->NotifyTargetActorRemoved(OldPartner);
	}

	if (OldShooter)
	{
		OldShooter->CleanupOwnedWeapons();
		OldShooter->Destroy();
	}

	if (OldPartner)
	{
		OldPartner->Destroy();
	}

	AShooterCharacter* NewShooter = nullptr;
	if (ShooterClass)
	{
		NewShooter = GetWorld()->SpawnActor<AShooterCharacter>(ShooterClass, SpawnTransform);
	}
	else if (DefaultPawnClass)
	{
		NewShooter = Cast<AShooterCharacter>(
			GetWorld()->SpawnActor<APawn>(DefaultPawnClass, SpawnTransform)
		);
	}

	APartnerCharacter* NewPartner = PartnerClass
		? GetWorld()->SpawnActor<APartnerCharacter>(PartnerClass, PartnerSpawnTransform)
		: nullptr;
	if (!NewShooter || !NewPartner)
	{
		if (NewShooter)
		{
			NewShooter->Destroy();
		}
		if (NewPartner)
		{
			NewPartner->Destroy();
		}
		FailGameOverTransition();
		return true;
	}

	// 체크포인트 리스폰 지점의 바닥은 Arena 지형 레벨에 유지된다.
	NewShooter->ArmReloadShieldFillOnPossess();

	if (AController* ShooterController = GetControllerFromPlayerState(ShooterPlayerState))
	{
		if (NewShooter)
		{
			if (AFirstPersonPlayerController* FPC = Cast<AFirstPersonPlayerController>(ShooterController))
			{
				FPC->ArmDeathTransitionReleaseOnPossess();
			}
			ShooterController->Possess(NewShooter);
		}
	}

	if (AController* PartnerController = GetControllerFromPlayerState(PartnerPlayerState))
	{
		if (NewPartner)
		{
			if (AFirstPersonPlayerController* FPC = Cast<AFirstPersonPlayerController>(PartnerController))
			{
				FPC->ArmDeathTransitionReleaseOnPossess();
			}
			PartnerController->Possess(NewPartner);
		}
	}

	RegisterSpawnedPair(ShooterPlayerState, PartnerPlayerState, NewShooter, NewPartner);
	RestorePairLoadout(ShooterPlayerState, NewShooter, NewPartner);
	// GameOver Continue는 서브레벨 재로드 없이 리스폰하므로 Ready 콜백을 거치지 않는다.
	// 새 페어 연결과 장비 복원 뒤 기존 Volume의 누락된 RoomTag/입장 알림도 복구한다.
	RefreshRoomOverlapAssignments();
	FinishGameOverFlow();
	return true;
}

/*
void AOutlierGameMode::DebugReloadArena(AController* Requester)
{
	if (!Requester)
	{
		return;
	}

	AOutlierPlayerState* TriggeringPS = Requester->GetPlayerState<AOutlierPlayerState>();
	if (!TriggeringPS)
	{
		return;
	}

	const int32 PairId = TriggeringPS->GetPairId();

	AOutlierPlayerState* ShooterPS = TriggeringPS->IsShooterPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Shooter);
	AOutlierPlayerState* PartnerPS = TriggeringPS->IsPartnerPlayer()
		? TriggeringPS
		: FindPairPlayerState(PairId, EOutlierPlayerRole::Partner);
	if (!ShooterPS)
	{
		ShooterPS = TriggeringPS;
	}

	UE_LOG(LogTemp, Warning, TEXT("[DebugReload] DebugReloadArena PairId=%d ShooterPS=%s PartnerPS=%s"),
		PairId, *GetNameSafe(ShooterPS), *GetNameSafe(PartnerPS));

	//시작은 save 데이터 없이 start
	FTransform ShooterSpawn;
	FTransform PartnerSpawn;
	ResolveFallbackSpawnTransforms(Requester, ShooterSpawn, PartnerSpawn);

	ReloadArenaAndRespawnPair(ShooterPS, PartnerPS, ShooterSpawn, PartnerSpawn);
}
*/

bool AOutlierGameMode::ResolveArenaPlacementTargets(FName PresetId, const FOutlierCheckpointSnapshot* RestoreSnapshot,
	TArray<FArenaTransitionPlacementTarget>& OutTargets) const
{
	if (IsDirectPairTestWorld(GetWorld()))
	{
		OutTargets.Reset();
		return true;
	}

	FString PlacementError;
	if (OutlierArenaTransitionPlacement::ResolveTargets(GetDefault<UOutlierArenaSettings>()->TransitionPlacementBindings,
		PresetId, RestoreSnapshot, OutTargets, PlacementError))
	{
		return true;
	}

	UE_LOG(LogTemp, Error, TEXT("[ArenaPlacement][Server] ResolveFailed Preset=%s Checkpoint=%s SaveReason=%s Room=%s Reason=%s"),
		*PresetId.ToString(), RestoreSnapshot ? *RestoreSnapshot->CheckpointId.ToString() : TEXT("None"),
		RestoreSnapshot ? *UEnum::GetValueAsString(RestoreSnapshot->SaveReason) : TEXT("None"),
		RestoreSnapshot ? *RestoreSnapshot->RoomTag.ToString() : TEXT("None"), *PlacementError);
	return false;
}

bool AOutlierGameMode::ReloadArenaAndRespawnPair(
	AOutlierPlayerState* ShooterPlayerState,
	AOutlierPlayerState* PartnerPlayerState,
	const FTransform& ShooterSpawn,
	const FTransform& PartnerSpawn,
	bool bRestoreCheckpointSnapshot, int32 PresetNodeCount, TFunction<bool()> BeforeRespawn,
	TFunction<void()> ApplyRestore, FName PresetId, const FOutlierCheckpointSnapshot* RestoreSnapshot)
{
	if (!HasAuthority() || !ShooterPlayerState || !ShooterClass || !PartnerClass
		|| ShooterClass->HasAnyClassFlags(CLASS_Abstract) || PartnerClass->HasAnyClassFlags(CLASS_Abstract))
	{
		return false;
	}
	TArray<FArenaTransitionPlacementTarget> PlacementTargets;
	if (!ResolveArenaPlacementTargets(PresetId, RestoreSnapshot, PlacementTargets))
	{
		return false;
	}
	// 고정 지급은 프리셋 선택에만 적용한다. 이어하기는 저장 장비/슈트 상태를 그대로 복원한다.
	const bool bApplyPresetLoadout = !bRestoreCheckpointSnapshot && PresetNodeCount != INDEX_NONE;
	// 잘못된 프리셋 BP 설정은 기존 Pawn/월드/저장 상태를 변경하기 전에 거부한다.
	FOutlierLoadoutSnapshot FixedLoadout = ShooterPlayerState->GetLoadoutSnapshot();
	if (bApplyPresetLoadout && !BuildFixedRestoreLoadout(FixedLoadout))
	{
		return false;
	}

	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr;
	if (!ArenaSubsystem || bArenaReloadInProgress)
	{
		return false;
	}
	if (!ArenaSubsystem->IsGameplayLevelsReady() || !ArenaSubsystem->GetArenaLoadedLevel())
	{
		UE_LOG(LogTemp, Error, TEXT("[ReloadArenaAndRespawnPair] Gameplay levels are not ready"));
		return false;
	}
	const AController* InitialShooterController = GetControllerFromPlayerState(ShooterPlayerState);
	const AController* InitialPartnerController = GetControllerFromPlayerState(PartnerPlayerState);
	for (const AController* Controller : { InitialShooterController, InitialPartnerController })
	{
		const APlayerController* PlayerController = Cast<APlayerController>(Controller);
		if (!PlayerController || (!PlayerController->IsLocalController()
			&& !PlayerController->IsA<AFirstPersonPlayerController>()))
		{
			UE_LOG(LogTemp, Error,
				TEXT("[ArenaReload][Server] Reject remote PC without reload RPC: %s"),
				*GetNameSafe(PlayerController));
			return false;
		}
	}
	// 안내 큐의 완료/취소 콜백에서 Preset을 중첩 시작하지 않는다. 사전 거절은 기존 안내를 보존한다.
	if (bApplyPresetLoadout)
	{
		AOutlierWorldGuideManager* Guides = AOutlierWorldGuideManager::Find(GetWorld());
		if (Guides && !Guides->CanClearGuides()) return false;
	}
	const uint32 ReloadGeneration = ArenaSubsystem->ReserveGameplayGeneration();
	if (ReloadGeneration == 0)
	{
		UE_LOG(LogTemp, Error, TEXT("[ReloadArenaAndRespawnPair] Gameplay reload is already in progress"));
		return false;
	}
	if (BeforeRespawn && !BeforeRespawn())
	{
		ArenaSubsystem->CancelGameplayGeneration(ReloadGeneration);
		return false;
	}
	if (GameOverWorldPause.IsActive() && !GameOverWorldPause.IsTransitioning()
		&& !BeginGameOverTransition())
	{
		ArenaSubsystem->CancelGameplayGeneration(ReloadGeneration);
		return false;
	}

	// 1) 사전 거절은 여기까지다. 확정부터는 동일 세대의 실패 경로만 사용한다.
	ClearPendingPresetUpgradeUI();
	// PresetNodeCount는 프리셋 선택 경로만 전달한다. 일반 Continue/재접속은 UI를 예약하지 않는다.
	if (bApplyPresetLoadout)
	{
		ArmPresetUpgradeUI(ShooterPlayerState->GetPairId(), ReloadGeneration);
	}
	InvalidateDeveloperConvenienceSession();
	ResetArenaPlacementReadiness();
	ArenaPlacementSnapshot.Targets = MoveTemp(PlacementTargets);
	if (RestoreSnapshot)
	{
		ArenaPlacementSnapshot.CheckpointId = RestoreSnapshot->CheckpointId;
		ArenaPlacementSnapshot.SaveReason = FName(*UEnum::GetValueAsString(RestoreSnapshot->SaveReason));
		ArenaPlacementSnapshot.RoomTag = RestoreSnapshot->RoomTag;
	}
	PendingGameplayGeneration = ReloadGeneration;
	if (OUTLIER_LOG_ACTIVE(Core, LogTemp, Display))
	{
		UE_LOG(LogTemp, Display, TEXT("[ArenaPlacement][Server] Selected Gen=%u Preset=%s Checkpoint=%s SaveReason=%s Room=%s Targets=%d"),
			ReloadGeneration, *PresetId.ToString(),
			*ArenaPlacementSnapshot.CheckpointId.ToString(), *ArenaPlacementSnapshot.SaveReason.ToString(),
			*ArenaPlacementSnapshot.RoomTag.ToString(), ArenaPlacementSnapshot.Targets.Num());
		for (const FArenaTransitionPlacementTarget& Target : ArenaPlacementSnapshot.Targets)
		{
			UE_LOG(LogTemp, Display, TEXT("[ArenaPlacement][Server] SelectedTarget Gen=%u Level=%s Tag=%s"),
				ReloadGeneration, *Target.LevelPackage.ToString(), *Target.ActorTag.ToString());
		}
	}
	bArenaReloadInProgress = true;
	bClearPresetGuidesAfterReload = bApplyPresetLoadout;
	bPresetGuideCleanupDeferred = false;
	ArenaReloadStartedAt = FPlatformTime::Seconds();
	ArenaReloadLastProgressAt = ArenaReloadStartedAt;
	ArenaReloadLastRecoveryAt = ArenaReloadStartedAt;
	ArenaReloadRecoveryAttempts = 0;
	LastObservedReloadPhase = EOutlierGameplayReloadPhase::WaitingForUnload;
	EnsureArenaRecoveryWatchdog();
	if (!GameplayReadyHandle.IsValid())
	{
		GameplayReadyHandle = ArenaSubsystem->OnArenaGameplayReady.AddUObject(
			this, &AOutlierGameMode::HandleServerArenaGameplayReady);
		ArenaReloadStalledHandle = ArenaSubsystem->OnArenaGameplayReloadStalled.AddUObject(
			this, &AOutlierGameMode::HandleArenaGameplayReloadStalled);
		ArenaReloadResumedHandle = ArenaSubsystem->OnArenaGameplayReloadResumed.AddUObject(
			this, &AOutlierGameMode::HandleArenaGameplayReloadResumed);
		ArenaReloadFailedHandle = ArenaSubsystem->OnArenaGameplayReloadFailed.AddUObject(
			this, &AOutlierGameMode::HandleArenaGameplayReloadFailed);
	}
	if (!ArenaSubsystem->CommitGameplayGeneration(ReloadGeneration))
	{
		ArenaSubsystem->CancelGameplayGeneration(ReloadGeneration);
		if (bArenaReloadInProgress)
		{
			HandleArenaGameplayReloadFailed(ReloadGeneration, EOutlierGameplayReloadFailure::InvalidRuntime);
		}
		return true;
	}
	// 이전 수명을 닫은 뒤 저장 상태를 적용한다. 새 Pawn/배치 Actor는 복원된 값만 읽는다.
	if (ApplyRestore)
	{
		ApplyRestore();
	}
	// 복원 중 delegate가 현재 리로드를 종료했다면 새 페어 생성으로 이어가지 않는다.
	if (!bArenaReloadInProgress || PendingGameplayGeneration != ReloadGeneration
		|| ArenaSubsystem->GetGameplayReloadPhase() != EOutlierGameplayReloadPhase::WaitingForUnload)
	{
		return true;
	}
	if (bApplyPresetLoadout)
	{
		// 프리셋은 기존 근접무기를 보존하고 고정 장비와 슈트를 지급한다.
		ShooterPlayerState->SetLoadoutSnapshot(FixedLoadout);
		ShooterPlayerState->SetAcquiredSuit(true);
		if (PartnerPlayerState)
		{
			PartnerPlayerState->SetAcquiredSuit(true);
		}
	}
	ClearSettingsWorldPause();
	// 모든 사전 검증을 통과한 뒤에만 프리셋 진행을 소비한다. 복구 가능한 실패는 기존 노드를 유지한다.
	if (PresetNodeCount != INDEX_NONE)
	{
		FlushUpgradeNodesForPair(ShooterPlayerState, PresetNodeCount);
	}
	PendingGameplayGeneration = ReloadGeneration;
	bResumeRoomPhasesAfterReload = bRestoreCheckpointSnapshot;
	// 2) 기존 페어 정리 (RespawnPairAtCheckpoint와 동일). 파트너가 적 빙의 중이면 먼저 해제.
	AShooterCharacter* OldShooter = ShooterPlayerState->GetShooterCharacter();
	APartnerCharacter* OldPartner = ShooterPlayerState->GetPartnerCharacter();
	if (!OldPartner && PartnerPlayerState)
	{
		OldPartner = PartnerPlayerState->GetPartnerCharacter();
	}

	if (APartnerPlayerController* PartnerPC = Cast<APartnerPlayerController>(GetControllerFromPlayerState(PartnerPlayerState)))
	{
		if (Cast<AEnemyBase>(PartnerPC->GetPawn()))
		{
			PartnerPC->ReleaseEnemyPossessionForCleanup();
		}
	}

	// 기존 Pawn은 곧 파괴되지만, 활성 Ability가 파괴 과정에서 후속 이벤트를 만들지 않도록
	// 서버에서 먼저 취소한다. 새 Pawn은 새 ASC를 가지므로 쿨다운과 일시 효과도 이어지지 않는다.
	if (OldShooter && OldShooter->GetAbilitySystemComponent())
	{
		OldShooter->GetAbilitySystemComponent()->CancelAllAbilities();
	}
	if (OldPartner && OldPartner->GetAbilitySystemComponent())
	{
		OldPartner->GetAbilitySystemComponent()->CancelAllAbilities();
	}

	ShooterPlayerState->SetShooterCharacter(nullptr);
	ShooterPlayerState->SetPartnerCharacter(nullptr);
	ShooterPlayerState->SetSuitDisabledByPartnerBoundary(false);
	if (PartnerPlayerState)
	{
		PartnerPlayerState->SetShooterCharacter(nullptr);
		PartnerPlayerState->SetPartnerCharacter(nullptr);
		PartnerPlayerState->SetSuitDisabledByPartnerBoundary(false);
	}

	if (OldShooter)
	{
		OldShooter->CleanupOwnedWeapons();
		OldShooter->Destroy();
	}
	if (OldPartner)
	{
		OldPartner->Destroy();
	}

	AShooterCharacter* NewShooter = ShooterClass
		? GetWorld()->SpawnActor<AShooterCharacter>(ShooterClass, ShooterSpawn)
		: nullptr;
	APartnerCharacter* NewPartner = PartnerClass
		? GetWorld()->SpawnActor<APartnerCharacter>(PartnerClass, PartnerSpawn)
		: nullptr;
	if (!NewShooter || !NewPartner)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ReloadArenaAndRespawnPair] Failed to spawn pair Shooter=%s Partner=%s"),
			*GetNameSafe(NewShooter),
			*GetNameSafe(NewPartner));
		if (NewShooter)
		{
			NewShooter->Destroy();
		}
		if (NewPartner)
		{
			NewPartner->Destroy();
		}
		// 기존 Pawn을 정리한 뒤의 실패는 투표 거절로 되돌릴 수 없다.
		// 이 Generation을 실패로 고정하고 환경별 fail-closed 종료 경로로 보낸다.
		ArenaSubsystem->FailGameplayReload(ReloadGeneration, EOutlierGameplayReloadFailure::InvalidRuntime);
		return true;
	}

	// 업그레이드는 뒤의 Possess에서 PS 연결 후 투영되므로 그 시점의 최대치로 쉴드를 채운다.
	NewShooter->ArmReloadShieldFillOnPossess();

	// 새 Shooter가 리로드 중 바닥 충돌을 잠시 잃어도 생성 직후 1초간 낙하하지 않게 한다.
	// MovementMode는 복제되므로 원격 소유 클라이언트에도 같은 보호가 적용된다.
	if (UCharacterMovementComponent* Movement = NewShooter->GetCharacterMovement())
	{
		const EMovementMode OriginalMode = Movement->MovementMode;
		const uint8 OriginalCustomMode = Movement->CustomMovementMode;
		if (OriginalMode != MOVE_None && OriginalMode != MOVE_Flying)
		{
			Movement->SetMovementMode(MOVE_Flying);
			FTimerHandle GravityGraceTimer;
			GetWorldTimerManager().SetTimer(
				GravityGraceTimer,
				FTimerDelegate::CreateWeakLambda(NewShooter,
					[WeakShooter = TWeakObjectPtr<AShooterCharacter>(NewShooter), OriginalMode, OriginalCustomMode]()
					{
						AShooterCharacter* Shooter = WeakShooter.Get();
						UCharacterMovementComponent* ShooterMovement = Shooter
							? Shooter->GetCharacterMovement() : nullptr;
						if (ShooterMovement && ShooterMovement->MovementMode == MOVE_Flying)
						{
							ShooterMovement->SetMovementMode(OriginalMode, OriginalCustomMode);
						}
					}),
				1.0f, false);
		}
	}

	// 고정 바닥은 재로드하지 않는 Arena 지형 레벨에 있다. Possess는 설정된 게임플레이
	// 서브레벨의 로드와 클라이언트 가시화가 끝날 때까지 아래에서 보류한다.

	RegisterSpawnedPair(ShooterPlayerState, PartnerPlayerState, NewShooter, NewPartner);
	RestorePairLoadout(
		ShooterPlayerState,
		NewShooter,
		NewPartner,
		bRestoreCheckpointSnapshot);
	// 프리셋 고정 지급 실패를 성공한 로드로 진행시키지 않는다.
	const UShooterInventoryComponent* RestoredInventory = NewShooter->GetInventoryComponent();
	const AWeaponBase* RestoredRifle = RestoredInventory
		? RestoredInventory->GetWeaponInSlot(EWeaponSlot::Primary) : nullptr;
	const AWeaponBase* RestoredPistol = RestoredInventory
		? RestoredInventory->GetWeaponInSlot(EWeaponSlot::Secondary) : nullptr;
	const AWeaponBase* RestoredPartnerPistol = NewPartner->GetCurrentWeapon();
	const ALaserWeapon* RestoredPartnerLaser = NewPartner->GetLaserWeapon();
	if (bApplyPresetLoadout && (NewShooter->GetAppliedPresentation() != EShooterPresentation::Suit
		|| !RestoredRifle || RestoredRifle->GetClass() != RestoreRifleClass.Get()
		|| !RestoredPistol || RestoredPistol->GetClass() != RestorePistolClass.Get()
		|| NewShooter->GetCurrentWeapon() != RestoredRifle
		|| !RestoredPartnerPistol || RestoredPartnerPistol->GetClass() != FixedLoadout.PartnerPistolClass.Get()
		|| !RestoredPartnerLaser || RestoredPartnerLaser->GetClass() != FixedLoadout.PartnerLaserClass.Get()))
	{
		UE_LOG(LogTemp, Error, TEXT("[FixedLoadout] Required suit/weapon restoration failed; aborting Generation=%u"), ReloadGeneration);
		NewShooter->CleanupOwnedWeapons();
		NewShooter->Destroy();
		NewPartner->Destroy();
		ArenaSubsystem->FailGameplayReload(ReloadGeneration, EOutlierGameplayReloadFailure::InvalidRuntime);
		return true;
	}
	if (bRestoreCheckpointSnapshot)
	{
		if (UOutlierAbilitySystemComponent* ShooterASC = NewShooter->GetOutlierAbilitySystemComponent())
		{
			ShooterASC->RestoreHealthToMax();
		}
		if (UOutlierAbilitySystemComponent* PartnerASC = NewPartner->GetOutlierAbilitySystemComponent())
		{
			PartnerASC->RestoreHealthToMax();
		}
	}
	else if (UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>()
		: nullptr)
	{
		// 프리셋/디버그 재로드는 새 진행이다. 설정된 서브레벨의 새 액터가 이전 판의
		// 문/노드/전투 완료, 파괴 터렛, 체크포인트 저장 상태를 읽지 않게 먼저 비운다.
		// 체크포인트 저장 상태가 남으면 Level1 문처럼 저장 완료 통지를 기다리는 진행이 멈춘다.
		SaveSubsystem->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
		SaveSubsystem->RestoreCurrentRoomPhaseProgress(TMap<FGameplayTag, FOutlierRoomPhaseProgress>());
		SaveSubsystem->RestoreCurrentDestroyedTurretIds(TSet<FName>());
		SaveSubsystem->ResetCommittedCheckpointIds();
	}

	// 4) Possess는 설정된 게임플레이 서브레벨이 다시 표시된 뒤에 진행한다.
	AController* ShooterController = GetControllerFromPlayerState(ShooterPlayerState);
	AController* PartnerController = GetControllerFromPlayerState(PartnerPlayerState);

	bServerArenaReloadReady = false;
	PendingGameplayUnloadPlayers.Reset();
	ReadyGameplayUnloadPlayers.Reset();
	ReadyGameplayPossessPlayers.Reset();
	// ClientUnloadRequestedAt.Reset();
	// ClientLoadAuthorizedAt.Reset();
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReload][Server] Gen=%u Begin Mode=%s ShooterPC=%s PartnerPC=%s"),
		ReloadGeneration, GetNetMode() == NM_ListenServer ? TEXT("Listen") : TEXT("Worker"),
		*GetNameSafe(ShooterController), *GetNameSafe(PartnerController));

	// 원격 클라이언트가 RPC를 받고 언로드하기 전에 서버의 옛 서브레벨 가시성을 내린다.
	// 그 사이 옛 배치 액터가 복제되어 채널이 닫히는 경합을 막기 위한 순서다.

	if (APlayerController* PC = Cast<APlayerController>(ShooterController))
	{
		if (PC->IsLocalController())
		{
			PendingLocalPossessions.Add(PC, NewShooter);
		}
		else
		{
			PendingPossessions.Add(PC, NewShooter);
			if (AFirstPersonPlayerController* FPC = Cast<AFirstPersonPlayerController>(PC))
			{
				ArenaSubsystem->SuspendGameplayVisibilityForConnection(FPC);
				PendingGameplayUnloadPlayers.Add(PC);
				// ClientUnloadRequestedAt.Add(PC, FPlatformTime::Seconds());
				OUTLIER_LOG(Core, LogTemp, Display,
					TEXT("[ArenaReload][Server] Gen=%u ClientUnloadRPC PC=%s Spawn=%s"),
					ReloadGeneration, *GetNameSafe(PC), *ShooterSpawn.GetLocation().ToString());
				FPC->ClientArenaGameplayReload(ReloadGeneration, ShooterSpawn.GetLocation());
			}
		}
	}

	if (APlayerController* PC = Cast<APlayerController>(PartnerController))
	{
		if (PC->IsLocalController())
		{
			PendingLocalPossessions.Add(PC, NewPartner);
		}
		else
		{
			PendingPossessions.Add(PC, NewPartner);
			if (AFirstPersonPlayerController* FPC = Cast<AFirstPersonPlayerController>(PC))
			{
				ArenaSubsystem->SuspendGameplayVisibilityForConnection(FPC);
				PendingGameplayUnloadPlayers.Add(PC);
				// ClientUnloadRequestedAt.Add(PC, FPlatformTime::Seconds());
				OUTLIER_LOG(Core, LogTemp, Display,
					TEXT("[ArenaReload][Server] Gen=%u ClientUnloadRPC PC=%s Spawn=%s"),
					ReloadGeneration, *GetNameSafe(PC), *PartnerSpawn.GetLocation().ToString());
				FPC->ClientArenaGameplayReload(ReloadGeneration, PartnerSpawn.GetLocation());
			}
		}
	}

	// 5) PS 복원 상태를 동기화하고 서버측 스트리밍 리로드를 시작한다.
	// 이어하기는 복원된 PS, Preset은 유지된 PS를 주입한다. 새 배치 슈트는 저장 스냅샷을 읽지 않는다.
	if (UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr)
	{
		SaveSubsystem->SyncCurrentSuitState(ShooterPlayerState);
		SaveSubsystem->SyncCurrentLoadoutState(ShooterPlayerState);
	}
	if (!ArenaSubsystem->ReloadGameplayLevels(
		ReloadGeneration, PendingGameplayUnloadPlayers.Num() > 0))
	{
		UE_LOG(LogTemp, Error, TEXT("[ReloadArenaAndRespawnPair] Failed to start Generation=%u"), ReloadGeneration);
		ArenaSubsystem->FailGameplayReload(
			ReloadGeneration, EOutlierGameplayReloadFailure::InvalidRuntime);
	}

	return true;
}

void AOutlierGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);
	if (IsDirectPairTestWorld(GetWorld()))
	{
		DirectPairTestPlayers.AddUnique(NewPlayer);
		if (DirectPairTestPlayers.Num() == 2)
		{
			GetWorldTimerManager().SetTimerForNextTick(this, &AOutlierGameMode::TryStartDirectPairTest);
		}
		return;
	}
	const AOutlierPlayerState* State = NewPlayer
		? NewPlayer->GetPlayerState<AOutlierPlayerState>() : nullptr;
	if (bListenGuestDisconnected && State
		&& State->GetTemporaryPlayerId() == ListenGuestPlayerId)
	{
		TryResumeListenGuestAfterReconnect(NewPlayer);
		return;
	}

	if (Cast<AFrontendPlayerController>(NewPlayer))
	{
		if (UOutlierLobbyIdentitySubsystem* Identity = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierLobbyIdentitySubsystem>()
			: nullptr)
		{
			Identity->RegisterPlayer(NewPlayer);
		}
	}

	if (!IsArenaWorkerProcess())
	{
		return;
	}
	if (bArenaWorkerPairStarted)
	{
		TryResumeArenaWorkerAfterReconnect(NewPlayer);
		return;
	}

	if (UsesStaticArenaHandoff())
	{
		if (ArenaWorkerAdmission.IsReady()
			&& ArenaWorkerShooterController.IsValid()
			&& ArenaWorkerPartnerController.IsValid()
			&& !bArenaWorkerPairStartScheduled)
		{
			// 두 번째 PostLogin이 끝난 뒤 페어 셋업을 시작한다.
			ScheduleArenaWorkerPairSetup();
		}
		return;
	}

	ArenaWorkerPlayers.AddUnique(NewPlayer);
	ArenaWorkerPlayers.RemoveAll([](const TWeakObjectPtr<APlayerController>& Player)
	{
		return !Player.IsValid();
	});

	if (ArenaWorkerPlayers.Num() == 2
		&& !bArenaWorkerPairStartScheduled)
	{
		// 두 번째 PostLogin이 완전히 끝난 뒤 페어 셋업이 시작되도록 다음 틱까지 지연.
		ScheduleArenaWorkerPairSetup();
	}
}

void AOutlierGameMode::TryStartArenaWorkerPair()
{
	bArenaWorkerPairStartScheduled = false;

	if (UsesStaticArenaHandoff())
	{
		APlayerController* ShooterController = ArenaWorkerShooterController.Get();
		APlayerController* PartnerController = ArenaWorkerPartnerController.Get();
		if (bArenaWorkerPairStarted
			|| !ArenaWorkerAdmission.IsReady()
			|| !ShooterController
			|| !PartnerController)
		{
			return;
		}

		const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
		bool bHasSaveContext = false;
		if (const UOutlierArenaProcessSubsystem* Process = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierArenaProcessSubsystem>() : nullptr)
		{
			FOutlierMatchSaveContext Context;
			if (Process->TryGetAssignedSaveContext(ArenaWorkerAdmission.MatchId, Context))
			{
				SetMatchSaveContext(Context);
				bHasSaveContext = true;
			}
		}
		if (Settings && Settings->bUseProcessManager && !bHasSaveContext)
		{
			UE_LOG(LogTemp, Error, TEXT("[Checkpoint] Worker assignment has no save context"));
			BeginArenaWorkerReleaseShutdown();
			return;
		}
		bArenaWorkerPairStarted = true;
		ArenaWorkerAdmission.bPairStarted = true;

		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaWorker] Preparing assigned pair Match=%s"),
			*ArenaWorkerAdmission.MatchId.ToString());
		StartMatchedPair(
			ShooterController,
			PartnerController,
			/*PairId=*/0,
			EOutlierPlayerRole::Shooter,
			EOutlierPlayerRole::Partner);
		return;
	}

	ArenaWorkerPlayers.RemoveAll([](const TWeakObjectPtr<APlayerController>& Player)
	{
		return !Player.IsValid();
	});

	if (bArenaWorkerPairStarted || ArenaWorkerPlayers.Num() != 2)
	{
		return;
	}

	APlayerController* ShooterController = ArenaWorkerPlayers[0].Get();
	APlayerController* PartnerController = ArenaWorkerPlayers[1].Get();
	if (!ShooterController || !PartnerController)
	{
		return;
	}

	bArenaWorkerPairStarted = true;
	ArenaWorkerPlayers.Reset();

	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaWorker] Starting direct-connect pair"));
	StartMatchedPair(
		ShooterController,
		PartnerController,
		/*PairId=*/0,
		EOutlierPlayerRole::Shooter,
		EOutlierPlayerRole::Partner);
}

void AOutlierGameMode::ScheduleArenaWorkerGameplayStart()
{
	if (bPendingInitialIntro)
	{
		TryStartInitialIntro();
		return;
	}
	if (bArenaWorkerGameplayStartScheduled || bArenaWorkerGameplayStarted)
	{
		return;
	}

	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const float StartDelay = Settings
		? FMath::Max(Settings->ArenaMatchStartDelaySeconds, 0.0f)
		: 1.0f;
	bArenaWorkerGameplayStartScheduled = true;
	ArenaWorkerGameplayStartTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &AOutlierGameMode::HandleArenaWorkerGameplayStartTick),
		StartDelay);
}

bool AOutlierGameMode::HandleArenaWorkerGameplayStartTick(float DeltaTime)
{
	(void)DeltaTime;
	ArenaWorkerGameplayStartTickerHandle.Reset();
	bArenaWorkerGameplayStartScheduled = false;
	StartArenaWorkerGameplay();
	return false;
}

void AOutlierGameMode::StartArenaWorkerGameplay()
{
	APlayerController* ShooterController = ArenaWorkerShooterController.Get();
	APlayerController* PartnerController = ArenaWorkerPartnerController.Get();
	if (bArenaWorkerGameplayStarted
		|| bPendingInitialIntro
		|| bArenaReloadInProgress
		|| !bArenaWorkerPairStarted
		|| !ShooterController
		|| !PartnerController
		|| !ArenaWorkerReadyPlayers.Contains(ShooterController)
		|| !ArenaWorkerReadyPlayers.Contains(PartnerController))
	{
		return;
	}

	bArenaWorkerGameplayStarted = true;
	ClearArenaWorkerWorldPause();
	ReleaseInitialIntroInput();
	if (bResumeRoomPhasesAfterReload)
	{
		bResumeRoomPhasesAfterReload = false;
		if (URoomCombatSubsystem* Combat = GetWorld()->GetSubsystem<URoomCombatSubsystem>())
		{
			Combat->ResumeRestoredAutomaticPhases();
		}
	}

	if (UsesStaticArenaHandoff())
	{
		if (UOutlierArenaProcessSubsystem* ProcessSubsystem = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierArenaProcessSubsystem>()
			: nullptr)
		{
			ProcessSubsystem->NotifyWorkerInMatch(ArenaWorkerAdmission.MatchId);
		}
	}

	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaWorker] Both clients are ready. Gameplay started"));
	BroadcastPairGameplayReadyIfReady();
}

void AOutlierGameMode::RequestArenaWorkerExit()
{
	if (bArenaWorkerExitRequested
		|| !bArenaWorkerMatchCompleting
		|| !IsArenaWorkerProcess()
		|| !IsRunningDedicatedServer())
	{
		return;
	}

	bArenaWorkerExitRequested = true;
	GetWorldTimerManager().ClearTimer(ArenaWorkerExitTimerHandle);
	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaReturn] Arena Worker exit requested"));
	RequestEngineExit(TEXT("Outlier Arena Worker lifecycle completed"));
}

bool AOutlierGameMode::IsArenaWorkerReconnectRequest(
	const FOutlierArenaHandoffRequest& Request) const
{
	return IsArenaWorkerProcess() && ArenaWorkerAdmission.IsReconnect(Request);
}

bool AOutlierGameMode::IsListenReconnectRequest(const FString& Options) const
{
	// 끊긴 Guest 자리만 예약한다. 토큰이 맞아도 기존 Controller가 남아 있으면 중복 접속이다.
	if (GetNetMode() != NM_ListenServer
		|| !bListenGuestDisconnected
		|| !ListenGuestReconnectToken.IsValid() || !IsValid(ListenGuestReconnectPawn.Get()))
	{
		return false;
	}
	FGuid RequestedToken;
	if (!FGuid::Parse(UGameplayStatics::ParseOption(Options, TEXT("ListenReconnect")), RequestedToken)
		|| RequestedToken != ListenGuestReconnectToken)
	{
		return false;
	}
	const UOutlierLobbyIdentitySubsystem* Identity = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierLobbyIdentitySubsystem>() : nullptr;
	return !Identity || !Identity->FindPlayer(ListenGuestPlayerId);
}

void AOutlierGameMode::TryResumeListenGuestAfterReconnect(APlayerController* ReconnectedPlayer)
{
	AOutlierPlayerState* GuestState = ReconnectedPlayer
		? ReconnectedPlayer->GetPlayerState<AOutlierPlayerState>() : nullptr;
	AOutlierPlayerState* HostState = FindPairPlayerState(ListenGuestPairId,
		ListenGuestRole == EOutlierPlayerRole::Shooter
			? EOutlierPlayerRole::Partner : EOutlierPlayerRole::Shooter);
	APawn* GuestPawn = ListenGuestReconnectPawn.Get();
	AController* HostController = GetControllerFromPlayerState(HostState);
	AFirstPersonCharacter* HostPawn = Cast<AFirstPersonCharacter>(
		HostController ? HostController->GetPawn() : nullptr);
	if (!GuestState || !HostState || !IsValid(GuestPawn))
	{
		UE_LOG(LogTemp, Error, TEXT("[ListenReconnect] Guest join deferred: Pair or Pawn unavailable"));
		return;
	}
	if (!bArenaReloadInProgress
		&& !PrepareReconnectPawn(ReconnectedPlayer, GuestPawn, HostPawn))
	{
		UE_LOG(LogTemp, Error, TEXT("[ListenReconnect] Guest join deferred: no safe Room destination"));
		return;
	}

	// 새 PlayerState와 보존한 Pawn을 다시 묶은 후에 클라이언트 스트리밍을 요청한다.
	// Reload 중에는 클라이언트 ACK 때 Room을 판정하므로 여기서 미리 이동시키지 않는다.
	GuestState->CopyReconnectGameplayStateFrom(*HostState);
	AShooterCharacter* Shooter = ListenGuestRole == EOutlierPlayerRole::Shooter
		? Cast<AShooterCharacter>(GuestPawn) : HostState->GetShooterCharacter();
	APartnerCharacter* Partner = ListenGuestRole == EOutlierPlayerRole::Partner
		? Cast<APartnerCharacter>(GuestPawn) : HostState->GetPartnerCharacter();
	RegisterSpawnedPair(ListenGuestRole == EOutlierPlayerRole::Shooter ? GuestState : HostState,
		ListenGuestRole == EOutlierPlayerRole::Partner ? GuestState : HostState, Shooter, Partner);
	PendingPossessions.Add(ReconnectedPlayer, GuestPawn);
	if (AFirstPersonPlayerController* GuestController = Cast<AFirstPersonPlayerController>(ReconnectedPlayer))
	{
		GuestController->ClientConfigureListenReconnect(ListenGuestReconnectToken);
		if (bArenaReloadInProgress)
		{
			// Reload 중 사라진 Controller를 unload 집계에서 빼고 새 연결을 등록한다.
			// Possess ACK에서는 그 시점의 Room을 다시 검사한다.
			for (auto It = PendingGameplayUnloadPlayers.CreateIterator(); It; ++It)
			{
				if (!It->IsValid())
				{
					It.RemoveCurrent();
				}
			}
			for (auto It = ReadyGameplayUnloadPlayers.CreateIterator(); It; ++It)
			{
				if (!It->IsValid())
				{
					It.RemoveCurrent();
				}
			}
			PendingReconnectContexts.Add(ReconnectedPlayer, FRoomCombatReconnectContext());
			PendingGameplayUnloadPlayers.Add(ReconnectedPlayer);
			GuestController->ClientArenaGameplayReload(PendingGameplayGeneration,
				GuestPawn->GetActorLocation());
		}
		else
		{
			const uint32 RequestId = ++NextReconnectRequestId;
			PendingReconnectRequestIds.Add(ReconnectedPlayer, RequestId);
			GuestController->ClientArenaLoad(GuestPawn->GetActorLocation(), RequestId,
				GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()->GetGameplayGeneration());
		}
	}
	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ListenReconnect] Guest accepted; waiting for Room streaming ACK"));
}

void AOutlierGameMode::ClearListenReconnectPawn()
{
	if (IsValid(ListenGuestReconnectPawn.Get()) && !ListenGuestReconnectPawn->GetController())
	{
		ListenGuestReconnectPawn->Destroy();
	}
	ListenGuestReconnectPawn = nullptr;
	bListenGuestDisconnected = false;
	ArenaWorkerDisconnectContexts.Remove(ListenGuestPlayerId);
	ArenaWorkerReconnectDamageStates.Remove(ListenGuestPlayerId);
	ListenGuestReconnectToken.Invalidate();
	ListenGuestPlayerId.Invalidate();
}

void AOutlierGameMode::ScheduleArenaWorkerReconnectTimeout()
{
	// 두 번째 이탈이나 반복 통보로 유예를 연장하지 않는다. 기존 타이머가 있으면 최초 마감을 유지한다.
	if (bArenaWorkerMatchCompleting || bArenaRecoveryEnding || ArenaReconnectDeadline > 0.0)
	{
		return;
	}

	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const float GraceSeconds = Settings
		? FMath::Max(Settings->ArenaWorkerReconnectGraceSeconds, 1.0f)
		: 30.0f;
	ArenaReconnectDeadline = FPlatformTime::Seconds() + GraceSeconds;
	EnsureArenaRecoveryWatchdog();
	UE_LOG(LogTemp, Warning,
		TEXT("[ArenaWorker] Player disconnected; waiting %.1f seconds for reconnect Match=%s"),
		GraceSeconds,
		*ArenaWorkerAdmission.MatchId.ToString());
}

void AOutlierGameMode::HandleArenaWorkerReconnectTimeout()
{
	if (ArenaWorkerShooterController.IsValid()
		&& ArenaWorkerPartnerController.IsValid()
		&& ArenaWorkerDisconnectedPlayerIds.IsEmpty()
		&& PendingReconnectContexts.IsEmpty())
	{
		return;
	}

	UE_LOG(LogTemp, Error,
		TEXT("[ArenaWorker] Reconnect grace expired; releasing Match=%s"),
		*ArenaWorkerAdmission.MatchId.ToString());
	if (bArenaReloadInProgress)
	{
		if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
			? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
			: nullptr)
		{
			ArenaSubsystem->FailGameplayReload(
				PendingGameplayGeneration,
				EOutlierGameplayReloadFailure::RequiredClientDisconnected);
		}
	}
	if (!bArenaWorkerMatchCompleting)
	{
		BeginArenaWorkerReleaseShutdown();
	}
}

bool AOutlierGameMode::PrepareReconnectPawn(
	APlayerController* PlayerController, APawn* Pawn, AFirstPersonCharacter* Anchor)
{
	// 서버의 현재 차단 Room이 있으면 그 안으로 합류시킨 뒤 클라이언트 로드를 요청한다.
	// 끊긴 사이 이전 Room이 사라졌다면 옛 좌표를 쓰지 않고 Arena 시작점으로 돌린다.
	AFirstPersonCharacter* Player = Cast<AFirstPersonCharacter>(Pawn);
	URoomCombatSubsystem* Combat = GetWorld()
		? GetWorld()->GetSubsystem<URoomCombatSubsystem>() : nullptr;
	if (!PlayerController || !IsValid(Player) || !Combat)
	{
		return false;
	}
	FRoomCombatReconnectContext Context;
	if (Combat->GetReconnectContext(Context))
	{
		if (!Combat->TryPlaceReconnectingPlayer(Player, Anchor, Context))
		{
			return false;
		}
	}
	else if (const AOutlierPlayerState* State = PlayerController->GetPlayerState<AOutlierPlayerState>())
	{
		const FRoomCombatReconnectContext* OldContext =
			ArenaWorkerDisconnectContexts.Find(State->GetTemporaryPlayerId());
		if (OldContext && (!Combat->IsRoomRegistered(OldContext->RoomTag)
			|| Combat->GetRoomState(OldContext->RoomTag) == ERoomCombatState::Dormant)
			&& !MoveReconnectPawnToFallback(PlayerController, Player))
		{
			return false;
		}
	}
	PendingReconnectContexts.Add(PlayerController, Context);
	return true;
}

bool AOutlierGameMode::ValidateReconnectPawn(
	APlayerController* PlayerController, APawn* Pawn)
{
	// 클라이언트가 로딩하는 동안 Room이 바뀔 수 있다. 준비 때의 토큰과 서버의
	// 현재 상태를 다시 비교해, 이전 Room용 ACK로는 새 Room에 Possess하지 않는다.
	FRoomCombatReconnectContext* Previous = PendingReconnectContexts.Find(PlayerController);
	if (!Previous)
	{
		return true;
	}
	AFirstPersonCharacter* Player = Cast<AFirstPersonCharacter>(Pawn);
	URoomCombatSubsystem* Combat = GetWorld()
		? GetWorld()->GetSubsystem<URoomCombatSubsystem>() : nullptr;
	if (!IsValid(Player) || !Combat)
	{
		return false;
	}
	const FRoomCombatReconnectContext OldContext = *Previous;
	FRoomCombatReconnectContext Current;
	const bool bBlockedRoom = Combat->GetReconnectContext(Current);
	if (bBlockedRoom)
	{
		AOutlierPlayerState* State = PlayerController->GetPlayerState<AOutlierPlayerState>();
		AFirstPersonCharacter* Anchor = State
			? Cast<AFirstPersonCharacter>(State->IsShooterPlayer()
				? static_cast<APawn*>(State->GetPartnerCharacter())
				: static_cast<APawn*>(State->GetShooterCharacter()))
			: nullptr;
		const FVector Before = Player->GetActorLocation();
		if (!Combat->TryPlaceReconnectingPlayer(Player, Anchor, Current))
		{
			if (IsArenaWorkerProcess())
			{
				ScheduleArenaWorkerReconnectTimeout();
			}
			UE_LOG(LogTemp, Warning, TEXT("[Arena] Reconnect remains pending: no safe Room destination PC=%s"),
				*GetNameSafe(PlayerController));
			return false;
		}
		*Previous = Current;
		// 로딩 ACK가 이전 합류 위치를 대상으로 왔다면, 새 위치를 전달하고 다시 ACK받는다.
		if (OldContext.RoomTag != Current.RoomTag
			|| OldContext.CombatGroupId != Current.CombatGroupId
			|| OldContext.DestinationRoomTag != Current.DestinationRoomTag
			|| OldContext.DestinationRoomRegistrationId != Current.DestinationRoomRegistrationId
			|| OldContext.RoomRegistrationId != Current.RoomRegistrationId
			|| OldContext.GameplayGeneration != Current.GameplayGeneration
			|| !Before.Equals(Player->GetActorLocation()))
		{
			if (AFirstPersonPlayerController* FirstPersonController =
				Cast<AFirstPersonPlayerController>(PlayerController))
			{
				const uint32 RequestId = ++NextReconnectRequestId;
				PendingReconnectRequestIds.Add(PlayerController, RequestId);
				FirstPersonController->ClientArenaLoad(Player->GetActorLocation(), RequestId,
					GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()->GetGameplayGeneration());
			}
			return false;
		}
	}
	else if (OldContext.RoomTag.IsValid())
	{
		// Clear는 그대로 입장해도 되지만 Reset/언로드로 Room 자체가 사라졌다면
		// 이전 차단막 안쪽 좌표를 재사용하지 않고 Arena 시작점의 스트리밍을 다시 요청한다.
		// 대표 A가 Clear되어도 실제 합류 방 C는 언로드됐을 수 있다. 목적지 토큰이
		// 있으면 그 수명을 우선하며, 배치 전의 끊김 문맥만 기존 대표 방 판정을 사용한다.
		const bool bDestinationExpired = OldContext.DestinationRoomTag.IsValid()
			? !Combat->IsReconnectDestinationCurrent(OldContext)
			: (!Combat->IsRoomRegistered(OldContext.RoomTag)
				|| Combat->GetRoomState(OldContext.RoomTag) == ERoomCombatState::Dormant);
		if (bDestinationExpired)
		{
			if (!MoveReconnectPawnToFallback(PlayerController, Player))
			{
				if (IsArenaWorkerProcess())
				{
					ScheduleArenaWorkerReconnectTimeout();
				}
				UE_LOG(LogTemp, Warning, TEXT("[Arena] Reconnect remains pending: fallback unavailable PC=%s"),
					*GetNameSafe(PlayerController));
				return false;
			}
			*Previous = FRoomCombatReconnectContext();
			if (AFirstPersonPlayerController* FirstPersonController =
				Cast<AFirstPersonPlayerController>(PlayerController))
			{
				const uint32 RequestId = ++NextReconnectRequestId;
				PendingReconnectRequestIds.Add(PlayerController, RequestId);
				FirstPersonController->ClientArenaLoad(Player->GetActorLocation(), RequestId,
					GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()->GetGameplayGeneration());
			}
			return false;
		}
	}
	PendingReconnectContexts.Remove(PlayerController);
	return true;
}

bool AOutlierGameMode::MoveReconnectPawnToFallback(
	APlayerController* PlayerController, AFirstPersonCharacter* Player)
{
	if (!PlayerController || !IsValid(Player))
	{
		return false;
	}
	FTransform ShooterStart, PartnerStart;
	ResolveFallbackSpawnTransforms(PlayerController, ShooterStart, PartnerStart);
	const AOutlierPlayerState* State = PlayerController->GetPlayerState<AOutlierPlayerState>();
	const FTransform& Start = State && State->IsShooterPlayer() ? ShooterStart : PartnerStart;
	return Player->TeleportTo(Start.GetLocation(), Start.GetRotation().Rotator(), false, false);
}

void AOutlierGameMode::ClearArenaWorkerReconnectPawns()
{
	// 매치 종료 시 Controller 없는 보존 Pawn과 아직 Possess를 기다리는 Pawn을 정리한다.
	// 이미 Possess된 Pawn은 여기서 파괴하지 않는다.
	for (const TPair<TWeakObjectPtr<APlayerController>, FRoomCombatReconnectContext>& Entry
		: PendingReconnectContexts)
	{
		if (TObjectPtr<APawn>* PendingPawn = PendingPossessions.Find(Entry.Key.Get()))
		{
			if (IsValid(PendingPawn->Get()) && !(*PendingPawn)->GetController())
			{
				(*PendingPawn)->Destroy();
			}
			PendingPossessions.Remove(Entry.Key.Get());
		}
	}
	for (const TPair<FGuid, TObjectPtr<APawn>>& Entry : ArenaWorkerReconnectPawns)
	{
		if (IsValid(Entry.Value.Get()) && !Entry.Value->GetController())
		{
			Entry.Value->Destroy();
		}
	}
	ArenaWorkerReconnectPawns.Reset();
	ArenaWorkerReconnectDamageStates.Reset();
	PendingReconnectContexts.Reset();
	ArenaWorkerDisconnectContexts.Reset();
	PendingReconnectRequestIds.Reset();
	ArenaWorkerReconnectGameplayState = FOutlierReconnectGameplayState();
	bHasArenaWorkerReconnectGameplayState = false;
}

void AOutlierGameMode::TryResumeArenaWorkerAfterReconnect(APlayerController* ReconnectedPlayer)
{
	// 둘 다 끊긴 경우 첫 번째 접속만으로 게임을 재개하지 않는다. 두 Role의 Controller가
	// 모두 복원된 시점에 Pair 링크와 Pawn을 한 번에 다시 구성한다.
	if (!ReconnectedPlayer
		|| !ArenaWorkerAdmission.bPairStarted
		|| !ArenaWorkerShooterController.IsValid()
		|| !ArenaWorkerPartnerController.IsValid())
	{
		return;
	}

	AOutlierPlayerState* ReconnectedPlayerState = ReconnectedPlayer->GetPlayerState<AOutlierPlayerState>();
	if (ReconnectedPlayerState)
	{
		// 한 명만 끊겼으면 남은 PS가 원본이고, 둘 다 끊겼으면 서버 스냅샷이 원본이다.
		// 새로 생성된 PS에서 진행 정보를 복사하면 두 번째 재접속자의 정보가 초기화된다.
		if (ArenaWorkerDisconnectedPlayerIds.Num() == 2
			&& bHasArenaWorkerReconnectGameplayState)
		{
			ReconnectedPlayerState->RestoreReconnectGameplayState(ArenaWorkerReconnectGameplayState);
			if (AOutlierPlayerState* OtherState = FindPairPlayerState(
				ReconnectedPlayerState->GetPairId(),
				ReconnectedPlayerState->IsShooterPlayer()
					? EOutlierPlayerRole::Partner : EOutlierPlayerRole::Shooter))
			{
				OtherState->RestoreReconnectGameplayState(ArenaWorkerReconnectGameplayState);
			}
		}
		else if (AOutlierPlayerState* RemainingPlayerState = FindPairPlayerState(
			ReconnectedPlayerState->GetPairId(),
			ReconnectedPlayerState->IsShooterPlayer()
				? EOutlierPlayerRole::Partner : EOutlierPlayerRole::Shooter);
			RemainingPlayerState && RemainingPlayerState != ReconnectedPlayerState)
		{
			ReconnectedPlayerState->CopyReconnectGameplayStateFrom(*RemainingPlayerState);
		}
		else if (bHasArenaWorkerReconnectGameplayState)
		{
			ReconnectedPlayerState->RestoreReconnectGameplayState(ArenaWorkerReconnectGameplayState);
		}
	}
	RefreshPairLinks(ReconnectedPlayerState);

	auto ResolveReconnectedController = [this](const FGuid& PlayerId) -> APlayerController*
	{
		if (PlayerId == ArenaWorkerAdmission.ShooterPlayerId)
		{
			return ArenaWorkerShooterController.Get();
		}
		if (PlayerId == ArenaWorkerAdmission.PartnerPlayerId)
		{
			return ArenaWorkerPartnerController.Get();
		}
		return nullptr;
	};

	if (bArenaReloadInProgress)
	{
		// 끊긴 PC의 Weak Pointer는 절대 ACK하지 않는다. 무효 항목을 제거하고 원래 PlayerId에
		// 해당하는 새 PC만 같은 Generation의 대기 집합에 다시 넣어 안전 검사를 이어간다.
		for (auto It = PendingGameplayUnloadPlayers.CreateIterator(); It; ++It)
		{
			if (!It->IsValid())
			{
				It.RemoveCurrent();
			}
		}
		for (auto It = ReadyGameplayUnloadPlayers.CreateIterator(); It; ++It)
		{
			if (!It->IsValid())
			{
				It.RemoveCurrent();
			}
		}

		for (const FGuid& PlayerId : ArenaWorkerDisconnectedPlayerIds)
		{
			APlayerController* PlayerController = ResolveReconnectedController(PlayerId);
			if (!PlayerController)
			{
				continue;
			}
			PendingGameplayUnloadPlayers.Add(PlayerController);
			APawn* PendingPawn = ArenaWorkerReconnectPawns.FindRef(PlayerId);
			if (PendingPawn)
			{
				PendingPossessions.Add(PlayerController, PendingPawn);
			}
			const FVector SpawnLocation = PendingPawn
				? PendingPawn->GetActorLocation()
				: PlayerController->GetSpawnLocation();
			if (AFirstPersonPlayerController* FirstPersonController =
				Cast<AFirstPersonPlayerController>(PlayerController))
			{
				// ClientUnloadRequestedAt.Add(PlayerController, FPlatformTime::Seconds());
				OUTLIER_LOG(Core, LogTemp, Display,
					TEXT("[ArenaReload][Server] ReconnectUnloadRPC PC=%s Gen=%u"),
					*GetNameSafe(PlayerController), PendingGameplayGeneration);
				FirstPersonController->ClientArenaGameplayReload(
					PendingGameplayGeneration,
					SpawnLocation);
			}
		}
		// 재접속 자체는 복구 횟수/정체 시각을 초기화하지 않는다. 페어 감시자가 같은 작업을 계속 소유한다.
		EnsureArenaRecoveryWatchdog();
	}
	else
	{
		// 정상 재접속에서는 남아 있는 플레이어와 Room/Wave를 그대로 둔다.
		// 먼저 모든 보존 Pawn의 안전 위치를 확정하고, 그 뒤 Pair 링크와 클라이언트
		// 스트리밍 요청을 등록한다. 위치를 못 찾으면 누구도 부분적으로 Possess하지 않는다.
		for (const FGuid& PlayerId : ArenaWorkerDisconnectedPlayerIds)
		{
			APlayerController* PlayerController = ResolveReconnectedController(PlayerId);
			APawn* ReconnectedPawn = ArenaWorkerReconnectPawns.FindRef(PlayerId);
			const FGuid OtherPlayerId = PlayerId == ArenaWorkerAdmission.ShooterPlayerId
				? ArenaWorkerAdmission.PartnerPlayerId : ArenaWorkerAdmission.ShooterPlayerId;
			APlayerController* OtherController = ResolveReconnectedController(OtherPlayerId);
			AFirstPersonCharacter* Anchor = Cast<AFirstPersonCharacter>(
				OtherController ? OtherController->GetPawn()
					: ArenaWorkerReconnectPawns.FindRef(OtherPlayerId));
			if (!PrepareReconnectPawn(PlayerController, ReconnectedPawn, Anchor))
			{
				UE_LOG(LogTemp, Error,
					TEXT("[ArenaWorker] Reconnect deferred: Pawn or safe Room destination unavailable Player=%s"),
					*PlayerId.ToString());
				return;
			}
		}
		// 두 명 모두 끊긴 동안에는 기존 PlayerState의 Pair 포인터도 사라진다.
		// 스트리밍 ACK보다 먼저 보존한 Pawn과 새 PlayerState를 다시 묶는다.
		AOutlierPlayerState* ShooterState = ArenaWorkerShooterController->GetPlayerState<AOutlierPlayerState>();
		AOutlierPlayerState* PartnerState = ArenaWorkerPartnerController->GetPlayerState<AOutlierPlayerState>();
		AShooterCharacter* Shooter = Cast<AShooterCharacter>(ArenaWorkerShooterController->GetPawn());
		APartnerCharacter* Partner = Cast<APartnerCharacter>(ArenaWorkerPartnerController->GetPawn());
		if (!Shooter)
		{
			Shooter = Cast<AShooterCharacter>(ArenaWorkerReconnectPawns.FindRef(ArenaWorkerAdmission.ShooterPlayerId));
		}
		if (!Partner)
		{
			Partner = Cast<APartnerCharacter>(ArenaWorkerReconnectPawns.FindRef(ArenaWorkerAdmission.PartnerPlayerId));
		}
		RegisterSpawnedPair(ShooterState, PartnerState, Shooter, Partner);
		for (const FGuid& PlayerId : ArenaWorkerDisconnectedPlayerIds)
		{
			APlayerController* PlayerController = ResolveReconnectedController(PlayerId);
			APawn* ReconnectedPawn = ArenaWorkerReconnectPawns.FindRef(PlayerId);
			const FVector SpawnLocation = ReconnectedPawn->GetActorLocation();
			PendingPossessions.Add(PlayerController, ReconnectedPawn);
			if (AFirstPersonPlayerController* FirstPersonController =
				Cast<AFirstPersonPlayerController>(PlayerController))
			{
				const uint32 RequestId = ++NextReconnectRequestId;
				PendingReconnectRequestIds.Add(PlayerController, RequestId);
				FirstPersonController->ClientArenaLoad(SpawnLocation, RequestId,
					GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()->GetGameplayGeneration());
			}
		}
	}
	if (bArenaReloadInProgress)
	{
		GetWorldTimerManager().ClearTimer(ArenaWorkerReconnectTimerHandle);
	}

	for (const FGuid& PlayerId : ArenaWorkerDisconnectedPlayerIds)
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaWorker] Player reconnected Match=%s Player=%s"),
			*ArenaWorkerAdmission.MatchId.ToString(),
			*PlayerId.ToString());
	}
	ArenaWorkerDisconnectedPlayerIds.Reset();
	ArenaWorkerReconnectPawns.Reset();
	TryFinishArenaReload();
}

void AOutlierGameMode::TryScheduleArenaWorkerAutoComplete()
{
	if (!IsArenaWorkerProcess() || bArenaWorkerMatchCompleting)
	{
		return;
	}

	float AutoCompleteSeconds = 0.0f;
	// N7 멀티 프로세스 Smoke에서만 명시적으로 활성화하는 임시 종료 경로다.
	if (!FParse::Value(
		FCommandLine::Get(),
		TEXT("OutlierArenaAutoCompleteSeconds="),
		AutoCompleteSeconds)
		|| AutoCompleteSeconds <= 0.0f)
	{
		return;
	}

	AutoCompleteSeconds = FMath::Max(AutoCompleteSeconds, 0.1f);
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[NetworkMVP] Arena Match auto-complete scheduled in %.1f seconds"),
		AutoCompleteSeconds);
	GetWorldTimerManager().SetTimer(
		ArenaWorkerAutoCompleteTimerHandle,
		this,
		&AOutlierGameMode::HandleArenaWorkerAutoComplete,
		AutoCompleteSeconds,
		false);
}

void AOutlierGameMode::HandleArenaWorkerAutoComplete()
{
	if (!CompleteArenaMatch())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[NetworkMVP] Arena Match auto-complete request was rejected"));
	}
}

void AOutlierGameMode::EnsureArenaRecoveryWatchdog()
{
	if (!ArenaRecoveryTickerHandle.IsValid() && !bArenaRecoveryEnding)
	{
		// 월드 Pause/TimeDilation과 무관하게 복구 작업이 살아 있는 동안만 감시한다.
		ArenaRecoveryTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateUObject(this, &AOutlierGameMode::TickArenaRecovery), 0.1f);
	}
}

void AOutlierGameMode::MarkArenaReloadProgress()
{
	if (bArenaReloadInProgress) ArenaReloadLastProgressAt = FPlatformTime::Seconds();
}

bool AOutlierGameMode::TickArenaRecovery(float DeltaTime)
{
	(void)DeltaTime;
	if (bArenaRecoveryEnding || bArenaWorkerMatchCompleting || bListenHostReturnRequested)
	{
		ArenaRecoveryTickerHandle.Reset();
		return false;
	}
	const double Now = FPlatformTime::Seconds();
	const bool bReconnectPending = bListenGuestDisconnected
		|| !ArenaWorkerDisconnectedPlayerIds.IsEmpty() || !ArenaWorkerReconnectPawns.IsEmpty()
		|| !PendingReconnectContexts.IsEmpty() || !PendingPossessions.IsEmpty();
	if (ArenaReconnectDeadline > 0.0)
	{
		if (!bReconnectPending) ArenaReconnectDeadline = 0.0;
		else if (Now >= ArenaReconnectDeadline)
		{
			UE_LOG(LogTemp, Error, TEXT("[ArenaRecovery] Reconnect deadline expired Gen=%u"), PendingGameplayGeneration);
			ArenaRecoveryTickerHandle.Reset();
			FailGameOverTransition();
			return false;
		}
	}
	if (bArenaReloadInProgress)
	{
		if (bServerArenaReloadReady)
		{
			UpdateArenaPlacementReadiness();
		}
		const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
		const double TotalLimit = Settings ? FMath::Max(double(Settings->ArenaGameplayReloadFailureSeconds), 1.0) : 60.0;
		const double StallLimit = Settings ? FMath::Max(double(Settings->ArenaGameplayReloadStallSeconds), 1.0) : 15.0;
		UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
		const EOutlierGameplayReloadPhase Phase = Arena ? Arena->GetGameplayReloadPhase() : EOutlierGameplayReloadPhase::Failed;
		if (Phase != LastObservedReloadPhase)
		{
			LastObservedReloadPhase = Phase;
			MarkArenaReloadProgress();
		}
		const bool bTotalExpired = Now - ArenaReloadStartedAt >= TotalLimit;
		const bool bStalled = Now - FMath::Max(ArenaReloadLastProgressAt, ArenaReloadLastRecoveryAt) >= StallLimit;
		const bool bRetriesExhausted = ArenaReloadRecoveryAttempts >= 2;
		// 양쪽 Pawn을 배정했다면 두 번째 재시도 뒤에도 최초 기한까지 Pawn과 해제 적용을 확인한다.
		const bool bWaitingForPlacementConfirmation = bServerArenaReloadReady
			&& PendingLocalPossessions.IsEmpty() && PendingPossessions.IsEmpty() && !bReconnectPending
			&& AwaitingArenaPlacementPossession.Num() > AppliedArenaPlacementRelease.Num();
		if (bTotalExpired || (bStalled && bRetriesExhausted && !bWaitingForPlacementConfirmation))
		{
			UE_LOG(LogTemp, Error, TEXT("[ArenaRecovery] Failed Gen=%u Phase=%s Attempts=%d Elapsed=%.1f Reason=%s"),
				PendingGameplayGeneration, *UEnum::GetValueAsString(Phase), ArenaReloadRecoveryAttempts,
				Now - ArenaReloadStartedAt, bTotalExpired ? TEXT("TotalDeadline") : TEXT("RecoveryExhausted"));
			ArenaRecoveryTickerHandle.Reset();
			if (Arena) Arena->FailGameplayReload(PendingGameplayGeneration, EOutlierGameplayReloadFailure::WorkerStallTimeout);
			else HandleArenaGameplayReloadFailed(PendingGameplayGeneration, EOutlierGameplayReloadFailure::InvalidRuntime);
			return false;
		}
		if (bStalled && !bRetriesExhausted)
		{
			++ArenaReloadRecoveryAttempts;
			ArenaReloadLastRecoveryAt = Now;
			UE_LOG(LogTemp, Warning, TEXT("[ArenaRecovery] Retry Gen=%u Phase=%s Attempt=%d/2 Elapsed=%.1f"),
				PendingGameplayGeneration, *UEnum::GetValueAsString(Phase), ArenaReloadRecoveryAttempts, Now - ArenaReloadStartedAt);
			RetryArenaReload();
		}
	}
	if (!bArenaReloadInProgress && ArenaReconnectDeadline == 0.0)
	{
		ArenaRecoveryTickerHandle.Reset();
		return false;
	}
	return true;
}

void AOutlierGameMode::RetryArenaReload()
{
	if (UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>())
	{
		Arena->RetryStalledGameplayReload(PendingGameplayGeneration);
	}
	// 같은 세대의 누락된 단계만 재전달한다. 스냅샷/Pawn/세대를 새로 만들지 않는다.
	for (const auto& Entry : PendingPossessions)
	{
		AFirstPersonPlayerController* PC = Cast<AFirstPersonPlayerController>(Entry.Key.Get());
		if (!PC || PC->IsLocalController())
		{
			continue;
		}
		PC->ClientRetryArenaGameplayReload(PendingGameplayGeneration);
		SendArenaPlacementSnapshot(PC);
		if (!PendingGameplayUnloadPlayers.Contains(PC))
		{
			PC->ClientActivateArenaGameplayLevels(PendingGameplayGeneration);
		}
	}
	// Possess가 끝난 연결에는 레벨 대신 아직 확인되지 않은 단계만 다시 요청한다.
	for (const auto& Entry : AwaitingArenaPlacementPossession)
	{
		AFirstPersonPlayerController* PC = Cast<AFirstPersonPlayerController>(Entry.Key.Get());
		if (!PC || PC->IsLocalController())
		{
			continue;
		}
		if (!ConfirmedArenaPlacementPossession.Contains(PC))
		{
			SendArenaPlacementSnapshot(PC);
			PC->ClientRetryArenaGameplayReload(PendingGameplayGeneration);
		}
		else if (bArenaPlacementReleaseSent && !AppliedArenaPlacementRelease.Contains(PC))
		{
			SendArenaPlacementRelease(PC);
		}
	}
}

void AOutlierGameMode::OnClientArenaGameplayReloadFailed(APlayerController* PC, uint32 GameplayGeneration)
{
	if (!bArenaReloadInProgress && GameplayGeneration == 0 && PC
		&& (PendingReconnectRequestIds.Contains(PC) || PendingReconnectContexts.Contains(PC)))
	{
		FailGameOverTransition();
		return;
	}
	if (!bArenaReloadInProgress || GameplayGeneration != PendingGameplayGeneration || !PC)
	{
		return;
	}
	// Possess 이후에도 페어 해제 전까지 클라이언트의 리로드 감시가 동작한다.
	// 현재 전환에 등록된 연결의 실패는 두 단계 모두 같은 복귀 경로로 처리한다.
	if (!PendingPossessions.Contains(PC) && !AwaitingArenaPlacementPossession.Contains(PC))
	{
		return;
	}
	if (UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>())
	{
		Arena->FailGameplayReload(GameplayGeneration, EOutlierGameplayReloadFailure::InvalidRuntime);
	}
	else HandleArenaGameplayReloadFailed(GameplayGeneration, EOutlierGameplayReloadFailure::InvalidRuntime);
}

void AOutlierGameMode::HandleServerArenaGameplayReady(uint32 GameplayGeneration)
{
	if (!bArenaReloadInProgress || bServerArenaReloadReady || GameplayGeneration != PendingGameplayGeneration)
	{
		return;
	}
	MarkArenaReloadProgress();
	CompleteServerArenaReload();
}

void AOutlierGameMode::HandleArenaGameplayReloadStalled(
	uint32 GameplayGeneration,
	EOutlierGameplayReloadPhase Phase,
	FString Diagnostic)
{
	if (!bArenaReloadInProgress || GameplayGeneration != PendingGameplayGeneration)
	{
		return;
	}

	UE_LOG(LogTemp, Warning, TEXT("[ArenaRecovery] Stalled Gen=%u Phase=%s Diagnostic=%s"),
		GameplayGeneration, *UEnum::GetValueAsString(Phase), *Diagnostic);
	// 재시도 횟수와 전체 제한은 서버 페어 작업 하나가 소유한다. 클라이언트 수만큼 소비하지 않는다.
	EnsureArenaRecoveryWatchdog();
}

void AOutlierGameMode::HandleArenaGameplayReloadResumed(uint32 GameplayGeneration)
{
	if (GameplayGeneration != PendingGameplayGeneration)
	{
		return;
	}
	GetWorldTimerManager().ClearTimer(ArenaWorkerReloadFailureTimerHandle);
}

void AOutlierGameMode::HandleArenaGameplayReloadFailed(
	uint32 GameplayGeneration,
	EOutlierGameplayReloadFailure Failure)
{
	if (!bArenaReloadInProgress || GameplayGeneration != PendingGameplayGeneration)
	{
		return;
	}

	GetWorldTimerManager().ClearTimer(ArenaWorkerReloadFailureTimerHandle);
	ClearPendingArenaReloadPawns();
	PendingGameplayUnloadPlayers.Reset();
	ReadyGameplayUnloadPlayers.Reset();
	ReadyGameplayPossessPlayers.Reset();
	ResetArenaPlacementReadiness();
	// ClientUnloadRequestedAt.Reset();
	// ClientLoadAuthorizedAt.Reset();
	ArenaReloadStartedAt = 0.0;
	bArenaReloadInProgress = false;
	bServerArenaReloadReady = false;
	bResumeRoomPhasesAfterReload = false;

	const FString Diagnostic = FString::Printf(
		TEXT("Gameplay reload failed. Generation=%u Failure=%s"),
		GameplayGeneration,
		*UEnum::GetValueAsString(Failure));
	UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] %s"), *Diagnostic);
	ClearArenaGameplayReloadDelegates();
	FailGameOverTransition();
}

void AOutlierGameMode::HandleArenaWorkerReloadStallTimeout()
{
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr;
	if (ArenaSubsystem && ArenaSubsystem->IsGameplayReloadStalled(PendingGameplayGeneration))
	{
		ArenaSubsystem->FailGameplayReload(
			PendingGameplayGeneration,
			EOutlierGameplayReloadFailure::WorkerStallTimeout);
	}
}

void AOutlierGameMode::BeginArenaWorkerReleaseShutdown(
	AFirstPersonPlayerController* ExitRequester, bool bQuitAfterLeave, bool bReturnToTitle)
{
	if (bArenaWorkerMatchCompleting)
	{
		return;
	}
	FinishGameOverFlow();
	ClearSettingsWorldPause();
	ResetDeveloperConvenienceState();
	// 종료 타이머는 월드 시간으로 진행되므로 준비 단계의 소유 정지도 해제한다.
	ClearArenaWorkerWorldPause();

	// 정상 Match 완료와 복구 불가능한 Reload/재접속 실패는 같은 종료 계약을 사용한다.
	// 제어 채널에 Releasing을 먼저 알리고 플레이어를 Lobby로 보낸 뒤 Worker를 종료한다.
	bArenaWorkerMatchCompleting = true;
	GetWorldTimerManager().ClearTimer(ArenaWorkerAutoCompleteTimerHandle);
	GetWorldTimerManager().ClearTimer(ArenaWorkerReconnectTimerHandle);
	ArenaWorkerDisconnectedPlayerIds.Reset();
	ClearArenaWorkerReconnectPawns();
	if (UOutlierArenaProcessSubsystem* ProcessSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierArenaProcessSubsystem>()
		: nullptr)
	{
		ProcessSubsystem->NotifyWorkerReleasing(ArenaWorkerAdmission.MatchId);
	}

	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const FString LobbyAddress = Settings
		? Settings->ResolveLobbyAddress()
		: FString();
	const bool bTravelToLobby = Settings && Settings->bReturnToLobbyOnMatchEnd && !LobbyAddress.IsEmpty();
	if (ExitRequester)
	{
		ExitRequester->ConfirmExplicitLeaveFromServer(true, bQuitAfterLeave);
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		if (APlayerController* PlayerController = It->Get())
		{
			if (AFirstPersonPlayerController* FirstPersonController =
				Cast<AFirstPersonPlayerController>(PlayerController))
			{
				if (bArenaRecoveryEnding)
				{
					FirstPersonController->ClientArenaRecoveryFailed(true, TEXT("매치 복구에 실패하여 로비로 돌아갑니다."));
					continue;
				}
				// 의도된 Worker 종료를 다음 NetworkFailure가 장애로 되돌리지 않도록
				// 두 클라이언트 모두 Travel 전에 로컬 재접속 상태를 먼저 정리한다.
				if (bReturnToTitle)
				{
					FirstPersonController->ClientPrepareForTitleReturn(bTravelToLobby);
				}
				else
				{
					FirstPersonController->ClientPrepareForArenaExit();
				}
			}
			if (bTravelToLobby)
			{
				PlayerController->ClientTravel(LobbyAddress, TRAVEL_Absolute);
			}
		}
	}

	const float ExitDelay = Settings
		? FMath::Max(Settings->ArenaWorkerExitTimeoutSeconds, 0.1f)
		: 5.0f;
	GetWorldTimerManager().SetTimer(
		ArenaWorkerExitTimerHandle,
		this,
		&AOutlierGameMode::RequestArenaWorkerExit,
		ExitDelay,
		false);
}

void AOutlierGameMode::ClearArenaGameplayReloadDelegates()
{
	GetWorldTimerManager().ClearTimer(PresetGuideCleanupTimerHandle);
	bClearPresetGuidesAfterReload = false;
	bPresetGuideCleanupDeferred = false;
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr;
	if (ArenaSubsystem)
	{
		ArenaSubsystem->OnArenaGameplayReady.Remove(GameplayReadyHandle);
		ArenaSubsystem->OnArenaGameplayReloadStalled.Remove(ArenaReloadStalledHandle);
		ArenaSubsystem->OnArenaGameplayReloadResumed.Remove(ArenaReloadResumedHandle);
		ArenaSubsystem->OnArenaGameplayReloadFailed.Remove(ArenaReloadFailedHandle);
	}
	GameplayReadyHandle.Reset();
	ArenaReloadStalledHandle.Reset();
	ArenaReloadResumedHandle.Reset();
	ArenaReloadFailedHandle.Reset();
}

void AOutlierGameMode::ClearPendingArenaReloadPawns()
{
	TSet<TObjectPtr<APawn>> PendingPawns;
	for (const TPair<TObjectPtr<APlayerController>, TObjectPtr<APawn>>& Pair : PendingPossessions)
	{
		PendingPawns.Add(Pair.Value);
	}
	for (const TPair<TObjectPtr<APlayerController>, TObjectPtr<APawn>>& Pair : PendingLocalPossessions)
	{
		PendingPawns.Add(Pair.Value);
	}
	for (APawn* Pawn : PendingPawns)
	{
		if (Pawn)
		{
			Pawn->Destroy();
		}
	}
	PendingPossessions.Reset();
	PendingLocalPossessions.Reset();
}

void AOutlierGameMode::RefreshRoomOverlapAssignments()
{
	if (!HasAuthority() || !GetWorld())
	{
		return;
	}

	TArray<AActor*> RoomVolumes;
	UGameplayStatics::GetAllActorsOfClass(GetWorld(), ARoomVolume::StaticClass(), RoomVolumes);
	for (AActor* Actor : RoomVolumes)
	{
		CastChecked<ARoomVolume>(Actor)->RefreshOverlappingRoomAssignments();
	}
}

void AOutlierGameMode::ResetRuntimeCombatStateForRespawn()
{
	UWorld* World = GetWorld();
	if (!HasAuthority() || !World)
	{
		return;
	}

	if (UEnemyRoomSubsystem* EnemyRoomSubsystem =
		World->GetSubsystem<UEnemyRoomSubsystem>())
	{
		EnemyRoomSubsystem->ResetRuntimeCombatState();
	}
	if (URoomCombatSubsystem* RoomCombatSubsystem =
		World->GetSubsystem<URoomCombatSubsystem>())
	{
		RoomCombatSubsystem->ResetRuntimeCombatState();
	}
}

void AOutlierGameMode::CompleteServerArenaReload()
{
	const UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ArenaSubsystem || !ArenaSubsystem->IsGameplayLevelsReady())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReload][Server] Gen=%u Ready event arrived while gameplay levels are not ready"),
			PendingGameplayGeneration);
		return;
	}
	if (bClearPresetGuidesAfterReload)
	{
		const uint32 Generation = PendingGameplayGeneration;
		AOutlierWorldGuideManager* Guides = AOutlierWorldGuideManager::Find(GetWorld());
		// 새 레벨의 BeginPlay 등록까지 끝난 뒤 정리한다. 이후 overlap 복구/Possess가 선택 레벨 안내를 시작한다.
		if (Guides && !Guides->TryClearGuides(false))
		{
			if (!bPresetGuideCleanupDeferred)
			{
				// 큐 변경 콜백의 스택을 벗어나는 한 번의 지연이다. 무시된 Clear로 Ready를 발행하지 않는다.
				bPresetGuideCleanupDeferred = true;
				PresetGuideCleanupTimerHandle = GetWorldTimerManager().SetTimerForNextTick(
					FTimerDelegate::CreateWeakLambda(this, [this, Generation]()
					{
						PresetGuideCleanupTimerHandle.Invalidate();
						if (IsGameplayReloadInProgress(Generation) && !bServerArenaReloadReady)
							CompleteServerArenaReload();
					}));
			}
			else if (!PresetGuideCleanupTimerHandle.IsValid())
			{
				HandleArenaGameplayReloadFailed(Generation, EOutlierGameplayReloadFailure::InvalidRuntime);
			}
			return;
		}
		// 취소 통보에서 실패/종료한 전환은 Ready/Possess로 되살리지 않는다.
		if (!IsGameplayReloadInProgress(Generation)) return;
		bClearPresetGuidesAfterReload = false;
		GetWorldTimerManager().ClearTimer(PresetGuideCleanupTimerHandle);
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[PresetGuide] Cleared active/pending guides Gen=%u Manager=%s"),
			Generation, *GetNameSafe(Guides));
	}
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReload][Server] Gen=%u ServerLevelsReady=%d TotalMs=%.1f RemotePending=%d LocalPending=%d"),
		PendingGameplayGeneration,
		ArenaSubsystem && ArenaSubsystem->IsGameplayLevelsReady() ? 1 : 0,
		ArenaReloadStartedAt > 0.0
			? (FPlatformTime::Seconds() - ArenaReloadStartedAt) * 1000.0 : -1.0,
		PendingPossessions.Num(), PendingLocalPossessions.Num());
	// 새 Pawn은 서브레벨 재로드 전에 생성된다. 모든 RoomVolume이 표시된 뒤 기존 overlap의
	// 누락된 태그/입장 알림을 복구한다. Preset 로드, 체크포인트 재시작, 저장 이어하기가
	// 모두 이 경로를 공유하며, 방은 저장된 전투 태그가 아니라 현재 overlap으로 결정한다.
	RefreshRoomOverlapAssignments();
	bServerArenaReloadReady = true;
	UpdateArenaPlacementReadiness();
}

namespace
{
	bool ValidateArenaSpawnCapsule(APawn* Pawn);
}

void AOutlierGameMode::TryCompleteArenaPossessions()
{
	if (!bArenaReloadInProgress || !bServerArenaReloadReady || bDispatchingArenaPossessions
		|| ArenaPlacementSnapshot.Revision == 0
		|| ReadyGameplayPossessPlayers.Num() < PendingPossessions.Num()
		|| !ArenaWorkerDisconnectedPlayerIds.IsEmpty()
		|| (bListenGuestDisconnected && !PendingPossessions.FindKey(ListenGuestReconnectPawn.Get())))
	{
		return;
	}
	for (const auto& Entry : PendingPossessions)
	{
		if (!ReadyArenaPlacementPlayers.Contains(Entry.Key))
		{
			return;
		}
		if (!ValidateReconnectPawn(Entry.Key.Get(), Entry.Value.Get()))
		{
			ReadyGameplayPossessPlayers.Remove(Entry.Key);
			ReadyArenaPlacementPlayers.Remove(Entry.Key);
			return;
		}
	}
	if (!ArenaPlacementSnapshot.Targets.IsEmpty())
	{
		for (const auto& Entry : PendingPossessions)
		{
			if (!ValidateArenaSpawnCapsule(Entry.Value.Get()))
			{
				OUTLIER_LOG(Core, LogTemp, Log, TEXT("[ArenaPlacement] Spawn capsule pending Gen=%u Pawn=%s"),
					PendingGameplayGeneration, *GetNameSafe(Entry.Value.Get()));
				return;
			}
		}
		for (const auto& Entry : PendingLocalPossessions)
		{
			if (!ValidateArenaSpawnCapsule(Entry.Value.Get()))
			{
				return;
			}
		}
	}
	// 서버와 원격 페어가 모두 준비된 뒤 한 경계에서 Possess한다. 빠른 한쪽만 먼저 입력을 재개하지 않는다.
	TGuardValue<bool> DispatchGuard(bDispatchingArenaPossessions, true);

	// Listen Host의 로컬 Pawn은 서버 준비 완료에서 Possess한다. 원격 클라이언트의 준비 통보와 분리한다.
	for (auto It = PendingLocalPossessions.CreateIterator(); It; ++It)
	{
		APlayerController* PC = It->Key.Get();
		APawn* Pawn = It->Value.Get();
		if (PC && Pawn)
		{
			if (AFirstPersonPlayerController* FPC = Cast<AFirstPersonPlayerController>(PC))
			{
				AwaitingArenaPlacementPossession.Add(PC, 0);
				ArenaPlacementReleasePlayers.AddUnique(PC);
				FPC->ClientReceiveArenaPlacement(PendingGameplayGeneration, ArenaPlacementSnapshot);
				FPC->ArmDeathTransitionReleaseOnPossess();
			}
			PC->Possess(Pawn);
			OUTLIER_LOG(Core, LogTemp, Display,
				TEXT("[ArenaReload][Server] PossessedLocal PC=%s Pawn=%s Gen=%u"),
				*GetNameSafe(PC), *GetNameSafe(Pawn), PendingGameplayGeneration);
		}
	}
	PendingLocalPossessions.Empty();
	bServerArenaReloadReady = true;
	const TSet<TWeakObjectPtr<APlayerController>> ReadyPlayers = ReadyGameplayPossessPlayers;
	for (const TWeakObjectPtr<APlayerController>& ReadyPlayer : ReadyPlayers)
	{
		if (APlayerController* PC = ReadyPlayer.Get())
		{
			OnClientArenaReady(PC, PendingGameplayGeneration, PendingReconnectRequestIds.FindRef(PC));
		}
	}
	TryFinishArenaReload();
}

void AOutlierGameMode::TryFinishArenaReload()
{
	// 현재 연결의 Pawn이 모두 확인되면 해제를 보낸다. 양쪽 적용 응답이 오기 전에는 월드를 재개하지 않는다.
	if (!bArenaReloadInProgress
		|| !bServerArenaReloadReady
		|| !PendingLocalPossessions.IsEmpty()
		|| !PendingPossessions.IsEmpty()
		|| !ReadyGameplayPossessPlayers.IsEmpty()
		|| AwaitingArenaPlacementPossession.Num() != ConfirmedArenaPlacementPossession.Num()
		|| bListenGuestDisconnected
		|| !ArenaWorkerDisconnectedPlayerIds.IsEmpty()
		|| !ArenaWorkerReconnectPawns.IsEmpty())
	{
		return;
	}

	if (!bArenaPlacementReleaseSent)
	{
		bArenaPlacementReleaseSent = true;
		for (const TWeakObjectPtr<APlayerController>& Player : ArenaPlacementReleasePlayers)
		{
			if (AFirstPersonPlayerController* Controller = Cast<AFirstPersonPlayerController>(Player.Get()))
			{
				SendArenaPlacementRelease(Controller);
			}
		}
	}
	if (AwaitingArenaPlacementPossession.Num() != AppliedArenaPlacementRelease.Num())
	{
		return;
	}

	GetWorldTimerManager().ClearTimer(ArenaWorkerReloadFailureTimerHandle);
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReload][Server] Gen=%u PairReloadComplete TotalMs=%.1f"),
		PendingGameplayGeneration,
		ArenaReloadStartedAt > 0.0
			? (FPlatformTime::Seconds() - ArenaReloadStartedAt) * 1000.0 : -1.0);
	ClearArenaGameplayReloadDelegates();
	bArenaReloadInProgress = false;
	bServerArenaReloadReady = false;
	ResetArenaPlacementReadiness();
	// ClientUnloadRequestedAt.Reset();
	// ClientLoadAuthorizedAt.Reset();
	ArenaReloadStartedAt = 0.0;
	FinishCheckpointRestart();
	if (GameOverWorldPause.IsTransitioning())
	{
		FinishGameOverFlow();
	}
	if (bResumeRoomPhasesAfterReload
		&& (!IsArenaWorkerProcess() || bArenaWorkerGameplayStarted))
	{
		bResumeRoomPhasesAfterReload = false;
		if (URoomCombatSubsystem* Combat = GetWorld()->GetSubsystem<URoomCombatSubsystem>())
		{
			Combat->ResumeRestoredAutomaticPhases();
		}
	}
	if (IsArenaWorkerProcess() && !bArenaWorkerGameplayStarted
		&& ArenaWorkerReadyPlayers.Contains(ArenaWorkerShooterController)
		&& ArenaWorkerReadyPlayers.Contains(ArenaWorkerPartnerController))
	{
		ScheduleArenaWorkerGameplayStart();
	}
	BroadcastPairGameplayReadyIfReady();
}

void AOutlierGameMode::SendArenaPlacementSnapshot(APlayerController* Controller) const
{
	if (AFirstPersonPlayerController* Player = Cast<AFirstPersonPlayerController>(Controller))
	{
		Player->ClientReceiveArenaPlacement(PendingGameplayGeneration, ArenaPlacementSnapshot);
	}
}

void AOutlierGameMode::SendArenaPlacementRelease(AFirstPersonPlayerController* Controller) const
{
	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] Release Gen=%u Revision=%u PC=%s"),
		PendingGameplayGeneration, ArenaPlacementSnapshot.Revision, *GetNameSafe(Controller));
	Controller->ClientReleaseArenaPlacement(PendingGameplayGeneration, ArenaPlacementSnapshot.Revision);
}

void AOutlierGameMode::ResetArenaPlacementReadiness()
{
	ArenaPlacementSnapshot = {};
	ArenaPlacementInstances.Reset();
	ReadyArenaPlacementPlayers.Reset();
	AwaitingArenaPlacementPossession.Reset();
	ConfirmedArenaPlacementPossession.Reset();
	ArenaPlacementReleasePlayers.Reset();
	AppliedArenaPlacementRelease.Reset();
	bArenaPlacementReleaseSent = false;
	ArenaPlacementPendingReason.Reset();
}

void AOutlierGameMode::UpdateArenaPlacementReadiness()
{
	TArray<FArenaTransitionPlacementPart> Parts;
	TArray<TWeakObjectPtr<AActor>> Instances;
	FString PendingTarget;
	const bool bReady = OutlierArenaTransitionPlacement::ReadTargets(*GetWorld(),
		ArenaPlacementSnapshot.Targets, Parts, PendingTarget, &Instances);
	if (!bReady)
	{
		if (ArenaPlacementPendingReason != PendingTarget)
		{
			OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] Waiting Gen=%u Target=%s"),
				PendingGameplayGeneration, *PendingTarget);
			ArenaPlacementPendingReason = MoveTemp(PendingTarget);
		}
		if (ArenaPlacementSnapshot.Revision == 0)
		{
			return;
		}
	}

	// 같은 레벨이 다시 표시돼도 이전 인스턴스를 확인한 ACK는 재사용하지 않는다.
	if (!bReady || ArenaPlacementSnapshot.Revision == 0 || ArenaPlacementInstances != Instances
		|| !OutlierArenaTransitionPlacement::Matches(ArenaPlacementSnapshot.Parts, Parts, PendingTarget))
	{
		ReadyArenaPlacementPlayers.Reset();
		ConfirmedArenaPlacementPossession.Reset();
		AppliedArenaPlacementRelease.Reset();
		bArenaPlacementReleaseSent = false;
		ArenaPlacementSnapshot.Revision = bReady ? ++ArenaPlacementRevision : 0;
		ArenaPlacementSnapshot.Parts = bReady ? MoveTemp(Parts) : TArray<FArenaTransitionPlacementPart>{};
		ArenaPlacementInstances = bReady ? MoveTemp(Instances) : TArray<TWeakObjectPtr<AActor>>{};
		if (bReady)
		{
			MarkArenaReloadProgress();
			OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] Ready Gen=%u Revision=%u Parts=%d"),
				PendingGameplayGeneration, ArenaPlacementSnapshot.Revision, ArenaPlacementSnapshot.Parts.Num());
		}
		for (const auto& Entry : PendingPossessions)
		{
			SendArenaPlacementSnapshot(Entry.Key.Get());
		}
		for (const TWeakObjectPtr<APlayerController>& Player : ArenaPlacementReleasePlayers)
		{
			SendArenaPlacementSnapshot(Player.Get());
		}
	}
	TryCompleteArenaPossessions();
}

void AOutlierGameMode::OnClientArenaPlacementReleased(APlayerController* Controller, uint32 Generation,
	uint32 ReconnectRequestId, uint32 Revision, const APawn* ReleasedPawn)
{
	if (!IsGameplayReloadInProgress(Generation) || !bArenaPlacementReleaseSent || !Controller
		|| Revision == 0 || Revision != ArenaPlacementSnapshot.Revision)
	{
		return;
	}
	const uint32* ExpectedRequest = AwaitingArenaPlacementPossession.Find(Controller);
	if (!ExpectedRequest || *ExpectedRequest != ReconnectRequestId || !ReleasedPawn
		|| ReleasedPawn != Controller->GetPawn() || !ConfirmedArenaPlacementPossession.Contains(Controller)
		|| AppliedArenaPlacementRelease.Contains(Controller))
	{
		return;
	}

	AppliedArenaPlacementRelease.Add(Controller);
	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] ConfirmRelease Gen=%u Revision=%u Request=%u PC=%s Pawn=%s"),
		Generation, Revision, ReconnectRequestId, *GetNameSafe(Controller), *GetNameSafe(ReleasedPawn));
	MarkArenaReloadProgress();
	TryFinishArenaReload();
}

namespace
{
	bool ValidateArenaSpawnCapsule(APawn* Pawn)
	{
		if (!IsValid(Pawn))
		{
			return false;
		}
		const FVector Original = Pawn->GetActorLocation();
		// 배치점의 작은 바닥 관통은 바로 위에서 검사한다. 벽 너머의 대체 위치는 찾지 않는다.
		for (const double Adjustment : { 0.0, 8.0, 16.0, 24.0, 32.0 })
		{
			const FVector Position = Original + FVector(0, 0, Adjustment);
			if (!OutlierArenaTransitionPlacement::IsSpawnCapsuleReady(*Pawn, Position))
			{
				continue;
			}
			if (Adjustment == 0.0)
			{
				return true;
			}
			return Pawn->SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);
		}
		return false;
	}
}

void AOutlierGameMode::OnClientArenaPlacementReady(APlayerController* Controller, uint32 Generation,
	uint32 ReconnectRequestId, uint32 Revision, bool bReady, const APawn* ConfirmedPawn)
{
	if (!IsGameplayReloadInProgress(Generation) || !Controller
		|| Revision == 0 || Revision != ArenaPlacementSnapshot.Revision)
	{
		if (ConfirmedPawn)
		{
			OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] RejectPawn Gen=%u Revision=%u Request=%u PC=%s Reason=GenerationOrRevision"),
				Generation, Revision, ReconnectRequestId, *GetNameSafe(Controller));
		}
		return;
	}
	const uint32* PossessedRequest = AwaitingArenaPlacementPossession.Find(Controller);
	if (PossessedRequest)
	{
		if (*PossessedRequest != ReconnectRequestId || !Controller->GetPawn())
		{
			OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] RejectPawn Gen=%u Revision=%u Request=%u PC=%s Reason=ConnectionOrPawn"),
				Generation, Revision, ReconnectRequestId, *GetNameSafe(Controller));
			return;
		}
		if (!bReady)
		{
			ConfirmedArenaPlacementPossession.Remove(Controller);
		}
		else if (ConfirmedPawn == Controller->GetPawn() && !ConfirmedArenaPlacementPossession.Contains(Controller))
		{
			ConfirmedArenaPlacementPossession.Add(Controller);
			OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] ConfirmPawn Gen=%u Revision=%u Request=%u PC=%s Pawn=%s"),
				Generation, Revision, ReconnectRequestId, *GetNameSafe(Controller), *GetNameSafe(ConfirmedPawn));
			MarkArenaReloadProgress();
			TryFinishArenaReload();
		}
		else if (ConfirmedPawn && ConfirmedPawn != Controller->GetPawn())
		{
			OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] RejectPawn Gen=%u Revision=%u Request=%u PC=%s Reason=DifferentPawn"),
				Generation, Revision, ReconnectRequestId, *GetNameSafe(Controller));
		}
		return;
	}
	if (Controller->IsLocalController() || !PendingPossessions.Contains(Controller) || PendingGameplayUnloadPlayers.Contains(Controller)
		|| PendingReconnectRequestIds.FindRef(Controller) != ReconnectRequestId || ConfirmedPawn)
	{
		return;
	}
	if (!bReady)
	{
		ReadyArenaPlacementPlayers.Remove(Controller);
	}
	else if (!ReadyArenaPlacementPlayers.Contains(Controller))
	{
		ReadyArenaPlacementPlayers.Add(Controller);
		MarkArenaReloadProgress();
		OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Server] ACK Gen=%u Revision=%u PC=%s"),
			Generation, Revision, *GetNameSafe(Controller));
		TryCompleteArenaPossessions();
	}
}

bool AOutlierGameMode::ResolveCheckpointTransform(AController* Controller, FTransform& OutTransform) const
{
	const AOutlierPlayerState* PS = Controller
		? Controller->GetPlayerState<AOutlierPlayerState>()
		: nullptr;

	if (!PS || !PS->GetCheckpointData().IsValid())
	{
		return false;
	}

	const FOutlierCheckpointData& Data = PS->GetCheckpointData();

	const UWorld* World = GetWorld();
	const UOutlierArenaSubsystem* ArenaSubsystem = World ? World->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ArenaSubsystem || !ArenaSubsystem->GetArenaLoadedLevel())
	{
		return false;
	}

	TArray<AActor*> Checkpoints;
	UGameplayStatics::GetAllActorsOfClass(
		GetWorld(),
		AOutlierCheckpoint::StaticClass(),
		Checkpoints
	);

	for (AActor* Actor : Checkpoints)
	{
		const AOutlierCheckpoint* Checkpoint = Cast<AOutlierCheckpoint>(Actor);
		if (!Checkpoint)
		{
			continue;
		}

		// 체크포인트는 게임플레이 서브레벨 중 하나에 둔다. Title 액터는 제외한다.
		if (!ArenaSubsystem->IsActorOwnedByArena(Checkpoint))
		{
			continue;
		}

		if (Checkpoint->GetCheckpointId() == Data.CheckpointId)
		{
			OutTransform = Checkpoint->GetSpawnTransform();
			return true;
		}
	}

	return false;
}

FString AOutlierGameMode::GetPlayerSaveId(AController* Controller) const
{
	if (!Controller)
	{
		return TEXT("InvalidPlayer");
	}

	if (APlayerState* PS = Controller->PlayerState)
	{
		const FString PlayerName = PS->GetPlayerName();
		if (!PlayerName.IsEmpty())
		{
			return PlayerName;
		}

		return FString::Printf(TEXT("Player_%d"), PS->GetPlayerId());
	}

	return Controller->GetName();
}

AOutlierPlayerState* AOutlierGameMode::FindPairedPlayerState(const AOutlierPlayerState& State) const
{
	if (State.IsShooterPlayer())
	{
		return FindPairPlayerState(State.GetPairId(), EOutlierPlayerRole::Partner);
	}
	if (State.IsPartnerPlayer())
	{
		return FindPairPlayerState(State.GetPairId(), EOutlierPlayerRole::Shooter);
	}
	return nullptr;
}

AOutlierPlayerState* AOutlierGameMode::FindPairPlayerState(int32 PairId, EOutlierPlayerRole PlayerRole) const
{
	if (PairId == INDEX_NONE || !GameState)
	{
		return nullptr;
	}

	for (APlayerState* RawPlayerState : GameState->PlayerArray)
	{
		AOutlierPlayerState* PS = Cast<AOutlierPlayerState>(RawPlayerState);
		if (PS && PS->GetPairId() == PairId && PS->GetPlayerRole() == PlayerRole)
		{
			return PS;
		}
	}

	return nullptr;
}

AController* AOutlierGameMode::GetControllerFromPlayerState(AOutlierPlayerState* PlayerState) const
{
	return PlayerState ? Cast<AController>(PlayerState->GetOwner()) : nullptr;
}

bool AOutlierGameMode::BuildFixedRestoreLoadout(FOutlierLoadoutSnapshot& Snapshot) const
{
	const AWeaponBase* Rifle = RestoreRifleClass ? RestoreRifleClass->GetDefaultObject<AWeaponBase>() : nullptr;
	const AWeaponBase* Pistol = RestorePistolClass ? RestorePistolClass->GetDefaultObject<AWeaponBase>() : nullptr;
	UClass* LegacyClass = RestorePartnerWeaponClass.Get();
	const bool bLegacyLaser = LegacyClass && LegacyClass->IsChildOf(ALaserWeapon::StaticClass());
	UClass* PartnerPistolClass = RestorePartnerPistolClass.Get();
	UClass* PartnerLaserClass = RestorePartnerLaserClass.Get();
	if (!PartnerPistolClass)
	{
		PartnerPistolClass = LegacyClass && !bLegacyLaser ? LegacyClass : nullptr;
	}
	if (!PartnerLaserClass)
	{
		PartnerLaserClass = bLegacyLaser ? LegacyClass : nullptr;
	}
	if (!Rifle || !Pistol || !PartnerPistolClass || !PartnerLaserClass
		|| RestoreRifleClass->HasAnyClassFlags(CLASS_Abstract)
		|| RestorePistolClass->HasAnyClassFlags(CLASS_Abstract)
		|| PartnerPistolClass->HasAnyClassFlags(CLASS_Abstract)
		|| PartnerLaserClass->HasAnyClassFlags(CLASS_Abstract)
		|| Rifle->GetWeaponType() != EWeaponType::Rifle
		|| Pistol->GetWeaponType() != EWeaponType::Pistol)
	{
		UE_LOG(LogTemp, Error, TEXT("[FixedLoadout] Set concrete Shooter Rifle/Pistol and Partner Pistol/Laser classes in GameMode Loadout Restore. Mode=%s Rifle=%s Pistol=%s PartnerPistol=%s PartnerLaser=%s"),
			*GetPathNameSafe(GetClass()),
			*GetNameSafe(RestoreRifleClass.Get()), *GetNameSafe(RestorePistolClass.Get()),
			*GetNameSafe(PartnerPistolClass), *GetNameSafe(PartnerLaserClass));
		return false;
	}

	Snapshot.SlotSnapshots.SetNum(static_cast<int32>(EWeaponSlot::Max));
	FOutlierWeaponSnapshot& Primary = Snapshot.SlotSnapshots[static_cast<int32>(EWeaponSlot::Primary)];
	Primary.WeaponClass = RestoreRifleClass;
	Primary.CurrentAmmo = INDEX_NONE;
	FOutlierWeaponSnapshot& Secondary = Snapshot.SlotSnapshots[static_cast<int32>(EWeaponSlot::Secondary)];
	Secondary.WeaponClass = RestorePistolClass;
	Secondary.CurrentAmmo = INDEX_NONE;
	Snapshot.PartnerPistolClass = PartnerPistolClass;
	Snapshot.PartnerLaserClass = PartnerLaserClass;
	Snapshot.PartnerWeaponClass = nullptr;
	Snapshot.CurrentSlot = EWeaponSlot::Primary;
	return true;
}

void AOutlierGameMode::RestorePairLoadout(
	AOutlierPlayerState* ShooterPlayerState,
	AShooterCharacter* Shooter,
	APartnerCharacter* Partner,
	bool bRestoreCheckpointAmmo)
{
	if (!ShooterPlayerState)
	{
		return;
	}

	// 획득/미획득 모두 Mesh와 ABP를 무기보다 먼저 복원한다. 지급 연출이나 성공 이벤트는 재실행하지 않는다.
	if (Shooter && !Shooter->SetSuitPresentation(
		ShooterPlayerState->GetAcquiredSuit(),
		ShooterPlayerState->GetSuitFirstPersonMesh(),
		ShooterPlayerState->GetSuitThirdPersonMesh()))
	{
		UE_LOG(LogTemp, Error, TEXT("[RestorePairLoadout] Presentation restore failed Shooter=%s Acquired=%d"),
			*GetNameSafe(Shooter), ShooterPlayerState->GetAcquiredSuit() ? 1 : 0);
		return;
	}

	// 값으로 복사한다. 아래 RestoreLoadout 이 슬롯을 채우면서 PlayerState 의 스냅샷을
	// 다시 쓰기 때문에, 참조를 들고 있으면 Partner 분기에서 재할당된 메모리를 읽게 된다.
	const FOutlierLoadoutSnapshot Snapshot = ShooterPlayerState->GetLoadoutSnapshot();
	if (Snapshot.IsEmpty())
	{
		// 최초 스폰에는 기록이 없다. 무기 복원만 건너뛴다 (슈트는 위에서 이미 처리).
		return;
	}

	if (UShooterInventoryComponent* Inventory = Shooter ? Shooter->GetInventoryComponent() : nullptr)
	{
		Inventory->RestoreLoadout(Snapshot, bRestoreCheckpointAmmo);
	}

	if (!Partner || (!Snapshot.PartnerPistolClass && !Snapshot.PartnerLaserClass && !Snapshot.PartnerWeaponClass))
	{
		return;
	}

	// 이전 단일 무기 기록은 종류에 맞는 슬롯에 복원하고, 빠진 무기만 GameMode 설정으로 채운다.
	UClass* LegacyClass = Snapshot.PartnerWeaponClass.Get();
	const bool bLegacyLaser = LegacyClass && LegacyClass->IsChildOf(ALaserWeapon::StaticClass());
	UClass* PistolClass = Snapshot.PartnerPistolClass.Get();
	UClass* LaserClass = Snapshot.PartnerLaserClass.Get();
	if (!PistolClass)
	{
		PistolClass = LegacyClass && !bLegacyLaser ? LegacyClass : RestorePartnerPistolClass.Get();
	}
	if (!LaserClass)
	{
		LaserClass = bLegacyLaser ? LegacyClass : RestorePartnerLaserClass.Get();
	}

	AWeaponBase* RestoredPistol = AWeaponBase::SpawnLoadoutWeapon(GetWorld(), PistolClass, Partner);
	AWeaponBase* RestoredLaser = AWeaponBase::SpawnLoadoutWeapon(GetWorld(), LaserClass, Partner);
	if (!Partner->EquipSuitWeapons(Cast<ARangedWeaponBase>(RestoredPistol), Cast<ALaserWeapon>(RestoredLaser)))
	{
		// 두 무기를 모두 장착할 수 있어야 한 번에 복원한다.
		if (RestoredPistol)
		{
			RestoredPistol->Destroy();
		}
		if (RestoredLaser)
		{
			RestoredLaser->Destroy();
		}
		UE_LOG(LogTemp, Error, TEXT("[RestorePairLoadout] Partner weapon restore failed Pistol=%s Laser=%s"),
			*GetNameSafe(PistolClass), *GetNameSafe(LaserClass));
	}
}

void AOutlierGameMode::RegisterSpawnedPair(
	AOutlierPlayerState* ShooterPlayerState,
	AOutlierPlayerState* PartnerPlayerState,
	AShooterCharacter* Shooter,
	APartnerCharacter* Partner)
{
	RefreshDeveloperConveniencePair(ShooterPlayerState, PartnerPlayerState);
	if (ShooterPlayerState)
	{
		ShooterPlayerState->SetShooterCharacter(Shooter);
		ShooterPlayerState->SetPartnerCharacter(Partner);
		ShooterPlayerState->SetSuitDisabledByPartnerBoundary(false);
	}

	if (PartnerPlayerState)
	{
		PartnerPlayerState->SetShooterCharacter(Shooter);
		PartnerPlayerState->SetPartnerCharacter(Partner);
		PartnerPlayerState->SetSuitDisabledByPartnerBoundary(false);
	}
}

bool AOutlierGameMode::BuildPairCheckpointSnapshot(
	AOutlierPlayerState* ShooterPlayerState,
	AOutlierPlayerState* PartnerPlayerState,
	FName CheckpointId,
	bool bInitialSnapshot,
	const FTransform& ShooterSpawn,
	const FTransform& PartnerSpawn,
	FOutlierCheckpointSnapshot& OutSnapshot) const
{
	if (!ShooterPlayerState || !PartnerPlayerState
		|| (!bInitialSnapshot && CheckpointId.IsNone()))
	{
		return false;
	}

	OutSnapshot = FOutlierCheckpointSnapshot();
	OutSnapshot.CheckpointId = CheckpointId;
	OutSnapshot.bInitialSnapshot = bInitialSnapshot;
	OutSnapshot.ShooterSpawnTransform = ShooterSpawn;
	OutSnapshot.PartnerSpawnTransform = PartnerSpawn;
	OutSnapshot.ShooterProgress.NodeCount = ShooterPlayerState->GetNodeCount();
	OutSnapshot.ShooterProgress.ActivatedUpgradeNodeIds =
		ShooterPlayerState->GetActivatedUpgradeNodeIds(EOutlierUpgradeRole::Shooter);
	// PlayerState의 일반 로드아웃 기록은 프리셋 리로드용이라 탄약을 일부러 갖지 않는다.
	// 체크포인트만 저장 순간의 살아 있는 Weapon Actor를 읽어 정확한 탄약을 남긴다.
	OutSnapshot.LoadoutSnapshot = ShooterPlayerState->GetLoadoutSnapshot();
	const AShooterCharacter* Shooter = ShooterPlayerState->GetShooterCharacter();
	const UShooterInventoryComponent* Inventory = Shooter
		? Shooter->GetInventoryComponent()
		: nullptr;
	if (!Inventory)
	{
		UE_LOG(LogTemp, Error,
			TEXT("[Checkpoint] Cannot capture live loadout without Shooter inventory PS=%s"),
			*GetNameSafe(ShooterPlayerState));
		return false;
	}
	Inventory->BuildLoadoutSnapshot(
		OutSnapshot.LoadoutSnapshot,
		/*bCaptureAmmo=*/true);
	OutSnapshot.SuitSnapshot.bAcquired = ShooterPlayerState->GetAcquiredSuit();
	OutSnapshot.SuitSnapshot.FirstPersonMesh = ShooterPlayerState->GetSuitFirstPersonMesh();
	OutSnapshot.SuitSnapshot.ThirdPersonMesh = ShooterPlayerState->GetSuitThirdPersonMesh();

	OutSnapshot.PartnerProgress.NodeCount = PartnerPlayerState->GetNodeCount();
	OutSnapshot.PartnerProgress.ActivatedUpgradeNodeIds =
		PartnerPlayerState->GetActivatedUpgradeNodeIds(EOutlierUpgradeRole::Partner);

	if (const UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>()
		: nullptr)
	{
		OutSnapshot.WorldProgress = SaveSubsystem->GetCurrentWorldProgress();
		OutSnapshot.RoomPhaseProgress = SaveSubsystem->GetCurrentRoomPhaseProgress();
		if (const URoomCombatSubsystem* Combat = GetWorld()->GetSubsystem<URoomCombatSubsystem>())
		{
			Combat->CaptureRoomPhaseProgressForCheckpoint(OutSnapshot.RoomPhaseProgress);
		}
		OutSnapshot.DestroyedTurretIds = SaveSubsystem->GetCurrentDestroyedTurretIds();
		OutSnapshot.FiredTutorialEvents = SaveSubsystem->GetFiredTutorialEvents();
	}
	if (const UEnemyAdaptationSubsystem* EnemyAdaptationSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UEnemyAdaptationSubsystem>()
		: nullptr)
	{
		OutSnapshot.GunAdaptationStack =
			EnemyAdaptationSubsystem->GetCurrentGunAdaptationStack();
	}

	return OutSnapshot.IsValid();
}

void AOutlierGameMode::CaptureInitialCheckpointSnapshot(
	AOutlierPlayerState* ShooterPlayerState,
	AOutlierPlayerState* PartnerPlayerState,
	AShooterCharacter* Shooter,
	APartnerCharacter* Partner)
{
	UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>()
		: nullptr;
	if (!SaveSubsystem || SaveSubsystem->HasInitialSnapshot() || !Shooter || !Partner)
	{
		return;
	}

	FOutlierCheckpointSnapshot Snapshot;
	if (BuildPairCheckpointSnapshot(
		ShooterPlayerState,
		PartnerPlayerState,
		NAME_None,
		true,
		Shooter->GetActorTransform(),
		Partner->GetActorTransform(),
		Snapshot))
	{
		SaveSubsystem->CaptureInitialSnapshot(Snapshot);
	}
}

void AOutlierGameMode::ResolveFallbackSpawnTransforms(
	AController* Requester,
	FTransform& OutShooterSpawn,
	FTransform& OutPartnerSpawn)
{
	// 1순위: 이 아레나 소속의 일반 PlayerStart (APresetPlayerStart는 제외된다)
	if (ResolveArenaSpawnTransforms(OutShooterSpawn, OutPartnerSpawn))
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[SpawnFallback] Using arena PlayerStart Shooter=%s"),
			*OutShooterSpawn.GetLocation().ToString());
		return;
	}

	// 2순위: 엔진 기본 탐색.
	AActor* FallbackStart = FindPlayerStart(Requester);
	OutShooterSpawn = FallbackStart ? FallbackStart->GetActorTransform() : FTransform::Identity;
	OutPartnerSpawn = OutShooterSpawn;
	OutPartnerSpawn.AddToTranslation(OutShooterSpawn.GetRotation().GetRightVector() * 150.0f);

	UE_LOG(LogTemp, Warning,
		TEXT("[SpawnFallback] No arena PlayerStart; using %s at %s"),
		FallbackStart ? *GetNameSafe(FallbackStart) : TEXT("world origin"),
		*OutShooterSpawn.GetLocation().ToString());
}

bool AOutlierGameMode::ResolveArenaSpawnTransforms(FTransform& OutShooterSpawn, FTransform& OutPartnerSpawn) const
{
	const UWorld* World = GetWorld();
	const UOutlierArenaSubsystem* ArenaSubsystem = World
		? World->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr;
	ULevel* ArenaLevel = ArenaSubsystem ? ArenaSubsystem->GetArenaLoadedLevel() : nullptr;

	if (!ArenaLevel)
	{
		UE_LOG(LogTemp, Warning, TEXT("[GameMode] ResolveArenaSpawnTransforms FAIL no ArenaLevel"));
		return false;
	}

	TArray<AActor*> PlayerStartActors;
	UGameplayStatics::GetAllActorsOfClass(
		World,
		APlayerStart::StaticClass(),
		PlayerStartActors
	);

	APlayerStart* ShooterStart = nullptr;
	APlayerStart* PartnerStart = nullptr;
	TArray<APlayerStart*> ArenaStarts;

	for (AActor* Actor : PlayerStartActors)
	{
		APlayerStart* PlayerStart = Cast<APlayerStart>(Actor);
		if (!PlayerStart)
		{
			continue;
		}

		// APresetPlayerStart는 APlayerStart 서브클래스라 GetAllActorsOfClass에 같이 잡힌다.
		// 그리드/지정 스테이지 선택용으로만 쓰이는 위치라 일반 아레나 시작점 후보에서 제외해야 한다.
		if (PlayerStart->IsA<APresetPlayerStart>())
		{
			continue;
		}

		// PlayerStart는 리로드하지 않는 Arena 지형 레벨에 둔다. Title 액터는 제외한다.
		if (!ArenaSubsystem->IsActorOwnedByArena(PlayerStart))
		{
			continue;
		}

		ArenaStarts.Add(PlayerStart);

		const FName StartTag = PlayerStart->PlayerStartTag;
		if (!ShooterStart && (StartTag == TEXT("Shooter") || StartTag == TEXT("Player1") || StartTag == TEXT("1P")))
		{
			ShooterStart = PlayerStart;
		}
		else if (!PartnerStart && (StartTag == TEXT("Partner") || StartTag == TEXT("Player2") || StartTag == TEXT("2P")))
		{
			PartnerStart = PlayerStart;
		}
	}

	if (!ShooterStart && ArenaStarts.Num() > 0)
	{
		ShooterStart = ArenaStarts[0];
	}

	if (!PartnerStart && ArenaStarts.Num() > 1)
	{
		PartnerStart = ArenaStarts[1];
	}

	if (!ShooterStart)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[GameMode] ResolveArenaSpawnTransforms FAIL no ShooterStart ArenaStartCount=%d"),
			ArenaStarts.Num());
		return false;
	}

	OutShooterSpawn = ShooterStart->GetActorTransform();
	if (PartnerStart)
	{
		OutPartnerSpawn = PartnerStart->GetActorTransform();
	}
	else
	{
		OutPartnerSpawn = OutShooterSpawn;
		OutPartnerSpawn.AddToTranslation(OutShooterSpawn.GetRotation().GetRightVector() * 150.0f);
	}

	return true;

}
