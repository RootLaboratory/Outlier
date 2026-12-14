#pragma once

#include "CoreMinimal.h"
#include "Enemy/EnemyBase.h"
#include "Engine/EngineTypes.h"
#include "Interface/WeaponMuzzleProvider.h"
#include "Perception/AISightTargetInterface.h"
#include "AutoTurret.generated.h"

class USceneComponent;
class UOutlierShieldAttributeSet;
class UPartnerShieldRecipientComponent;
class UBoxComponent;
class UAnimMontage;
class USkeletalMeshComponent;
class USkeletalMesh;
struct FEnemyRecoverTurretImpactOffsetTask;

UENUM(BlueprintType)
enum class EAutoTurretImpactReactionMode : uint8
{
	ConcurrentOffsetRecovery UMETA(DisplayName = "Concurrent Offset Recovery"),
	StateTreeInterrupt UMETA(DisplayName = "StateTree Impact Reaction")
};

UENUM(BlueprintType)
enum class EAutoTurretLifecycleState : uint8
{
	// Room Wave가 수명을 시작하고, 사망 메시가 영구 상태로 남는 전체 흐름을 한 값으로 표현한다.
	WaitingForWave UMETA(DisplayName = "Waiting For Wave"),
	Deploying UMETA(DisplayName = "Deploying"),
	Active UMETA(DisplayName = "Active"),
	DeadPresentation UMETA(DisplayName = "Dead Presentation"),
	DeadPersistent UMETA(DisplayName = "Dead Persistent")
};

USTRUCT()
struct FAutoTurretLifecycleSnapshot
{
	GENERATED_BODY()

	UPROPERTY()
	EAutoTurretLifecycleState State = EAutoTurretLifecycleState::WaitingForWave;

	UPROPERTY()
	int32 GameplayGeneration = INDEX_NONE;

	UPROPERTY()
	int32 ActivationSerial = 0;
};

USTRUCT(BlueprintType)
struct OUTLIER_API FAutoTurretOutlineExclusion
{
	GENERATED_BODY()

	// BP 기본값의 드롭다운은 OutlierEditor에서 제공한다. 저장된 변수명은 런타임의
	// 실제 터렛 컴포넌트로 해석하므로 인스턴스 포인터나 별도 렌더 설정을 저장하지 않는다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outline",
		meta = (ToolTip = "Select a skeletal mesh component on this turret. Mesh is the body; TurretHeadMesh is the head."))
	FComponentReference MeshComponent;

	// 같은 슬롯을 공유하는 섹션은 모두 제외된다. 해치만 제외하려면 전용 슬롯을 지정한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Outline")
	TArray<FName> MaterialSlotNames;
};

USTRUCT(BlueprintType)
struct OUTLIER_API FAutoTurretBehaviorRow : public FTableRowBase
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aim", meta = (ClampMin = "0.0"))
	float DefaultRotationSpeedDegrees = 150.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aim", meta = (ClampMin = "0.0"))
	float AttackRotationSpeedDegrees = 30.0f;

	// 기존 Row 호환용 Yaw 필드. 탐색/확인/공격은 모두 좌우 전 방향으로 회전한다.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aim", meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float MaxYawDegrees = 180.0f;

	// 기존 Row 직렬화 호환용이다. MaxYawDegrees와 함께 실제 회전을 제한하지 않는다.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aim", meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float AttackMaxYawDegrees = 180.0f;

	// 아래쪽 회전 한계. 위쪽은 모든 종류에서 +90도로 고정한다.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aim", meta = (ClampMin = "0.0", ClampMax = "90.0"))
	float MaxPitchDegrees = 60.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Aim", meta = (ClampMin = "0.0"))
	float AimToleranceDegrees = 1.0f;

	// 머리 피벗에서 이 거리 안이면 정확한 정렬을 기다리지 않고 실제 총구 방향으로 발사한다. 0은 비활성화다.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Attack", meta = (ClampMin = "0.0", Units = "cm"))
	float CloseRangeFireDistance = 150.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Attack", meta = (ClampMin = "0.0"))
	float TelegraphDuration = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Attack", meta = (ClampMin = "0.0"))
	float BeamPresentationDuration = 0.25f;

	// 레이저 저격 Task가 빔 표시를 끝낸 뒤 기다리는 시간. 무기 쿨다운과 중복하지 않는다.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Attack", meta = (ClampMin = "0.0"))
	float RecoveryDuration = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Search", meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float SearchYawDegrees = 45.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Search", meta = (ClampMin = "-89.0", ClampMax = "89.0"))
	float SearchMinPitchDegrees = -10.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Search", meta = (ClampMin = "-89.0", ClampMax = "89.0"))
	float SearchMaxPitchDegrees = 20.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Search", meta = (ClampMin = "-89.0", ClampMax = "89.0"))
	float SearchNeutralPitchDegrees = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Search", meta = (ClampMin = "0.0"))
	float SearchHalfCycleDuration = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Impact", meta = (ClampMin = "0.0", ClampMax = "90.0"))
	float MaxImpactYawDegrees = 30.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Impact", meta = (ClampMin = "0.0", ClampMax = "90.0"))
	float MaxImpactPitchDegrees = 22.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Impact", meta = (ClampMin = "0.0"))
	float ImpactHoldDuration = 0.4f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Impact", meta = (ClampMin = "0.0"))
	float ImpactRecoverySpeedDegrees = 12.0f;
};

// Wave 시점에 활성화되는 맵 배치 전용 Enemy다. EnemyPool에는 등록하지 않는다.
UCLASS()
class OUTLIER_API AAutoTurret : public AEnemyBase, public IWeaponMuzzleProvider, public IAISightTargetInterface
{
	GENERATED_BODY()
	friend class FEnemyHackEffectGameplayTest;
	friend class FAutoTurretHackingTest;
#if WITH_DEV_AUTOMATION_TESTS
	friend class FEnemyHitClueLifecycleTest;
	friend class FEnemyAdaptationGenerationDamageTest;
	friend class FOutlierGasShooterStealthUpgradeTest;
	friend class FAutoTurretOutlineEligibilityTest;
	// 격리 네트워크 검증에서 실제 전개 시작·완료 경로를 호출한다.
	friend class AHackTargetPointNetworkProbe;
#endif

public:
	AAutoTurret();
	static bool IsTurretDiagnosticsEnabled();
	virtual bool IsHackingInProgress() const override { return bHackingActive || bFinalizingHacking; }
	// Task 식별자는 요청자의 RequestId와 별개다. 같은 대상 재사용에서도 옛 Exit를 구분한다.
	uint32 GetHackingRequestId() const { return HackingEpisodeId; }
	bool EnterHackingState(uint32 EpisodeId);
	bool TryFinishHacking(uint32 EpisodeId);
	void LeaveHackingState(uint32 EpisodeId);
	virtual bool DeferHackCompletion(const FHackResultContext& Context,
		TFunction<void(const FHackResultContext&)> Completion) override;
	virtual void EnterStun() override;
	virtual void RestoreStateAfterStun() override;
	virtual void UnPossessed() override;
	uint32 BeginTurretAttackExecution(AActor* Target = nullptr);
	virtual void ForgetPresentationTarget(AActor* TargetActor) override;
	bool IsTurretAttackExecutionCurrent(uint32 ExecutionId) const;
	void FinishTurretAttackExecution(uint32 ExecutionId);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual float ReceiveOutlierDamage(const FOutlierDamageRequest& Request) override;
	virtual FGenericTeamId GetGenericTeamId() const override;
	virtual FVector GetPawnViewLocation() const override;
	virtual FVector GetHackTargetLocation() const override;
	virtual EScanRevealCondition GetScanRevealCondition() const override { return EScanRevealCondition::RevealHackable; }
	virtual FVector GetCombatAimPoint(const AActor* TargetActor) const override;
	virtual UAISense_Sight::EVisibilityResult CanBeSeenFrom(const FCanBeSeenFromContext& Context,
		FVector& OutSeenLocation, int32& OutNumberOfLoSChecksPerformed, int32& OutNumberOfAsyncLosCheckRequested,
		float& OutSightStrength, int32* UserData = nullptr,
		const FOnPendingVisibilityQueryProcessedDelegate* Delegate = nullptr) override;
	bool TryGetObservedSightPoint(const AActor* Observer, FVector& OutPoint, bool bRequireCurrentSight = false) const;
	virtual FRotator GetViewRotation() const override;
	virtual void TickHitResponse(float DeltaTime) override;
	virtual void ClearHitClues() override;
	virtual void OnDirectSightForHitResponse(const FVector& ObservedLocation) override;
	bool IsTurretGuardRotationActive() const { return bHitGuardRotationActive; }
	virtual bool CanUseEnemyPerception() const override;
	virtual bool UsesHearingPerception() const override { return false; }
	virtual bool CanUseRoomTargetSharing() const override;
	virtual USkeletalMeshComponent* GetWeaponMuzzleComponent(bool bFirstPerson) const override;
	virtual FName GetWeaponMuzzleSocketName(bool bFirstPerson) const override;
	virtual void GetWeaponMuzzleSocketNames(bool bFirstPerson, TArray<FName>& OutSocketNames) const override;
	virtual bool UsesIndependentMuzzleShots() const override;
	virtual void ResetWeaponMuzzleSequence() override;
	virtual void AdvanceWeaponMuzzleSequence() override;
	virtual void ApplyExplosionReaction(const FVector& ExplosionOrigin, float EnemyImpulseScale,
		float TurretReactionScale, float EffectRatio) override;
	virtual float GetDeathDestroyDelay() const override;

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret")
	bool IsDeployed() const
	{
		return TurretLifecycleState == EAutoTurretLifecycleState::Active
			|| TurretLifecycleState == EAutoTurretLifecycleState::DeadPresentation
			|| TurretLifecycleState == EAutoTurretLifecycleState::DeadPersistent;
	}

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret")
	bool IsDeploying() const
	{
		return TurretLifecycleState == EAutoTurretLifecycleState::Deploying;
	}

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret")
	bool IsHackedToPlayerTeam() const { return bHackedToPlayerTeam; }

	bool IsEligibleForTeammateOutline() const;
	const TArray<FAutoTurretOutlineExclusion>& GetTeammateOutlineExclusions() const
	{
		return TeammateOutlineExclusions;
	}

	void PlayAttackAudio();
	FGameplayTag GetAttackAudioContext() const { return AttackAudioContext; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret|Room Wave")
	bool IsWaitingForRoomWaveActivation() const
	{
		return TurretLifecycleState == EAutoTurretLifecycleState::WaitingForWave;
	}

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret|Room Wave")
	EAutoTurretLifecycleState GetTurretLifecycleState() const { return TurretLifecycleState; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret|Room Wave")
	int32 GetRoomWaveGameplayGeneration() const { return RoomWaveGameplayGeneration; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret|Room Wave")
	int32 GetRoomWaveActivationSerial() const { return RoomWaveActivationSerial; }

	int32 GetCombatPhaseIndex() const { return CombatPhaseIndex; }
	int32 GetWaveIndex() const { return WaveIndex; }
	FName GetPersistentTurretId() const { return PersistentTurretId; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Turret")
	const FAutoTurretBehaviorRow& GetTurretBehavior() const { return RuntimeTurretBehavior; }

	bool PrepareForRoomWaveActivation();
	void PlayFireMontage();
	void StopFireMontage();

#if !UE_BUILD_SHIPPING
	void ConfigureArenaCapacityWave(FGameplayTag RoomTag, FName TurretId);
#endif

#if WITH_DEV_AUTOMATION_TESTS
	friend class FAutoTurretAimPolicyTest;
	friend class FEnemyVisibleTurretTargetTest;
	friend class FEnemyF2TurretSelectionTest;
	void ConfigureWaveRegistrationForTesting(
		FGameplayTag InRoomTag,
		int32 InCombatPhaseIndex,
		int32 InWaveIndex,
		FName InPersistentTurretId);
#endif

	UFUNCTION(BlueprintCallable, Category = "Enemy|Turret|Deploy")
	void NotifyDeploySequenceFinished(int32 GameplayGeneration, int32 ActivationSerial);

	UFUNCTION(BlueprintCallable, Category = "Enemy|Turret|Death")
	void NotifyDeathSequenceFinished(int32 GameplayGeneration, int32 ActivationSerial);

	bool UpdateTurretAimAtActor(AActor* TargetActor, float DeltaTime, bool bAttackRotation);
	// 후보 평가는 추적 대상/관측 조준점을 바꾸지 않는다. 선택 후 발사 허가는 다시 검사한다.
	bool UsesNormalTurretAttackPolicy() const;
	bool TryGetAttackableVisibleTargetAim(const AActor* Target, FVector& OutAimPoint) const;
	bool IsTurretAimLocationReachable(const FVector& Location) const;
	bool CanFireWithoutTurretAimAlignment(const FVector& AimPoint) const;
	bool IsTurretAttackAimReady(const AActor* Target) const;
	bool UpdateTurretAimAtLocation(const FVector& TargetLocation, float DeltaTime,
		bool bAttackRotation, bool bUseSearchPitch = false);
	virtual bool UpdateAttackLocation(const FVector& TargetLocation) override;
	FVector GetCurrentTurretAimLocation() const { return CurrentAimLocation; }

protected:
	virtual void RefreshCombatStatePresentation() override;
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierShieldAttributeSet> ShieldAttributeSet;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Shield")
	TObjectPtr<UPartnerShieldRecipientComponent> PartnerShieldRecipient;

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void PostInitializeComponents() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
#if WITH_EDITOR
	virtual EDataValidationResult IsDataValid(FDataValidationContext& Context) const override;
#endif
	virtual void ApplyClassStatOverrides() override;
	virtual void ApplyMovementFromRuntimeStat() override;
	virtual void PrepareForStateTreeStart() override;
	virtual bool ShouldActivateAsPreplacedEnemy() const override;
	virtual void HandleDeath() override;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag DeployAudioContext;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag HackedAudioContext;
	// 저격 Task가 직접 사용한다. 기관총 무기에 별도 발사음이 없으면 무기의 실제 발사 시점에 사용한다.
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag AttackAudioContext;
	virtual bool ShouldPlayCombatLoopAudio() const override;
	virtual void HandleHackEffect(FGameplayTag EffectTag, const FHackResultContext& Context) override;
	virtual void HandleHackStarted(const FHackQueryContext& Context) override;
	virtual void HandleHackCompleted(const FHackResultContext& Context) override;
	virtual void HandleEMPStarted(FGameplayTag EffectTag) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Turret")
	TObjectPtr<USceneComponent> TurretHeadPivot;

	// Yaw 피벗과 분리하여 총구의 상하 조준이 메시의 Roll 축으로 섞이지 않게 한다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Turret")
	TObjectPtr<USceneComponent> TurretHeadPitchPivot;

	// Base와 다른 Skeleton을 사용하는 Head 애니메이션은 이 Mesh에서 별도로 재생한다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Turret")
	TObjectPtr<USkeletalMeshComponent> TurretHeadMesh;

	// 고정형 터렛은 Character Capsule 대신 전개된 몸체에 맞춘 Box로 플레이어 이동을 차단한다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Turret|Collision")
	TObjectPtr<UBoxComponent> TurretBlockingBox;

	// Base/Body Mesh에 만든 Head 기준 소켓을 지정하면 Pivot을 해당 위치와 회전에 자동 정렬한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Head")
	FName HeadPivotSocketName = NAME_None;

	// FBX의 총구 전방축이 Unreal +X와 반대인 경우 상하 조준 방향만 뒤집는다. 논리 Hitscan 방향에는 영향을 주지 않는다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Head",
		meta = (ClampMin = "-1.0", ClampMax = "1.0"))
	float HeadVisualPitchDirection = 1.0f;

	// 배열 순서가 교대 발사 순서이며, 각 이름과 동일하거나 해당 이름으로 시작하는 소켓을 한 그룹으로 수집한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Weapon")
	TArray<FName> MuzzleGroupPrefixes;

	// 이 본과 하위 본의 Physics Body는 총알을 막되 터렛 HP에는 피해를 전달하지 않는다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Collision")
	TArray<FName> NoDamageBoneRoots = { TEXT("HatchBase") };

	// 시각 메시와 공용 CustomDepth는 유지하고, 팀원 RDG 마스크에서만 슬롯을 제외한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|Turret|Outline")
	TArray<FAutoTurretOutlineExclusion> TeammateOutlineExclusions;

	// Hidden 상태에서 감춰지는 실제 터렛 본이다. Deploy 시작 시 다시 Query Collision을 켠다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Collision")
	TArray<FName> HiddenCollisionBoneRoots = { TEXT("TurretBase") };

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|Turret|Data")
	FDataTableRowHandle TurretBehaviorRow;

	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "Enemy|Turret|Room Wave",
		meta = (ClampMin = "0", UIMin = "0"))
	int32 CombatPhaseIndex = 0;

	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "Enemy|Turret|Room Wave",
		meta = (ClampMin = "0", UIMin = "0"))
	int32 WaveIndex = 0;

	// 체크포인트가 사망 메시를 다시 찾을 때 사용하는 World 전역 Stable ID다.
	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "Enemy|Turret|Room Wave")
	FName PersistentTurretId;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Animation")
	TObjectPtr<UAnimMontage> DeployMontage;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Animation")
	TObjectPtr<UAnimMontage> FireMontage;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Turret|Animation")
	TObjectPtr<UAnimMontage> DeathMontage;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Turret|Data")
	FAutoTurretBehaviorRow RuntimeTurretBehavior;

	// 배치 인스턴스별로 폭발에 의한 머리 반동을 켜거나 끈다. 피해 적용에는 영향을 주지 않는다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|Turret|Impact")
	bool bEnableImpactReaction = true;

	// 반응을 켠 개체는 공격을 유지하며 복구할지, 공격을 중단하고 StateTree로 복구할지 선택한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|Turret|Impact",
		meta = (EditCondition = "bEnableImpactReaction"))
	EAutoTurretImpactReactionMode ImpactReactionMode =
		EAutoTurretImpactReactionMode::ConcurrentOffsetRecovery;

	// 기존 BP의 읽기 경로는 유지하고, 네트워크에서는 상태와 활성화 식별자를 함께 전달한다.
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly,
		Category = "Enemy|Turret|Room Wave")
	EAutoTurretLifecycleState TurretLifecycleState = EAutoTurretLifecycleState::WaitingForWave;

	UPROPERTY(ReplicatedUsing = OnRep_HackedTeam, VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Turret")
	uint8 bHackedToPlayerTeam : 1 = false;

	UFUNCTION()
	void OnRep_TurretLifecycleState();

	UFUNCTION()
	void OnRep_HackedTeam();

	UFUNCTION(BlueprintImplementableEvent, Category = "Enemy|Turret|Deploy")
	void OnTurretDeploymentStarted(int32 GameplayGeneration, int32 ActivationSerial);

	UFUNCTION(BlueprintImplementableEvent, Category = "Enemy|Turret|Deploy")
	void OnTurretDeploymentCompleted();

	UFUNCTION(NetMulticast, Reliable)
	void MulticastBeginTurretDeployment(int32 GameplayGeneration, int32 ActivationSerial);

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastPlayFireMontage();

	// None 해킹은 속성 복제 전에 시작·종료될 수 있어 몽타주 중단도 확실히 전달한다.
	UFUNCTION(NetMulticast, Reliable)
	void MulticastStopFireMontage();

	UFUNCTION(NetMulticast, Reliable)
	void MulticastPlayDeathMontage(int32 GameplayGeneration, int32 ActivationSerial);

	UFUNCTION(BlueprintImplementableEvent, Category = "Enemy|Turret|Death")
	void OnTurretDeathPresentationStarted(int32 GameplayGeneration, int32 ActivationSerial);

private:
	void RequestHackingStateEntry();
	bool IsHackingLifecycleCurrent() const;
	void FinishHacking(EHackResult Result, const TCHAR* Reason, bool bResumeAI = true);
	void CancelHacking(const TCHAR* Reason, bool bResumeAI = true);
	UFUNCTION()
	void OnRep_HackingActive();
	UPROPERTY(ReplicatedUsing = OnRep_HackingActive)
	bool bHackingActive = false;
	bool bHackingWasInCombat = false;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Turret|Hacking", meta = (ClampMin = "0.01"))
	float HackingEntryTimeout = 1.0f;
	bool bHackingStateEntered = false;
	bool bHasHackingResult = false;
	bool bFinalizingHacking = false;
	uint32 HackingEpisodeId = 0;
	uint32 HackingRequestId = 0;
	uint32 TurretAttackExecution = 0;
	TWeakObjectPtr<AActor> TurretAttackExecutionTarget;
	TWeakObjectPtr<AActor> HackingInstigator;
	TWeakObjectPtr<AController> HackingController;
	int32 HackingGeneration = INDEX_NONE;
	int32 HackingLease = INDEX_NONE;
	int32 HackingWaveSerial = INDEX_NONE;
	FHackResultContext PendingHackingResult;
	TFunction<void(const FHackResultContext&)> HackingCompletion;
	FTimerHandle HackingEntryTimer;

	friend struct FEnemyRecoverTurretImpactOffsetTask;
	friend class URoomCombatSubsystem;
	friend class FAutoTurretDeploymentPresentationTest;
	friend class FAutoTurretTargetLifecycleTest;
	friend class FAutoTurretSightTest;

	struct FSightSnapshot
	{
		FVector Point = FVector::ZeroVector;
		double ObservedAt = -1.0;
		uint32 ObserverSerial = 0;
		FGenericTeamId ObserverTeam;
		TWeakObjectPtr<USkeletalMesh> HeadAsset;
		TWeakObjectPtr<USkeletalMesh> BodyAsset;
		bool bVisible = false;
	};
	// 성공한 시야 좌표만 보관한다. 가림 이후 조준 조회에서 현재 Head 위치를 다시 읽지 않는다.
	TMap<TWeakObjectPtr<const AActor>, FSightSnapshot> SightSnapshots;
	void ResolveSightPoints(TArray<FVector, TInlineAllocator<2>>& OutPoints) const;

	UPROPERTY(ReplicatedUsing = OnRep_TurretLifecycleState)
	FAutoTurretLifecycleSnapshot ReplicatedLifecycle;

	void StartImpactRecovery();
	void TickImpactRecovery();
	void StopImpactRecovery();
	bool UpdateTurretImpactRecovery(float DeltaTime);
	void ResetTurretImpactRecovery();
	void ApplyHeadRotation();
	void CacheAimOriginMuzzleSockets();
	void ConfigureHeadPivotAttachment();
	void ApplyTurretCollisionState();
	bool IsNoDamageBone(FName BoneName) const;
	bool IsCombatActive() const;
	void ConfigureTurretHackPolicy();
	void SetTurretLifecycleState(EAutoTurretLifecycleState NewState);
	void ApplyTurretLifecycleState();
	void ApplyWaitingForWaveState();
	void PlayDeploymentIfNeeded();
	void ApplyDeploymentCompletedPresentation();
	void HoldDeploymentPose(float Position);
	void ApplyDeadPersistentPose();
	void PlayDeathMontageIfNeeded();
	UFUNCTION()
	void LogDeathMontageEnded(UAnimMontage* Montage, bool bInterrupted);
	bool RestoreDeadPersistentState();
	bool BeginRoomWaveDeployment(int32 GameplayGeneration);
	bool BeginTurretDeploymentInternal();
	void CompleteTurretDeployment();
	bool CompleteRoomWaveDeployment();
	bool MatchesRoomWaveLifecycle(int32 GameplayGeneration, int32 ActivationSerial) const;
	void ResetRoomWaveLifecycle(const TCHAR* ResetReason);
	void InvalidateRoomWaveLifecycle();
	void ApplyHackedTeamState();
	// 해킹으로 아군이 된 동안 파트너와 같은 팀원 외곽선(스텐실 32)을 받는다.
	void RefreshTeammateOutline();
	static void PlayMontageOnMesh(USkeletalMeshComponent* TargetMesh, UAnimMontage* Montage);
	static void StopMontageOnMesh(USkeletalMeshComponent* TargetMesh, UAnimMontage* Montage = nullptr);

	FRotator CurrentAimOffset = FRotator::ZeroRotator;
	// 기본 방향은 Actor 로컬 정면이다. 피격 후 탐색 중심만 별도로 보관해 기본 방향을 덮지 않는다.
	bool bHitGuardRotationActive = false;
	float HitGuardCenterYaw = 0.0f;
	float HitGuardElapsed = 0.0f;
	FRotator GetLocalHeadRotation() const;
	FRotator ImpactRotationOffset = FRotator::ZeroRotator;
	FQuat HeadMountBasisRotation = FQuat::Identity;
	FVector CurrentAimLocation = FVector::ZeroVector;
	TArray<FName> AimOriginMuzzleSockets;
	FTimerHandle ImpactRecoveryTimerHandle;
	double LastImpactRecoveryUpdateTimeSeconds = 0.0;
	float ImpactRecoveryHoldRemaining = 0.0f;
	int32 CurrentMuzzleGroupIndex = 0;
	bool bWaveTurretRegistered = false;
	bool bPersistentTurretIdRegistered = false;
	bool bRoomWaveDeploymentRequested = false;
	int32 RoomWaveGameplayGeneration = INDEX_NONE;
	int32 RoomWaveActivationSerial = 0;
	int32 PresentedDeploymentGeneration = INDEX_NONE;
	int32 PresentedDeploymentSerial = 0;
	bool bDeploymentCompletionPresented = false;
};
