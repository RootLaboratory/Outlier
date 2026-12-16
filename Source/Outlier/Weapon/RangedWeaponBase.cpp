// Fill out your copyright notice in the Description page of Project Settings.


#include "Weapon/RangedWeaponBase.h"
#include "Weapon/LaserWeapon.h"
#include "Logging/OutlierLog.h"
#include "Interface/WeaponDamageModifierProvider.h"
#include "Weapon/FirstPickupDiagnostics.h"
#include "Weapon/WeaponAutoAimCalculation.h"
#include "Weapon/WallShotProbe.h"

#include "Damage/OutlierDamageReceiver.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "GAS/Effects/OutlierGameplayEffects.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "AbilitySystemGlobals.h"
#include "DrawDebugHelpers.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "TimerManager.h"
#include "Kismet/GameplayStatics.h"
#include "VisualEventSubsystem.h"
#include "ProjectionMarkDefinition.h"
#include "TrailEffectDefinition.h"
#include "SoundDefinition.h"
#include "VisualEffectProvider.h"
#include "MainUIBase.h"
#include "LocalPlayerUISubSystem.h"
#include "CrossHairBase.h"
#include "Shooter/ShooterCharacter.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Enemy/EnemyBase.h"
#include "Enemy/AutoTurret.h"
#include "GenericTeamAgentInterface.h"
#include "OutlierNetUtils.h"
#include "Net/UnrealNetwork.h"
#include "Weapon/WeaponCoreRow.h"
#include "Weapon/WeaponBloomRow.h"
#include "Weapon/WeaponFeedbackDefinition.h"
#include "Weapon/WeaponRecoilRow.h"
#include "Weapon/OutlierWeaponDataSettings.h"
#include "FirstPerson/FirstPersonPlayerCameraManager.h"
#include "Shooter/ShooterAnimInstance.h"
#include "Shooter/ShooterFirstPersonAnimInstance.h"
#include "Shooter/Anim/ProceduralAnimValues.h"
#include "Enemy/EnemyRoomSubsystem.h"
#include "Outlier.h"
#include "OutlierPlayerState.h"
#include "Room/RoomTagComponent.h"
#include "Interface/RoomTagInterface.h"
#include "Interface/WeaponMuzzleProvider.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "Particles/ParticleSystem.h"
#include "Enemy/SelfDestructDrone.h"
#include "Explosion/ExplosiveProp.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<int32> CVarWallShotDiagnostics(TEXT("outlier.Weapon.WallShotDiagnostics"), 0,
		TEXT("Log authoritative and received Shooter shot snapshots."));

	// Visibility의 캐릭터 캡슐 뒤에도 환경 벽이 있을 수 있다. 피해 부위는 PhysicsBody에 맡기고
	// 이 보완 검사에서 만난 캐릭터만 건너뛴다. 환경 Actor를 통째로 무시하지 않는다.
	bool TraceShotEnvironment(UWorld* World, const FVector& Start, const FVector& End,
		FCollisionQueryParams Params, FHitResult& Hit, bool bSweep,
		ECollisionChannel Channel = ECC_Visibility, bool bIgnoreDamageReceivers = false)
	{
		while (bSweep
			? World->SweepSingleByChannel(Hit, Start, End, FQuat::Identity, Channel,
				FCollisionShape::MakeSphere(0.1f), Params)
			: World->LineTraceSingleByChannel(Hit, Start, End, Channel, Params))
		{
			AActor* Actor = Hit.GetActor();
			if (!Cast<ACharacter>(Actor) && !(bIgnoreDamageReceivers && Cast<IOutlierDamageReceiver>(Actor)))
			{
				return true;
			}
			Params.AddIgnoredActor(Actor);
		}
		return false;
	}

	bool TracePartnerClearance(UWorld* World, const FVector& Start, const FVector& End,
		const FCollisionQueryParams& Params, FHitResult& OutHit)
	{
		FCollisionQueryParams ClearanceParams = Params;
		ClearanceParams.bFindInitialOverlaps = true;
		FHitResult VisibilityHit;
		const bool bVisibilityHit = TraceShotEnvironment(World, Start, End,
			ClearanceParams, VisibilityHit, true, ECC_Visibility, true);
		const bool bPhysicsHit = TraceShotEnvironment(World, Start, End,
			ClearanceParams, OutHit, true, ECC_PhysicsBody, true);
		if (bVisibilityHit && (!bPhysicsHit || VisibilityHit.Time < OutHit.Time))
		{
			OutHit = VisibilityHit;
		}
		if ((bVisibilityHit || bPhysicsHit) && OutHit.bStartPenetrating)
		{
			// 겹침의 ImpactPoint는 시작점일 수 있으므로 맞은 표면 쪽으로 복원한다.
			const FVector Normal = OutHit.Normal.GetSafeNormal(UE_SMALL_NUMBER,
				(Start - End).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector));
			OutHit.ImpactNormal = Normal;
			OutHit.ImpactPoint = Start + Normal * FMath::Max(0.0f, OutHit.PenetrationDepth - 0.1f);
		}
		return bVisibilityHit || bPhysicsHit;
	}

	bool TracePartnerViewShot(UWorld* World, const FVector& View, const FVector& End, const FVector& Muzzle,
		const FCollisionQueryParams& Params, FHitResult& Hit, bool& bOccluded, bool& bEnvironmentHit)
	{
		if (TracePartnerClearance(World, View, Muzzle, Params, Hit))
		{
			bOccluded = true;
			bEnvironmentHit = true;
			return true;
		}

		bool bHit = World->LineTraceSingleByChannel(Hit, View, End, ECC_PhysicsBody, Params);
		FHitResult EnvironmentHit;
		if (TraceShotEnvironment(World, View, End, Params, EnvironmentHit, false, ECC_Visibility, true)
			&& (!bHit || EnvironmentHit.Time < Hit.Time))
		{
			Hit = EnvironmentHit;
			bHit = true;
			bEnvironmentHit = true;
		}

		// 시점에서 보이는 탄착점도 총구 쪽이 가려지면 엄폐 표면에서 종료한다.
		const FVector AimPoint = bHit ? Hit.ImpactPoint : End;
		if (TracePartnerClearance(World, Muzzle, AimPoint, Params, EnvironmentHit)
			&& (!bHit || EnvironmentHit.GetComponent() != Hit.GetComponent() || EnvironmentHit.bStartPenetrating
				|| !EnvironmentHit.ImpactPoint.Equals(AimPoint, 0.1)))
		{
			Hit = EnvironmentHit;
			bOccluded = true;
			bEnvironmentHit = true;
			return true;
		}
		return bHit;
	}
	EOutlierAdaptationDamageCategory ResolveAdaptationDamageCategory(
		const ACharacter* WeaponOwner,
		const ARangedWeaponBase& Weapon)
	{
		if (const APartnerCharacter* Partner = Cast<APartnerCharacter>(WeaponOwner))
		{
			return Partner->GetLaserWeapon() == &Weapon
				? EOutlierAdaptationDamageCategory::PartnerLaser
				: EOutlierAdaptationDamageCategory::Gun;
		}

		if (const AAutoTurret* Turret = Cast<AAutoTurret>(WeaponOwner))
		{
			return Turret->IsHackedToPlayerTeam()
				? EOutlierAdaptationDamageCategory::Gun
				: EOutlierAdaptationDamageCategory::Ignore;
		}

		if (const AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner))
		{
			return Enemy->IsEnemyPossessed()
				? EOutlierAdaptationDamageCategory::Gun
				: EOutlierAdaptationDamageCategory::Ignore;
		}

		if (Cast<AShooterCharacter>(WeaponOwner))
		{
			return Weapon.GetWeaponType() == EWeaponType::Pistol
				? EOutlierAdaptationDamageCategory::Pistol
				: EOutlierAdaptationDamageCategory::Gun;
		}

		return EOutlierAdaptationDamageCategory::Ignore;
	}

	void SpawnAttachedMuzzleEffect(
		const UTrailEffectDefinition* Def,
		USceneComponent* AttachTarget,
		FName SocketName,
		const FVector& Location,
		const FRotator& Rotation,
		bool bFirstPerson)
	{
		if (!Def || !Def->FXAsset || !AttachTarget)
		{
			return;
		}

		// 시점별 크기 보정값은 Definition 이 갖는다. 여기선 어느 시점인지만 넘긴다.
		const FVector FinalScale = Def->GetViewpointScale(bFirstPerson);

		// RelativeLocation 은 총구 기준 오프셋이다. 월드 좌표에 그냥 더하면 월드 축을 따라 움직여
		// 캐릭터가 보는 방향에 따라 제각각 어긋난다. 총구 회전으로 돌려서 적용한다.
		// ( UVisualEventSubsystem::SpawnMuzzleEffect 와 동일한 처리 )
		const FVector FinalLocation = Location + Rotation.RotateVector(Def->RelativeLocation);

		// FRotator 덧셈은 올바른 회전 합성이 아니다. 쿼터니언으로 합성한다.
		const FRotator FinalRotation = (Rotation.Quaternion()
			* Def->RelativeRotation.Quaternion()
			* Def->RotationOffset.Quaternion()).Rotator();

		if (UNiagaraSystem* Niagara = Cast<UNiagaraSystem>(Def->FXAsset))
		{
			// 주의: FinalScale 은 컴포넌트 스케일이라 스프라이트 렌더러에는 크기로 반영되지 않는다.
			// ( UVisualEventSubsystem::SpawnMuzzleEffect 의 같은 주석 참고 )
			UNiagaraFunctionLibrary::SpawnSystemAttached(
				Niagara,
				AttachTarget,
				SocketName,
				FinalLocation,
				FinalRotation,
				FinalScale,
				EAttachLocation::KeepWorldPosition,
				true,
				ENCPoolMethod::AutoRelease,
				true,
				true);
		}
		else if (UParticleSystem* Particle = Cast<UParticleSystem>(Def->FXAsset))
		{
			UGameplayStatics::SpawnEmitterAttached(
				Particle,
				AttachTarget,
				SocketName,
				FinalLocation,
				FinalRotation,
				FinalScale,
				EAttachLocation::KeepWorldPosition,
				true,
				EPSCPoolMethod::AutoRelease,
				true);
		}
	}
}

namespace
{
	constexpr float BloomRecoveryTickInterval = 0.05f;
	constexpr float ControlKickTimerInterval = 1.0f / 120.0f;
	constexpr float MaxControlKickDurationSeconds = 0.025f;
}

void ARangedWeaponBase::StartAttackCooldown()
{
	// 재사용 쿨다운이 있는 무기는 GAS 효과가 다음 발사 시각을 결정한다.
	if (ReuseCooldown > 0.0f)
	{
		return;
	}

	bAttackOnCooldown = true;

	if (GetWorld())
	{
		GetWorld()->GetTimerManager().SetTimer(
			AttackCooldownTimerHandle,
			this,
			&ARangedWeaponBase::ResetAttackCooldown,
			GetEffectiveAttackInterval(),
			false
		);
	}
}

void ARangedWeaponBase::ResetAttackCooldown()
{
	bAttackOnCooldown = false;
}

void ARangedWeaponBase::StartReuseCooldown()
{
	if (!HasAuthority() || ReuseCooldown <= 0.0f || !IsValid(WeaponOwner))
	{
		return;
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Cast<UOutlierAbilitySystemComponent>(
		UAbilitySystemGlobals::GetAbilitySystemComponentFromActor(WeaponOwner));
	if (!ensureMsgf(AbilitySystem, TEXT("Weapon owner %s must provide the Outlier ASC"), *GetNameSafe(WeaponOwner)))
	{
		return;
	}

	const FActiveGameplayEffectHandle CooldownHandle = AbilitySystem->CommitTimedCooldown(
		UOutlierWeaponReuseCooldownGameplayEffect::StaticClass(),
		OutlierGameplayTags::Cooldown::Weapon::Reuse(),
		ReuseCooldown,
		this);
	ensureMsgf(CooldownHandle.IsValid(), TEXT("Failed to commit reuse cooldown for %s"), *GetName());
}

void ARangedWeaponBase::StartPostBurstCooldown()
{
	if (PostBurstCooldownSeconds <= 0.0f || !GetWorld())
	{
		return;
	}

	bOnPostBurstCooldown = true;
	GetWorld()->GetTimerManager().ClearTimer(PostBurstCooldownTimerHandle);
	GetWorld()->GetTimerManager().SetTimer(
		PostBurstCooldownTimerHandle,
		this,
		&ARangedWeaponBase::FinishPostBurstCooldown,
		PostBurstCooldownSeconds,
		false
	);
}

void ARangedWeaponBase::FinishPostBurstCooldown()
{
	bOnPostBurstCooldown = false;
}

void ARangedWeaponBase::ForcePostBurstCooldown()
{
	if (!HasAuthority())
	{
		return;
	}
	StopAttack();
	StartPostBurstCooldown();
}

void ARangedWeaponBase::ForceTargetAttackPostBurstCooldown()
{
	if (!HasAuthority() || !GetWorld() || IsOnPostBurstCooldown())
	{
		return;
	}
	const FTimerManager& Timers = GetWorld()->GetTimerManager();
	const double ReadyAt = FMath::Max(FMath::Max(PreservedAttackReadyAt, LastAttackGroupReadyAt),
		GetWorld()->GetTimeSeconds() + FMath::Max(0.0f, Timers.GetTimerRemaining(AttackCooldownTimerHandle)));
	// 기존 강제 종료는 탄환 간격도 지운다. 회복을 시작한 뒤 원래 발사 기한만 복원한다.
	ForcePostBurstCooldown();
	PreservedAttackReadyAt = ReadyAt;
}

bool ARangedWeaponBase::CanReload() const
{
	return !bIsReloading
		&& !IsWeaponOvercharged()
		&& !bInfiniteAmmo
		&& CurrentAmmo < MagazineSize;
}

void ARangedWeaponBase::Reload()
{
	BeginReload();
}

void ARangedWeaponBase::BeginReload()
{
	if (!CanReload())
	{
		UE_LOG(LogTemp, Warning, TEXT("%s [%s] Reload blocked Ammo=%d Reloading=%d"), OutlierNet::GetNetPrefix(this), *GetName(), CurrentAmmo, bIsReloading ? 1 : 0);
		return;
	}

	bIsReloading = true;
}

void ARangedWeaponBase::FinishReload()
{
	if (!bIsReloading)
	{
		return;
	}

	const int32 NeededAmmo = MagazineSize - CurrentAmmo;
	const int32 AmmoToLoad = FMath::Min(NeededAmmo, MagazineSize);

	CurrentAmmo += AmmoToLoad;
	bIsReloading = false;

	UpdateLocalAmmoUI();
	ForceNetUpdate();

	OUTLIER_LOG(Weapon, LogTemp, Log, TEXT("%s [%s] Reload complete Ammo=%d"), OutlierNet::GetNetPrefix(this), *GetName(), CurrentAmmo);
}

void ARangedWeaponBase::CancelReload()
{
	if (!bIsReloading)
	{
		return;
	}

	bIsReloading = false;
}

void ARangedWeaponBase::ConsumeAmmo()
{
	if (bInfiniteAmmo || IsWeaponOvercharged())
	{
		return;
	}

	const int32 PreviousAmmo = CurrentAmmo;
	CurrentAmmo = FMath::Max(CurrentAmmo - 1, 0);
	UpdateLocalAmmoUI();

	// Empty는 빈 방아쇠가 아니라 마지막 탄 소비로 0이 된 순간이다. 재장전/무한 탄약은 이 경로에서 제외된다.
	if (HasAuthority() && PreviousAmmo > 0 && CurrentAmmo == 0
		&& WeaponOwner && WeaponOwner->IsPlayerControlled() && EmptyAudioContextTag.IsValid() && CachedAudioSubsystem)
	{
		FOutlierAudioPlayRequest Request;
		Request.EventTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Audio.Type.Weapon")));
		Request.ContextTags.AddTag(EmptyAudioContextTag);
		Request.EmitterActor = WeaponOwner;
		CachedAudioSubsystem->PlayOwner2DFromServer(Request);
	}
}

void ARangedWeaponBase::RefillMagazineForWeaponOvercharge()
{
	RefillMagazine();
}

void ARangedWeaponBase::RefillMagazine()
{
	if (!HasAuthority())
	{
		return;
	}
	CurrentAmmo = MagazineSize;
	UpdateLocalAmmoUI();
	ForceNetUpdate();
}

void ARangedWeaponBase::RestoreCheckpointAmmo(int32 SavedAmmo)
{
	if (!HasAuthority())
	{
		return;
	}

	// 체크포인트는 재장전 진행도를 저장하지 않는다. 새 Actor가 아닌 경로에서도
	// 호출될 수 있으므로 일시 상태를 먼저 끊고 확정 탄약만 적용한다.
	StopAttack();
	CancelReload();
	CurrentAmmo = FMath::Clamp(SavedAmmo, 0, MagazineSize);
	UpdateLocalAmmoUI();
	ForceNetUpdate();
}

void ARangedWeaponBase::ResetForEnemyPoolLease()
{
	// Enemy의 장착 무기도 재사용된다. 체크포인트 탄약 복원과 달리 새 대여는 기본 탄창/반동 상태로 시작한다.
	if (!HasAuthority())
	{
		return;
	}

	StopAttack();
	CancelReload();
	CancelLocalRecoilPresentation();
	if (UWorld* World = GetWorld())
	{
		FTimerManager& TimerManager = World->GetTimerManager();
		TimerManager.ClearTimer(PostBurstCooldownTimerHandle);
		TimerManager.ClearTimer(BloomRecoveryTimerHandle);
		TimerManager.ClearTimer(RecoilResetTimerHandle);
	}

	bOnPostBurstCooldown = false;
	bIsAiming = false;
	BloomCurrent = BloomMin;
	CurrentBurstShotCount = 0;
	CurrentAmmo = MagazineSize;
	ResetRecoilRuntimeState();
	AttachMagazineToWeapon();
	UpdateLocalAmmoUI();
	ForceNetUpdate();
}


void ARangedWeaponBase::FireShot()
{
	if (FireMode == EWeaponFireMode::Charge)
	{
		return;
	}
	const bool bPartnerPistol = Cast<APartnerCharacter>(WeaponOwner) && GetWeaponType() == EWeaponType::Pistol;
	const TSharedPtr<FOutlierStealthSession> StealthSession = bPartnerPistol ? nullptr : BeginStealthAttack();
	FireShotFromMuzzle(NAME_None, true, StealthSession);
}

TSharedPtr<FOutlierStealthSession> ARangedWeaponBase::BeginStealthAttack()
{
	const ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	if (!HasAuthority() || !OwnerCharacter || !OwnerCharacter->GetController())
	{
		return nullptr;
	}
	if (AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner))
	{
		if (UOutlierAbilitySystemComponent* AbilitySystem = Shooter->GetOutlierAbilitySystemComponent())
		{
			return AbilitySystem->BeginShooterStealthAttack();
		}
	}
	else if (APartnerCharacter* Partner = Cast<APartnerCharacter>(WeaponOwner))
	{
		Partner->NotifyOffensiveActionExecuted();
	}
	else if (AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner); Enemy && Enemy->IsEnemyPossessed())
	{
		// 빙의 Pawn의 공격은 Pair 은신만 해제하며 Shooter 직접 처치 자격은 전달하지 않는다.
		if (AOutlierPlayerState* PlayerState = Enemy->GetPlayerState<AOutlierPlayerState>())
		{
			if (AShooterCharacter* PairShooter = PlayerState->GetShooterCharacter())
			{
				PairShooter->NotifyOffensiveActionExecuted();
			}
		}
	}
	return nullptr;
}

bool ARangedWeaponBase::TryResolveWallOffsetMuzzleShot(
	ACharacter* OwnerCharacter,
	FName FiredMuzzleSocketName,
	const FVector& ViewLocation,
	const FRotator& ViewRotation,
	FVector& OutStart,
	FVector& OutDirection) const
{
	const AShooterCharacter* Shooter = Cast<AShooterCharacter>(OwnerCharacter);
	if (!Shooter || !UsesShooterWallShot()) return false;
	FTransform Shot;
	if (!Shooter->TryGetWallShotTransform(Shot)) return false;
	OutStart = Shot.GetLocation();
	OutDirection = Shot.GetUnitAxis(EAxis::X);
	return Shooter->GetWeaponWallAvoidanceState().GetShotBlendAlpha() > 0.0f;
}

// 피해 대상의 Visibility 캡슐을 히트 부위로 대체하지 않는다. 환경 차폐만 보완한다.
bool ARangedWeaponBase::TraceShooterShot(const FVector& Start, const FVector& End,
	const FCollisionQueryParams& Params, FHitResult& OutHit) const
{
	bool bHit = GetWorld()->LineTraceSingleByChannel(OutHit, Start, End, ECC_PhysicsBody, Params);
	FHitResult Environment;
	if (TraceShotEnvironment(GetWorld(), Start, End, Params, Environment, false)
		&& (!bHit || Environment.Time < OutHit.Time))
	{
		OutHit = Environment;
		bHit = true;
	}
	return bHit;
}

bool ARangedWeaponBase::ResolveShooterOcclusion(const FVector& View, const FVector& Start,
	const FCollisionQueryParams& Params, FHitResult& OutHit) const
{
	FCollisionQueryParams InitialParams = Params;
	InitialParams.bFindInitialOverlaps = true;
	bool bBlocked = false;
	for (ECollisionChannel Channel : {ECC_PhysicsBody, ECC_Visibility})
	{
		FHitResult Hit;
		// 작은 안전 반경으로 시작점 자체의 겹침까지 확인한다. 벽 반대편으로 시작점을 밀지 않는다.
		const bool bHit = Channel == ECC_Visibility
			? TraceShotEnvironment(GetWorld(), View, Start, InitialParams, Hit, true)
			: GetWorld()->SweepSingleByChannel(Hit, View, Start, FQuat::Identity, Channel,
				FCollisionShape::MakeSphere(0.1f), InitialParams);
		if (bHit
			&& (!bBlocked || Hit.Time < OutHit.Time))
		{
			if (Hit.bStartPenetrating)
			{
				// 초기 겹침의 ImpactPoint는 표면 좌표가 아닐 수 있다. MTD로 같은 경계의
				// 실제 표면을 복원하고, 안전 여유는 그 표면의 바깥쪽에만 둔다.
				const FVector Normal = Hit.Normal.GetSafeNormal(UE_SMALL_NUMBER,
					(View - Start).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector));
				Hit.ImpactNormal = Normal;
				Hit.ImpactPoint = View + Normal * FMath::Max(0.0f, Hit.PenetrationDepth - 0.1f);
				Hit.Location = Hit.ImpactPoint + Normal * 0.1f;
			}
			OutHit = Hit;
			bBlocked = true;
		}
	}
	return bBlocked;
}

bool ARangedWeaponBase::HasOpenBodyPath(AEnemyBase* Target, const FVector& Start,
	const FCollisionQueryParams& Params) const
{
	const FVector BodyPoint = Target->GetAutoAimBodyLocation();
	const FVector End = BodyPoint + (BodyPoint - Start).GetSafeNormal() * 2.0f;
	const auto IsTargetHit = [Target](const FHitResult& Hit)
	{
		const AExplosiveProp* Explosive = Cast<AExplosiveProp>(Hit.GetActor());
		return Hit.GetActor() == Target || (Explosive && Explosive->GetOwner() == Target);
	};
	// 카메라 시야와 실제 탄환 채널을 모두 확인한다. 보이는 적이라도 총구에서 막히면 제외한다.
	FHitResult VisibilityHit;
	if (GetWorld()->LineTraceSingleByChannel(VisibilityHit, Start, End, ECC_Visibility, Params)
		&& !IsTargetHit(VisibilityHit)) return false;
	FHitResult BodyHit;
	return GetWorld()->LineTraceSingleByChannel(BodyHit, Start, End, ECC_PhysicsBody, Params)
		&& IsTargetHit(BodyHit);
}

bool ARangedWeaponBase::IsDirectCoreAim(const FVector& ViewLocation, const FVector& ViewDirection,
	const FCollisionQueryParams& Params) const
{
	FHitResult FirstHit;
	if (!GetWorld()->LineTraceSingleByChannel(FirstHit, ViewLocation,
		ViewLocation + ViewDirection * EffectiveRange, ECC_PhysicsBody, Params)) return false;
	const AEnemyBase* Enemy = Cast<AEnemyBase>(FirstHit.GetActor());
	if (!Enemy)
	{
		const AExplosiveProp* Explosive = Cast<AExplosiveProp>(FirstHit.GetActor());
		return Explosive && Explosive->IsMountedOnSelfDestructDrone();
	}
	if (Enemy->GetWeakPointDamageMultiplier(FirstHit.GetComponent()) > 1.0f) return true;
	if (!Enemy->HasCoreWeakPoint()) return false;

	// 몸통 Physics Asset 안에 겹친 코어도 직접 조준할 수 있다.
	// 첫 충돌로 확정한 적만 검사하고 사거리 밖으로는 프로브를 연장하지 않는다.
	FCollisionQueryParams ProbeParams = Params;
	ProbeParams.AddIgnoredComponent(Enemy->GetMesh());
	TArray<FHitResult> CoreHits;
	const float ProbeDistance = FMath::Min(FirstHit.Distance + 1000.0f, EffectiveRange);
	GetWorld()->LineTraceMultiByChannel(CoreHits, ViewLocation,
		ViewLocation + ViewDirection * ProbeDistance, ECC_PhysicsBody, ProbeParams);
	for (const FHitResult& CoreHit : CoreHits)
	{
		if (CoreHit.GetActor() == Enemy && Enemy->GetWeakPointDamageMultiplier(CoreHit.GetComponent()) > 1.0f)
		{
			return true;
		}
	}
	return false;
}

AEnemyBase* ARangedWeaponBase::SelectAutoAimTarget(const AShooterCharacter* Shooter,
	const FVector& ViewLocation, const FRotator& ViewRotation, const FVector& ShotStart,
	const FCollisionQueryParams& Params)
{
	float HorizontalFOV = 0.0f;
	float AspectRatio = 0.0f;
	UEnemyRoomSubsystem* Registry = AutoAimEnemyRegistry.Get();
	if (!Registry || !Shooter->GetAutoAimProjection(HorizontalFOV, AspectRatio)) return nullptr;
	Registry->GetAutoAimCandidates(AutoAimCandidateBuffer);
	struct FScoredTarget
	{
		AEnemyBase* Enemy;
		float ScreenDistanceSquared;
	};
	TArray<FScoredTarget, TInlineAllocator<32>> Candidates;
	for (AEnemyBase* Enemy : AutoAimCandidateBuffer)
	{
		const FVector BodyPoint = Enemy->GetAutoAimBodyLocation();
		if (FVector::DistSquared(ShotStart, BodyPoint) > FMath::Square(EffectiveRange)) continue;
		float ScreenDistanceSquared = 0.0f;
		if (OutlierAutoAim::TryGetScreenDistanceSquared(ViewRotation.UnrotateVector(BodyPoint - ViewLocation),
			HorizontalFOV, AspectRatio, Shooter->GetAutoAimDiameterWidthRatio(), ScreenDistanceSquared))
		{
			Candidates.Add({Enemy, ScreenDistanceSquared});
		}
	}
	Candidates.Sort([](const FScoredTarget& A, const FScoredTarget& B)
	{
		return A.ScreenDistanceSquared == B.ScreenDistanceSquared
			? A.Enemy->GetUniqueID() < B.Enemy->GetUniqueID()
			: A.ScreenDistanceSquared < B.ScreenDistanceSquared;
	});
	// 가까운 후보부터 경로를 확인하고, 가려진 후보는 건너뛴다.
	for (const FScoredTarget& Candidate : Candidates)
	{
		if (HasOpenBodyPath(Candidate.Enemy, ViewLocation, Params)
			&& (ShotStart.Equals(ViewLocation) || HasOpenBodyPath(Candidate.Enemy, ShotStart, Params)))
		{
			return Candidate.Enemy;
		}
	}
	return nullptr;
}

void ARangedWeaponBase::ApplyOwnerDamageModifiers(FOutlierDamageRequest& Request) const
{
	FWeaponDamageModifiers Modifiers;
	const IWeaponDamageModifierProvider* Provider = Cast<IWeaponDamageModifierProvider>(WeaponOwner);
	if (Provider) Provider->GetWeaponDamageModifiers(Modifiers);
	const float Multiplier = FMath::IsFinite(Modifiers.StunMultiplier) ? FMath::Max(0.0f, Modifiers.StunMultiplier) : 1.0f;
	Request.StunDurationSeconds *= Multiplier;
	const float DamageMultiplier = FMath::IsFinite(Modifiers.DamageMultiplier)
		? FMath::Max(0.0f, Modifiers.DamageMultiplier) : 1.0f;
	Request.DamageAmount *= DamageMultiplier;
}

bool ARangedWeaponBase::ResolveShotTransform(FName FiredMuzzleSocketName, FTransform& OutTransform) const
{
	if (!WeaponOwner || !WeaponOwner->GetController()) return false;
	if (const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner); Shooter && UsesShooterWallShot())
	{
		if (Shooter->TryGetWallShotTransform(OutTransform)) return true;
		// 에셋 누락 시에도 허용된 발사는 유지한다. fallback 역시 아래 서버 차폐 검사를 거친다.
		if (!bWarnedShotFallback)
		{
			UE_LOG(LogTemp, Warning, TEXT("[WallShot] Weapon=%s has no valid shot pose; using guarded viewpoint fallback"), *GetName());
			bWarnedShotFallback = true;
		}
		OutTransform = Shooter->GetWallShotViewTransform();
		return !OutTransform.ContainsNaN() && OutTransform.GetRotation().IsNormalized();
	}
	if (const APartnerCharacter* Partner = Cast<APartnerCharacter>(WeaponOwner))
	{
		const FName Socket = Partner->GetWeaponMuzzleSocketName(false);
		if (ThirdPersonWeaponMesh && ThirdPersonWeaponMesh->DoesSocketExist(Socket))
		{
			OutTransform = ThirdPersonWeaponMesh->GetSocketTransform(Socket, RTS_World);
			return !OutTransform.ContainsNaN();
		}
	}
	FVector ViewLocation;
	FRotator ViewRotation;
	WeaponOwner->GetController()->GetPlayerViewPoint(ViewLocation, ViewRotation);
	if (const AAutoTurret* Turret = Cast<AAutoTurret>(WeaponOwner);
		Turret && !Turret->IsEnemyPossessed() && !FiredMuzzleSocketName.IsNone())
	{
		// 일반 터렛도 각 탄의 원점은 실제 총구다. 조준 방향은 기존 헤드 회전 결과를 유지한다.
		const IWeaponMuzzleProvider* Provider = Cast<IWeaponMuzzleProvider>(WeaponOwner);
		const USkeletalMeshComponent* Mesh = Provider ? Provider->GetWeaponMuzzleComponent(false) : nullptr;
		if (!Mesh || !Mesh->DoesSocketExist(FiredMuzzleSocketName)) return false;
		ViewLocation = Mesh->GetSocketLocation(FiredMuzzleSocketName);
		OutTransform = FTransform(ViewRotation, ViewLocation);
		return !OutTransform.ContainsNaN();
	}
	if (const AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner))
	{
		// 사거리/사선 검사와 실제 발사는 이 경로를 공유한다. AI 조준이 고른 원점을 그대로 사용한다.
		ViewLocation = Enemy->GetCombatShotOrigin();
	}
	OutTransform = FTransform(ViewRotation, ViewLocation);
	return !OutTransform.ContainsNaN();
}

bool ARangedWeaponBase::FireShotFromMuzzle(FName FiredMuzzleSocketName, bool bPlayShotSound,
	const TSharedPtr<FOutlierStealthSession>& StealthSession)
{
	if (Cast<APartnerCharacter>(WeaponOwner))
	{
		OUTLIER_LOG(Weapon,
			LogTemp,
			Log,
			TEXT("[PartnerWeaponVFX][FireShot] Weapon=%s Authority=%d Owner=%s Controller=%s"),
			*GetNameSafe(this),
			HasAuthority() ? 1 : 0,
			*GetNameSafe(WeaponOwner),
			*GetNameSafe(WeaponOwner ? WeaponOwner->GetInstigatorController() : nullptr));
	}

	if (!HasAuthority())
	{
		return false;
	}

	if (!WeaponOwner)
	{
		return false;
	}

	ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	if (!OwnerCharacter)
	{
		return false;
	}

	if (!OwnerCharacter->GetController())
	{
		return false;
	}

	const APartnerCharacter* Partner = Cast<APartnerCharacter>(OwnerCharacter);
	const bool bPartnerPistol = Partner && GetWeaponType() == EWeaponType::Pistol;
	const bool bPartnerViewShot = Partner && (bPartnerPistol || IsA<ALaserWeapon>());
	const ARangedWeaponBase* PartnerPistol = nullptr;
	FVector PartnerMuzzleLocation = FVector::ZeroVector;
	FVector CameraLocation;
	FRotator CameraRotation;
	FTransform ShotTransform;
	if (bPartnerViewShot)
	{
		PartnerPistol = Cast<ARangedWeaponBase>(Partner->GetCurrentWeapon());
		const USkeletalMeshComponent* MuzzleMesh = PartnerPistol ? PartnerPistol->GetThirdPersonWeaponMesh() : nullptr;
		const UCameraComponent* Camera = Partner->GetFirstPersonCameraComponent();
		const bool bActiveWeapon = bPartnerPistol ? PartnerPistol == this : Partner->GetLaserWeapon() == this;
		if (!bActiveWeapon || Partner->GetController()->GetPawn() != Partner
			|| !IsValid(Camera) || !IsValid(PartnerPistol) || !PartnerPistol->IsEquipped()
			|| PartnerPistol->GetWeaponType() != EWeaponType::Pistol || !IsValid(MuzzleMesh)
			|| !MuzzleMesh->GetSkeletalMeshAsset() || !MuzzleMesh->GetSocketByName(PartnerPistol->GetMuzzleSocketName()))
		{
			return false;
		}

		// 서버의 카메라 기준점과 조준 회전으로 탄도를 한 번 결정한다. 3인칭 총구는 차폐 검사에 사용한다.
		CameraLocation = Camera->GetComponentLocation();
		const FRotator Aim = Partner->GetController()->GetControlRotation();
		CameraRotation = FRotator(Aim.Pitch, Aim.Yaw, 0.0f);
		PartnerMuzzleLocation = MuzzleMesh->GetSocketLocation(PartnerPistol->GetMuzzleSocketName());
		ShotTransform = FTransform(CameraRotation, CameraLocation);
		if (CameraRotation.ContainsNaN() || ShotTransform.ContainsNaN() || PartnerMuzzleLocation.ContainsNaN())
		{
			return false;
		}
	}
	else
	{
		OwnerCharacter->GetController()->GetPlayerViewPoint(CameraLocation, CameraRotation);
		if (!ResolveShotTransform(FiredMuzzleSocketName, ShotTransform))
		{
			return false;
		}
	}
	TSharedPtr<FOutlierStealthSession> ShotStealthSession = StealthSession;
	if (FireMode == EWeaponFireMode::Charge)
	{
		if (!IsAttackChargeReady(RequestedAttackChargeId) || !CanAttack())
		{
			return false;
		}
		// 총구와 발사 제한을 모두 확인한 뒤, 피해나 콜백이 발생하기 전에 한 발을 소비한다.
		LastFiredAttackChargeId = ActiveAttackChargeId;
		ActiveAttackChargeId = 0;
		GetWorld()->GetTimerManager().ClearTimer(AttackChargeExpirationTimer);
		ShotStealthSession = BeginStealthAttack();
		ConsumeAmmo();
		if (AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner))
		{
			Enemy->NotifyTargetAttackShotConsumed();
		}
	}
	else if (bPartnerViewShot)
	{
		// 필수 시점과 총구가 유효할 때만 권총 발사를 소비한다. 벽에 막힌 탄도 정상 발사다.
		ShotStealthSession = BeginStealthAttack();
		ConsumeAmmo();
	}
	FVector Start = ShotTransform.GetLocation();
	FVector BaseDirection = ShotTransform.GetUnitAxis(EAxis::X);
	FCollisionQueryParams Params;
	AddWeaponTraceIgnoredActors(Params);
	if (PartnerPistol)
	{
		Params.AddIgnoredActor(PartnerPistol);
		Params.AddIgnoredActor(Partner->GetLaserWeapon());
	}
	Params.bReturnPhysicalMaterial = true;
	const AShooterCharacter* AutoAimShooter = Cast<AShooterCharacter>(OwnerCharacter);
	const bool bShooterWallShot = AutoAimShooter && UsesShooterWallShot();
	if (bShooterWallShot)
	{
		// 자동조준의 시야도 서버가 해결한 Lean/조준을 사용한다. 클라이언트 카메라 좌표를 판정 근거로 받지 않는다.
		const FTransform View = AutoAimShooter->GetWallShotViewTransform();
		CameraLocation = View.GetLocation();
		CameraRotation = View.Rotator();
	}
	const bool bWallAvoiding = bShooterWallShot && AutoAimShooter->GetWeaponWallAvoidanceState().GetShotBlendAlpha() > 0.0f;
	const bool bAutoAimActive = !bWallAvoiding && IsWeaponOvercharged() && AutoAimShooter && AutoAimShooter->IsAutoAimEnabled();
	const bool bDirectCoreAim = bAutoAimActive
		&& IsDirectCoreAim(CameraLocation, CameraRotation.Vector(), Params);
	// 1. 코어를 직접 조준하면 수동 조준 방향을 유지한다.
	// 그 외에는 매 발사마다 가장 가까운 적을 골라 몸통 방향으로 보정한다.
	AEnemyBase* AutoAimTarget = bAutoAimActive && !bDirectCoreAim
		? SelectAutoAimTarget(AutoAimShooter, CameraLocation, CameraRotation, Start, Params) : nullptr;
	if (AutoAimTarget)
	{
		BaseDirection = (AutoAimTarget->GetAutoAimBodyLocation() - Start).GetSafeNormal();
	}
	const float ShotSpreadDegrees = FMath::Max(GetCurrentSpread(), 0.0f);
	FVector ShotDirection = ShotSpreadDegrees > KINDA_SMALL_NUMBER
		? FMath::VRandCone(BaseDirection, FMath::DegreesToRadians(ShotSpreadDegrees)).GetSafeNormal()
		: BaseDirection;
	LastShotBaseDirection = BaseDirection;
	LastShotDirection = ShotDirection;
	LastShotSpreadDegrees = ShotSpreadDegrees;
	bHasLastShotDirection = true;
	FVector End = Start + (ShotDirection * EffectiveRange);

	FHitResult Hit;

	bool bOccluded = bShooterWallShot && ResolveShooterOcclusion(
		AutoAimShooter->GetWallShotViewTransform().GetLocation(), Start, Params, Hit);
	// 총구 앞 차폐가 확정되면 그 표면으로 종료한다. 발사 비용/반동 흐름은 정상 사격과 같다.
	bool bHit = bOccluded;
	if (bOccluded) Start = Hit.bStartPenetrating ? Hit.Location : AutoAimShooter->GetWallShotViewTransform().GetLocation();
	bool bPartnerEnvironmentHit = false;
	if (bPartnerViewShot)
	{
		bHit = TracePartnerViewShot(GetWorld(), Start, End, PartnerMuzzleLocation, Params,
			Hit, bOccluded, bPartnerEnvironmentHit);
	}
	else if (!bOccluded)
	{
		bHit = bShooterWallShot ? TraceShooterShot(Start, End, Params, Hit)
			: GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_PhysicsBody, Params);
	}
	const AEnemyBase* AttackingEnemy = Cast<AEnemyBase>(WeaponOwner);
	const bool bTargetAttemptShot = AttackingEnemy && AttackingEnemy->IsTargetAttemptActive();
	if (bTargetAttemptShot)
	{
		// 자격 검사에서 환경을 건너뛴 것과 실제 탄환을 분리한다.
		// 실제 산포 방향에서 Visibility 전용 벽도 가장 가까운 충돌로 종료한다.
		FCollisionQueryParams EnvironmentParams = Params;
		bool bEnvironmentResolved = false;
		for (int32 Check = 0; Check < 16; ++Check)
		{
			FHitResult EnvironmentHit;
			if (!GetWorld()->LineTraceSingleByChannel(EnvironmentHit, Start, bHit ? Hit.ImpactPoint : End,
				ECC_Visibility, EnvironmentParams))
			{
				bEnvironmentResolved = true;
				break;
			}
			if (!Cast<ACharacter>(EnvironmentHit.GetActor()))
			{
				Hit = EnvironmentHit;
				bHit = true;
				bEnvironmentResolved = true;
				break;
			}
			EnvironmentParams.AddIgnoredActor(EnvironmentHit.GetActor());
		}
		if (!bEnvironmentResolved)
		{
			// 산포 후 경로를 끝까지 확인하지 못하면 장애물을 관통하는 피해를 만들지 않는다.
			return false;
		}
	}

	FHitResult SpreadVisibilityHit;
	const bool bSpreadPathBlocked = AutoAimTarget && bHit && Hit.GetActor() == AutoAimTarget
		&& GetWorld()->LineTraceSingleByChannel(SpreadVisibilityHit, Start, Hit.ImpactPoint, ECC_Visibility, Params)
		&& SpreadVisibilityHit.GetActor() != AutoAimTarget;
	if (!bOccluded && AutoAimTarget && (!bHit || Hit.GetActor() != AutoAimTarget || bSpreadPathBlocked))
	{
		// 2. 탄퍼짐 때문에 선택한 적을 빗나가면, 후보 선정 때 확인한 몸통 경로로 다시 보정한다.
		ShotDirection = BaseDirection;
		End = Start + ShotDirection * EffectiveRange;
		bHit = bShooterWallShot ? TraceShooterShot(Start, End, Params, Hit)
			: GetWorld()->LineTraceSingleByChannel(Hit, Start, End, ECC_PhysicsBody, Params);
		LastShotDirection = ShotDirection;
	}
	//DrawDebugLine(
	//	GetWorld(),
	//	Start,
	//	End,
	//	FColor::Red,
	//	false,   // PersistentLines
	//	3.0f,    // LifeTime
	//	0,       // DepthPriority
	//	1.0f     // Thickness
	//);

	if (bHit)
	{
		AActor* HitActor = Hit.GetActor();
		const float HitDistance = FVector::Distance(Start, Hit.ImpactPoint);
		const float DamageToApply = GetDamageAtDistance(HitDistance);
		FHitResult ResolvedDamageHit = Hit;
		bool bShouldNotifyAttackSign = false;
		bool bIsWeakPointHit = false;

		// 3. 최종 탄 경로가 맞힌 부위로 피해와 치명타 표시를 결정한다.
		// 몸통을 겨냥한 보정탄도 코어에 맞았다면 약점 피해를 적용한다.
		if (AEnemyBase* HitEnemy = Cast<AEnemyBase>(HitActor))
		{
			bShouldNotifyAttackSign = true;
			// 몸통 충돌체 안쪽에 겹친 코어를 놓치지 않도록 같은 탄 경로를 한 번 더 검사한다.
			// 이때 몸통 Mesh만 무시하며, 최초로 맞힌 적의 약점만 피해 판정에 반영한다.
			if (!bOccluded && HitEnemy->HasCoreWeakPoint())
			{
				constexpr float CoreProbeExtraDistance = 1000.0f;
				const float ProbeDistance = HitDistance + CoreProbeExtraDistance;
				FVector ProbeEnd = Start + ShotDirection * (bPartnerViewShot ? FMath::Min(ProbeDistance, EffectiveRange) : ProbeDistance);

				FCollisionQueryParams CoreProbeParams = Params;
				CoreProbeParams.AddIgnoredComponent(HitEnemy->GetMesh());
				FHitResult CoreEnvironment;
				if ((bShooterWallShot || bPartnerViewShot) && TraceShotEnvironment(GetWorld(), Start, ProbeEnd,
					CoreProbeParams, CoreEnvironment, false, ECC_Visibility, bPartnerViewShot))
				{
					// 약점 보완도 환경 차폐를 넘어서 같은 적의 뒤쪽 부위를 고르지 않는다.
					ProbeEnd = CoreEnvironment.ImpactPoint;
				}

				TArray<FHitResult> BoneHitResults;
				GetWorld()->LineTraceMultiByChannel(BoneHitResults, Start, ProbeEnd, ECC_PhysicsBody, CoreProbeParams);

				float BestWeakPointMultiplier = HitEnemy->GetWeakPointDamageMultiplier(Hit.GetComponent());
				for (const FHitResult& BodyHit : BoneHitResults)
				{
					if (BodyHit.GetActor() == HitEnemy)
					{
						const float CandidateMultiplier = HitEnemy->GetWeakPointDamageMultiplier(BodyHit.GetComponent());
						if (CandidateMultiplier > BestWeakPointMultiplier)
						{
							if (bPartnerViewShot && TracePartnerClearance(GetWorld(), PartnerMuzzleLocation,
								BodyHit.ImpactPoint, Params, CoreEnvironment))
							{
								continue;
							}
							BestWeakPointMultiplier = CandidateMultiplier;
							ResolvedDamageHit = BodyHit;
						}
					}
				}

				bIsWeakPointHit = BestWeakPointMultiplier > 1.0f;
			}
			
			

		}

		else if (AExplosiveProp* HitExplosive = Cast<AExplosiveProp>(HitActor))
		{
			// 맵 배치 폭발물은 일반 피격이고, 자폭드론 부착 폭발물만 코어와 같은 약점으로 표시한다.
			bShouldNotifyAttackSign = true;
			bIsWeakPointHit = HitExplosive->IsMountedOnSelfDestructDrone();
		}

		// Visibility만 막는 환경은 표면 효과만 낸다. 피해 채널이 Ignore인 약점/폭발물에
		// 환경 보완 검사로 새 피해 경로를 열지 않는다.
		const bool bDamageChannelBlocked = (!bShooterWallShot && !bTargetAttemptShot) || (Hit.GetComponent()
			&& Hit.GetComponent()->GetCollisionResponseToChannel(ECC_PhysicsBody) == ECR_Block);
		if (HitActor && bDamageChannelBlocked && !bPartnerEnvironmentHit)
		{
			FOutlierDamageRequest DamageRequest;
			DamageRequest.DamageAmount = DamageToApply;
			DamageRequest.DamageTag = OutlierGameplayTags::Damage::Ranged();
			DamageRequest.AdaptationDamageCategory = ResolveAdaptationDamageCategory(
				OwnerCharacter,
				*this);
			// 서버 명중 판정에 사용한 유효 사거리가 피해와 스턴에 공통으로 적용된다.
			DamageRequest.StunDurationSeconds = StunDurationSeconds;
			DamageRequest.HitResult = ResolvedDamageHit;
			DamageRequest.DamageOrigin = Start;
			DamageRequest.bHasDamageOrigin = true;
			DamageRequest.EventInstigator = OwnerCharacter->GetController();
			DamageRequest.DamageCauser = this;
			DamageRequest.StealthSession = ShotStealthSession;
			ApplyOwnerDamageModifiers(DamageRequest);
			const float AppliedDamage = OutlierDamage::Apply(HitActor, DamageRequest);
			// 잔해/무적 대상에 충돌한 것만으로 명중 UI를 보내지 않는다. 치명타격도 적용된 피해로 판정한다.
			if (bShouldNotifyAttackSign && AppliedDamage > 0.0f)
			{
				ClientNotifyAttackSign(bIsWeakPointHit);
			}
		}
	}
	{
		AActor* HitActor = Hit.GetActor();
		const FVector TraceEndPoint = bHit ? Hit.ImpactPoint : End;
		const FVector ImpactNormal = bHit ? Hit.ImpactNormal : -ShotDirection;
		// 실제 탄도 Hit는 유지하고, 한 번 조회한 표면을 타격음과 FX에 함께 전달한다.
		const uint8 ImpactSurface = bHit ? ResolveSurfaceImpact(Hit) : static_cast<uint8>(SurfaceType_Default);
		if (bHit)
		{
			// 약점 보완 Hit가 아닌 실제 탄도 충돌 결과로 표면 연출을 결정한다.
			// Player의 총탄 Hit 태그는 적을 제외한 환경용이다. 적은 자체 피격음 경로를 유지한다.
			PlaySurfaceImpactSound(Hit, ImpactSurface, WeaponOwner && WeaponOwner->IsPlayerControlled()
				&& !Cast<AEnemyBase>(HitActor));
		}
		OnHitscanShotResolved(Start, TraceEndPoint, ImpactNormal, bHit, FiredMuzzleSocketName);
		FWeaponShotSnapshot Shot;
		Shot.ShotId = ++NextShotId;
		Shot.EquipmentRevision = bShooterWallShot ? AutoAimShooter->GetWallShotEquipmentRevision() : 0;
		Shot.ServerTime = GetWorld()->GetTimeSeconds();
		Shot.Shooter = OwnerCharacter;
		Shot.Start = Start;
		Shot.BaseDirection = BaseDirection;
		Shot.Direction = ShotDirection;
		Shot.End = TraceEndPoint;
		Shot.ImpactNormal = ImpactNormal;
		Shot.HitActor = HitActor;
		Shot.MuzzleSocket = FiredMuzzleSocketName;
		Shot.NormalizedShotDirection = GetNormalizedLastShotDirection();
		Shot.bHasImpact = bHit;
		Shot.bShooterWallShot = bShooterWallShot;
		Shot.bOccluded = bOccluded;
		Shot.bStartPenetrating = Hit.bStartPenetrating;
		Shot.Surface = ImpactSurface;
		Shot.ImpactContext = ImpactAudioContextTag;
		LastResolvedShot = Shot;
		if (bShooterWallShot && CVarWallShotDiagnostics.GetValueOnGameThread())
		{
			UE_LOG(LogTemp, Display, TEXT("[WallShot][Server] Weapon=%s Shot=%u Equip=%u Time=%.3f Alpha=%.6f Start=%s Base=%s Direction=%s End=%s Hit=%s/%s Occluded=%d InitialOverlap=%d"),
				*GetName(), Shot.ShotId, Shot.EquipmentRevision, Shot.ServerTime,
				AutoAimShooter->GetWeaponWallAvoidanceState().GetShotBlendAlpha(), *Start.ToString(),
				*BaseDirection.ToString(), *ShotDirection.ToString(), *TraceEndPoint.ToString(),
				*GetNameSafe(HitActor), *GetNameSafe(Hit.GetComponent()), bOccluded, Hit.bStartPenetrating);
		}
#if !UE_BUILD_SHIPPING
		if (WallShotProbe::Observed().IsBound())
		{
			WallShotProbe::Observed().Broadcast({this, false, Start, BaseDirection,
				ShotDirection, TraceEndPoint, FiredMuzzleSocketName, bHit,
				GetPathNameSafe(Hit.GetActor()), GetPathNameSafe(Hit.GetComponent()), bool(Hit.bStartPenetrating),
				Shot.ShotId, Shot.EquipmentRevision, Shot.ServerTime, bOccluded});
		}
#endif
		if (ShouldPlayDefaultFireFX()) MulticastPlayFireFX(Shot);

		// Weapon fire uses the shared tag-driven world-audio path. The server resolves
		// the weighted variant once and delivers it to relevant clients, so enemy,
		// partner, and possessed-enemy weapons all follow the same network behavior.
		const AAutoTurret* Turret = Cast<AAutoTurret>(WeaponOwner);
		const FGameplayTag TurretAttackContext = Turret ? Turret->GetAttackAudioContext() : FGameplayTag();
		// The laser turret sniper task already plays its own authored attack sound.
		const bool bTurretTaskPlaysAttackSound = TurretAttackContext.IsValid() && IsA<ALaserWeapon>();
		const FGameplayTag ShotAudioContext = WeaponAudioContextTag.IsValid() || bTurretTaskPlaysAttackSound
			? WeaponAudioContextTag : TurretAttackContext;
		if (bPlayShotSound && ShotAudioContext.IsValid() && CachedAudioSubsystem)
		{
			FOutlierAudioPlayRequest AudioRequest;
			AudioRequest.EventTag = FGameplayTag::RequestGameplayTag(
				FName(TEXT("Audio.Type.Weapon")));
			AudioRequest.ContextTags.AddTag(ShotAudioContext);
			// Use the owning character for relevancy. Spawned enemy/partner weapon
			// actors can be attached and independently culled even while their owner
			// is relevant to the listener. The explicit location remains the muzzle.
			AudioRequest.EmitterActor = WeaponOwner.Get();
			if (!AudioRequest.EmitterActor)
			{
				AudioRequest.EmitterActor = this;
			}

			if (bShooterWallShot)
			{
				AudioRequest.Location = Start;
			}
			else
			{
				TArray<FTransform> AudioMuzzleTransforms;
				ResolveMuzzleTransforms(false, FiredMuzzleSocketName, AudioMuzzleTransforms);
				AudioRequest.Location = AudioMuzzleTransforms.IsEmpty()
					? GetActorLocation() : AudioMuzzleTransforms[0].GetLocation();
			}
			AudioRequest.bHasLocation = true;
			const bool bAudioAccepted =
				CachedAudioSubsystem->PlayRelevantAtLocationFromServer(AudioRequest);
			if (!bAudioAccepted)
			{
				UE_LOG(
					LogOutlier,
					Warning,
					TEXT("[WeaponAudio] Request rejected. Weapon='%s' Owner='%s' Context='%s' Location=%s"),
					*GetNameSafe(this),
					*GetNameSafe(WeaponOwner),
					*ShotAudioContext.ToString(),
					*AudioRequest.Location.ToCompactString());
			}
		}
		else if (bPlayShotSound && !ShotAudioContext.IsValid() && !bTurretTaskPlaysAttackSound
			&& !bReportedMissingWeaponAudioContext)
		{
			bReportedMissingWeaponAudioContext = true;
			UE_LOG(LogOutlier, Warning,
				TEXT("[WeaponAudio] Missing WeaponAudioContextTag. Weapon='%s' Class='%s' Owner='%s'"),
				*GetNameSafe(this), *GetNameSafe(GetClass()), *GetNameSafe(WeaponOwner));
		}
	}

	if (bReportArenaWideNoise)
	{
		if (AEnemyBase* Enemy = Cast<AEnemyBase>(OwnerCharacter))
		{
			if (Enemy->IsEnemyPossessed())
			{
				ReportArenaWideNoise(OwnerCharacter);
			}
		}
		else
		{
			// Shooter 라이플
			ReportArenaWideNoise(OwnerCharacter);
		}
	}

	FColor LineColor = bHit ? FColor::Green : FColor::Red;

	/*DrawDebugLine(
		GetWorld(),
		Start,
		End,
		LineColor,
		false,
		3.0f,
		0,
		1.0f
	);*/
	return true;
}

// 서버에서 연사 누적 반동을 확정하고 소유 플레이어에게 짧은 화면 피드백을 전달한다.
void ARangedWeaponBase::ApplyRecoil()
{
	LastCalculatedControlRecoil = FVector2D::ZeroVector;
	LastWeaponCameraShakeScale = 0.0f;
	LastWeaponCameraShakeDuration = 0.0f;
	if (IsWeaponOvercharged())
	{
		return;
	}

	ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	if (!HasAuthority()
		|| !OwnerCharacter
		|| !OwnerCharacter->IsPlayerControlled()
		|| !bHasActiveRecoilProfile
		|| RecoilMultiplier <= 0.0f)
	{
		return;
	}

	const float UpgradeRecoilMultiplier = GetUpgradeRecoilMultiplier();
	++RecoilShotSequence;
	LastCalculatedControlRecoil = OutlierWeaponRecoil::CalculateControlRecoil(
		ActiveRecoilProfile,
		RecoilMultiplier,
		RecoilShotSequence,
		RecoilRuntimeState,
		UpgradeRecoilMultiplier);
	LastWeaponCameraShakeScale = FMath::Max(ActiveRecoilProfile.CameraShakeScale, 0.0f) * UpgradeRecoilMultiplier;
	LastWeaponCameraShakeDuration = FMath::Max(ActiveRecoilProfile.CameraShakeDuration, 0.0f);

	const float ResetDelay = FMath::Max(ActiveRecoilProfile.RecoilResetDelay, 0.0f);
	if (ResetDelay <= 0.0f)
	{
		ResetRecoilRuntimeState();
	}
	else if (GetWorld())
	{
		GetWorld()->GetTimerManager().SetTimer(
			RecoilResetTimerHandle,
			this,
			&ARangedWeaponBase::ResetRecoilRuntimeState,
			ResetDelay,
			false);
	}

	if (OwnerCharacter->IsLocallyControlled())
	{
		ApplyLocalRecoilPresentation(
			GetNormalizedLastShotDirection(),
			LastCalculatedControlRecoil,
			ActiveRecoilProfile.ControlKickInterpSpeed,
			LastWeaponCameraShakeScale,
			LastWeaponCameraShakeDuration);
	}
	else
	{
		// 원격 소유자의 다음 서버 발사도 반동 방향을 사용하도록 권한 ControlRotation을 먼저 갱신한다.
		ApplyAuthoritativeControlRecoil(LastCalculatedControlRecoil);
	}
}

FVector2D ARangedWeaponBase::GetNormalizedLastShotDirection() const
{
	if (!bHasLastShotDirection)
	{
		return FVector2D::ZeroVector;
	}

	const FRotator BaseRotation = LastShotBaseDirection.Rotation();
	const FRotator ShotRotation = LastShotDirection.Rotation();
	const float NormalizationSpread = FMath::Max(LastShotSpreadDegrees, 0.01f);

	return FVector2D(
		FMath::Clamp(FMath::FindDeltaAngleDegrees(BaseRotation.Yaw, ShotRotation.Yaw) / NormalizationSpread, -1.0f, 1.0f),
		FMath::Clamp(FMath::FindDeltaAngleDegrees(BaseRotation.Pitch, ShotRotation.Pitch) / NormalizationSpread, -1.0f, 1.0f)
	);
}

void ARangedWeaponBase::ApplyLocalRecoilPresentation(
	const FVector2D& NormalizedShotDirection,
	const FVector2D& ControlRecoilDelta,
	float ControlKickInterpSpeed,
	float CameraShakeScale,
	float CameraShakeDuration)
{
	ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	if (!OwnerCharacter || !OwnerCharacter->IsLocallyControlled())
	{
		return;
	}

	// 조준 반동과 카메라 흔들림은 서버에서 배율 적용이 끝난 값이다. 여기서 다시 곱하지 않는다.
	QueueLocalControlRecoil(ControlRecoilDelta, ControlKickInterpSpeed);

	if (APlayerController* PlayerController = Cast<APlayerController>(OwnerCharacter->GetController()))
	{
		if (AFirstPersonPlayerCameraManager* CameraManager =
			Cast<AFirstPersonPlayerCameraManager>(PlayerController->PlayerCameraManager))
		{
			CameraManager->PlayWeaponCameraShake(
				CameraShakeScale,
				CameraShakeDuration,
				OwnerCharacter);
		}
	}

	AShooterCharacter* Shooter = Cast<AShooterCharacter>(OwnerCharacter);
	if (!Shooter)
	{
		return;
	}

	USkeletalMeshComponent* FirstPersonMesh = Shooter->GetFirstPersonMesh();
	if (!FirstPersonMesh)
	{
		return;
	}

	UShooterFirstPersonAnimInstance* FPAnim =
		Cast<UShooterFirstPersonAnimInstance>(FirstPersonMesh->GetAnimInstance());

	if (FPAnim)
	{
		FPAnim->AddViewModelRecoil(
			RecoilMultiplier * GetFirstPersonProceduralRecoilMultiplier(),
			NormalizedShotDirection,
			GetUpgradeRecoilMultiplier()
		);
	}
}

void ARangedWeaponBase::ApplyAuthoritativeControlRecoil(const FVector2D& ControlRecoilDelta)
{
	ApplyControlRotationDelta(ControlRecoilDelta);
}

void ARangedWeaponBase::QueueLocalControlRecoil(
	const FVector2D& ControlRecoilDelta,
	float ControlKickInterpSpeed)
{
	if (ControlRecoilDelta.IsNearlyZero())
	{
		return;
	}

	PendingLocalControlRecoil += ControlRecoilDelta;
	LocalControlKickInterpSpeed = FMath::Max(ControlKickInterpSpeed, 1.0f);
	LocalControlKickElapsedTime = 0.0f;

	// 첫 프레임에 대부분을 반영하고 남은 값만 짧은 활성 Timer로 마무리한다.
	HandleLocalControlKick();
	if (!PendingLocalControlRecoil.IsNearlyZero() && GetWorld())
	{
		GetWorld()->GetTimerManager().SetTimer(
			LocalControlKickTimerHandle,
			this,
			&ARangedWeaponBase::HandleLocalControlKick,
			ControlKickTimerInterval,
			true);
	}
}

void ARangedWeaponBase::HandleLocalControlKick()
{
	ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	if (!OwnerCharacter || !OwnerCharacter->IsLocallyControlled() || PendingLocalControlRecoil.IsNearlyZero())
	{
		if (GetWorld())
		{
			GetWorld()->GetTimerManager().ClearTimer(LocalControlKickTimerHandle);
		}
		PendingLocalControlRecoil = FVector2D::ZeroVector;
		return;
	}

	LocalControlKickElapsedTime += ControlKickTimerInterval;
	const float StepAlpha = 1.0f - FMath::Exp(-LocalControlKickInterpSpeed * ControlKickTimerInterval);
	FVector2D AppliedDelta = PendingLocalControlRecoil * StepAlpha;
	if (LocalControlKickElapsedTime >= MaxControlKickDurationSeconds
		|| PendingLocalControlRecoil.SizeSquared() <= FMath::Square(0.001f))
	{
		AppliedDelta = PendingLocalControlRecoil;
	}

	ApplyControlRotationDelta(AppliedDelta);
	PendingLocalControlRecoil -= AppliedDelta;

	if (PendingLocalControlRecoil.IsNearlyZero(0.001f) && GetWorld())
	{
		PendingLocalControlRecoil = FVector2D::ZeroVector;
		GetWorld()->GetTimerManager().ClearTimer(LocalControlKickTimerHandle);
	}
}

void ARangedWeaponBase::ApplyControlRotationDelta(const FVector2D& ControlRecoilDelta) const
{
	const ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	AController* OwnerController = OwnerCharacter ? OwnerCharacter->GetController() : nullptr;
	if (!OwnerController || ControlRecoilDelta.IsNearlyZero())
	{
		return;
	}

	FRotator ControlRotation = OwnerController->GetControlRotation();
	ControlRotation.Pitch = FMath::ClampAngle(
		ControlRotation.Pitch + ControlRecoilDelta.X,
		-89.0f,
		89.0f);
	ControlRotation.Yaw = FRotator::NormalizeAxis(ControlRotation.Yaw + ControlRecoilDelta.Y);
	OwnerController->SetControlRotation(ControlRotation);
}

void ARangedWeaponBase::ResetRecoilRuntimeState()
{
	RecoilRuntimeState.Reset();
}

void ARangedWeaponBase::CancelLocalRecoilPresentation()
{
	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(LocalControlKickTimerHandle);
	}
	PendingLocalControlRecoil = FVector2D::ZeroVector;
	LocalControlKickElapsedTime = 0.0f;

	const ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	const APlayerController* PlayerController = OwnerCharacter
		? Cast<APlayerController>(OwnerCharacter->GetController())
		: nullptr;
	if (PlayerController)
	{
		if (AFirstPersonPlayerCameraManager* CameraManager =
			Cast<AFirstPersonPlayerCameraManager>(PlayerController->PlayerCameraManager))
		{
			CameraManager->StopWeaponCameraShake(true);
		}
	}
}

void ARangedWeaponBase::ApplyBloomPerShot()
{
	BloomCurrent = FMath::Clamp(BloomCurrent + BloomPerShot, BloomMin, BloomMax);
	EnsureBloomRecoveryTimer();
}

void ARangedWeaponBase::RecoverBloom(float DeltaTime)
{
	BloomCurrent = FMath::FInterpConstantTo(BloomCurrent, BloomMin, DeltaTime, BloomRecoveryRate);
}

void ARangedWeaponBase::EnsureBloomRecoveryTimer()
{
	if (!HasAuthority()
		|| !GetWorld()
		|| BloomRecoveryRate <= 0.0f
		|| BloomCurrent <= BloomMin + KINDA_SMALL_NUMBER
		|| GetWorld()->GetTimerManager().IsTimerActive(BloomRecoveryTimerHandle))
	{
		return;
	}

	GetWorld()->GetTimerManager().SetTimer(
		BloomRecoveryTimerHandle,
		this,
		&ARangedWeaponBase::HandleBloomRecoveryTimer,
		BloomRecoveryTickInterval,
		true);
}

void ARangedWeaponBase::HandleBloomRecoveryTimer()
{
	if (!GetWorld())
	{
		return;
	}

	if (bIsAttacking)
	{
		return;
	}

	RecoverBloom(BloomRecoveryTickInterval);
	if (BloomCurrent <= BloomMin + KINDA_SMALL_NUMBER)
	{
		BloomCurrent = BloomMin;
		GetWorld()->GetTimerManager().ClearTimer(BloomRecoveryTimerHandle);
	}
}

float ARangedWeaponBase::GetCurrentSpread() const
{
	const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner);
	const UOutlierAbilitySystemComponent* AbilitySystem = Shooter
		? Shooter->GetOutlierAbilitySystemComponent()
		: nullptr;
	const float Multiplier = IsWeaponOvercharged() && AbilitySystem
		? AbilitySystem->GetShooterSuitConfig().WeaponOvercharge.SpreadMultiplier
		: 1.0f;
	return BloomCurrent * Multiplier;
}

void ARangedWeaponBase::SetAiming(bool bAiming)
{
	bIsAiming = bAiming;

	RefreshBloomSettingsFromState();
	RefreshRecoilSettingsFromState();
	EnsureBloomRecoveryTimer();
}

void ARangedWeaponBase::ApplySightMesh()
{
	if (!SightMesh)
	{
		if (FirstSight && FirstSight->GetStaticMesh())
		{
			SightMesh = FirstSight->GetStaticMesh();
		}
		else if (ThirdSight && ThirdSight->GetStaticMesh())
		{
			SightMesh = ThirdSight->GetStaticMesh();
		}
	}

	if (FirstSight)
	{
		if (SightMesh)
		{
			FirstSight->SetStaticMesh(SightMesh);
		}
		FirstSight->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		FirstSight->SetCollisionResponseToAllChannels(ECR_Ignore);
		FirstSight->SetGenerateOverlapEvents(false);
		FirstSight->SetOnlyOwnerSee(true);

		FirstSight->SetRenderCustomDepth(true);
		FirstSight->SetCustomDepthStencilValue(3);
		FirstSight->SetCustomDepthStencilWriteMask(ERendererStencilMask::ERSM_Default);
	}

	if (ThirdSight)
	{
		if (SightMesh)
		{
			ThirdSight->SetStaticMesh(SightMesh);
		}
		ThirdSight->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ThirdSight->SetCollisionResponseToAllChannels(ECR_Ignore);
		ThirdSight->SetGenerateOverlapEvents(false);
		ThirdSight->SetOwnerNoSee(true);
	}

	if (ShadowSight)
	{
		if (SightMesh)
		{
			ShadowSight->SetStaticMesh(SightMesh);
		}
		ShadowSight->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShadowSight->SetCollisionResponseToAllChannels(ECR_Ignore);
		ShadowSight->SetGenerateOverlapEvents(false);
		ShadowSight->SetHiddenInGame(true);
		ShadowSight->SetVisibility(true, true);
		ShadowSight->SetRenderInMainPass(true);
		ShadowSight->SetRenderInDepthPass(false);
		ShadowSight->SetOwnerNoSee(false);
		ShadowSight->SetOnlyOwnerSee(false);
	}
}

void ARangedWeaponBase::HideSightPresentation()
{
	UStaticMeshComponent* SightComponents[] = { FirstSight, ThirdSight, ShadowSight };
	for (UStaticMeshComponent* SightComponent : SightComponents)
	{
		if (SightComponent)
		{
			SightComponent->SetHiddenInGame(true);
			SightComponent->SetCastShadow(false);
			SightComponent->SetCastHiddenShadow(false);
		}
	}
}

void ARangedWeaponBase::ApplyMagazineMeshSettings()
{
	UStaticMeshComponent* MagazineComponents[] = { FirstHandMagazineMesh, ThirdHandMagazineMesh, ShadowHandMagazineMesh };
	for (UStaticMeshComponent* MagazineComponent : MagazineComponents)
	{
		if (!MagazineComponent)
		{
			continue;
		}

		if (MagazineMesh)
		{
			MagazineComponent->SetStaticMesh(MagazineMesh);
		}
		MagazineComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		MagazineComponent->SetCollisionResponseToAllChannels(ECR_Ignore);
		MagazineComponent->SetGenerateOverlapEvents(false);
		MagazineComponent->SetHiddenInGame(true);
	}

	if (FirstHandMagazineMesh)
	{
		FirstHandMagazineMesh->SetOnlyOwnerSee(true);
	}
	if (ThirdHandMagazineMesh)
	{
		ThirdHandMagazineMesh->SetOwnerNoSee(true);
	}
	if (ShadowHandMagazineMesh)
	{
		ShadowHandMagazineMesh->SetOwnerNoSee(false);
		ShadowHandMagazineMesh->SetOnlyOwnerSee(false);
		ShadowHandMagazineMesh->SetRenderInMainPass(true);
		ShadowHandMagazineMesh->SetRenderInDepthPass(false);
	}
}

void ARangedWeaponBase::HideHandMagazine()
{
	if (FirstHandMagazineMesh)
	{
		FirstHandMagazineMesh->SetHiddenInGame(true);
	}
	if (ThirdHandMagazineMesh)
	{
		ThirdHandMagazineMesh->SetHiddenInGame(true);
	}
	if (ShadowHandMagazineMesh)
	{
		ShadowHandMagazineMesh->SetHiddenInGame(true);
		ShadowHandMagazineMesh->SetCastShadow(false);
		ShadowHandMagazineMesh->SetCastHiddenShadow(false);
	}
}

void ARangedWeaponBase::AttachMagazineToLeftHand(AShooterCharacter*)
{
	ApplyMagazineMeshSettings();

	if (FirstHandMagazineMesh)
	{
		FirstHandMagazineMesh->SetHiddenInGame(!FirstHandMagazineMesh->GetStaticMesh());
	}
	if (ThirdHandMagazineMesh)
	{
		ThirdHandMagazineMesh->SetHiddenInGame(!ThirdHandMagazineMesh->GetStaticMesh());
	}
	if (ShadowHandMagazineMesh)
	{
		const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner);
		const bool bLocalView = Shooter && Shooter->IsLocallyControlled();
		const bool bShowMagazineShadow = bLocalView && ShadowHandMagazineMesh->GetStaticMesh();
		ShadowHandMagazineMesh->SetHiddenInGame(true);
		ShadowHandMagazineMesh->SetVisibility(true, true);
		ShadowHandMagazineMesh->SetCastShadow(bShowMagazineShadow);
		ShadowHandMagazineMesh->SetCastHiddenShadow(bShowMagazineShadow);
	}
}

void ARangedWeaponBase::AttachMagazineToWeapon()
{
	HideHandMagazine();
}

UStaticMeshComponent* ARangedWeaponBase::GetFirstSightMesh() const
{
	if (FirstSight)
	{
		return FirstSight;
	}

	return nullptr;
}

void ARangedWeaponBase::AttachWeaponMeshesToOwner(AWeaponBase* Weapon, ACharacter* NewOwner)
{
	Super::AttachWeaponMeshesToOwner(Weapon, NewOwner);

	ApplySightMesh();
	CacheSightAimMaterials();
	ApplyMagazineMeshSettings();

	AShooterCharacter* Shooter = Cast<AShooterCharacter>(NewOwner);
	if (Shooter)
	{
		if (USkeletalMeshComponent* FirstPersonMesh = Shooter->GetFirstPersonMesh())
		{
			if (FirstHandMagazineMesh)
			{
				FirstHandMagazineMesh->AttachToComponent(
					FirstPersonMesh,
					FAttachmentTransformRules::SnapToTargetNotIncludingScale,
					LeftHandMagazineSocketName
				);
			}
		}

		if (USkeletalMeshComponent* ThirdPersonMesh = Shooter->GetMesh())
		{
			if (ThirdHandMagazineMesh)
			{
				ThirdHandMagazineMesh->AttachToComponent(
					ThirdPersonMesh,
					FAttachmentTransformRules::SnapToTargetNotIncludingScale,
					LeftHandMagazineSocketName
				);
			}
		}

		if (USkeletalMeshComponent* ShadowMesh = Shooter->GetShadowMesh())
		{
			if (ShadowHandMagazineMesh)
			{
				ShadowHandMagazineMesh->AttachToComponent(
					ShadowMesh,
					FAttachmentTransformRules::SnapToTargetNotIncludingScale,
					LeftHandMagazineSocketName
				);
			}
		}
	}

	

	if (SightMesh)
	{
		if (USkeletalMeshComponent* FirstWeapon = Weapon->GetFirstPersonWeaponMesh())
		{
			if (FirstSight)
			{
				FirstSight->AttachToComponent(
					FirstWeapon,
					FAttachmentTransformRules::SnapToTargetNotIncludingScale,
					SightSocketName
				);
			}
		}

		if (USkeletalMeshComponent* ThirdWeapon = Weapon->GetThirdPersonWeaponMesh())
		{
			if (ThirdSight)
			{
				ThirdSight->AttachToComponent(
					ThirdWeapon,
					FAttachmentTransformRules::SnapToTargetNotIncludingScale,
					SightSocketName
				);
			}
		}

		if (USkeletalMeshComponent* ShadowWeapon = Weapon->GetShadowWeaponMesh())
		{
			if (ShadowSight)
			{
				ShadowSight->AttachToComponent(
					ShadowWeapon,
					FAttachmentTransformRules::SnapToTargetNotIncludingScale,
					SightSocketName
				);
			}
		}
	}

	RefreshShadowWeaponPresentation();

}


void ARangedWeaponBase::MulticastPlayFireFX_Implementation(const FWeaponShotSnapshot& Shot)
{
	if (GetNetMode() == NM_DedicatedServer) return;
	if (Shot.Start.ContainsNaN() || Shot.End.ContainsNaN()
		|| Shot.Direction.ContainsNaN() || Shot.BaseDirection.ContainsNaN()) return;
	// 최근 64탄의 수신 여부를 보관한다. 순서가 뒤바뀐 별도 탄은 재생하고 같은 탄만 건너뛴다.
	const int32 ShotDelta = static_cast<int32>(Shot.ShotId - LastPresentedShotId);
	if (ShotDelta > 0)
	{
		PresentedShotMask = ShotDelta >= 64 ? 1 : (PresentedShotMask << ShotDelta) | 1;
		LastPresentedShotId = Shot.ShotId;
	}
	else
	{
		const int64 Age = -static_cast<int64>(ShotDelta);
		if (Age >= 64 || (PresentedShotMask & (uint64(1) << Age))) return;
		PresentedShotMask |= uint64(1) << Age;
	}
	if (Shot.bShooterWallShot && CVarWallShotDiagnostics.GetValueOnGameThread())
		UE_LOG(LogTemp, Display, TEXT("[WallShot][Receive] Weapon=%s Shot=%u Equip=%u ServerTime=%.3f LocalTime=%.3f Start=%s Base=%s Direction=%s End=%s Occluded=%d"),
			*GetName(), Shot.ShotId, Shot.EquipmentRevision, Shot.ServerTime, GetWorld()->GetTimeSeconds(),
			*Shot.Start.ToString(), *Shot.BaseDirection.ToString(), *Shot.Direction.ToString(), *Shot.End.ToString(), Shot.bOccluded);
	const FVector TraceEnd = Shot.End;
	const FVector ImpactNormal = Shot.ImpactNormal;
	AActor* Hit = Shot.HitActor;
	const FVector2D NormalizedShotDirection = Shot.NormalizedShotDirection;
	const FName FiredMuzzleSocketName = Shot.MuzzleSocket;
	const bool bHasImpact = Shot.bHasImpact;
	const uint8 Surface = Shot.Surface;
	const FGameplayTag ImpactContext = Shot.ImpactContext;
#if !UE_BUILD_SHIPPING
	// 실제 클라이언트 소비 지점만 관측한다. Dedicated의 RPC 호출을 VFX 재생으로 세지 않는다.
	if (WallShotProbe::Observed().IsBound())
	{
		WallShotProbe::Observed().Broadcast({this, true, Shot.Start, Shot.BaseDirection, Shot.Direction,
			Shot.End, Shot.MuzzleSocket, Shot.bHasImpact, GetPathNameSafe(Shot.HitActor), TEXT(""),
			Shot.bStartPenetrating, Shot.ShotId, Shot.EquipmentRevision, Shot.ServerTime, Shot.bOccluded, true});
	}
#endif

	// 총구/소유자 메시가 없더라도 서버가 확정한 피격 효과는 한 번 처리한다.
	if (bHasImpact)
	{
		PlaySurfaceImpactVisual(TraceEnd, ImpactNormal, Hit, Surface, ImpactContext, WeaponDecal);
	}
	if (Shot.bShooterWallShot)
	{
		AShooterCharacter* Shooter = Cast<AShooterCharacter>(Shot.Shooter);
		const bool bCurrentEquipment = IsValid(Shooter) && WeaponOwner == Shooter && IsEquipped()
			&& !Shooter->IsDead() && Shooter->GetCurrentWeapon() == this
			&& Shooter->GetWallShotEquipmentRevision() == Shot.EquipmentRevision;
		// 원격 3인칭만 표시 중인 총구에서 시작한다. 1인칭/이전 장착 발사는 서버 스냅샷을 유지한다.
		FVector TrailStart = Shot.Start;
		if (bCurrentEquipment && !Shooter->IsLocallyControlled()
			&& ThirdPersonWeaponMesh && ThirdPersonWeaponMesh->DoesSocketExist(MuzzleSocketName))
		{
			TrailStart = ThirdPersonWeaponMesh->GetSocketLocation(MuzzleSocketName);
		}
		if (CachedVisualSubsystem && WeaponTrail)
			CachedVisualSubsystem->SpawnBeamTrail(WeaponTrail, TrailStart, Shot.End);
		if (!bCurrentEquipment) return;
		// 현재 장착에만 붙는 섬광/메시 반동은 세대를 확인한다. Trail은 위에서 한 번만 재생한다.
		if (UShooterAnimInstance* Anim = Cast<UShooterAnimInstance>(Shooter->GetMesh()->GetAnimInstance()))
			Anim->AddThirdPersonRecoil(RecoilMultiplier * GetThirdPersonProceduralRecoilMultiplier()
				* GetUpgradeRecoilMultiplier(), NormalizedShotDirection);
		if (Shooter->IsLocallyControlled())
			PlayFirstPersonFireFX(TraceEnd, ImpactNormal, Hit, FiredMuzzleSocketName, false);
		else
			PlayThirdPersonFireFX(TraceEnd, ImpactNormal, Hit, FiredMuzzleSocketName, false);
		return;
	}

	const bool bPartnerWeapon = Cast<APartnerCharacter>(WeaponOwner) != nullptr;
	if (bPartnerWeapon)
	{
		OUTLIER_LOG(Weapon,
			LogTemp,
			Log,
			TEXT("[PartnerWeaponVFX][Multicast] Weapon=%s Owner=%s TraceEnd=%s MuzzleDef=%s TrailDef=%s"),
			*GetNameSafe(this),
			*GetNameSafe(WeaponOwner),
			*TraceEnd.ToString(),
			*GetNameSafe(WeaponMuzzle),
			*GetNameSafe(WeaponTrail));
	}

	if (AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner))
	{
		if (USkeletalMeshComponent* ThirdPersonMesh = Shooter->GetMesh())
		{
			if (UShooterAnimInstance* TPAnim = Cast<UShooterAnimInstance>(ThirdPersonMesh->GetAnimInstance()))
			{
				TPAnim->AddThirdPersonRecoil(
					RecoilMultiplier * GetThirdPersonProceduralRecoilMultiplier() * GetUpgradeRecoilMultiplier(),
					NormalizedShotDirection
				);
			}
		}
	}

	ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	if (!OwnerCharacter)
	{
		return;
	}

	const bool bUseFirstPersonPresentation =
		OwnerCharacter->IsPlayerControlled() && OwnerCharacter->IsLocallyControlled();
	if (bPartnerWeapon)
	{
		OUTLIER_LOG(Weapon,
			LogTemp,
			Log,
			TEXT("[PartnerWeaponVFX][Presentation] FirstPerson=%d PlayerControlled=%d LocallyControlled=%d"),
			bUseFirstPersonPresentation ? 1 : 0,
			OwnerCharacter->IsPlayerControlled() ? 1 : 0,
			OwnerCharacter->IsLocallyControlled() ? 1 : 0);
	}

	if (bUseFirstPersonPresentation)
	{
		PlayFirstPersonFireFX(TraceEnd, ImpactNormal, Hit, FiredMuzzleSocketName);
		return;
	}

	PlayThirdPersonFireFX(TraceEnd, ImpactNormal, Hit, FiredMuzzleSocketName);
}


void ARangedWeaponBase::OnEquipped(ACharacter* NewOwner)
{
	if (WeaponOwner != NewOwner && ActiveAttackChargeId != 0)
	{
		StopAttack();
	}
	Super::OnEquipped(NewOwner);
	bWarnedShotFallback = false;
	HideSightPresentation();
	if (ShadowSight)
	{
		ShadowSight->SetCastShadow(false);
		ShadowSight->SetCastHiddenShadow(false);
	}
	if (FirstHandMagazineMesh)
	{
		FirstHandMagazineMesh->SetHiddenInGame(true);
	}
	if (ThirdHandMagazineMesh)
	{
		ThirdHandMagazineMesh->SetHiddenInGame(true);
	}
	if (ShadowHandMagazineMesh)
	{
		ShadowHandMagazineMesh->SetHiddenInGame(true);
		ShadowHandMagazineMesh->SetCastShadow(false);
		ShadowHandMagazineMesh->SetCastHiddenShadow(false);
	}
	UpdateLocalAmmoUI();
}

void ARangedWeaponBase::OnUnequipped()
{
	Super::OnUnequipped();
	HideSightPresentation();
	SnapOverchargeEmissive(0.0f);
}

void ARangedWeaponBase::OnDropped(const FTransform& DropTransform, AFirstPersonCharacter* DroppedBy)
{
	Super::OnDropped(DropTransform, DroppedBy);
	HideSightPresentation();

	// 바닥에 떨어진 무기가 과충전 연출을 끌고 다니지 않도록.
	SnapOverchargeEmissive(0.0f);
}

void ARangedWeaponBase::ShowEquippedPresentation()
{
	OutlierFirstPickup::FScope Scope(TEXT("ShowMeshesAndMaterials"), this);
	Super::ShowEquippedPresentation();
	ApplySightMesh();
	CacheSightAimMaterials();

	if (FirstSight)
	{
		FirstSight->SetHiddenInGame(!SightMesh);
	}
	if (ThirdSight)
	{
		ThirdSight->SetHiddenInGame(!SightMesh);
	}
	RefreshShadowWeaponPresentation();
	HideHandMagazine();

	// Attach Notify 는 모든 머신에서 돌므로, 장착 시점의 과충전 동기화도 여기서 한 번에 처리한다.
	RefreshOverchargeEmissiveFromOwner();
	// 무기 장착 상태와 Partner 슬롯은 서로 다른 액터 채널에서 도착할 수 있다.
	if (APartnerCharacter* Partner = Cast<APartnerCharacter>(WeaponOwner))
	{
		Partner->RefreshWeaponPresentation();
	}
}

void ARangedWeaponBase::RefreshShadowWeaponPresentation()
{
	Super::RefreshShadowWeaponPresentation();

	const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner);
	const bool bLocalView = Shooter && Shooter->IsLocallyControlled();

	if (ShadowSight)
	{
		if (SightMesh)
		{
			ShadowSight->SetStaticMesh(SightMesh);
		}
		const bool bShowSightShadow = bLocalView && SightMesh != nullptr && IsEquipped();
		ShadowSight->SetHiddenInGame(true);
		ShadowSight->SetVisibility(true, true);
		ShadowSight->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShadowSight->SetCollisionResponseToAllChannels(ECR_Ignore);
		ShadowSight->SetGenerateOverlapEvents(false);
		ShadowSight->SetRenderInMainPass(true);
		ShadowSight->SetRenderInDepthPass(false);
		ShadowSight->SetCastShadow(bShowSightShadow);
		ShadowSight->SetCastHiddenShadow(bShowSightShadow);
	}
	if (ThirdSight)
	{
		ThirdSight->SetCastShadow(!bLocalView);
		ThirdSight->SetCastHiddenShadow(false);
	}

	if (ShadowHandMagazineMesh)
	{
		if (MagazineMesh)
		{
			ShadowHandMagazineMesh->SetStaticMesh(MagazineMesh);
		}
		const bool bShowMagazineShadow =
			bLocalView &&
			MagazineMesh != nullptr &&
			IsEquipped() &&
			ThirdHandMagazineMesh &&
			!ThirdHandMagazineMesh->bHiddenInGame;
		ShadowHandMagazineMesh->SetHiddenInGame(true);
		ShadowHandMagazineMesh->SetVisibility(true, true);
		ShadowHandMagazineMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShadowHandMagazineMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
		ShadowHandMagazineMesh->SetGenerateOverlapEvents(false);
		ShadowHandMagazineMesh->SetRenderInMainPass(true);
		ShadowHandMagazineMesh->SetRenderInDepthPass(false);
		ShadowHandMagazineMesh->SetCastShadow(bShowMagazineShadow);
		ShadowHandMagazineMesh->SetCastHiddenShadow(bShowMagazineShadow);
	}
	if (ThirdHandMagazineMesh)
	{
		ThirdHandMagazineMesh->SetCastShadow(!bLocalView);
		ThirdHandMagazineMesh->SetCastHiddenShadow(false);
	}
}

void ARangedWeaponBase::OnRep_CurAmmo()
{
	UpdateLocalAmmoUI();
}

void ARangedWeaponBase::OnRep_EquippedState()
{
	Super::OnRep_EquippedState();

	if (IsEquipped())
	{
		UpdateLocalAmmoUI();
		RefreshOverchargeEmissiveFromOwner();
	}
	else
	{
		HideSightPresentation();
		SnapOverchargeEmissive(0.0f);
	}
}

int32 ARangedWeaponBase::ResolveADSBlurStencil()
{
	constexpr int32 DefaultADSWeaponStencil = 3;

	if (!FirstPersonWeaponMesh)
	{
		return DefaultADSWeaponStencil;
	}

	const int32 StencilValue = FirstPersonWeaponMesh->CustomDepthStencilValue;
	return StencilValue > 0 ? StencilValue : DefaultADSWeaponStencil;
}

bool ARangedWeaponBase::ShouldHoldLastRoundAimGrip() const
{
	return FPlatformTime::Seconds() < LastRoundAimGripHoldUntil;
}

void ARangedWeaponBase::ClientNotifyShotFired_Implementation(
	FVector2D NormalizedShotDirection,
	FVector2D ControlRecoilDelta,
	float ControlKickInterpSpeed,
	float CameraShakeScale,
	float CameraShakeDuration,
	uint32 ShotId,
	uint32 EquipmentRevision,
	ACharacter* FiredBy,
	bool bTriggersAutoReload)
{
	if (static_cast<int32>(ShotId - LastOwnerFeedbackShotId) <= 0) return;
	LastOwnerFeedbackShotId = ShotId;
	if (const AShooterCharacter* Shooter = Cast<AShooterCharacter>(FiredBy); Shooter && UsesShooterWallShot())
	{
		// 이전 장착의 지연 피드백을 새 장착의 UI/반동으로 재생하지 않는다.
		if (WeaponOwner != Shooter || !IsEquipped() || Shooter->IsDead() || Shooter->GetCurrentWeapon() != this
			|| Shooter->GetWallShotEquipmentRevision() != EquipmentRevision) return;
	}
	ACharacter* OwnerCharacter = Cast<ACharacter>(WeaponOwner);
	if (OwnerCharacter && OwnerCharacter->IsLocallyControlled())
	{
		// 마지막 발 알림이 재장전 승인보다 먼저 오면 잠시 조준 그립을 유지함
		constexpr double AimGripApprovalWaitSeconds = 0.5;
		LastRoundAimGripHoldUntil = bTriggersAutoReload
			? FPlatformTime::Seconds() + AimGripApprovalWaitSeconds
			: 0.0;
		if (ULocalPlayerUISubSystem* UISubsystem = GetLocalUISubsystem())
		{
			UISubsystem->OnRep_ShootCrosshairChanged(ReuseCooldown);
		}

		if (!HasAuthority())
		{
			ApplyLocalRecoilPresentation(
				NormalizedShotDirection,
				ControlRecoilDelta,
				ControlKickInterpSpeed,
				CameraShakeScale,
				CameraShakeDuration);
		}
	}
}

void ARangedWeaponBase::ClientNotifyAttackSign_Implementation(bool bCriticalHit)
{
	if (ULocalPlayerUISubSystem* UISubsystem = GetLocalUISubsystem())
	{
		UISubsystem->OnRep_AttackSign(
			bCriticalHit ? EAttackSign::Critical : EAttackSign::Default);
	}
}

void ARangedWeaponBase::PlayThirdPersonFireFX(
	FVector TraceEnd, FVector ImpactNormal, AActor* Hit, FName FiredMuzzleSocketName, bool bPlayTrail)
{
	TArray<FTransform> MuzzleTransforms;
	ResolveMuzzleTransforms(false, FiredMuzzleSocketName, MuzzleTransforms);
	if (MuzzleTransforms.IsEmpty())
	{
		if (Cast<APartnerCharacter>(WeaponOwner))
		{
			UE_LOG(LogTemp, Error, TEXT("[PartnerWeaponVFX][TP] Failed: no valid muzzle transform."));
		}
		return;
	}

	if (UVisualEventSubsystem* VisualSubsystem = CachedVisualSubsystem)
	{
		for (const FTransform& MuzzleTransform : MuzzleTransforms)
		{
			const FVector Start = MuzzleTransform.GetLocation();
			const FRotator MuzzleRotation = MuzzleTransform.Rotator();

			if (WeaponMuzzle)
			{
				if (APartnerCharacter* Partner = Cast<APartnerCharacter>(WeaponOwner))
				{
					SpawnAttachedMuzzleEffect(
						WeaponMuzzle,
						Partner->GetWeaponMuzzleComponent(false),
						Partner->GetWeaponMuzzleSocketName(false),
						Start,
						MuzzleRotation,
						/*bFirstPerson=*/false);
					OUTLIER_LOG(Weapon,
						LogTemp,
						Log,
						TEXT("[PartnerWeaponVFX][TP][Muzzle] Attached spawn requested. Definition=%s Location=%s Rotation=%s"),
						*GetNameSafe(WeaponMuzzle),
						*Start.ToString(),
						*MuzzleRotation.ToString());
				}
				else
				{
					VisualSubsystem->SpawnMuzzleEffect(WeaponMuzzle, Start, MuzzleRotation, /*bFirstPerson=*/false);
				}
			}
			else if (Cast<APartnerCharacter>(WeaponOwner))
			{
				UE_LOG(LogTemp, Error, TEXT("[PartnerWeaponVFX][TP][Muzzle] Failed: WeaponMuzzle definition is null."));
			}

			if (bPlayTrail && WeaponTrail)
			{
				VisualSubsystem->SpawnBeamTrail(WeaponTrail, Start, TraceEnd);
			}
		}
	}
	else if (Cast<APartnerCharacter>(WeaponOwner))
	{
		UE_LOG(LogTemp, Error, TEXT("[PartnerWeaponVFX][TP] Failed: VisualEventSubsystem is null."));
	}
}

void ARangedWeaponBase::PlayFirstPersonFireFX(
	FVector TraceEnd, FVector ImpactNormal, AActor* Hit, FName FiredMuzzleSocketName, bool bPlayTrail)
{
	TArray<FTransform> MuzzleTransforms;
	ResolveMuzzleTransforms(true, FiredMuzzleSocketName, MuzzleTransforms);
	if (MuzzleTransforms.IsEmpty())
	{
		if (Cast<APartnerCharacter>(WeaponOwner))
		{
			UE_LOG(LogTemp, Error, TEXT("[PartnerWeaponVFX][FP] Failed: no valid muzzle transform."));
		}
		return;
	}

	if (UVisualEventSubsystem* VisualSubsystem = CachedVisualSubsystem)
	{
		for (const FTransform& MuzzleTransform : MuzzleTransforms)
		{
			const bool bPartnerWeapon = Cast<APartnerCharacter>(WeaponOwner) != nullptr;
			const FVector Start = MuzzleTransform.GetLocation();
			const FRotator MuzzleRotation = MuzzleTransform.Rotator();

			if (WeaponMuzzle)
			{
				if (APartnerCharacter* Partner = Cast<APartnerCharacter>(WeaponOwner))
				{
					SpawnAttachedMuzzleEffect(
						WeaponMuzzle,
						Partner->GetWeaponMuzzleComponent(true),
						Partner->GetWeaponMuzzleSocketName(true),
						Start,
						MuzzleRotation,
						/*bFirstPerson=*/true);
					OUTLIER_LOG(Weapon,
						LogTemp,
						Log,
						TEXT("[PartnerWeaponVFX][FP][Muzzle] Attached spawn requested. Definition=%s Location=%s Rotation=%s"),
						*GetNameSafe(WeaponMuzzle),
						*Start.ToString(),
						*MuzzleRotation.ToString());
				}
				else
				{
					VisualSubsystem->SpawnMuzzleEffect(WeaponMuzzle, Start, MuzzleRotation, /*bFirstPerson=*/true);
				}
			}
			else if (Cast<APartnerCharacter>(WeaponOwner))
			{
				UE_LOG(LogTemp, Error, TEXT("[PartnerWeaponVFX][FP][Muzzle] Failed: WeaponMuzzle definition is null."));
			}

			if (bPlayTrail && WeaponTrail)
			{
				VisualSubsystem->SpawnBeamTrail(WeaponTrail, Start, TraceEnd);
			}
		}
	}
	else if (Cast<APartnerCharacter>(WeaponOwner))
	{
		UE_LOG(LogTemp, Error, TEXT("[PartnerWeaponVFX][FP] Failed: VisualEventSubsystem is null."));
	}
}

void ARangedWeaponBase::ResolveMuzzleTransforms(
	bool bFirstPerson, FName FiredMuzzleSocketName, TArray<FTransform>& OutMuzzleTransforms) const
{
	USkeletalMeshComponent* MuzzleComponent = nullptr;
	TArray<FName> SocketNames;

	// 일체형 무기는 Owner 본체의 소켓을 우선 사용한다.
	if (const IWeaponMuzzleProvider* MuzzleProvider = Cast<IWeaponMuzzleProvider>(WeaponOwner))
	{
		MuzzleComponent = MuzzleProvider->GetWeaponMuzzleComponent(bFirstPerson);
		if (!FiredMuzzleSocketName.IsNone())
		{
			SocketNames.Add(FiredMuzzleSocketName);
		}
		else
		{
			MuzzleProvider->GetWeaponMuzzleSocketNames(bFirstPerson, SocketNames);
		}
	}

	// Shooter처럼 독립 무기 메시를 쓰는 기존 무기는 원래 경로를 유지한다.
	if (!MuzzleComponent || SocketNames.IsEmpty())
	{
		MuzzleComponent = bFirstPerson ? FirstPersonWeaponMesh.Get() : ThirdPersonWeaponMesh.Get();
		SocketNames = { MuzzleSocketName };
	}

	if (!MuzzleComponent)
	{
		if (Cast<APartnerCharacter>(WeaponOwner))
		{
			OUTLIER_LOG(Weapon, LogTemp, Log, TEXT("[PartnerWeaponVFX][Resolve] Failed: muzzle component is null. FirstPerson=%d"), bFirstPerson ? 1 : 0);
		}
		return;
	}

	for (const FName SocketName : SocketNames)
	{
		const bool bSocketExists = !SocketName.IsNone() && MuzzleComponent->DoesSocketExist(SocketName);
		if (OUTLIER_LOG_ACTIVE(Weapon, LogTemp, Log) && Cast<APartnerCharacter>(WeaponOwner))
		{
			const FVector SocketLocation = bSocketExists
				? MuzzleComponent->GetSocketLocation(SocketName)
				: FVector::ZeroVector;
			OUTLIER_LOG(Weapon,
				LogTemp,
				Log,
				TEXT("[PartnerWeaponVFX][Resolve] FirstPerson=%d Component=%s Socket=%s Exists=%d SocketLocation=%s"),
				bFirstPerson ? 1 : 0,
				*GetNameSafe(MuzzleComponent),
				*SocketName.ToString(),
				bSocketExists ? 1 : 0,
				*SocketLocation.ToString());
		}

		if (bSocketExists)
		{
			OutMuzzleTransforms.Add(MuzzleComponent->GetSocketTransform(SocketName, RTS_World));
		}
	}
}

ULocalPlayerUISubSystem* ARangedWeaponBase::GetLocalUISubsystem() const
{
	AFirstPersonCharacter* PlayerCharacter = Cast<AFirstPersonCharacter>(WeaponOwner);

	if (PlayerCharacter)
	{
		APlayerController* Player = Cast<APlayerController>(PlayerCharacter->GetController());
		if (!Player)
		{
			return nullptr;
		}

		if (ULocalPlayer* LP = Player->GetLocalPlayer())
		{
			if (ULocalPlayerUISubSystem* UISubsystem = LP->GetSubsystem<ULocalPlayerUISubSystem>())
			{
				return UISubsystem;
			}
			else
			{
				return nullptr;
			}
		}
	}
	return nullptr;
}

bool ARangedWeaponBase::CanPushAmmoUI() const
{
	if (const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner))
	{
		const AOutlierPlayerState* OutlierPS = Shooter->GetPlayerState<AOutlierPlayerState>();
		return OutlierPS && OutlierPS->GetAcquiredSuit();
	}

	return true;
}

void ARangedWeaponBase::UpdateLocalAmmoUI() const
{
	if (!CanPushAmmoUI())
	{
		return;
	}

	if (ULocalPlayerUISubSystem* UISubsystem = GetLocalUISubsystem())
	{
		UISubsystem->OnRep_AmmoCountChanged(CurrentAmmo, MagazineSize);
	}
}

ARangedWeaponBase::ARangedWeaponBase() : AWeaponBase()
{
	// 평소에는 틱하지 않는다. 과충전 이미시브가 보간 중일 때만 켰다가 목표값에 닿으면 다시 끈다.
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;

	FirstSight = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("FirstSight"));
	FirstSight->SetupAttachment(FirstPersonWeaponMesh);
	FirstSight->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson);
	FirstSight->SetHiddenInGame(true);
	ThirdSight = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ThirdSight"));
	ThirdSight->SetupAttachment(ThirdPersonWeaponMesh);
	ThirdSight->SetHiddenInGame(true);
	ShadowSight = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ShadowSight"));
	ShadowSight->SetupAttachment(ShadowWeaponMesh);
	ShadowSight->SetHiddenInGame(true);

	FirstHandMagazineMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("FirstHandMagazine"));
	FirstHandMagazineMesh->SetupAttachment(FirstPersonWeaponMesh);
	FirstHandMagazineMesh->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson);
	FirstHandMagazineMesh->SetHiddenInGame(true);

	ThirdHandMagazineMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ThirdHandMagazine"));
	ThirdHandMagazineMesh->SetupAttachment(ThirdPersonWeaponMesh);
	ThirdHandMagazineMesh->SetHiddenInGame(true);

	ShadowHandMagazineMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ShadowHandMagazine"));
	ShadowHandMagazineMesh->SetupAttachment(ShadowWeaponMesh);
	ShadowHandMagazineMesh->SetHiddenInGame(true);
}

void ARangedWeaponBase::BeginPlay()
{
	Super::BeginPlay();
	AutoAimEnemyRegistry = GetWorld()->GetSubsystem<UEnemyRoomSubsystem>();
	if (!EmptyAudioContextTag.IsValid() && WeaponType == EWeaponType::Rifle)
	{
		EmptyAudioContextTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Audio.Context.Player.01.Type.Rifle.Empty")));
	}

	if (!IsEquipped())
	{
		HideSightPresentation();
	}
}

void ARangedWeaponBase::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (FMath::IsNearlyEqual(OverchargeEmissiveAlpha, OverchargeEmissiveTargetAlpha))
	{
		OverchargeEmissiveAlpha = OverchargeEmissiveTargetAlpha;
		ApplyOverchargeEmissiveAlpha();
		SetActorTickEnabled(false);
		return;
	}

	const float RampSpeed = 1.0f / FMath::Max(OverchargeEmissiveRampSeconds, KINDA_SMALL_NUMBER);
	OverchargeEmissiveAlpha = FMath::FInterpConstantTo(
		OverchargeEmissiveAlpha,
		OverchargeEmissiveTargetAlpha,
		DeltaSeconds,
		RampSpeed);
	ApplyOverchargeEmissiveAlpha();
}

void ARangedWeaponBase::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	CancelLocalRecoilPresentation();
	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(RecoilResetTimerHandle);
	}
	ResetRecoilRuntimeState();

	Super::EndPlay(EndPlayReason);
}

void ARangedWeaponBase::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	ApplySightMesh();
	ApplyMagazineMeshSettings();
	CacheSightAimMaterials();
	if (!IsEquipped())
	{
		HideSightPresentation();
	}
}

void ARangedWeaponBase::CacheSightAimMaterials()
{
	SightAimMIDs.Reset();

	if (!FirstSight)
	{
		return;
	}

	//hard coding; 
	static constexpr int32 SightSlots[] = { 1, 2 };

	for (const int32 SlotIndex : SightSlots)
	{
		if (SlotIndex >= FirstSight->GetNumMaterials())
		{
			continue;
		}

		UMaterialInstanceDynamic* MID = FirstSight->CreateAndSetMaterialInstanceDynamic(SlotIndex);
		if (MID)
		{
			SightAimMIDs.Add(MID);
		}
	}
}

void ARangedWeaponBase::CacheOverchargeEmissiveMaterials()
{
	// SetStaticMesh / SetSkeletalMeshAsset 는 머티리얼 오버라이드를 날리므로
	// CacheSightAimMaterials 와 같이 장착 경계마다 통째로 다시 만든다.
	OverchargeEmissiveMIDs.Reset();

	// 한 머신에서는 OnlyOwnerSee / OwnerNoSee 때문에 1인칭과 3인칭 중 한쪽만 보이지만,
	// 같은 무기 액터를 다른 클라는 반대쪽 뷰로 보므로 양쪽 다 만들어 둔다.
	// ShadowWeaponMesh / ShadowSight 는 그림자 전용( HiddenInGame )이라 이미시브와 무관하다.
	UMeshComponent* TargetMeshes[] =
	{
		FirstPersonWeaponMesh,
		ThirdPersonWeaponMesh,
		FirstSight,
		ThirdSight
	};

	for (UMeshComponent* TargetMesh : TargetMeshes)
	{
		if (!TargetMesh)
		{
			continue;
		}

		const int32 MaterialCount = TargetMesh->GetNumMaterials();
		for (int32 MaterialIndex = 0; MaterialIndex < MaterialCount; ++MaterialIndex)
		{
			// 이미 MID 인 슬롯은 같은 MID 를 돌려받는다.
			// 조준경 슬롯은 SightAimMIDs 와 겹치지만 파라미터가 달라 서로 간섭하지 않는다.
			if (UMaterialInstanceDynamic* EmissiveMID =
				TargetMesh->CreateAndSetMaterialInstanceDynamic(MaterialIndex))
			{
				OverchargeEmissiveMIDs.Add(EmissiveMID);
			}
		}
	}
}

void ARangedWeaponBase::ApplyOverchargeEmissiveAlpha()
{
	for (const TObjectPtr<UMaterialInstanceDynamic>& EmissiveMID : OverchargeEmissiveMIDs)
	{
		if (IsValid(EmissiveMID))
		{
			EmissiveMID->SetScalarParameterValue(OverchargeEmissiveScalarParamName, OverchargeEmissiveAlpha);
		}
	}
}

void ARangedWeaponBase::SetOverchargeEmissiveActive(bool bActive)
{
	// 데디케이티드 서버는 렌더링이 없으므로 MID 를 만들 이유가 없다.
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	const float NewTargetAlpha = bActive ? 1.0f : 0.0f;
	if (OverchargeEmissiveRampSeconds <= KINDA_SMALL_NUMBER)
	{
		SnapOverchargeEmissive(NewTargetAlpha);
		return;
	}

	OverchargeEmissiveTargetAlpha = NewTargetAlpha;

	// 한 번도 과충전된 적 없는 무기까지 MID 를 만들어두지는 않는다.
	if (OverchargeEmissiveMIDs.Num() == 0
		&& FMath::IsNearlyEqual(OverchargeEmissiveAlpha, OverchargeEmissiveTargetAlpha))
	{
		return;
	}

	CacheOverchargeEmissiveMaterials();
	SetActorTickEnabled(true);
}

void ARangedWeaponBase::SnapOverchargeEmissive(float Alpha)
{
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	const float ClampedAlpha = FMath::Clamp(Alpha, 0.0f, 1.0f);
	OverchargeEmissiveAlpha = ClampedAlpha;
	OverchargeEmissiveTargetAlpha = ClampedAlpha;
	SetActorTickEnabled(false);

	if (OverchargeEmissiveMIDs.Num() == 0 && FMath::IsNearlyZero(ClampedAlpha))
	{
		return;
	}

	CacheOverchargeEmissiveMaterials();
	ApplyOverchargeEmissiveAlpha();
}

void ARangedWeaponBase::RefreshOverchargeEmissiveFromOwner()
{
	// 태그 이벤트를 놓친 시점( 재장착 / 관련성 복구 )에서도 현재 상태로 맞춰준다.
	SnapOverchargeEmissive(IsWeaponOvercharged() ? 1.0f : 0.0f);
}

void ARangedWeaponBase::ReportArenaWideNoise(ACharacter* OwnerCharacter)
{
	if (!HasAuthority() || !OwnerCharacter)
	{
		return;
	}

	if (!bReportArenaWideNoise)
	{
		return;
	}

	const AOutlierPlayerState* PlayerState = OwnerCharacter->GetPlayerState<AOutlierPlayerState>();
	if (!PlayerState)
	{
		return;
	}

	const IRoomTagInterface* RoomTagOwner = Cast<IRoomTagInterface>(OwnerCharacter);
	if(!RoomTagOwner)
	{
		return;
	}

	const FGameplayTag CurrentRoomTag = RoomTagOwner->GetCurrentRoomTag();

	if (UEnemyRoomSubsystem* RoomSubsystem = GetWorld()->GetSubsystem<UEnemyRoomSubsystem>())
	{
		RoomSubsystem->NotifyRoomCombat(
			CurrentRoomTag,
			OwnerCharacter->GetActorLocation(),
			Cast<AEnemyBase>(OwnerCharacter),
			OwnerCharacter
		);
	}
}

void ARangedWeaponBase::SetSightAimMaterialFlag(bool bAiming)
{
	if (SightAimMIDs.Num() == 0)
	{
		CacheSightAimMaterials();
	}

	const float FlagValue = bAiming ? 1.0f : 0.0f;

	for (UMaterialInstanceDynamic* MID : SightAimMIDs)
	{
		if (MID)
		{
			MID->SetScalarParameterValue(SightAimScalarParamName, FlagValue);
		}
	}
}

void ARangedWeaponBase::InitializeFromDataTables()
{
	OutlierFirstPickup::FScope Scope(TEXT("InitializeWeaponDataAndMeshes"), this);
	Super::InitializeFromDataTables();
	StunDurationSeconds = 0.0f;
	ReuseCooldown = 0.0f;
	CoreChargeDurationSeconds = 0.0f;
	CoreMaxChargeHoldSeconds = 0.0f;
	FName CoreBloomProfileId;
	FName RecoilProfileId;

	if (const FWeaponCoreRow* CoreRow = WeaponCoreRow.GetRow<FWeaponCoreRow>(TEXT("InitializeRangedWeaponCore")))
	{
		MagazineSize = FMath::Max(CoreRow->MagazineSize, 0);
		CurrentAmmo = MagazineSize;
		bInfiniteAmmo = CoreRow->bInfiniteAmmo;
		BurstShotCount = FMath::Max(CoreRow->BurstShotCount, 0);
		PostBurstCooldownSeconds = FMath::Max(CoreRow->PostBurstCooldownSeconds, 0.0f);
		CoreBloomProfileId = CoreRow->BloomProfileId;
		RecoilProfileId = CoreRow->RecoilProfileId;
		bIsAutomatic = FireMode == EWeaponFireMode::FullAuto;
		StunDurationSeconds = CoreRow->StunDurationSeconds;
		ReuseCooldown = CoreRow->ReuseCooldownSeconds;
		CoreChargeDurationSeconds = CoreRow->ChargeDurationSeconds;
		CoreMaxChargeHoldSeconds = CoreRow->MaxChargeHoldSeconds;
	}

	InitializeBloomFromDataTable(CoreBloomProfileId);
	InitializeRecoilFromDataTable(RecoilProfileId);
	ApplyFeedbackDefinition();
	ApplySightMesh();
	ApplyMagazineMeshSettings();
}

void ARangedWeaponBase::InitializeBloomFromDataTable(FName CoreBloomProfileId)
{
	CachedBloomRows.Reset();
	CachedDefaultBloomRow.Reset();
	const bool bUseCoreBloom = !CoreBloomProfileId.IsNone();
	if (bUseCoreBloom)
	{
		BloomProfileId = CoreBloomProfileId;
		if (!CoreBloomTable)
		{
			CoreBloomTable = GetDefault<UOutlierWeaponDataSettings>()->BloomTable.LoadSynchronous();
		}
	}
	const UDataTable* Table = bUseCoreBloom ? CoreBloomTable.Get() : WeaponBloomTable.Get();
	const FName ProfileId = BloomProfileId;
	if (!Table || ProfileId.IsNone())
	{
		return;
	}

	// 초기화 시 선택한 프로필만 저장해 사격과 자세 변경 중에는 전체 테이블을 검색하지 않는다.
	Table->ForeachRow<FWeaponBloomRow>(TEXT("InitializeWeaponBloom"), [this, ProfileId, bUseCoreBloom](const FName&, const FWeaponBloomRow& Row)
	{
		if (Row.BloomProfileId != ProfileId)
		{
			return;
		}
		if (Row.MoveState != EWeaponMoveState::Default)
		{
			CachedBloomRows.Add(Row);
		}
		else if (bUseCoreBloom)
		{
			CachedDefaultBloomRow = Row;
			ApplyBloomSettings(Row);
		}
	});
	RefreshBloomSettingsFromState();
}

void ARangedWeaponBase::InitializeRecoilFromDataTable(FName RecoilProfileId)
{
	bHasCachedHipRecoilProfile = false;
	bHasCachedADSRecoilProfile = false;
	bHasCachedAnyRecoilProfile = false;
	if (!RecoilProfileId.IsNone() && !CoreRecoilTable)
	{
		CoreRecoilTable = GetDefault<UOutlierWeaponDataSettings>()->RecoilTable.LoadSynchronous();
	}

	const auto CacheRecoil = [this](EWeaponAimMode AimMode, const FWeaponRecoilRow* Row)
	{
		if (!Row || !Row->bApplyRecoil)
		{
			return;
		}
		switch (AimMode)
		{
		case EWeaponAimMode::Hip:
			CachedHipRecoilProfile = *Row;
			bHasCachedHipRecoilProfile = true;
			break;
		case EWeaponAimMode::ADS:
			CachedADSRecoilProfile = *Row;
			bHasCachedADSRecoilProfile = true;
			break;
		case EWeaponAimMode::Any:
			CachedAnyRecoilProfile = *Row;
			bHasCachedAnyRecoilProfile = true;
			break;
		}
	};
	const TCHAR* Context = TEXT("InitializeWeaponRecoil");
	if (RecoilProfileId.IsNone())
	{
		// 튜토리얼처럼 Core 프로필이 없는 무기는 기존 BP 행을 사용한다.
		CacheRecoil(EWeaponAimMode::Hip, HipRecoilDataRow.GetRow<FWeaponRecoilRow>(Context));
		CacheRecoil(EWeaponAimMode::ADS, ADSRecoilDataRow.GetRow<FWeaponRecoilRow>(Context));
		CacheRecoil(EWeaponAimMode::Any, DefaultRecoilDataRow.GetRow<FWeaponRecoilRow>(Context));
	}
	else if (CoreRecoilTable)
	{
		CoreRecoilTable->ForeachRow<FWeaponRecoilRow>(Context, [this, RecoilProfileId, &CacheRecoil](const FName&, const FWeaponRecoilRow& Row)
		{
			if (Row.RecoilProfileId != RecoilProfileId)
			{
				return;
			}
			if (Row.AimMode == EWeaponAimMode::Any)
			{
				RecoilMultiplier = FMath::Max(Row.GameplayRecoilMultiplier, 0.0f);
			}
			CacheRecoil(Row.AimMode, &Row);
		});
	}
	RefreshRecoilSettingsFromState();
}

void ARangedWeaponBase::RefreshRecoilSettingsFromState()
{
	const FWeaponRecoilRow* RecoilRow = nullptr;
	if (bIsAiming && bHasCachedADSRecoilProfile)
	{
		RecoilRow = &CachedADSRecoilProfile;
	}
	else if (!bIsAiming && bHasCachedHipRecoilProfile)
	{
		RecoilRow = &CachedHipRecoilProfile;
	}
	else if (bHasCachedAnyRecoilProfile)
	{
		RecoilRow = &CachedAnyRecoilProfile;
	}

	bHasActiveRecoilProfile = RecoilRow != nullptr;
	ActiveRecoilProfile = RecoilRow ? *RecoilRow : FWeaponRecoilRow();

	// 조준 모드가 바뀌어도 이미 진행 중인 연사 누적 상태와 Reset Timer는 유지한다.
}

void ARangedWeaponBase::ApplyFeedbackDefinition()
{
	if (!FeedbackDefinition)
	{
		return;
	}

	WeaponDecal  = FeedbackDefinition->WeaponDecal;
	WeaponMuzzle = FeedbackDefinition->WeaponMuzzle;
	WeaponTrail  = FeedbackDefinition->WeaponTrail;
	GunSound     = FeedbackDefinition->GunSound;
}

void ARangedWeaponBase::RefreshBloomSettingsFromState()
{
	if (CachedBloomRows.IsEmpty())
	{
		return;
	}

	const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner);
	const EWeaponAimMode DesiredAimMode = bIsAiming ? EWeaponAimMode::ADS : EWeaponAimMode::Hip;
	EWeaponMoveState DesiredMoveState = EWeaponMoveState::StillOrCrouch;

	if (Shooter)
	{
		switch (Shooter->GetMovementState())
		{
		case EMovementState::Jump:
			DesiredMoveState = EWeaponMoveState::Air;
			break;
		case EMovementState::Walk:
		case EMovementState::Run:
		case EMovementState::Slide:
			DesiredMoveState = EWeaponMoveState::Moving;
			break;
		case EMovementState::Idle:
		case EMovementState::Crouch:
		default:
			DesiredMoveState = EWeaponMoveState::StillOrCrouch;
			break;
		}
	}

	const FWeaponBloomRow* BestRow = nullptr;
	for (const FWeaponBloomRow& Row : CachedBloomRows)
	{
		if (Row.MoveState != DesiredMoveState)
		{
			continue;
		}

		if (Row.AimMode == DesiredAimMode)
		{
			BestRow = &Row;
			break;
		}

		if (Row.AimMode == EWeaponAimMode::Any)
		{
			BestRow = &Row;
		}
	}

	// 일치하는 자세 행이 없으면 직전 자세의 수치 대신 Core 프로필의 기본 행을 사용한다.
	if (!BestRow && CachedDefaultBloomRow.IsSet())
	{
		BestRow = &CachedDefaultBloomRow.GetValue();
	}
	if (BestRow)
	{
		ApplyBloomSettings(*BestRow);
	}
}

void ARangedWeaponBase::ApplyBloomSettings(const FWeaponBloomRow& Row)
{
	BloomMin = Row.MinBloom;
	BloomMax = FMath::Max(Row.MaxBloom, BloomMin);
	BloomPerShot = Row.IncPerShot;
	BloomRecoveryRate = Row.RecoveryRate;
	BloomCurrent = FMath::Clamp(BloomCurrent, BloomMin, BloomMax);
}

void ARangedWeaponBase::HandleAutoFire()
{
	if (!bIsAttacking || !Super::CanAttack() || bIsReloading || bOnPostBurstCooldown || !HasUsableAmmo())
	{
		StopAttack();
		return;
	}

	if (ReuseCooldown > 0.0f && IsOnReuseCooldown())
	{
		// 연사 타이머가 GAS 만료보다 먼저 실행되면 다음 주기까지 기다리지 않고 남은 시간만 기다린다.
		GetWorld()->GetTimerManager().SetTimer(AutoFireTimerHandle, this,
			&ARangedWeaponBase::HandleAutoFire, GetAutomaticFireInterval(), true,
			FMath::Max(GetReuseCooldownRemaining(), KINDA_SMALL_NUMBER));
		return;
	}

	PerformAttack();
}

float ARangedWeaponBase::GetAutomaticFireInterval() const
{
	if (ReuseCooldown > 0.0f)
	{
		return ReuseCooldown;
	}

	// AttackInterval은 개별 탄환 간격이다. 두 총구가 동시에 발사되면 다음 그룹까지 두 탄환 분량을 기다린다.
	return FMath::Max(GetEffectiveAttackInterval() * FMath::Max(LastAttackMuzzleShotCount, 1), KINDA_SMALL_NUMBER);
}

float ARangedWeaponBase::GetEffectiveAttackInterval() const
{
	if (ReuseCooldown > 0.0f)
	{
		return ReuseCooldown;
	}

	const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner);
	const UOutlierAbilitySystemComponent* AbilitySystem = Shooter
		? Shooter->GetOutlierAbilitySystemComponent()
		: nullptr;
	const float FireRateMultiplier = IsWeaponOvercharged() && AbilitySystem
		? AbilitySystem->GetShooterSuitConfig().WeaponOvercharge.FireRateMultiplier
		: 1.0f;
	return FMath::Max(AttackInterval / FMath::Max(FireRateMultiplier, KINDA_SMALL_NUMBER), KINDA_SMALL_NUMBER);
}

bool ARangedWeaponBase::IsWeaponOvercharged() const
{
	const AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner);
	return Shooter
		&& Shooter->GetCurrentWeapon() == this
		&& Shooter->GetWeaponMode() == EWeaponMode::Primary
		&& Shooter->IsWeaponOvercharged();
}

bool ARangedWeaponBase::HasUsableAmmo() const
{
	return bInfiniteAmmo || IsWeaponOvercharged() || CurrentAmmo > 0;
}

void ARangedWeaponBase::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(ARangedWeaponBase, CurrentAmmo);
}

bool ARangedWeaponBase::CanAttack() const
{
	return Super::CanAttack()
		&& (!GetWorld() || GetWorld()->GetTimeSeconds() >= PreservedAttackReadyAt)
		&& !bAttackOnCooldown
		&& !IsOnReuseCooldown()
		&& !bOnPostBurstCooldown
		&& !bIsReloading
		&& HasUsableAmmo();
}

bool ARangedWeaponBase::CanOwnerChargeAttack() const
{
	if (!IsValid(WeaponOwner) || !IsValid(WeaponOwner->GetController()))
	{
		return false;
	}
	if (const AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner);
		Enemy && (Enemy->IsDead() || Enemy->GetCombatState() == EEnemyCombatState::Stun
			|| Enemy->IsAIControlSuppressed()))
	{
		return false;
	}
	const UAbilitySystemComponent* ASC = UAbilitySystemGlobals::GetAbilitySystemComponentFromActor(WeaponOwner);
	return !ASC || (!ASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead())
		&& !ASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stunned())
		&& !ASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting()));
}

uint32 ARangedWeaponBase::BeginAttackCharge(float Duration, float MaxHoldDuration)
{
	if (!HasAuthority() || FireMode != EWeaponFireMode::Charge || !GetWorld()
		|| ActiveAttackChargeId != 0 || bIsAttacking || !CanOwnerChargeAttack() || !CanAttack())
	{
		return 0;
	}

	if (++NextAttackChargeId == 0)
	{
		++NextAttackChargeId;
	}
	ActiveAttackChargeId = NextAttackChargeId;
	AttackChargeController = WeaponOwner->GetController();
	const float ChargeDuration = FMath::IsFinite(Duration) ? FMath::Max(Duration, 0.0f) : 0.0f;
	AttackChargeReadyAt = GetWorld()->GetTimeSeconds() + ChargeDuration;
	AttackChargeExpiresAt = 0.0;
	if (FMath::IsFinite(MaxHoldDuration) && MaxHoldDuration > 0.0f)
	{
		// 만료 콜백은 시작한 요청만 닫는다. Release도 서버 시각으로 같은 경계를 검사한다.
		AttackChargeExpiresAt = AttackChargeReadyAt + MaxHoldDuration;
		GetWorld()->GetTimerManager().SetTimer(AttackChargeExpirationTimer,
			FTimerDelegate::CreateUObject(this, &ARangedWeaponBase::ExpireAttackCharge, ActiveAttackChargeId),
			ChargeDuration + MaxHoldDuration, false);
	}
	return ActiveAttackChargeId;
}

void ARangedWeaponBase::ExpireAttackCharge(uint32 ChargeId)
{
	if (!IsAttackChargeActive(ChargeId) || !GetWorld())
	{
		return;
	}

	const double Remaining = AttackChargeExpiresAt - GetWorld()->GetTimeSeconds();
	if (Remaining > 0.0)
	{
		GetWorld()->GetTimerManager().SetTimer(AttackChargeExpirationTimer,
			FTimerDelegate::CreateUObject(this, &ARangedWeaponBase::ExpireAttackCharge, ChargeId),
			FMath::Max(static_cast<float>(Remaining), UE_KINDA_SMALL_NUMBER), false);
		return;
	}

	CancelAttackCharge(ChargeId);
}

bool ARangedWeaponBase::IsAttackChargeActive(uint32 ChargeId) const
{
	return HasAuthority() && FireMode == EWeaponFireMode::Charge
		&& ChargeId != 0 && ChargeId == ActiveAttackChargeId;
}

bool ARangedWeaponBase::IsAttackChargeReady(uint32 ChargeId) const
{
	if (!IsAttackChargeActive(ChargeId) || !GetWorld())
	{
		return false;
	}

	const double Now = GetWorld()->GetTimeSeconds();
	return Now >= AttackChargeReadyAt && (AttackChargeExpiresAt <= 0.0 || Now < AttackChargeExpiresAt);
}

bool ARangedWeaponBase::FireAttackCharge(uint32 ChargeId)
{
	if (!IsAttackChargeReady(ChargeId) || RequestedAttackChargeId != 0 || bIsAttacking || !CanAttack())
	{
		return false;
	}
	if (!CanOwnerChargeAttack() || AttackChargeController.Get() != WeaponOwner->GetController())
	{
		CancelAttackCharge(ChargeId);
		return false;
	}

	// 기존 발사 경로를 사용하되, 이 호출 중에만 해당 차징 ID의 사격을 허용한다.
	TGuardValue<uint32> Request(RequestedAttackChargeId, ChargeId);
	StartAttack();
	if (LastFiredAttackChargeId == ChargeId)
	{
		return true;
	}
	CancelAttackCharge(ChargeId);
	return false;
}

bool ARangedWeaponBase::ReleaseAttackCharge(uint32 ChargeId)
{
	if (FireAttackCharge(ChargeId))
	{
		return true;
	}
	CancelAttackCharge(ChargeId);
	return false;
}

bool ARangedWeaponBase::CancelAttackCharge(uint32 ChargeId)
{
	if (!IsAttackChargeActive(ChargeId))
	{
		return false;
	}
	StopAttack();
	return true;
}

float ARangedWeaponBase::GetAttackRetryDelay() const
{
	const UWorld* World = GetWorld();
	if (!World) return 0.05f;
	const FTimerManager& Timers = World->GetTimerManager();
	// 남아 있는 쿨다운을 건너뛰지 않고, 그중 가장 늦은 발사 허용 시각에 다시 확인한다.
	const float CooldownRemaining = FMath::Max(
		Timers.GetTimerRemaining(AttackCooldownTimerHandle),
		Timers.GetTimerRemaining(PostBurstCooldownTimerHandle));
	const float PreservedRemaining = static_cast<float>(PreservedAttackReadyAt - World->GetTimeSeconds());
	return FMath::Max(0.05f, FMath::Max(FMath::Max(CooldownRemaining, PreservedRemaining), GetReuseCooldownRemaining()));
}

const TCHAR* ARangedWeaponBase::GetAttackBlockReason() const
{
	if (!Super::CanAttack()) return TEXT("WeaponNotEquipped");
	if (bIsReloading) return TEXT("Reloading");
	if (!HasUsableAmmo()) return TEXT("EmptyMagazine");
	if (IsOnReuseCooldown()) return TEXT("ReuseCooldown");
	if (bOnPostBurstCooldown) return TEXT("PostBurstCooldown");
	if (bAttackOnCooldown || (GetWorld() && GetWorld()->GetTimeSeconds() < PreservedAttackReadyAt))
	{
		return TEXT("AttackCooldown");
	}
	return TEXT("WeaponState");
}

bool ARangedWeaponBase::IsOnReuseCooldown() const
{
	const UOutlierAbilitySystemComponent* AbilitySystem = Cast<UOutlierAbilitySystemComponent>(
		UAbilitySystemGlobals::GetAbilitySystemComponentFromActor(WeaponOwner));
	return AbilitySystem
		&& AbilitySystem->IsTimedCooldownActive(
			OutlierGameplayTags::Cooldown::Weapon::Reuse(),
			this);
}

float ARangedWeaponBase::GetReuseCooldownRemaining() const
{
	const UOutlierAbilitySystemComponent* AbilitySystem = Cast<UOutlierAbilitySystemComponent>(
		UAbilitySystemGlobals::GetAbilitySystemComponentFromActor(WeaponOwner));
	return AbilitySystem
		? AbilitySystem->GetTimedCooldownRemaining(
			OutlierGameplayTags::Cooldown::Weapon::Reuse(),
			this)
		: 0.0f;
}

void ARangedWeaponBase::StartAttack()
{
	if (Cast<APartnerCharacter>(WeaponOwner))
	{
		OUTLIER_LOG(Weapon,
			LogTemp,
			Log,
			TEXT("[PartnerWeaponVFX][StartAttack] Weapon=%s Authority=%d CanAttack=%d IsAttacking=%d Ammo=%d InfiniteAmmo=%d"),
			*GetNameSafe(this),
			HasAuthority() ? 1 : 0,
			CanAttack() ? 1 : 0,
			bIsAttacking ? 1 : 0,
			CurrentAmmo,
			bInfiniteAmmo ? 1 : 0);
	}

	if (!HasAuthority())
	{
		return;
	}

	if (bIsAttacking)
	{
		return;
	}

	if (!CanAttack() || (FireMode == EWeaponFireMode::Charge && !IsAttackChargeReady(RequestedAttackChargeId)))
	{
		return;
	}

	const bool bResumeTargetAttack = PreservedAttackReadyAt > 0.0;
	PreservedAttackReadyAt = 0.0;
	if (IWeaponMuzzleProvider* MuzzleProvider = Cast<IWeaponMuzzleProvider>(WeaponOwner);
		!bResumeTargetAttack && MuzzleProvider && MuzzleProvider->UsesIndependentMuzzleShots())
	{
		MuzzleProvider->ResetWeaponMuzzleSequence();
	}

	if (!bResumeTargetAttack)
	{
		CurrentBurstShotCount = 0;
		LastAttackMuzzleShotCount = 1;
	}
	bIsAttacking = true;
	PerformAttack(); // 첫 발 즉시 발사

	if (!bIsAttacking || !Super::CanAttack() || bIsReloading || bOnPostBurstCooldown || !HasUsableAmmo())
	{
		return;
	}

	// Attack state is set by ranged fire flow.

	if (bIsAutomatic)
	{
		GetWorld()->GetTimerManager().SetTimer(
			AutoFireTimerHandle,
			this,
			&ARangedWeaponBase::HandleAutoFire,
			GetAutomaticFireInterval(),
			true
		);
	}
}

void ARangedWeaponBase::StopAttack()
{
	Super::StopAttack();
	ActiveAttackChargeId = 0;
	AttackChargeController.Reset();
	AttackChargeExpiresAt = 0.0;
	PreservedAttackReadyAt = 0.0;
	LastAttackGroupReadyAt = 0.0;

	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(AttackChargeExpirationTimer);
		GetWorld()->GetTimerManager().ClearTimer(AutoFireTimerHandle);
		GetWorld()->GetTimerManager().ClearTimer(AttackCooldownTimerHandle);
	}

	bAttackOnCooldown = false;
	CurrentBurstShotCount = 0;
}

void ARangedWeaponBase::CancelEnemyAttackCycle()
{
	if (!HasAuthority()) return;
	// 가상 StopAttack으로 레이저 Charge/Trail도 먼저 닫고, 탄약과 GAS 재사용 제한은 유지한다.
	StopAttack();
	CancelReload();
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(PostBurstCooldownTimerHandle);
	}
	bOnPostBurstCooldown = false;
	CurrentBurstShotCount = 0;
}

void ARangedWeaponBase::ReleaseAttack()
{
	if (!HasAuthority()) return;
	Super::StopAttack();
	if (GetWorld()) GetWorld()->GetTimerManager().ClearTimer(AutoFireTimerHandle);
}

void ARangedWeaponBase::PauseTargetAttack()
{
	if (!HasAuthority() || !GetWorld()) return;
	const FTimerManager& Timers = GetWorld()->GetTimerManager();
	// 연사 Timer의 다음 호출은 발사 허용 시각과 다르다. 벽 때문에 건너뛴 콜백으로 대기를 늘리지 않는다.
	// 실제로 발사한 총구 그룹의 간격과 아직 남은 탄환 쿨다운만 보존한다.
	const double ReadyAt = FMath::Max(FMath::Max(PreservedAttackReadyAt, LastAttackGroupReadyAt),
		GetWorld()->GetTimeSeconds() + FMath::Max(0.0f, Timers.GetTimerRemaining(AttackCooldownTimerHandle)));
	const int32 BurstCount = CurrentBurstShotCount;
	StopAttack();
	PreservedAttackReadyAt = ReadyAt;
	CurrentBurstShotCount = BurstCount;
}

bool ARangedWeaponBase::IsOutsideEffectiveRange(const FVector& AimPoint) const
{
	FTransform Shot;
	return FMath::IsFinite(EffectiveRange) && EffectiveRange > 0.0f && !AimPoint.ContainsNaN()
		&& ResolveShotTransform(NAME_None, Shot)
		&& FVector::DistSquared(Shot.GetLocation(), AimPoint) > FMath::Square(EffectiveRange);
}

bool ARangedWeaponBase::HasClearTargetAttackPath(const AActor* Target, const FVector& AimPoint) const
{
	int32 Checks = 16;
	return HasClearTargetAttackPath(Target, AimPoint, Checks);
}

bool ARangedWeaponBase::HasClearTargetAttackPath(const AActor* Target, const FVector& AimPoint, int32& RemainingChecks) const
{
	const IWeaponMuzzleProvider* Provider = Cast<IWeaponMuzzleProvider>(WeaponOwner);
	const AAutoTurret* Turret = Cast<AAutoTurret>(WeaponOwner);
	if (Turret && !Turret->IsEnemyPossessed() && Provider && Provider->UsesIndependentMuzzleShots())
	{
		TArray<FName> Sockets;
		Provider->GetWeaponMuzzleSocketNames(false, Sockets);
		for (FName Socket : Sockets)
		{
			FTransform Shot;
			if (RemainingChecks < 2) return false;
			if (ResolveShotTransform(Socket, Shot)
				&& HasClearTargetAttackPathFrom(Target, AimPoint, Shot.GetLocation(), RemainingChecks)) return true;
		}
		return false;
	}
	FTransform Shot;
	return ResolveShotTransform(NAME_None, Shot)
		&& HasClearTargetAttackPathFrom(Target, AimPoint, Shot.GetLocation(), RemainingChecks);
}

bool ARangedWeaponBase::HasClearTargetAttackPathFrom(const AActor* Target, const FVector& AimPoint,
	const FVector& ShotOrigin, int32& RemainingChecks) const
{
	if (!HasAuthority() || !IsValid(Target) || !GetWorld() || !FMath::IsFinite(EffectiveRange)
		|| EffectiveRange <= 0.0f || AimPoint.ContainsNaN() || ShotOrigin.ContainsNaN()
		|| FVector::DistSquared(ShotOrigin, AimPoint) > FMath::Square(EffectiveRange)) return false;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(EnemyTargetAttackPath), false);
	AddWeaponTraceIgnoredActors(Params);
	// 실제 탄환 채널과 시야 차단을 함께 검사한다. 타깃 자신에게 닿는 것은 열린 사선이다.
	for (const ECollisionChannel Channel : {ECC_PhysicsBody, ECC_Visibility})
	{
		if (RemainingChecks <= 0) return false;
		--RemainingChecks;
		FHitResult Hit;
		if (GetWorld()->LineTraceSingleByChannel(Hit, ShotOrigin, AimPoint, Channel, Params)
			&& Hit.GetActor() != Target) return false;
	}
	return true;
}

AEnemyBase* ARangedWeaponBase::FindTargetAttackBlockingAlly(const AActor* Target, const FVector& AimPoint,
	int32& RemainingChecks, FVector& OutOrigin) const
{
	OutOrigin = FVector::ZeroVector;
	const AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner);
	if (!HasAuthority() || !Enemy || !IsValid(Target) || !GetWorld() || AimPoint.ContainsNaN()
		|| !FMath::IsFinite(EffectiveRange) || EffectiveRange <= 0.0f)
	{
		return nullptr;
	}
	TArray<FName, TInlineAllocator<4>> Sockets;
	const IWeaponMuzzleProvider* Provider = Cast<IWeaponMuzzleProvider>(WeaponOwner);
	if (Provider && Provider->UsesIndependentMuzzleShots())
	{
		TArray<FName> Names;
		Provider->GetWeaponMuzzleSocketNames(false, Names);
		Sockets.Append(Names);
	}
	else
	{
		Sockets.Add(NAME_None);
	}
	for (const FName Socket : Sockets)
	{
		FTransform Shot;
		if (!ResolveShotTransform(Socket, Shot)
			|| FVector::DistSquared(Shot.GetLocation(), AimPoint) > FMath::Square(EffectiveRange))
		{
			continue;
		}
		FCollisionQueryParams Params(SCENE_QUERY_STAT(EnemyCombatYieldBlocker), false);
		AddWeaponTraceIgnoredActors(Params);
		AEnemyBase* Ally = nullptr;
		bool bEnvironmentBlocked = false;
		// 실제 총구에서 먼저 만난 차단만 보고한다. 벽 뒤 동료를 비키게 하거나 환경을 무시하지 않는다.
		for (const ECollisionChannel Channel : {ECC_PhysicsBody, ECC_Visibility})
		{
			if (RemainingChecks <= 0)
			{
				return nullptr;
			}
			--RemainingChecks;
			FHitResult Hit;
			if (GetWorld()->LineTraceSingleByChannel(Hit, Shot.GetLocation(), AimPoint, Channel, Params)
				&& Hit.GetActor() != Target)
			{
				AEnemyBase* Other = Cast<AEnemyBase>(Hit.GetActor());
				if (Other && Other != Enemy && Other->GetGenericTeamId() == Enemy->GetGenericTeamId())
				{
					Ally = Other;
				}
				else
				{
					bEnvironmentBlocked = true;
				}
			}
		}
		if (Ally && !bEnvironmentBlocked)
		{
			OutOrigin = Shot.GetLocation();
			return Ally;
		}
	}
	return nullptr;
}

float ARangedWeaponBase::GetTargetBurstRemainingSeconds() const
{
	if (BurstShotCount <= 0)
	{
		return 0.5f;
	}
	// 독립 총구 그룹의 다음 간격도 실제 발사 수 × 단일 연사 간격이다.
	// 남은 탄 수를 사용하여 새 시도 구간이 이미 소비한 버스트를 다시 채우지 않게 한다.
	const float Interval = GetEffectiveAttackInterval();
	return FMath::IsFinite(Interval)
		? FMath::Max(0, BurstShotCount - CurrentBurstShotCount) * FMath::Max(Interval, KINDA_SMALL_NUMBER)
		: 0.0f;
}

bool ARangedWeaponBase::HasTargetAttemptPath(const AActor* Target, const FVector& AimPoint,
	FTargetAttemptPathEvidence* Evidence) const
{
	if (Evidence)
	{
		*Evidence = {};
	}
	const IWeaponMuzzleProvider* Provider = Cast<IWeaponMuzzleProvider>(WeaponOwner);
	TArray<FName> Sockets;
	if (Provider && Provider->UsesIndependentMuzzleShots())
	{
		Provider->GetWeaponMuzzleSocketNames(false, Sockets);
		if (Sockets.IsEmpty())
		{
			return false;
		}
	}
	else
	{
		Sockets.Add(NAME_None);
	}
	for (const FName Socket : Sockets)
	{
		FTransform Shot;
		int32 Checks = 16;
		FTargetAttemptPathEvidence MuzzleEvidence;
		if (ResolveShotTransform(Socket, Shot)
			&& HasTargetAttemptPathFrom(Target, AimPoint, Shot.GetLocation(), Checks, &MuzzleEvidence))
		{
			if (Evidence)
			{
				*Evidence = MuzzleEvidence;
			}
			return true;
		}
	}
	return false;
}

bool ARangedWeaponBase::HasTargetAttemptPathFrom(const AActor* Target, const FVector& AimPoint,
	const FVector& ShotOrigin, int32& RemainingChecks, FTargetAttemptPathEvidence* Evidence) const
{
	if (Evidence)
	{
		*Evidence = {};
	}
	FTargetAttemptPathEvidence FirstEnvironment;
	const AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner);
	if (!HasAuthority() || !Enemy || Enemy->IsEnemyPossessed() || !IsValid(Target) || !GetWorld()
		|| !FMath::IsFinite(EffectiveRange) || EffectiveRange <= 0.0f || AimPoint.ContainsNaN()
		|| ShotOrigin.ContainsNaN() || FVector::DistSquared(ShotOrigin, AimPoint) > FMath::Square(EffectiveRange))
	{
		return false;
	}
	RemainingChecks = FMath::Min(RemainingChecks, 16);
	// 채널별로 환경 컴포넌트만 건너뛰어 그 뒤의 동료도 검사한다.
	// 이 무시는 자격 검사에만 적용하며 실제 탄환의 충돌 Params에는 전달하지 않는다.
	for (const ECollisionChannel Channel : {ECC_PhysicsBody, ECC_Visibility})
	{
		FCollisionQueryParams Params(SCENE_QUERY_STAT(EnemyTargetAttemptPath), false);
		AddWeaponTraceIgnoredActors(Params);
		// 목표 캡슐이 관측 부위보다 앞에 있어도 그 사이의 벽/동료 검사를 생략하지 않는다.
		Params.AddIgnoredActor(Target);
		while (true)
		{
			if (RemainingChecks <= 0)
			{
				return false;
			}
			--RemainingChecks;
			FHitResult Hit;
			if (!GetWorld()->LineTraceSingleByChannel(Hit, ShotOrigin, AimPoint, Channel, Params))
			{
				break;
			}
			// 환경 이외의 개체 차단에는 예외를 주지 않는다. 적대 개체도 벽으로 취급하지 않는다.
			if (!Hit.GetActor() || Cast<APawn>(Hit.GetActor())
				|| Cast<IGenericTeamAgentInterface>(Hit.GetActor()) || !Hit.GetComponent())
			{
				return false;
			}
			if (!FirstEnvironment.Blocker.IsValid())
			{
				FirstEnvironment.Blocker = Hit.GetComponent();
				FirstEnvironment.ImpactPoint = Hit.ImpactPoint;
			}
			Params.AddIgnoredComponent(Hit.GetComponent());
		}
	}
	if (Evidence)
	{
		*Evidence = FirstEnvironment;
	}
	return true;
}

void ARangedWeaponBase::PerformAttack()
{
	const bool bChargedShot = FireMode == EWeaponFireMode::Charge;
	if (!HasAuthority() || (bChargedShot && !IsAttackChargeReady(RequestedAttackChargeId)))
	{
		return;
	}
	if (ReuseCooldown > 0.0f && IsOnReuseCooldown())
	{
		return;
	}
	// 자동 연사 Timer는 StateTree Tick 사이에도 실행된다. 실제 소비/발사 직전에 다시 검증한다.
	if (AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner);
		Enemy && Enemy->HasActiveTargetAttack() && !Enemy->RefreshTargetAttackForShot())
	{
		return;
	}

	if (!Super::CanAttack() || bIsReloading || bOnPostBurstCooldown || !HasUsableAmmo())
	{
		if (!HasUsableAmmo())
		{
			StopAttack();
		}
		return;
	}

	RefreshBloomSettingsFromState();

	IWeaponMuzzleProvider* MuzzleProvider = Cast<IWeaponMuzzleProvider>(WeaponOwner);
	const bool bIndependentMuzzleShots =
		MuzzleProvider && MuzzleProvider->UsesIndependentMuzzleShots();
	TArray<FName> MuzzleSockets;
	if (bIndependentMuzzleShots)
	{
		MuzzleProvider->GetWeaponMuzzleSocketNames(false, MuzzleSockets);
	}
	if (MuzzleSockets.IsEmpty())
	{
		if (bIndependentMuzzleShots)
		{
			UE_LOG(
				LogTemp,
				Error,
				TEXT("[WeaponMuzzleGroup] No socket matched the active group. Weapon=%s Owner=%s Group=%s"),
				*GetNameSafe(this),
				*GetNameSafe(WeaponOwner),
				*MuzzleProvider->GetWeaponMuzzleSocketName(false).ToString());
			StopAttack();
			return;
		}
		MuzzleSockets.Add(NAME_None);
	}

	LastAttackMuzzleShotCount = 0;
	// 같은 발사 그룹은 공격 시작의 은신 자격을 공유한다. 피해 전에 해제하여
	// 다섯 번째 처치가 새로 발동한 자동 은신을 발사 종료 시 다시 해제하지 않는다.
	TSharedPtr<FOutlierStealthSession> StealthSession;
	for (const FName MuzzleSocket : MuzzleSockets)
	{
		if ((BurstShotCount > 0 && CurrentBurstShotCount >= BurstShotCount)
			|| !HasUsableAmmo())
		{
			break;
		}
		// 독립 총구는 그룹 대표점으로 승인하지 않는다. 가려진 총구는 탄약/총구 순서를 소비하지 않는다.
		if (const AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner);
			Enemy && Enemy->HasActiveTargetAttack() && bIndependentMuzzleShots)
		{
			FTransform Shot;
			int32 Checks = 2;
			if (!ResolveShotTransform(MuzzleSocket, Shot))
			{
				continue;
			}
			// 시도 사격도 총구별로 승인한다. 정상 검사와 중복 실행하지 않아 16회 상한을 지킨다.
			const bool bPathAllowed = Enemy->IsTargetAttemptActive()
				? Enemy->CanUseTargetAttemptPathFrom(Enemy->GetTrackedTarget(), Shot.GetLocation())
				: HasClearTargetAttackPathFrom(Enemy->GetTrackedTarget(), Enemy->GetCombatAimPoint(Enemy->GetTrackedTarget()),
					Shot.GetLocation(), Checks);
			if (!bPathAllowed)
			{
				continue;
			}
			// 근접 예외는 총구별 각도만 완화한다. 위의 사선 검사와 기존 총구 위치/머리 방향 발사는 유지한다.
			if (const AAutoTurret* Turret = Cast<AAutoTurret>(Enemy);
				Turret && !Turret->CanFireWithoutTurretAimAlignment(Enemy->GetCombatAimPoint(Enemy->GetTrackedTarget())))
			{
				// 평행한 복수 총열은 머리의 공통 조준 방향으로 정렬한다. 각 총구에서 한 점으로
				// 수렴을 요구하면 근거리 시차만으로 모든 탄이 거절된다. 실제 탄도는 기존 머리 방향을 유지한다.
				const FVector Direction = Enemy->GetCombatAimPoint(Enemy->GetTrackedTarget()) - Turret->GetPawnViewLocation();
				const float Tolerance = FMath::Max(0.01f, Turret->GetTurretBehavior().AimToleranceDegrees);
				if (Direction.IsNearlyZero() || FVector::DotProduct(Direction.GetSafeNormal(), Shot.GetUnitAxis(EAxis::X))
					< FMath::Cos(FMath::DegreesToRadians(Tolerance)))
				{
					continue;
				}
			}
		}

		const bool bPartnerPistol = Cast<APartnerCharacter>(WeaponOwner) && GetWeaponType() == EWeaponType::Pistol;
		if (!bChargedShot && !bPartnerPistol)
		{
			if (LastAttackMuzzleShotCount == 0)
			{
				StealthSession = BeginStealthAttack();
			}
			ConsumeAmmo();
			if (AEnemyBase* Enemy = Cast<AEnemyBase>(WeaponOwner))
			{
				Enemy->NotifyTargetAttackShotConsumed();
			}
		}
		const bool bResolved = FireShotFromMuzzle(MuzzleSocket, LastAttackMuzzleShotCount == 0, StealthSession);
		if ((bPartnerPistol && !bResolved) || (bChargedShot && LastFiredAttackChargeId != RequestedAttackChargeId))
		{
			continue;
		}
		++CurrentBurstShotCount;
		++LastAttackMuzzleShotCount;
		if (bChargedShot)
		{
			break;
		}
	}

	if (LastAttackMuzzleShotCount <= 0)
	{
		StopAttack();
		return;
	}

	LastAttackGroupReadyAt = ReuseCooldown > 0.0f ? 0.0
		: GetWorld()->GetTimeSeconds() + GetAutomaticFireInterval();

	if (bIndependentMuzzleShots)
	{
		MuzzleProvider->AdvanceWeaponMuzzleSequence();
	}

	// 같은 그룹의 총구는 동일한 Bloom 값으로 방향을 계산하고, 발사된 탄환 수만큼 다음 Bloom을 누적한다.
	for (int32 ShotIndex = 0; ShotIndex < LastAttackMuzzleShotCount; ++ShotIndex)
	{
		ApplyBloomPerShot();
	}
	ApplyRecoil();
	const bool bTriggersPistolAutoReload =
		GetWeaponType() == EWeaponType::Pistol && !bInfiniteAmmo && CurrentAmmo == 0 && CanReload();
	ClientNotifyShotFired(
		GetNormalizedLastShotDirection(),
		LastCalculatedControlRecoil,
		bHasActiveRecoilProfile ? ActiveRecoilProfile.ControlKickInterpSpeed : 0.0f,
		LastWeaponCameraShakeScale,
		LastWeaponCameraShakeDuration,
		LastResolvedShot.ShotId,
		LastResolvedShot.EquipmentRevision,
		LastResolvedShot.Shooter,
		bTriggersPistolAutoReload);

	if (AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner))
	{
		Shooter->HandleFireShotAnimation();
	}

	StartAttackCooldown();
	StartReuseCooldown();

	if (BurstShotCount > 0 && CurrentBurstShotCount >= BurstShotCount)
	{
		StopAttack();
		StartPostBurstCooldown();
	}
	else if (bChargedShot)
	{
		ReleaseAttack();
	}

	if (!bInfiniteAmmo && CurrentAmmo == 0 && CanReload())
	{
		if (AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner))
		{
			Shooter->HandleAutoReloadRequested();
		}
		else if (APartnerCharacter* Partner = Cast<APartnerCharacter>(WeaponOwner))
		{
			Partner->HandleAutoReloadRequested();
		}
	}

}
