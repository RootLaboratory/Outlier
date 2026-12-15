// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Weapon/WeaponBase.h"
#include "Weapon/WeaponRecoilCalculation.h"
#include "Weapon/WeaponRecoilRow.h"
#include "Weapon/WeaponBloomRow.h"
#include "Engine/DataTable.h"
#include "RangedWeaponBase.generated.h"

struct FOutlierDamageRequest;
class UProjectionMarkDefinition;
class UTrailEffectDefinition;
class ULocalPlayerUISubSystem;
class USoundDefinition;
class UWeaponFeedbackDefinition;
class UStaticMesh;
class UStaticMeshComponent;
class AShooterCharacter;
class AEnemyBase;
class UEnemyRoomSubsystem;
struct FOutlierStealthSession;

// 같은 차단 조건의 시도 사용 기록을 비교할 실제 환경 접촉이다. 관측/발사 권한은 보관하지 않는다.
struct FTargetAttemptPathEvidence
{
	TWeakObjectPtr<UPrimitiveComponent> Blocker;
	FVector ImpactPoint = FVector::ZeroVector;
};

// 서버에서 확정한 한 탄의 결과다. 수신 시점의 총구로 월드 탄도를 다시 만들지 않는다.
USTRUCT()
struct FWeaponShotSnapshot
{
	GENERATED_BODY()
	UPROPERTY() uint32 ShotId = 0;
	UPROPERTY() uint32 EquipmentRevision = 0;
	UPROPERTY() float ServerTime = 0.0f;
	UPROPERTY() TObjectPtr<ACharacter> Shooter = nullptr;
	UPROPERTY() FVector_NetQuantize100 Start = FVector::ZeroVector;
	UPROPERTY() FVector_NetQuantizeNormal BaseDirection = FVector::ForwardVector;
	UPROPERTY() FVector_NetQuantizeNormal Direction = FVector::ForwardVector;
	UPROPERTY() FVector_NetQuantize100 End = FVector::ZeroVector;
	UPROPERTY() FVector_NetQuantizeNormal ImpactNormal = FVector::UpVector;
	UPROPERTY() TObjectPtr<AActor> HitActor = nullptr;
	UPROPERTY() FName MuzzleSocket = NAME_None;
	UPROPERTY() FVector2D NormalizedShotDirection = FVector2D::ZeroVector;
	UPROPERTY() bool bHasImpact = false;
	UPROPERTY() bool bShooterWallShot = false;
	UPROPERTY() bool bOccluded = false;
	UPROPERTY() bool bStartPenetrating = false;
	UPROPERTY() uint8 Surface = 0;
	UPROPERTY() FGameplayTag ImpactContext;
};
/**
 * 
 */
UCLASS(Abstract)
class OUTLIER_API ARangedWeaponBase : public AWeaponBase
{
	GENERATED_BODY()
	friend class FPartnerRebootInputTest;
	friend class FOutlierGasWeaponReuseCooldownTest;
	friend class UShooterCombatComponent;
	friend struct FWallShotProbeAccess;

public:
	ARangedWeaponBase();

	virtual void OnConstruction(const FTransform& Transform) override;

protected:
	virtual bool UsesShooterWallShot() const { return true; }
	bool ResolveShooterOcclusion(const FVector& View, const FVector& Start,
		const FCollisionQueryParams& Params, FHitResult& OutHit) const;
	bool TraceShooterShot(const FVector& Start, const FVector& End,
		const FCollisionQueryParams& Params, FHitResult& OutHit) const;
	uint32 NextShotId = 0;
	uint32 LastPresentedShotId = 0;
	uint64 PresentedShotMask = 0;
	uint32 LastOwnerFeedbackShotId = 0;
	double LastRoundAimGripHoldUntil = 0.0;
	mutable bool bWarnedShotFallback = false;
	UPROPERTY(Transient) FWeaponShotSnapshot LastResolvedShot;
	void ApplyOwnerDamageModifiers(FOutlierDamageRequest& Request) const;

	// 1탄창
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Ammo")
	int32 MagazineSize = 30;

	UPROPERTY(ReplicatedUsing = OnRep_CurAmmo, EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Ammo")
	int32 CurrentAmmo = 30;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Weapon|Ammo")
	uint8 bInfiniteAmmo : 1 = false;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Sight")
	UStaticMesh* SightMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Sight")
	UStaticMeshComponent* FirstSight = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Sight")
	UStaticMeshComponent* ThirdSight = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Sight")
	UStaticMeshComponent* ShadowSight = nullptr;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Sight")
	FName SightSocketName = FName("Sight");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Magazine")
	UStaticMesh* MagazineMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Magazine")
	UStaticMeshComponent* FirstHandMagazineMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Magazine")
	UStaticMeshComponent* ThirdHandMagazineMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Magazine")
	UStaticMeshComponent* ShadowHandMagazineMesh = nullptr;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Magazine")
	FName LeftHandMagazineSocketName = FName("Magazine");

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Weapon|Cooldown")
	float ReuseCooldown = 0.0f;

	// 탄약이 양수에서 0으로 바뀔 때 소유자에게 재생한다. 기본 태그는 Rifle에만 지정한다.
	UPROPERTY(EditDefaultsOnly, Category = "Weapon|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag EmptyAudioContextTag;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Burst", meta = (ClampMin = "0"))
	int32 BurstShotCount = 0;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Burst", meta = (ClampMin = "0.0"))
	float PostBurstCooldownSeconds = 0.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Fire")
	float RecoilMultiplier = 1.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Fire")
	FName MuzzleSocketName = TEXT("Muzzle");

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Weapon|Recoil")
	FWeaponRecoilRow ActiveRecoilProfile;

	// Bloom : 탄퍼짐

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Weapon|Bloom")
	float BloomCurrent = 0.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Bloom")
	float BloomMin = 0.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Bloom")
	float BloomMax = 7.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Bloom")
	float BloomPerShot = 0.5f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Bloom")
	float BloomRecoveryRate = 5.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Bloom")
	float AimBloomMultiplier = 0.6f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Fire")
	uint8 bIsAutomatic : 1 = true;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Weapon|Ammo")
	uint8 bIsReloading : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Weapon|Ammo")
	uint8 bIsAiming : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Weapon|Fire")
	uint8 bAttackOnCooldown : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Weapon|Burst")
	uint8 bOnPostBurstCooldown : 1 = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Decal")
	TObjectPtr<UProjectionMarkDefinition> WeaponDecal;

	// 시점별 크기 보정은 이 Definition 이 갖는다 ( First/ThirdPersonScaleMultiplier ).
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Effect")
	TObjectPtr<UTrailEffectDefinition> WeaponMuzzle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Effect")
	TObjectPtr<UTrailEffectDefinition> WeaponTrail; 

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sound")
	TObjectPtr<USoundDefinition> GunSound; 

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Data")
	TObjectPtr<UDataTable> WeaponBloomTable;

	UPROPERTY(Transient)
	TObjectPtr<UDataTable> CoreBloomTable;

	UPROPERTY(Transient)
	TObjectPtr<UDataTable> CoreRecoilTable;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Data")
	FName BloomProfileId;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Data|Recoil")
	FDataTableRowHandle HipRecoilDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Data|Recoil")
	FDataTableRowHandle ADSRecoilDataRow;

	// Hip/ADS 구분이 없는 빙의 드론 등의 무기는 이 Row만 지정한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Data|Recoil")
	FDataTableRowHandle DefaultRecoilDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Data")
	TObjectPtr<UWeaponFeedbackDefinition> FeedbackDefinition;

	float StunDurationSeconds = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ADS|Sight")
	FName SightAimScalarParamName = TEXT("Flag");

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> SightAimMIDs;

	// 과충전( State.WeaponOvercharged ) 동안 무기 머티리얼에 0 -> 1 로 실어 보낼 스칼라 파라미터.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Overcharge")
	FName OverchargeEmissiveScalarParamName = TEXT("EmissiveStrength");

	// 0 -> 1 ( 및 1 -> 0 ) 도달까지 걸리는 시간. 0 이하면 즉시 반영한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Weapon|Overcharge")
	float OverchargeEmissiveRampSeconds = 0.35f;

	// 연출 전용이라 복제하지 않는다. 각 머신이 태그 이벤트를 받아 자기 MID 를 직접 굴린다.
	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> OverchargeEmissiveMIDs;

	float OverchargeEmissiveAlpha = 0.0f;
	float OverchargeEmissiveTargetAlpha = 0.0f;

	FTimerHandle AutoFireTimerHandle;
	FTimerHandle AttackCooldownTimerHandle;
	FTimerHandle PostBurstCooldownTimerHandle;
	FTimerHandle BloomRecoveryTimerHandle;
	FTimerHandle RecoilResetTimerHandle;
	FTimerHandle LocalControlKickTimerHandle;

	FWeaponRecoilRow CachedHipRecoilProfile;
	FWeaponRecoilRow CachedADSRecoilProfile;
	FWeaponRecoilRow CachedAnyRecoilProfile;
	FWeaponRecoilRuntimeState RecoilRuntimeState;
	FVector2D PendingLocalControlRecoil = FVector2D::ZeroVector;
	FVector2D LastCalculatedControlRecoil = FVector2D::ZeroVector;
	float LocalControlKickInterpSpeed = 100.0f;
	float LocalControlKickElapsedTime = 0.0f;
	float LastWeaponCameraShakeScale = 0.0f;
	float LastWeaponCameraShakeDuration = 0.0f;
	uint32 RecoilShotSequence = 0;
	uint8 bHasCachedHipRecoilProfile : 1 = false;
	uint8 bHasCachedADSRecoilProfile : 1 = false;
	uint8 bHasCachedAnyRecoilProfile : 1 = false;
	uint8 bHasActiveRecoilProfile : 1 = false;

	FVector LastShotBaseDirection = FVector::ForwardVector;
	FVector LastShotDirection = FVector::ForwardVector;
	float LastShotSpreadDegrees = 0.0f;
	int32 CurrentBurstShotCount = 0;
	int32 LastAttackMuzzleShotCount = 1;
	// AI의 일시 중단만 사용하는 재개 시각. 일반 StopAttack은 기존처럼 완전히 초기화한다.
	double PreservedAttackReadyAt = 0.0;
	// 실제 발사한 총구 그룹의 다음 허용 시각. 발사하지 못한 연사 콜백은 갱신하지 않는다.
	double LastAttackGroupReadyAt = 0.0;
	uint8 bHasLastShotDirection : 1 = false;

protected:
	virtual void InitializeFromDataTables() override;

	void InitializeBloomFromDataTable(FName CoreBloomProfileId);
	void InitializeRecoilFromDataTable(FName RecoilProfileId);
	virtual void ApplyFeedbackDefinition();
	// 실제 서버 충돌 결과를 사용하는 파생 무기의 연출 확장점.
	virtual void OnHitscanShotResolved(const FVector& ShotStart, const FVector& TraceEnd, const FVector& ImpactNormal,
		bool bHasImpact, FName FiredMuzzleSocketName) {}
	virtual bool ShouldPlayDefaultFireFX() const { return true; }
	virtual bool ResolveShotTransform(FName FiredMuzzleSocketName, FTransform& OutTransform) const;

	void ApplySightMesh();
	void HideSightPresentation();
	void ApplyMagazineMeshSettings();
	void HideHandMagazine();
	virtual void RefreshBloomSettingsFromState();
	void RefreshRecoilSettingsFromState();
	TArray<FWeaponBloomRow> CachedBloomRows;
	TOptional<FWeaponBloomRow> CachedDefaultBloomRow;
	void ApplyBloomSettings(const FWeaponBloomRow& Row);
	FVector2D GetNormalizedLastShotDirection() const;
	void ApplyLocalRecoilPresentation(
		const FVector2D& NormalizedShotDirection,
		const FVector2D& ControlRecoilDelta,
		float ControlKickInterpSpeed,
		float CameraShakeScale,
		float CameraShakeDuration);
	void ApplyAuthoritativeControlRecoil(const FVector2D& ControlRecoilDelta);
	void QueueLocalControlRecoil(const FVector2D& ControlRecoilDelta, float ControlKickInterpSpeed);
	void HandleLocalControlKick();
	void ApplyControlRotationDelta(const FVector2D& ControlRecoilDelta) const;
	void ResetRecoilRuntimeState();

	void HandleAutoFire();
	float GetAutomaticFireInterval() const;
	float GetEffectiveAttackInterval() const;
	bool IsWeaponOvercharged() const;
	bool IsDirectCoreAim(const FVector& ViewLocation, const FVector& ViewDirection,
		const FCollisionQueryParams& Params) const;
	AEnemyBase* SelectAutoAimTarget(const AShooterCharacter* Shooter, const FVector& ViewLocation,
		const FRotator& ViewRotation, const FVector& ShotStart, const FCollisionQueryParams& Params);
	bool HasOpenBodyPath(AEnemyBase* Target, const FVector& Start,
		const FCollisionQueryParams& Params) const;
	// 등록 목록과 후보 버퍼를 재사용하되, 선택 결과는 발사 사이에 보관하지 않는다.
	TWeakObjectPtr<UEnemyRoomSubsystem> AutoAimEnemyRegistry;
	TArray<AEnemyBase*> AutoAimCandidateBuffer;
	bool HasUsableAmmo() const;
	void StartAttackCooldown();
	void ResetAttackCooldown();
	void StartReuseCooldown();
	void StartPostBurstCooldown();
	void FinishPostBurstCooldown();
	void EnsureBloomRecoveryTimer();
	void HandleBloomRecoveryTimer();
	void CacheSightAimMaterials();
	void CacheOverchargeEmissiveMaterials();
	void ApplyOverchargeEmissiveAlpha();

	// 소유자의 현재 과충전 상태를 보간 없이 그대로 가져온다 ( 장착 / 관련성 복구 시점용 ).
	void RefreshOverchargeEmissiveFromOwner();

	void ReportArenaWideNoise(ACharacter* OwnerCharacter);
	bool TryResolveWallOffsetMuzzleShot(
		ACharacter* OwnerCharacter,
		FName FiredMuzzleSocketName,
		const FVector& ViewLocation,
		const FRotator& ViewRotation,
		FVector& OutStart,
		FVector& OutDirection) const;

public:
	virtual void BeginPlay() override;

	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const;
	virtual void OnEquipped(ACharacter* NewOwner) override;
	virtual void OnUnequipped() override;
	virtual void OnDropped(const FTransform& DropTransform, AFirstPersonCharacter* DroppedBy = nullptr) override;
	virtual void ShowEquippedPresentation() override;
	virtual void RefreshShadowWeaponPresentation() override;

	virtual bool CanAttack() const override;
	bool IsAutomaticFire() const { return bIsAutomatic; }
	// 입력을 놓은 뒤 보존된 첫 발만 실행할 때 연사만 끝내고 이미 시작한 쿨다운은 유지한다.
	void ReleaseAttack();
	virtual void StartAttack() override;
	virtual void StopAttack() override;
	// 서버 호출자는 시작 시 받은 ID로만 해당 차징을 발사하거나 취소한다.
	uint32 BeginAttackCharge(float Duration, float MaxHoldDuration = 0.0f);
	bool IsAttackChargeActive(uint32 ChargeId) const;
	bool IsAttackChargeReady(uint32 ChargeId) const;
	bool FireAttackCharge(uint32 ChargeId);
	bool ReleaseAttackCharge(uint32 ChargeId);
	bool CancelAttackCharge(uint32 ChargeId);
	// 해킹처럼 공격 수명을 끊는 경계에서는 이전 버스트의 회복까지 새 행동에 넘기지 않는다.
	void CancelEnemyAttackCycle();
	void PauseTargetAttack();
	bool HasClearTargetAttackPath(const AActor* Target, const FVector& AimPoint) const;
	AEnemyBase* FindTargetAttackBlockingAlly(const AActor* Target, const FVector& AimPoint,
		int32& RemainingChecks, FVector& OutOrigin) const;
	bool HasClearTargetAttackPath(const AActor* Target, const FVector& AimPoint, int32& RemainingChecks) const;
	bool HasClearTargetAttackPathFrom(const AActor* Target, const FVector& AimPoint,
		const FVector& ShotOrigin, int32& RemainingChecks) const;
	// 환경 차단만 허용하는 별도 검사다. 벽 뒤 동료까지 확인하며 조회 상한 소진은 실패다.
	bool HasTargetAttemptPath(const AActor* Target, const FVector& AimPoint,
		FTargetAttemptPathEvidence* Evidence = nullptr) const;
	bool HasTargetAttemptPathFrom(const AActor* Target, const FVector& AimPoint,
		const FVector& ShotOrigin, int32& RemainingChecks, FTargetAttemptPathEvidence* Evidence = nullptr) const;
	bool IsOutsideEffectiveRange(const FVector& AimPoint) const;
	float GetEffectiveRange() const { return EffectiveRange; }
	virtual void PerformAttack() override;
	bool HasFixedBurst() const { return BurstShotCount > 0; }
	float GetTargetBurstRemainingSeconds() const;
	int32 GetCurrentBurstShotCount() const { return CurrentBurstShotCount; }
	bool IsOnPostBurstCooldown() const { return bOnPostBurstCooldown; }
	// 공격이 중간에 취소돼도 정상 버스트와 같은 후딜레이를 적용한다.
	void ForcePostBurstCooldown();
	// 대상 교체로 버스트를 닫을 때 기존 연사 기한과 이미 시작한 회복을 유지한다.
	void ForceTargetAttackPostBurstCooldown();

	virtual bool CanReload() const;
	virtual void Reload();
	virtual void BeginReload();
	virtual void FinishReload();
	virtual void CancelReload();
	virtual void ConsumeAmmo();
	virtual void FireShot();
	virtual void ApplyRecoil();
	virtual void ApplyBloomPerShot();
	virtual void RecoverBloom(float DeltaTime);
	virtual float GetCurrentSpread() const;
	int32 GetCurrentAmmo() const { return CurrentAmmo; }
	bool ShouldHoldLastRoundAimGrip() const;
	int32 GetMagazineSize() const { return MagazineSize; }
	void RestoreCheckpointAmmo(int32 SavedAmmo);
	void RefillMagazineForWeaponOvercharge();
	void RefillMagazine();
	float GetAttackRetryDelay() const;
	const TCHAR* GetAttackBlockReason() const;
	void ResetForEnemyPoolLease();

	// 과충전 연출 : 태그가 서버 / 오너 / 시뮬레이티드 프록시 모두에 복제되므로
	// 별도의 Multicast RPC 없이 각 머신이 자기 1인칭 + 3인칭 MID 를 직접 갱신한다.
	void SetOverchargeEmissiveActive(bool bActive);
	void SnapOverchargeEmissive(float Alpha);
	float GetOverchargeEmissiveAlpha() const { return OverchargeEmissiveAlpha; }

	virtual void SetAiming(bool bAiming);
	void CancelLocalRecoilPresentation();

	virtual void AttachWeaponMeshesToOwner(AWeaponBase* Weapon, ACharacter* NewOwner) override;

	void AttachMagazineToLeftHand(AShooterCharacter* Shooter);
	void AttachMagazineToWeapon();
	UStaticMeshComponent* GetFirstSightMesh() const;
	FName GetMuzzleSocketName() const { return MuzzleSocketName; }
	void SetSightAimMaterialFlag(bool bAiming);

	UFUNCTION(BlueprintPure, Category = "Weapon|Ammo")
	bool IsReloading() const { return bIsReloading; }

	UFUNCTION(BlueprintPure, Category = "Weapon|Cooldown")
	bool IsOnReuseCooldown() const;

	UFUNCTION(BlueprintPure, Category = "Weapon|Cooldown")
	float GetReuseCooldownRemaining() const;

	UFUNCTION(BlueprintPure, Category = "Weapon|Cooldown")
	float GetReuseCooldown() const { return ReuseCooldown; }

	UFUNCTION()
	void OnRep_CurAmmo();

	int32 ResolveADSBlurStencil();

protected:
	float CoreChargeDurationSeconds = 0.0f;
	float CoreMaxChargeHoldSeconds = 0.0f;
	void UpdateLocalAmmoUI() const;

	// Shooter 는 슈트를 얻기 전까지 MainWidget 이 꺼져 있다. 그 구간에 총을 주워도
	// 탄약 숫자만 따로 올라오면 안 되므로 푸시 자체를 막는다.
	// Partner 무기는 슈트 지급이 유일 경로라 별도 게이트가 필요 없다.
	bool CanPushAmmoUI() const;
	virtual void OnRep_EquippedState() override;

	UFUNCTION(Client, Unreliable)
	void ClientNotifyShotFired(
		FVector2D NormalizedShotDirection,
		FVector2D ControlRecoilDelta,
		float ControlKickInterpSpeed,
		float CameraShakeScale,
		float CameraShakeDuration,
		uint32 ShotId,
		uint32 EquipmentRevision,
		ACharacter* FiredBy,
		bool bTriggersAutoReload);

	// 서버에서 확정한 약점 피격 결과를 무기 소유 클라이언트의 크로스헤어에 전달한다.
	UFUNCTION(Client, Unreliable)
	void ClientNotifyAttackSign(bool bCriticalHit);
	virtual void ClientNotifyAttackSign_Implementation(bool bCriticalHit);

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastPlayFireFX(const FWeaponShotSnapshot& Shot);

	void PlayThirdPersonFireFX(FVector TraceEnd, FVector ImpactNormal, AActor* Hit, FName FiredMuzzleSocketName, bool bPlayTrail = true);

	void PlayFirstPersonFireFX(FVector TraceEnd, FVector ImpactNormal, AActor* Hit, FName FiredMuzzleSocketName, bool bPlayTrail = true);

	void ResolveMuzzleTransforms(bool bFirstPerson, FName FiredMuzzleSocketName,
		TArray<FTransform>& OutMuzzleTransforms) const;
	TSharedPtr<FOutlierStealthSession> BeginStealthAttack();
	bool FireShotFromMuzzle(FName FiredMuzzleSocketName, bool bPlayShotSound,
		const TSharedPtr<FOutlierStealthSession>& StealthSession);

	ULocalPlayerUISubSystem* GetLocalUISubsystem() const; //Helper

private:
	friend class FOutlierWeaponChargeReleaseTest;
	void ExpireAttackCharge(uint32 ChargeId);
	bool CanOwnerChargeAttack() const;
	bool bReportedMissingWeaponAudioContext = false;

	TWeakObjectPtr<AController> AttackChargeController;
	double AttackChargeReadyAt = 0.0;
	double AttackChargeExpiresAt = 0.0;
	FTimerHandle AttackChargeExpirationTimer;
	uint32 NextAttackChargeId = 0;
	uint32 ActiveAttackChargeId = 0;
	uint32 RequestedAttackChargeId = 0;
	uint32 LastFiredAttackChargeId = 0;
};
