#include "Interaction/Level1SuitUpgradeDoor.h"
#include "Logging/OutlierLog.h"

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "Interaction/InteractableDoor.h"
#include "Network/OutlierArenaSubsystem.h"
#include "OutlierGameMode.h"
#include "OutlierPlayerState.h"
#include "Room/RoomTagComponent.h"
#include "Room/RoomCombatSubsystem.h"
#include "Room/RoomVolume.h"
#include "Save/OutlierSaveSubSystem.h"
#include "Save/OutlierCheckpoint.h"
#include "Shooter/ShooterCharacter.h"
#include "TimerManager.h"

// Level 1 진행의 서버 측 순서:
// 두 플레이어 입장 -> 문 닫힘 -> 선행 전투 해제 및 양쪽 업그레이드 UI 종료 -> 체크포인트 추가 저장
// -> 문 열림 완료와 차단막 활성화 -> 3초 뒤 첫 Wave 소환.
ALevel1SuitUpgradeDoor::ALevel1SuitUpgradeDoor()
{
	// 부모 Door의 Tick이 Timeline을 구동한다. 자식은 초기 문 상태만 바꾼다.
	bInitiallyOpen = false;
}

void ALevel1SuitUpgradeDoor::BeginPlay()
{
	Super::BeginPlay();
	if (!HasAuthority())
	{
		return;
	}

	if (!IsValid(TargetRoomVolume) || !TargetRoomVolume->GetRoomTag().IsValid()
		|| !IsValid(CombatRoomVolume) || !CombatRoomVolume->GetRoomTag().IsValid())
	{
		UE_LOG(LogTemp, Error, TEXT("[Level1Door] Invalid room setup. Door=%s EntryRoom=%s CombatRoom=%s"),
			*GetNameSafe(this), IsValid(TargetRoomVolume)
				? *TargetRoomVolume->GetRoomTag().ToString() : TEXT("None"),
			IsValid(CombatRoomVolume)
				? *CombatRoomVolume->GetRoomTag().ToString() : TEXT("None"));
		return;
	}
	if (!IsValid(EntranceCheckpoint))
	{
		UE_LOG(LogTemp, Error, TEXT("[Level1Door] Entrance checkpoint missing. Door=%s"), *GetNameSafe(this));
		return;
	}
	if (!EntranceCheckpoint->IsCheckpointCommitted())
	{
		EntranceCheckpoint->SetActivationConditionSatisfied(nullptr, true);
	}

	UOutlierArenaSubsystem* Arena = GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
	if (!Arena)
	{
		UE_LOG(LogTemp, Error, TEXT("[Level1Door] Arena missing. Door=%s"), *GetNameSafe(this));
		return;
	}

	GameplayGeneration = Arena->GetGameplayGeneration();
	ArenaSubsystem = Arena;
	GameMode = GetWorld()->GetAuthGameMode<AOutlierGameMode>();
	// PlayerState 구독 중 EvaluateEntry가 호출되므로, 그 전에 리로드 대기 상태를 정한다.
	const AOutlierGameMode* Mode = GameMode.Get();
	bAwaitingGameplayReady = Arena->GetGameplayReloadPhase() != EOutlierGameplayReloadPhase::Ready
		|| (Mode && Mode->GetCombatPhaseCompletionBlockReason());
	CombatSubsystem = GetWorld()->GetSubsystem<URoomCombatSubsystem>();
	if (!CombatSubsystem.IsValid())
	{
		UE_LOG(LogTemp, Error, TEXT("[Level1Door] RoomCombat missing. Door=%s"), *GetNameSafe(this));
		return;
	}
	// RoomVolume은 입장, PlayerState는 UI 완료, 부모 Door는 연출 완료를 각각 알린다.
	// 이 자식은 순서만 조합하고 메시/Timeline은 부모 구현을 그대로 사용한다.
	Arena->OnArenaGameplayReloadStarted.AddUObject(this, &ThisClass::OnArenaReloadStarted);
	Arena->OnArenaGameplayReady.AddUObject(this, &ThisClass::OnArenaGameplayReady);
	if (AOutlierGameMode* ServerGameMode = GameMode.Get())
	{
		ServerGameMode->OnPairGameplayReady.AddUObject(this, &ThisClass::OnArenaGameplayReady);
	}
	CombatSubsystem->OnRoomStartReadinessChanged.AddUObject(
		this, &ThisClass::OnRoomStartReadinessChanged);
	CombatSubsystem->OnCombatEvent.AddDynamic(this, &ThisClass::OnCombatEvent);
	OnDoorMotionFinished.AddUObject(this, &ThisClass::HandleDoorMotionFinished);
	OnDoorSafetyReopenStarted.AddUObject(this, &ThisClass::HandleDoorSafetyReopenStarted);
	EntranceCheckpoint->OnCheckpointCommitted.AddUObject(
		this, &ThisClass::OnEntranceCheckpointCommitted);
	TargetRoomVolume->OnRoomActorOverlapChanged.AddUObject(this, &ThisClass::OnRoomOverlapChanged);
	ActorSpawnedHandle = GetWorld()->AddOnActorSpawnedHandler(
		FOnActorSpawned::FDelegate::CreateUObject(this, &ThisClass::ObservePlayerState));
	// 문보다 먼저 생긴 PlayerState와 나중에 접속한 PlayerState를 모두 구독한다.
	for (TActorIterator<AOutlierPlayerState> It(GetWorld()); It; ++It)
	{
		ObservePlayerState(*It);
	}
	// 리로드 중 새로 로드된 문은 이전 상태를 입장 조건으로 해석하지 않는다.
	if (!bAwaitingGameplayReady)
	{
		ReconcileRestoredProgress();
	}
	// RoomVolume과 PlayerState의 BeginPlay 순서와 무관하게 초기 입장을 한 번 더 판정한다.
	GetWorld()->GetTimerManager().SetTimerForNextTick(
		FTimerDelegate::CreateUObject(this, &ThisClass::EvaluateEntry));
}

void ALevel1SuitUpgradeDoor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(EntryRecheckTimer);
		World->GetTimerManager().ClearTimer(UpgradeSaveRetryTimer);
		if (ActorSpawnedHandle.IsValid())
		{
			World->RemoveOnActorSpawnedHandler(ActorSpawnedHandle);
		}
	}
	if (ArenaSubsystem.IsValid())
	{
		ArenaSubsystem->OnArenaGameplayReloadStarted.RemoveAll(this);
		ArenaSubsystem->OnArenaGameplayReady.RemoveAll(this);
	}
	if (AOutlierGameMode* ServerGameMode = GameMode.Get())
	{
		ServerGameMode->OnPairGameplayReady.RemoveAll(this);
	}
	OnDoorMotionFinished.RemoveAll(this);
	OnDoorSafetyReopenStarted.RemoveAll(this);
	if (IsValid(EntranceCheckpoint))
	{
		EntranceCheckpoint->OnCheckpointCommitted.RemoveAll(this);
	}
	if (CombatSubsystem.IsValid())
	{
		CombatSubsystem->OnRoomStartReadinessChanged.RemoveAll(this);
		CombatSubsystem->OnCombatEvent.RemoveDynamic(this, &ThisClass::OnCombatEvent);
	}
	if (IsValid(TargetRoomVolume))
	{
		TargetRoomVolume->OnRoomActorOverlapChanged.RemoveAll(this);
	}
	for (const TWeakObjectPtr<AOutlierPlayerState>& PlayerState : ObservedPlayerStates)
	{
		if (PlayerState.IsValid())
		{
			PlayerState->OnPlayerRoleChanged.RemoveAll(this);
			PlayerState->OnPlayerCharactersChanged.RemoveAll(this);
			PlayerState->OnStatAllocatorUICompleted.RemoveAll(this);
		}
	}
	Super::EndPlay(EndPlayReason);
}

void ALevel1SuitUpgradeDoor::ObservePlayerState(AActor* Actor)
{
	AOutlierPlayerState* PlayerState = Cast<AOutlierPlayerState>(Actor);
	if (!PlayerState || ObservedPlayerStates.ContainsByPredicate(
		[PlayerState](const TWeakObjectPtr<AOutlierPlayerState>& Observed)
		{
			return Observed.Get() == PlayerState;
		}))
	{
		return;
	}
	ObservedPlayerStates.Add(PlayerState);
	PlayerState->OnPlayerRoleChanged.AddUObject(this, &ThisClass::OnPlayerStateChanged);
	PlayerState->OnPlayerCharactersChanged.AddUObject(this, &ThisClass::OnPlayerStateChanged);
	PlayerState->OnStatAllocatorUICompleted.AddUObject(this, &ThisClass::OnUICompleted);
	EvaluateEntry();
}

void ALevel1SuitUpgradeDoor::OnPlayerStateChanged(AOutlierPlayerState* PlayerState)
{
	(void)PlayerState;
	EvaluateEntry();
}

void ALevel1SuitUpgradeDoor::OnUICompleted(AOutlierPlayerState* PlayerState, uint32 CompletedGeneration)
{
	OUTLIER_LOG(Interaction, LogTemp, Display,
		TEXT("[Level1Door] UI completed signal. Door=%s PlayerState=%s CompletedGeneration=%u CurrentGeneration=%u Sealed=%d CloseFinished=%d"),
		*GetNameSafe(this), *GetNameSafe(PlayerState), CompletedGeneration,
		GameplayGeneration, bEntrySealed, bCloseFinished);
	if (CompletedGeneration == GameplayGeneration)
	{
		EvaluateReopen();
	}
}

void ALevel1SuitUpgradeDoor::OnRoomOverlapChanged(AActor* Actor, bool bEntered)
{
	if (Cast<AShooterCharacter>(Actor) || Cast<APartnerCharacter>(Actor))
	{
		const TWeakObjectPtr<AActor> Player(Actor);
		if (bEntered)
		{
			OverlappingPlayers.Add(Player);
		}
		else
		{
			OverlappingPlayers.Remove(Player);
		}
		OUTLIER_LOG(Interaction, LogTemp, Display,
			TEXT("[Level1Door] Room overlap. Door=%s Room=%s Actor=%s Entered=%d Generation=%u Ready=%d Sealed=%d"),
			*GetNameSafe(this), IsValid(TargetRoomVolume)
				? *TargetRoomVolume->GetRoomTag().ToString() : TEXT("None"),
			*GetNameSafe(Actor), bEntered, GameplayGeneration,
			!bAwaitingGameplayReady, bEntrySealed);
	}
	// 입장/퇴장 모두 현재 페어 위치를 다시 판정한다. 태그만 남은 이전 위치는 인정하지 않는다.
	AbortEntryIfPairOutside();
	EvaluateEntry();
}

void ALevel1SuitUpgradeDoor::HandleSafetyReentry(AActor* Actor, bool bEntered)
{
	if (!HasAuthority() || bAwaitingGameplayReady || !bEntryCloseRejected
		|| !IsValid(Actor) || !IsValid(TargetRoomVolume) || !ArenaSubsystem.IsValid()
		|| GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		return;
	}
	AOutlierPlayerState* Shooter = nullptr;
	AOutlierPlayerState* Partner = nullptr;
	if (!FindPair(Shooter, Partner)
		|| (Actor != Shooter->GetShooterCharacter() && Actor != Partner->GetPartnerCharacter()))
	{
		return;
	}
	const ACharacter* Character = Cast<ACharacter>(Actor);
	const UCapsuleComponent* Capsule = Character ? Character->GetCapsuleComponent() : nullptr;
	const UBoxComponent* Box = Cast<UBoxComponent>(TargetRoomVolume->GetRootComponent());
	if (!Capsule || !Box)
	{
		return;
	}
	const bool bBodyOverlapsRoom = Box->OverlapComponent(
		Capsule->GetComponentLocation(), Capsule->GetComponentQuat(), Capsule->GetCollisionShape());
	const TWeakObjectPtr<AActor> Player(Actor);
	if (!bEntered)
	{
		// 장식 메시의 EndOverlap이나 문턱에 걸친 캡슐은 실제 퇴장이 아니다.
		// 현재 페어 중 한 명의 몸체가 완전히 나간 경우만 그 Pawn의 재입장을 기다린다.
		if (!bBodyOverlapsRoom)
		{
			SafetyReentryPlayers.Add(Player);
			LogEntryStatus(TEXT("SafetyPlayerLeft"), Shooter, Partner);
		}
		return;
	}
	if (!SafetyReentryPlayers.Contains(Player) || !bBodyOverlapsRoom)
	{
		return;
	}

	// 실제 재입장 한 번으로 요청을 소비한다. 아직 안전 개방 중이면 보류하지 않으므로
	// 열린 뒤 다시 퇴장/재입장해야 한다. 완료 콜백이나 UI 이벤트는 이 대기를 해제하지 않는다.
	// 다른 플레이어의 퇴장 기록은 유지하여 각자의 재입장 시점을 독립적으로 판정한다.
	SafetyReentryPlayers.Remove(Player);
	if (!IsDoorOpen() || IsActorTickEnabled())
	{
		LogEntryStatus(TEXT("SafetyReentryDuringMotion"), Shooter, Partner);
		return;
	}
	SafetyReentryPlayers.Reset();
	bEntryCloseRejected = false;
	LogEntryStatus(TEXT("SafetyNewEntryRequest"), Shooter, Partner);
	// 이후 기존 입장 경로가 두 캡슐의 완전한 입장과 보호 검사를 확인한다.
	// BeginOverlap 시 문턱에 걸쳐 있으면 기존 EntryRecheckTimer만 사용한다.
}

void ALevel1SuitUpgradeDoor::OnRoomStartReadinessChanged(FGameplayTag ChangedRoomTag)
{
	if (IsValid(CombatRoomVolume) && ChangedRoomTag == CombatRoomVolume->GetRoomTag())
	{
		OUTLIER_LOG(Interaction, LogTemp, Display,
			TEXT("[Level1Door] Room readiness changed. Door=%s Room=%s OpenFinished=%d CombatStarted=%d Generation=%u"),
			*GetNameSafe(this), *ChangedRoomTag.ToString(), bOpenFinished,
			bCombatStartSucceeded, GameplayGeneration);
		EvaluateReopen();
		TryStartCombat();
	}
}

void ALevel1SuitUpgradeDoor::OnEntranceCheckpointCommitted(AOutlierCheckpoint* Checkpoint)
{
	if (HasAuthority() && Checkpoint == EntranceCheckpoint && !bAwaitingGameplayReady)
	{
		TryStartCombat();
	}
}

void ALevel1SuitUpgradeDoor::OnCombatEvent(
	FGameplayTag EventRoomTag, ERoomCombatEvent Event,
	int32 CombatPhaseIndex, int32 EventGeneration)
{
	(void)EventRoomTag;
	(void)CombatPhaseIndex;
	if (EventGeneration == static_cast<int32>(GameplayGeneration)
		&& Event != ERoomCombatEvent::SequenceStarted)
	{
		// 다른 Room이 끝난 뒤 서버의 단일 활성 전투 슬롯이 비면 대기 중인 문을 다시 확인한다.
		// Phase 완료 경계도 여기로 들어온다. 상태가 확정된 뒤 저장부터 재평가한다.
		EvaluateReopen();
		TryStartCombat();
	}
}

void ALevel1SuitUpgradeDoor::OnArenaReloadStarted(uint32 NewGeneration)
{
	GetWorldTimerManager().ClearTimer(EntryRecheckTimer);
	GetWorldTimerManager().ClearTimer(UpgradeSaveRetryTimer);
	OverlappingPlayers.Reset();
	SafetyReentryPlayers.Reset();
	// 이전 문/위젯 콜백이 다음 플레이 세대의 진행 플래그를 재사용하지 못하게 끊는다.
	GameplayGeneration = NewGeneration;
	bEntrySealed = false;
	bCloseFinished = false;
	bReopenRequested = false;
	bEntryCloseRejected = false;
	bOpenFinished = false;
	bUpgradeSaveCommitted = false;
	bCombatStartSucceeded = false;
	bCombatStartInProgress = false;
	bAwaitingGameplayReady = true;
	LastEntryStatus.Reset();
	if (IsValid(EntranceCheckpoint) && !EntranceCheckpoint->IsCheckpointCommitted())
	{
		EntranceCheckpoint->SetActivationConditionSatisfied(nullptr, true);
	}
}

void ALevel1SuitUpgradeDoor::OnArenaGameplayReady(uint32 ReadyGeneration)
{
	if (!HasAuthority() || !bAwaitingGameplayReady || ReadyGeneration != GameplayGeneration)
	{
		return;
	}
	// 서버 레벨이 먼저 준비돼도 새 Pawn 배치와 전환 해제가 끝날 때까지 문 진행을 복원하지 않는다.
	const AOutlierGameMode* Mode = GameMode.Get();
	if (Mode && Mode->GetCombatPhaseCompletionBlockReason())
	{
		return;
	}
	bAwaitingGameplayReady = false;
	ReconcileRestoredProgress();
}

void ALevel1SuitUpgradeDoor::ReconcileRestoredProgress()
{
	if (!HasAuthority() || !IsValid(CombatRoomVolume) || !ArenaSubsystem.IsValid()
		|| GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		return;
	}
	UOutlierSaveSubSystem* Save = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr;
	const FGameplayTag RoomTag = CombatRoomVolume->GetRoomTag();
	const bool bEncounterCleared = Save && Save->HasWorldProgress(
		EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName());
	const bool bRestoredOpen = Save && !DoorId.IsNone() && Save->HasWorldProgress(
		EOutlierWorldProgressType::OpenedDoor, DoorId);
	FOutlierCheckpointSnapshot RestoreSnapshot;
	const bool bSavedPastEntrance = Save && Save->GetRestoreSnapshot(RestoreSnapshot)
		&& !RestoreSnapshot.bInitialSnapshot && IsValid(EntranceCheckpoint)
		&& RestoreSnapshot.CheckpointId != EntranceCheckpoint->GetCheckpointId();
	const FOutlierRoomPhaseProgress* PhaseProgress = Save
		? Save->GetCurrentRoomPhaseProgress().Find(RoomTag) : nullptr;
	const int32 DoorPhaseIndex = CombatSubsystem.IsValid()
		? CombatSubsystem->GetFirstExternalTriggerPhaseIndex(RoomTag) : INDEX_NONE;
	// Phase0 경계 저장도 입구와 다른 ID를 쓴다. ID만으로 본 전투가 시작됐다고 보지 않는다.
	// 구버전 저장에 차수 정보가 없을 때만 기존 입구 ID 판정을 사용한다.
	const bool bSavedCombatStarted = PhaseProgress
		? (PhaseProgress->bResumeCurrentPhase || PhaseProgress->bTriggeredSequenceActive
			|| (DoorPhaseIndex != INDEX_NONE && PhaseProgress->NextPhaseIndex > DoorPhaseIndex))
		: bSavedPastEntrance;

	// Suit 보유만으로 입장 연출을 건너뛰지 않는다. 저장된 문 열림 또는 전투 완료만
	// 연출이 이미 끝났다는 근거로 사용한다.
	if (bRestoredOpen || bEncounterCleared)
	{
		SnapDoorState(true);
		bEntrySealed = true;
		bCloseFinished = true;
		bReopenRequested = true;
		bOpenFinished = true;
		bUpgradeSaveCommitted = true;
		bCombatStartSucceeded = bEncounterCleared || bSavedCombatStarted;
		OUTLIER_LOG(Interaction, LogTemp, Display,
			TEXT("[Level1Door] Progress restored. Door=%s Room=%s Generation=%u Open=%d EncounterCleared=%d"),
			*GetNameSafe(this), *RoomTag.ToString(), GameplayGeneration,
			bRestoredOpen, bEncounterCleared);
		if (!bCombatStartSucceeded && IsValid(EntranceCheckpoint))
		{
			EntranceCheckpoint->SetCombatRoomTag(RoomTag);
			if (!EntranceCheckpoint->IsCheckpointCommitted())
			{
				EntranceCheckpoint->SetActivationConditionSatisfied(nullptr, true);
			}
			TryStartCombat();
		}
		return;
	}

	// 문 열림 기록이 없는 복귀는 Suit 보유 여부와 무관하게 입장을 다시 판정한다.
	SnapDoorState(bInitiallyOpen);
	EvaluateEntry();
}

bool ALevel1SuitUpgradeDoor::FindPair(
	AOutlierPlayerState*& OutShooter, AOutlierPlayerState*& OutPartner) const
{
	OutShooter = nullptr;
	OutPartner = nullptr;
	for (TActorIterator<AOutlierPlayerState> It(GetWorld()); It; ++It)
	{
		AOutlierPlayerState* Candidate = *It;
		if (Candidate->GetPairId() == INDEX_NONE)
		{
			continue;
		}
		if (Candidate->GetPlayerRole() == EOutlierPlayerRole::Shooter
			&& IsValid(Candidate->GetShooterCharacter()))
		{
			OutShooter = Candidate;
		}
		else if (Candidate->GetPlayerRole() == EOutlierPlayerRole::Partner
			&& IsValid(Candidate->GetPartnerCharacter()))
		{
			OutPartner = Candidate;
		}
	}
	return OutShooter && OutPartner && OutShooter->GetPairId() == OutPartner->GetPairId();
}

bool ALevel1SuitUpgradeDoor::IsInsideRoom(const AActor* Character) const
{
	if (!IsValid(Character) || !IsValid(TargetRoomVolume)
		|| !TargetRoomVolume->ContainsWorldLocation(Character->GetActorLocation()))
	{
		return false;
	}
	const ACharacter* Pawn = Cast<ACharacter>(Character);
	const UCapsuleComponent* Capsule = Pawn ? Pawn->GetCapsuleComponent() : nullptr;
	const UBoxComponent* Box = Cast<UBoxComponent>(TargetRoomVolume->GetRootComponent());
	if (!Capsule || !Box)
	{
		return false;
	}
	// 닫힘 애니메이션 전에 캡슐 전체가 Box 안에 있어야 한다. 회전된 Box의 각 축에
	// 캡슐의 수직 선분과 구형 반경을 투영해 문턱이나 천장에 걸친 상태를 제외한다.
	const FVector CenterOffset = Capsule->GetComponentLocation() - Box->GetComponentLocation();
	const FVector Extent = Box->GetScaledBoxExtent();
	const float Radius = Capsule->GetScaledCapsuleRadius();
	const float SegmentHalfLength = FMath::Max(0.0f, Capsule->GetScaledCapsuleHalfHeight() - Radius);
	const FVector BoxAxes[] = { Box->GetForwardVector(), Box->GetRightVector(), Box->GetUpVector() };
	for (int32 AxisIndex = 0; AxisIndex < 3; ++AxisIndex)
	{
		const float CapsuleReach = Radius
			+ FMath::Abs(FVector::DotProduct(BoxAxes[AxisIndex], Capsule->GetUpVector())) * SegmentHalfLength;
		if (FMath::Abs(FVector::DotProduct(CenterOffset, BoxAxes[AxisIndex])) + CapsuleReach
			> Extent[AxisIndex])
		{
			return false;
		}
	}
	const URoomTagComponent* Room = Cast<URoomTagComponent>(
		Character->GetComponentByClass(URoomTagComponent::StaticClass()));
	return Room && Room->GetCurrentRoomTag() == TargetRoomVolume->GetRoomTag();
}

void ALevel1SuitUpgradeDoor::ScheduleEntryRecheck()
{
	if (!GetWorldTimerManager().IsTimerActive(EntryRecheckTimer))
	{
		GetWorldTimerManager().SetTimer(EntryRecheckTimer,
			this, &ThisClass::EvaluateEntry, 0.1f, true);
	}
}

void ALevel1SuitUpgradeDoor::EvaluateEntry()
{
	if (!HasAuthority() || bAwaitingGameplayReady || bEntrySealed
		|| !IsValid(TargetRoomVolume) || !ArenaSubsystem.IsValid()
		|| GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		GetWorldTimerManager().ClearTimer(EntryRecheckTimer);
		return;
	}
	AOutlierPlayerState* Shooter = nullptr;
	AOutlierPlayerState* Partner = nullptr;
	// RoomTag만 일치해서는 부족하다. 두 캡슐 모두 Volume 안에 들어온 뒤 닫힘 애니메이션을 시작한다.
	if (!FindPair(Shooter, Partner))
	{
		GetWorldTimerManager().ClearTimer(EntryRecheckTimer);
		LogEntryStatus(TEXT("PairNotReady"), Shooter, Partner);
		return;
	}
	if (!IsInsideRoom(Shooter->GetShooterCharacter())
		|| !IsInsideRoom(Partner->GetPartnerCharacter()))
	{
		// 캡슐이 Box 경계에 닿으면 RoomTag가 먼저 바뀌지만 몸 전체는 아직 밖일 수 있다.
		// 실제 오버랩 중인 두 플레이어만 재검사해 방 밖에서 타이머가 계속 도는 일을 막는다.
		if (OverlappingPlayers.Contains(TWeakObjectPtr<AActor>(Shooter->GetShooterCharacter()))
			&& OverlappingPlayers.Contains(TWeakObjectPtr<AActor>(Partner->GetPartnerCharacter())))
		{
			ScheduleEntryRecheck();
		}
		else
		{
			GetWorldTimerManager().ClearTimer(EntryRecheckTimer);
		}
		LogEntryStatus(TEXT("PlayerOutsideOrRoomTagMismatch"), Shooter, Partner);
		return;
	}
	if (!HasMovementCurve())
	{
		GetWorldTimerManager().ClearTimer(EntryRecheckTimer);
		LogEntryStatus(TEXT("DoorClosedOrCurveMissing"), Shooter, Partner);
		UE_LOG(LogTemp, Error, TEXT("[Level1Door] Cannot close door. Door=%s Room=%s Generation=%u Open=%d Curve=%d"),
			*GetNameSafe(this), *TargetRoomVolume->GetRoomTag().ToString(), GameplayGeneration,
			IsDoorOpen(), HasMovementCurve());
		return;
	}
	// 기본 닫힘 상태에서는 닫힘 연출 없이 UI 종료와 추가 저장을 기다린다.
	if (!IsDoorOpen() && !IsActorTickEnabled())
	{
		GetWorldTimerManager().ClearTimer(EntryRecheckTimer);
		bEntrySealed = true;
		bCloseFinished = true;
		EvaluateReopen();
		return;
	}
	// 안전 개방은 정상 완료 콜백을 보내지 않는다. 완전히 열린 뒤 타이머에서 재시도한다.
	// 열리는 중에는 안전 범위가 비어도 문을 다시 닫는 방향으로 반전하지 않는다.
	if (IsActorTickEnabled())
	{
		ScheduleEntryRecheck();
		LogEntryStatus(TEXT("WaitingForDoorOpen"), Shooter, Partner);
		return;
	}

	// 여기서는 닫기만 요청한다. 닫힘 완료 전에는 UI가 모두 끝나도 재개방하지 않는다.
	if (!TrySetDoorOpen(false))
	{
		// 두 플레이어가 방 안에 있는 동안 안전 범위가 비는 시점을 기다린다.
		ScheduleEntryRecheck();
		LogEntryStatus(TEXT("WaitingForSafetyClearance"), Shooter, Partner);
		return;
	}
	GetWorldTimerManager().ClearTimer(EntryRecheckTimer);
	bEntrySealed = true;
	OUTLIER_LOG(Interaction, LogTemp, Display, TEXT("[Level1Door] Entry sealed. Door=%s Room=%s Generation=%u"),
		*GetNameSafe(this), *TargetRoomVolume->GetRoomTag().ToString(), GameplayGeneration);
}

bool ALevel1SuitUpgradeDoor::AbortEntryIfPairOutside()
{
	if (!HasAuthority() || bAwaitingGameplayReady || !bEntrySealed || bReopenRequested
		|| !ArenaSubsystem.IsValid() || GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		return false;
	}
	// 퇴장 오버랩이 문 Tick보다 먼저 올 수 있다. 보호 대상이 경로에 있다면
	// 기존 즉시 Snap보다 안전 반전을 우선해 현재 위치에서 열고 입장을 다시 확인한다.
	if (TrySafetyReopen())
	{
		return true;
	}

	AOutlierPlayerState* Shooter = nullptr;
	AOutlierPlayerState* Partner = nullptr;
	if (FindPair(Shooter, Partner)
		&& IsInsideRoom(Shooter->GetShooterCharacter())
		&& IsInsideRoom(Partner->GetPartnerCharacter()))
	{
		return false;
	}

	// 닫는 중에 한 명이 빠졌다면 입장 확정을 되돌린다. Snap은 문 개방 완료/저장 이벤트를 만들지 않는다.
	UE_LOG(LogTemp, Warning,
		TEXT("[Level1Door] Entry cancelled. Door=%s Room=%s Generation=%u CloseFinished=%d ShooterInside=%d PartnerInside=%d"),
		*GetNameSafe(this), IsValid(TargetRoomVolume)
			? *TargetRoomVolume->GetRoomTag().ToString() : TEXT("None"),
		GameplayGeneration, bCloseFinished,
		Shooter && IsInsideRoom(Shooter->GetShooterCharacter()),
		Partner && IsInsideRoom(Partner->GetPartnerCharacter()));
	bEntrySealed = false;
	bCloseFinished = false;
	SnapDoorState(true);
	EvaluateEntry();
	return true;
}

void ALevel1SuitUpgradeDoor::LogEntryStatus(
	const TCHAR* Reason, const AOutlierPlayerState* Shooter, const AOutlierPlayerState* Partner)
{
	if (!OUTLIER_LOG_ACTIVE(Interaction, LogTemp, Display)) return;
	const auto DescribePlayer = [this](const AOutlierPlayerState* PlayerState, const AActor* Character)
	{
		const URoomTagComponent* Room = Character
			? Cast<URoomTagComponent>(Character->GetComponentByClass(URoomTagComponent::StaticClass()))
			: nullptr;
		return FString::Printf(TEXT("PS=%s Pair=%d Character=%s InVolume=%d CurrentRoom=%s"),
			*GetNameSafe(PlayerState), PlayerState ? PlayerState->GetPairId() : INDEX_NONE,
			*GetNameSafe(Character), IsValid(Character) && IsValid(TargetRoomVolume)
				&& TargetRoomVolume->ContainsWorldLocation(Character->GetActorLocation()),
			Room ? *Room->GetCurrentRoomTag().ToString() : TEXT("None"));
	};
	const FString Status = FString::Printf(TEXT("Reason=%s Shooter{%s} Partner{%s} Open=%d Curve=%d"),
		Reason, *DescribePlayer(Shooter, Shooter ? Shooter->GetShooterCharacter() : nullptr),
		*DescribePlayer(Partner, Partner ? Partner->GetPartnerCharacter() : nullptr),
		IsDoorOpen(), HasMovementCurve());
	if (Status == LastEntryStatus)
	{
		return;
	}
	LastEntryStatus = Status;
	OUTLIER_LOG(Interaction, LogTemp, Display, TEXT("[Level1Door] Entry check. Door=%s Room=%s Generation=%u %s"),
		*GetNameSafe(this), IsValid(TargetRoomVolume)
			? *TargetRoomVolume->GetRoomTag().ToString() : TEXT("None"), GameplayGeneration, *Status);
}

void ALevel1SuitUpgradeDoor::EvaluateReopen()
{
	// UI 완료 이벤트가 먼저 오면 대기하고, 닫힘 Timeline 완료 콜백에서 같은 조건을 다시 본다.
	if (!HasAuthority() || bAwaitingGameplayReady || !bEntrySealed || !bCloseFinished || bReopenRequested
		|| !IsValid(TargetRoomVolume) || !ArenaSubsystem.IsValid()
		|| GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		return;
	}
	if (AbortEntryIfPairOutside())
	{
		return;
	}
	// 닫힘 확정이 선행 전투의 종료 경계다. UI가 아직 열려 있어도 적·소환 작업부터 정리한다.
	// 이미 Phase1 대기라면 호출은 무효이며, 아래 저장 조건으로만 이어진다.
	if (CombatSubsystem.IsValid() && IsValid(CombatRoomVolume))
	{
		CombatSubsystem->FinishInitialPhaseForUpgrade(CombatRoomVolume, static_cast<int32>(GameplayGeneration));
	}
	// 차수 완료 알림에서 이 함수가 재진입하거나 Gameplay가 리로드될 수 있다.
	if (bReopenRequested || !bEntrySealed || !bCloseFinished || bAwaitingGameplayReady
		|| !ArenaSubsystem.IsValid() || GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		return;
	}
	AOutlierPlayerState* Shooter = nullptr;
	AOutlierPlayerState* Partner = nullptr;
	if (!FindPair(Shooter, Partner)
		|| !Shooter->IsStatAllocatorUICompletedForGeneration(GameplayGeneration)
		|| !Partner->IsStatAllocatorUICompletedForGeneration(GameplayGeneration))
	{
		LogEntryStatus(TEXT("WaitingForUpgradeUI"), Shooter, Partner);
		return;
	}
	if (!bUpgradeSaveCommitted)
	{
		// 같은 Room에서 선행 전투가 끝난 뒤에만 업그레이드 저장을 허용한다.
		// SpawnPoint 로드는 문 개방 뒤에도 기다릴 수 있으므로 여기서는 전투 경계만 확인한다.
		if (!IsValid(CombatRoomVolume) || !CombatSubsystem.IsValid())
		{
			return;
		}
		const FGameplayTag RoomTag = CombatRoomVolume->GetRoomTag();
		const int32 DoorPhaseIndex = CombatSubsystem->GetFirstExternalTriggerPhaseIndex(RoomTag);
		if (DoorPhaseIndex == INDEX_NONE
			|| CombatSubsystem->GetCurrentCombatPhaseIndex(RoomTag) != DoorPhaseIndex
			|| CombatSubsystem->GetRoomState(RoomTag) != ERoomCombatState::WaitingForTrigger
			|| CombatSubsystem->IsRoomCombatReserved(RoomTag) || CombatSubsystem->IsExitBlocked(RoomTag))
		{
			LogEntryStatus(TEXT("WaitingForPhaseRelease"), Shooter, Partner);
			return;
		}
		UOutlierSaveSubSystem* Save = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr;
		if (!Save || !IsValid(EntranceCheckpoint) || !IsValid(CombatRoomVolume))
		{
			return;
		}
		const bool bWasOpen = Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, DoorId);
		// 복원 시 업그레이드 절차를 반복하지 않도록 완료된 UI 진행 경계를 함께 저장한다.
		Save->SetWorldProgressState(EOutlierWorldProgressType::OpenedDoor, DoorId, true);
		EntranceCheckpoint->SetCombatRoomTag(CombatRoomVolume->GetRoomTag());
		if (!EntranceCheckpoint->RefreshSnapshot(Cast<AController>(Shooter->GetOwner())))
		{
			LogEntryStatus(TEXT("WaitingForEntranceCheckpoint"), Shooter, Partner);
			Save->SetWorldProgressState(EOutlierWorldProgressType::OpenedDoor, DoorId, bWasOpen);
			GetWorldTimerManager().SetTimer(UpgradeSaveRetryTimer,
				this, &ThisClass::EvaluateReopen, 1.0f, false);
			return;
		}
		bUpgradeSaveCommitted = true;
		GetWorldTimerManager().ClearTimer(UpgradeSaveRetryTimer);
	}
	bReopenRequested = true;
	SetDoorOpen(true);
	OUTLIER_LOG(Interaction, LogTemp, Display, TEXT("[Level1Door] Reopening. Door=%s Room=%s Generation=%u"),
		*GetNameSafe(this), *TargetRoomVolume->GetRoomTag().ToString(), GameplayGeneration);
}

bool ALevel1SuitUpgradeDoor::TryStartCombat()
{
	if (!HasAuthority() || bAwaitingGameplayReady || !bUpgradeSaveCommitted || !bOpenFinished
		|| bCombatStartSucceeded || bCombatStartInProgress
		|| !IsValid(CombatRoomVolume) || !CombatSubsystem.IsValid()
		|| !IsValid(EntranceCheckpoint))
	{
		return false;
	}
	if (!ArenaSubsystem.IsValid()
		|| GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		return false;
	}

	const FGameplayTag RoomTag = CombatRoomVolume->GetRoomTag();
	// 이 문은 첫 외부 차수만 시작한다. 후속 차수/전체 완료는 저장된 전투 진행이 소유한다.
	const int32 DoorPhaseIndex = CombatSubsystem->GetFirstExternalTriggerPhaseIndex(RoomTag);
	if (DoorPhaseIndex == INDEX_NONE
		|| CombatSubsystem->GetCurrentCombatPhaseIndex(RoomTag) != DoorPhaseIndex)
	{
		return false;
	}
	// 문은 이미 열렸어도 WP의 Room/SpawnPoint 등록이 늦으면 그대로 대기한다.
	// 등록 알림이나 다른 Room 전투 종료 알림에서 이 함수를 다시 호출한다.
	if (!CombatSubsystem->HasReadyExternalTriggerRoster(CombatRoomVolume, RoomTag))
	{
		return false;
	}
	FRoomCombatTriggerContext Context;
	const uint32 StartGeneration = GameplayGeneration;
	bCombatStartInProgress = true;
	const bool bStarted = CombatSubsystem->CreateTriggerContext(
		this, RoomTag, FGameplayTag(), Context)
		&& CombatSubsystem->StartTriggeredSequenceWithSpawnDelay(this, Context, 3.0f);
	bCombatStartInProgress = false;
	if (GameplayGeneration != StartGeneration
		|| ArenaSubsystem->GetGameplayGeneration() != StartGeneration)
	{
		return false;
	}
	if (!bStarted)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[Level1Door] Combat start failed. Door=%s Room=%s Generation=%u"),
			*GetNameSafe(this), *RoomTag.ToString(), GameplayGeneration);
		return false;
	}
	bCombatStartSucceeded = true;
	OUTLIER_LOG(Interaction, LogTemp, Display, TEXT("[Level1Door] Combat started. Door=%s Room=%s Generation=%u"),
		*GetNameSafe(this), *RoomTag.ToString(), GameplayGeneration);
	return true;
}

void ALevel1SuitUpgradeDoor::HandleDoorSafetyReopenStarted(AInteractableDoor* Door)
{
	if (!HasAuthority() || Door != this)
	{
		return;
	}
	// 안전 개방은 정상 진행이 아니다. 봉쇄/개방 완료를 취소하고 입장을 다시 확인한다.
	bEntrySealed = false;
	bCloseFinished = false;
	bReopenRequested = false;
	bOpenFinished = false;
	GetWorldTimerManager().ClearTimer(UpgradeSaveRetryTimer);
	LogEntryStatus(TEXT("DoorSafetyReopen"), nullptr, nullptr);
	EvaluateEntry();
}

void ALevel1SuitUpgradeDoor::HandleDoorMotionFinished(AInteractableDoor* Door, bool bOpen)
{
	if (!HasAuthority() || Door != this || !ArenaSubsystem.IsValid()
		|| !IsValid(TargetRoomVolume)
		|| GameplayGeneration != ArenaSubsystem->GetGameplayGeneration())
	{
		return;
	}
	if (!bOpen && bEntrySealed && !bCloseFinished)
	{
		if (AbortEntryIfPairOutside())
		{
			return;
		}
		// 1단계: 닫힘 확정 후 선행 전투를 정리하고, 양쪽 UI 완료/저장 경계를 확인한다.
		bCloseFinished = true;
		OUTLIER_LOG(Interaction, LogTemp, Display,
			TEXT("[Level1Door] Door closed. Door=%s Room=%s Generation=%u"),
			*GetNameSafe(this), *TargetRoomVolume->GetRoomTag().ToString(), GameplayGeneration);
		EvaluateReopen();
	}
	else if (bOpen && bReopenRequested && !bOpenFinished)
	{
		// 문 열림이 끝나면 차단막을 즉시 활성화하고 적 소환만 지연한다.
		bOpenFinished = true;
		OUTLIER_LOG(Interaction, LogTemp, Display, TEXT("[Level1Door] Door opened. Door=%s Room=%s Generation=%u"),
			*GetNameSafe(this), *TargetRoomVolume->GetRoomTag().ToString(), GameplayGeneration);
		OnLevel1DoorOpened.Broadcast(this, GameplayGeneration);
		TryStartCombat();
	}
}
