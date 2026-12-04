// Fill out your copyright notice in the Description page of Project Settings.


#include "Drone/Partner/PartnerCharacter.h"
#include "Logging/OutlierLog.h"

#include "Curves/CurveFloat.h"
#include "TimerManager.h"
#include "Audio/OutlierAudioFeedback.h"
#include "Drone/Partner/PartnerPlayerController.h"
#include "Drone/Partner/PartnerInputConfig.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Camera/CameraComponent.h"
#include "Drone/Partner/PartnerDistanceComponent.h"
#include "Drone/Partner/PartnerMovementComponent.h"
#include "Drone/Partner/PartnerSupportComponent.h"
#include "Drone/Partner/PartnerCombatComponent.h"
#include "Drone/Partner/PartnerSpriteAnimationComponent.h"
#include "Drone/Partner/PartnerHackComponent.h"
#include "Drone/Partner/PartnerEMPComponent.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Drone/DroneMoveDataRow.h"
#include "Drone/DroneControlDataRow.h"
#include "PostProcess/MaterialPostProcessSubsystem.h"
#include "PostProcess/OutlierPostProcessVolume.h"
#include "Drone/Partner/PartnerSkillCommonRow.h"
#include "Drone/Partner/PartnerSkillDataRow.h"
#include "Drone/Partner/PartnerSurvivalDataRow.h"
#include "Drone/Partner/PartnerVitalityComponent.h"
#include "Drone/Partner/PartnerCameraAssistDataRow.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "Shooter/ShooterCharacter.h"
#include "OutlierPlayerState.h"
#include "LocalPlayerUISubSystem.h"
#include "TagDrivenUIGameplayTags.h"
#include "Perception/AISense_Hearing.h"
#include "Enemy/EnemyRoomSubsystem.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "Upgrade/OutlierUpgradeComponent.h"
#include "Weapon/WeaponBase.h"
#include "Weapon/RangedWeaponBase.h"
#include "Weapon/LaserWeapon.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GAS/Attributes/OutlierVitalAttributeSet.h"
#include "GAS/Attributes/OutlierPartnerMovementAttributeSet.h"
#include "GAS/Attributes/OutlierPartnerCombatAttributeSet.h"
#include "GameplayEffect.h"
#include "Settings/LocalPlayerSettingsSubsystem.h"
#include "Engine/LocalPlayer.h"
#include "LocalPlayerPostProcessSubsystem.h"
#include "Templates/UnrealTemplate.h"
#include "Environment/PartnerLightVolume.h"
#include "Components/SpotLightComponent.h"

UAISense_Sight::EVisibilityResult APartnerCharacter::CanBeSeenFrom(
	const FCanBeSeenFromContext& Context, FVector& OutSeenLocation,
	int32& OutNumberOfLoSChecksPerformed, int32& OutNumberOfAsyncLosCheckRequested,
	float& OutSightStrength, int32* UserData,
	const FOnPendingVisibilityQueryProcessedDelegate* Delegate)
{
	return BoneSight.Query(*this, GetMesh(), ResolveSightBoneRegistration(), Context,
		OutSeenLocation, OutNumberOfLoSChecksPerformed, OutNumberOfAsyncLosCheckRequested, OutSightStrength);
}
const FOutlierSightBoneCache& APartnerCharacter::ResolveSightBoneRegistration() const
{
	SightBoneCache.Resolve(GetMesh() ? GetMesh()->GetSkeletalMeshAsset() : nullptr, SightBones);
	return SightBoneCache;
}

namespace
{
	void CollectSocketNamesByPrefix(
		const USkeletalMeshComponent* MeshComponent,
		FName SocketPrefix,
		TArray<FName>& OutSocketNames)
	{
		if (!MeshComponent || SocketPrefix.IsNone())
		{
			return;
		}

		const FString PrefixString = SocketPrefix.ToString();
		for (const FName SocketName : MeshComponent->GetAllSocketNames())
		{
			const FString SocketString = SocketName.ToString();
			if (SocketName == SocketPrefix || SocketString.StartsWith(PrefixString))
			{
				OutSocketNames.Add(SocketName);
			}
		}

		OutSocketNames.Sort(
			[](const FName& Left, const FName& Right)
			{
				return Left.LexicalLess(Right);
			});
	}
}

void APartnerCharacter::InitializeReadabilityStencil_Implementation(bool bPreserveExistingStencil)
{
	if (GetNetMode() == NM_DedicatedServer) return;
	USkeletalMeshComponent* ThirdPersonMesh = GetMesh();
	if (!ThirdPersonMesh) return;
	TArray<USceneComponent*> Components;
	ThirdPersonMesh->GetChildrenComponents(true, Components);
	Components.Add(ThirdPersonMesh);
	for (USceneComponent* Component : Components)
	{
		ApplyReadabilityStencil(Cast<UMeshComponent>(Component), ReadabilityStencilValue, bPreserveExistingStencil);
	}
}

void APartnerCharacter::PostInitializeComponents()
{
	Super::PostInitializeComponents();
	// Blueprint lights may default to visible. Start dark before BeginPlay or the first rendered frame.
	TInlineComponentArray<USpotLightComponent*> Lights(this);
	for (USpotLightComponent* Light : Lights)
	{
		Light->SetVisibility(false);
	}
}

void APartnerCharacter::BeginPlay()
{
	if (ThirdPersonTiltRoot && GetMesh()->GetAttachParent() != ThirdPersonTiltRoot)
	{
		GetMesh()->AttachToComponent(
			ThirdPersonTiltRoot,
			FAttachmentTransformRules::KeepRelativeTransform
		);
	}

	Super::BeginPlay();
	IOutlierReadabilityTarget::Execute_InitializeReadabilityStencil(this, false);
	RefreshAbilitySystemActorInfo();
	BindPartnerCooldownUIObserver();
	BindGasMobilityObservers();

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->SetMovementMode(MOVE_Flying);
		MoveComp->GravityScale = 0.0f;
		MoveComp->MaxFlySpeed = bIsAccelerate ? BoostSpeed : MoveSpeed;
		MoveComp->BrakingDecelerationFlying = Deceleration;
	}

	EnsurePartnerDataInitialized();
	AttachBoostVFXToMeshes();
	RefreshMovementLoopAudio();
	// Also initialize Partners spawned after the volumes, including spawns outside all volumes.
	GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		if (!HasActorBegunPlay() || IsActorBeingDestroyed()) return;
		GetCapsuleComponent()->UpdateOverlaps();
		APartnerLightVolume::RefreshPartnerLights(this);
	}));
}

void APartnerCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	BoneSight.Shutdown();
	OutlierAudioFeedback::StopLoops(this);
	UnbindLocalInputSettings();
	SetStandby(false);
	if (HasAuthority())
	{
		if (CombatComponent)
		{
			CombatComponent->CancelForReboot();
		}

		AWeaponBase* WeaponToRemove = GetCurrentWeapon();
		const bool bOwnsWeapon = IsValid(WeaponToRemove) && WeaponToRemove->GetOwner() == this;
		SetLaserWeapon(nullptr);
		EquipWeapon(nullptr);
		if (bOwnsWeapon)
		{
			WeaponToRemove->OnOwnerLost();
		}
	}

	if (HasAuthority() && CachedShooterCharacter)
	{
		CachedShooterCharacter->CancelActiveQuantumLeap(false);
		CachedShooterCharacter->EndActiveBulletReflection(false);
		CachedShooterCharacter->EndActiveWeaponOvercharge(false);
	}
	UnbindPartnerCooldownUIObserver();
	UnbindGasCombatObservers();
	UnbindGasMobilityObservers();
	RefreshKnockDownPostProcess(true);
	CleanupBoostVFXComponents();
	if (PartnerVitalityComponent)
	{
		PartnerVitalityComponent->BeginOwnerTeardown();
	}
	if (OutlierAbilitySystemComponent)
	{
		OutlierAbilitySystemComponent->ClearForPawn(this);
	}

	Super::EndPlay(EndPlayReason);
}

DEFINE_LOG_CATEGORY(LogPartnerInputDebug);

void APartnerCharacter::LogActionInputState(const TCHAR* Event) const
{
	OUTLIER_LOG(Partner, LogPartnerInputDebug, Display,
		TEXT("Event=%s Partner=%s World=%s NetMode=%d Role=%d Local=%d Controller=%s Input=%s InputPtr=%p Settings=%s Subsystem=%s BoostKeys=%d AttackKeys=%d FreshBoost=%d HeldBoost=%d Epoch=%u"),
		Event, *GetNameSafe(this), *GetNameSafe(GetWorld()), static_cast<int32>(GetNetMode()),
		static_cast<int32>(GetLocalRole()), IsLocallyControlled(), *GetNameSafe(GetController()),
		*GetNameSafe(InputComponent), static_cast<const void*>(InputComponent.Get()),
		*GetNameSafe(LocalInputSettings.Get()), *GetNameSafe(AccelerateInputSubsystem.Get()),
		AccelerateInputKeys.Num(), AttackInputKeys.Num(), bAccelerateNeedsFreshPress,
		bAccelerateInputHeld, AccelerateInputEpoch);
}

void APartnerCharacter::PawnClientRestart()
{
	LogActionInputState(TEXT("PawnClientRestart.Before"));
	Super::PawnClientRestart();
	// 클라이언트는 빙의 복귀 시 기존 InputComponent를 재사용하여 Setup을 건너뛸 수 있다.
	// 액션 바인딩 생성과 별개로, 로컬 조종을 재개할 때마다 설정 구독과 키 목록을 복구한다.
	if (IsLocallyControlled() && Cast<UEnhancedInputComponent>(InputComponent)
		&& Cast<UPartnerInputConfig>(InputConfig))
	{
		BindLocalInputSettings();
	}
	LogActionInputState(TEXT("PawnClientRestart.After"));
}

void APartnerCharacter::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	ResetAccelerateInput();
	NotifyStandbyActivity();
	bStandbyAimInitialized = false;
	RefreshAbilitySystemActorInfo();
	RefreshPartnerHackChargeUI();
	LogActionInputState(TEXT("PossessedBy.After"));
	// 리슨 서버 호스트가 다운된 파트너에 빙의한 경우.
	RefreshKnockDownPostProcess();

	if (bIsAccelerate)
	{
		StartBoostNoiseTimer();
	}
}


bool APartnerCharacter::IsDebugPairInvulnerable() const
{
	// 빙의 중에는 Partner의 Controller/PlayerState가 비어도 기존 페어 연결은 유지된다.
	const AOutlierPlayerState* ShooterState = IsValid(CachedShooterCharacter)
		? CachedShooterCharacter->GetPlayerState<AOutlierPlayerState>() : nullptr;
	const AOutlierPlayerState* PartnerState = GetPlayerState<AOutlierPlayerState>();
	return ShooterState && ShooterState->GetPartnerCharacter() == this
		&& (!PartnerState || PartnerState->GetPairId() == ShooterState->GetPairId())
		&& ShooterState->IsDebugPairInvulnerable();
}

float APartnerCharacter::ReceiveOutlierDamage(const FOutlierDamageRequest& Request)
{
	if (!HasAuthority() || !CanBeDamaged() || Request.DamageAmount <= 0.0f || !OutlierAbilitySystemComponent
		|| OutlierDamage::IsEditorInvulnerable(this))
	{
		return 0.0f;
	}
	if (OutlierDamage::IsDeveloperInvincible(this))
	{
		// Reboot/빙의 보호 등 다른 면역의 효과와 수명은 변경하지 않는다.
		if (!OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead()))
		{
			if (Request.bHasDamageOrigin)
			{
				ClientShowDamageFeedback(Request.DamageOrigin, 0.0f);
			}
			NotifyStandbyActivity();
			if (FaceSpriteAnimationComponent)
			{
				FaceSpriteAnimationComponent->SetTemporaryEmotion(EPartnerEmotion::Surprised);
			}
			OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.02.State.Hit"));
		}
		return 0.0f;
	}
	const AOutlierPlayerState* PartnerState = GetPlayerState<AOutlierPlayerState>();
	const TWeakObjectPtr<AShooterCharacter> ShooterAtHit = CachedShooterCharacter.Get();
	const bool bTriggerPairGameOver = ShooterAtHit.IsValid()
		&& (Request.DamageTag == OutlierDamage::InstantKillTag()
			|| (PartnerState && !PartnerState->IsPairSuitAcquired()));
	if (bTriggerPairGameOver && ShooterAtHit->IsDead())
	{
		return 0.0f;
	}
	const float HealthBefore = OUTLIER_LOG_ACTIVE(Partner, LogTemp, Display)
		? OutlierAbilitySystemComponent->GetNumericAttribute(UOutlierVitalAttributeSet::GetHealthAttribute()) : 0.0f;
	bool bApplied = false;
	{
		// 슈트 전 HP 소진과 환경 즉사는 Reboot 대신 GameOver로 이어진다. 비치명 피해는 HP만 감소한다.
		TGuardValue<bool> RebootGuard(PartnerVitalityComponent->bSuppressRebootForDamage, bTriggerPairGameOver);
		bApplied = OutlierAbilitySystemComponent->ApplyDamageToSelf(
			Request.DamageAmount,
			Request.EventInstigator,
			Request.DamageCauser,
			Request.DamageTag);
	}
	OUTLIER_LOG(Partner, LogTemp, Display,
		TEXT("[PartnerHP][Damage] Actor=%s World=%s Amount=%.2f Applied=%d HP=%.2f->%.2f"),
		*GetNameSafe(this), *GetNameSafe(GetWorld()), Request.DamageAmount, bApplied,
		HealthBefore, OutlierAbilitySystemComponent->GetNumericAttribute(UOutlierVitalAttributeSet::GetHealthAttribute()));
	if (bApplied)
	{
		// Partner의 실제 피격도 같은 쌍의 은신을 해제한다. 패시브 은신 예외는 능력이 판단한다.
		if (CachedShooterCharacter && !CachedShooterCharacter->IsDead())
		{
			if (UOutlierAbilitySystemComponent* ShooterASC = CachedShooterCharacter->GetOutlierAbilitySystemComponent())
			{
				ShooterASC->NotifyShooterStealthDamage();
			}
		}
		NotifyStandbyActivity();
		if (FaceSpriteAnimationComponent)
		{
			FaceSpriteAnimationComponent->SetDeathEmotionActive(!CanResumeMovementAfterSuitTransition());
			FaceSpriteAnimationComponent->SetTemporaryEmotion(EPartnerEmotion::Surprised);
		}
		OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.02.State.Hit"));
		// Partner 는 실드 없이 Health 로 바로 들어가지만, 같은 AttributeSet 기록을 그대로 쓴다.
		const UOutlierVitalAttributeSet* VitalSet = OutlierAbilitySystemComponent->GetSet<UOutlierVitalAttributeSet>();
		ClientShowDamageFeedback(Request.DamageOrigin, VitalSet ? VitalSet->GetLastHealthDamage() : 0.0f,
			VitalSet ? VitalSet->GetLastShieldDamage() : 0.0f);
	}

	if (bApplied && bTriggerPairGameOver && GetVitalAttributeSet()->GetHealth() <= 0.0f && ShooterAtHit.IsValid()
		&& CachedShooterCharacter == ShooterAtHit.Get())
	{
		// 피해 콜백 중 교체된 페어에는 사망을 전달하지 않고, 피격 당시 Shooter의 기존 경로만 사용한다.
		ShooterAtHit->Die();
	}
	return bApplied ? Request.DamageAmount : 0.0f;
}

void APartnerCharacter::UnPossessed()
{
	LogActionInputState(TEXT("UnPossessed.Before"));
	ResetAccelerateInput();
	UnbindLocalInputSettings();
	NotifyStandbyActivity();
	bStandbyAimInitialized = false;
	StopBoostNoiseTimer();

	if (CombatComponent)
	{
		CombatComponent->ForceStopAttack();
	}

	if (MovementComponent)
	{
		// 소유권이 바뀌면 이전 소유자의 추종 요청과 입력 세션을 남기지 않는다.
		MovementComponent->ResetAutoFollowForOwnerChange();
		MovementComponent->ClearFlightInput();
	}

	PreferredManualMoveMode = EPartnerMoveMode::Normal;
	bHasLocalFlightPreference = false;
	ApplyMoveMode(EPartnerMoveMode::Normal);
	Super::UnPossessed();
	LogActionInputState(TEXT("UnPossessed.After"));
	RefreshAbilitySystemActorInfo();
	RefreshKnockDownPostProcess();
}

void APartnerCharacter::OnRep_Controller()
{
	LogActionInputState(TEXT("OnRep_Controller.Before"));
	Super::OnRep_Controller();
	if (!IsLocallyControlled())
	{
		ResetAccelerateInput();
		UnbindLocalInputSettings();
		PreferredManualMoveMode = EPartnerMoveMode::Normal;
		bHasLocalFlightPreference = false;
	}
	if (MovementComponent && !IsLocallyControlled())
	{
		MovementComponent->ResetAutoFollowForOwnerChange();
	}
	RefreshAbilitySystemActorInfo();
	RefreshPartnerCooldownUI();
	RefreshKnockDownPostProcess();
	LogActionInputState(TEXT("OnRep_Controller.After"));
}

void APartnerCharacter::OnRep_PlayerState()
{
	Super::OnRep_PlayerState();
	RefreshDistanceMonitoring();
}

UAbilitySystemComponent* APartnerCharacter::GetAbilitySystemComponent() const
{
	return OutlierAbilitySystemComponent;
}

void APartnerCharacter::RefreshAbilitySystemActorInfo()
{
	RefreshDistanceMonitoring();
	if (OutlierAbilitySystemComponent)
	{
		OutlierAbilitySystemComponent->InitializeForPawn(this);
		BindGasCombatObservers();
	}
	if (UpgradeComponent
		&& OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->IsPartnerAbilitiesConfigured())
	{
		UpgradeComponent->SyncFromPlayerState();
	}
	if (PartnerVitalityComponent)
	{
		PartnerVitalityComponent->BindObservers();
	}
}

void APartnerCharacter::BindPartnerCooldownUIObserver()
{
	if (!OutlierAbilitySystemComponent || PartnerCooldownEffectAddedHandle.IsValid())
	{
		return;
	}

	PartnerCooldownEffectAddedHandle =
		OutlierAbilitySystemComponent->OnActiveGameplayEffectAddedDelegateToSelf.AddUObject(
			this,
			&APartnerCharacter::HandlePartnerCooldownEffectAdded);
	PartnerHackChargesChangedHandle = OutlierAbilitySystemComponent->OnPartnerHackChargeStateChanged.AddUObject(
		this, &APartnerCharacter::HandlePartnerHackChargesChanged);
	SkillCooldownTimeChangedHandle = OutlierAbilitySystemComponent->OnSkillCooldownTimeChanged.AddUObject(
		this, &APartnerCharacter::HandleSkillCooldownTimeChanged);

	// 쿨타임 시작은 EffectAdded로 받고, 종료는 태그 제거로 받는다.
	// 로컬 게이지 예상 시간이 아니라 GAS의 종료 통지에서 회복 연출을 확정한다.
	const FGameplayTag CooldownTags[] =
	{
		OutlierGameplayTags::Cooldown::Partner::EMP(),
		OutlierGameplayTags::Cooldown::Partner::Shield(),
		OutlierGameplayTags::Cooldown::Partner::Scan()
	};
	for (const FGameplayTag& CooldownTag : CooldownTags)
	{
		PartnerCooldownTagHandles.Add(CooldownTag,
			OutlierAbilitySystemComponent->RegisterGameplayTagEvent(CooldownTag, EGameplayTagEventType::NewOrRemoved)
			.AddUObject(this, &APartnerCharacter::HandlePartnerCooldownTagChanged));
	}
}

void APartnerCharacter::UnbindPartnerCooldownUIObserver()
{
	if (OutlierAbilitySystemComponent && PartnerCooldownEffectAddedHandle.IsValid())
	{
		OutlierAbilitySystemComponent->OnActiveGameplayEffectAddedDelegateToSelf.Remove(
			PartnerCooldownEffectAddedHandle);
	}
	PartnerCooldownEffectAddedHandle.Reset();
	if (OutlierAbilitySystemComponent)
	{
		OutlierAbilitySystemComponent->OnPartnerHackChargeStateChanged.Remove(PartnerHackChargesChangedHandle);
		OutlierAbilitySystemComponent->OnSkillCooldownTimeChanged.Remove(SkillCooldownTimeChangedHandle);
		for (const auto& Entry : PartnerCooldownTagHandles)
		{
			OutlierAbilitySystemComponent->RegisterGameplayTagEvent(Entry.Key, EGameplayTagEventType::NewOrRemoved)
				.Remove(Entry.Value);
		}
	}
	PartnerCooldownTagHandles.Reset();
	PartnerHackChargesChangedHandle.Reset();
	SkillCooldownTimeChangedHandle.Reset();
}

float APartnerCharacter::GetPossessedWeaponDamageMultiplier() const
{
	const float UpgradeMultiplier = OutlierAbilitySystemComponent
		? OutlierAbilitySystemComponent->GetNumericAttribute(UOutlierPartnerCombatAttributeSet::GetHackedDroneDamageMultiplierAttribute()) : 1.0f;
	return GetBasePossessionDamageMultiplier() * (FMath::IsFinite(UpgradeMultiplier) ? FMath::Max(0.0f, UpgradeMultiplier) : 1.0f);
}

void APartnerCharacter::GetWeaponDamageModifiers(FWeaponDamageModifiers& OutModifiers) const
{
	OutModifiers = CachedWeaponDamageModifiers;
}

void APartnerCharacter::BindGasCombatObservers()
{
	if (!OutlierAbilitySystemComponent) return;
	const FGameplayAttribute Attribute = UOutlierPartnerCombatAttributeSet::GetBasicAttackStunMultiplierAttribute();
	if (!StunMultiplierChangedHandle.IsValid())
	{
		StunMultiplierChangedHandle = OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(Attribute)
			.AddUObject(this, &APartnerCharacter::HandleStunMultiplierChanged);
	}
	if (!AttackStunnedTagChangedHandle.IsValid())
	{
		AttackStunnedTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
			OutlierGameplayTags::State::Stunned(), EGameplayTagEventType::NewOrRemoved)
			.AddUObject(this, &APartnerCharacter::HandleAttackStunnedTagChanged);
	}
	// Upgrades may already have been projected before possession/rebinding.
	CachedWeaponDamageModifiers.StunMultiplier = OutlierAbilitySystemComponent->GetNumericAttribute(Attribute);
}

void APartnerCharacter::UnbindGasCombatObservers()
{
	if (OutlierAbilitySystemComponent)
	{
		OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
			UOutlierPartnerCombatAttributeSet::GetBasicAttackStunMultiplierAttribute()).Remove(StunMultiplierChangedHandle);
		OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
			OutlierGameplayTags::State::Stunned(), EGameplayTagEventType::NewOrRemoved).Remove(AttackStunnedTagChangedHandle);
	}
	StunMultiplierChangedHandle.Reset();
	AttackStunnedTagChangedHandle.Reset();
}

void APartnerCharacter::HandleStunMultiplierChanged(const FOnAttributeChangeData& ChangeData)
{
	CachedWeaponDamageModifiers.StunMultiplier = ChangeData.NewValue;
}

void APartnerCharacter::HandleAttackStunnedTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	if (NewCount > 0 && (HasAuthority() || IsLocallyControlled()) && CombatComponent && IsValid(LaserWeapon))
	{
		CombatComponent->CancelLaserInput();
	}
}

void APartnerCharacter::HandlePartnerCooldownTagChanged(const FGameplayTag CooldownTag, int32 NewCount)
{
	if (NewCount == 0)
	{
		// 빙의 중 일시 정지는 쿨타임 효과를 제거하지만 재사용 가능이 아니다.
		if (HasAuthority() && OutlierAbilitySystemComponent
			&& !OutlierAbilitySystemComponent->ArePartnerSkillCooldownsSuspended())
		{
			OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.02.Skill.Ready"));
		}
		NotifyPartnerCooldownUI(CooldownTag);
	}
}

void APartnerCharacter::BindGasMobilityObservers()
{
	if (!OutlierAbilitySystemComponent || MoveSpeedChangedHandle.IsValid())
	{
		return;
	}

	MoveSpeedChangedHandle = OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierPartnerMovementAttributeSet::GetMoveSpeedAttribute()).AddUObject(
			this, &APartnerCharacter::HandleMoveSpeedChanged);
	BoostSpeedChangedHandle = OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierPartnerMovementAttributeSet::GetBoostSpeedAttribute()).AddUObject(
			this, &APartnerCharacter::HandleBoostSpeedChanged);
	// Down(Reboot) 진입/해제는 태그 복제로 모든 머신에 전달된다. 이동 루프를 각 머신에서 갱신한다.
	RebootingTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::Rebooting(), EGameplayTagEventType::NewOrRemoved).AddUObject(
			this, &APartnerCharacter::HandleRebootingTagChanged);
}

void APartnerCharacter::UnbindGasMobilityObservers()
{
	if (!OutlierAbilitySystemComponent)
	{
		return;
	}

	OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierPartnerMovementAttributeSet::GetMoveSpeedAttribute()).Remove(MoveSpeedChangedHandle);
	OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierPartnerMovementAttributeSet::GetBoostSpeedAttribute()).Remove(BoostSpeedChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::Rebooting(), EGameplayTagEventType::NewOrRemoved).Remove(RebootingTagChangedHandle);
	MoveSpeedChangedHandle.Reset();
	BoostSpeedChangedHandle.Reset();
	RebootingTagChangedHandle.Reset();
}

void APartnerCharacter::HandleRebootingTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	if (NewCount == 0)
	{
		RestoreManualMoveMode();
	}
	RefreshMovementLoopAudio();
	RefreshKnockDownPostProcess();
}

void APartnerCharacter::RefreshKnockDownPostProcess(bool bForceStop)
{
	const APlayerController* PlayerController = GetController<APlayerController>();
	ULocalPlayer* LocalPlayer = !bForceStop && PlayerController && IsLocallyControlled()
		? PlayerController->GetLocalPlayer()
		: nullptr;
	const bool bRebooting = LocalPlayer
		&& OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting());

	if (LocalPlayer)
	{
		if (ULocalPlayerUISubSystem* UI = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
		{
			UI->OnPartnerKnockDownChanged(bRebooting);
		}
	}

	// 다운이 풀렸거나 조종하는 로컬 플레이어가 바뀌었으면 이전 화면의 연출을 끈다.
	if (ULocalPlayer* PreviousLocalPlayer = KnockDownPostProcessLocalPlayer.Get();
		PreviousLocalPlayer && (!bRebooting || PreviousLocalPlayer != LocalPlayer))
	{
		if (ULocalPlayerUISubSystem* UI = PreviousLocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
		{
			UI->OnPartnerKnockDownChanged(false);
		}
		if (ULocalPlayerPostProcessSubsystem* PreviousSubsystem = PreviousLocalPlayer->GetSubsystem<ULocalPlayerPostProcessSubsystem>())
		{
			PreviousSubsystem->StopPartnerKnockDown();
		}
		KnockDownPostProcessLocalPlayer.Reset();
	}

	if (!bRebooting || KnockDownPostProcessLocalPlayer.Get() == LocalPlayer)
	{
		return;
	}

	ULocalPlayerPostProcessSubsystem* Subsystem = LocalPlayer->GetSubsystem<ULocalPlayerPostProcessSubsystem>();
	if (!Subsystem)
	{
		return;
	}

	// Reboot GE는 Duration이 있어서 클라이언트도 남은 시간 / 전체 시간을 그대로 읽을 수 있다.
	float RebootRemaining = 0.0f;
	float RebootDuration = 0.0f;
	const FGameplayEffectQuery RebootQuery = FGameplayEffectQuery::MakeQuery_MatchAnyOwningTags(
		FGameplayTagContainer(OutlierGameplayTags::State::Rebooting()));
	for (const TPair<float, float>& TimeRemainingAndDuration
		: OutlierAbilitySystemComponent->GetActiveEffectsTimeRemainingAndDuration(RebootQuery))
	{
		if (TimeRemainingAndDuration.Value > RebootDuration)
		{
			RebootRemaining = TimeRemainingAndDuration.Key;
			RebootDuration = TimeRemainingAndDuration.Value;
		}
	}

	// GE 시간을 못 읽으면 데이터 테이블의 다운 시간으로 처음부터 돈다.
	if (RebootDuration <= 0.0f && PartnerVitalityComponent)
	{
		RebootDuration = PartnerVitalityComponent->GetConfiguredRebootTime();
		RebootRemaining = RebootDuration;
	}
	if (RebootDuration <= 0.0f)
	{
		return;
	}

	const float RebootElapsed = FMath::Max(0.0f, RebootDuration - RebootRemaining);
	Subsystem->StartPartnerKnockDown(RebootDuration, RebootElapsed);
	KnockDownPostProcessLocalPlayer = LocalPlayer;

	// KnockDown 화면이 덮이므로 그 전에 떠 있던 피격 피드백(진행 중 + 대기 중)을 정리한다.
	if (ULocalPlayerUISubSystem* UISubsystem = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
	{
		UISubsystem->ClearDamageFeedback();
		// 포스트프로세스와 같은 시간축으로 KnockDown 텍스트 Effect 진행도를 맞춘다.
		UISubsystem->SetPartnerKnockDownTiming(RebootDuration, RebootElapsed);
	}
}

void APartnerCharacter::HandleMoveSpeedChanged(const FOnAttributeChangeData& ChangeData)
{
	MoveSpeed = ChangeData.NewValue;
	RefreshMobilityFromAttributes();
}

void APartnerCharacter::HandleBoostSpeedChanged(const FOnAttributeChangeData& ChangeData)
{
	BoostSpeed = ChangeData.NewValue;
	RefreshMobilityFromAttributes();
}

void APartnerCharacter::RefreshMobilityFromAttributes()
{
	// GAS Attribute 변경(업그레이드 GE 적용 - 서버, 복제 반영 - 클라이언트)을
	// CharacterMovement 와 PartnerMovementComponent 에 즉시 반영한다.
	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->MaxFlySpeed = bIsAccelerate ? BoostSpeed : MoveSpeed;
	}

	if (MovementComponent)
	{
		MovementComponent->ApplyPartnerFlightSettings();
	}
}

void APartnerCharacter::HandlePartnerCooldownEffectAdded(
	UAbilitySystemComponent* AbilitySystem,
	const FGameplayEffectSpec& EffectSpec,
	FActiveGameplayEffectHandle EffectHandle)
{
	(void)AbilitySystem;
	(void)EffectHandle;
	if (!EffectSpec.Def)
	{
		return;
	}

	const FGameplayTagContainer& GrantedTags = EffectSpec.Def->GetGrantedTags();
	const FGameplayTag CooldownTags[] =
	{
		OutlierGameplayTags::Cooldown::Partner::EMP(),
		OutlierGameplayTags::Cooldown::Partner::Shield(),
		OutlierGameplayTags::Cooldown::Partner::Scan()
	};
	for (const FGameplayTag& CooldownTag : CooldownTags)
	{
		if (GrantedTags.HasTagExact(CooldownTag))
		{
			NotifyPartnerCooldownUI(CooldownTag);
			return;
		}
	}
}

void APartnerCharacter::HandleSkillCooldownTimeChanged(const FGameplayTag& CooldownTag)
{
	if (CooldownTag == OutlierGameplayTags::Cooldown::Partner::EMP()
		|| CooldownTag == OutlierGameplayTags::Cooldown::Partner::Shield()
		|| CooldownTag == OutlierGameplayTags::Cooldown::Partner::Scan())
	{
		NotifyPartnerCooldownUI(CooldownTag);
	}
}

void APartnerCharacter::RefreshPartnerCooldownUI()
{
	const FGameplayTag CooldownTags[] =
	{
		OutlierGameplayTags::Cooldown::Partner::EMP(),
		OutlierGameplayTags::Cooldown::Partner::Shield(),
		OutlierGameplayTags::Cooldown::Partner::Scan()
	};
	for (const FGameplayTag& CooldownTag : CooldownTags)
	{
		NotifyPartnerCooldownUI(CooldownTag);
	}
	RefreshPartnerHackChargeUI();
}

void APartnerCharacter::RefreshDistanceMonitoring()
{
	if (DistanceComponent)
	{
		DistanceComponent->RefreshActivationFromPlayerState();
	}
}

void APartnerCharacter::RefreshPartnerSuitUI()
{
	if (APartnerPlayerController* PartnerController = Cast<APartnerPlayerController>(GetController()))
	{
		PartnerController->RefreshPartnerSuitUI();
	}
}

void APartnerCharacter::NotifyPartnerCooldownUI(const FGameplayTag& CooldownTag)
{
	// 해킹은 쿨타임 중에도 잔여 횟수로 사용할 수 있다. 일반 쿨타임 경로가 막대를 덮어쓰지 않게 한다.
	if (CooldownTag == OutlierGameplayTags::Cooldown::Partner::Hacking())
	{
		return;
	}
	if (!IsLocallyControlled() || !OutlierAbilitySystemComponent)
	{
		return;
	}

	const float Remaining = OutlierAbilitySystemComponent->GetPartnerCooldownRemaining(CooldownTag);

	APlayerController* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	ULocalPlayerUISubSystem* UISubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>()
		: nullptr;
	if (!UISubsystem)
	{
		return;
	}

	FGameplayTag AbilityTag;
	if (CooldownTag == OutlierGameplayTags::Cooldown::Partner::EMP())
	{
		AbilityTag = TagDrivenUITags::Ability::Partner::EMP();
	}
	else if (CooldownTag == OutlierGameplayTags::Cooldown::Partner::Shield())
	{
		AbilityTag = TagDrivenUITags::Ability::Partner::Shield();
	}
	else if (CooldownTag == OutlierGameplayTags::Cooldown::Partner::Scan())
	{
		AbilityTag = TagDrivenUITags::Ability::Partner::Scan();
	}
	if (AbilityTag.IsValid())
	{
		UISubsystem->OnAbilityUsed(AbilityTag, Remaining);
	}
}

void APartnerCharacter::HandlePartnerHackChargesChanged(bool bRecovered)
{
	if (bRecovered && HasAuthority())
	{
		OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.02.Skill.Ready"));
	}
	RefreshPartnerHackChargeUI(bRecovered);
}

void APartnerCharacter::RefreshPartnerHackChargeUI(bool bPlayRecoveryFeedback)
{
	if (!IsLocallyControlled() || !OutlierAbilitySystemComponent)
	{
		return;
	}
	APlayerController* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	ULocalPlayerUISubSystem* UI = LocalPlayer ? LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>() : nullptr;
	if (!UI)
	{
		return;
	}

	// 기존 횟수 충전 게이지를 우선한다. 충전 중이 아니면 취소 제한의 남은 시간을 표시한다.
	const FOutlierPartnerHackChargeState& State = OutlierAbilitySystemComponent->GetPartnerHackChargeState();
	if (State.bInitialized)
	{
		const bool bShowRecharge = State.RechargeDuration > 0.0f;
		const float DisplayDuration = bShowRecharge ? State.RechargeDuration : State.RetryDuration;
		const float DisplayRemaining = bShowRecharge
			? OutlierAbilitySystemComponent->GetPartnerHackRechargeRemaining()
			: OutlierAbilitySystemComponent->GetPartnerHackRetryRemaining();
		UI->SetPartnerAbilityChargeState(OutlierGameplayTags::Ability::Partner::Hacking(),
			State.CurrentCharges, State.MaxCharges, DisplayDuration,
			DisplayRemaining, bPlayRecoveryFeedback, State.bRetryBlocked);
	}
}

void APartnerCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	LogActionInputState(TEXT("SetupPlayerInputComponent.Begin"));
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	if (MovementComponent)
	{
		MovementComponent->ClearFlightInput();
	}

	// Set up Action Bindings
	UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent);
	UPartnerInputConfig* PartnerInputConfig = Cast<UPartnerInputConfig>(InputConfig);
	if (!EnhancedInputComponent || !PartnerInputConfig) {
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("[OutlierInputDebug] Partner input bind failed: EnhancedInput=%s PartnerInputConfig=%s RawInputConfig=%s RawClass=%s"),
			*GetNameSafe(EnhancedInputComponent),
			*GetNameSafe(PartnerInputConfig),
			*GetNameSafe(InputConfig),
			InputConfig ? *GetNameSafe(InputConfig->GetClass()) : TEXT("None")
		);
		return;
	}

	// Started 뒤 액션이 취소된 경우에도 공격 의도를 남기지 않는다.
	EnhancedInputComponent->BindAction(PartnerInputConfig->AttackAction, ETriggerEvent::Canceled,
		this, &APartnerCharacter::HandleAttackInputCanceled);

#if WITH_EDITOR
	OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Input binding Partner=%s Action=%s"),
		*GetNameSafe(this), *GetNameSafe(PartnerInputConfig->LaserAttackAction));
#endif
	if (PartnerInputConfig->LaserAttackAction)
	{
		EnhancedInputComponent->BindAction(PartnerInputConfig->LaserAttackAction, ETriggerEvent::Started,
			this, &APartnerCharacter::HandleLaserAttackStarted);
		EnhancedInputComponent->BindAction(PartnerInputConfig->LaserAttackAction, ETriggerEvent::Completed,
			this, &APartnerCharacter::HandleLaserAttackReleased);
		EnhancedInputComponent->BindAction(PartnerInputConfig->LaserAttackAction, ETriggerEvent::Canceled,
			this, &APartnerCharacter::HandleLaserAttackCanceled);
	}

	// AreaOfEffect
	EnhancedInputComponent->BindAction(PartnerInputConfig->AreaOfEffectAction,	ETriggerEvent::Started,   this, &APartnerCharacter::AreaOfEffect);

	// CameraAssist
	EnhancedInputComponent->BindAction(PartnerInputConfig->CameraAssistAction,	ETriggerEvent::Triggered, this, &APartnerCharacter::CameraAssist);
	EnhancedInputComponent->BindAction(PartnerInputConfig->CameraAssistAction,  ETriggerEvent::Completed, this, &APartnerCharacter::StopCameraAssist);
	EnhancedInputComponent->BindAction(PartnerInputConfig->CameraAssistAction, ETriggerEvent::Canceled, this, &APartnerCharacter::StopCameraAssist);

	// Hacking
	EnhancedInputComponent->BindAction(PartnerInputConfig->HackingAction,		ETriggerEvent::Started,	  this, &APartnerCharacter::TryHacking);
	EnhancedInputComponent->BindAction(PartnerInputConfig->HackingAction,		ETriggerEvent::Completed, this, &APartnerCharacter::EndHacking);
	EnhancedInputComponent->BindAction(PartnerInputConfig->HackingAction,		ETriggerEvent::Canceled,  this, &APartnerCharacter::EndHacking);

	// Scan
	EnhancedInputComponent->BindAction(PartnerInputConfig->ScanAction,			ETriggerEvent::Started,   this, &APartnerCharacter::Scan);	
	//EnhancedInputComponent->BindAction(PartnerInputConfig->ScanAction, ETriggerEvent::Started, this, &APartnerCharacter::TestAbilityScan);

	// Shield
	EnhancedInputComponent->BindAction(PartnerInputConfig->ShieldAction,		ETriggerEvent::Started,	  this, &APartnerCharacter::Shield);

	// SyncMove
	EnhancedInputComponent->BindAction(PartnerInputConfig->SyncMoveAction,		ETriggerEvent::Triggered, this, &APartnerCharacter::SyncMove);
	EnhancedInputComponent->BindAction(PartnerInputConfig->SyncMoveAction,		ETriggerEvent::Completed, this, &APartnerCharacter::StopSyncMove);
	EnhancedInputComponent->BindAction(PartnerInputConfig->SyncMoveAction, ETriggerEvent::Canceled, this, &APartnerCharacter::StopSyncMove);

	// Accelerate
	EnhancedInputComponent->BindAction(PartnerInputConfig->AccelerateAction,	ETriggerEvent::Started,	  this, &APartnerCharacter::ToggleAccelerate);
	EnhancedInputComponent->BindAction(PartnerInputConfig->AccelerateAction,	ETriggerEvent::Completed, this, &APartnerCharacter::ReleaseAccelerate);
	EnhancedInputComponent->BindAction(PartnerInputConfig->AccelerateAction,	ETriggerEvent::Canceled,  this, &APartnerCharacter::ResetAccelerateInput);
	LogActionInputState(TEXT("SetupPlayerInputComponent.Bound"));

	// VerticalMove
	EnhancedInputComponent->BindAction(PartnerInputConfig->VerticalMoveAction,	ETriggerEvent::Triggered, this, &APartnerCharacter::VerticalMove);
	EnhancedInputComponent->BindAction(PartnerInputConfig->VerticalMoveAction, ETriggerEvent::Completed, this, &APartnerCharacter::StopVerticalMove);
	EnhancedInputComponent->BindAction(PartnerInputConfig->VerticalMoveAction, ETriggerEvent::Canceled, this, &APartnerCharacter::StopVerticalMove);
}

void APartnerCharacter::DoMove(float Right, float Forward)
{
	const FVector2D MoveValue(Right, Forward);
	if (!MoveValue.IsNearlyZero() && CanAcceptInput())
	{
		NotifyStandbyActivity();
	}

	if (!CanAcceptInput())
	{
		if (MovementComponent)
		{
			MovementComponent->SetMoveInput(FVector2D::ZeroVector);
		}
		return;
	}

	if (MovementComponent)
	{
		MovementComponent->SetMoveInput(MoveValue);
	}
}

void APartnerCharacter::ResetMovementInput()
{
	Super::ResetMovementInput();
	if (!MovementComponent) return;

	// 컴포넌트가 추종 serial 해제와 경로/자유비행 정리를 속도 보존 범위 안에서 함께 처리한다.
	MovementComponent->ResetMovementInput();
}

void APartnerCharacter::OnMoveInputUpdated(const FVector2D& MoveValue)
{
	Super::OnMoveInputUpdated(MoveValue);
}

void APartnerCharacter::TryStartAttack()
{
	OUTLIER_LOG(Partner,
		LogTemp,
		Log,
		TEXT("[PartnerWeaponVFX][AttackInput] Character=%s Authority=%d CurrentWeapon=%s"),
		*GetNameSafe(this),
		HasAuthority() ? 1 : 0,
		*GetNameSafe(GetCurrentWeapon()));
	NotifyStandbyActivity();
	if (CombatComponent)
	{
		CombatComponent->TryStartAttack();
	}
}

void APartnerCharacter::TryStopAttack()
{
	if (CombatComponent)
	{
		CombatComponent->TryStopAttack();
	}
}

void APartnerCharacter::HandleAttackInputCanceled()
{
	if (CombatComponent)
	{
		CombatComponent->TryCancelAttack();
	}
}

void APartnerCharacter::HandleLaserAttackStarted()
{
#if WITH_EDITOR
	OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Pressed Partner=%s Laser=%s Combat=%s"),
		*GetNameSafe(this), *GetNameSafe(GetLaserWeapon()), *GetNameSafe(CombatComponent));
#endif
	NotifyStandbyActivity();
	if (CombatComponent)
	{
		CombatComponent->TryStartLaserCharge(true);
	}
}

void APartnerCharacter::HandleLaserAttackReleased()
{
#if WITH_EDITOR
	OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Released Partner=%s Laser=%s"),
		*GetNameSafe(this), *GetNameSafe(GetLaserWeapon()));
#endif
	if (CombatComponent)
	{
		CombatComponent->TryStopLaserCharge();
	}
}

void APartnerCharacter::HandleLaserAttackCanceled()
{
	if (CombatComponent)
	{
		CombatComponent->TryStopLaserCharge(true);
	}
}

void APartnerCharacter::EquipWeapon(AWeaponBase* Weapon)
{
	if (HasAuthority() && GetCurrentWeapon() != Weapon)
	{
		if (CombatComponent)
		{
			CombatComponent->ResetAttackInput();
		}
		if (!Weapon)
		{
			SetLaserWeapon(nullptr);
		}
	}
	Super::EquipWeapon(Weapon);
	RefreshWeaponPresentation();
}

bool APartnerCharacter::EquipSuitWeapons(ARangedWeaponBase* Pistol, ALaserWeapon* Laser)
{
	if (!HasAuthority() || !IsValid(Pistol) || !IsValid(Laser)
		|| Pistol->GetFireMode() != EWeaponFireMode::SemiAuto || Laser->GetFireMode() != EWeaponFireMode::Charge)
	{
		return false;
	}

	AWeaponBase* PreviousPistol = GetCurrentWeapon();
	const bool bRemovePreviousPistol = IsValid(PreviousPistol) && PreviousPistol != Pistol && PreviousPistol->GetOwner() == this;
	Pistol->SetActorHiddenInGame(false);
	EquipWeapon(Pistol);
	Pistol->ShowEquippedPresentation();
	SetLaserWeapon(Laser);
	if (bRemovePreviousPistol)
	{
		PreviousPistol->OnOwnerLost();
	}
	return true;
}

#if WITH_EDITOR
void APartnerCharacter::RemoveEditorSuitWeapon(AWeaponBase* Weapon)
{
	if (!HasAuthority() || GetWorld()->WorldType != EWorldType::PIE || !IsValid(Weapon) || Weapon->GetOwner() != this)
	{
		return;
	}
	if (GetLaserWeapon() == Weapon)
	{
		SetLaserWeapon(nullptr);
	}
	else if (GetCurrentWeapon() == Weapon)
	{
		// 테스터가 지급한 권총만 회수할 때 기존 레이저 슬롯은 보존한다.
		if (CombatComponent)
		{
			CombatComponent->ResetAttackInput();
		}
		Super::EquipWeapon(nullptr);
		Weapon->OnOwnerLost();
		RefreshWeaponPresentation();
	}
}
#endif

ALaserWeapon* APartnerCharacter::GetLaserWeapon() const
{
	return LaserWeapon.Get();
}

FPartnerCrosshairState APartnerCharacter::GetPartnerCrosshairState() const
{
	FPartnerCrosshairState State;
	if (const ARangedWeaponBase* Pistol = Cast<ARangedWeaponBase>(GetCurrentWeapon());
		IsValid(Pistol) && Pistol->IsEquipped() && Pistol->GetWeaponType() == EWeaponType::Pistol)
	{
		State.MaxAmmo = Pistol->GetMagazineSize();
		State.CurrentAmmo = Pistol->GetCurrentAmmo();
		if (CombatComponent)
		{
			State.bPistolReloading = CombatComponent->GetReloadPresentation(Pistol, State.PistolReloadProgress);
		}
	}
	if (const ALaserWeapon* Laser = GetLaserWeapon(); IsValid(Laser) && Laser->IsEquipped())
	{
		State.bHasLaser = true;
		State.ChargeProgress = Laser->GetChargePresentationProgress();
	}
	return State;
}

void APartnerCharacter::SetLaserWeapon(ALaserWeapon* Weapon)
{
	if (LaserWeapon == Weapon)
	{
		return;
	}
	if (CombatComponent)
	{
		CombatComponent->ResetAttackInput();
	}

	ALaserWeapon* PreviousLaser = LaserWeapon.Get();
	LaserWeapon = Weapon;
#if WITH_EDITOR
	OUTLIER_LOG(Partner, LogTemp, Display, TEXT("[PartnerLaser] Slot updated Partner=%s Laser=%s"),
		*GetNameSafe(this), *GetNameSafe(Weapon));
#endif
	if (IsValid(PreviousLaser) && PreviousLaser->GetOwner() == this)
	{
		PreviousLaser->OnOwnerLost();
	}
	if (IsValid(LaserWeapon))
	{
		LaserWeapon->SetActorHiddenInGame(false);
		LaserWeapon->OnEquipped(this);
		LaserWeapon->ShowEquippedPresentation();
	}
	RefreshWeaponPresentation();
	ForceNetUpdate();
}

void APartnerCharacter::OnRep_LaserWeapon()
{
	RefreshWeaponPresentation();
}

void APartnerCharacter::RefreshWeaponPresentation()
{
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	const bool bLocalView = IsLocallyControlled();
	// 레이저가 차징하거나 발사하는 동안에도 Pistol 메시와 1인칭 그림자를 사용한다.
	const auto SetWeaponMeshVisible = [bLocalView](AWeaponBase* Weapon, bool bVisible)
	{
		if (!IsValid(Weapon))
		{
			return;
		}
		Weapon->GetFirstPersonWeaponMesh()->SetHiddenInGame(!bVisible);
		Weapon->GetThirdPersonWeaponMesh()->SetHiddenInGame(!bVisible);
		if (USkeletalMeshComponent* ShadowMesh = Weapon->GetShadowWeaponMesh())
		{
			ShadowMesh->SetCastShadow(bVisible && bLocalView);
			ShadowMesh->SetCastHiddenShadow(bVisible && bLocalView);
		}
	};
	SetWeaponMeshVisible(GetCurrentWeapon(), true);
	SetWeaponMeshVisible(LaserWeapon, false);
}

void APartnerCharacter::HandleAutoReloadRequested()
{
	if (CombatComponent)
	{
		CombatComponent->StartAutoReload();
	}
}

void APartnerCharacter::StartWeaponAttack()
{
	NotifyStandbyActivity();
	if (CombatComponent)
	{
		// 명시적인 Ability/BP 요청은 물리 키의 fresh-press 검사와 분리한다.
		CombatComponent->TryStartAttack(false);
	}
}

void APartnerCharacter::StopWeaponAttack()
{
	if (CombatComponent)
	{
		CombatComponent->TryCancelAttack();
	}
}


void APartnerCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(APartnerCharacter, LaserWeapon);
	DOREPLIFETIME(APartnerCharacter, MovementState);
	DOREPLIFETIME(APartnerCharacter, MoveMode);
	DOREPLIFETIME(APartnerCharacter, BoundaryState);
	DOREPLIFETIME(APartnerCharacter, SuitDisableBoundaryRadius);
	DOREPLIFETIME(APartnerCharacter, SyncLocalOffset);
	DOREPLIFETIME(APartnerCharacter, bShieldActive);
	DOREPLIFETIME(APartnerCharacter, bScanning);
	DOREPLIFETIME(APartnerCharacter, bIsAccelerate);
	DOREPLIFETIME_CONDITION(APartnerCharacter, AccelerateInputEpoch, COND_OwnerOnly);
	DOREPLIFETIME(APartnerCharacter, bHiddenForEnemyPossession);
	DOREPLIFETIME(APartnerCharacter, bIsStandby);
}

void APartnerCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	// The Partner survives gameplay-volume reloads and must also turn lights off when no volume remains.
	APartnerLightVolume::RefreshPartnerLights(this);
	// 이동 입력 없이 해킹/EMP 후보 선택 화면만 열어 둔 경우에도 대기를 막는다.
	const UPartnerHackComponent* RuntimeHack = GetRuntimeHackComponent();
	const UPartnerEMPComponent* RuntimeEMP = GetRuntimeEMPComponent();
	if (IsLocallyControlled()
		&& ((RuntimeHack && RuntimeHack->IsHackInteractionActive())
			|| (RuntimeEMP && RuntimeEMP->IsEMPInteractionActive())))
	{
		NotifyStandbyActivity();
	}
	if (HasAuthority())
	{
		UpdateStandby(DeltaSeconds);
	}
}

bool APartnerCharacter::CanEnterStandby() const
{
	if (!Controller || !CanAcceptInput() || bHiddenForEnemyPossession || IsHidden()
		|| bScanning || bShieldActive || bIsAccelerate || !IsManualMoveMode(MoveMode))
	{
		return false;
	}
	const AWeaponBase* Weapon = GetCurrentWeapon();
	const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(Weapon);
	if ((Weapon && Weapon->IsAttacking()) || (RangedWeapon && RangedWeapon->IsReloading())
		|| (CombatComponent && CombatComponent->IsLaserCharging()))
	{
		return false;
	}
	const UPartnerHackComponent* RuntimeHack = GetRuntimeHackComponent();
	const UPartnerEMPComponent* RuntimeEMP = GetRuntimeEMPComponent();
	return !(RuntimeHack && RuntimeHack->IsHackInteractionActive())
		&& !(RuntimeEMP && RuntimeEMP->IsEMPInteractionActive());
}

void APartnerCharacter::UpdateStandby(float DeltaSeconds)
{
	if (FaceSpriteAnimationComponent)
	{
		FaceSpriteAnimationComponent->SetDeathEmotionActive(!CanResumeMovementAfterSuitTransition());
	}
	const FRotator Aim = GetBaseAimRotation();
	const bool bLooking = bStandbyAimInitialized && !Aim.Equals(StandbyLastAimRotation, 0.1f);
	StandbyLastAimRotation = Aim;
	bStandbyAimInitialized = true;
	const UCharacterMovementComponent* MoveComp = GetCharacterMovement();
	if (!CanEnterStandby() || bLooking
		|| GetVelocity().SizeSquared() > FMath::Square(FMath::Max(StandbySpeedThreshold, 0.0f))
		|| (MoveComp && !MoveComp->GetCurrentAcceleration().IsNearlyZero())
		|| !GetPendingMovementInputVector().IsNearlyZero())
	{
		StandbyInactiveSeconds = 0.0f;
		SetStandby(false);
		return;
	}
	StandbyInactiveSeconds += FMath::Max(DeltaSeconds, 0.0f);
	// 활동 알림의 0.25초 간격보다 짧은 설정으로 대기가 반복 진입하지 않도록 한다.
	SetStandby(StandbyInactiveSeconds >= FMath::Max(StandbyDelay, 0.5f));
}

void APartnerCharacter::SetStandby(bool bNewStandby)
{
	if (!HasAuthority() || bIsStandby == bNewStandby)
	{
		return;
	}
	bIsStandby = bNewStandby;
	ForceNetUpdate();
}

void APartnerCharacter::NotifyStandbyActivity()
{
	if (HasAuthority())
	{
		StandbyInactiveSeconds = 0.0f;
		SetStandby(false);
	}
	else if (IsLocallyControlled() && GetWorld())
	{
		// 벽에 막힌 이동이나 시점 입력도 매 프레임 발생하므로 서버 알림은 초당 4회로 제한한다.
		const double Now = GetWorld()->GetTimeSeconds();
		if (Now >= NextStandbyActivityReportTime)
		{
			NextStandbyActivityReportTime = Now + 0.25;
			ServerNotifyStandbyActivity();
		}
	}
}

void APartnerCharacter::ServerNotifyStandbyActivity_Implementation()
{
	NotifyStandbyActivity();
}

void APartnerCharacter::NotifySkillExecuted()
{
	if (!HasAuthority())
	{
		return;
	}
	NotifyStandbyActivity();
	if (FaceSpriteAnimationComponent)
	{
		FaceSpriteAnimationComponent->SetDeathEmotionActive(!CanResumeMovementAfterSuitTransition());
		FaceSpriteAnimationComponent->SetTemporaryEmotion(EPartnerEmotion::Angry);
	}
}

FGameplayTagContainer APartnerCharacter::GetOwnedGameplayTagsForQuery() const
{
	FGameplayTagContainer GameplayTags = Super::GetOwnedGameplayTagsForQuery();
	if (OutlierAbilitySystemComponent)
	{
		FGameplayTagContainer AbilitySystemTags;
		OutlierAbilitySystemComponent->GetOwnedGameplayTags(AbilitySystemTags);
		GameplayTags.AppendTags(AbilitySystemTags);
	}
	if (bHiddenForEnemyPossession)
	{
		GameplayTags.AddTag(OutlierGameplayTags::State::Stealthed());
	}
	return GameplayTags;
}

void APartnerCharacter::AreaOfEffect()
{
	TryEMP();
}

void APartnerCharacter::CameraAssist()
{
	if (!CanAcceptInput())
	{
		return;
	}

	if (MovementComponent)
	{
		MovementComponent->ApplyCameraAssist();
	}
}

void APartnerCharacter::StopCameraAssist()
{
	if (MovementComponent)
	{
		MovementComponent->ReleaseCameraAssistInput();
	}
}

void APartnerCharacter::TryHacking()
{
	if (!CanAcceptInput())
	{
		return;
	}
	NotifyStandbyActivity();

	if (UPartnerHackComponent* RuntimeHackComponent = GetRuntimeHackComponent())
	{
		if (RuntimeHackComponent->TryBeginHackHold())
		{
			return;
		}
		if (RuntimeHackComponent->IsHackInteractionActive())
		{
			if (RuntimeHackComponent->IsHackCandidateSearchActive()) RuntimeHackComponent->TryHack();
			return;
		}
	}

	if (!OutlierAbilitySystemComponent)
	{
		return;
	}

	TryActivatePartnerSkill(OutlierGameplayTags::Ability::Partner::Hacking());
}

void APartnerCharacter::EndHacking()
{
	if (UPartnerHackComponent* RuntimeHackComponent = GetRuntimeHackComponent())
	{
		RuntimeHackComponent->EndHackHold();
	}
}

void APartnerCharacter::TryEMP()
{
	if (!CanAcceptInput() || !OutlierAbilitySystemComponent)
	{
		return;
	}
	NotifyStandbyActivity();

	if (UPartnerEMPComponent* RuntimeEMPComponent = GetRuntimeEMPComponent();
		RuntimeEMPComponent && RuntimeEMPComponent->IsEMPInteractionActive())
	{
		RuntimeEMPComponent->TryEMP();
		return;
	}

	TryActivatePartnerSkill(OutlierGameplayTags::Ability::Partner::EMP());
}

void APartnerCharacter::Hacking(AActor* TargetActor)
{
	if (!TargetActor)
	{
		return;
	}

	OUTLIER_LOG(Partner, LogTemp, Log, TEXT("Hack Target : %s"), *GetNameSafe(TargetActor));

	// 해킹 로직
}

void APartnerCharacter::Scan()
{
	if (!CanAcceptInput())
	{
		return;
	}
	NotifyStandbyActivity();
	OUTLIER_LOG(Partner, LogTemp, Log, TEXT("Scan Valid"));

	TryActivatePartnerSkill(OutlierGameplayTags::Ability::Partner::Scan());
}

void APartnerCharacter::Shield()
{
	if (!CanAcceptInput())
	{
		return;
	}
	NotifyStandbyActivity();

	OUTLIER_LOG(Partner, LogTemp, Log, TEXT("Shield Valid"));

	TryActivatePartnerSkill(OutlierGameplayTags::Ability::Partner::Shield());
}

void APartnerCharacter::TryActivatePartnerSkill(const FGameplayTag& AbilityTag)
{
	if (!OutlierAbilitySystemComponent)
	{
		return;
	}
	// 원격 클라이언트는 GAS가 로컬 CanActivate 실패 시 서버로 보내지 않으므로 입력한 쪽에서 바로 재생한다.
	if (!OutlierAbilitySystemComponent->TryActivatePartnerAbility(AbilityTag))
	{
		OutlierAudioFeedback::Local(this, TEXT("Audio.Context.Player.02.Skill.Unavailable"), TEXT("Audio.Type.Player"));
	}
}

void APartnerCharacter::NotifyBoundaryUI(bool bDisabled)
{
	if (!IsLocallyControlled())
	{
		return;
	}

	APlayerController* PC = Cast<APlayerController>(GetController());
	if (!PC)
	{
		return;
	}

	ULocalPlayer* LP = PC->GetLocalPlayer();
	if (!LP)
	{
		return;
	}

	if (ULocalPlayerUISubSystem* SubSystem = LP->GetSubsystem<ULocalPlayerUISubSystem>())
	{
		if (bDisabled)
		{
			SubSystem->OnAbilityDisabledByDistance(); //스킬 사거리 존재한다면 따로 분리.
		}
		else
		{
			SubSystem->OnAbilityEnabledByDistance();
		}
		SubSystem->OnPartnerConnectionChanged(bDisabled);
	}
}

void APartnerCharacter::ApplyDamagedEvent(float InRatio) const
{
	if (IsLocallyControlled())
	{
		UMaterialPostProcessSubsystem* PPS = GetWorld()->GetSubsystem<UMaterialPostProcessSubsystem>();
		if (PPS)
		{
			PPS->SetPostProcessEnabled(EOutlierPostProcessMaterialType::Damaged, true);
			PPS->UpdateDamagedPostProcess(InRatio, FVector4(0.0f,0.0f,1.0f,0.0f));
		}
	}
}

void APartnerCharacter::NullifyDamagedEvenet() const
{
	if (!IsLocallyControlled())
	{
		return;
	}

	UMaterialPostProcessSubsystem* MaterialSub = GetWorld()->GetSubsystem<UMaterialPostProcessSubsystem>();
	if (MaterialSub)
	{
		MaterialSub->SetPostProcessEnabled(EOutlierPostProcessMaterialType::Damaged, false);
		MaterialSub->UpdateDamagedPostProcess(1);
	}
}

void APartnerCharacter::SyncMove()
{
	if (!CanAcceptInput())
	{
		return;
	}

	if (MovementComponent)
	{
		MovementComponent->SetSyncMove(true);
	}
}

void APartnerCharacter::StopSyncMove()
{
	if (MovementComponent)
	{
		MovementComponent->SetSyncMove(false);
	}
}

void APartnerCharacter::ToggleAccelerate()
{
	const bool bCanTrack = CanTrackActionInputIntent();
	const uint8 BlockMask = (!bCanTrack ? 1 : 0) | (bAccelerateNeedsFreshPress ? 2 : 0) | (bAccelerateInputHeld ? 4 : 0);
	if (BlockMask != 0)
	{
		if (LastDebugBoostBlockMask != BlockMask)
		{
			OUTLIER_LOG(Partner, LogPartnerInputDebug, Display, TEXT("Event=Boost.Blocked Partner=%s CanTrack=%d FreshRequired=%d Held=%d"),
				*GetNameSafe(this), bCanTrack, bAccelerateNeedsFreshPress, bAccelerateInputHeld);
			LogActionInputState(TEXT("Boost.Blocked.State"));
		}
		LastDebugBoostBlockMask = BlockMask;
		return;
	}
	LastDebugBoostBlockMask = 0;
	LogActionInputState(TEXT("Boost.Accepted"));

	bAccelerateInputHeld = true;
	const bool bNewAccelerate = AccelerateInputMode == EOutlierSprintInputMode::Hold || !bAccelerateRequested;
	ApplyAccelerateInput(bNewAccelerate);
}

void APartnerCharacter::ReleaseAccelerate()
{
	bAccelerateInputHeld = false;
	if (AccelerateInputMode != EOutlierSprintInputMode::Hold) return;
	ApplyAccelerateInput(false);
}

void APartnerCharacter::ResetAccelerateInput()
{
	LogActionInputState(TEXT("ResetAccelerateInput.Before"));
	// Flush/매핑 재구성에서 만들어지는 Started는 새 물리 입력이 아니다.
	// Controller의 실제 IE_Pressed만 아래 차단을 해제하므로 기존 홀드가 전환을 넘지 않는다.
	bAccelerateNeedsFreshPress = true;
	bAccelerateInputHeld = false;
	bAccelerateRequested = false;
	if (HasAuthority())
	{
		if (++AccelerateInputEpoch == 0) ++AccelerateInputEpoch;
		ProcessedAccelerateInputRequest = 0;
		ApplyAccelerateState(false);
		ForceNetUpdate();
	}
	else if (IsLocallyControlled())
	{
		// ON이 서버에 아직 도착하지 않았어도 더 최신 OFF를 보낸다.
		ApplyAccelerateInput(false);
	}
	else
	{
		ApplyAccelerateState(false);
	}
	if (CombatComponent)
	{
		CombatComponent->ResetAttackInput();
	}
}

void APartnerCharacter::ApplyAccelerateInput(bool bAccelerate)
{
	bAccelerateRequested = bAccelerate;
	if (++NextAccelerateInputRequest == 0) ++NextAccelerateInputRequest;
	if (HasAuthority())
	{
		ServerSetAccelerate_Implementation(bAccelerate, NextAccelerateInputRequest, AccelerateInputEpoch);
	}
	else
	{
		ApplyAccelerateState(bAccelerate && CanAcceptInput());
		ServerSetAccelerate(bAccelerate, NextAccelerateInputRequest, AccelerateInputEpoch);
	}
}

void APartnerCharacter::OnRep_AccelerateInputEpoch()
{
	LogActionInputState(TEXT("OnRep_AccelerateInputEpoch"));
	// 조종/슈트/포커스 경계만 세대를 바꾼다. 재부팅은 세대를 유지해 최신 의도를 보존한다.
	bAccelerateNeedsFreshPress = true;
	bAccelerateInputHeld = false;
	bAccelerateRequested = false;
	ApplyAccelerateState(false);
	if (CombatComponent)
	{
		CombatComponent->ResetAttackInput();
	}
}

void APartnerCharacter::NotifyActionKeyPressed(FKey Key)
{
	OUTLIER_LOG(Partner, LogPartnerInputDebug, Display,
		TEXT("Event=PhysicalPress Partner=%s Key=%s BoostMatch=%d AttackMatch=%d BoostKeys=%d AttackKeys=%d"),
		*GetNameSafe(this), *Key.ToString(), AccelerateInputKeys.Contains(Key), AttackInputKeys.Contains(Key),
		AccelerateInputKeys.Num(), AttackInputKeys.Num());
	if (AccelerateInputKeys.Contains(Key))
	{
		bAccelerateNeedsFreshPress = false;
	}
	if (CombatComponent)
	{
		if (AttackInputKeys.Contains(Key))
		{
			CombatComponent->AllowAttackInput();
		}
		if (LaserAttackInputKeys.Contains(Key))
		{
			CombatComponent->AllowLaserInput();
		}
	}
}

void APartnerCharacter::BindLocalInputSettings()
{
	LogActionInputState(TEXT("BindSettings.Before"));
	UnbindLocalInputSettings();
	const APlayerController* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	if (!LocalPlayer)
	{
		LogActionInputState(TEXT("BindSettings.NoLocalPlayer"));
		return;
	}
	LocalInputSettings = LocalPlayer->GetSubsystem<ULocalPlayerSettingsSubsystem>();
	AccelerateInputSubsystem = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	if (ULocalPlayerSettingsSubsystem* Settings = LocalInputSettings.Get())
	{
		Settings->RefreshInputSettingsContext();
		AccelerateInputMode = Settings->GetSprintInputMode(EOutlierPlayerRole::Partner);
		Settings->OnSprintInputModeChanged.AddUniqueDynamic(this, &ThisClass::HandleAccelerateModeChanged);
		Settings->OnPartnerFlightModeChanged.AddUObject(this, &ThisClass::HandleFlightModePreferenceChanged);
		HandleFlightModePreferenceChanged(Settings->GetPartnerFlightMode());
		Settings->OnInputSettingsContextChanged.AddUObject(this, &ThisClass::HandleAccelerateContextChanged);
	}
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = AccelerateInputSubsystem.Get())
	{
		Subsystem->ControlMappingsRebuiltDelegate.AddUniqueDynamic(this, &ThisClass::HandleAccelerateMappingsRebuilt);
		Subsystem->OnPostUserSettingsInitialized.AddUniqueDynamic(this, &ThisClass::HandleLocalInputSettingsInitialized);
	}
	HandleAccelerateMappingsRebuilt();
	ResetAccelerateInput();
	LogActionInputState(TEXT("BindSettings.After"));
}

void APartnerCharacter::UnbindLocalInputSettings()
{
	LogActionInputState(TEXT("UnbindSettings.Before"));
	if (ULocalPlayerSettingsSubsystem* Settings = LocalInputSettings.Get())
	{
		Settings->OnSprintInputModeChanged.RemoveAll(this);
		Settings->OnPartnerFlightModeChanged.RemoveAll(this);
		Settings->OnInputSettingsContextChanged.RemoveAll(this);
	}
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = AccelerateInputSubsystem.Get())
	{
		Subsystem->ControlMappingsRebuiltDelegate.RemoveAll(this);
		Subsystem->OnPostUserSettingsInitialized.RemoveAll(this);
	}
	LocalInputSettings.Reset();
	AccelerateInputSubsystem.Reset();
	AccelerateInputKeys.Reset();
	AttackInputKeys.Reset();
	LaserAttackInputKeys.Reset();
	LogActionInputState(TEXT("UnbindSettings.After"));
}

void APartnerCharacter::HandleAccelerateModeChanged(EOutlierPlayerRole SettingsRole, EOutlierSprintInputMode Mode)
{
	if (!IsLocallyControlled() || SettingsRole != EOutlierPlayerRole::Partner || AccelerateInputMode == Mode) return;
	AccelerateInputMode = Mode;
	ResetAccelerateInput();
}

void APartnerCharacter::HandleAccelerateContextChanged(EOutlierPlayerRole SettingsRole)
{
	if (!IsLocallyControlled()) return;
	ResetAccelerateInput();
	if (const ULocalPlayerSettingsSubsystem* Settings = LocalInputSettings.Get())
	{
		AccelerateInputMode = Settings->GetSprintInputMode(EOutlierPlayerRole::Partner);
		HandleFlightModePreferenceChanged(Settings->GetPartnerFlightMode());
	}
}

void APartnerCharacter::HandleAccelerateMappingsRebuilt()
{
	const UPartnerInputConfig* Config = Cast<UPartnerInputConfig>(InputConfig);
	const UEnhancedInputLocalPlayerSubsystem* Subsystem = AccelerateInputSubsystem.Get();
	if (!Config || !Subsystem)
	{
		LogActionInputState(TEXT("MappingsRebuilt.MissingConfigOrSubsystem"));
		return;
	}
	AccelerateInputKeys = Subsystem->QueryKeysMappedToAction(Config->AccelerateAction);
	AttackInputKeys = Subsystem->QueryKeysMappedToAction(Config->AttackAction);
	LaserAttackInputKeys = Config->LaserAttackAction
		? Subsystem->QueryKeysMappedToAction(Config->LaserAttackAction)
		: TArray<FKey>();
	LogActionInputState(TEXT("MappingsRebuilt.Queried"));
	for (const FKey& Key : AccelerateInputKeys)
	{
		OUTLIER_LOG(Partner, LogPartnerInputDebug, Display, TEXT("Event=MappedKey Partner=%s Action=Boost Key=%s"), *GetNameSafe(this), *Key.ToString());
	}
	for (const FKey& Key : AttackInputKeys)
	{
		OUTLIER_LOG(Partner, LogPartnerInputDebug, Display, TEXT("Event=MappedKey Partner=%s Action=Attack Key=%s"), *GetNameSafe(this), *Key.ToString());
	}
	for (const FKey& Key : LaserAttackInputKeys)
	{
		OUTLIER_LOG(Partner, LogPartnerInputDebug, Display, TEXT("Event=MappedKey Partner=%s Action=LaserAttack Key=%s"), *GetNameSafe(this), *Key.ToString());
	}
	// UI는 Toggle의 Release만으로 꺼지지 않는다. 매핑 전환에서 의도까지 명시적으로 폐기한다.
	if (AccelerateInputKeys.IsEmpty() || Subsystem->GetInputMode().HasTag(FirstPersonInputModeTags::UI()))
	{
		ResetAccelerateInput();
	}
	else if (CombatComponent)
	{
		if (AttackInputKeys.IsEmpty())
		{
			CombatComponent->TryCancelAttack();
		}
		if (LaserAttackInputKeys.IsEmpty())
		{
			CombatComponent->CancelLaserInput();
		}
	}
}

void APartnerCharacter::HandleLocalInputSettingsInitialized(const UEnhancedInputUserSettings* Settings)
{
	// 전달된 저장 설정을 직접 읽어 Subsystem 구독자의 실행 순서에 의존하지 않는다.
	if (const UOutlierInputUserSettings* InputSettings = Cast<UOutlierInputUserSettings>(Settings))
	{
		HandleAccelerateModeChanged(EOutlierPlayerRole::Partner,
			InputSettings->GetSprintInputMode(EOutlierPlayerRole::Partner));
		HandleFlightModePreferenceChanged(InputSettings->GetPartnerFlightMode());
	}
}

void APartnerCharacter::VerticalMove(const FInputActionValue& Value)
{
	if (!CanAcceptInput())
	{
		if (MovementComponent)
		{
			MovementComponent->SetVerticalInput(0.0f);
		}
		return;
	}

	const float Axis = Value.Get<float>();
	if (!FMath::IsNearlyZero(Axis))
	{
		NotifyStandbyActivity();
	}

	if (MovementComponent)
	{
		MovementComponent->SetVerticalInput(Axis);
	}
}

void APartnerCharacter::StopVerticalMove()
{
	if (MovementComponent)
	{
		MovementComponent->SetVerticalInput(0.0f);
	}
}

void APartnerCharacter::SetBoundaryOutside(bool bOutside)
{
	const EPartnerBoundaryState NewState = bOutside
		? EPartnerBoundaryState::Outside
		: EPartnerBoundaryState::Inside;

	if (BoundaryState == NewState)
	{
		return;
	}

	BoundaryState = NewState;

	if (AOutlierPlayerState* PS = GetPlayerState<AOutlierPlayerState>())
	{
		PS->SetSuitDisabledByPartnerBoundary(bOutside);
	}
}

EPartnerBoundaryState APartnerCharacter::GetBoundaryOutside()
{
	return BoundaryState;
}

void APartnerCharacter::SetEnemyPossessionProtection(bool bEnabled)
{
	if (!HasAuthority())
	{
		return;
	}

	if (PartnerVitalityComponent)
	{
		PartnerVitalityComponent->SetEnemyPossessionProtection(bEnabled);
	}

	if (bHiddenForEnemyPossession == bEnabled)
	{
		return;
	}

	bHiddenForEnemyPossession = bEnabled;
	ForceNetUpdate();

	if (UEnemyRoomSubsystem* EnemyRoomSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UEnemyRoomSubsystem>()
		: nullptr)
	{
		EnemyRoomSubsystem->RefreshDetectionTarget(this);
	}
}

void APartnerCharacter::StopActionsForReboot(bool bPreserveActionInput)
{
	// 재부팅은 실행만 중단한다. 슈트 전환 등 소유/입력 경계는 의도까지 폐기한다.
	if (!bPreserveActionInput)
	{
		ResetAccelerateInput();
	}
	if (!HasAuthority())
	{
		return;
	}
	NotifyStandbyActivity();
	if (CachedShooterCharacter)
	{
		CachedShooterCharacter->CancelActiveQuantumLeap(true);
		CachedShooterCharacter->EndActiveBulletReflection(true);
		CachedShooterCharacter->EndActiveWeaponOvercharge(true);
	}
	if (CombatComponent)
	{
		if (bPreserveActionInput) CombatComponent->SuspendForReboot();
		else CombatComponent->CancelForReboot();
	}
	// 재부팅 중 슈트 전환으로 의도를 폐기해도, 실제 완료 시 탄창 복구는 남겨 둔다.
	if (bPreserveActionInput) bRebootActionRecoveryPending = true;
	if (UPartnerHackComponent* RuntimeHackComponent = GetRuntimeHackComponent())
	{
		RuntimeHackComponent->CancelForReboot();
	}
	if (UPartnerEMPComponent* RuntimeEMPComponent = GetRuntimeEMPComponent())
	{
		RuntimeEMPComponent->CancelForReboot();
	}
	if (SupportComponent)
	{
		SupportComponent->CancelForReboot();
	}

	ApplyAccelerateState(false);
	if (MovementComponent)
	{
		MovementComponent->ClearFlightInput();
		MovementComponent->StopAutoFollow();
		ApplyMoveMode(EPartnerMoveMode::Normal);
	}
}

void APartnerCharacter::StopActionsForPairDeath()
{
	if (!HasAuthority())
	{
		return;
	}

	// 재부팅과 달리 리스폰 시 새 Pawn으로 교체되므로 부스트 의도를 보존하지 않는다.
	// Epoch 증가가 클라이언트에도 복제되어 로컬 부스트 입력 상태까지 리셋된다.
	StopActionsForReboot(false);
	if (UCharacterMovementComponent* PartnerCharacterMovement = GetCharacterMovement())
	{
		PartnerCharacterMovement->StopMovementImmediately();
	}
}

void APartnerCharacter::RefreshEnemyDetectionForVitality()
{
	if (!HasAuthority())
	{
		return;
	}

	if (UEnemyRoomSubsystem* EnemyRoomSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UEnemyRoomSubsystem>()
		: nullptr)
	{
		EnemyRoomSubsystem->RefreshDetectionTarget(this);
	}
}

bool APartnerCharacter::CanAcceptInput() const
{
	return !IsSuitTransitionBlocked() && CanResumeMovementAfterSuitTransition();
}

bool APartnerCharacter::CanTrackActionInputIntent() const
{
	// Rebooting만 허용한다. 다른 차단 경계를 넘어 과거 입력을 예약하지 않는다.
	const APartnerPlayerController* PartnerController = Cast<APartnerPlayerController>(GetController());
	if (PartnerController && PartnerController->IsLocalController()
		&& PartnerController->IsFirstPersonInputMode(FirstPersonInputModeTags::UI()))
	{
		return false;
	}
	return !IsSuitTransitionBlocked()
		&& !IsPairShooterDead()
		&& (!OutlierAbilitySystemComponent
			|| !OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead()));
}

bool APartnerCharacter::IsPairShooterDead() const
{
	return IsValid(CachedShooterCharacter) && CachedShooterCharacter->IsDead();
}

void APartnerCharacter::FinishActionsAfterReboot()
{
	if (!HasAuthority() || !bRebootActionRecoveryPending
		|| (OutlierAbilitySystemComponent
			&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting())))
	{
		return;
	}

	// 효과의 정확한 제거 경로에서 한 번만 호출된다. 탄창 복구 뒤에 실행을 재평가한다.
	bRebootActionRecoveryPending = false;
	if (CombatComponent)
	{
		CombatComponent->CompleteReboot();
	}
	RestoreManualMoveMode();
	ApplyAccelerateState(bAccelerateRequested && CanAcceptInput() && CanTrackActionInputIntent());
	ForceNetUpdate();
}

bool APartnerCharacter::CanResumeMovementAfterSuitTransition() const
{
	// CanAcceptInput의 기반이라 이동/부스트/능력/공격 입력이 모두 이 조건을 따른다.
	if (IsPairShooterDead())
	{
		return false;
	}
	return !OutlierAbilitySystemComponent
		|| (!OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting())
			&& !OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead()));
}

void APartnerCharacter::OnSuitTransitionBlockChanged()
{
	if (IsSuitTransitionBlocked() || IsActorBeingDestroyed())
	{
		return;
	}
	RestoreManualMoveMode();
	if (!HasAuthority())
	{
		return;
	}

	// 전환 시작에서 취소한 빈 탄창의 Reload 타이머는 입력을 받을 수 있게 된 뒤 다시 예약한다.
	if (const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(GetCurrentWeapon());
		RangedWeapon && RangedWeapon->GetCurrentAmmo() == 0)
	{
		HandleAutoReloadRequested();
	}
}

void APartnerCharacter::PrepareForSuitTransition()
{
	Super::PrepareForSuitTransition();
	// 기존 취소 함수는 능력/공격/Reload 타이머와 비행 입력만 정리하며 Reboot 상태를 부여하지 않는다.
	if (HasAuthority())
	{
		StopActionsForReboot(false);
	}
	else
	{
		ResetAccelerateInput();
	}
	if (MovementComponent)
	{
		MovementComponent->StopAutoFollow();
		MovementComponent->ClearFlightInput();
	}
}

UPartnerEMPComponent* APartnerCharacter::GetRuntimeEMPComponent() const
{
	UPartnerEMPComponent* RuntimeEMPComponent = FindComponentByClass<UPartnerEMPComponent>();
	if (RuntimeEMPComponent && RuntimeEMPComponent->GetOwner() == this)
	{
		return RuntimeEMPComponent;
	}

	if (EMPComponent && EMPComponent->GetOwner() == this)
	{
		return EMPComponent;
	}

	return nullptr;
}

UPartnerHackComponent* APartnerCharacter::GetRuntimeHackComponent() const
{
	UPartnerHackComponent* RuntimeHackComponent = FindComponentByClass<UPartnerHackComponent>();
	if (RuntimeHackComponent && RuntimeHackComponent->GetOwner() == this)
	{
		return RuntimeHackComponent;
	}

	if (HackComponent && HackComponent->GetOwner() == this)
	{
		return HackComponent;
	}

	return nullptr;
}

bool APartnerCharacter::IsManualMoveMode(EPartnerMoveMode Mode)
{
	return Mode == EPartnerMoveMode::Normal || Mode == EPartnerMoveMode::FreeMove;
}

void APartnerCharacter::HandleFlightModePreferenceChanged(EOutlierPartnerFlightMode Mode)
{
	if (!IsLocallyControlled())
	{
		return;
	}

	const EPartnerMoveMode PreferredMode = Mode == EOutlierPartnerFlightMode::FreeMove
		? EPartnerMoveMode::FreeMove : EPartnerMoveMode::Normal;
	const bool bSendPreference = !bHasLocalFlightPreference || PreferredManualMoveMode != PreferredMode;
	bHasLocalFlightPreference = true;
	PreferredManualMoveMode = PreferredMode;
	RestoreManualMoveMode();

	if (bSendPreference && !HasAuthority())
	{
		ServerSetManualMoveMode(PreferredMode);
	}
}

void APartnerCharacter::RestoreManualMoveMode()
{
	// 추종 중이나 입력이 차단된 동안에는 설정만 보관하고 수동 복귀 시 적용한다.
	if ((HasAuthority() || IsLocallyControlled()) && CanAcceptInput() && IsManualMoveMode(MoveMode))
	{
		ApplyMoveMode(PreferredManualMoveMode);
	}
}

void APartnerCharacter::ApplyMoveMode(EPartnerMoveMode NewMode)
{
	if (MoveMode == NewMode)
	{
		return;
	}

	MoveMode = NewMode;

	if (MovementComponent)
	{
		MovementComponent->OnMoveModeChanged(NewMode);
	}
}

void APartnerCharacter::ApplyAccelerateState(bool bNewAccelerate)
{
	const bool bStateChanged = bIsAccelerate != bNewAccelerate;
	bIsAccelerate = bNewAccelerate;

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		const float CurrentSpeed = bIsAccelerate ? BoostSpeed : MoveSpeed;
		MoveComp->MaxFlySpeed = CurrentSpeed;
	}

	if (MovementComponent)
	{
		if (bStateChanged && HasAuthority())
		{
			MovementComponent->HandleBoostStateChanged(bIsAccelerate);
		}
		MovementComponent->ApplyPartnerFlightSettings();
		MovementComponent->ResetMovementFeel();
	}

	if (bIsAccelerate)
	{
		StartBoostNoiseTimer();
	}
	else
	{
		StopBoostNoiseTimer();
	}
	RefreshMovementLoopAudio();
}

void APartnerCharacter::RefreshMovementLoopAudio()
{
	// 루프는 각 머신이 로컬로 재생한다. bIsAccelerate는 복제되며 OnRep에서도 이 경로를 탄다.
	// 이동 루프는 속도와 무관하게 항상 재생하고, 부스트 중에는 부스트 루프로 교체한다.
	// Down(Reboot) 중에는 둘 다 끈다.
	const bool bDown = OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting());
	OutlierAudioFeedback::Loop(this, TEXT("Audio.Context.Player.02.Movement.Move.Loop"), !bDown && !bIsAccelerate, TEXT("Audio.Type.Player"));
	OutlierAudioFeedback::Loop(this, TEXT("Audio.Context.Player.02.Movement.Boost.Loop"), !bDown && bIsAccelerate, TEXT("Audio.Type.Player"));
}

void APartnerCharacter::StartBoostNoiseTimer()
{
	if (!HasAuthority() || !GetWorld() || GetWorldTimerManager().IsTimerActive(BoostNoiseTimerHandle))
	{
		return;
	}

	GetWorldTimerManager().SetTimer(
		BoostNoiseTimerHandle,
		this,
		&APartnerCharacter::ReportBoostNoise,
		FMath::Max(BoostNoiseInterval, 0.05f),
		true,
		0.0f);
}

void APartnerCharacter::StopBoostNoiseTimer()
{
	if (!HasAuthority() || !GetWorld())
	{
		return;
	}

	GetWorldTimerManager().ClearTimer(BoostNoiseTimerHandle);
}

void APartnerCharacter::ReportBoostNoise()
{
	if (!HasAuthority() || !bIsAccelerate)
	{
		StopBoostNoiseTimer();
		return;
	}

	if (!IsPlayerControlled() || GetVelocity().SizeSquared() < FMath::Square(BoostNoiseMinimumSpeed))
	{
		return;
	}

	const FGameplayTag CurrentRoomTag = GetCurrentRoomTag();
	if (CurrentRoomTag.IsValid())
	{
		if (const UEnemyRoomSubsystem* RoomSubsystem = GetWorld()->GetSubsystem<UEnemyRoomSubsystem>())
		{
			if (RoomSubsystem->IsRoomInCombat(CurrentRoomTag))
			{
				return;
			}
		}
	}

	UAISense_Hearing::ReportNoiseEvent(
		GetWorld(),
		GetActorLocation(),
		BoostNoiseLoudness,
		this,
		BoostNoiseMaxRange,
		BoostNoiseTag);
}

void APartnerCharacter::AttachBoostVFXToMeshes()
{
	if (!BoostVFX || GetNetMode() == NM_DedicatedServer || !BoostVFXComponents.IsEmpty())
	{
		return;
	}

	AttachBoostVFXToMesh(GetMesh());
}

void APartnerCharacter::AttachBoostVFXToMesh(USkeletalMeshComponent* MeshComponent)
{
	if (!MeshComponent || BoostVFXSocketPrefix.IsNone())
	{
		return;
	}

	TArray<FName> BoostSocketNames;
	CollectSocketNamesByPrefix(MeshComponent, BoostVFXSocketPrefix, BoostSocketNames);

	for (const FName SocketName : BoostSocketNames)
	{
		UNiagaraComponent* NiagaraComponent = UNiagaraFunctionLibrary::SpawnSystemAttached(
			BoostVFX,
			MeshComponent,
			SocketName,
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			EAttachLocation::SnapToTarget,
			false,
			true);

		if (NiagaraComponent)
		{
			BoostVFXComponents.Add(NiagaraComponent);
		}
	}
}

void APartnerCharacter::CleanupBoostVFXComponents()
{
	for (TObjectPtr<UNiagaraComponent>& NiagaraComponent : BoostVFXComponents)
	{
		if (NiagaraComponent)
		{
			NiagaraComponent->DestroyComponent();
		}
	}

	BoostVFXComponents.Reset();
}

void APartnerCharacter::ServerSetAccelerate_Implementation(bool bNewAccelerate, uint32 Request, uint32 Epoch)
{
	OUTLIER_LOG(Partner, LogPartnerInputDebug, Display,
		TEXT("Event=Boost.ServerRequest Partner=%s Boost=%d Request=%u Epoch=%u CurrentEpoch=%u ProcessedRequest=%u CanTrack=%d CanAccept=%d"),
		*GetNameSafe(this), bNewAccelerate, Request, Epoch, AccelerateInputEpoch,
		ProcessedAccelerateInputRequest, CanTrackActionInputIntent(), CanAcceptInput());
	if (Epoch != AccelerateInputEpoch || Request == 0
		|| static_cast<int32>(Request - ProcessedAccelerateInputRequest) <= 0) return;
	ProcessedAccelerateInputRequest = Request;
	// 재부팅 중에는 최신 의도만 기록하고, 실제 가속은 완료 후 재평가한다.
	// 사망/슈트 전환은 ON을 보관하지 않으며 OFF는 항상 정리한다.
	if (bNewAccelerate && !CanTrackActionInputIntent())
	{
		return;
	}

	bAccelerateRequested = bNewAccelerate;
	ApplyAccelerateState(bNewAccelerate && CanAcceptInput());
	ForceNetUpdate();
}

void APartnerCharacter::ServerSetManualMoveMode_Implementation(EPartnerMoveMode NewMode)
{
	// 추종 시작은 식별자를 검증하는 별도 경로를 사용한다. 여기서는 수동 비행 선택만 받는다.
	if (!GetController() || !IsManualMoveMode(NewMode))
	{
		return;
	}

	PreferredManualMoveMode = NewMode;
	RestoreManualMoveMode();
	ForceNetUpdate();
}

void APartnerCharacter::EnsurePartnerDataInitialized()
{
	if (bPartnerDataInitialized)
	{
		return;
	}

	InitializeFromDataTables();
	if (HasAuthority()
		&& (!OutlierAbilitySystemComponent
			|| OutlierAbilitySystemComponent->GetGrantedPartnerAbilityCount() != 4))
	{
		return;
	}
	if (HasAuthority()
		&& (!PartnerVitalityComponent
			|| !PartnerVitalityComponent->InitializeFromDataTables(VitalityDataRow, PartnerSurvivalDataRow)))
	{
		return;
	}
	bPartnerDataInitialized = true;
}

void  APartnerCharacter::InitializeFromDataTables()
{
	if (const FDroneMoveDataRow* MoveDataRow = DroneMoveDataRow.GetRow<FDroneMoveDataRow>(TEXT("InitializeMoveData")))
	{
		MoveSpeed				= MoveDataRow->MoveSpeed;
		BoostSpeed				= MoveDataRow->BoostSpeed;
		VerticalSpeed		    = MoveDataRow->VerticalSpeed;
		Acceleration			= MoveDataRow->Acceleration;
		Deceleration			= MoveDataRow->Deceleration;
		SyncMoveDistance		= MoveDataRow->SyncMoveDistance;
		SyncMoveInterpSpeed		= MoveDataRow->SyncMoveInterpSpeed;
		CameraAssistStrength    = MoveDataRow->CameraAssistStrength;
		CameraAssistInterpSpeed = MoveDataRow->CameraAssistInterpSpeed;

		if (UCharacterMovementComponent* CharacterMovementComp = GetCharacterMovement())
		{
			CharacterMovementComp->MaxFlySpeed = MoveSpeed;
			CharacterMovementComp->MaxAcceleration = Acceleration;
			CharacterMovementComp->BrakingDecelerationWalking = Deceleration;
			CharacterMovementComp->BrakingDecelerationFlying = Deceleration;
			CharacterMovementComp->GravityScale = 0.0f;
			CharacterMovementComp->SetMovementMode(MOVE_Flying);
		}

		// GAS Attribute 초기값을 DT 기준으로 세팅한다. 이후 Upgrade GE(Attribute.Partner.MoveSpeed /
		// Attribute.Partner.BoostSpeed)가 이 base 값 위에 델타를 적용한다.
		if (HasAuthority() && OutlierAbilitySystemComponent)
		{
			OutlierAbilitySystemComponent->SetNumericAttributeBase(
				UOutlierPartnerMovementAttributeSet::GetMoveSpeedAttribute(),
				FMath::Max(MoveSpeed, 0.0f));
			OutlierAbilitySystemComponent->SetNumericAttributeBase(
				UOutlierPartnerMovementAttributeSet::GetBoostSpeedAttribute(),
				FMath::Max(BoostSpeed, 0.0f));
		}
	}

	if (const FDroneControlDataRow* ControlDataRow = DroneControlDataRow.GetRow<FDroneControlDataRow>(TEXT("InitializeControlData")))
	{
		LookSensitivity			= ControlDataRow->LookSensitivity;
		PitchMin				= ControlDataRow->PitchMin;
		PitchMax				= ControlDataRow->PitchMax;
		LookInputDeadZone		= ControlDataRow->LookInputDeadZone;
		TurnInterpSpeed			= ControlDataRow->TurnInterpSpeed;
		RotationLagAmount		= ControlDataRow->RotationLagAmount;
		RotationLagRecoverSpeed = ControlDataRow->RotationLagRecoverSpeed;
		CameraRollOnTurn		= ControlDataRow->CameraRollOnTurn;
		CameraRollInterpSpeed	= ControlDataRow->CameraRollInterpSpeed;
	}

	const bool bValidSkillHandle = PartnerSkillDataRow.DataTable
		&& !PartnerSkillDataRow.RowName.IsNone()
		&& PartnerSkillDataRow.DataTable->GetRowStruct() == FPartnerSkillDataRow::StaticStruct();
#if UE_BUILD_SHIPPING
	if (!bValidSkillHandle)
	{
		UE_LOG(LogTemp, Error, TEXT("[PartnerAbility] Invalid Partner skill DataTable handle"));
		return;
	}
#else
	checkf(bValidSkillHandle, TEXT("[PartnerAbility] Invalid Partner skill DataTable handle"));
#endif
	const FPartnerSkillDataRow* SkillDataRow = PartnerSkillDataRow.DataTable->FindRow<FPartnerSkillDataRow>(
		PartnerSkillDataRow.RowName,
		TEXT("InitializeSkillData"),
		false);
#if UE_BUILD_SHIPPING
	if (!SkillDataRow)
	{
		UE_LOG(LogTemp, Error, TEXT("[PartnerAbility] Missing Partner skill row %s"), *PartnerSkillDataRow.RowName.ToString());
		return;
	}
#else
	checkf(SkillDataRow, TEXT("[PartnerAbility] Missing Partner skill row %s"), *PartnerSkillDataRow.RowName.ToString());
#endif
	if (SkillDataRow)
	{
		ScanRange			= SkillDataRow->ScanRange;
		ScanDuration		= SkillDataRow->ScanDuration;
		ScanCooldown		= SkillDataRow->ScanCooldown;
		ScanExpandSpeed		= SkillDataRow->ScanExpandSpeed;

		HackEffectiveRange	= SkillDataRow->HackEffectiveRange;
		HackMiniGameTime	= SkillDataRow->HackMiniGameTime;
		HackCooldown		= SkillDataRow->HackCooldown;
		HackCancelCooldownRefundRate = SkillDataRow->HackCancelCooldownRefundRate;
		HackFailPenaltyTime	= SkillDataRow->HackFailPenaltyTime;

		AreaOfEffectRange	= SkillDataRow->AreaOfEffectRange;
		EMPMarkingTime		= SkillDataRow->EMPMarkingTime;
		EMPStunDuration		= SkillDataRow->EMPStunDuration;
		AreaOfEffectCooldown= SkillDataRow->AreaOfEffectCooldown;
		EMPMaxTargets		= SkillDataRow->EMPMaxTargets;

		ShieldRange			= SkillDataRow->ShieldRange;
		ShieldDuration		= SkillDataRow->ShieldDuration;
		ShieldCooldown		= SkillDataRow->ShieldCooldown;
		ShieldAmount		= SkillDataRow->ShieldAmount;
		ShieldDecayRate		= SkillDataRow->ShieldDecayRate;
		ShieldDecayDelay	= SkillDataRow->ShieldDecayDelay;
	}
	
	if (const FPartnerSkillCommonRow* SkillCommonRow = PartnerSkillCommonDataRow.GetRow<FPartnerSkillCommonRow>(TEXT("InitializeSkillCommon")))
	{
		CoolDown			= SkillCommonRow->CoolDown;
		Duration			= SkillCommonRow->Duration;
		CastTime			= SkillCommonRow->CastTime;
		bRequireLineOfSight = SkillCommonRow->bRequireLineOfSight;
	}

	if (const FPartnerCameraAssistDataRow* CameraAssistDataRow = PartnerCameraAssistDataRow.GetRow<FPartnerCameraAssistDataRow>(TEXT("InitializeCameraAssist")))
	{
		AssistTargetOffset		= CameraAssistDataRow->AssistTargetOffset;
		AssistTargetLocalOffset = CameraAssistDataRow->AssistTargetLocalOffset;
		AssistMinDistance		= CameraAssistDataRow->AssistMinDistance;
		AssistMaxDistance		= CameraAssistDataRow->AssistMaxDistance;
		AssistMaxAngle			= CameraAssistDataRow->AssistMaxAngle;
		AssistDeadZoneAngle		= CameraAssistDataRow->AssistDeadZoneAngle;
		AssistInterpSpeed		= CameraAssistDataRow->AssistInterpSpeed;
		AssistStrength			= CameraAssistDataRow->AssistStrength;
	}

	FPartnerHackAbilityData HackAbilityData;
	HackAbilityData.EffectiveRange = HackEffectiveRange;
	HackAbilityData.MiniGameTime = HackMiniGameTime;
	HackAbilityData.FailPenaltyTime = HackFailPenaltyTime;
	HackAbilityData.bRequireLineOfSight = bRequireLineOfSight;
	if (UPartnerHackComponent* RuntimeHackComponent = GetRuntimeHackComponent())
	{
		RuntimeHackComponent->CacheAbilityData(HackAbilityData);
	}

	FPartnerEMPAbilityData EMPAbilityData;
	EMPAbilityData.EMPRange = AreaOfEffectRange;
	EMPAbilityData.MaxTargets = EMPMaxTargets;
	if (UPartnerEMPComponent* RuntimeEMPComponent = GetRuntimeEMPComponent())
	{
		RuntimeEMPComponent->CacheAbilityData(EMPAbilityData);
	}

	if (HasAuthority() && OutlierAbilitySystemComponent)
	{
		FOutlierPartnerAbilityConfig AbilityConfig;
		AbilityConfig.EMPCooldown = AreaOfEffectCooldown;
		AbilityConfig.ShieldCooldown = ShieldCooldown;
		AbilityConfig.HackCooldown = HackCooldown;
		AbilityConfig.HackCancelCooldownRefundRate = HackCancelCooldownRefundRate;
		AbilityConfig.ScanCooldown = ScanCooldown;
		AbilityConfig.ScanDuration = ScanDuration;
		// Upgrade AbilityConfig 투영이 참조하는 필드. DT_Partner_Skill 에서 읽어온 캐릭터 멤버값을 그대로 넣는다.
		AbilityConfig.ScanRange = ScanRange;
		AbilityConfig.HackEffectiveRange = HackEffectiveRange;
		AbilityConfig.ShieldAmount = ShieldAmount;
		AbilityConfig.MarkDuration = EMPMarkingTime;
		AbilityConfig.StunDuration = EMPStunDuration;
		const bool bConfigured = OutlierAbilitySystemComponent->ConfigurePartnerAbilities(AbilityConfig);
#if UE_BUILD_SHIPPING
		if (!bConfigured)
		{
			UE_LOG(LogTemp, Error, TEXT("[PartnerAbility] Failed to configure Partner GameplayAbilities"));
			return;
		}
#else
		checkf(bConfigured, TEXT("[PartnerAbility] Failed to configure Partner GameplayAbilities"));
#endif
		if (bConfigured && UpgradeComponent)
		{
			// DT 기준 base config 를 ASC 에 먼저 설정한 뒤, PS 에 저장된 활성 노드를 재투영한다.
			UpgradeComponent->SyncFromPlayerState();
		}
	}

	if (MovementComponent)
	{
		MovementComponent->ApplyPartnerFlightSettings();
	}
}

void APartnerCharacter::LookInput(const FInputActionValue& Value)
{
	if (!CanAcceptInput())
	{
		return;
	}

	FVector2D LookAxis = Value.Get<FVector2D>();

	if (LookAxis.SizeSquared() < FMath::Square(LookInputDeadZone))
	{
		return;
	}
	if (!LookAxis.IsNearlyZero())
	{
		NotifyStandbyActivity();
	}

	const float EffectiveSensitivity = LookSensitivity * GetMouseSensitivity();
	float YawInput   =  LookAxis.X * EffectiveSensitivity;
	float PitchInput = -LookAxis.Y * EffectiveSensitivity;

	if (TurnFeelCurve.IsValid())
	{
		const float CurveAlpha = FMath::Clamp(LookAxis.Size(), 0.0f, 1.0f);
		const float CurveValue = TurnFeelCurve.Get()->GetFloatValue(CurveAlpha);

		YawInput   *= CurveValue;
		PitchInput *= CurveValue;
	}

	AddControllerYawInput(YawInput);

	APlayerController* PC = Cast<APlayerController>(GetController());
	if (PC)
	{
		FRotator ControlRot = PC->GetControlRotation();
		ControlRot.Pitch = FMath::ClampAngle(
			ControlRot.Pitch - PitchInput,
			PitchMin,
			PitchMax
		);

		PC->SetControlRotation(ControlRot);
	}
}

APartnerCharacter::APartnerCharacter()
{
	SightBones = { TEXT("Body"), TEXT("R_Hand"), TEXT("L_Hand") };
	PrimaryActorTick.bCanEverTick = true;

	OutlierAbilitySystemComponent = CreateDefaultSubobject<UOutlierAbilitySystemComponent>(
		TEXT("AbilitySystemComponent"));
	OutlierAbilitySystemComponent->SetReplicationMode(EGameplayEffectReplicationMode::Mixed);
	VitalAttributeSet = CreateDefaultSubobject<UOutlierVitalAttributeSet>(TEXT("VitalAttributeSet"));
	MobilityAttributeSet = CreateDefaultSubobject<UOutlierPartnerMovementAttributeSet>(TEXT("MobilityAttributeSet"));
	CombatAttributeSet = CreateDefaultSubobject<UOutlierPartnerCombatAttributeSet>(TEXT("CombatAttributeSet"));
	PartnerVitalityComponent = CreateDefaultSubobject<UPartnerVitalityComponent>(TEXT("PartnerVitalityComponent"));

	ThirdPersonTiltRoot = CreateDefaultSubobject<USceneComponent>(TEXT("Third Person Tilt Root"));
	ThirdPersonTiltRoot->SetupAttachment(GetCapsuleComponent());
	GetMesh()->SetupAttachment(ThirdPersonTiltRoot);

	FirstPersonWeaponRoot = CreateDefaultSubobject<USceneComponent>(TEXT("First Person Weapon Root"));
	FirstPersonWeaponRoot->SetupAttachment(GetFirstPersonCameraComponent());

	if (UCharacterMovementComponent* MoveComp = GetCharacterMovement())
	{
		MoveComp->DefaultLandMovementMode = MOVE_Flying;
		MoveComp->SetMovementMode(MOVE_Flying);
		MoveComp->GravityScale = 0.0f;
		MoveComp->MaxFlySpeed = MoveSpeed;
		MoveComp->BrakingDecelerationFlying = Deceleration;
	}

	DistanceComponent = CreateDefaultSubobject<UPartnerDistanceComponent>(TEXT("DistanceComponent"));
	MovementComponent = CreateDefaultSubobject<UPartnerMovementComponent>(TEXT("MovementComponent"));
	SupportComponent  = CreateDefaultSubobject<UPartnerSupportComponent> (TEXT("SupportComponent"));
	CombatComponent   = CreateDefaultSubobject<UPartnerCombatComponent>  (TEXT("CombatComponent"));
	HackComponent     = CreateDefaultSubobject<UPartnerHackComponent>    (TEXT("HackComponent"));
	EMPComponent      = CreateDefaultSubobject<UPartnerEMPComponent>     (TEXT("EMPComponent"));
	UpgradeComponent  = CreateDefaultSubobject<UOutlierUpgradeComponent> (TEXT("UpgradeComponent"));
	if (UpgradeComponent)
	{
		UpgradeComponent->SetUpgradeRole(EOutlierUpgradeRole::Partner);
	}

	FaceSpriteAnimationComponent = CreateDefaultSubobject<UPartnerSpriteAnimationComponent>(TEXT("SpriteAnimationComponent"));
}

void APartnerCharacter::BeginJumperEffect(
	FName EffectId,
	const FJumperMovementEffect& Effect,
	AActor* SourceActor)
{
	/*UE_LOG(LogTemp, Warning,
		TEXT("[JumperDebug] Partner BeginJumperEffect Character=%s EffectId=%s Direction=%s FlightMultiplier=%.2f Source=%s"),
		*GetNameSafe(this),
		*EffectId.ToString(),
		*Effect.Direction.ToCompactString(),
		Effect.PartnerFlightMultiplier,
		*GetNameSafe(SourceActor));*/
}

void APartnerCharacter::EndJumperEffect(FName EffectId, AActor* SourceActor)
{
	/*UE_LOG(LogTemp, Warning,
		TEXT("[JumperDebug] Partner EndJumperEffect Character=%s EffectId=%s Source=%s"),
		*GetNameSafe(this),
		*EffectId.ToString(),
		*GetNameSafe(SourceActor));*/
}

USkeletalMeshComponent* APartnerCharacter::GetWeaponMuzzleComponent(bool bFirstPerson) const
{
	const FName MuzzleSocketName = GetWeaponMuzzleSocketName(bFirstPerson);
	if (const AWeaponBase* Weapon = GetCurrentWeapon())
	{
		USkeletalMeshComponent* WeaponMesh = bFirstPerson
			? Weapon->GetFirstPersonWeaponMesh()
			: Weapon->GetThirdPersonWeaponMesh();
		if (WeaponMesh && WeaponMesh->DoesSocketExist(MuzzleSocketName))
		{
			return WeaponMesh;
		}
	}

	return bFirstPerson ? GetFirstPersonMesh() : GetMesh();
}

void APartnerCharacter::OnRep_DroneMovementState()
{
	OnDroneMovementStateChanged.Broadcast(MovementState);
}

void APartnerCharacter::OnRep_MoveMode()
{
	if (MovementComponent)
	{
		MovementComponent->OnReplicatedMoveMode();
	}
}

void APartnerCharacter::OnRep_IsAccelerate()
{
	ApplyAccelerateState(bIsAccelerate);
}

void APartnerCharacter::SetShooterCharacter(AShooterCharacter* NewShooter)
{
	CachedShooterCharacter = NewShooter;

	if (MovementComponent)
	{
		MovementComponent->RefreshCharacterRefsFromPlayerState();
	}

	if (DistanceComponent)
	{
		DistanceComponent->RefreshActivationFromPlayerState();
	}

	if (SupportComponent)
	{
		SupportComponent->RefreshCharacterRefsFromPlayerState();
	}

	HackComponent = GetRuntimeHackComponent();
	if (HackComponent)
	{
		HackComponent->RefreshCharacterRefsFromPlayerState();
	}

	EMPComponent = GetRuntimeEMPComponent();
	if (EMPComponent)
	{
		EMPComponent->RefreshCharacterRefsFromPlayerState();
	}
}

void APartnerCharacter::ConfigureSuitDisableBoundaryRadius(float Radius)
{
	checkf(FMath::IsFinite(Radius) && Radius >= 0.0f, TEXT("Partner suit disable boundary radius must be finite and non-negative."));
	if (!HasAuthority() || SuitDisableBoundaryRadius == Radius)
	{
		return;
	}
	SuitDisableBoundaryRadius = Radius;
	OnRep_SuitDisableBoundaryRadius();
	ForceNetUpdate();
}

void APartnerCharacter::OnRep_SuitDisableBoundaryRadius()
{
	if (DistanceComponent)
	{
		DistanceComponent->RefreshDistance();
	}
}

void APartnerCharacter::NotifyOffensiveActionExecuted()
{
	if (HasAuthority() && CachedShooterCharacter)
	{
		CachedShooterCharacter->NotifyOffensiveActionExecuted();
	}
}

void APartnerCharacter::ClientNotifySkillUseResult_Implementation(EPartnerSkillType SkillType, EPartnerSkillUseResult Result)
{
	OnPartnerSkillUseResult.Broadcast(SkillType, Result);
}

float APartnerCharacter::GetCurrentInertialCameraRollDegrees() const
{
	return MovementComponent
		? MovementComponent->GetCurrentCameraRollDegrees()
		: 0.0f;
}

void APartnerCharacter::SetMovementState(EDroneMovementState State)
{
	if (MovementState == State)
	{
		return;
	}

	MovementState = State;
	OnRep_DroneMovementState();
}

float APartnerCharacter::GetCurrentInertialCameraPitchDegrees() const
{
	return MovementComponent
		? MovementComponent->GetCurrentCameraPitchDegrees()
		: 0.0f;
}
