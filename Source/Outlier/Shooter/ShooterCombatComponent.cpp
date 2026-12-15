// Copyright Epic Games, Inc. All Rights Reserved.

#include "Shooter/ShooterCombatComponent.h"
#include "Logging/OutlierLog.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "Shooter/ShooterCharacter.h"
#include "Shooter/ShooterFirstPersonAnimInstance.h"
#include "Weapon/WeaponBase.h"
#include "Weapon/RangedWeaponBase.h"
#include "Weapon/MeleeWeaponBase.h"
#include "Shooter/ShooterMovementComponent.h"
#include "Shooter/ShooterCharacterMovementComponent.h"
#include "OutlierNetUtils.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Shooter/ShooterPlayerController.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "Net/UnrealNetwork.h"

namespace
{
	//매 프레임마다 Socket 위치 넘겨주기.
	static const FName ADSFocusSocketName(TEXT("OpticAimPoint"));
	float ResolveADSFocusDistance(AWeaponBase* Weapon, const FVector& CameraLocation)
	{
		ARangedWeaponBase* Base = Cast<ARangedWeaponBase>(Weapon);

		if (Base)
		{
			if (!Base->GetFirstSightMesh()->DoesSocketExist(ADSFocusSocketName))
			{
				UE_LOG(LogTemp, Error, TEXT("NO Sockett"));

				return -1.0f;
			}
		}
		
		const FVector SocketLocation = Base->GetFirstSightMesh()->GetSocketLocation(ADSFocusSocketName);
		return FVector::Dist(CameraLocation, SocketLocation);
	}
}

UShooterCombatComponent::UShooterCombatComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

void UShooterCombatComponent::BeginPlay()
{
	Super::BeginPlay();
	BindWeaponReuseCooldownObserver();
}

void UShooterCombatComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ResetAutoReloadRecovery();
	if (GetWorld()) GetWorld()->GetTimerManager().ClearTimer(OverchargeFireRecoveryTimerHandle);
	ClearReloadRequest();
	ClearPendingSprintExitFire();
	UnbindReloadMontageEndedDelegates();
	UnbindWeaponReuseCooldownObserver();
	Super::EndPlay(EndPlayReason);
}

void UShooterCombatComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(UShooterCombatComponent, bIsAiming);
	DOREPLIFETIME(UShooterCombatComponent, bIsReloading);
	DOREPLIFETIME(UShooterCombatComponent, bIsMeleeAttacking);
}

void UShooterCombatComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!IsAiming()) return;

	//AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	//// Controller는 소유 클라이언트에만 리플리케이트됨 — 이 틱이 다른 플레이어의 화면(원격/시뮬레이트 프록시)에서
	//// 돌아가는 중이면 GetController()가 항상 null이라 아래에서 널 참조 크래시가 났었음
	//if (!ShooterCharacter || !ShooterCharacter->IsLocallyControlled())
	//{
	//	return;
	//}

	//ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
	//if (!RangedWeapon)
	//{
	//	return;
	//}

	////Socket,
	//AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(ShooterCharacter->GetController());
	//if (!ShooterController)
	//{
	//	return;
	//}
	//Socket,

	//if (const ULocalPlayer* LocalPlayer = ShooterController->GetLocalPlayer())
	//{
	//	if (const APlayerController* PC = LocalPlayer->GetPlayerController(GetWorld()))
	//	{
	//		if (const APlayerCameraManager* CameraManager = PC->PlayerCameraManager)
	//		{
	//			const FVector CameraLocation = CameraManager->GetCameraLocation();

	//			ShooterController->SocketDistanceUpdate(ResolveADSFocusDistance(RangedWeapon, CameraLocation));
	//		}
	//	}
	//}
}

void UShooterCombatComponent::TryReload()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || ShooterCharacter->IsWeaponEquipInputBlocked()
		|| !Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		return;
	}

	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("%s %s TryReload CurrentWeapon=%s"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName(), *GetNameSafe(ShooterCharacter->CurrentWeapon));

	if (!ShooterCharacter->HasAuthority())
	{
		ARangedWeaponBase* Weapon = CastChecked<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
		if (ActiveReloadRequest != 0 || !CanReloadInCurrentState() || !Weapon->CanReload()) return;
		ReloadRequestSequence = (ReloadRequestSequence + 1) & ~ServerAutoReloadBit;
		if (ReloadRequestSequence == 0) ++ReloadRequestSequence;
		ActiveReloadRequest = ReloadRequestSequence;
		ActiveReloadWeapon = Weapon;
		ActiveReloadEquipGeneration = ShooterCharacter->GetEquipActionGeneration();
		ShooterCharacter->StopLean();
		SuspendAimInternal();
		bIsReloading = true;
		ShooterCharacter->BeginActionLock(EShooterActionLock::Reload);
		ShooterCharacter->RefreshMovementState();
		ShooterCharacter->CombatState = ECombatState::Reload;
		BindReloadMontageEndedDelegates();
		UAnimMontage* Montage = ActiveFirstPersonReloadMontage.Get();
		ShooterCharacter->PlayFirstPersonActionMontage(EShooterMontageAction::Reload, ShooterCharacter->GetWeaponType());
		// 서버 응답이나 몽타주 종료가 누락되어도 예측 잠금은 유한 시간 안에 회수한다.
		// 로컬 만료는 탄약을 커밋하거나 서버의 권위 리로드를 완료하지 않는다.
		const float Timeout = FMath::Clamp((Montage ? Montage->GetPlayLength() : 0.0f) + 3.0f, 3.0f, 30.0f);
		ShooterCharacter->GetWorldTimerManager().SetTimer(ReloadPredictionTimerHandle, this,
			&UShooterCombatComponent::ExpireReloadPrediction, Timeout, false);
		ShooterCharacter->ServerReloadRequest(Weapon, ActiveReloadRequest, ActiveReloadEquipGeneration);
		return;
	}

	if (!ShooterCharacter->CanStartAction(EShooterActionLock::Reload))
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("%s %s TryReload server blocked ActionLock=%d"),
			OutlierNet::GetNetPrefix(ShooterCharacter),
			*ShooterCharacter->GetName(),
			static_cast<int32>(ShooterCharacter->GetActionLock())
		);
		return;
	}

	const bool bWasAttacking = ShooterCharacter->CurrentWeapon->IsAttacking();
	// 장전 전에 실제로 시작한 연사만 이어 간다. 달리기 해제 뒤 대기 중인 첫 발은 취소한다.
	const bool bResumeHeldFire = bWasAttacking && bFireInputHeld && bWantsToFire;
	if (bWasAttacking)
	{
		OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("%s %s TryReload stopping active attack before reload"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName());
		ShooterCharacter->CurrentWeapon->StopAttack();
	}
	bWantsToFire = false;

	RefreshWeaponMode();
	RefreshCombatState();
	if (!CanReloadInCurrentState())
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("%s %s TryReload blocked State Combat=%d Move=%d WeaponMode=%d Reloading=%d Sliding=%d WantsToFire=%d"),
			OutlierNet::GetNetPrefix(ShooterCharacter),
			*ShooterCharacter->GetName(),
			static_cast<int32>(ShooterCharacter->CombatState),
			static_cast<int32>(ShooterCharacter->MovementState),
			static_cast<int32>(ShooterCharacter->WeaponMode),
			bIsReloading ? 1 : 0,
			ShooterCharacter->IsSliding() ? 1 : 0,
			bWantsToFire ? 1 : 0
		);
		return;
	}

	ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
	if (!RangedWeapon || !RangedWeapon->CanReload())
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("%s %s TryReload weapon rejected reload Weapon=%s WeaponReloading=%d"),
			OutlierNet::GetNetPrefix(ShooterCharacter),
			*ShooterCharacter->GetName(),
			*GetNameSafe(ShooterCharacter->CurrentWeapon),
			RangedWeapon ? (RangedWeapon->IsReloading() ? 1 : 0) : -1
		);
		return;
	}

	ShooterCharacter->StopLean();

	SuspendAimInternal();

	// 명시적인 수동 재장전은 이전 자동 복구 실패와 별개인 새 시도다.
	ResetAutoReloadRecovery();
	RangedWeapon->BeginReload();
	if (!RangedWeapon->IsReloading())
	{
		UE_LOG(LogTemp, Warning, TEXT("%s %s TryReload BeginReload did not latch weapon reload state"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName());
		return;
	}

	// 장전을 실제로 시작한 무기에서만 완료 시 연사를 재개할 수 있다.
	bResumeFireAfterReload = bResumeHeldFire && bFireInputHeld
		&& RangedWeapon->IsAutomaticFire() && !RangedWeapon->HasFixedBurst();
	BeginReloadInternal();
}

void UShooterCombatComponent::HandleServerReloadRequest(AWeaponBase* Weapon, uint32 RequestId, uint32 EquipGeneration)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || !Shooter->HasAuthority()) return;
	const bool bNewRequest = RequestId != 0 && !(RequestId & ServerAutoReloadBit) && (LastServerReloadGeneration != EquipGeneration
		|| static_cast<int32>(RequestId - LastServerReloadRequest) > 0);
	if (RequestId != 0 && RequestId == ActiveReloadRequest && Weapon == ActiveReloadWeapon.Get()
		&& EquipGeneration == ActiveReloadEquipGeneration && bIsReloading)
	{
		Shooter->ClientReloadResult(Weapon, RequestId, EquipGeneration, true, false);
		return;
	}
	if (bNewRequest && EquipGeneration == Shooter->GetEquipActionGeneration())
	{
		LastServerReloadGeneration = EquipGeneration;
		LastServerReloadRequest = RequestId;
	}
	if (!bNewRequest || EquipGeneration != Shooter->GetEquipActionGeneration()
		|| Weapon != Shooter->CurrentWeapon || !IsValid(Weapon) || !CanReloadInCurrentState())
	{
		Shooter->ClientReloadResult(Weapon, RequestId, EquipGeneration, false, false);
		return;
	}

	ActiveReloadRequest = RequestId;
	ActiveReloadWeapon = Weapon;
	ActiveReloadEquipGeneration = EquipGeneration;
	TryReload();
	const bool bAccepted = bIsReloading && ActiveReloadWeapon.Get() == Weapon;
	Shooter->ClientReloadResult(Weapon, RequestId, EquipGeneration, bAccepted, false);
	if (!bAccepted) ClearReloadRequest();
}

bool UShooterCombatComponent::IsActiveReloadFireTarget(const AShooterCharacter& Shooter,
	const ARangedWeaponBase* Weapon, uint32 EquipGeneration) const
{
	return bIsReloading && IsValid(Weapon) && Weapon == ActiveReloadWeapon.Get() && Weapon == Shooter.CurrentWeapon
		&& EquipGeneration == ActiveReloadEquipGeneration && EquipGeneration == Shooter.GetEquipActionGeneration()
		&& Weapon->IsAutomaticFire() && !Weapon->HasFixedBurst() && !Shooter.IsWeaponEquipInputBlocked();
}

bool UShooterCombatComponent::RouteReloadFireInput(uint32 InputSequence, EReloadFireInput Input)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(ActiveReloadWeapon.Get());
	if (!Shooter || !Shooter->IsLocallyControlled() || ActiveReloadRequest == 0
		|| !IsActiveReloadFireTarget(*Shooter, Weapon, ActiveReloadEquipGeneration))
	{
		return false;
	}

	if (Input == EReloadFireInput::Press)
	{
		if (bRequireFireRelease || Shooter->IsDead() || Shooter->IsSuitTransitionBlocked()
			|| Shooter->IsArenaPlacementInputLocked())
		{
			return false;
		}
		UpdateFireInput(true);
	}

	// 수동 예측에서는 서버 요청과 Press가 같은 Actor의 Reliable RPC 순서로 전달된다.
	// 이동 입력의 최신 홀드 값과 별개로 실제 누름·해제 순서를 장전 요청에 남긴다.
	if (Shooter->HasAuthority())
	{
		HandleReloadFireInput(Weapon, ActiveReloadRequest, ActiveReloadEquipGeneration, InputSequence, Input);
	}
	else
	{
		Shooter->ServerReloadFireInput(Weapon, ActiveReloadRequest, ActiveReloadEquipGeneration, InputSequence, Input);
	}
	return true;
}

void UShooterCombatComponent::HandleReloadFireInput(AWeaponBase* Weapon, uint32 RequestId, uint32 EquipGeneration,
	uint32 InputSequence, EReloadFireInput Input)
{
	const AShooterCharacter* Shooter = GetShooterCharacter();
	const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(Weapon);
	const bool bIsNewInput = InputSequence != 0 && (LastReloadFireInputSequence == 0
		|| static_cast<int32>(InputSequence - LastReloadFireInputSequence) > 0);
	if (!Shooter || !Shooter->HasAuthority() || Shooter->GetActionLock() != EShooterActionLock::Reload
		|| RequestId == 0 || RequestId != ActiveReloadRequest || !bIsNewInput
		|| !IsActiveReloadFireTarget(*Shooter, RangedWeapon, EquipGeneration)
		|| Shooter->IsDead() || Shooter->IsSuitTransitionBlocked() || Shooter->IsArenaPlacementInputLocked())
	{
		return;
	}

	LastReloadFireInputSequence = InputSequence;
	switch (Input)
	{
	case EReloadFireInput::Press:
		if (!bRequireFireRelease)
		{
			bReloadFireReserved = true;
			bReloadFireHeld = true;
		}
		break;
	case EReloadFireInput::Cancel:
		bReloadFireReserved = false;
		// 입력 초기화는 첫 발과 홀드를 함께 지운다. 일반 해제는 예약한 첫 발을 보존한다.
		[[fallthrough]];
	case EReloadFireInput::Release:
		bReloadFireHeld = false;
		bResumeFireAfterReload = false;
		break;
	}
}

void UShooterCombatComponent::HandleReloadResult(AWeaponBase* Weapon, uint32 RequestId,
	uint32 EquipGeneration, bool bAccepted, bool bFinished)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || RequestId == 0) return;
	const bool bServerAutoRequest = (RequestId & ServerAutoReloadBit) != 0;
	const uint32 AutoSequence = RequestId & ~ServerAutoReloadBit;
	if (!Shooter->HasAuthority() && bServerAutoRequest && bAccepted && !bFinished
		&& Weapon == Shooter->CurrentWeapon && EquipGeneration == Shooter->GetEquipActionGeneration())
	{
		// 서버 자동 요청은 상위 비트로 구분한다. 같은 무기/장착 세대의 이전 시작도 재생하지 않는다.
		if (AutoSequence == 0 || static_cast<int32>(AutoSequence - LastReceivedAutoReloadSequence) <= 0)
		{
			return;
		}
		LastReceivedAutoReloadSequence = AutoSequence;
		if (ActiveReloadRequest != 0 && !(ActiveReloadRequest & ServerAutoReloadBit))
		{
			return;
		}
		if (ActiveReloadRequest != 0)
		{
			CancelReloadInternal();
		}
		ActiveReloadRequest = RequestId;
		ActiveReloadWeapon = Weapon;
		ActiveReloadEquipGeneration = EquipGeneration;
		bIsReloading = true;
		// 서버 Equip 완료와 소유자 Raise 완료의 도착 순서는 다를 수 있다.
		// 승인을 버리지 않고 보관하며, 연출은 소유자의 장착 정리가 끝난 뒤 시작한다.
		bDeferredAutoReloadPresentation = true;
		BindReloadMontageEndedDelegates();
		const UAnimMontage* Montage = ActiveFirstPersonReloadMontage.Get();
		const float Timeout = FMath::Clamp((Montage ? Montage->GetPlayLength() : 0.0f) + 3.0f, 3.0f, 30.0f);
		Shooter->GetWorldTimerManager().SetTimer(ReloadPredictionTimerHandle, this,
			&UShooterCombatComponent::ExpireReloadPrediction, Timeout, false);
		ResumeAutoReloadPresentation();
		return;
	}
	if (RequestId != ActiveReloadRequest
		|| Weapon != ActiveReloadWeapon.Get() || Weapon != Shooter->CurrentWeapon
		|| EquipGeneration != ActiveReloadEquipGeneration
		|| EquipGeneration != Shooter->GetEquipActionGeneration()) return;
	// bool 복제는 false->false 거절을 알리지 못한다. 일치하는 명시적 응답만 예측을 정리한다.
	if (!bAccepted || bFinished) CancelReloadInternal();
}

void UShooterCombatComponent::ClearReloadRequest()
{
	bDeferredAutoReloadPresentation = false;
	bResumeFireAfterReload = false;
	bReloadFireReserved = false;
	bReloadFireHeld = false;
	LastReloadFireInputSequence = 0;
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ReloadPredictionTimerHandle);
	}
	ActiveReloadRequest = 0;
	ActiveReloadWeapon.Reset();
	ActiveReloadEquipGeneration = 0;
}

void UShooterCombatComponent::ExpireReloadPrediction()
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || Shooter->HasAuthority() || !ActiveReloadWeapon.IsValid()) return;
	CancelReloadInternal();
}

void UShooterCombatComponent::SendReloadFinished()
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	AWeaponBase* Weapon = ActiveReloadWeapon.Get();
	const uint32 Request = ActiveReloadRequest;
	const uint32 Generation = ActiveReloadEquipGeneration;
	// Listen server의 Client RPC는 즉시 실행될 수 있으므로 응답 전에 요청을 소비한다.
	ClearReloadRequest();
	if (Shooter && Shooter->HasAuthority() && Weapon)
	{
		Shooter->ClientReloadResult(Weapon, Request, Generation, true, true);
	}
}

void UShooterCombatComponent::PrepareForWeaponEquip()
{
	bRequireFireRelease |= bFireInputHeld || bWantsToFire;
	bRequireAimRelease |= bWantsToAim;
	ClearInputIntent();
	// 의도를 먼저 지워야 취소 콜백이 ADS나 자동 사격을 복원하지 않는다.
	CancelReloadInternal();
	ClearReloadRequest();
	// 취소 콜백이 예약한 이전 무기의 복구도 장착 경계를 넘기지 않는다.
	ResetAutoReloadRecovery();
	CancelMeleeAttack();
	SuspendAimInternal();
	if (AShooterCharacter* Shooter = GetShooterCharacter(); Shooter && Shooter->CurrentWeapon)
	{
		Shooter->CurrentWeapon->StopAttack();
	}
	RefreshCombatState();
}

void UShooterCombatComponent::HandleAimPressed()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || ShooterCharacter->IsDead() || ShooterCharacter->IsSuitTransitionBlocked())
	{
		return;
	}
	if (ShooterCharacter->TryBufferEquipAimPress() || bRequireAimRelease)
	{
		return;
	}
	if (ShooterCharacter->IsWeaponEquipInputBlocked())
	{
		bRequireAimRelease = true;
		return;
	}

	// 물리 입력에서만 순번을 발급한다. RPC와 이동 패킷은 같은 최종 의도를 전달한다.
	auto* Movement = CastChecked<UShooterCharacterMovementComponent>(ShooterCharacter->GetCharacterMovement());
	const uint32 InputSequence = Movement->RecordActionInput(true);
	if (!ShooterCharacter->HasAuthority())
	{
		ShooterCharacter->ServerSetAimState(true, Movement->GetSprintInputIntent(),
			InputSequence, Movement->GetMovementInputEpoch(), Movement->GetAimInputSwitchId(),
			Movement->IsLiveHoldSprintInput(), Movement->GetFireInputIntent(), ShooterCharacter->GetEquipActionGeneration());
	}

	ApplyAimInput(true);
}

void UShooterCombatComponent::StartAimInternal()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || bIsAiming)
	{
		return;
	}

	ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
	if (!RangedWeapon)
	{
		return;
	}

	if (ShooterCharacter->IsSprinting())
	{
		ShooterCharacter->MovementComponent->SuspendSprintForCombat();
		ShooterCharacter->RefreshMovementState();
	}

	// CombatComponent가 조준 입력 의도와 확정된 조준 상태를 함께 관리함
	bIsAiming = true;
	ShooterCharacter->CombatState = ECombatState::Aim;
	RangedWeapon->SetAiming(true);

	NotifyAimPresentation();
}

void UShooterCombatComponent::OnRep_IsAiming()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	// 서버의 ADS가 먼저 도착해도 소유자의 Raise나 최신 Release를 건너뛰지 않는다.
	// 홀드 의도는 남겨 두고 교체/잠금 완료 경계에서 기존 복구 경로로 다시 평가한다.
	if (ShooterCharacter && ShooterCharacter->IsLocallyControlled() && bIsAiming
		&& (!bWantsToAim || !CanAimInCurrentState()))
	{
		SuspendAimInternal();
		RefreshCombatState();
		return;
	}
	if (ShooterCharacter && ShooterCharacter->IsLocallyControlled() && !bIsAiming
		&& bWantsToAim && CanAimInCurrentState())
	{
		// 이전 중지 복제가 Raise 완료보다 늦게 와도 유효한 현재 홀드를 지우지 않는다.
		// 잠금/지상/현재 무기 검사는 그대로 거쳐 소유자의 예측만 복구한다.
		RestoreAimIfRequested();
		RefreshCombatState();
		return;
	}

	// 복제로 바뀐 조준 상태도 로컬 상태 전이와 같은 표시 갱신을 적용한다.
	NotifyAimPresentation();
}

void UShooterCombatComponent::NotifyAimPresentation()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	ShooterCharacter->OnShooterDynamicCrosshairChanged.Broadcast(bIsAiming);
	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		RangedWeapon->SetSightAimMaterialFlag(bIsAiming);
		ShooterCharacter->OnShooterAimingBlur.Broadcast(bIsAiming, RangedWeapon->ResolveADSBlurStencil());
	}
}

void UShooterCombatComponent::HandleAimReleased()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}
	bRequireAimRelease = false;
	ShooterCharacter->ReleaseEquipAimInput();

	auto* Movement = CastChecked<UShooterCharacterMovementComponent>(ShooterCharacter->GetCharacterMovement());
	const uint32 InputSequence = Movement->RecordActionInput(false);
	if (!ShooterCharacter->HasAuthority())
	{
		ShooterCharacter->ServerSetAimState(false, Movement->GetSprintInputIntent(),
			InputSequence, Movement->GetMovementInputEpoch(), Movement->GetAimInputSwitchId(),
			Movement->IsLiveHoldSprintInput(), Movement->GetFireInputIntent(), ShooterCharacter->GetEquipActionGeneration());
	}

	ApplyAimInput(false);
}

void UShooterCombatComponent::ApplyAimInput(bool bNewWantsToAim)
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}
	// 로컬의 게임플레이 취소/보정 false는 물리 Release가 아니다. 실제 해제 핸들러에서만 재입력을 연다.
	if (!bNewWantsToAim && !ShooterCharacter->IsLocallyControlled()) bRequireAimRelease = false;
	if (bNewWantsToAim && ShooterCharacter->IsWeaponEquipInputBlocked()) bRequireAimRelease = true;
	bNewWantsToAim &= !bRequireAimRelease;

	if (!bNewWantsToAim || ShooterCharacter->IsDead() || ShooterCharacter->IsSuitTransitionBlocked())
	{
		// 상태 적용은 과거 이동 재생에서도 호출된다. 물리 입력 취소 순번은 발급하지 않는다.
		bWantsToAim = false;
		SuspendAimInternal();
		RefreshCombatState();
		return;
	}

	bWantsToAim = true;
	// Aim은 실제 Sprint를 중지한다. Toggle은 해제하고 Hold는 제한 종료 후 재개한다.
	if (ShooterCharacter->MovementComponent)
	{
		ShooterCharacter->MovementComponent->SuspendSprintForCombat();
	}
	ShooterCharacter->RefreshMovementState();
	RestoreAimIfRequested();
	RefreshCombatState();
}

void UShooterCombatComponent::ApplyBufferedEquipAim()
{
	// 교체 전 홀드의 Release가 이전 세대에서 폐기됐어도 검증된 새 Press는 적용한다.
	bRequireAimRelease = false;
	ApplyAimInput(true);
}

bool UShooterCombatComponent::ShouldDelayFireForSprintExit(const AShooterCharacter& ShooterCharacter) const
{
	if (!ShooterCharacter.IsLocallyControlled() || ShooterCharacter.GetWeaponType() == EWeaponType::Melee)
	{
		return false;
	}

	const USkeletalMeshComponent* FirstPersonMesh = ShooterCharacter.GetFirstPersonMesh();
	const UShooterFirstPersonAnimInstance* FirstPersonAnimInstance = FirstPersonMesh
		? Cast<UShooterFirstPersonAnimInstance>(FirstPersonMesh->GetAnimInstance())
		: nullptr;

	return FirstPersonAnimInstance
		&& FirstPersonAnimInstance->GetViewModelSprintAlpha() > SprintFireAllowedAlpha;
}

void UShooterCombatComponent::UpdateFireInput(bool bHeld)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	// 원격 서버의 무순번 Attack RPC는 최신 이동 입력의 Fire 의도를 덮지 않는다.
	// 원격 입력은 ApplyActionInput의 공통 순번 검증을 통과한 값만 적용한다.
	if (!Shooter || !Shooter->IsLocallyControlled()) return;
	const bool bChanged = bFireInputHeld != bHeld;
	ApplyFireInput(bHeld);
	bHeld = bFireInputHeld;
	// 장착 정리가 held를 먼저 내려도 실제 Release는 서버에 새 순번으로 전달해야 한다.
	if (!bChanged && bHeld) return;
	auto* Input = CastChecked<UShooterCharacterMovementComponent>(Shooter->GetCharacterMovement());
	const uint32 Request = Input->RecordFireInput(bHeld, !bHeld);
	if (!Shooter->HasAuthority())
	{
		// 발사 대기는 소유자의 무기 복귀 연출을 기다린다. 그동안 서버도 Hold 의도를 지우지 않고 중지한다.
		Shooter->ServerSetAimState(Shooter->WantsToAim(), Input->GetSprintInputIntent(), Request,
			Input->GetMovementInputEpoch(), Input->GetAimInputSwitchId(), Input->IsLiveHoldSprintInput(), bHeld,
			Shooter->GetEquipActionGeneration());
	}
}

void UShooterCombatComponent::ApplyFireInput(bool bHeld)
{
	const AShooterCharacter* Shooter = GetShooterCharacter();
	if (!bHeld && (!Shooter || !Shooter->IsLocallyControlled()))
	{
		bRequireFireRelease = false;
	}
	if (bHeld && Shooter && Shooter->IsWeaponEquipInputBlocked())
	{
		bRequireFireRelease = true;
	}
	bFireInputHeld = bHeld && !bRequireFireRelease;
	if (!bFireInputHeld)
	{
		bResumeFireAfterReload = false;
		bAutoReloadRecoveryResumesFire = false;
	}
}

bool UShooterCombatComponent::IsSprintBlockedByAttack() const
{
	const AShooterCharacter* Shooter = GetShooterCharacter();
	return bFireInputHeld || bWantsToFire || bPendingSprintExitFire || bIsMeleeAttacking
		|| (Shooter && Shooter->CurrentWeapon && Shooter->CurrentWeapon->IsAttacking());
}

void UShooterCombatComponent::QueueSprintExitFire(AShooterCharacter& ShooterCharacter)
{
	// 첫 Press만 슬롯을 만든다. 복귀 중 추가 클릭은 홀드만 갱신하고 공격을 적재하지 않는다.
	if (bPendingSprintExitFire) return;
	const auto* Input = CastChecked<UShooterCharacterMovementComponent>(ShooterCharacter.GetCharacterMovement());
	const uint32 Request = Input->GetActionInputRequest();
	const uint32 Epoch = Input->GetMovementInputEpoch();
	if (!BeginSprintExitFire(ShooterCharacter.CurrentWeapon, Request, Epoch)) return;
	if (!ShooterCharacter.HasAuthority())
	{
		ShooterCharacter.ServerBeginSprintExitFire(ShooterCharacter.CurrentWeapon, Request, Epoch);
	}
}

bool UShooterCombatComponent::BeginSprintExitFire(AWeaponBase* Weapon, uint32 Request, uint32 Epoch)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || Request == 0) return false;
	const auto* Input = CastChecked<UShooterCharacterMovementComponent>(Shooter->GetCharacterMovement());
	if (Epoch != Input->GetMovementInputEpoch()
		|| (LastSprintExitEpoch == Epoch && static_cast<int32>(Request - LastSprintExitRequest) <= 0)) return false;

	// 거절한 요청도 소비한다. 중복 RPC가 제한 해제 뒤 과거 첫 발을 되살리지 못한다.
	LastSprintExitEpoch = Epoch;
	LastSprintExitRequest = Request;
	if (bPendingSprintExitFire || !IsValid(Weapon) || Weapon != Shooter->CurrentWeapon
		|| !Cast<ARangedWeaponBase>(Weapon) || !CanFireInCurrentState()
		|| Shooter->IsWeaponSwitchInProgress() || !Weapon->CanAttack() || Weapon->IsAttacking()) return false;

	bPendingSprintExitFire = true;
	bWantsToFire = true;
	PendingSprintExitWeapon = Weapon;
	PendingSprintExitRequest = Request;
	PendingSprintExitEpoch = Epoch;
	SprintExitFireDeadline = GetWorld()->GetTimeSeconds() + SprintExitFireTimeout;

	if (Shooter->IsSprinting())
	{
		Shooter->MovementComponent->SuspendSprintForCombat();
		Shooter->RefreshMovementState();
	}

	// 소유자는 기존 짧은 타이머로 포즈 복귀를 기다린다. 원격 서버는 준비 통보를 기다리되
	// 소유자가 사라진 요청은 한 번의 만료 타이머로 정리한다. 서버는 1P 알파를 읽지 않는다.
	const bool bOwner = Shooter->IsLocallyControlled();
	Shooter->GetWorldTimerManager().SetTimer(
		PendingSprintExitFireTimerHandle,
		this,
		bOwner ? &UShooterCombatComponent::RetryPendingSprintExitFire : &UShooterCombatComponent::CancelPendingSprintExitFire,
		bOwner ? FMath::Max(SprintExitFireRetryInterval, KINDA_SMALL_NUMBER) : SprintExitFireTimeout,
		false
	);
	return true;
}

void UShooterCombatComponent::RetryPendingSprintExitFire()
{
	if (!bPendingSprintExitFire) return;
	AShooterCharacter* Shooter = GetShooterCharacter();
	const auto* Input = Shooter ? CastChecked<UShooterCharacterMovementComponent>(Shooter->GetCharacterMovement()) : nullptr;
	if (!Shooter || PendingSprintExitWeapon.Get() != Shooter->CurrentWeapon
		|| !PendingSprintExitWeapon.IsValid() || PendingSprintExitEpoch != Input->GetMovementInputEpoch()
		|| GetWorld()->GetTimeSeconds() >= SprintExitFireDeadline
		|| !CanFireInCurrentState() || Shooter->IsWeaponSwitchInProgress()
		|| !PendingSprintExitWeapon->CanAttack())
	{
		CancelPendingSprintExitFire();
		return;
	}

	if (ShouldDelayFireForSprintExit(*Shooter))
	{
		Shooter->GetWorldTimerManager().SetTimer(PendingSprintExitFireTimerHandle, this,
			&UShooterCombatComponent::RetryPendingSprintExitFire,
			FMath::Max(SprintExitFireRetryInterval, KINDA_SMALL_NUMBER), false);
		return;
	}

	// 재시도는 새 Press가 아니다. Release 이후에도 첫 발만 전달하며 Fire 홀드를 올리지 않는다.
	if (Shooter->HasAuthority()) ResolveSprintExitFire(PendingSprintExitRequest, PendingSprintExitEpoch, true);
	else
	{
		Shooter->ServerResolveSprintExitFire(PendingSprintExitRequest, PendingSprintExitEpoch, true);
		ClearPendingSprintExitFire();
	}
}

void UShooterCombatComponent::ResolveSprintExitFire(uint32 Request, uint32 Epoch, bool bFire)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || !Shooter->HasAuthority() || !bPendingSprintExitFire
		|| Request != PendingSprintExitRequest || Epoch != PendingSprintExitEpoch) return;
	const auto* Input = CastChecked<UShooterCharacterMovementComponent>(Shooter->GetCharacterMovement());
	ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(PendingSprintExitWeapon.Get());
	const bool bCanFire = bFire && Epoch == Input->GetMovementInputEpoch()
		&& GetWorld()->GetTimeSeconds() < SprintExitFireDeadline && Weapon && Weapon == Shooter->CurrentWeapon
		&& CanFireInCurrentState() && !Shooter->IsWeaponSwitchInProgress() && Weapon->CanAttack();

	// 실행 전에 슬롯을 소비하므로 중복 준비 통보와 발사 콜백은 같은 요청을 재실행하지 못한다.
	const bool bRepeat = bFireInputHeld;
	ClearPendingSprintExitFire();
	if (bCanFire)
	{
		// 슬롯 소비와 실제 무기 시작 사이에도 Hold Sprint가 먼저 복구되지 않게 한다.
		bWantsToFire = true;
		StartAttackInternal();
		if (!bRepeat) Weapon->ReleaseAttack();
	}
	Shooter->RefreshMovementState();
}

void UShooterCombatComponent::CancelPendingSprintExitFire()
{
	if (!bPendingSprintExitFire) return;
	if (AShooterCharacter* Shooter = GetShooterCharacter(); Shooter && !Shooter->HasAuthority())
	{
		Shooter->ServerResolveSprintExitFire(PendingSprintExitRequest, PendingSprintExitEpoch, false);
	}
	ClearPendingSprintExitFire();
}

void UShooterCombatComponent::ClearPendingSprintExitFire()
{
	bPendingSprintExitFire = false;
	PendingSprintExitWeapon.Reset();
	PendingSprintExitRequest = 0;
	PendingSprintExitEpoch = 0;
	bWantsToFire = false;

	// 컴포넌트가 GC되는 종료 경계에서는 소유자 World만 남아 있을 수 있다.
	if (UWorld* World = GetWorld(); World && PendingSprintExitFireTimerHandle.IsValid())
	{
		World->GetTimerManager().ClearTimer(PendingSprintExitFireTimerHandle);
	}
}

bool UShooterCombatComponent::IsActionLockBlockingAimFire(const AShooterCharacter& ShooterCharacter) const
{
	const EShooterActionLock ActionLock = ShooterCharacter.GetActionLock();
	return ShooterCharacter.IsSuitTransitionBlocked()
		|| (ActionLock != EShooterActionLock::None && ActionLock != EShooterActionLock::Slide);
}

void UShooterCombatComponent::TryStartAttack()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (ShooterCharacter && Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[MeleeDiag][Input] Shooter=%s Authority=%d Weapon=%s SuitBlocked=%d Dead=%d ActionLock=%d Reloading=%d CanFire=%d"),
			*GetNameSafe(ShooterCharacter), ShooterCharacter->HasAuthority(), *GetNameSafe(ShooterCharacter->CurrentWeapon),
			ShooterCharacter->IsSuitTransitionBlocked(), ShooterCharacter->IsDead(), static_cast<int32>(ShooterCharacter->GetActionLock()),
			bIsReloading, CanFireInCurrentState());
	}
	if (!ShooterCharacter || ShooterCharacter->IsSuitTransitionBlocked())
	{
		return;
	}
	if (ShooterCharacter->IsDead()) return;
	if (ShooterCharacter->IsWeaponEquipInputBlocked())
	{
		bRequireFireRelease = true;
		return;
	}
	if (bRequireFireRelease)
	{
		return;
	}
	if (ShooterCharacter->GetWeaponType() != EWeaponType::Melee)
	{
		UpdateFireInput(true);
	}
	if (const ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
		Weapon && !Weapon->HasUsableAmmo())
	{
		// 빈 탄창은 Sprint 복귀/발사 자격 검사에서 먼저 거절된다. 그 경로보다 앞에서
		// 기존 무기·장착 세대 RPC로 서버에 전달하고, 발사 없이 재장전만 복구한다.
		if (ShooterCharacter->HasAuthority())
		{
			RequestAutoReloadRecovery();
		}
		else
		{
			ShooterCharacter->ServerStartAttack(ShooterCharacter->CurrentWeapon,
				ShooterCharacter->GetEquipActionGeneration());
		}
		return;
	}
	if (bPendingSprintExitFire) return;

	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("%s %s TryStartAttack CurrentWeapon=%s"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName(), *GetNameSafe(ShooterCharacter->CurrentWeapon));

	if (ShouldDelayFireForSprintExit(*ShooterCharacter))
	{
		QueueSprintExitFire(*ShooterCharacter);
		return;
	}

	StartAttackInternal();
}

void UShooterCombatComponent::ApplyBufferedEquipFireIntent(bool bHeld)
{
	// 교체 요청에 연결된 새 Press가 확인된 뒤에만 이전 장착의 Release 대기를 해제한다.
	bRequireFireRelease = false;
	UpdateFireInput(bHeld);
}

void UShooterCombatComponent::StartBufferedEquipFire(bool bHeld)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	ARangedWeaponBase* Weapon = Shooter ? Cast<ARangedWeaponBase>(Shooter->CurrentWeapon) : nullptr;
	if (!Shooter || !Shooter->HasAuthority() || Shooter->IsWeaponEquipInputBlocked()
		|| !IsValid(Weapon) || !Weapon->IsAutomaticFire() || Weapon->IsAttacking() || bPendingSprintExitFire)
	{
		return;
	}

	// 예약한 첫 발과 실행 시점의 버튼 상태를 따로 적용한다. 짧은 클릭을 새 홀드로 바꾸지 않는다.
	bRequireFireRelease = false;
	if (Shooter->IsLocallyControlled())
	{
		UpdateFireInput(bHeld);
	}
	else
	{
		ApplyFireInput(bHeld);
	}

	if (!Weapon->HasUsableAmmo())
	{
		RequestAutoReloadRecovery();
		return;
	}
	if (!CanFireInCurrentState() || !Weapon->CanAttack())
	{
		return;
	}

	StartAttackInternal();
	if (!bHeld && IsValid(Weapon) && Weapon == Shooter->CurrentWeapon && Weapon->IsAttacking())
	{
		// 첫 발의 쿨다운은 보존하고 이 요청에서 만든 연사만 닫는다.
		Weapon->ReleaseAttack();
	}
}

void UShooterCombatComponent::StartAttackInternal()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || bRequireFireRelease || !CanFireInCurrentState()) return;

	if (!ShooterCharacter->HasAuthority())
	{
		// 발사 판정은 서버가 하지만, 손맛을 위해 소유 클라이언트는 몽타주만 즉시 재생
		ShooterCharacter->ServerStartAttack(ShooterCharacter->CurrentWeapon, ShooterCharacter->GetEquipActionGeneration());
		return;
	}

	if (!CanFireInCurrentState())
	{
		return;
	}

	RefreshWeaponMode();
	ShooterCharacter->RefreshMovementState();

	if (ShooterCharacter->IsSprinting() && ShooterCharacter->WeaponMode != EWeaponMode::Melee)
	{
		ShooterCharacter->MovementComponent->SuspendSprintForCombat();
		ShooterCharacter->RefreshMovementState();
	}

	if (ShooterCharacter->CombatState == ECombatState::Reload)
	{
		CancelReloadInternal();
	}

	if (!ShooterCharacter->CurrentWeapon || !ShooterCharacter->CurrentWeapon->CanAttack())
	{
		if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
		{
			// 재입력으로 공격 시간을 초기화하지 않고 다음 반복에 사용할 유지 의도만 갱신한다.
			MeleeWeapon->StartAttack();
		}
		RefreshCombatState();
		return;
	}

	// 근접 입력 유지는 무기가 관리하므로 총기의 달리기 해제용 발사 의도와 분리한다.
	bWantsToFire = ShooterCharacter->WeaponMode != EWeaponMode::Melee;

	switch (ShooterCharacter->WeaponMode)
	{
	case EWeaponMode::Primary:
	case EWeaponMode::Secondary:
		ShooterCharacter->CombatState = ECombatState::Fire;
		break;
	case EWeaponMode::Melee:
		bIsMeleeAttacking = true;
		ShooterCharacter->CombatState = ECombatState::Attack;
		break;
	case EWeaponMode::None:
	default:
		ShooterCharacter->CombatState = ECombatState::Idle;
		return;
	}

	// 전투 상태가 확정된 뒤에만 서버에서 실제 발사와 몽타주를 진행
	ShooterCharacter->CurrentWeapon->StartAttack();
}

void UShooterCombatComponent::TryStopAttack()
{
	if (GetWorld()) GetWorld()->GetTimerManager().ClearTimer(OverchargeFireRecoveryTimerHandle);
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}
	UpdateFireInput(false);
	bRequireFireRelease = false;

	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("%s %s TryStopAttack CurrentWeapon=%s"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName(), *GetNameSafe(ShooterCharacter->CurrentWeapon));
	// Release는 연사만 끝낸다. 이미 수락한 첫 발은 별도 슬롯에서 복귀를 기다린다.
	if (!bPendingSprintExitFire) bWantsToFire = false;
	// 입력 해제는 서버에 전달하되 현재 휘두르기는 완료하고 다음 반복만 막는다.
	if (ShooterCharacter->GetWeaponType() == EWeaponType::Melee)
	{
		if (!ShooterCharacter->HasAuthority())
		{
			ShooterCharacter->ServerStopAttack(ShooterCharacter->CurrentWeapon, ShooterCharacter->GetEquipActionGeneration());
		}
		else if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
		{
			MeleeWeapon->ReleaseAttack();
		}
		return;
	}

	bIsMeleeAttacking = false;

	if (ShooterCharacter->HasAuthority())
	{
		if (ShooterCharacter->CurrentWeapon)
		{
			ShooterCharacter->CurrentWeapon->StopAttack();
		}
	}
	else
	{
		ShooterCharacter->ServerStopAttack(ShooterCharacter->CurrentWeapon, ShooterCharacter->GetEquipActionGeneration());
	}

	RefreshCombatState();
	ShooterCharacter->RefreshMovementState();
}

void UShooterCombatComponent::CancelMeleeAttack()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		MeleeWeapon->StopAttack();
	}
}

void UShooterCombatComponent::ResumeHeldFireAfterWeaponOvercharge()
{
	UWorld* World = GetWorld();
	if (!World) return;
	World->GetTimerManager().ClearTimer(OverchargeFireRecoveryTimerHandle);

	AShooterCharacter* Shooter = GetShooterCharacter();
	ARangedWeaponBase* Weapon = Shooter ? Cast<ARangedWeaponBase>(Shooter->CurrentWeapon) : nullptr;
	if (!Shooter || !Shooter->HasAuthority() || !bFireInputHeld
		|| Shooter->GetWeaponMode() != EWeaponMode::Primary || !CanFireInCurrentState()
		|| !Weapon || !Weapon->bIsAutomatic || Weapon->HasFixedBurst()
		|| Weapon->IsAttacking() || Weapon->IsReloading() || !Weapon->HasUsableAmmo())
	{
		return;
	}

	// 마지막 탄의 자동 재장전은 연사를 중단한다. 과부하가 재장전을 취소/충전한 뒤에는
	// Started 입력이 다시 오지 않으므로 서버에 남은 Hold 의도로 한 번만 재개를 예약한다.
	// RPM 무기는 StopAttack이 지운 발사 간격을 보장한다. 재사용 쿨다운은 남은 시간만 기다린다.
	const float RetryDelay = Weapon->GetAttackRetryDelay();
	const float Delay = (Weapon->GetReuseCooldown() > 0.0f
		? RetryDelay : FMath::Max(RetryDelay, Weapon->GetAutomaticFireInterval())) + KINDA_SMALL_NUMBER;
	const TWeakObjectPtr<ARangedWeaponBase> ExpectedWeapon(Weapon);
	World->GetTimerManager().SetTimer(OverchargeFireRecoveryTimerHandle,
		FTimerDelegate::CreateWeakLambda(this, [this, ExpectedWeapon]()
		{
			AShooterCharacter* CurrentShooter = GetShooterCharacter();
			ARangedWeaponBase* CurrentWeapon = ExpectedWeapon.Get();
			// 예약 이후의 입력 해제/교체/사망/액션 잠금을 다시 검사한다. 막혔으면 재예약하지 않는다.
			if (!CurrentShooter || !CurrentShooter->HasAuthority() || !bFireInputHeld
				|| !CurrentWeapon || CurrentShooter->CurrentWeapon != CurrentWeapon
				|| CurrentShooter->GetWeaponMode() != EWeaponMode::Primary || !CanFireInCurrentState()
				|| CurrentWeapon->IsAttacking() || !CurrentWeapon->CanAttack())
			{
				return;
			}
			TryStartAttack();
		}), Delay, false);
}

void UShooterCombatComponent::HandleWeaponAttackStopped()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	bWantsToFire = false;
	bIsMeleeAttacking = false;
	RefreshCombatState();
	ShooterCharacter->RefreshMovementState();
}

void UShooterCombatComponent::HandleAutoReloadRequested()
{
	// 마지막 탄을 직접 발사한 연사만 재개 의도를 남긴다. 빈 무기 장착과 빈 탄창 입력은 장전만 요청한다.
	StartAutoReload(bFireInputHeld && bWantsToFire);
}

void UShooterCombatComponent::StartAutoReload(bool bResumeHeldFire)
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority() || !CanReloadInCurrentState())
	{
		QueueAutoReloadRecovery(bResumeHeldFire);
		return;
	}

	ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
	if (!RangedWeapon || !RangedWeapon->CanReload() || bIsReloading)
	{
		return;
	}

	if (ShooterCharacter->CurrentWeapon->IsAttacking())
	{
		ShooterCharacter->CurrentWeapon->StopAttack();
	}
	bWantsToFire = false;

	if (!ShooterCharacter->CanStartAction(EShooterActionLock::Reload))
	{
		QueueAutoReloadRecovery(bResumeHeldFire);
		return;
	}

	ShooterCharacter->StopLean();

	SuspendAimInternal();

	RangedWeapon->BeginReload();
	if (!RangedWeapon->IsReloading())
	{
		return;
	}

	bResumeFireAfterReload = bResumeHeldFire && bFireInputHeld
		&& RangedWeapon->IsAutomaticFire() && !RangedWeapon->HasFixedBurst();
	BeginReloadInternal();
}

void UShooterCombatComponent::RequestAutoReloadRecovery()
{
	QueueAutoReloadRecovery(false);
}

void UShooterCombatComponent::QueueAutoReloadRecovery(bool bResumeHeldFire)
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || Shooter->IsDead() || Shooter->IsActorBeingDestroyed())
	{
		return;
	}
	if (!Shooter->HasAuthority())
	{
		ResumeAutoReloadPresentation();
		return;
	}

	ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(Shooter->CurrentWeapon);
	if (!Weapon || Weapon->GetCurrentAmmo() != 0 || !Weapon->CanReload() || bIsReloading)
	{
		return;
	}

	const uint32 Generation = Shooter->GetEquipActionGeneration();
	if (AutoReloadRecoveryWeapon.Get() != Weapon || AutoReloadRecoveryEquipGeneration != Generation)
	{
		ResetAutoReloadRecovery();
		AutoReloadRecoveryWeapon = Weapon;
		AutoReloadRecoveryEquipGeneration = Generation;
	}
	if (bAutoReloadRecoveryBlocked)
	{
		return;
	}

	bAutoReloadRecoveryPending = true;
	bAutoReloadRecoveryResumesFire |= bResumeHeldFire && bFireInputHeld;
	UWorld* World = GetWorld();
	if (World && !World->GetTimerManager().TimerExists(AutoReloadRecoveryTimerHandle))
	{
		// 취소/장착 함수는 잠금을 푼 뒤에도 이전 몽타주와 참조를 정리한다.
		// 그 호출이 끝난 다음 프레임에 시작하여 새 Reload가 이전 정리에 지워지지 않게 한다.
		AutoReloadRecoveryTimerHandle = World->GetTimerManager().SetTimerForNextTick(
			this, &UShooterCombatComponent::TryRecoverAutoReload);
	}
}

void UShooterCombatComponent::TryRecoverAutoReload()
{
	AutoReloadRecoveryTimerHandle.Invalidate();
	if (!bAutoReloadRecoveryPending || bAutoReloadRecoveryBlocked)
	{
		return;
	}

	AShooterCharacter* Shooter = GetShooterCharacter();
	ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(AutoReloadRecoveryWeapon.Get());
	if (!Shooter || !Shooter->HasAuthority() || Shooter->IsDead() || Shooter->IsActorBeingDestroyed()
		|| !Weapon || Weapon != Shooter->CurrentWeapon
		|| AutoReloadRecoveryEquipGeneration != Shooter->GetEquipActionGeneration())
	{
		ResetAutoReloadRecovery();
		return;
	}
	if (Weapon->GetCurrentAmmo() != 0 || !Weapon->CanReload() || bIsReloading)
	{
		bAutoReloadRecoveryPending = false;
		bAutoReloadRecoveryResumesFire = false;
		return;
	}

	Shooter->RefreshWeaponMode();
	if (!Shooter->GetController() || !CanReloadInCurrentState()
		|| !Shooter->CanStartAction(EShooterActionLock::Reload))
	{
		// 일시 차단은 반복 타이머로 감시하지 않는다. Possess/장착/잠금/슈트 전환의
		// 완료 경계에서 같은 무기와 최신 입력을 다시 확인한다.
		return;
	}

	const bool bResumeHeldFire = bAutoReloadRecoveryResumesFire;
	bAutoReloadRecoveryPending = false;
	bAutoReloadRecoveryResumesFire = false;
	StartAutoReload(bResumeHeldFire);
}

void UShooterCombatComponent::ResetAutoReloadRecovery()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(AutoReloadRecoveryTimerHandle);
	}
	AutoReloadRecoveryWeapon.Reset();
	AutoReloadRecoveryEquipGeneration = 0;
	bAutoReloadRecoveryPending = false;
	bAutoReloadRecoveryResumesFire = false;
	AutoReloadInterruptionCount = 0;
	bAutoReloadRecoveryBlocked = false;
}

void UShooterCombatComponent::BlockAutoReloadRecovery()
{
	ResetAutoReloadRecovery();
	if (const AShooterCharacter* Shooter = GetShooterCharacter())
	{
		AutoReloadRecoveryWeapon = Shooter->CurrentWeapon;
		AutoReloadRecoveryEquipGeneration = Shooter->GetEquipActionGeneration();
		bAutoReloadRecoveryBlocked = true;
	}
}

void UShooterCombatComponent::ResumeAutoReloadPresentation()
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || Shooter->HasAuthority() || !bDeferredAutoReloadPresentation)
	{
		return;
	}
	if (ActiveReloadWeapon.Get() != Shooter->CurrentWeapon
		|| ActiveReloadEquipGeneration != Shooter->GetEquipActionGeneration())
	{
		CancelReloadInternal();
		return;
	}
	if (Shooter->IsWeaponEquipInputBlocked() || Shooter->IsSuitTransitionBlocked())
	{
		return;
	}

	// 대기 중 완료/취소 응답은 ClearReloadRequest가 이미 제거한다. 아직 유효한
	// 서버 승인만 표시하며, 이 함수에서는 서버 탄약이나 발사 입력을 변경하지 않는다.
	if (Shooter->GetWeaponType() == EWeaponType::Pistol)
	{
		const USkeletalMeshComponent* FirstPersonMesh = Shooter->GetFirstPersonMesh();
		if (UShooterFirstPersonAnimInstance* Anim = FirstPersonMesh
			? Cast<UShooterFirstPersonAnimInstance>(FirstPersonMesh->GetAnimInstance()) : nullptr)
		{
			Anim->PreparePistolAutoReloadGrip();
		}
	}
	bDeferredAutoReloadPresentation = false;
	bIsReloading = true;
	Shooter->BeginActionLock(EShooterActionLock::Reload);
	SuspendAimInternal();
	BindReloadMontageEndedDelegates();
	Shooter->RefreshMovementState();
	Shooter->PlayFirstPersonActionMontage(EShooterMontageAction::Reload, Shooter->GetWeaponType());
}

void UShooterCombatComponent::RefreshCombatState()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	// 무기 타입에 따라 가능한 전투 상태 집합이 바뀌므로 항상 먼저 무기 모드를 동기화
	// CombatComponent가 전투 쪽 임시 플래그와 공개 combat enum을 단일 책임으로 갱신함
	RefreshWeaponMode();
	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		bIsReloading = bIsReloading || RangedWeapon->IsReloading();
	}
	else
	{
		bIsReloading = false;
	}
	const bool bSecondaryOnCooldown = IsSecondaryOnCooldown();

	if (ShooterCharacter->WeaponMode != EWeaponMode::Melee
		&& ShooterCharacter->CurrentWeapon
		&& !ShooterCharacter->CurrentWeapon->IsAttacking()
		&& bWantsToFire && !bPendingSprintExitFire)
	{
		OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("%s %s RefreshCombatState clearing stale fire intent"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName());
		bWantsToFire = false;
	}

	switch (ShooterCharacter->WeaponMode)
	{
	case EWeaponMode::Primary:
		if (bIsReloading)
		{
			ShooterCharacter->CombatState = ECombatState::Reload;
		}
		else if (bIsAiming)
		{
			ShooterCharacter->CombatState = ECombatState::Aim;
		}
		else if (bWantsToFire)
		{
			ShooterCharacter->CombatState = ECombatState::Fire;
		}
		else
		{
			ShooterCharacter->CombatState = ECombatState::Idle;
		}
		break;
	case EWeaponMode::Secondary:
		if (bIsReloading)
		{
			ShooterCharacter->CombatState = ECombatState::Reload;
		}
		else if (bSecondaryOnCooldown)
		{
			ShooterCharacter->CombatState = ECombatState::Cooldown;
		}
		else if (bWantsToFire)
		{
			ShooterCharacter->CombatState = ECombatState::Fire;
		}
		else if (bIsAiming)
		{
			ShooterCharacter->CombatState = ECombatState::Aim;
		}
		else
		{
			ShooterCharacter->CombatState = ECombatState::Idle;
		}
		break;
	case EWeaponMode::Melee:
	{
		const AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon);
		const EMeleeAttackPhase Phase = MeleeWeapon ? MeleeWeapon->GetAttackPhase() : EMeleeAttackPhase::Idle;
		bIsMeleeAttacking = Phase != EMeleeAttackPhase::Idle;
		ShooterCharacter->CombatState = Phase == EMeleeAttackPhase::Recovery
			? ECombatState::Recovery
			: (bIsMeleeAttacking ? ECombatState::Attack : ECombatState::Idle);
		break;
	}
	case EWeaponMode::None:
	default:
		ShooterCharacter->CombatState = ECombatState::Idle;
		break;
	}
}

void UShooterCombatComponent::RefreshWeaponMode()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	switch (ShooterCharacter->GetWeaponType())
	{
	case EWeaponType::Rifle:
		ShooterCharacter->WeaponMode = EWeaponMode::Primary;
		break;
	case EWeaponType::Pistol:
		ShooterCharacter->WeaponMode = EWeaponMode::Secondary;
		break;
	case EWeaponType::Melee:
		ShooterCharacter->WeaponMode = EWeaponMode::Melee;
		break;
	case EWeaponType::Unarmed:
	default:
		ShooterCharacter->WeaponMode = EWeaponMode::None;
		break;
	}
}

void UShooterCombatComponent::ResolveStateConflicts()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	if (ShooterCharacter->MovementState == EMovementState::Run
		&& (bWantsToAim || bWantsToFire))
	{
		ShooterCharacter->MovementComponent->SuspendSprintForCombat();
		ShooterCharacter->RefreshMovementState();
	}

	if (ShooterCharacter->IsSprinting() || bIsReloading)
	{
		ShooterCharacter->StopLean();
	}

	if (ShooterCharacter->CombatState == ECombatState::Reload && bWantsToFire)
	{
		CancelReloadInternal();
	}
}

void UShooterCombatComponent::StopAimInternal()
{
	if (AShooterCharacter* ShooterCharacter = GetShooterCharacter())
	{
		CastChecked<UShooterCharacterMovementComponent>(ShooterCharacter->GetCharacterMovement())
			->CancelActionInput(false, true);
	}
	bWantsToAim = false;
	SuspendAimInternal();
}

void UShooterCombatComponent::SuspendAimInternal()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	const bool bWasAiming = bIsAiming;
	bIsAiming = false;

	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		RangedWeapon->SetAiming(false);
		RangedWeapon->SetSightAimMaterialFlag(false);
	}

	if (bWasAiming)
	{
		NotifyAimPresentation();
	}
}

void UShooterCombatComponent::RestoreAimIfRequested()
{
	if (!bWantsToAim || bIsAiming)
	{
		return;
	}

	RefreshWeaponMode();
	if (CanAimInCurrentState())
	{
		StartAimInternal();
	}
}

void UShooterCombatComponent::BeginReloadInternal()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	// 리로드는 무기 내부 상태와 별개로 캐릭터 전투 상태도 함께 잠궈야 함
	// 리로드 상태는 여기서 먼저 잠그고, 이후 RefreshCombatState에서 무기 상태와 다시 맞춤
	const bool bServerAutoReload = ActiveReloadRequest == 0 && ShooterCharacter->HasAuthority();
	if (bServerAutoReload)
	{
		ServerAutoReloadSequence = (ServerAutoReloadSequence + 1) & ~ServerAutoReloadBit;
		if (ServerAutoReloadSequence == 0) ++ServerAutoReloadSequence;
		ActiveReloadRequest = ServerAutoReloadBit | ServerAutoReloadSequence;
	}
	++ReloadActionSerial;
	ActiveReloadWeapon = ShooterCharacter->CurrentWeapon;
	ActiveReloadEquipGeneration = ShooterCharacter->GetEquipActionGeneration();
	SuspendAimInternal();
	bIsReloading = true;
	ShooterCharacter->StopLean();
	ShooterCharacter->BeginActionLock(EShooterActionLock::Reload);
	ShooterCharacter->RefreshMovementState();
	ShooterCharacter->CombatState = ECombatState::Reload;
	ShooterCharacter->ForceNetUpdate();
	BindReloadMontageEndedDelegates();
	if (bServerAutoReload && !ShooterCharacter->IsLocallyControlled())
	{
		ShooterCharacter->ClientReloadResult(ShooterCharacter->CurrentWeapon, ActiveReloadRequest,
			ActiveReloadEquipGeneration, true, false);
	}

	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("%s %s BeginReloadInternal WeaponType=%d FPReload=%s TPReload=%s Local=%d Authority=%d"),
		OutlierNet::GetNetPrefix(ShooterCharacter),
		*ShooterCharacter->GetName(),
		static_cast<int32>(ShooterCharacter->GetWeaponType()),
		*GetNameSafe(ShooterCharacter->GetActionMontage(EShooterMontageAction::Reload, true)),
		*GetNameSafe(ShooterCharacter->GetActionMontage(EShooterMontageAction::Reload, false)),
		ShooterCharacter->IsLocallyControlled() ? 1 : 0,
		ShooterCharacter->HasAuthority() ? 1 : 0);

	ShooterCharacter->MulticastPlayThirdPersonActionMontage(EShooterMontageAction::Reload, ShooterCharacter->GetWeaponType());
	BindAuthoritativeReloadEndDelegate();
	if (ShooterCharacter->HasAuthority())
	{
		UAnimInstance* ReloadInstance = BoundThirdPersonReloadInstance.Get();
		UAnimMontage* ReloadMontage = ActiveThirdPersonReloadMontage.Get();
		if (!ReloadInstance || !ReloadMontage || !ReloadInstance->Montage_IsPlaying(ReloadMontage))
		{
			// 호환 몽타주가 없거나 재생에 실패하면 Notify를 기다리며 잠긴 상태로 남기지 않는다.
			UE_LOG(LogTemp, Warning, TEXT("[PresentationMontage] Reload cancelled: no playable authoritative montage Owner=%s"),
				*ShooterCharacter->GetName());
			// 설정 오류는 같은 장착 세대에서 자동 반복하지 않는다. 취소의 잠금 해제
			// 콜백보다 먼저 차단해야 다음 프레임에 실패한 Reload가 다시 시작되지 않는다.
			BlockAutoReloadRecovery();
			CancelReloadInternal();
			return;
		}
	}

	if (ShooterCharacter->IsLocallyControlled())
	{
		ShooterCharacter->PlayFirstPersonActionMontage(EShooterMontageAction::Reload, ShooterCharacter->GetWeaponType());
	}
	else if (ShooterCharacter->HasAuthority())
	{
		ShooterCharacter->ClientPlayFirstPersonActionMontage(EShooterMontageAction::Reload, ShooterCharacter->GetWeaponType(),
			ShooterCharacter->CurrentWeapon, ShooterCharacter->GetEquipActionGeneration());
	}
}

void UShooterCombatComponent::CancelReloadInternal()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || (!bIsReloading && ActiveReloadRequest == 0
		&& ShooterCharacter->GetActionLock() != EShooterActionLock::Reload))
	{
		return;
	}

	// 애니메이션 소유 반복음만 정리한다. 이동/LowHP 등 실제 상태가 소유한 소리는 유지한다.
	if (ShooterCharacter->MovementAudioSubsystem) ShooterCharacter->MovementAudioSubsystem->StopAnimationAudioLoops(ShooterCharacter);
	// 잠금 해제는 전투 상태를 다시 읽는다. 무기 Reload부터 내려 취소된 상태가 되살아나지 않게 한다.
	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ActiveReloadWeapon.IsValid()
		? ActiveReloadWeapon.Get() : ShooterCharacter->CurrentWeapon))
	{
		RangedWeapon->CancelReload();
	}
	bIsReloading = false;
	++ReloadActionSerial;
	SendReloadFinished();
	ShooterCharacter->EndActionLock(EShooterActionLock::Reload);
	UAnimMontage* FirstPersonMontage = ActiveFirstPersonReloadMontage.IsValid()
		? ActiveFirstPersonReloadMontage.Get() : ShooterCharacter->GetFirstPersonReloadMontage();
	UAnimMontage* ThirdPersonMontage = ActiveThirdPersonReloadMontage.IsValid()
		? ActiveThirdPersonReloadMontage.Get() : ShooterCharacter->GetActionMontage(EShooterMontageAction::Reload, false);
	UnbindReloadMontageEndedDelegates();

	ShooterCharacter->StopSplitMontages(FirstPersonMontage, ThirdPersonMontage);
	RefreshCombatState();
	RestoreAimIfRequested();
	ShooterCharacter->RefreshMovementState();
}

bool UShooterCombatComponent::CanStartFireAfterReload(const AShooterCharacter& Shooter,
	const ARangedWeaponBase* Weapon, uint32 EquipGeneration) const
{
	return IsValid(Weapon) && Shooter.CurrentWeapon == Weapon && Shooter.GetEquipActionGeneration() == EquipGeneration
		&& Weapon->IsAutomaticFire() && !Weapon->HasFixedBurst() && !Weapon->IsAttacking()
		&& CanFireInCurrentState() && Weapon->CanAttack();
}

void UShooterCombatComponent::FinishReloadInternal()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	if (!ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (!bIsReloading && ShooterCharacter->GetActionLock() != EShooterActionLock::Reload)
	{
		return;
	}
	if (ActiveReloadWeapon.Get() != ShooterCharacter->CurrentWeapon
		|| ActiveReloadEquipGeneration != ShooterCharacter->GetEquipActionGeneration()
		|| ShooterCharacter->IsWeaponEquipInputBlocked())
	{
		return;
	}

	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("Reload End"));
	const bool bResumeHeldFire = bResumeFireAfterReload;
	const bool bReservedFire = bReloadFireReserved;
	const bool bReservedFireHeld = bReloadFireHeld;
	const uint32 EquipGeneration = ActiveReloadEquipGeneration;
	ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
	if (RangedWeapon)
	{
		if (RangedWeapon->IsReloading())
		{
			UE_LOG(LogTemp, Warning, TEXT("%s %s Reload end applying missed commit"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName());
			RangedWeapon->FinishReload();
			ResetAutoReloadRecovery();
		}
	}

	if (ShooterCharacter->MovementAudioSubsystem)
	{
		ShooterCharacter->MovementAudioSubsystem->StopAnimationAudioLoops(ShooterCharacter);
	}
	bIsReloading = false;
	++ReloadActionSerial;
	SendReloadFinished();
	ShooterCharacter->EndActionLock(EShooterActionLock::Reload);
	UnbindReloadMontageEndedDelegates();
	RefreshCombatState();
	RestoreAimIfRequested();
	ShooterCharacter->RefreshMovementState();
	ShooterCharacter->ForceNetUpdate();

	// 장전 요청을 먼저 소비한 뒤, 이전 연사와 새 예약을 같은 발사 시작 경로로 처리한다.
	const bool bShouldFire = bReservedFire || (bResumeHeldFire && bFireInputHeld);
	if (bShouldFire && CanStartFireAfterReload(*ShooterCharacter, RangedWeapon, EquipGeneration))
	{
		StartAttackInternal();
		if (bReservedFire && !bReservedFireHeld && IsValid(RangedWeapon)
			&& RangedWeapon == ShooterCharacter->CurrentWeapon && RangedWeapon->IsAttacking())
		{
			// 짧은 클릭의 첫 발 쿨다운은 보존하고 이번 발사에서 만든 연사만 닫는다.
			RangedWeapon->ReleaseAttack();
		}
	}
}

void UShooterCombatComponent::OnRep_IsReloading()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}
	if (ShooterCharacter->IsWeaponEquipInputBlocked())
	{
		bIsReloading = false;
		return;
	}
	// 소유자의 수명은 식별자가 있는 RPC가 관리한다. 늦은 bool 복제가 다음 요청을 바꾸지 않는다.
	if (ShooterCharacter->IsLocallyControlled())
	{
		bIsReloading = ActiveReloadWeapon.IsValid();
		return;
	}

	if (bIsReloading)
	{
		SuspendAimInternal();
		ShooterCharacter->RefreshMovementState();
		return;
	}

	if (ShooterCharacter->MovementAudioSubsystem) ShooterCharacter->MovementAudioSubsystem->StopAnimationAudioLoops(ShooterCharacter);
	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		RangedWeapon->CancelReload();
	}
	ShooterCharacter->EndActionLock(EShooterActionLock::Reload);
	UnbindReloadMontageEndedDelegates();
	RefreshCombatState();
	RestoreAimIfRequested();
	ShooterCharacter->RefreshMovementState();
}

void UShooterCombatComponent::BindReloadMontageEndedDelegates()
{
	UnbindReloadMontageEndedDelegates();
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter)
	{
		return;
	}

	ActiveFirstPersonReloadMontage = ShooterCharacter->GetActionMontage(EShooterMontageAction::Reload, true);
	ActiveThirdPersonReloadMontage = ShooterCharacter->GetActionMontage(EShooterMontageAction::Reload, false);
	BoundFirstPersonReloadInstance = ShooterCharacter->GetFirstPersonMesh()
		? ShooterCharacter->GetFirstPersonMesh()->GetAnimInstance() : nullptr;
	BoundThirdPersonReloadInstance = ShooterCharacter->GetMesh()
		? ShooterCharacter->GetMesh()->GetAnimInstance() : nullptr;
}

void UShooterCombatComponent::BindAuthoritativeReloadEndDelegate()
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	UAnimInstance* Instance = BoundThirdPersonReloadInstance.Get();
	UAnimMontage* Montage = ActiveThirdPersonReloadMontage.Get();
	if (!Shooter || !Shooter->HasAuthority() || !Instance || !Montage) return;
	const uint32 Serial = ReloadActionSerial;
	// 동일한 몽타주 에셋을 재사용해도 이전 재생 인스턴스의 종료는 새 리로드를 끝내지 못한다.
	FOnMontageEnded EndDelegate;
	EndDelegate.BindWeakLambda(this, [this, Serial](UAnimMontage* EndedMontage, bool bInterrupted)
	{
		if (Serial == ReloadActionSerial) HandleReloadMontageEnded(EndedMontage, bInterrupted);
	});
	Instance->Montage_SetEndDelegate(EndDelegate, Montage);
}

void UShooterCombatComponent::UnbindReloadMontageEndedDelegates()
{
	// 교체 후 Mesh에서 조회하면 새 인스턴스가 나온다. 실제 연결했던 이전 인스턴스에서 제거한다.
	if (UAnimInstance* ThirdPersonAnimInstance = BoundThirdPersonReloadInstance.Get())
	{
		ThirdPersonAnimInstance->OnMontageEnded.RemoveDynamic(this, &UShooterCombatComponent::HandleReloadMontageEnded);
	}

	if (UAnimInstance* FirstPersonAnimInstance = BoundFirstPersonReloadInstance.Get())
	{
		FirstPersonAnimInstance->OnMontageEnded.RemoveDynamic(this, &UShooterCombatComponent::HandleReloadMontageEnded);
	}
	BoundFirstPersonReloadInstance.Reset();
	BoundThirdPersonReloadInstance.Reset();
	ActiveFirstPersonReloadMontage.Reset();
	ActiveThirdPersonReloadMontage.Reset();
}

void UShooterCombatComponent::HandleReloadMontageEnded(UAnimMontage* Montage, bool bInterrupted)
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority())
	{
		return;
	}

	const bool bIsReloadMontage =
		Montage && (Montage == ActiveFirstPersonReloadMontage.Get() ||
		Montage == ActiveThirdPersonReloadMontage.Get());
	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("%s %s HandleReloadMontageEnded Montage=%s Interrupted=%d IsReloadMontage=%d Reloading=%d ActionLock=%d"),
		OutlierNet::GetNetPrefix(ShooterCharacter),
		*ShooterCharacter->GetName(),
		*GetNameSafe(Montage),
		bInterrupted ? 1 : 0,
		bIsReloadMontage ? 1 : 0,
		bIsReloading ? 1 : 0,
		static_cast<int32>(ShooterCharacter->GetActionLock()));
	if (!bIsReloadMontage || !bIsReloading || ActiveReloadWeapon.Get() != ShooterCharacter->CurrentWeapon
		|| ActiveReloadEquipGeneration != ShooterCharacter->GetEquipActionGeneration()
		|| ShooterCharacter->IsWeaponEquipInputBlocked())
	{
		return;
	}

	if (bInterrupted)
	{
		const ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon);
		if (Weapon && Weapon->GetCurrentAmmo() == 0)
		{
			if (AutoReloadRecoveryWeapon.Get() != Weapon
				|| AutoReloadRecoveryEquipGeneration != ShooterCharacter->GetEquipActionGeneration())
			{
				ResetAutoReloadRecovery();
				AutoReloadRecoveryWeapon = ShooterCharacter->CurrentWeapon;
				AutoReloadRecoveryEquipGeneration = ShooterCharacter->GetEquipActionGeneration();
			}
			// 최초 시작 경로와 무관하게 충전 전 중단을 한 번 복구한다. 같은 세대에서
			// 복구 몽타주까지 중단되면 설정/슬롯 충돌의 자동 재시작 고리를 끊는다.
			++AutoReloadInterruptionCount;
			if (AutoReloadInterruptionCount > 1)
			{
				UE_LOG(LogTemp, Warning, TEXT("[AutoReloadRecovery] Repeated interruption Owner=%s Weapon=%s Generation=%u"),
					*ShooterCharacter->GetName(), *GetNameSafe(ShooterCharacter->CurrentWeapon),
					ShooterCharacter->GetEquipActionGeneration());
				BlockAutoReloadRecovery();
			}
		}
		CancelReloadInternal();
		return;
	}

	FinishReloadInternal();
}

void UShooterCombatComponent::HandleReloadCommitNotify()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || ShooterCharacter->IsSuitTransitionBlocked()
		|| ShooterCharacter->IsWeaponEquipInputBlocked() || !bIsReloading
		|| ActiveReloadWeapon.Get() != ShooterCharacter->CurrentWeapon
		|| ActiveReloadEquipGeneration != ShooterCharacter->GetEquipActionGeneration())
	{
		return;
	}

	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("%s %s HandleReloadCommitNotify"), OutlierNet::GetNetPrefix(ShooterCharacter), *ShooterCharacter->GetName());

	if (!ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		RangedWeapon->FinishReload();
		ResetAutoReloadRecovery();
	}
}

void UShooterCombatComponent::HandleMeleeHitNotify()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[MeleeDiag][Notify] Event=Hit Shooter=%s Authority=%d Weapon=%s"),
		*GetNameSafe(ShooterCharacter), ShooterCharacter && ShooterCharacter->HasAuthority(), *GetNameSafe(ShooterCharacter ? ShooterCharacter->CurrentWeapon : nullptr));
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		MeleeWeapon->HandleHitNotify();
	}
}

void UShooterCombatComponent::HandleMeleeTraceBeginNotify()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[MeleeDiag][Notify] Event=TraceBegin Shooter=%s Authority=%d Weapon=%s"),
		*GetNameSafe(ShooterCharacter), ShooterCharacter && ShooterCharacter->HasAuthority(), *GetNameSafe(ShooterCharacter ? ShooterCharacter->CurrentWeapon : nullptr));
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		MeleeWeapon->BeginMeleeTrace();
	}
}

void UShooterCombatComponent::HandleMeleeTraceTickNotify()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[MeleeDiag][Notify] Event=TraceTick Shooter=%s Authority=%d Weapon=%s"),
		*GetNameSafe(ShooterCharacter), ShooterCharacter && ShooterCharacter->HasAuthority(), *GetNameSafe(ShooterCharacter ? ShooterCharacter->CurrentWeapon : nullptr));
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		MeleeWeapon->TickMeleeTrace();
	}
}

void UShooterCombatComponent::HandleMeleeTraceEndNotify()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[MeleeDiag][Notify] Event=TraceEnd Shooter=%s Authority=%d Weapon=%s"),
		*GetNameSafe(ShooterCharacter), ShooterCharacter && ShooterCharacter->HasAuthority(), *GetNameSafe(ShooterCharacter ? ShooterCharacter->CurrentWeapon : nullptr));
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		MeleeWeapon->EndMeleeTrace();
	}
}

void UShooterCombatComponent::HandleMeleeRecoveryEndNotify()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[MeleeDiag][Notify] Event=RecoveryEnd Shooter=%s Authority=%d Weapon=%s"),
		*GetNameSafe(ShooterCharacter), ShooterCharacter && ShooterCharacter->HasAuthority(), *GetNameSafe(ShooterCharacter ? ShooterCharacter->CurrentWeapon : nullptr));
	if (!ShooterCharacter || !ShooterCharacter->HasAuthority())
	{
		return;
	}

	if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
	{
		MeleeWeapon->HandleRecoveryEndNotify();
	}
}

bool UShooterCombatComponent::CanEnterCombatState(EWeaponMode InWeaponMode, ECombatState NextState) const
{
	switch (InWeaponMode)
	{
	case EWeaponMode::Primary:
		return NextState == ECombatState::Idle || NextState == ECombatState::Fire || NextState == ECombatState::Aim || NextState == ECombatState::Reload;
	case EWeaponMode::Secondary:
		return NextState == ECombatState::Idle || NextState == ECombatState::Fire || NextState == ECombatState::Aim || NextState == ECombatState::Reload || NextState == ECombatState::Cooldown;
	case EWeaponMode::Melee:
		return NextState == ECombatState::Idle || NextState == ECombatState::Attack || NextState == ECombatState::Recovery;
	case EWeaponMode::None:
	default:
		return NextState == ECombatState::Idle;
	}
}

bool UShooterCombatComponent::CanAimInCurrentState() const
{
	const AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	return ShooterCharacter
		&& !ShooterCharacter->IsDead()
		&& !ShooterCharacter->IsSuitTransitionBlocked()
		&& !ShooterCharacter->IsWeaponEquipInputBlocked()
		&& !bRequireAimRelease
		&& Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon)
		&& !IsActionLockBlockingAimFire(*ShooterCharacter)
		&& !ShooterCharacter->IsWeaponSwitchInProgress()
		&& ShooterCharacter->GetCharacterMovement()->IsMovingOnGround()
		&& (ShooterCharacter->WeaponMode == EWeaponMode::Primary || ShooterCharacter->WeaponMode == EWeaponMode::Secondary);
}

bool UShooterCombatComponent::CanReloadInCurrentState() const
{
	const AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || ShooterCharacter->IsDead() || ShooterCharacter->IsSuitTransitionBlocked()
		|| ShooterCharacter->IsWeaponEquipInputBlocked())
	{
		return false;
	}

	const bool bActionLockedByNonSlide =
		ShooterCharacter->IsActionLocked() &&
		ShooterCharacter->GetActionLock() != EShooterActionLock::Slide;

	return !bActionLockedByNonSlide
		&& (ShooterCharacter->WeaponMode == EWeaponMode::Primary || ShooterCharacter->WeaponMode == EWeaponMode::Secondary);
}

bool UShooterCombatComponent::CanFireInCurrentState() const
{
	const AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	if (!ShooterCharacter || ShooterCharacter->IsDead() || ShooterCharacter->IsSuitTransitionBlocked()
		|| ShooterCharacter->IsArenaPlacementInputLocked() || ShooterCharacter->IsWeaponEquipInputBlocked() || bRequireFireRelease
		|| ShooterCharacter->CurrentWeapon == nullptr)
	{
		return false;
	}

	if (IsActionLockBlockingAimFire(*ShooterCharacter))
	{
		return false;
	}

	// 총기는 현재 Hip/ADS 설정으로 발사한다. Slide 전용 시작 제한은 근접 옵션에만 적용한다.
	if (ShooterCharacter->IsSliding()
		&& ShooterCharacter->GetWeaponType() == EWeaponType::Melee
		&& !ShooterCharacter->AllowsMeleeAttackWhileSliding())
	{
		return false;
	}

	if (bIsReloading)
	{
		return false;
	}

	if (ShooterCharacter->WeaponMode == EWeaponMode::Secondary && IsSecondaryOnCooldown())
	{
		return false;
	}

	return true;
}

bool UShooterCombatComponent::IsSecondaryOnCooldown() const
{
	const AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	const ARangedWeaponBase* RangedWeapon = ShooterCharacter
		? Cast<ARangedWeaponBase>(ShooterCharacter->CurrentWeapon)
		: nullptr;
	return ShooterCharacter
		&& ShooterCharacter->WeaponMode == EWeaponMode::Secondary
		&& RangedWeapon
		&& RangedWeapon->IsOnReuseCooldown();
}

void UShooterCombatComponent::BindWeaponReuseCooldownObserver()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	UOutlierAbilitySystemComponent* AbilitySystem = ShooterCharacter
		? ShooterCharacter->GetOutlierAbilitySystemComponent()
		: nullptr;
	if (!AbilitySystem || WeaponReuseCooldownTagChangedHandle.IsValid())
	{
		return;
	}

	WeaponReuseCooldownTagChangedHandle = AbilitySystem->RegisterGameplayTagEvent(
		OutlierGameplayTags::Cooldown::Weapon::Reuse(),
		EGameplayTagEventType::AnyCountChange).AddUObject(
			this,
			&UShooterCombatComponent::HandleWeaponReuseCooldownTagChanged);
}

void UShooterCombatComponent::UnbindWeaponReuseCooldownObserver()
{
	AShooterCharacter* ShooterCharacter = GetShooterCharacter();
	UOutlierAbilitySystemComponent* AbilitySystem = ShooterCharacter
		? ShooterCharacter->GetOutlierAbilitySystemComponent()
		: nullptr;
	if (AbilitySystem && WeaponReuseCooldownTagChangedHandle.IsValid())
	{
		AbilitySystem->RegisterGameplayTagEvent(
			OutlierGameplayTags::Cooldown::Weapon::Reuse(),
			EGameplayTagEventType::AnyCountChange).Remove(WeaponReuseCooldownTagChangedHandle);
	}
	WeaponReuseCooldownTagChangedHandle.Reset();
}

void UShooterCombatComponent::HandleWeaponReuseCooldownTagChanged(
	const FGameplayTag CooldownTag,
	int32 NewCount)
{
	(void)CooldownTag;
	(void)NewCount;
	RefreshCombatState();
}

void UShooterCombatComponent::ClearInputIntent()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(OverchargeFireRecoveryTimerHandle);
	}
	bFireInputHeld = false;
	bResumeFireAfterReload = false;
	bReloadFireReserved = false;
	bReloadFireHeld = false;
	bAutoReloadRecoveryResumesFire = false;
	CancelPendingSprintExitFire();
	bWantsToAim = false;
	bWantsToFire = false;
	if (AShooterCharacter* ShooterCharacter = GetShooterCharacter())
	{
		if (AMeleeWeaponBase* MeleeWeapon = Cast<AMeleeWeaponBase>(ShooterCharacter->CurrentWeapon))
		{
			MeleeWeapon->ReleaseAttack();
		}
	}
}
