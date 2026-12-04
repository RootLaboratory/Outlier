// Fill out your copyright notice in the Description page of Project Settings.


#include "Drone/Partner/PartnerCombatComponent.h"
#include "Logging/OutlierLog.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "GameFramework/Controller.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "Weapon/LaserWeapon.h"
#include "Weapon/RangedWeaponBase.h"
#include "TimerManager.h"

UPartnerCombatComponent::UPartnerCombatComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UPartnerCombatComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(UPartnerCombatComponent, ReloadPresentation, COND_OwnerOnly);
}

bool UPartnerCombatComponent::GetReloadPresentation(const ARangedWeaponBase* Weapon, float& OutProgress) const
{
	OutProgress = 0.0f;
	const UWorld* World = GetWorld();
	if (!Weapon || ReloadPresentation.Weapon != Weapon || ReloadPresentation.Duration <= 0.0f || !World)
	{
		return false;
	}

	// 서버 시각에 맞춰 소유 클라이언트에서 매 프레임 진행률을 계산한다.
	const AGameStateBase* GameState = World->GetGameState();
	const double ServerTime = GameState ? GameState->GetServerWorldTimeSeconds() : World->GetTimeSeconds();
	OutProgress = FMath::Clamp<float>((ServerTime - ReloadPresentation.StartTime) / ReloadPresentation.Duration, 0.0f, 1.0f);
	return true;
}

void UPartnerCombatComponent::TryStartAttack(bool bRequireFreshPress)
{
	const bool bCanTrack = PartnerCharacter && PartnerCharacter->CanTrackActionInputIntent();
	const uint8 BlockMask = (!PartnerCharacter ? 1 : 0) | ((bRequireFreshPress && bAttackNeedsFreshPress) ? 2 : 0)
		| (bAttackInputHeld ? 4 : 0) | (!bCanTrack ? 8 : 0);
	if (BlockMask != 0)
	{
		if (LastDebugAttackBlockMask != BlockMask)
		{
			OUTLIER_LOG(Partner, LogPartnerInputDebug, Display,
				TEXT("Event=Attack.Blocked Partner=%s CanTrack=%d RequireFresh=%d FreshRequired=%d Held=%d"),
				*GetNameSafe(PartnerCharacter), bCanTrack, bRequireFreshPress, bAttackNeedsFreshPress, bAttackInputHeld);
		}
		LastDebugAttackBlockMask = BlockMask;
		return;
	}
	LastDebugAttackBlockMask = 0;
	OUTLIER_LOG(Partner, LogPartnerInputDebug, Display, TEXT("Event=Attack.Accepted Partner=%s Authority=%d Epoch=%u"),
		*GetNameSafe(PartnerCharacter), PartnerCharacter->HasAuthority(), PartnerCharacter->GetActionInputEpoch());

	SendAttackInput(true);
}

void UPartnerCombatComponent::TryStopAttack()
{
	if (!PartnerCharacter)
	{
		return;
	}

	// Release는 재부팅/차단 중에도 전달해야 완료 시 과거 Press가 재개되지 않는다.
	SendAttackInput(false);
}

void UPartnerCombatComponent::TryCancelAttack()
{
	SendAttackInput(false, true);
}

uint32 UPartnerCombatComponent::AdvanceAttackInputRequest()
{
	if (++NextAttackInputRequest == 0)
	{
		++NextAttackInputRequest;
	}
	return NextAttackInputRequest;
}

void UPartnerCombatComponent::SendAttackInput(bool bHeld, bool bCancelled)
{
	if (!PartnerCharacter)
	{
		return;
	}

	const uint32 Request = AdvanceAttackInputRequest();
	const uint32 Epoch = PartnerCharacter->GetActionInputEpoch();
	AWeaponBase* ExpectedWeapon = PartnerCharacter->GetCurrentWeapon();
	if (PartnerCharacter->HasAuthority())
	{
		ServerSetAttackHeld_Implementation(bHeld, Request, Epoch, bCancelled, ExpectedWeapon);
	}
	else
	{
		bAttackInputHeld = bHeld;
		ServerSetAttackHeld(bHeld, Request, Epoch, bCancelled, ExpectedWeapon);
	}
}

bool UPartnerCombatComponent::AcceptAttackInputRequest(uint32 Request, uint32 Epoch)
{
	if (!PartnerCharacter || Epoch != PartnerCharacter->GetActionInputEpoch() || Request == 0)
	{
		return false;
	}

	// 두 입력은 같은 순번을 써서 서버가 승인한 차징과 권총 Press의 순서를 보존한다.
	if (ProcessedAttackInputEpoch != Epoch)
	{
		ProcessedAttackInputEpoch = Epoch;
		ProcessedAttackInputRequest = 0;
	}
	if (static_cast<int32>(Request - ProcessedAttackInputRequest) <= 0)
	{
		return false;
	}

	ProcessedAttackInputRequest = Request;
	return true;
}

void UPartnerCombatComponent::ServerSetAttackHeld_Implementation(bool bHeld, uint32 Request, uint32 Epoch,
	bool /*bCancelled*/, AWeaponBase* ExpectedWeapon)
{
	if (!AcceptAttackInputRequest(Request, Epoch)
		|| (ExpectedWeapon && ExpectedWeapon != PartnerCharacter->GetCurrentWeapon()))
	{
		return;
	}

	const bool bWasHeld = bAttackInputHeld;
	if (!bHeld)
	{
		DiscardPendingPistolPress();
		if (bWasHeld)
		{
			StopCurrentAttack(bRebootSuspended);
		}
		return;
	}

	if (!PartnerCharacter->CanTrackActionInputIntent() || !IsValid(ExpectedWeapon))
	{
		return;
	}
	if (IsLaserCharging())
	{
		DiscardPendingPistolPress();
		return;
	}
	if (!bWasHeld)
	{
		bAttackInputHeld = true;
		bAttackStartPending = true;
		TryResumeAttack();
	}
}

void UPartnerCombatComponent::TryStartLaserCharge(bool bRequireFreshPress)
{
	if (!PartnerCharacter || bLaserInputHeld || (bRequireFreshPress && bLaserNeedsFreshPress)
		|| !PartnerCharacter->CanTrackActionInputIntent())
	{
		return;
	}
	SendLaserInput(true, false);
}

void UPartnerCombatComponent::TryStopLaserCharge(bool bCancelled)
{
	if (bLaserInputHeld)
	{
		SendLaserInput(false, bCancelled);
	}
}

void UPartnerCombatComponent::CancelLaserInput()
{
	bLaserNeedsFreshPress = true;
	if (PartnerCharacter && PartnerCharacter->HasAuthority())
	{
		bLaserInputHeld = false;
		LaserInputWeapon.Reset();
		ResolveChargeInput(false);
	}
	else
	{
		TryStopLaserCharge(true);
	}
}

void UPartnerCombatComponent::SendLaserInput(bool bHeld, bool bCancelled)
{
	if (!PartnerCharacter)
	{
		return;
	}

	// 해제는 현재 슬롯을 다시 읽지 않고 Press에 연결된 무기로 보낸다.
	ALaserWeapon* ExpectedWeapon = bHeld ? PartnerCharacter->GetLaserWeapon() : LaserInputWeapon.Get();
	if (bHeld && !IsValid(ExpectedWeapon))
	{
#if WITH_EDITOR
		OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Press ignored Partner=%s Reason=EmptyLaserSlot"),
			*GetNameSafe(PartnerCharacter));
#endif
		return;
	}
	LaserInputWeapon = bHeld ? ExpectedWeapon : nullptr;
	const uint32 Request = AdvanceAttackInputRequest();
	const uint32 Epoch = PartnerCharacter->GetActionInputEpoch();
	if (PartnerCharacter->HasAuthority())
	{
		ServerSetLaserHeld_Implementation(bHeld, Request, Epoch, bCancelled, ExpectedWeapon);
	}
	else
	{
		bLaserInputHeld = bHeld;
		ServerSetLaserHeld(bHeld, Request, Epoch, bCancelled, ExpectedWeapon);
	}
}

void UPartnerCombatComponent::ServerSetLaserHeld_Implementation(bool bHeld, uint32 Request, uint32 Epoch,
	bool bCancelled, ALaserWeapon* ExpectedWeapon)
{
	if (!AcceptAttackInputRequest(Request, Epoch) || ExpectedWeapon != PartnerCharacter->GetLaserWeapon())
	{
		return;
	}

	const bool bWasHeld = bLaserInputHeld;
	bLaserInputHeld = bHeld;
	if (!bHeld)
	{
		ResolveChargeInput(bWasHeld && !bCancelled && !bRebootSuspended && PartnerCharacter->CanAcceptInput());
		return;
	}
	if (bWasHeld || !IsValid(ExpectedWeapon) || bRebootSuspended || !PartnerCharacter->CanAcceptInput()
		|| !PartnerCharacter->CanTrackActionInputIntent())
	{
		return;
	}

	// 승인된 차징만 권총을 막는다. 쿨다운 등으로 거절된 Press는 어느 무기에도 예약하지 않는다.
	AttackChargeId = ExpectedWeapon->BeginConfiguredCharge();
#if WITH_EDITOR
	OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Server charge Partner=%s Laser=%s Accepted=%d ChargeId=%u"),
		*GetNameSafe(PartnerCharacter), *GetNameSafe(ExpectedWeapon), AttackChargeId != 0, AttackChargeId);
#endif
	if (AttackChargeId != 0)
	{
		ChargingWeapon = ExpectedWeapon;
		DiscardPendingPistolPress();
	}
}

bool UPartnerCombatComponent::IsLaserCharging() const
{
	const ALaserWeapon* Weapon = ChargingWeapon.Get();
	return Weapon && Weapon->IsAttackChargeActive(AttackChargeId);
}

void UPartnerCombatComponent::DiscardPendingPistolPress()
{
	bAttackInputHeld = false;
	bAttackStartPending = false;
	ClearAttackRetry();
}

void UPartnerCombatComponent::ResolveChargeInput(bool bRelease)
{
	ALaserWeapon* Weapon = ChargingWeapon.Get();
	const uint32 ChargeId = AttackChargeId;
	ChargingWeapon.Reset();
	AttackChargeId = 0;
	if (!Weapon || ChargeId == 0)
	{
		return;
	}

	// 발사 중 장착이나 입력 콜백이 발생해도 같은 요청을 다시 소비할 수 없다.
	if (bRelease && Weapon == PartnerCharacter->GetLaserWeapon())
	{
		[[maybe_unused]] const bool bFired = Weapon->ReleaseAttackCharge(ChargeId);
#if WITH_EDITOR
		OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Server release Partner=%s ChargeId=%u Fired=%d"),
			*GetNameSafe(PartnerCharacter), ChargeId, bFired);
#endif
	}
	else
	{
		Weapon->CancelAttackCharge(ChargeId);
#if WITH_EDITOR
		OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Server cancel Partner=%s ChargeId=%u"),
			*GetNameSafe(PartnerCharacter), ChargeId);
#endif
	}
}

void UPartnerCombatComponent::LogAttackBlock(FName Reason)
{
	if (LastAttackBlockReason == Reason) return;
	LastAttackBlockReason = Reason;
	OUTLIER_LOG(Partner, LogTemp, Log, TEXT("[PartnerWeaponVFX][Combat] Attack deferred Partner=%s Reason=%s Weapon=%s"),
		*GetNameSafe(PartnerCharacter), *Reason.ToString(),
		*GetNameSafe(PartnerCharacter ? PartnerCharacter->GetCurrentWeapon() : nullptr));
}

void UPartnerCombatComponent::TryResumeAttack()
{
	ClearAttackRetry();
	if (!PartnerCharacter || !PartnerCharacter->HasAuthority() || !bAttackInputHeld || !bAttackStartPending)
	{
		return;
	}
	if (IsLaserCharging())
	{
		DiscardPendingPistolPress();
		return;
	}
	const AController* Controller = PartnerCharacter->GetController();
	if (!Controller || Controller->GetPawn() != PartnerCharacter)
	{
		LogAttackBlock(TEXT("PawnOwnershipChanged"));
		ResetAttackInput();
		return;
	}
	if (!PartnerCharacter->CanTrackActionInputIntent())
	{
		ResetAttackInput();
		return;
	}
	if (bRebootSuspended || !PartnerCharacter->CanAcceptInput())
	{
		// 재부팅은 완료 콜백이 재평가한다. 차단 중에는 재시도 타이머를 돌리지 않는다.
		LogAttackBlock(TEXT("CanAcceptInput"));
		return;
	}

	AWeaponBase* Weapon = PartnerCharacter->GetCurrentWeapon();
	if (Weapon && Weapon->GetFireMode() == EWeaponFireMode::Charge)
	{
		bAttackStartPending = false;
		return;
	}
	if (Weapon && Weapon->IsAttacking())
	{
		bAttackStartPending = false;
		return;
	}
	if (Weapon && Weapon->CanAttack())
	{
		// 성공한 Press는 한 번만 소비한다. 단발 무기를 홀드 타이머로 연사시키지 않는다.
		// 첫 발에서 동기적으로 자동 재장전이 시작되면 그 경로가 Pending을 다시 설정한다.
		bAttackStartPending = false;
		LastAttackBlockReason = NAME_None;
		Weapon->StartAttack();
		return;
	}

	ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(Weapon);
	LogAttackBlock(!Weapon ? TEXT("NoWeapon") : RangedWeapon ? RangedWeapon->GetAttackBlockReason() : TEXT("WeaponState"));
	if (RangedWeapon && RangedWeapon->IsReloading() && ReloadingWeapon.Get() == RangedWeapon)
	{
		// 이 컴포넌트가 시작한 재장전은 FinishReload에서 한 번만 재평가한다.
		return;
	}
	if (RangedWeapon && RangedWeapon->GetCurrentAmmo() == 0 && RangedWeapon->CanReload())
	{
		StartAutoReload();
		return;
	}
	if (GetWorld())
	{
		// 거부된 시작만 재시도한다. 연사 자체는 기존 Weapon 타이머가 계속 담당한다.
		GetWorld()->GetTimerManager().SetTimer(AttackRetryTimerHandle, this,
			&UPartnerCombatComponent::TryResumeAttack,
			RangedWeapon ? RangedWeapon->GetAttackRetryDelay() : 0.1f, false);
	}
}

void UPartnerCombatComponent::ClearAttackRetry()
{
	if (UWorld* World = GetWorld()) World->GetTimerManager().ClearTimer(AttackRetryTimerHandle);
}

void UPartnerCombatComponent::StopCurrentAttack(bool bPreserveCadence)
{
	if (!PartnerCharacter || !PartnerCharacter->HasAuthority()) return;
	AWeaponBase* Weapon = PartnerCharacter->GetCurrentWeapon();
	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(Weapon); RangedWeapon && bPreserveCadence)
	{
		// 재부팅 중 Release/입력 폐기도 기존 발사 간격을 지우지 않는다.
		RangedWeapon->PauseTargetAttack();
	}
	else if (Weapon)
	{
		Weapon->StopAttack();
	}
}

void UPartnerCombatComponent::ResetAttackInput()
{
	OUTLIER_LOG(Partner, LogPartnerInputDebug, Display, TEXT("Event=Attack.Reset Partner=%s FreshRequired=%d Held=%d"),
		*GetNameSafe(PartnerCharacter), bAttackNeedsFreshPress, bAttackInputHeld);
	bAttackNeedsFreshPress = true;
	bAttackStartPending = false;
	LastAttackBlockReason = NAME_None;
	ClearAttackRetry();
	if (PartnerCharacter && !PartnerCharacter->HasAuthority() && PartnerCharacter->IsLocallyControlled())
	{
		TryCancelAttack();
	}
	else
	{
		bAttackInputHeld = false;
		StopCurrentAttack(bRebootSuspended);
	}
	CancelLaserInput();
}

void UPartnerCombatComponent::StartAutoReload()
{
	if (!PartnerCharacter || !PartnerCharacter->HasAuthority() || !PartnerCharacter->CanAcceptInput())
	{
		return;
	}

	ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(PartnerCharacter->GetCurrentWeapon());
	if (!Weapon || !Weapon->CanReload())
	{
		return;
	}

	ClearAttackRetry();
	Weapon->StopAttack();
	Weapon->BeginReload();
	if (!Weapon->IsReloading())
	{
		return;
	}

	ReloadingWeapon = Weapon;
	bAttackStartPending = bAttackInputHeld;
	UWorld* World = GetWorld();
	if (ReloadDurationSeconds <= 0.0f || !World)
	{
		FinishReload();
		return;
	}

	ReloadPresentation.Weapon = Weapon;
	ReloadPresentation.StartTime = World->GetTimeSeconds();
	ReloadPresentation.Duration = ReloadDurationSeconds;
	World->GetTimerManager().ClearTimer(ReloadTimerHandle);
	World->GetTimerManager().SetTimer(
		ReloadTimerHandle,
		this,
		&UPartnerCombatComponent::FinishReload,
		ReloadDurationSeconds,
		false);
}

void UPartnerCombatComponent::ForceStopAttack()
{
	ResetAttackInput();
}

void UPartnerCombatComponent::CancelForReboot()
{
	ResetAttackInput();
	CancelReload();
}

void UPartnerCombatComponent::SuspendForReboot()
{
	if (!PartnerCharacter || !PartnerCharacter->HasAuthority()) return;
	bRebootSuspended = true;
	CancelLaserInput();
	bAttackStartPending = bAttackInputHeld;
	ClearAttackRetry();
	// 일반 StopAttack은 발사 대기까지 지운다. 재부팅은 남은 간격을 보존하는 중단 경로를 사용한다.
	StopCurrentAttack(true);
	CancelReload();
}

void UPartnerCombatComponent::CompleteReboot()
{
	if (!PartnerCharacter || !PartnerCharacter->HasAuthority() || !bRebootSuspended) return;
	bRebootSuspended = false;
	// 취소된 재장전은 이어가지 않는다. 현재 탄창을 채운 뒤에만 최신 홀드를 재평가한다.
	CancelReload();
	if (ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(PartnerCharacter->GetCurrentWeapon()))
	{
		Weapon->RefillMagazine();
	}
	bAttackStartPending = bAttackInputHeld;
	TryResumeAttack();
}

void UPartnerCombatComponent::CancelReload()
{
	if (!PartnerCharacter || !PartnerCharacter->HasAuthority())
	{
		return;
	}

	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ReloadTimerHandle);
	}

	if (ARangedWeaponBase* Weapon = ReloadingWeapon.Get())
	{
		Weapon->CancelReload();
	}
	if (ARangedWeaponBase* CurrentRangedWeapon = Cast<ARangedWeaponBase>(PartnerCharacter->GetCurrentWeapon());
		CurrentRangedWeapon && CurrentRangedWeapon != ReloadingWeapon.Get())
	{
		CurrentRangedWeapon->CancelReload();
	}
	ReloadingWeapon.Reset();
	ReloadPresentation = {};
}

void UPartnerCombatComponent::FinishReload()
{
	ReloadPresentation = {};
	if (!PartnerCharacter || !PartnerCharacter->HasAuthority())
	{
		ReloadingWeapon.Reset();
		return;
	}

	ARangedWeaponBase* Weapon = ReloadingWeapon.Get();
	if (!PartnerCharacter->CanAcceptInput())
	{
		if (Weapon)
		{
			Weapon->CancelReload();
		}
		ReloadingWeapon.Reset();
		return;
	}

	if (Weapon && Weapon == PartnerCharacter->GetCurrentWeapon())
	{
		Weapon->FinishReload();
	}
	else if (Weapon)
	{
		Weapon->CancelReload();
	}

	ReloadingWeapon.Reset();
	TryResumeAttack();
}

void UPartnerCombatComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	bAttackInputHeld = false;
	bLaserInputHeld = false;
	bAttackStartPending = false;
	ClearAttackRetry();
	ResolveChargeInput(false);
	CancelReload();
	StopCurrentAttack(false);
	Super::EndPlay(EndPlayReason);
}
