#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "Engine/DataTable.h"
#include "GameplayEffectTypes.h"
#include "GameplayTagContainer.h"
#include "GenericTeamAgentInterface.h"
#include "Enemy/EnemyStat.h"
#include "Enemy/Death/OutlierDeathDebrisTypes.h"
#include "Interface/EmpableInterface.h"
#include "Interface/ScannableInterface.h"
#include "Interface/HackableInterface.h"
#include "Interface/MeleeTargetInterface.h"
#include "Interface/WeaponDamageModifierProvider.h"
#include "Interface/RoomTagInterface.h"
#include "StateTreeReference.h"
#include "AbilitySystemInterface.h"
#include "Damage/OutlierDamageReceiver.h"
#include "Enemy/EnemyAdaptationTypes.h"
#include "Enemy/EnemyPoolTypes.h"
#include "Enemy/EnemyFlightHeightTypes.h"
#include "Enemy/EnemyHackEffectTypes.h"
#include "PostProcess/OutlierSpawnVisualTarget.h"
#include "PostProcess/OutlierReadabilityTarget.h"
#include "Enemy/OutlierSightBoneCache.h"
#include "Enemy/OutlierBoneSight.h"
#include "Enemy/EnemyCombatTacticalEpisode.h"
#include "EnemyBase.generated.h"

class UStateTreeComponent;
class UCameraComponent;
class UHackableComponent;
class UInputAction;
class USphereComponent;
struct FInputActionValue;
class URoomTagComponent;
class UEnemyRoomSubsystem;
class URoomCombatSubsystem;
class ARoomVolume;
class ARangedWeaponBase;
class APartnerCharacter;
class UGeometryCollection;
class UOutlierAbilitySystemComponent;
class UOutlierVitalAttributeSet;
class UEnemyAdaptationSubsystem;
class UEnemyAdaptationShieldComponent;
class UNiagaraSystem;
class UEnemyHudWidget;
struct FEnemyFlyToLocationTaskInstanceData;
class AEnemyBase;
class AEnemyAIController;
class UEnemyPoolSubsystem;
class UMeshComponent;
class UPrimitiveComponent;
class USceneComponent;
struct FOnAttributeChangeData;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnEnemyHackEffectStarted,
	AEnemyBase*, Target, float, Duration);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnEnemyHackEffectEnded,
	AEnemyBase*, Target, EEnemyHackEffectEndReason, EndReason);

// 자식 State가 바뀌어도 한 수색 회차의 중심/선정 지점은 유지한다. 서버에서만 사용한다.
struct FEnemySearchEpisode
{
	TWeakObjectPtr<AActor> Source;
	FVector Center = FVector::ZeroVector;
	FVector LookLocation = FVector::ZeroVector;
	double StartedAt = -1.0;
	double EndsAt = -1.0;
	double GuardEndsAt = -1.0;
	int32 MaxPoints = 4;
	uint64 InvestigationSerial = 0;
	TWeakObjectPtr<AController> Controller;
	int32 Generation = 0;
	int32 Lease = 0;
	uint64 SharedRevision = 0;
	uint64 Serial = 0;
	TArray<FVector> Points;
	TArray<FVector> CheckedPoints;
	int32 PointIndex = 0;
	bool bActive = false;
	bool bPointsSelected = false;
	bool bLocalGuard = false;
};

// 청각은 발생 당시 위치만 제공한다. 발신자 참조로 현재 위치를 추적하지 않는다.
struct FEnemyHeardNoise
{
	TWeakObjectPtr<AActor> Source;
	FVector Location = FVector::ZeroVector;
	double OccurredAt = -1.0;
	double ReceivedAt = -1.0;
	double ReceivedDistance = 0.0;
	bool bNearDirectionReaction = false;
	uint64 Serial = 0;
	bool bUsedForDirectionConfirmation = false;
};

enum class EEnemyNoiseConfirmationPhase : uint8
{
	None,
	Rotating,
	Holding
};

// 회전 표현과 사건 수명은 분리한다. 확인 중에는 출처 Actor가 아니라 이 고정 좌표만 사용한다.
struct FEnemyNoiseDirectionConfirmation
{
	EEnemyNoiseConfirmationPhase Phase = EEnemyNoiseConfirmationPhase::None;
	FEnemyHeardNoise Clue;
	uint64 Serial = 0;
	double StartedAt = -1.0;
	double PhaseEndsAt = -1.0;
	double EndedAt = -1.0;
	bool bStartedWhileMoving = false;
	bool bReachedSourceDirection = false;
	bool bLimitedByMovingAngle = false;
};

// 마지막 실제 관측과 이동 목표 채택은 다른 시계다. 같은 위치 재관측은 채택 시간을 늘리지 않는다.
struct FEnemyVisualInvestigation
{
	TWeakObjectPtr<AActor> Target;
	FVector Location = FVector::ZeroVector;
	double LastObservedAt = -1.0;
	double AdoptedAt = -1.0;
};

// 좌표는 피격 당시 값으로 고정한다. 출처는 연출 보호 시 해당 사건만 폐기하는 데 사용한다.
struct FEnemyHitClue
{
	TWeakObjectPtr<AActor> Source;
	TWeakObjectPtr<AEnemyBase> Receiver;
	FVector Location = FVector::ZeroVector;
	double OccurredAt = -1.0;
	double ExpiresAt = -1.0;
	uint64 Serial = 0;
};

UENUM(BlueprintType)
enum class EEnemyPerceptionGoalType : uint8
{
	None,
	Combat,
	InvestigateNoise,
	Search,
	CommittedAction,
	InvestigateHit
};

// 행동 의도와 추적 지식은 분리한다. 소리 조사에는 공격용 Target을 제공하지 않는다.
struct FEnemyPerceptionGoal
{
	EEnemyPerceptionGoalType Type = EEnemyPerceptionGoalType::None;
	TWeakObjectPtr<AActor> Target;
	FVector Location = FVector::ZeroVector;
	double InformationAt = -1.0;
	uint64 NoiseClueSerial = 0;
};

UENUM(BlueprintType)
enum class EEnemyCombatState : uint8
{
	NonCombat,
	Alert,
	Combat,
	Stun,
	// 저장된 기존 enum 값은 유지한다. 원래 방 복귀를 마쳐야 NonCombat으로 넘어간다.
	Returning,
	// 해킹 행동 중단은 실제 GAS Stun과 별도로 관리한다. 기존 직렬화 값은 유지한다.
	Hacking
};

struct OUTLIER_API FEnemyAdaptationBreakApplicationResult
{
	float AppliedDamage = 0.0f;
	bool bStunApplied = false;
	bool bKilled = false;
};

UENUM(BlueprintType)
enum class EEnemyNonCombatBehavior : uint8
{
	Stationary,
	PatrolRoute
};

UENUM(BlueprintType)
enum class EEnemyAttackPhase : uint8
{
	Idle,
	Telegraph,
	Firing,
	Recover
};

UCLASS()
class OUTLIER_API AEnemyBase : public ACharacter, public IHackableInterface, public IEMPableInterface, public IScannableInterface, public IGenericTeamAgentInterface, public IRoomTagInterface, public IAbilitySystemInterface, public IOutlierDamageReceiver, public IMeleeTargetInterface, public IOutlierSpawnVisualTarget, public IWeaponDamageModifierProvider, public IOutlierReadabilityTarget
{
	GENERATED_BODY()
	friend class FOutlierSightBoneTargetsTest;
	friend class FEnemyAdaptationCombatPresentationTest;
	friend class FEnemyAdaptationGenerationDamageTest;
	friend class FAutoTurretHackingTest;
#if WITH_DEV_AUTOMATION_TESTS
	friend class FEnemyHitClueLifecycleTest;
	friend class FEnemyPresentationProtectionTest;
#endif

public:
	const FOutlierSightBoneCache& ResolveSightBoneRegistration() const;

	/** 기존 직렬화 설정을 유지한다. 가독성 표현에는 공통 예약 비트(16)를 사용한다. */
	UPROPERTY(VisibleDefaultsOnly, BlueprintReadOnly, Category = "PostProcess|Readability")
	int32 ReadabilityStencilValue = IOutlierReadabilityTarget::DefaultReadabilityStencilValue;

	virtual void InitializeReadabilityStencil_Implementation(bool bPreserveExistingStencil) override;

	void SetPossessionDamageMultiplier(float Multiplier);
	virtual void GetWeaponDamageModifiers(FWeaponDamageModifiers& OutModifiers) const override;

	virtual FGameplayTag GetHitAudioContext() const { return HitAudioContext; }
	virtual FGameplayTag GetDeathAudioContext() const { return DeathAudioContext; }
	void RefreshEnemyAudioState();
	// 증원 지점에서 소환됐을 때만 호출한다. 배치 Enemy는 등장 소리를 내지 않는다.
	void PlaySpawnAppearAudio();

	AEnemyBase();

private:
	// 서버의 빙의 세션 값. 무기 피해 판정은 서버에서만 이 값을 소비한다.
	UPROPERTY(Transient)
	float PossessionDamageMultiplier = 1.0f;

public:

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|Flight Height")
	FEnemyFlightHeightSettings FlightHeightSettings;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "Enemy|Flight Height")
	EEnemyFlightHeightPreference CombatHeightPreference = EEnemyFlightHeightPreference::Mid;

	virtual UAbilitySystemComponent* GetAbilitySystemComponent() const override;
	UOutlierAbilitySystemComponent* GetOutlierAbilitySystemComponent() const
	{
		return OutlierAbilitySystemComponent;
	}
	const UOutlierVitalAttributeSet* GetVitalAttributeSet() const { return VitalAttributeSet; }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual float ReceiveOutlierDamage(const FOutlierDamageRequest& Request) override;

	UFUNCTION(BlueprintPure, Category = "Enemy|Hack")
	bool IsHackEffectActive() const { return HackEffectState.bActive; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Hack")
	float GetHackEffectDuration() const { return FEnemyHackEffectTime::Duration; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Hack")
	float GetHackEffectRemainingTime() const;

	UFUNCTION(BlueprintPure, Category = "Enemy|Hack")
	FEnemyHackEffectTime GetHackEffectRemainingMinutesAndSeconds() const;

	UPROPERTY(BlueprintAssignable, Category = "Enemy|Hack")
	FOnEnemyHackEffectStarted OnHackEffectStarted;

	UPROPERTY(BlueprintAssignable, Category = "Enemy|Hack")
	FOnEnemyHackEffectEnded OnHackEffectEnded;

	// C++ 게임플레이 연결부 전용이다. BP/UI에는 조회와 알림만 공개한다.
	bool BeginHackEffect();
	bool EndHackEffect(EEnemyHackEffectEndReason EndReason);
	bool EndHackEffectAndDie(EEnemyHackEffectEndReason EndReason);
	bool HasHackEffectEndedWithDeath() const;
	bool HasHackEffectExpired() const
	{
		return HasHackEffectEndedWithDeath() && HackEffectState.EndReason == EEnemyHackEffectEndReason::Expired;
	}

	// IOutlierSpawnVisualTarget : 등장 디졸브를 받을 메시만 알려준다 ( 교체 / 진행 / 원복은 UMaterialPostProcessSubsystem 담당 ).
	// 본체와 장착 무기의 메시를 넘긴다. 메시 구성이 다른 파생 적은 Override 한다.
	virtual void CollectSpawnPresentationMeshes(TArray<UMeshComponent*>& OutMeshes) const override;

	// Pool Subsystem은 deferred spawn 중 이 함수를 호출해 일반 배치 Enemy 초기화를 차단한다.
	void PrepareForPoolSpawn(UEnemyPoolSubsystem* PoolSubsystem);
	bool BeginPoolLease(
		const FEnemyPoolLeaseContext& Context,
		const FTransform& SpawnTransform,
		int32 LeaseSerial);
	bool MatchesPoolLease(int32 GameplayGeneration, int32 LeaseSerial) const;
	void FinishPoolReturn(int32 GameplayGeneration, int32 LeaseSerial);
	void InvalidatePoolLease();
	bool IsPoolReturnInProgress() const { return bPoolReturnInProgress; }

	UFUNCTION(BlueprintCallable, Category = "Enemy|Pool")
	void CompletePoolSpawnPresentation(int32 GameplayGeneration, int32 LeaseSerial);

	UFUNCTION(BlueprintCallable, Category = "Enemy|Pool")
	void CompletePoolDeathPresentation(int32 GameplayGeneration, int32 LeaseSerial);

	UFUNCTION(BlueprintPure, Category = "Enemy|Pool")
	bool IsPoolManaged() const { return PoolState != EEnemyPoolState::Unmanaged; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Pool")
	EEnemyPoolState GetEnemyPoolState() const { return PoolState; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Pool")
	int32 GetPoolGameplayGeneration() const { return PoolGameplayGeneration; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Pool")
	int32 GetPoolLeaseSerial() const { return PoolLeaseSerial; }

	// 풀은 대여 수명, 배치 적은 Actor 초기화 때 고정한 수명으로 등록과 피해 보고를 맞춘다.
	int32 GetCombatGameplayGeneration() const
	{
		return IsPoolManaged() ? PoolGameplayGeneration : PreplacedGameplayGeneration;
	}

#if WITH_DEV_AUTOMATION_TESTS
	void ResetPatrolPointsForTesting() { ResetPatrolPoints(); }

	void SetPoolPresentationAutoCompleteForTesting(bool bEnabled)
	{
		bPoolPresentationAutoCompleteForTesting = bEnabled;
	}
	void BeginDeathForPoolTesting() { HandleDeath(); }
	void SetDeathDebrisForPoolTesting(UGeometryCollection* Collection, float Delay)
	{
		DeathDebrisCollection = Collection;
		DeathDebrisDelay = Delay;
	}
	FTimerHandle GetDeathDebrisTimerForPoolTesting() const { return DeathDebrisTimerHandle; }
	void SimulateDeathPresentationForPoolTesting()
	{
		DisableDeathCollision();
		HideSourceMeshes();
	}
	void BeginDeathForAdaptationTesting(EOutlierAdaptationDamageCategory DamageCategory)
	{
		LastAcceptedAdaptationDamageCategory = DamageCategory;
		HandleDeath();
	}
#endif

	void SendEnemyStateTreeEvent(FGameplayTag Tag);

protected:
	// 현재 스턴 부여 효과만 제거하고 기존 태그 변경/상태 복구 경로를 따른다.
	void ClearActiveStunEffects();

	// 빙의 여부는 기존 팀 판정이 결정한다. 이 목록은 유형별 월드 메시의 신체 설정만 담당한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "AI|Sight")
	TArray<FName> SightBones;

	mutable FOutlierSightBoneCache SightBoneCache;
	FOutlierBoneSight BoneSight;
	TWeakObjectPtr<const AActor> SelectedCombatAimTarget;
	FVector SelectedCombatAimPoint = FVector::ZeroVector;
	double NextCombatAimRefreshAt = -1.0;
	int32 SelectedCombatAimRank = 0;
	int32 SelectedCombatAimIndex = INDEX_NONE;
	uint32 CombatAimObservationEpoch = 0;
	uint32 CombatAimObservationSerial = 0;
	UPROPERTY(Replicated)
	bool bCombatAimPresentationOwned = false;

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void PostInitializeComponents() override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
#if WITH_EDITOR
	virtual EDataValidationResult IsDataValid(FDataValidationContext& Context) const override;
#endif
	virtual void PossessedBy(AController* NewController) override;
	virtual void UnPossessed() override;
	virtual void OnRep_Controller() override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;
	void RefreshAbilitySystemActorInfo();

private:
	friend class FEnemyHackEffectLifetimeTest;
	friend class FEnemyHackEffectGameplayTest;
	friend class FEnemyHackEffectHUDTest;
	friend class FOutlierGasEnemyPossessionStunResetTest;

	UPROPERTY(ReplicatedUsing = OnRep_HackEffectState)
	FEnemyHackEffectState HackEffectState;

	FTimerHandle HackEffectExpiryTimer;

	UFUNCTION()
	void OnRep_HackEffectState(const FEnemyHackEffectState& PreviousState);

	// 마지막 상태 복제가 Actor 파괴보다 늦어져도 UI가 종료 사유를 받을 수 있게 한다.
	UFUNCTION(NetMulticast, Reliable)
	void MulticastHackEffectEnded(const FEnemyHackEffectState& EndedState);

	void BroadcastHackEffectStateChange(const FEnemyHackEffectState& PreviousState);
	void HandleHackEffectExpired(uint32 ExpectedRevision, int32 GameplayGeneration, int32 LeaseSerial);
	void ResetHackEffectForPool();

protected:

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierAbilitySystemComponent> OutlierAbilitySystemComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierVitalAttributeSet> VitalAttributeSet;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|AI")
	TObjectPtr<UStateTreeComponent> StateTreeComponent;

	// 공용 StateTree의 Enemy.StateTree.Battle Linked Asset을 개체 유형별 전투 Tree로 교체한다.
	// Enemy BP에서 StateTree 에셋과 노출 파라미터를 함께 지정할 수 있다.
	UPROPERTY(
		EditDefaultsOnly,
		BlueprintReadOnly,
		Category = "Enemy|AI",
		meta = (Schema = "/Script/Outlier.EnemyStateTreeSchema", SchemaCanBeOverriden))
	FStateTreeReference BattleStateTreeReference;

	// 공용 StateTree의 Enemy.StateTree.PossessedAttack Linked Asset을 개체 유형별 빙의 공격 Tree로 교체한다.
	// 지정하지 않은 개체는 빙의 중 공격 입력을 처리하지 않는다.
	UPROPERTY(
		EditDefaultsOnly,
		BlueprintReadOnly,
		Category = "Enemy|AI", 
		meta = (Schema = "/Script/Outlier.EnemyStateTreeSchema", SchemaCanBeOverriden))
	FStateTreeReference PossessedAttackStateTreeReference;

	// BP 기본값 또는 배치된 개체별로 비전투 시 제자리 경계/경로 순찰을 선택한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|AI")
	EEnemyNonCombatBehavior NonCombatBehavior = EEnemyNonCombatBehavior::Stationary;

	// PatrolPointA는 스폰 위치를 사용하고, B는 이 로컬 오프셋을 적용한 월드 위치로 계산한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|AI|Patrol", meta = (MakeEditWidget))
	FVector PatrolPointBLocalOffset = FVector(1000.0f, 0.0f, 0.0f);

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|AI|Patrol")
	FVector PatrolPointA = FVector::ZeroVector;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|AI|Patrol")
	FVector PatrolPointB = FVector::ZeroVector;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Camera")
	TObjectPtr<UCameraComponent> EnemyCameraComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Hack")
	TObjectPtr<UHackableComponent> HackableComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Hack")
	TObjectPtr<USceneComponent> HackTargetPoint;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|EMP")
	TObjectPtr<UEMPableComponent> EmpableComponent;

	// Physics Asset 바디 대신 이 전용 컴포넌트로 코어 크리티컬을 판정함 — CoreBone 바디가 BodyBone 콜리전
	// 안쪽에 겹쳐 있으면 같은 컴포넌트 안에서 가려져서 Multi 트레이스로도 검출이 안 되는 문제가 있었음
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Damage")
	TObjectPtr<USphereComponent> CoreHitboxComponent;

	// BP 뷰포트에서 이 컴포넌트를 선택하고 이동해 몸통 조준점을 배치한다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|AutoAim")
	TObjectPtr<USceneComponent> AutoAimBodyAnchor;

	// 내성 단계 표현 전용 방어막이다. 메시/머티리얼과 반경은 Enemy BP에서 지정한다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Adaptation")
	TObjectPtr<UEnemyAdaptationShieldComponent> AdaptationShieldComponent;

	// 기존 BP 설정을 유지하기 위한 추가 오프셋이다. 새로 배치할 때는 0으로 두고 Anchor를 이동한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, AdvancedDisplay, Category = "Enemy|AutoAim",
		meta = (Units = "cm", ToolTip = "AutoAimBodyAnchor 기준 추가 오프셋입니다. 0으로 두면 컴포넌트 원점이 몸통 조준점입니다. 위치는 BP 뷰포트에서 AutoAimBodyAnchor를 이동해 조절하세요."))
	FVector AutoAimBodyLocalOffset = FVector::ZeroVector;

	// 코어가 없는 Enemy는 전용 콜리전과 무기의 추가 코어 탐색을 모두 생략한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Damage")
	uint8 bUseCoreWeakPoint : 1 = true;

	//사망 후 지연 없이 제거해 버리면, 액터 채널로 운용되는 GC가 액터와 함께 사라져서 PENDING 시간을 주었음.
 	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Damage", meta = (ClampMin = "0.0", UIMin = "0.0"))
	float DeathDestroyDelay = 0.25f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|Data")
	FDataTableRowHandle EnemyStatRow;

	// -1은 DataTable 값을 사용한다. 배치된 Enemy 인스턴스에서만 감지 거리를 조정한다.
	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "Enemy|Perception Override", meta = (ClampMin = "-1.0", UIMin = "-1.0", Units = "cm"))
	float SightRadiusOverride = -1.0f;

	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "Enemy|Perception Override", meta = (ClampMin = "-1.0", UIMin = "-1.0", Units = "cm"))
	float LoseSightRadiusOverride = -1.0f;

	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "Enemy|Perception Override", meta = (ClampMin = "-1.0", UIMin = "-1.0", Units = "cm"))
	float HearingRangeOverride = -1.0f;

	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "Enemy|Perception Override", meta = (ClampMin = "-1.0", UIMin = "-1.0", Units = "cm"))
	float BattleHearingRangeOverride = -1.0f;

	// 충격이 발생할 때마다 DataTable을 조회하지 않도록 초기화 시 RuntimeImpactReactionProfile에 복사한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Enemy|Data")
	FDataTableRowHandle ImpactReactionProfileRow;

	// 모든 Enemy는 기본으로 Enemy.Adaptation.Target을 가진다.
	// 이후 예외 개체가 필요할 때만 해당 Enemy BP에서 태그를 제거한다.
	UPROPERTY(
		EditDefaultsOnly,
		BlueprintReadOnly,
		Category = "Enemy|Adaptation",
		meta = (Categories = "Enemy.Adaptation"))
	FGameplayTagContainer EnemyTraits;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Impact")
	FEnemyImpactReactionProfileRow RuntimeImpactReactionProfile;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Input")
	TObjectPtr<UInputAction> ReleasePossessionAction;

	// Partner가 빙의했을 때 Partner MainWidget 대신 띄울 HUD. 빙의되지 않는 Enemy는 비워 둔다.
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|UI")
	TSubclassOf<UEnemyHudWidget> PossessedHudClass;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	URoomTagComponent* RoomTagComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_RuntimeStat, Category = "Enemy|Data")
	FEnemyStat RuntimeStat;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Enemy|Data")
	float CoreCriticalMultiplier = 2.0f;

	// CoreHitboxComponent를 붙일 소켓/본 이름
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Damage")
	FName CoreBoneName = TEXT("CoreBone");

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_InCombat, Category = "Enemy|State")
	uint8 bInCombat : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|State")
	FVector LastKnownPlayerLocation = FVector::ZeroVector;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|State")
	FVector PatternStartPlayerLocation = FVector::ZeroVector;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|State")
	EEnemyCombatState CombatState = EEnemyCombatState::NonCombat;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Transient, Category = "Enemy|Combat")
	bool bPrefersCombatLeft = false;
	TWeakObjectPtr<AActor> CombatOrbitTarget;
	TWeakObjectPtr<AController> CombatOrbitController;
	bool bLastCombatOrbitLeft = false;
	// Select가 잠시 빌려 쓰는 검증된 이동이다. 새 Move가 인계받거나 취소하면 즉시 반환한다.
	TSharedPtr<FEnemyFlyToLocationTaskInstanceData> CombatFlightHandoff;
	TWeakObjectPtr<AActor> CombatFlightHandoffTarget;
	FVector CombatFlightHandoffStart = FVector::ZeroVector;
	double CombatFlightHandoffDeadline = -1.0;
	FTimerHandle CombatFlightHandoffTimer;
	// 전투 진입 시 정하고 해당 전투 동안 유지한다. -1/0/1은 Left/Center/Right다.
	int32 CombatChaseLane = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|State")
	uint8 bIsPossessed : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|Impact")
	uint8 bPossessedImpactInputLocked : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|State")
	uint8 bPlayerCurrentlyVisible : 1 = false;

	// 같은 방의 다른 Enemy가 직접 Sight로 보고한 전투 대상 좌표.
	// 이 값만 수신한 Enemy는 직접 관측자로 취급하지 않는다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|State")
	uint8 bHasSharedTargetContact : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|State")
	FVector SharedTargetLocation = FVector::ZeroVector;

	// 서버의 공격 사이클 상태만 복제하고 실제 사운드/VFX 선택은 Enemy BP가 담당한다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_AttackPhase, Category = "Enemy|Weapon")
	EEnemyAttackPhase AttackPhase = EEnemyAttackPhase::Idle;

	// 클라이언트에는 AIController/추적 Actor가 없으므로 외형 제한에 필요한 대상 종류만 복제한다.
	UPROPERTY(Replicated)
	bool bAimTargetIsShooter = false;
	// 회전 판단은 서버만 소유한다. 클라이언트에는 이동 기울기/사격 보정을 양보할 표현 여부만 보낸다.
	UPROPERTY(Replicated)
	bool bNoiseDirectionFacing = false;

	// Enemy BP에서 ARangedWeaponBase 파생 무기 BP를 지정한다.
	// 서버 BeginPlay에서 한 번 스폰하며 CurrentWeapon으로 복제한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Weapon")
	TSubclassOf<ARangedWeaponBase> DefaultWeaponClass;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Enemy|Weapon")
	TObjectPtr<ARangedWeaponBase> CurrentWeapon;

	// 스폰된 무기 Actor를 Enemy Mesh에 부착할 소켓. 무기 내부 1P/3P 메시 표현은 무기 BP가 담당한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Weapon")
	FName WeaponSocketName = NAME_None;

	UPROPERTY()
	TWeakObjectPtr<AController> CachedAIController;

	UPROPERTY()
	TWeakObjectPtr<APartnerCharacter> PossessionInstigatorPartner;

	uint8 bPossessedAttackHeld : 1 = false;
	uint8 bPossessedAttackQueued : 1 = false;

	UPROPERTY()
	EEnemyCombatState PreStunCombatState = EEnemyCombatState::NonCombat;

public:
	static bool IsPossessedAttackDiagnosticsEnabled();

	virtual FGenericTeamId GetGenericTeamId() const override;

	// Enemy 유형별로 감지/공유 정책을 바꿀 때 AIController와 RoomSubsystem이 공통으로 조회한다.
	virtual bool CanUseEnemyPerception() const
	{
		return (!IsPoolManaged() || PoolState == EEnemyPoolState::CombatActive)
			&& !IsAIControlSuppressed();
	}
	virtual bool UsesHearingPerception() const { return true; }
	virtual bool CanUseRoomTargetSharing() const { return !bIsPossessed; }
	virtual FVector GetCombatAimPoint(const AActor* TargetActor) const;
	// 선정은 기존 서버 갱신에서만 수행한다. Getter/회전/무기는 같은 결과를 읽는다.
	void RefreshCombatAimPoint();
	bool HasCombatAttackPathFrom(const AActor* TargetActor, const FVector& CandidateLocation, int32& RemainingChecks) const;
	bool IsCombatAimPresentationOwned() const { return bCombatAimPresentationOwned; }
	void SetCombatAimPresentationOwned(bool bOwned);
	uint32 GetCombatAimObservationSerial() const { return CombatAimObservationSerial; }
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
	// 관측 좌표는 조준 갱신 사이에도 바뀐다. 진단은 현재 본 좌표 대신 선택한 표본의 출처를 확인한다.
	bool GetCombatAimSelectionForTesting(const AActor* Target, uint32& Epoch, int32& BoneIndex, FVector& Point) const
	{
		Epoch = CombatAimObservationEpoch;
		BoneIndex = SelectedCombatAimIndex;
		Point = SelectedCombatAimPoint;
		return SelectedCombatAimTarget.Get() == Target && Epoch != 0 && BoneIndex != INDEX_NONE;
	}
#endif
	virtual FVector GetCombatShotOrigin() const;

	virtual FGameplayTag GetCurrentRoomTag() const override;

	virtual FGameplayTag GetDefaultRoomTag() const override;

	// StateTree Task가 재생성/재진입되어도 동일 Pawn의 경로 탐색 간격은 유지한다.
	double GetNextFlightPathRequestTime() const { return NextFlightPathRequestTime; }
	double GetNextEnvQueryRequestTime() const { return NextEnvQueryRequestTime; }
	uint64 EnsureCombatTacticalEpisode(AActor* Target, const FVector& Goal, float ChangeDistance = 200.0f);
	uint64 GetCombatTacticalEpisodeSerial() const { return CombatTacticalEpisode.GetSerial(); }
	bool IsCombatTacticalEpisodeCurrent(uint64 Serial) const;
	bool TryBeginCombatTacticalRequest();
	bool CanContinueCombatTacticalRequest();
	bool IsCombatObservationWaiting() const { return CombatTacticalEpisode.IsObserving(); }
	void EnterCombatObservationWait(bool bBudgetShortage = false);
	void NoteCombatTacticalBudgetShortage();
	bool CanResumeCombatTacticalBudget() const { return CombatTacticalEpisode.CanResumeBudget(); }
	bool TryResumeCombatTacticalBudget(bool bActualExecutionGranted);
	void CompleteCombatTacticalSelectionSuccess(bool bInvalidatePendingRequests = true);
	void BeginCombatTacticalMovement(bool bSightReposition);
	void EndCombatTacticalMovement();
	uint64 BeginCombatReservationRequest();
	bool IsCombatReservationRequestCurrent(uint64 Request) const;
	uint64 GetCombatReservationRequest() const { return CombatReservationRequest; }
	bool AdoptCombatReservation(uint64 Request);
	bool RefreshCombatReservation(uint64 Request);
	bool IsCombatSegmentReserved(uint64 Request, const FVector& Start, const FVector& End) const;
	void ReleaseCombatReservation(uint64 Request = 0);
	void RememberCombatNavigationPath(uint64 Reservation, const FVector& Destination, const TArray<FVector>& Waypoints, bool bProgressOnly = false);
	bool GetCombatNavigationPath(uint64 Reservation, const FVector& Destination, TArray<FVector>& OutWaypoints, bool* OutProgressOnly = nullptr) const;
	bool GetCombatNavigationHandoff(TArray<FVector>& OutWaypoints, FVector& OutDestination, bool* OutProgressOnly = nullptr, bool bCaptureRetarget = false) const;
	bool IsCombatNavigationRetargetPending() const { return bCombatNavigationRetargetPending; }
	bool ConsumeCombatNavigationRetargetVelocity(const FVector& Destination, FVector& OutVelocity);
	// AI Gun의 은폐 추적은 마지막 직접 관측 좌표를 사용하며 숨은 대상의 현재 좌표를 읽지 않는다.
	FVector GetCombatNavigationTargetLocation(const AActor* Target) const;
	bool IsCombatTacticalCandidateFailure(FName Intent, const FVector& Candidate) const;
	void RecordCombatTacticalCandidateFailure(FName Intent, const FVector& Candidate, const FBox& Bounds);
	bool WasCombatTacticalCandidateChecked(FName Intent, const FVector& Candidate) const;
	void MarkCombatTacticalCandidateChecked(FName Intent, const FVector& Candidate);
	void ResetCombatTacticalEpisode(bool bClearFailureCache = true);
	void UpdateCombatTacticalSightBlock();
	bool NeedsCombatTacticalReposition() const;
	// 양보는 별도 이동 시스템이 아니라 기존 사선 재배치 선택/예약 경로로 인계한다.
	bool IsReadyForCombatYieldPriority() const;
	bool GetCombatYieldContext(FVector& Start, FVector& End, uint64& Serial) const;
	void BeginCombatYieldMovement(uint64 Reservation, uint64 YieldSerial);
	void SetNextEnvQueryRequestTime(double Time)
	{
		if (HasAuthority())
		{
			NextEnvQueryRequestTime = Time;
		}
	}
	void SetNextFlightPathRequestTime(double Time)
	{
		if (HasAuthority())
		{
			NextFlightPathRequestTime = Time;
		}
	}

	virtual URoomTagComponent* GetRoomTagComp() const override;

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	void SetEnemyPossessed(bool bNewIsPossessed);

	// Controller의 실제 빙의와 쿨타임 세션이 모두 확정된 뒤에만 호출한다.
	void ClearStunForCommittedPossession();

	void CancelPossessionProcess();

	void ClearPossessedPlayerState();

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	bool IsEnemyPossessed() const { return bIsPossessed; }

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	bool IsPossessionInProgress() const;

	bool IsAIControlSuppressed() const
	{
		return bIsPossessed || IsPossessionInProgress() || bImpactReactionActive || IsHackingInProgress();
	}
	virtual bool IsHackingInProgress() const { return false; }

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	bool IsInCombat() const { return bInCombat; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Adaptation")
	bool HasEnemyTrait(FGameplayTag TraitTag) const { return EnemyTraits.HasTag(TraitTag); }

	UFUNCTION(BlueprintPure, Category = "Enemy|Adaptation")
	EEnemyAdaptationState GetAdaptationState() const { return AdaptationState; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Adaptation")
	UEnemyAdaptationShieldComponent* GetAdaptationShieldComponent() const { return AdaptationShieldComponent; }

	// 중앙 내성 시스템이 계산한 현재 단계를 Enemy의 복제 표현 상태로 투영한다.
	// Stack의 원본은 Subsystem만 소유하며 Enemy는 방어막 표현에 필요한 단계만 보관한다.
	void ApplyAdaptationState(EEnemyAdaptationState NewState);

	// 내성 파괴의 추가 피해는 다시 Stack을 변경하지 않는 Ignore 피해로 처리하고,
	// 피해 이후에도 생존한 Enemy에게만 기존 GAS 경직 상태를 적용한다.
	FEnemyAdaptationBreakApplicationResult ApplyAdaptationBreakEffects(
		float DamageAmount,
		float StunDurationSeconds,
		UObject* EffectSource);

	// 서버 전용. 파괴 직전 단계에서 방어막이 보였던 Enemy만 모든 클라이언트에 파괴 VFX를 보낸다.
	void PlayAdaptationShieldBreak(EEnemyAdaptationState BrokenState, UNiagaraSystem* BreakVFX);

#if WITH_DEV_AUTOMATION_TESTS
	void RemoveEnemyTraitForTesting(FGameplayTag TraitTag) { EnemyTraits.RemoveTag(TraitTag); }
#endif
	bool PrefersCombatLeft() const { return bPrefersCombatLeft; }
	bool PrefersCombatOrbitLeft() const;
	void RememberCombatOrbitDirection(AActor* Target, bool bLeft);
	bool OfferCombatFlightHandoff(FEnemyFlyToLocationTaskInstanceData& Data);
	static void AddReferencedObjects(UObject* InThis, FReferenceCollector& Collector);
	void TickCombatFlightHandoff(float DeltaTime);
	void ResumeCombatFlightHandoff(FEnemyFlyToLocationTaskInstanceData& Data);
	void ClearCombatFlightHandoff(bool bStopMovement = true);
	int32 GetCombatChaseLane() const { return CombatChaseLane; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Flight Height")
	EEnemyFlightHeightPreference GetCombatHeightPreference() const { return CombatHeightPreference; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Flight Height")
	float GetPreferredFlightHeight() const { return FlightHeightSettings.GetHeight(CombatHeightPreference); }

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	EEnemyCombatState GetCombatState() const { return CombatState; }

	UFUNCTION(BlueprintPure, Category = "Enemy|AI")
	EEnemyNonCombatBehavior GetNonCombatBehavior() const { return NonCombatBehavior; }

	UFUNCTION(BlueprintPure, Category = "Enemy|AI|Patrol")
	FVector GetPatrolPointA() const { return PatrolPointA; }

	UFUNCTION(BlueprintPure, Category = "Enemy|AI|Patrol")
	FVector GetPatrolPointB() const { return PatrolPointB; }

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	FVector GetLastKnownPlayerLocation() const { return LastKnownPlayerLocation; }
	AActor* GetLastKnownPlayerSource() const { return LastKnownPlayerSource.Get(); }

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	FVector GetPatternStartPlayerLocation() const { return PatternStartPlayerLocation; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Weapon")
	ARangedWeaponBase* GetCurrentWeapon() const { return CurrentWeapon; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Weapon")
	EEnemyAttackPhase GetAttackPhase() const { return AttackPhase; }
	bool IsAimingAtShooter() const { return bAimTargetIsShooter; }

	bool IsPossessedAttackHeld() const { return bPossessedAttackHeld; }
	bool HasPossessedAttackQueued() const { return bPossessedAttackQueued; }
	bool HasPossessedAttackRequest() const
	{
		return bPossessedAttackHeld || bPossessedAttackQueued;
	}
	bool ConsumePossessedAttackRequest();
	virtual bool IsPossessedActionCommitted() const { return false; }

	// StateTree 공격 Task가 서버에서 호출한다. 클라이언트 BP에는 OnAttackPhaseChanged로 전달된다.
	void SetAttackPhase(EEnemyAttackPhase NewPhase);

	UFUNCTION(BlueprintImplementableEvent, Category = "Enemy|Weapon")
	void OnAttackPhaseChanged(EEnemyAttackPhase PreviousPhase, EEnemyAttackPhase NewPhase);

	// AI/StateTree용 서버 권한 공격 API.
	// Target 버전은 Actor의 현재 위치를 사용하고 Location 버전은 LKP 위협 사격처럼 좌표만 조준한다.
	bool StartAttackTarget(AActor* TargetActor);
	bool CanAttackTrackedTarget(const AActor* TargetActor) const;
	// 물리적 대안 소진과 시도 사격 사용 기록은 전조/전술 캐시의 수명과 분리한다.
	void NoteTargetAttackAlternativesExhausted();
	void ClearTargetAttackAlternativesExhausted();
	bool HasTargetAttackAlternativesExhausted() const;
	bool PrepareTargetAttackAttempt(float RemainingBurstSeconds);
	bool IsTargetAttemptActive() const;
	bool HasTargetAttackAttemptExpired() const;
	bool CanUseTargetAttemptPathFrom(const AActor* Target, const FVector& Origin) const;
	void FinishTargetAttackAttempt();
	// 이동 판단에는 거리만 사용한다. 벽 차단/쿨다운을 사거리 이탈로 취급하지 않는다.
	bool IsTargetOutsideWeaponRange(const AActor* TargetActor) const;
	bool HasActiveTargetAttack() const { return bTargetAttackActive; }
	bool RefreshTargetAttackForShot();
	void PauseTargetAttack();
	// 전체 수명주기 정리와 대상 교체를 구분한다. 대상 교체(false)는 무기 회복·연사 기한을 보존한다.
	void ResetTargetAttackContinuity(bool bResetRecovery = true);
	bool UsesTargetAttackPreparation() const;
	// Tree가 최초 전조 시간을 제공하고, 전조/공격/회복 Task가 현재 대상의 잔여분만 진행한다.
	void BeginTargetAttackPreparation(float Duration);
	bool AdvanceTargetAttackPreparation(float DeltaTime);
	bool IsTargetAttackPreparationComplete() const;
	float GetTargetAttackPreparationRemaining() const { return TargetAttackPreparationRemaining; }
	// 회전은 기존 Controller 갱신 한 곳에서만 수행한다. 발사 콜백은 준비 여부만 검사한다.
	bool UpdateTargetAttackAim(float DeltaTime);
	bool IsTargetAttackAimReady() const;
	void NotifyTargetAttackShotConsumed();
	void BeginStationaryFireReposition(AActor* Target);
	void EndStationaryFireReposition(bool bKeepRequest = false);
	void RequestStationaryFireReposition();
	bool HasStationaryFireRepositionRequest() const;
	AActor* ConsumeStationaryFireRepositionRequest();
	bool ConsumeTargetAttackResume();
	void RememberTargetAttackPreparation();
	void RememberTargetAttackRecovery(float Duration);
	float GetTargetAttackRecoveryRemaining() const;
	bool StartAttackLocation(const FVector& TargetLocation, uint32 ChargeId = 0);
	bool StartPossessedAttackBurst();

	// 반복 공격 중 조준 방향만 갱신한다. 무기 발사 주기 자체는 ARangedWeaponBase가 관리한다.
	virtual bool UpdateAttackLocation(const FVector& TargetLocation);
	void StopCurrentWeaponAttack();
	void StopCurrentAttack();

	// FireCycle이 타겟 상실과 같은 틱에 실패 전이를 처리해 Battle 전환 이벤트를 놓친 경우,
	// 다음 틱에 현재 가시성/공유 접촉 상태에 맞는 전투 결정을 다시 요청한다.
	void RequestCombatDecisionRefresh();

	// 재감지, 스턴, 빙의, 사망, 방 이동 시 방 Subsystem의 수색 목적지 예약을 반환한다.
	void ReleaseSearchDestinations();
	void ReleasePatrolDestination();

	UFUNCTION(BlueprintPure, Category = "Enemy|AI")
	UStateTreeComponent* GetStateTreeComponent() const { return StateTreeComponent; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Camera")
	UCameraComponent* GetEnemyCameraComponent() const { return EnemyCameraComponent; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Data")
	const FEnemyStat& GetRuntimeStat() const { return RuntimeStat; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Data")
	float GetCurrentHealth() const;

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	bool IsDead() const;
	FVector GetAutoAimBodyLocation() const;

	UFUNCTION(BlueprintCallable, Category = "Enemy|Data")
	void InitializeFromEnemyStatRow();

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	void UpdateLastKnownPlayerLocation(const FVector& NewLocation, AActor* Source = nullptr);

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	void SetPatternStartPlayerLocation(const FVector& NewLocation);

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	void SetPlayerCurrentlyVisible(bool bNewVisible);

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	bool IsPlayerCurrentlyVisible() const { return bPlayerCurrentlyVisible; }

	// 직접 시야·같은 Room 공유·관측 유예를 합친 전투 대상이다. 실제 시야 플래그는 변경하지 않는다.
	AActor* GetTrackedTarget() const;
	bool HasTrackableTarget() const { return GetTrackedTarget() != nullptr; }
	bool ShouldSkipTrackingLossWait() const { return bTrackingExpiredForSearch; }
	void ObserveTrackedTarget(AActor* Target);
	void RefreshTargetTracking();
	void RefreshTargetTrackingAtSelectionBoundary();
	// 실제 탄을 시작한 버스트만 보호한다. 보류가 길어지면 비커밋 재평가를 다시 허용한다.
	void EndTargetSelectionBurst(AActor* BurstTarget);
	void ClearTargetTracking();
	virtual void ForgetPresentationTarget(AActor* TargetActor);

	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "s"))
	float HeardNoiseLifetime = 3.0f;

	// 유효한 자극이라도 조사 후보 용량/우선순위 때문에 저장되지 않을 수 있다.
	bool RecordHeardNoise(AActor* Source, const FVector& Location, double OccurredAt, bool* bValidStimulus = nullptr);
	bool TryGetHeardNoise(FEnemyHeardNoise& OutNoise) const;
	bool TryGetDirectionConfirmationNoise(FEnemyHeardNoise& OutNoise) const;
	bool MarkNoiseDirectionUsed(uint64 ClueSerial);
	// 다음 회전 연결에서 시작/도달/종료를 요청한다. 옛 회차의 도달·종료는 새 확인을 변경하지 않는다.
	bool TryBeginNoiseDirectionConfirmation();
	bool NotifyNoiseDirectionReached(uint64 Serial);
	bool EndNoiseDirectionConfirmation(uint64 Serial);
	bool UpdateNoiseDirectionFacing(float DeltaTime);
	void NotifyNoiseInvestigationNaturalBoundary(uint64 InvestigationSerial, bool bStationary);
	void UpdateNoiseInvestigationTravelDirection(uint64 InvestigationSerial, const FVector& Direction, float RotationSpeed);
	void UpdateNoiseInvestigationProgress(uint64 InvestigationSerial, const FVector& PreviousLocation, const FVector& CurrentLocation, float AcceptanceRadius);
	bool RecordNoiseInvestigationFailure(uint64 InvestigationSerial, const FVector& Destination, const FBox& SearchBounds);
	bool IsNoiseDirectionFacing() const { return bNoiseDirectionFacing; }
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", ClampMax = "180.0", Units = "deg"))
	float NoiseDirectionMovingHalfAngle = 60.0f;
	const FEnemyNoiseDirectionConfirmation& GetNoiseDirectionConfirmation() const { return NoiseDirectionConfirmation; }
	bool IsNoiseDirectionConfirmationActive() const { return NoiseDirectionConfirmation.Phase != EEnemyNoiseConfirmationPhase::None; }
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "s"))
	float NoiseDirectionConfirmationInterval = 1.0f;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "s"))
	float NoiseDirectionConfirmationHold = 0.3f;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.001", Units = "s"))
	float NoiseDirectionConfirmationMaxRotationTime = 1.0f;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", ClampMax = "180.0", Units = "deg"))
	float NoiseDirectionMergeYaw = 30.0f;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", ClampMax = "180.0", Units = "deg"))
	float NoiseDirectionMergePitch = 20.0f;
	const FEnemyHeardNoise& GetActiveNoiseInvestigationClue() const { return NoiseInvestigationClue; }
	bool RecordInvestigationSight(AActor* Target, const FVector& Location, double ObservedAt);
	const FEnemyVisualInvestigation& GetVisualInvestigation() const { return VisualInvestigation; }
	bool IsVisualInvestigationHoldActive() const;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "s"))
	float VisualInvestigationHoldDuration = 1.0f;
	void ClearHeardNoise();

	// 실제 관측·채택 지점에서만 발생 시각을 전달한다. 상태/Task 재진입은 새 단서가 아니다.
	bool RecordAlertClue(double OccurredAt, AActor* Source = nullptr);
	bool HasAlertClue() const { return LastAlertClueAt >= 0.0; }
	double GetLastAlertClueAt() const { return LastAlertClueAt; }
	bool IsAlertHoldActive() const;
	void ClearAlertClue();

	// 피해 수락 지점에서 한 번 생성하고 같은 사건의 후속 처리에는 원래 단서를 전달한다.
	// 생성은 사건 번호만 발급한다. 저장·행동 시작·소비는 각 단계가 명시적으로 요청한다.
	bool CreateHitClue(const FVector& Location, double OccurredAt, double LifetimeSeconds, FEnemyHitClue& OutClue);
	bool RecordHitClue(const FEnemyHitClue& Clue);
	bool TryGetPendingHitClue(FEnemyHitClue& OutClue) const;
	bool BeginHitInvestigation(uint64 ClueSerial, FEnemyHitClue& OutClue);
	bool IsHitInvestigationCurrent(uint64 ClueSerial) const;
	bool EndHitInvestigation(uint64 ClueSerial);
	bool ConsumeHitClue(uint64 ClueSerial);
	virtual void ClearHitClues();

	// 공통 위치 조사는 출처를 구분한 채 기존 이동/수색 Task를 재사용한다.
	virtual void TickHitResponse(float DeltaTime);
	virtual void OnDirectSightForHitResponse(const FVector& ObservedLocation);
	bool HasHitResponse() const { return HitResponsePhase != EHitResponsePhase::None; }
	bool IsHitDirectionConfirmationActive() const { return HitResponsePhase == EHitResponsePhase::Confirm; }
	bool IsLocationInvestigationGoal() const;
	float GetLocationSearchDuration(float DefaultDuration) const;
	bool BeginLocationInvestigation(FVector& OutDestination);
	bool TryUpdateLocationInvestigationDestination(FVector& OutDestination);
	bool IsLocationInvestigationActive() const;
	bool CanRunHitInvestigationMovement() const;
	bool IsLocationInvestigationAdopted() const;
	bool IsLocationSearchActive() const;
	uint64 GetLocationInvestigationSerial() const { return NoiseInvestigationSerial; }
	bool IsLocationInvestigationCurrent(uint64 Serial) const;
	bool BeginLocationInvestigationSearch(uint64 Serial, const FVector& ReachableCenter);
	void EndLocationInvestigation();
	bool CompleteLocationInvestigation();

	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "cm"))
	float NoiseGoalSwitchDistance = 200.0f;

	const FEnemyPerceptionGoal& GetPerceptionGoal() const { return PerceptionGoal; }
	void RefreshPerceptionGoal();

	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "s"))
	float NoiseDestinationUpdateInterval = 1.0f;
	// 공유 대상과의 비교 거리와 분리한다. 조사 중 다른 소리를 택할 때 필요한 거리 이득이다.
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "cm"))
	float NoiseCandidateSwitchDistance = 200.0f;
	// 이동 중 현재 목적지와 새 후보의 동거리 예외다. 후보끼리의 거리 순위에는 적용하지 않는다.
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "cm"))
	float NoiseEqualDistanceTolerance = 10.0f;
	UPROPERTY(EditDefaultsOnly, Category = "Enemy|Perception", meta = (ClampMin = "0.0", Units = "cm"))
	float NoiseDestinationChangeDistance = 100.0f;

	// 목표 선택과 실제 행동 활성화는 별개다. 조사 Task가 진입한 회차만 공격을 보류한다.
	bool BeginNoiseInvestigation(FVector& OutDestination);
	bool TryUpdateNoiseInvestigationDestination(FVector& OutDestination);
	bool IsNoiseInvestigationActive() const { return bNoiseInvestigationActive; }
	bool IsNoiseSearchActive() const { return bNoiseInvestigationActive && bNoiseInvestigationSearching; }
	uint64 GetNoiseInvestigationSerial() const { return NoiseInvestigationSerial; }
	bool IsNoiseInvestigationCurrent(uint64 Serial) const;
	bool BeginNoiseInvestigationSearch(uint64 Serial, const FVector& ReachableCenter);
	void EndNoiseInvestigation(bool bConsumeNoise = true);
	bool CompleteNoiseInvestigation();

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	bool HasSharedTargetContact() const { return bHasSharedTargetContact; }

	UFUNCTION(BlueprintPure, Category = "Enemy|State")
	FVector GetSharedTargetLocation() const { return SharedTargetLocation; }

	// RoomSubsystem만 호출하는 서버 권한 공유 접촉 API.
	void ApplySharedTargetContact(
		const FVector& TargetLocation,
		bool bDeferStateTreeEvent = false,
		uint64 Revision = 0, AActor* Source = nullptr);
	void ClearSharedTargetContact();

	bool HasFreshSharedTargetLocation() const { return SharedTargetRevision > ConsumedSharedTargetRevision; }
	uint64 GetSharedTargetRevision() const { return SharedTargetRevision; }
	const FEnemySearchEpisode& GetSearchEpisode() const { return SearchEpisode; }
	bool BeginSearchEpisode();
	int32 GetSearchPointLimit() const;
	bool RefreshSearchEpisodeLimit();
	bool CanCompleteGeneralSearch(uint64 Serial) const;
	bool TryCompleteGeneralSearch(uint64 Serial);
	bool HasMeaningfulSearchHint() const;
	bool GetSearchLookPitch(float& OutPitch) const;
	bool CanContinueSearchEpisode() const;
	void EndSearchEpisode(bool bPreserveNearNoiseFacing = false);
	void CompleteSearchAnchor();
	bool SetSearchPoints(const TArray<FVector>& Points);
	bool CompleteSearchPoint();
	void EnterSearchLocalGuard();

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	void EnterCombat(const FVector& PlayerLocation);

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	void EnterAlert(const FVector& PlayerLocation);

	// Enemy Resolve Alert Task가 제한 시간 충족 시 호출하는 서버 확정 API.
	// 상태 변경 후 Combat.Entered 또는 Combat.AlertCleared 이벤트로 StateTree 전환을 요청한다.
	bool CommitAlertToCombat();
	// 청각 완료는 대상의 실제 위치 추적을 만들지 않고 마지막 소리 좌표의 조사로 전투에 진입한다.
	bool CommitAlertToCombatFromHearing(AActor* Source, const FVector& HeardLocation, double OccurredAt);
	bool CommitAlertToNonCombat();
	bool GetReturnHomeDestination(FVector& OutDestination) const;
	bool GetSelectedReturnHomeDestination(FVector& OutDestination) const;
	bool IsReturnHomeGuarding() const { return bReturnHomeGuarding; }
	int32 GetReturnHomeCandidateChecks() const { return ReturnHomeCandidateChecks; }
	bool TrySelectReturnHomeDestination(FVector& OutDestination);
	uint64 GetReturnHomeRequestSerial() const;
	bool IsReturnHomeRequestCurrent(uint64 Serial) const;
	void ResetReturnHomeRecovery();
	int32 GetReturnHomeRequestCount() const { return ReturnHomeRequests; }
	bool CompleteReturnHome();
	bool IsInsideDefaultRoom() const;

	void EnterCombatFromRoom(
		const FVector& PlayerLocation,
		bool bPropagateToRoom,
		bool bDeferStateTreeEvent = false,
		AActor* Source = nullptr);
	void EnterAlertFromPerception(const FVector& PlayerLocation, AActor* Source = nullptr);

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	virtual void EnterStun();

	// 권총 스턴이 처음 적용될 때만 게임 플로우당 한 번 보낸다. EMP/내성 파괴 스턴은 제외한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Event", meta = (Categories = "Event"))
	FGameplayTag StunEventTag;

	UFUNCTION(BlueprintCallable, Category = "Enemy|State")
	virtual void RestoreStateAfterStun();

	UFUNCTION(BlueprintPure, Category = "Enemy|Possession")
	AController* GetCachedAIController() const { return CachedAIController.IsValid() ? CachedAIController.Get() : nullptr; }

	TSubclassOf<UEnemyHudWidget> GetPossessedHudClass() const { return PossessedHudClass; }

	// WeakPoint: Core처럼 일반 부위보다 높은 피해 배율을 사용하는 피격 부위다.
	virtual float GetWeakPointDamageMultiplier(const UPrimitiveComponent* HitComponent) const;

	UFUNCTION(BlueprintPure, Category = "Enemy|Damage")
	bool HasCoreWeakPoint() const;

	// 폭발 거리와 차폐가 반영된 비율로 이동형 Enemy 반동 또는 Turret 연출을 요청한다.
	virtual void ApplyExplosionReaction(
		const FVector& ExplosionOrigin,
		float EnemyImpulseScale,
		float TurretReactionScale,
		float EffectRatio);

	// Magnetic 같은 지속 외력이 기존 Impact State의 이동 제어를 재사용할 때 호출한다.
	// PullVelocity는 누적하지 않고 현재 ImpactVelocity를 덮어쓴다.
	void ApplyMagneticPullVelocity(const FVector& PullVelocity, AActor* SourceActor);
	void EndMagneticPull(AActor* SourceActor);

	// BeginImpactReaction이 받아들일 수 있는 상태인지. 진입 이벤트를 보내기 전 사전 검사에도 쓴다.
	bool CanBeginImpactReaction() const;

	// ImpactReaction State의 진입, 활성 Tick, 종료 시점에만 호출한다.
	bool BeginImpactReaction();
	bool UpdateImpactRecovery(float DeltaTime, float ElapsedTime);
	void UpdatePossessedImpactRecovery(float DeltaTime);
	void EndImpactReaction();

	UFUNCTION(BlueprintPure, Category = "Enemy|Impact")
	bool IsImpactReactionActive() const { return bImpactReactionActive; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Impact")
	FVector GetAccumulatedImpactVelocity() const { return AccumulatedImpactVelocity; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Impact")
	float GetImpactCameraShakeScale() const { return RuntimeImpactReactionProfile.CameraShakeScale; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Impact")
	bool IsPossessedImpactInputLocked() const { return bPossessedImpactInputLocked; }

	UFUNCTION(BlueprintPure, Category = "Enemy|Damage")
	USphereComponent* GetCoreHitboxComponent() const { return CoreHitboxComponent; }

	virtual UHackableComponent* GetHackableComponent() const override;
	virtual void HandleHackEffect(FGameplayTag EffectTag, const FHackResultContext& Context) override;
	virtual void HandleHackStarted(const FHackQueryContext& Context) override;
	virtual void HandleHackCompleted(const FHackResultContext& Context) override;

	virtual UEMPableComponent* GetEMPableComponent() const override;
	virtual void HandleEMPStarted(FGameplayTag EffectTag) override;
	virtual void HandleEMPEnded(FGameplayTag EffectTag) override;

	virtual int32 GetScanStencilValue() const override;
	virtual bool CanShowMeleeTargetIndicator_Implementation(const AActor* InstigatorActor) const override;
	virtual void SetMeleeTargeted_Implementation(AActor* InstigatorActor, bool bTargeted) override;
protected:
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag HitAudioContext;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag DeathAudioContext;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag DetectAudioContext;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag HoverAudioContext;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag DownAudioContext;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag AppearAudioContext;

	// 전투 상태 동안 반복 재생한다. 비워 두면 재생하지 않는다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Audio", meta = (Categories = "Audio.Context"))
	FGameplayTag CombatLoopAudioContext;

	virtual bool ShouldPlayCombatLoopAudio() const;

	UFUNCTION()
	void OnRep_InCombat();

	UFUNCTION()
	void OnRep_RuntimeStat();

	double NextFlightPathRequestTime = 0.0;
	double NextEnvQueryRequestTime = 0.0;
	mutable FEnemyCombatTacticalEpisode CombatTacticalEpisode;
	uint64 CombatReservationRequest = 0;
	uint64 CombatYieldMovementReservation = 0;
	uint64 CombatYieldMovementSerial = 0;
	FVector CombatYieldProtectedStart = FVector::ZeroVector;
	FVector CombatYieldProtectedEnd = FVector::ZeroVector;
	TWeakObjectPtr<AController> CombatYieldController;
	TWeakObjectPtr<AActor> CombatYieldTarget;
	int32 CombatYieldGeneration = INDEX_NONE;
	int32 CombatYieldLease = INDEX_NONE;
	mutable double NextCombatYieldPriorityCheckAt = -1.0;
	mutable bool bCombatYieldPriorityReady = false;
	double NextCombatAllyBlockCheckAt = -1.0;
	uint64 CombatNavigationPathReservation = 0;
	uint64 CombatNavigationPathSerial = 0;
	FVector CombatNavigationPathDestination = FVector::ZeroVector;
	TArray<FVector> CombatNavigationPath;
	bool bCombatNavigationProgressOnly = false;
	// 대상 교체로 남겨 둔 경로 형상이다. 새 대상 검사와 예약을 통과하기 전에는 이동 권한이 없다.
	bool bCombatNavigationRetargetPending = false;
	FVector CombatNavigationRetargetVelocity = FVector::ZeroVector;
	FVector CombatNavigationRetargetVelocityDestination = FVector::ZeroVector;
	double CombatNavigationRetargetVelocityExpiresAt = -1.0;
	TWeakObjectPtr<AActor> CombatNavigationPathTarget;
	TWeakObjectPtr<AController> CombatNavigationPathController;
	int32 CombatNavigationPathGeneration = INDEX_NONE;
	int32 CombatNavigationPathLease = INDEX_NONE;
	TWeakObjectPtr<URoomCombatSubsystem> TacticalFailureRooms;
	FDelegateHandle TacticalObstacleHandle;
	TWeakObjectPtr<AActor> TacticalSightTarget;
	double TacticalSightBlockedAt = -1.0;
	void HandleCombatTacticalObstacleOpened(const FBox& Bounds);
	uint64 SharedTargetRevision = 0;
	uint64 ConsumedSharedTargetRevision = 0;
	uint64 NextSearchEpisodeSerial = 0;
	bool bHasLastKnownPlayerLocation = false;
	// 좌표를 만든 출처를 함께 보관해 연출 진입 시 다른 대상의 단서는 보존한다.
	TWeakObjectPtr<AActor> LastKnownPlayerSource;
	TWeakObjectPtr<AActor> SharedTargetSource;
	FEnemySearchEpisode SearchEpisode;

	// Task 재진입과 실제 이동 시간을 분리하여 실패 복구 예산만 Pawn에 보존한다.
	bool bReturnHomeRecoveryActive = false;
	bool bReturnHomeGuarding = false;
	bool bReturnHomeFallback = false;
	int32 ReturnHomeCandidateChecks = 0;
	FVector SelectedReturnHomeDestination = FVector::ZeroVector;
	bool bReturnHomeFlightActive = false;
	bool bReturnHomeRecoveryExhausted = false;
	bool bReturnHomeRecoverySuspended = false;
	int32 ReturnHomeRequests = 0;
	int32 ReturnHomeGeneration = INDEX_NONE;
	int32 ReturnHomeLease = INDEX_NONE;
	uint64 ReturnHomeRequestSerial = 0;
	double ReturnHomeWaitingSince = -1.0;
	double ReturnHomeRecoveryElapsed = 0.0;
	double ReturnHomeNextAttemptAt = 0.0;
	TWeakObjectPtr<AController> ReturnHomeController;
	TWeakObjectPtr<URoomCombatSubsystem> ReturnHomeRooms;
	TWeakObjectPtr<ARoomVolume> ReturnHomeSnapshot;
	FBox ReturnHomeSnapshotBounds = FBox(ForceInit);
	FBox ReturnHomeFailureBounds = FBox(ForceInit);
	TArray<FBox> ReturnHomeRecoveryChanges;
	FDelegateHandle ReturnHomeObstacleHandle;
	FDelegateHandle ReturnHomeReadinessHandle;
	void RestartReturnHomeRecovery();
	void SuspendReturnHomeRecovery();
	// 대기 후보는 최신 하나만 보관한다. 실행 중 위치는 새 피격이나 원래 단서 만료로 덮어쓰지 않는다.
	FEnemyHitClue PendingHitClue;
	// 인지 누적, 추적 유예, 피격 단서 TTL과 분리한다. 스턴 중에도 원래 기한이 흐른다.
	double LastAlertClueAt = -1.0;
	TWeakObjectPtr<AActor> AlertClueSource;
	FEnemyHitClue ActiveHitClue;
	bool bProcessingDamageHitResponse = false;
	enum class EHitResponsePhase : uint8 { None, Confirm, Move, Search };
	EHitResponsePhase HitResponsePhase = EHitResponsePhase::None;
	double HitConfirmationStartedAt = -1.0;
	double HitResponseLastEndedAt = -1.0;
	bool bHitReturnDirectionOnly = false;
	bool bHitMovementAdopted = false;
	FVector HitSearchCenter = FVector::ZeroVector;
	bool bObservedInvestigationPending = false;
	bool bInvestigatingObservedLocation = false;
	FVector ObservedInvestigationLocation = FVector::ZeroVector;
	double ObservedInvestigationAt = -1.0;
	void FinishHitResponse();
	bool IsHitResponseCommitted() const;
	uint64 NextHitClueSerial = 0;
	uint64 LastRecordedHitClueSerial = 0;
	double LastRecordedHitClueAt = -1.0;
	bool CanStorePerceptionClue() const;
	bool IsHitClueValid(const FEnemyHitClue& Clue) const;
	static constexpr int32 MaxHeardNoiseCandidates = 8;
	TArray<FEnemyHeardNoise, TInlineAllocator<MaxHeardNoiseCandidates>> HeardNoiseCandidates;
	FEnemyPerceptionGoal PerceptionGoal;
	FEnemyVisualInvestigation VisualInvestigation;
	uint64 VisualInvestigationRevision = 0;
	uint64 ObservedInvestigationRevision = 0;
	uint64 NextHeardNoiseSerial = 0;
	FEnemyNoiseDirectionConfirmation NoiseDirectionConfirmation;
	uint64 NextNoiseDirectionConfirmationSerial = 0;
	FTimerHandle NoiseDirectionConfirmationTimer;
	bool bNoiseDirectionEvaluationPending = false;
	FEnemyHeardNoise DeferredNoiseDirectionClue;
	uint64 DeferredNoiseInvestigationSerial = 0;
	bool bDeferredNoiseDirectionReady = false;
	bool bDeferredNoiseDirectionStationary = false;
	FVector NoiseInvestigationTravelDirection = FVector::ZeroVector;
	float NoiseDirectionRotationSpeed = 180.0f;
	float NoiseDirectionTurnSign = 1.0f;
	float NoiseInvestigationAcceptanceRadius = 50.0f;
	FEnemyHeardNoise FailedNoiseInvestigationClue;
	FBox FailedNoiseInvestigationBounds = FBox(ForceInit);
	double NoiseInvestigationFailedAt = -1.0;
	bool bNoiseFailureRetryAllowed = false;
	TWeakObjectPtr<class URoomCombatSubsystem> NoiseFailureRooms;
	FDelegateHandle NoiseFailureObstacleHandle;
	void ClearNoiseInvestigationFailure();
	void HandleNoiseInvestigationObstacleOpened(const FBox& Bounds);
	bool IsFailedNoiseLocation(const FVector& Location) const;
	bool CanRunNoiseDirectionConfirmation(bool bNearReaction = false, const TCHAR** OutReason = nullptr) const;
	bool TryGetNearDirectionConfirmationNoise(FEnemyHeardNoise& OutNoise) const;
	uint64 LastNoiseDirectionBlockedClueSerial = 0;
	const TCHAR* LastNoiseDirectionBlockedReason = nullptr;
	bool IsNoiseDirectionMerged(const FEnemyHeardNoise& Noise) const;
	void MergePendingNoiseDirections();
	void ScheduleNoiseDirectionConfirmationEnd();
	void ClearNoiseDirectionConfirmation();
	double LastPerceptionObservedAt = -1.0;
	FTimerHandle PerceptionGoalTimer;
	bool bNoiseInvestigationActive = false;
	bool bNoiseInvestigationSearching = false;
	uint64 NoiseInvestigationSerial = 0;
	FVector NoiseInvestigationLocation = FVector::ZeroVector;
	// 발생 좌표는 고정 보관한다. 위 Location은 도착/실패 후 실제 수색 중심으로 바뀔 수 있다.
	FEnemyHeardNoise NoiseInvestigationClue;
	double LastNoiseDestinationChangedAt = -1.0;
	double ConsumedNoiseAt = -1.0;
	bool IsNoiseDestinationChangeReady(uint64 ClueSerial) const;
	bool IsHeardNoiseValid(const FEnemyHeardNoise& Noise) const;
	bool SelectHeardNoise(FEnemyHeardNoise& OutNoise, bool bRequireNewObservation) const;
	bool CanReplaceNoiseDestination(const FEnemyHeardNoise& Noise) const;
	bool TryGetNoiseGoalClue(FEnemyHeardNoise& OutClue) const;
	void LogNoiseInvestigationDiagnostic(const TCHAR* Stage, const FEnemyHeardNoise& Clue, const TCHAR* Reason) const;
	bool CommitToNonCombatAfterSearch();
	TWeakObjectPtr<AActor> TrackedTarget;
	bool UsesCombatNavigationObservation() const;
	TWeakObjectPtr<AActor> CombatNavigationObservedTarget;
	FVector CombatNavigationObservedLocation = FVector::ZeroVector;
	TWeakObjectPtr<AEnemyAIController> TrackingController;
	TWeakObjectPtr<UEnemyRoomSubsystem> TrackingRooms;
	FGameplayTag TrackingRoomTag;
	FTimerHandle TargetTrackingTimer;
	double TargetTrackingExpiresAt = 0.0;
	double NextTargetReevaluationAt = 0.0;
	double TargetSelectedAt = -1.0;
	double TargetSelectionBlockedAt = -1.0;
	bool bTargetSelectionBoundaryPending = false;
	TWeakObjectPtr<AActor> TargetSelectionBurstTarget;
	bool bTrackingFromRoom = false;
	bool bTrackingAnnounced = false;
	bool bTrackingWasDirectlyVisible = false;
	bool bTrackingExpiredForSearch = false;
	TWeakObjectPtr<AActor> ActiveAttackTarget;
	TWeakObjectPtr<AActor> PreparedAttackTarget;
	TWeakObjectPtr<ARangedWeaponBase> PreparedAttackWeapon;
	TWeakObjectPtr<AEnemyAIController> PreparedAttackController;
	struct FTargetAttackPreparationHistory
	{
		TWeakObjectPtr<AActor> Target;
		TWeakObjectPtr<ARangedWeaponBase> Weapon;
		TWeakObjectPtr<AEnemyAIController> Controller;
		double ExpiresAt = 0.0;
		float Remaining = 0.0f;
		float Duration = 0.0f;
		int32 Generation = 0;
		int32 Lease = 0;
		int32 TargetGeneration = 0;
		int32 TargetLease = 0;
		uint32 TargetHackRevision = 0;
		bool bComplete = false;
	};
	// 선택 중인 대상 하나와 보관 이력을 합해 최대 네 대상만 유지한다.
	TArray<FTargetAttackPreparationHistory> TargetAttackPreparationHistory;
	struct FTargetAttackAttemptRecord
	{
		TWeakObjectPtr<AActor> Target;
		TWeakObjectPtr<UPrimitiveComponent> Blocker;
		FVector Origin = FVector::ZeroVector;
		FVector Aim = FVector::ZeroVector;
		FVector Impact = FVector::ZeroVector;
		FBox FailureBounds = FBox(ForceInit);
		int32 TargetGeneration = 0;
		int32 TargetLease = 0;
		uint32 TargetHackRevision = 0;
		bool bUsed = false;
		bool bAlternativesExhausted = false;
	};
	TArray<FTargetAttackAttemptRecord> TargetAttackAttemptRecords;
	TWeakObjectPtr<ARangedWeaponBase> AttemptWeapon;
	TWeakObjectPtr<AController> AttemptController;
	int32 AttemptGeneration = INDEX_NONE;
	int32 AttemptLease = INDEX_NONE;
	int32 ActiveAttemptIndex = INDEX_NONE;
	double TargetAttackAttemptEndsAt = -1.0;
	float TargetAttackAttemptDuration = 0.0f;
	bool bTargetAttackAttemptArmed = false;
	bool IsTargetAttackAttemptContractCurrent() const;
	bool HasCurrentTargetAttemptObservation() const;
	void RefreshTargetAttackAttemptContract();
	FTargetAttackAttemptRecord* FindTargetAttackAttemptRecord();
	int32 PreparedAttackGeneration = 0;
	int32 PreparedAttackLease = 0;
	int32 PreparedAttackTargetGeneration = 0;
	int32 PreparedAttackTargetLease = 0;
	uint32 PreparedAttackTargetHackRevision = 0;
	void PruneTargetAttackPreparationHistory();
	void StoreTargetAttackPreparation();
	bool RestoreTargetAttackPreparation();
	bool bResumeTargetAttackPreparation = false;
	bool bTargetAttackActive = false;
	bool bTargetAttackPreparationComplete = false;
	float TargetAttackPreparationRemaining = 0.0f;
	float TargetAttackPreparationDuration = 0.0f;
	bool bHasTargetAttackPreparationDuration = false;
	bool bTargetAttackAimWasReady = false;
	bool bTargetAttackFirstShotConsumed = false;
	TWeakObjectPtr<AActor> StationaryFireTarget;
	bool bStationaryFireShotConsumed = false;
	bool bStationaryFireRepositionRequested = false;
	mutable uint8 LastTargetAttackWaitReason = 255;
	void LogTargetAttackReadiness(const TCHAR* Stage) const;
	double TargetAttackRecoveryEndsAt = 0.0;
	void FinishTargetTracking();

	void InitializeGasVitality();
	void BindGasVitalityObservers();
	void UnbindGasVitalityObservers();
	void HandleHealthChanged(const FOnAttributeChangeData& ChangeData);
	void HandleStunnedTagChanged(const FGameplayTag StunnedTag, int32 NewCount);
	void HandleDeadTagChanged(const FGameplayTag DeadTag, int32 NewCount);
	bool ApplyDamageInternal(
		float DamageAmount,
		AController* DamageInstigator,
		AActor* DamageCauser,
		const FGameplayTag& DamageTag);
	void Die();

	// 연출 태그를 모든 클라이언트로 브로드캐스트한다. 서버에서만 호출한다.
	// GameplayCue 는 연출 전용 채널이다 — 여기서 게임플레이 상태를 바꾸지 않는다.
	//
	// Death 를 Dead GE( Infinite )에 붙이지 않고 명시 Execute 로 쏘는 이유:
	// Die() 는 같은 프레임에 HandleDeath() -> Destroy() 로 이어진다( GetDeathDestroyDelay 기본 0 ).
	// GE 에 큐를 달면 Add 경로를 타는데, ASC 가 액터와 함께 즉시 파괴되면서
	// 클라이언트가 OnActive 와 Removed 를 같은 업데이트로 받거나 아예 못 받는다.
	// Execute 는 일회성 브로드캐스트라 소스 액터의 수명과 무관하게 재생된다.
	void BroadcastDamageCue(const FOutlierDamageRequest& Request, float AppliedDamage) const;
	void BroadcastDeathCue() const;

	void ApplyCoreWeakPointRuntimeState();

	void SendEnemyStateTreeEventNextTick(FGameplayTag Tag);
	void SetDefaultEnemyType(EEnemyType EnemyType);
	virtual void ApplyClassStatOverrides();
	virtual void ApplyMovementFromRuntimeStat();
	virtual void PrepareForStateTreeStart();
	virtual bool ShouldActivateAsPreplacedEnemy() const { return true; }
	bool HasActiveStunTag() const;
	bool BeginPossessionProcess(APartnerCharacter* PartnerCharacter);
	void ConfirmPossessionProcess();
	bool ApplyPossessionPendingState();
	bool RemovePossessionPendingState();
	void PromotePreStunState(EEnemyCombatState DetectedState);
	void InitializeCombatMovementPreferences();
	void RefreshPerceptionConfigForCurrentState();
	void RefreshPerceptionTeamRegistration();

	UFUNCTION()
	void OnRep_AttackPhase(EEnemyAttackPhase PreviousPhase);

	UFUNCTION()
	void OnRep_AdaptationState(EEnemyAdaptationState PreviousState);

	UFUNCTION(BlueprintImplementableEvent, Category = "Enemy|Adaptation")
	void OnAdaptationStateChanged(
		EEnemyAdaptationState PreviousState,
		EEnemyAdaptationState NewState);

	// 서버에서 기본 무기를 스폰하고 Enemy 소켓에 장착한다.
	void EquipDefaultWeapon();

	// 방이 바뀌면 이전 방의 수색 목적지 예약을 즉시 반환한다.
	void HandleCurrentRoomTagChanged(FGameplayTag PreviousRoomTag, FGameplayTag NewRoomTag);
	void RemoveRoomTargetObserver();
	virtual void HandleDeath();
	void PerformDeathCleanup();

	// BeginPlay를 다시 거치지 않는 Actor가 다음 전투 수명을 시작할 수 있도록 사망/전투 흔적을 한곳에서 지운다.
	void ResetReusableCombatRuntime(const TCHAR* StateTreeStopReason);
	UEnemyAdaptationSubsystem* GetEnemyAdaptationSubsystem();
	void ReportFinalAdaptationResult();
	virtual void ResetPoolRuntimeState();
	void ResetPatrolPoints();
	virtual void ResetPoolPresentationState();
	virtual void PrepareForPoolIdle();
	// 행동 중단 여부는 기존 상태 로직이 결정하고, 파생 클래스는 작은 피격 연출만 정리한다.
	virtual void InterruptDamagePresentation(float BlendOutTime) {}
	// 서버 로컬 상태 변경과 GAS 통지를 표현에 반영한다. 게임플레이 상태는 변경하지 않는다.
	virtual void RefreshCombatStatePresentation();
	void RefreshAdaptationShieldPresentation();
	virtual void OnPoolStateApplied(EEnemyPoolState PreviousState) {}
	virtual bool ShouldResetPoolMontages() const { return true; }

	// 사망 시 원본 메시를 대체할, 미리 프랙처된 Geometry Collection.
	// 비워두면 파편 연출을 통째로 건너뛰고 기존 사망 동작 그대로 간다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Enemy|Death")
	TObjectPtr<UGeometryCollection> DeathDebrisCollection;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Enemy|Death")
	FGeometryCollectionDeathProfile DeathDebrisProfile;

	// 이펙트 이후 메쉬가 쪼개지는 지연 시간
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Enemy|Death", meta = (ClampMin = "0.0", UIMin = "0.0", Units = "s"))
	float DeathDebrisDelay = 0.0f;

	virtual void HideSourceMeshes();
	void SaveSourceMeshVisibility(USceneComponent* SourceMeshRoot);
	virtual float GetDeathDestroyDelay() const { return DeathDestroyDelay; }
	virtual bool TryApplyCommittedImpactVelocity(const FVector& ImpactVelocity);
	virtual void CancelCommittedAction();
	virtual void ApplyExplosionReactionPresentation(const FVector& Direction, float ReactionScale);
	FDelegateHandle HealthChangedHandle;
	FDelegateHandle StunnedTagChangedHandle;
	FDelegateHandle DeadTagChangedHandle;
	void AccumulateImpactVelocity(const FVector& ImpactVelocity);
	void RefreshImpactReactionDuration();
	void BeginPossessedImpactInputLock();
	void EndPossessedImpactInputLock();

	// 서버에서 모든 클라이언트에 폭발 반응 방향과 연출 강도를 전달한다.
	UFUNCTION(NetMulticast, Unreliable)
	void MulticastExplosionReaction(FVector_NetQuantizeNormal Direction, float ReactionScale);

	// 내성 방어막이 보이는 동안 총기 피격 위치만 전달한다. 놓쳐도 파문 하나가 빠질 뿐이다.
	UFUNCTION(NetMulticast, Unreliable)
	void MulticastAdaptationShieldHit(FVector_NetQuantize ImpactLocation);

	// 내성 파괴는 한 번뿐인 큰 연출이라 놓치면 방어막이 그냥 사라져 보이므로 Reliable 을 쓴다.
	UFUNCTION(NetMulticast, Reliable)
	void MulticastAdaptationShieldBreak(UNiagaraSystem* BreakVFX);

	// 파편은 놓치면 적이 그냥 사라져 보이므로 Reliable 을 쓴다.
	// ( 폭발 VFX/사운드는 GameplayCue 로 나가고 그쪽은 unreliable 이다 )
	UFUNCTION(NetMulticast, Reliable)
	void MulticastPlayDeathDebris(uint32 GameplayGeneration, int32 LeaseSerial,
		FTransform SourceTransform, FVector_NetQuantize100 DeathVelocity);
	friend class FOutlierDeathDebrisLifecycleTest;

	// 시체가 남은 DeathDestroyDelay 동안 트레이스/판정에 걸리지 않게 한다.
	void DisableDeathCollision();

	UFUNCTION(BlueprintImplementableEvent, Category = "Enemy|Explosion")
	void OnExplosionReaction(FVector Direction, float ReactionScale);

	bool bCombatDecisionRefreshPending = false;
	FVector AccumulatedImpactVelocity = FVector::ZeroVector;
	TWeakObjectPtr<AActor> MagneticPullSource;
	float CurrentImpactStrength = 0.0f;
	float CurrentPhysicalKnockbackDuration = 0.0f;
	float CurrentControlRecoveryDuration = 0.0f;
	float ImpactRecoveryElapsedTime = 0.0f;
	bool bImpactReactionActive = false;
	bool bMagneticPullActive = false;
	FTimerHandle PossessedImpactInputLockTimerHandle;
	FTimerHandle DeathDebrisTimerHandle;
	uint32 DeathDebrisPresentationSerial = 0;
	FActiveGameplayEffectHandle PossessionPendingEffectHandle;

	UPROPERTY(ReplicatedUsing = OnRep_PoolState, VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Pool")
	EEnemyPoolState PoolState = EEnemyPoolState::Unmanaged;

	// 서버의 공용 Stack에서 계산된 표현 전용 상태다. Listen Server는 변경 시 직접 이벤트를 받고,
	// 원격 클라이언트는 OnRep을 통해 동일한 방어막 표시와 색상을 적용한다.
	UPROPERTY(ReplicatedUsing = OnRep_AdaptationState, VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Adaptation")
	EEnemyAdaptationState AdaptationState = EEnemyAdaptationState::Normal;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Pool")
	int32 PoolGameplayGeneration = 0;
	int32 PreplacedGameplayGeneration = 0;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Pool")
	int32 PoolLeaseSerial = 0;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Pool")
	int32 PoolCombatPhaseIndex = INDEX_NONE;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Enemy|Pool")
	int32 PoolWaveIndex = INDEX_NONE;

	UFUNCTION()
	void OnRep_PoolState(EEnemyPoolState PreviousState);

	UFUNCTION(BlueprintNativeEvent, Category = "Enemy|Pool|Presentation")
	void OnPoolSpawnPresentationStarted(int32 GameplayGeneration, int32 LeaseSerial);
	virtual void OnPoolSpawnPresentationStarted_Implementation(
		int32 GameplayGeneration,
		int32 LeaseSerial);

	UFUNCTION(BlueprintNativeEvent, Category = "Enemy|Pool|Presentation")
	void OnPoolDeathPresentationStarted(int32 GameplayGeneration, int32 LeaseSerial);
	virtual void OnPoolDeathPresentationStarted_Implementation(
		int32 GameplayGeneration,
		int32 LeaseSerial);

	UFUNCTION(BlueprintImplementableEvent, Category = "Enemy|Pool|Presentation")
	void OnEnemyPoolStateChanged(EEnemyPoolState PreviousState, EEnemyPoolState NewState);

	void ApplyPoolState(EEnemyPoolState PreviousState);
	void SetPoolState(EEnemyPoolState NewState);
	void DestroyPoolAIController();
	void ReturnToOwningPool();
#if !UE_BUILD_SHIPPING && WITH_GAMEPLAY_DEBUGGER
	void LogReinforcementStateTreeSnapshot();
	FTimerHandle ReinforcementStateTreeDiagnosticTimerHandle;
	FString LastReinforcementStateTreeSnapshot;
	float LastReinforcementStateTreeLogTime = 0.0f;
#endif

	TWeakObjectPtr<UEnemyPoolSubsystem> OwningPoolSubsystem;
	bool bPoolReturnInProgress = false;
	struct FSourceMeshVisibility
	{
		TWeakObjectPtr<USceneComponent> Component;
		bool bVisible = true;
		bool bHiddenInGame = false;
	};
	TArray<FSourceMeshVisibility> SavedSourceMeshVisibility;
	TArray<TPair<TWeakObjectPtr<UPrimitiveComponent>, ECollisionEnabled::Type>> SavedDeathCollision;
	TWeakObjectPtr<UEnemyAdaptationSubsystem> CachedEnemyAdaptationSubsystem;
	EOutlierAdaptationDamageCategory LastAcceptedAdaptationDamageCategory =
		EOutlierAdaptationDamageCategory::Ignore;
	TSharedPtr<FOutlierStealthSession> LastAcceptedStealthSession;
	TWeakObjectPtr<AShooterCharacter> LastAcceptedDirectShooter;
	bool bDeathCleanupPerformed = false;
#if WITH_DEV_AUTOMATION_TESTS
	bool bPoolPresentationAutoCompleteForTesting = true;
#endif

	// 빙의된 VEC의 AttackAction 입력 진입점.
	// 소유 클라이언트는 시작/종료 상태만 RPC로 보내고 실제 발사는 서버 무기가 수행한다.
	void HandleStartAttackInput();
	void HandleStopAttackInput();
	void HandleReleasePossessionInput(const FInputActionValue& Value);
	void SetPossessedAttackHeld(bool bHeld);
	void ResetPossessedAttackInput();

	// 서버는 bIsPossessed를 다시 확인한 뒤 CurrentWeapon을 실행한다.
	UFUNCTION(Server, Reliable)
	void ServerStartWeaponAttack();

	UFUNCTION(Server, Reliable)
	void ServerStopWeaponAttack();
};
