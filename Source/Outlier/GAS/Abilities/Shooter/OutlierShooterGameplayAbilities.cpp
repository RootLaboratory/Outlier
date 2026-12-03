#include "GAS/Abilities/Shooter/OutlierShooterGameplayAbilities.h"
#include "Logging/OutlierLog.h"

#include "Audio/OutlierAbilityAudioSettings.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "Components/CapsuleComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/OverlapResult.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Enemy/EnemyRoomSubsystem.h"
#include "GAS/Effects/OutlierGameplayEffects.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "FirstPerson/PlayerRelocationEQS.h"
#include "Network/OutlierArenaSubsystem.h"
#include "Shooter/ShooterCharacter.h"
#include "Shooter/ShooterCharacterMovementComponent.h"
#include "Shooter/ShooterMovementComponent.h"
#include "TimerManager.h"
#include "Weapon/RangedWeaponBase.h"

DEFINE_LOG_CATEGORY_STATIC(LogQuantumLeap, Log, All);

namespace
{
void PlayShooterAbilityAudioAtLocationFromServer(AActor* EmitterActor, const FGameplayTag& ContextTag)
{
	const UOutlierAbilityAudioSettings* Settings = GetDefault<UOutlierAbilityAudioSettings>();
	if (!EmitterActor || !Settings->PlayerTypeTag.IsValid() || !ContextTag.IsValid())
	{
		UE_LOG(
			LogTemp,
			Error,
			TEXT("[GAS.AbilityAudio] Invalid ini configuration. Emitter=%s Type=%s Context=%s"),
			*GetNameSafe(EmitterActor),
			*Settings->PlayerTypeTag.ToString(),
			*ContextTag.ToString());
		return;
	}

	UOutlierAudioSubsystem::PlayTaggedAtLocationFromServer(
		EmitterActor,
		Settings->PlayerTypeTag,
		ContextTag);
}

FGameplayTagContainer MakeAllShooterSuitAbilityTags()
{
	FGameplayTagContainer Tags;
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::QuantumLeap());
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::BulletReflection());
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::Stealth());
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::WeaponOvercharge());
	return Tags;
}
}

UOutlierShooterGameplayAbility::UOutlierShooterGameplayAbility()
{
	InstancingPolicy = EGameplayAbilityInstancingPolicy::InstancedPerActor;
	NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::ServerOnly;
	bRetriggerInstancedAbility = false;
	BlockAbilitiesWithTag = MakeAllShooterSuitAbilityTags();
	ActivationBlockedTags.AddTag(OutlierGameplayTags::State::Dead());
}

AShooterCharacter* UOutlierShooterGameplayAbility::GetShooterCharacter() const
{
	return Cast<AShooterCharacter>(GetAvatarActorFromActorInfo());
}

UOutlierAbilitySystemComponent* UOutlierShooterGameplayAbility::GetOutlierAbilitySystem() const
{
	return Cast<UOutlierAbilitySystemComponent>(GetAbilitySystemComponentFromActorInfo());
}

bool UOutlierShooterGameplayAbility::PassesUpgradeGrantGate(
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayTag& AbilityTag) const
{
	const UOutlierAbilitySystemComponent* AbilitySystem = ActorInfo
		? Cast<UOutlierAbilitySystemComponent>(ActorInfo->AbilitySystemComponent.Get())
		: nullptr;
	if (!AbilitySystem || !AbilityTag.IsValid())
	{
		return false;
	}

	// 판정 규칙은 ASC 한 곳에 둔다( UI 도 같은 규칙을 쓴다 ). 발동은 ASC 에 실제로 붙은 태그를 근거로 삼는다.
	return AbilitySystem->IsShooterSuitAbilityGranted(
		AbilityTag,
		AbilitySystem->HasMatchingGameplayTag(AbilityTag));
}

UOutlierShooterQuantumLeapAbility::UOutlierShooterQuantumLeapAbility()
{
	FGameplayTagContainer Tags;
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::QuantumLeap());
	SetAssetTags(Tags);
}

bool UOutlierShooterQuantumLeapAbility::CanActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayTagContainer* SourceTags,
	const FGameplayTagContainer* TargetTags,
	FGameplayTagContainer* OptionalRelevantTags) const
{
	if (!PassesUpgradeGrantGate(ActorInfo, OutlierGameplayTags::Ability::Shooter::QuantumLeap()))
	{
		OUTLIER_LOG(Ability, LogQuantumLeap, Log, TEXT("[CanActivate] Ability grant gate rejected. Avatar=%s"), *GetNameSafe(ActorInfo ? ActorInfo->AvatarActor.Get() : nullptr));
		return false;
	}
	FGameplayTagContainer FailureTags;
	FGameplayTagContainer* RelevantTags = OptionalRelevantTags ? OptionalRelevantTags : &FailureTags;
	if (!Super::CanActivateAbility(Handle, ActorInfo, SourceTags, TargetTags, RelevantTags))
	{
		OUTLIER_LOG(Ability, LogQuantumLeap, Log, TEXT("[CanActivate] GAS activation rejected (blocked tags, active ability, cooldown or cost). Avatar=%s RelevantTags=%s"),
			*GetNameSafe(ActorInfo ? ActorInfo->AvatarActor.Get() : nullptr),
			*RelevantTags->ToStringSimple());
		return false;
	}

	const AShooterCharacter* Shooter = ActorInfo
		? Cast<AShooterCharacter>(ActorInfo->AvatarActor.Get())
		: nullptr;
	const UOutlierAbilitySystemComponent* AbilitySystem = ActorInfo
		? Cast<UOutlierAbilitySystemComponent>(ActorInfo->AbilitySystemComponent.Get())
		: nullptr;
	const APartnerCharacter* Partner = Shooter ? Shooter->GetPartnerCharacter() : nullptr;
	const UAbilitySystemComponent* PartnerASC = Partner ? Partner->GetAbilitySystemComponent() : nullptr;
	if (!Shooter || !AbilitySystem)
	{
		UE_LOG(LogQuantumLeap, Warning, TEXT("[CanActivate] Missing Shooter or ASC. Shooter=%s ASC=%s"), *GetNameSafe(Shooter), *GetNameSafe(AbilitySystem));
		return false;
	}
	if (!AbilitySystem->IsShooterSuitConfigured())
	{
		UE_LOG(LogQuantumLeap, Warning, TEXT("[CanActivate] Suit not configured. Shooter=%s"), *GetNameSafe(Shooter));
		return false;
	}
	// 재충전 중이어도 남은 횟수로 도약할 수 있다. 실패 후 재시도 제한은 별도로 적용한다.
	if (AbilitySystem->GetShooterQuantumLeapChargeState().CurrentCharges <= 0 || AbilitySystem->IsShooterQuantumLeapRetryActive())
	{
		OUTLIER_LOG(Ability, LogQuantumLeap, Log, TEXT("[CanActivate] No charge or failure retry delay active. Shooter=%s Charges=%d RetryActive=%d"),
			*GetNameSafe(Shooter), AbilitySystem->GetShooterQuantumLeapChargeState().CurrentCharges, AbilitySystem->IsShooterQuantumLeapRetryActive());
		return false;
	}
	if (!Shooter->IsSuitUsable())
	{
		OUTLIER_LOG(Ability, LogQuantumLeap, Log, TEXT("[CanActivate] Suit unusable. Shooter=%s"), *GetNameSafe(Shooter));
		return false;
	}
	if (!IsValid(Partner) || !PartnerASC)
	{
		UE_LOG(LogQuantumLeap, Warning, TEXT("[CanActivate] Invalid Partner or missing Partner ASC. Shooter=%s Partner=%s ASC=%s"), *GetNameSafe(Shooter), *GetNameSafe(Partner), *GetNameSafe(PartnerASC));
		return false;
	}
	if (PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting()))
	{
		OUTLIER_LOG(Ability, LogQuantumLeap, Log, TEXT("[CanActivate] Partner rebooting. Partner=%s"), *GetNameSafe(Partner));
		return false;
	}

	const float Distance = FVector::Dist(Shooter->GetActorLocation(), Partner->GetActorLocation());
	const float MaxDistance = AbilitySystem->GetShooterSuitConfig().MaxPartnerDistance;
	if (Distance > MaxDistance)
	{
		OUTLIER_LOG(Ability, LogQuantumLeap, Log, TEXT("[CanActivate] Partner out of range. Shooter=%s Distance=%.1f MaxDistance=%.1f"), *GetNameSafe(Shooter), Distance, MaxDistance);
		return false;
	}
	return true;
}

void UOutlierShooterQuantumLeapAbility::ActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	const FGameplayEventData* TriggerEventData)
{
	Super::ActivateAbility(Handle, ActorInfo, ActivationInfo, TriggerEventData);

	bCommitFailureCooldown = false;
	bTeleportSucceeded = false;
	bEndRequestedDuringTeleport = false;
	AShooterCharacter* Shooter = GetShooterCharacter();
	APartnerCharacter* Partner = Shooter ? Shooter->GetPartnerCharacter() : nullptr;
	UOutlierAbilitySystemComponent* ShooterASC = GetOutlierAbilitySystem();
	if (!Shooter || !Partner || !ShooterASC)
	{
		UE_LOG(LogQuantumLeap, Warning, TEXT("[Activate] Missing required actor/ASC. Shooter=%s Partner=%s ASC=%s"), *GetNameSafe(Shooter), *GetNameSafe(Partner), *GetNameSafe(ShooterASC));
		EndAbility(Handle, ActorInfo, ActivationInfo, true, true);
		return;
	}

	// 1. 최초 탐색부터 완료 재탐색까지 같은 기준과 참가자를 사용한다.
	++ExecutionSerial;
	LeapShooter = Shooter;
	LeapPartner = Partner;
	LeapArena = Shooter->GetWorld()->GetSubsystem<UOutlierArenaSubsystem>();
	GameplayGeneration = LeapArena.IsValid() ? LeapArena->GetGameplayGeneration() : 0;
	Reference = FTransform(FRotator(0, Partner->GetActorRotation().Yaw, 0), Partner->GetActorLocation());
	Phase = ELeapPhase::FindingInitial;
	StartDestinationQuery(false);
}

void UOutlierShooterQuantumLeapAbility::BeginCast()
{
	if (!CheckLeapEligibility()) return;
	AShooterCharacter* Shooter = LeapShooter.Get();
	UOutlierAbilitySystemComponent* ShooterASC = GetOutlierAbilitySystem();
	Phase = ELeapPhase::Casting;
	// 2. 착지 후보가 확정된 뒤에만 기존 시전/무적을 시작한다. 재탐색은 이 경로를 다시 타지 않는다.

	DamageImmuneHandle = ShooterASC->ApplyDamageImmuneStateToSelf();
	if (!DamageImmuneHandle.IsValid())
	{
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return;
	}

	QuantumLeapStateHandle = ShooterASC->ApplyTimedGameplayEffectToSelf(
		UOutlierShooterQuantumLeapGameplayEffect::StaticClass(),
		ShooterASC->GetShooterSuitConfig().QuantumLeap.CastTimeSeconds,
		Shooter);
	if (!QuantumLeapStateHandle.IsValid())
	{
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return;
	}

	PlayShooterAbilityAudioAtLocationFromServer(
		Shooter,
		GetDefault<UOutlierAbilityAudioSettings>()->ShooterQuantumLeap);


	Shooter->GetWorldTimerManager().SetTimer(
		CastTimerHandle,
		this,
		&UOutlierShooterQuantumLeapAbility::CompleteQuantumLeap,
		ShooterASC->GetShooterSuitConfig().QuantumLeap.CastTimeSeconds,
		false);
	if (ShooterASC->GetShooterSuitConfig().QuantumLeap.CastTimeSeconds <= 0) CompleteQuantumLeap();
}

bool UOutlierShooterQuantumLeapAbility::CancelQuantumLeap(bool bInCommitFailureCooldown)
{
	if (!IsActive())
	{
		return false;
	}
	bCommitFailureCooldown = bInCommitFailureCooldown;
	OUTLIER_LOG(Ability, LogQuantumLeap, Log, TEXT("[Cancel] External cancellation. Shooter=%s CommitFailureRetry=%d"), *GetNameSafe(GetShooterCharacter()), bInCommitFailureCooldown);
	EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
	return true;
}

void UOutlierShooterQuantumLeapAbility::EndAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	bool bReplicateEndAbility,
	bool bWasCancelled)
{
	// 목적지 Overlap 통보가 취소를 요청해도 실제 이동 성공/실패를 확정한 뒤 한 번만 정리한다.
	if (Phase == ELeapPhase::Applying)
	{
		bEndRequestedDuringTeleport = true;
		bDeferredReplicateEnd = bReplicateEndAbility;
		bDeferredWasCancelled = bWasCancelled;
		return;
	}
	// 이동 중 발생한 사망/Pawn 정리/세대 변경에는 새 충전 소모나 재시도 효과를 남기지 않는다.
	if (!HasCurrentParticipants())
	{
		bTeleportSucceeded = false;
		bCommitFailureCooldown = false;
	}
	++ExecutionSerial;
	Phase = ELeapPhase::Idle;
	if (DestinationQuery)
	{
		DestinationQuery->Cancel();
		DestinationQuery = nullptr;
	}
	AShooterCharacter* Shooter = GetShooterCharacter();
	UOutlierAbilitySystemComponent* ShooterASC = GetOutlierAbilitySystem();
	if (Shooter)
	{
		Shooter->GetWorldTimerManager().ClearTimer(CastTimerHandle);
	}
	CastTimerHandle.Invalidate();
	if (ShooterASC && DamageImmuneHandle.IsValid())
	{
		ShooterASC->RemoveActiveEffectFromSelf(DamageImmuneHandle);
	}
	DamageImmuneHandle.Invalidate();
	if (ShooterASC && QuantumLeapStateHandle.IsValid())
	{
		ShooterASC->RemoveActiveEffectFromSelf(QuantumLeapStateHandle);
	}
	QuantumLeapStateHandle.Invalidate();

	if (ShooterASC && (bTeleportSucceeded || bCommitFailureCooldown))
	{
		// 성공은 충전 1회를 소모한다. 실패는 충전 주기를 건드리지 않고 재시도만 0.5초 제한한다.
		const bool bDelayCommitted = bTeleportSucceeded
			? ShooterASC->CommitShooterQuantumLeapCooldown()
			: ShooterASC->CommitShooterQuantumLeapRetryDelay();
		ensureMsgf(bDelayCommitted, TEXT("Quantum Leap must commit a success cooldown or failure retry delay after a resolved attempt."));
	}

	LeapShooter.Reset();
	LeapPartner.Reset();
	LeapArena.Reset();
	bCommitFailureCooldown = false;
	bTeleportSucceeded = false;
	Super::EndAbility(Handle, ActorInfo, ActivationInfo, bReplicateEndAbility, bWasCancelled);
}

bool UOutlierShooterQuantumLeapAbility::HasCurrentParticipants() const
{
	const AShooterCharacter* Shooter = LeapShooter.Get();
	const APartnerCharacter* Partner = LeapPartner.Get();
	return IsActive() && IsValid(Shooter) && IsValid(Partner)
		&& !Shooter->IsActorBeingDestroyed() && !Partner->IsActorBeingDestroyed()
		&& !Shooter->IsDead() && Shooter == GetShooterCharacter()
		&& Shooter->GetPartnerCharacter() == Partner
		&& GetOutlierAbilitySystem() && GetOutlierAbilitySystem()->GetAvatarActor() == Shooter
		&& Partner->GetAbilitySystemComponent() && Partner->GetAbilitySystemComponent()->GetAvatarActor() == Partner
		&& (!LeapArena.IsValid() || LeapArena->GetGameplayGeneration() == GameplayGeneration);
}

bool UOutlierShooterQuantumLeapAbility::CheckLeapEligibility()
{
	if (!HasCurrentParticipants())
	{
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return false;
	}
	const AShooterCharacter* Shooter = LeapShooter.Get();
	const APartnerCharacter* Partner = LeapPartner.Get();
	if (!Shooter->IsSuitUsable()
		|| Partner->GetAbilitySystemComponent()->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting())
		|| FVector::Dist(Shooter->GetActorLocation(), Partner->GetActorLocation()) > GetOutlierAbilitySystem()->GetShooterSuitConfig().MaxPartnerDistance)
	{
		bCommitFailureCooldown = true;
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return false;
	}
	return true;
}

void UOutlierShooterQuantumLeapAbility::StartDestinationQuery(bool bExpandedOnly)
{
	const uint32 Execution = ExecutionSerial;
	const TWeakObjectPtr<UOutlierShooterQuantumLeapAbility> WeakThis(this);
	FPlayerRelocationRequest Request;
	Request.MovingCharacter = LeapShooter;
	Request.Anchor = LeapPartner.Get();
	Request.Reference = Reference;
	Request.bExpandedOnly = bExpandedOnly;
	Request.bWantsCrouch = LeapShooter->FindComponentByClass<UShooterMovementComponent>()->WantsToCrouch();
	Request.IsContextCurrent = [WeakThis, Execution]
	{
		return WeakThis.IsValid() && WeakThis->ExecutionSerial == Execution && WeakThis->HasCurrentParticipants();
	};
	DestinationQuery = NewObject<UPlayerRelocationQuery>(this);
	DestinationQuery->Start(Request, [WeakThis, Execution](const FPlayerRelocationResult& Result)
	{
		if (WeakThis.IsValid()) WeakThis->HandleDestinationResult(Execution, Result);
	});
}

void UOutlierShooterQuantumLeapAbility::HandleDestinationResult(uint32 Execution, const FPlayerRelocationResult& Result)
{
	// 취소/새 실행 전에 제출된 콜백은 상태와 충전을 변경하지 않는다.
	if (Execution != ExecutionSerial || !IsActive() || !CheckLeapEligibility()) return;
	if (Result.Status != EPlayerRelocationStatus::Success)
	{
		bCommitFailureCooldown = true;
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return;
	}
	if (Phase == ELeapPhase::FindingInitial) BeginCast();
	else if (Phase == ELeapPhase::FindingFinal) ApplyDestination();
}

void UOutlierShooterQuantumLeapAbility::CompleteQuantumLeap()
{
	if (Phase != ELeapPhase::Casting || !CheckLeapEligibility()) return;
	// 3. 저장한 착지점을 최신 입력 자세로 재검증한다. 무효일 때만 확장 범위를 한 번 더 탐색한다.
	if (DestinationQuery && DestinationQuery->RevalidateForCrouchIntent(LeapShooter->FindComponentByClass<UShooterMovementComponent>()->WantsToCrouch()))
	{
		ApplyDestination();
		return;
	}
	Phase = ELeapPhase::FindingFinal;
	StartDestinationQuery(true);
}

void UOutlierShooterQuantumLeapAbility::ApplyDestination()
{
	if (!CheckLeapEligibility()) return;
	AShooterCharacter* Shooter = LeapShooter.Get();
	auto* Movement = Cast<UShooterCharacterMovementComponent>(Shooter->GetCharacterMovement());
	if (!Movement || !DestinationQuery || !DestinationQuery->RevalidateForCrouchIntent(Shooter->FindComponentByClass<UShooterMovementComponent>()->WantsToCrouch()))
	{
		bCommitFailureCooldown = true;
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return;
	}
	const FPlayerRelocationResult Landing = DestinationQuery->GetResult();
	// 4. 자세와 위치를 함께 적용한 실제 성공만 충전을 소모한다. 최종 탐색 실패는 다시 탐색하지 않는다.
	Phase = ELeapPhase::Applying;
	bTeleportSucceeded = Movement->TeleportToRelocation(Landing.Location, Landing.Posture == EPlayerRelocationPosture::Crouched);
	Phase = ELeapPhase::Finishing;
	bCommitFailureCooldown = !bTeleportSucceeded && HasCurrentParticipants();
	if (bTeleportSucceeded && !bEndRequestedDuringTeleport && HasCurrentParticipants())
	{
		GetOutlierAbilitySystem()->RefreshShooterQuantumLeapImmunity();
		Shooter->ForceNetUpdate();
	}
	EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo,
		bEndRequestedDuringTeleport ? bDeferredReplicateEnd : true,
		bEndRequestedDuringTeleport ? bDeferredWasCancelled : !bTeleportSucceeded);
}
UOutlierShooterBulletReflectionAbility::UOutlierShooterBulletReflectionAbility()
{
	FGameplayTagContainer Tags;
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::BulletReflection());
	SetAssetTags(Tags);
}

bool UOutlierShooterBulletReflectionAbility::CanActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayTagContainer* SourceTags,
	const FGameplayTagContainer* TargetTags,
	FGameplayTagContainer* OptionalRelevantTags) const
{
	if (!PassesUpgradeGrantGate(ActorInfo, OutlierGameplayTags::Ability::Shooter::BulletReflection()))
	{
		return false;
	}
	if (!Super::CanActivateAbility(Handle, ActorInfo, SourceTags, TargetTags, OptionalRelevantTags))
	{
		return false;
	}

	const AShooterCharacter* Shooter = ActorInfo
		? Cast<AShooterCharacter>(ActorInfo->AvatarActor.Get())
		: nullptr;
	const UOutlierAbilitySystemComponent* AbilitySystem = ActorInfo
		? Cast<UOutlierAbilitySystemComponent>(ActorInfo->AbilitySystemComponent.Get())
		: nullptr;
	const APartnerCharacter* Partner = Shooter ? Shooter->GetPartnerCharacter() : nullptr;
	const UAbilitySystemComponent* PartnerASC = Partner ? Partner->GetAbilitySystemComponent() : nullptr;
	return Shooter
		&& AbilitySystem
		&& AbilitySystem->IsShooterSuitConfigured()
		&& !AbilitySystem->IsShooterBulletReflectionCooldownActive()
		&& Shooter->IsSuitUsable()
		&& IsValid(Partner)
		&& PartnerASC
		&& !PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting());
}

void UOutlierShooterBulletReflectionAbility::ActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	const FGameplayEventData* TriggerEventData)
{
	Super::ActivateAbility(Handle, ActorInfo, ActivationInfo, TriggerEventData);

	AShooterCharacter* Shooter = GetShooterCharacter();
	UOutlierAbilitySystemComponent* ShooterASC = GetOutlierAbilitySystem();
	if (!Shooter || !ShooterASC)
	{
		EndAbility(Handle, ActorInfo, ActivationInfo, true, true);
		return;
	}

	ShooterAbilitySystem = ShooterASC;
	EffectRemovedDelegateHandle = ShooterASC->OnAnyGameplayEffectRemovedDelegate().AddUObject(
		this, &UOutlierShooterBulletReflectionAbility::HandleReflectionEffectRemoved);
	checkf(
		EffectRemovedDelegateHandle.IsValid(),
		TEXT("Shooter bullet reflection removal observer must bind."));

	ReflectionEffectHandle = ShooterASC->ApplyTimedGameplayEffectToSelf(
		UOutlierShooterBulletReflectionGameplayEffect::StaticClass(),
		ShooterASC->GetShooterSuitConfig().BulletReflection.DurationSeconds,
		Shooter);
	if (!ReflectionEffectHandle.IsValid())
	{
		EndBulletReflection(false);
		return;
	}
	const UOutlierAbilityAudioSettings* AudioSettings = GetDefault<UOutlierAbilityAudioSettings>();
	PlayShooterAbilityAudioAtLocationFromServer(Shooter, AudioSettings->ShooterReflectionOn);
	PlayShooterAbilityAudioAtLocationFromServer(Shooter, AudioSettings->ShooterReflectionLoop);
	bPlayedActivationAudio = true;
}

bool UOutlierShooterBulletReflectionAbility::EndBulletReflection(bool bCommitCooldown)
{
	if (!IsActive() || bEndingReflection)
	{
		return false;
	}
	bCommitCooldownOnEnd = bCommitCooldown;
	EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, !bCommitCooldown);
	return true;
}

void UOutlierShooterBulletReflectionAbility::EndAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	bool bReplicateEndAbility,
	bool bWasCancelled)
{
	bEndingReflection = true;
	UOutlierAbilitySystemComponent* ShooterASC = ShooterAbilitySystem.Get();
	if (ShooterASC)
	{
		ShooterASC->OnAnyGameplayEffectRemovedDelegate().Remove(EffectRemovedDelegateHandle);
	}
	EffectRemovedDelegateHandle.Reset();
	if (ShooterASC && ReflectionEffectHandle.IsValid())
	{
		ShooterASC->RemoveActiveEffectFromSelf(ReflectionEffectHandle);
	}
	ReflectionEffectHandle.Invalidate();

	if (bCommitCooldownOnEnd && ShooterASC)
	{
		const bool bCooldownCommitted = ShooterASC->CommitShooterBulletReflectionCooldown();
		ensureMsgf(
			bCooldownCommitted,
			TEXT("Shooter bullet reflection must commit its configured cooldown on a gameplay end."));
	}

	ShooterAbilitySystem.Reset();
	// 발동 도중 실패로 끝난 경우 On 없이 Off만 들리지 않도록 막는다.
	if (bPlayedActivationAudio)
	{
		PlayShooterAbilityAudioAtLocationFromServer(
			GetShooterCharacter(),
			GetDefault<UOutlierAbilityAudioSettings>()->ShooterReflectionOff);
	}
	bPlayedActivationAudio = false;
	bCommitCooldownOnEnd = false;
	bEndingReflection = false;
	Super::EndAbility(Handle, ActorInfo, ActivationInfo, bReplicateEndAbility, bWasCancelled);
}

void UOutlierShooterBulletReflectionAbility::HandleReflectionEffectRemoved(
	const FActiveGameplayEffect& RemovedEffect)
{
	if (RemovedEffect.Handle == ReflectionEffectHandle)
	{
		ReflectionEffectHandle.Invalidate();
		EndBulletReflection(true);
	}
}

UOutlierShooterWeaponOverchargeAbility::UOutlierShooterWeaponOverchargeAbility()
{
	FGameplayTagContainer Tags;
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::WeaponOvercharge());
	SetAssetTags(Tags);
}

bool UOutlierShooterWeaponOverchargeAbility::CanActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayTagContainer* SourceTags,
	const FGameplayTagContainer* TargetTags,
	FGameplayTagContainer* OptionalRelevantTags) const
{
	if (!PassesUpgradeGrantGate(ActorInfo, OutlierGameplayTags::Ability::Shooter::WeaponOvercharge()))
	{
		return false;
	}
	if (!Super::CanActivateAbility(Handle, ActorInfo, SourceTags, TargetTags, OptionalRelevantTags))
	{
		return false;
	}

	const AShooterCharacter* Shooter = ActorInfo
		? Cast<AShooterCharacter>(ActorInfo->AvatarActor.Get())
		: nullptr;
	const UOutlierAbilitySystemComponent* AbilitySystem = ActorInfo
		? Cast<UOutlierAbilitySystemComponent>(ActorInfo->AbilitySystemComponent.Get())
		: nullptr;
	const APartnerCharacter* Partner = Shooter ? Shooter->GetPartnerCharacter() : nullptr;
	const UAbilitySystemComponent* PartnerASC = Partner ? Partner->GetAbilitySystemComponent() : nullptr;
	return Shooter
		&& AbilitySystem
		&& AbilitySystem->IsShooterSuitConfigured()
		&& !AbilitySystem->IsShooterWeaponOverchargeCooldownActive()
		&& Shooter->GetWeaponMode() == EWeaponMode::Primary
		&& Cast<ARangedWeaponBase>(Shooter->GetCurrentWeapon())
		&& Shooter->IsSuitUsable()
		&& IsValid(Partner)
		&& PartnerASC
		&& !PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting());
}

void UOutlierShooterWeaponOverchargeAbility::ActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	const FGameplayEventData* TriggerEventData)
{
	Super::ActivateAbility(Handle, ActorInfo, ActivationInfo, TriggerEventData);

	AShooterCharacter* Shooter = GetShooterCharacter();
	UOutlierAbilitySystemComponent* ShooterASC = GetOutlierAbilitySystem();
	if (!Shooter || !ShooterASC)
	{
		EndAbility(Handle, ActorInfo, ActivationInfo, true, true);
		return;
	}

	ShooterAbilitySystem = ShooterASC;
	EffectRemovedDelegateHandle = ShooterASC->OnAnyGameplayEffectRemovedDelegate().AddUObject(
		this, &UOutlierShooterWeaponOverchargeAbility::HandleOverchargeEffectRemoved);
	checkf(EffectRemovedDelegateHandle.IsValid(), TEXT("Shooter weapon overcharge removal observer must bind."));

	OverchargeEffectHandle = ShooterASC->ApplyTimedGameplayEffectToSelf(
		UOutlierShooterWeaponOverchargeGameplayEffect::StaticClass(),
		ShooterASC->GetShooterSuitConfig().WeaponOvercharge.DurationSeconds,
		Shooter);
	if (!OverchargeEffectHandle.IsValid())
	{
		EndWeaponOvercharge(false);
		return;
	}
	if (!Shooter->BeginWeaponOvercharge())
	{
		EndWeaponOvercharge(false);
		return;
	}

	const UOutlierAbilityAudioSettings* AudioSettings = GetDefault<UOutlierAbilityAudioSettings>();
	PlayShooterAbilityAudioAtLocationFromServer(Shooter, AudioSettings->ShooterOverchargeOn);
	PlayShooterAbilityAudioAtLocationFromServer(Shooter, AudioSettings->ShooterOverchargeLoop);
	bPlayedActivationAudio = true;

	constexpr float DrainInterval = 0.05f;
	Shooter->GetWorldTimerManager().SetTimer(
		ShieldDrainTimerHandle,
		this,
		&UOutlierShooterWeaponOverchargeAbility::DrainShield,
		DrainInterval,
		true);
}

bool UOutlierShooterWeaponOverchargeAbility::EndWeaponOvercharge(bool bCommitCooldown)
{
	if (!IsActive() || bEndingOvercharge)
	{
		return false;
	}
	bCommitCooldownOnEnd = bCommitCooldown;
	EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, !bCommitCooldown);
	return true;
}

void UOutlierShooterWeaponOverchargeAbility::EndAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	bool bReplicateEndAbility,
	bool bWasCancelled)
{
	bEndingOvercharge = true;
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (Shooter)
	{
		Shooter->GetWorldTimerManager().ClearTimer(ShieldDrainTimerHandle);
	}

	UOutlierAbilitySystemComponent* ShooterASC = ShooterAbilitySystem.Get();
	if (ShooterASC)
	{
		ShooterASC->OnAnyGameplayEffectRemovedDelegate().Remove(EffectRemovedDelegateHandle);
	}
	EffectRemovedDelegateHandle.Reset();
	if (ShooterASC && OverchargeEffectHandle.IsValid())
	{
		ShooterASC->RemoveActiveEffectFromSelf(OverchargeEffectHandle);
	}
	OverchargeEffectHandle.Invalidate();

	if (bCommitCooldownOnEnd && ShooterASC)
	{
		ensureMsgf(
			ShooterASC->CommitShooterWeaponOverchargeCooldown(),
			TEXT("Shooter weapon overcharge must commit its configured cooldown on a gameplay end."));
		if (Shooter)
		{
			Shooter->FinishWeaponOvercharge(
				ShooterASC->GetShooterSuitConfig().WeaponOvercharge.ShieldRecoveryDelay);
		}
	}

	ShooterAbilitySystem.Reset();
	// 발동 도중 실패로 끝난 경우 On 없이 Off만 들리지 않도록 막는다.
	if (bPlayedActivationAudio)
	{
		PlayShooterAbilityAudioAtLocationFromServer(
			Shooter,
			GetDefault<UOutlierAbilityAudioSettings>()->ShooterOverchargeOff);
	}
	bPlayedActivationAudio = false;
	bCommitCooldownOnEnd = false;
	bEndingOvercharge = false;
	Super::EndAbility(Handle, ActorInfo, ActivationInfo, bReplicateEndAbility, bWasCancelled);
}

void UOutlierShooterWeaponOverchargeAbility::DrainShield()
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	UOutlierAbilitySystemComponent* ShooterASC = ShooterAbilitySystem.Get();
	if (!Shooter || !ShooterASC)
	{
		EndWeaponOvercharge(false);
		return;
	}

	constexpr float DrainInterval = 0.05f;
	float RemainingDrain = ShooterASC->GetShooterSuitConfig().WeaponOvercharge.ShieldDrainPerSecond * DrainInterval;
	const float PartnerDrain = FMath::Min(Shooter->GetCurPartnerShield(), RemainingDrain);
	if (PartnerDrain > 0.0f)
	{
		ShooterASC->ApplyPartnerShieldDeltaToSelf(-PartnerDrain, 0.0f, EOutlierVitalityUpdatePolicy::Immediate);
		RemainingDrain -= PartnerDrain;
	}
	if (RemainingDrain > 0.0f && Shooter->GetCurShield() > 0.0f)
	{
		ShooterASC->ApplyShieldDeltaToSelf(-FMath::Min(Shooter->GetCurShield(), RemainingDrain), EOutlierVitalityUpdatePolicy::Immediate);
	}
	// 실드 소진은 과부하의 비용만 확정하며, 활성 수명은 8초 DataTable GameplayEffect가 소유한다.
}

void UOutlierShooterWeaponOverchargeAbility::HandleOverchargeEffectRemoved(
	const FActiveGameplayEffect& RemovedEffect)
{
	if (RemovedEffect.Handle == OverchargeEffectHandle)
	{
		OverchargeEffectHandle.Invalidate();
		EndWeaponOvercharge(true);
	}
}

UOutlierShooterStealthAbility::UOutlierShooterStealthAbility()
{
	FGameplayTagContainer Tags;
	Tags.AddTag(OutlierGameplayTags::Ability::Shooter::Stealth());
	SetAssetTags(Tags);
}

bool UOutlierShooterStealthAbility::CanActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayTagContainer* SourceTags,
	const FGameplayTagContainer* TargetTags,
	FGameplayTagContainer* OptionalRelevantTags) const
{
	if (!bRequestAutomaticStealth && !PassesUpgradeGrantGate(ActorInfo, OutlierGameplayTags::Ability::Shooter::Stealth()))
	{
		return false;
	}
	if (!bRequestAutomaticStealth && !Super::CanActivateAbility(Handle, ActorInfo, SourceTags, TargetTags, OptionalRelevantTags))
	{
		return false;
	}

	const AShooterCharacter* Shooter = ActorInfo
		? Cast<AShooterCharacter>(ActorInfo->AvatarActor.Get())
		: nullptr;
	const UOutlierAbilitySystemComponent* AbilitySystem = ActorInfo
		? Cast<UOutlierAbilitySystemComponent>(ActorInfo->AbilitySystemComponent.Get())
		: nullptr;
	const APartnerCharacter* Partner = Shooter ? Shooter->GetPartnerCharacter() : nullptr;
	const UAbilitySystemComponent* PartnerASC = Partner ? Partner->GetAbilitySystemComponent() : nullptr;
	if (!Shooter || !AbilitySystem || Shooter->IsDead())
	{
		return false;
	}
	if (!AbilitySystem->IsShooterSuitConfigured())
	{
		return false;
	}
	if (!bRequestAutomaticStealth && AbilitySystem->IsShooterStealthCooldownActive())
	{
		return false;
	}
	if (!Shooter->IsSuitUsable())
	{
		return false;
	}
	if (!IsValid(Partner) || !PartnerASC)
	{
		return false;
	}
	if (PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting()))
	{
		return false;
	}
	return true;
}

void UOutlierShooterStealthAbility::ActivateAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	const FGameplayEventData* TriggerEventData)
{
	Super::ActivateAbility(Handle, ActorInfo, ActivationInfo, TriggerEventData);

	AShooterCharacter* Shooter = GetShooterCharacter();
	APartnerCharacter* Partner = Shooter ? Shooter->GetPartnerCharacter() : nullptr;
	UOutlierAbilitySystemComponent* ShooterASC = GetOutlierAbilitySystem();
	UOutlierAbilitySystemComponent* PartnerASC = Partner
		? Cast<UOutlierAbilitySystemComponent>(Partner->GetAbilitySystemComponent())
		: nullptr;
	if (!Shooter || !Partner || !ShooterASC || !PartnerASC)
	{
		EndAbility(Handle, ActorInfo, ActivationInfo, true, true);
		return;
	}

	ShooterAbilitySystem = ShooterASC;
	PartnerAbilitySystem = PartnerASC;
	ShooterEffectRemovedDelegateHandle = ShooterASC->OnAnyGameplayEffectRemovedDelegate().AddUObject(
		this, &UOutlierShooterStealthAbility::HandleShooterEffectRemoved);
	PartnerEffectRemovedDelegateHandle = PartnerASC->OnAnyGameplayEffectRemovedDelegate().AddUObject(
		this, &UOutlierShooterStealthAbility::HandlePartnerEffectRemoved);
	checkf(
		ShooterEffectRemovedDelegateHandle.IsValid() && PartnerEffectRemovedDelegateHandle.IsValid(),
		TEXT("Shooter stealth removal observers must bind to both AbilitySystemComponents."));

	bAutomaticStealth = bRequestAutomaticStealth;
	bPassiveStealth = bAutomaticStealth && bRequestPassiveStealth;
	if (bAutomaticStealth)
	{
		// 처치형 은신은 실행 중인 다른 슈트와 병행하며 이후 입력도 막지 않는다.
		SetShouldBlockOtherAbilities(false);
	}
	const float Duration = bAutomaticStealth ? 1.5f : ShooterASC->GetShooterSuitConfig().Stealth.DurationSeconds;
	if (!ApplyStealthEffects(Duration))
	{
		EndStealth(false);
		return;
	}
	ShooterASC->BeginShooterStealthSession();

	PlayShooterAbilityAudioAtLocationFromServer(
		Shooter,
		GetDefault<UOutlierAbilityAudioSettings>()->ShooterStealthOn);
	RefreshEnemyDetection();
}

bool UOutlierShooterStealthAbility::ApplyStealthEffects(float Duration)
{
	UOutlierAbilitySystemComponent* ShooterASC = ShooterAbilitySystem.Get();
	UOutlierAbilitySystemComponent* PartnerASC = PartnerAbilitySystem.Get();
	if (!ShooterASC || !PartnerASC || Duration <= 0.0f)
	{
		return false;
	}
	// 새 효과를 먼저 확보해 Pair 전환/시간 갱신 중 은신 태그가 잠시 사라지지 않게 한다.
	const auto ApplyPairEffect = [this, Duration](UOutlierAbilitySystemComponent* TargetASC)
	{
		FGameplayEffectContextHandle Context = TargetASC->MakeEffectContext();
		Context.AddSourceObject(GetShooterCharacter());
		FGameplayEffectSpecHandle Spec = TargetASC->MakeOutgoingSpec(
			UOutlierShooterStealthGameplayEffect::StaticClass(), 1.0f, Context);
		if (!Spec.IsValid())
		{
			return FActiveGameplayEffectHandle();
		}
		Spec.Data->SetDuration(Duration, true);
		if (bAutomaticStealth)
		{
			Spec.Data->DynamicGrantedTags.AddTag(OutlierGameplayTags::State::ShooterAutomaticStealth());
		}
		if (bPassiveStealth)
		{
			Spec.Data->DynamicGrantedTags.AddTag(OutlierGameplayTags::State::ShooterPassiveStealth());
		}
		return TargetASC->ApplyGameplayEffectSpecToSelf(*Spec.Data.Get());
	};
	const FActiveGameplayEffectHandle NewShooter = ApplyPairEffect(ShooterASC);
	const FActiveGameplayEffectHandle NewPartner = ApplyPairEffect(PartnerASC);
	if (!NewShooter.IsValid() || !NewPartner.IsValid())
	{
		ShooterASC->RemoveActiveEffectFromSelf(NewShooter);
		PartnerASC->RemoveActiveEffectFromSelf(NewPartner);
		return false;
	}
	const FActiveGameplayEffectHandle PreviousShooter = ShooterStealthHandle;
	const FActiveGameplayEffectHandle PreviousPartner = PartnerStealthHandle;
	const FActiveGameplayEffectHandle PreviousSpeed = StealthSpeedHandle;
	ShooterStealthHandle = NewShooter;
	PartnerStealthHandle = NewPartner;
	StealthSpeedHandle.Invalidate();
	if (ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::Upgrade::Shooter::Stealth::ShadowStep()))
	{
		StealthSpeedHandle = ShooterASC->ApplyTimedGameplayEffectToSelf(
			UOutlierShooterStealthExitSpeedGameplayEffect::StaticClass(), Duration, GetShooterCharacter());
	}
	// 현재 핸들을 교체한 뒤 이전 효과를 제거해야 제거 콜백이 새 은신을 끝내지 않는다.
	ShooterASC->RemoveActiveEffectFromSelf(PreviousShooter);
	PartnerASC->RemoveActiveEffectFromSelf(PreviousPartner);
	ShooterASC->RemoveActiveEffectFromSelf(PreviousSpeed);
	ShooterASC->SetShadowChainPresentationEffect(ShooterStealthHandle);
	return true;
}

bool UOutlierShooterStealthAbility::TriggerAutomaticStealth(bool bPassive)
{
	UOutlierAbilitySystemComponent* AbilitySystem = GetOutlierAbilitySystem();
	if (!AbilitySystem || !CurrentActorInfo || !CurrentActorInfo->IsNetAuthority())
	{
		return false;
	}
	bRequestAutomaticStealth = true;
	bRequestPassiveStealth = bPassive;
	if (!CanActivateAbility(CurrentSpecHandle, CurrentActorInfo))
	{
		bRequestAutomaticStealth = false;
		bRequestPassiveStealth = false;
		return false;
	}
	if (!IsActive())
	{
		const bool bActivated = AbilitySystem->TryActivateAbility(CurrentSpecHandle);
		bRequestAutomaticStealth = false;
		bRequestPassiveStealth = false;
		return bActivated;
	}
	bRequestAutomaticStealth = false;
	bRequestPassiveStealth = false;
	const bool bWasAutomatic = bAutomaticStealth;
	const bool bWasPassive = bPassiveStealth;
	bAutomaticStealth = true;
	// 암살 보상으로 갱신해도 이미 발동한 패시브 은신의 유지 속성은 약화하지 않는다.
	bPassiveStealth = bWasPassive || bPassive;
	if (!ApplyStealthEffects(1.5f))
	{
		bAutomaticStealth = bWasAutomatic;
		bPassiveStealth = bWasPassive;
		return false;
	}
	if (!bWasAutomatic)
	{
		// 일반 은신 종료의 쿨타임만 시작한다. 연속 은신의 처치 자격과 이동 버프는 유지한다.
		AbilitySystem->CommitShooterStealthCooldown();
		SetShouldBlockOtherAbilities(false);
	}
	return true;
}

void UOutlierShooterStealthAbility::NotifyOffensiveAction()
{
	if (IsActive() && !bPassiveStealth)
	{
		EndStealth(true);
	}
}

void UOutlierShooterStealthAbility::NotifyIncomingDamage()
{
	if (IsActive() && !bPassiveStealth)
	{
		EndStealth(true);
	}
}

bool UOutlierShooterStealthAbility::EndStealth(bool bCommitCooldown)
{
	if (!IsActive() || bEndingStealth)
	{
		return false;
	}
	bCommitCooldownOnEnd = bCommitCooldown;
	EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, !bCommitCooldown);
	return true;
}

void UOutlierShooterStealthAbility::EndAbility(
	const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo,
	bool bReplicateEndAbility,
	bool bWasCancelled)
{
	bEndingStealth = true;
	const bool bShouldPlayStealthOff = bCommitCooldownOnEnd
		|| (ShooterStealthHandle.IsValid() && PartnerStealthHandle.IsValid());
	UOutlierAbilitySystemComponent* ShooterASC = ShooterAbilitySystem.Get();
	UOutlierAbilitySystemComponent* PartnerASC = PartnerAbilitySystem.Get();
	if (ShooterASC)
	{
		ShooterASC->OnAnyGameplayEffectRemovedDelegate().Remove(ShooterEffectRemovedDelegateHandle);
	}
	if (PartnerASC)
	{
		PartnerASC->OnAnyGameplayEffectRemovedDelegate().Remove(PartnerEffectRemovedDelegateHandle);
	}
	ShooterEffectRemovedDelegateHandle.Reset();
	PartnerEffectRemovedDelegateHandle.Reset();

	if (ShooterASC && ShooterStealthHandle.IsValid())
	{
		ShooterASC->RemoveActiveEffectFromSelf(ShooterStealthHandle);
	}
	if (PartnerASC && PartnerStealthHandle.IsValid())
	{
		PartnerASC->RemoveActiveEffectFromSelf(PartnerStealthHandle);
	}
	ShooterStealthHandle.Invalidate();
	PartnerStealthHandle.Invalidate();
	RefreshEnemyDetection();

	bool bCooldownCommitted = false;
	if (bCommitCooldownOnEnd && ShooterASC && !bAutomaticStealth)
	{
		bCooldownCommitted = ShooterASC->CommitShooterStealthCooldown();
		ensureMsgf(bCooldownCommitted, TEXT("Shooter stealth must commit its configured cooldown on a gameplay end."));
	}
	if (ShooterASC)
	{
		if (bCommitCooldownOnEnd)
		{
			ShooterASC->ApplyShooterStealthExitSpeedBoost();
		}
		ShooterASC->RemoveActiveEffectFromSelf(StealthSpeedHandle);
		ShooterASC->FinishShooterStealthSession();
		ShooterASC->SetShadowChainPresentationEffect(FActiveGameplayEffectHandle());
	}
	StealthSpeedHandle.Invalidate();
	ShooterAbilitySystem.Reset();
	PartnerAbilitySystem.Reset();
	if (bShouldPlayStealthOff)
	{
		PlayShooterAbilityAudioAtLocationFromServer(
			GetShooterCharacter(),
			GetDefault<UOutlierAbilityAudioSettings>()->ShooterStealthOff);
	}
	bCommitCooldownOnEnd = false;
	bAutomaticStealth = false;
	bPassiveStealth = false;
	bEndingStealth = false;
	Super::EndAbility(Handle, ActorInfo, ActivationInfo, bReplicateEndAbility, bWasCancelled);
}

void UOutlierShooterStealthAbility::HandleShooterEffectRemoved(
	const FActiveGameplayEffect& RemovedEffect)
{
	if (RemovedEffect.Handle == ShooterStealthHandle)
	{
		ShooterStealthHandle.Invalidate();
		EndStealth(true);
	}
}

void UOutlierShooterStealthAbility::HandlePartnerEffectRemoved(
	const FActiveGameplayEffect& RemovedEffect)
{
	if (RemovedEffect.Handle == PartnerStealthHandle)
	{
		PartnerStealthHandle.Invalidate();
		EndStealth(true);
	}
}

void UOutlierShooterStealthAbility::RefreshEnemyDetection() const
{
	AShooterCharacter* Shooter = GetShooterCharacter();
	if (!Shooter || !Shooter->GetWorld())
	{
		return;
	}
	if (UEnemyRoomSubsystem* EnemyRoomSubsystem = Shooter->GetWorld()->GetSubsystem<UEnemyRoomSubsystem>())
	{
		EnemyRoomSubsystem->RefreshDetectionTarget(Shooter);
		if (APartnerCharacter* Partner = Shooter->GetPartnerCharacter())
		{
			EnemyRoomSubsystem->RefreshDetectionTarget(Partner);
		}
	}
}
