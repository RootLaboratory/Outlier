// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "FirstPerson/FirstPersonCharacter.h"
#include "Engine/DataTable.h"
#include "Interface/WeaponMuzzleProvider.h"
#include "Interface/WeaponDamageModifierProvider.h"
#include "Interface/MeleeTargetInterface.h"
#include "AbilitySystemInterface.h"
#include "Damage/OutlierDamageReceiver.h"
#include "Interface/JumperAffectableInterface.h"
#include "Settings/OutlierInputUserSettings.h"
#include "PostProcess/OutlierReadabilityTarget.h"
#include "Enemy/OutlierSightBoneCache.h"
#include "Enemy/OutlierBoneSight.h"
#include "PartnerCrosshairStateSource.h"
#include "PartnerCharacter.generated.h"

DECLARE_LOG_CATEGORY_EXTERN(LogPartnerInputDebug, Log, All);

UENUM(BlueprintType)
enum class EDroneMovementState : uint8
{
	Follow,
	Fly
};

UENUM(BlueprintType)
enum class EPartnerMoveMode : uint8
{
	Normal,
	FreeMove,
	SyncMove,
	CameraAssist
};

UENUM(BlueprintType)
enum class EPartnerBoundaryState : uint8
{
	Inside,
	Outside
};

UENUM(BlueprintType)
enum class EPartnerSkillType : uint8
{
	Shield,
	Scan,
	Hack,
	AreaOfEffect
};

UENUM(BlueprintType)
enum class EPartnerSkillUseResult : uint8
{
	Success,
	InvalidState,
	Cooldown,
	NoTarget,
	OutOfRange,
	NoLineOfSight
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnDroneMovementStateChanged, EDroneMovementState, NewState);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnPartnerSkillUseResult, EPartnerSkillType, SkillType, EPartnerSkillUseResult, Result);

class AShooterCharacter;
class UCurveFloat;
class UPartnerDistanceComponent;
class UPartnerMovementComponent;
class UPartnerSupportComponent;
class UPartnerCombatComponent;
class UPartnerHackComponent;
class UPartnerEMPComponent;
class UPartnerSpriteAnimationComponent;
class UOutlierUpgradeComponent;
class UNiagaraComponent;
class UNiagaraSystem;
class UOutlierAbilitySystemComponent;
class UOutlierVitalAttributeSet;
class UOutlierPartnerMovementAttributeSet;
class UOutlierPartnerCombatAttributeSet;
class UPartnerVitalityComponent;
class ULocalPlayer;
class ULocalPlayerSettingsSubsystem;
class UEnhancedInputLocalPlayerSubsystem;
class UEnhancedInputUserSettings;

class USceneComponent;
class ALaserWeapon;
class ARangedWeaponBase;
struct FGameplayEffectSpec;
struct FActiveGameplayEffectHandle;
struct FOnAttributeChangeData;
UCLASS()
class OUTLIER_API APartnerCharacter : public AFirstPersonCharacter, public IWeaponMuzzleProvider, public IWeaponDamageModifierProvider, public IAbilitySystemInterface, public IOutlierDamageReceiver, public IMeleeTargetInterface, public IJumperAffectableInterface, public IOutlierReadabilityTarget, public IAISightTargetInterface, public IPartnerCrosshairStateSource
{
	GENERATED_BODY()

	friend class UPartnerMovementComponent;
	friend class FPartnerAssistNavigationTest;
	friend class FPartnerFollowLifecycleTest;
	friend class UPartnerSupportComponent;
	friend class UPartnerCombatComponent;
	friend class UPartnerDistanceComponent;
	friend class UPartnerHackComponent;
	friend class UPartnerEMPComponent;
	friend class FPartnerStandbyTest;
	friend class FOutlierSlideSuitRecoveryTest;
	friend class FOutlierSightBoneTargetsTest;
public:
	const FOutlierSightBoneCache& ResolveSightBoneRegistration() const;
	virtual UAISense_Sight::EVisibilityResult CanBeSeenFrom(
		const FCanBeSeenFromContext& Context, FVector& OutSeenLocation,
		int32& OutNumberOfLoSChecksPerformed, int32& OutNumberOfAsyncLosCheckRequested,
		float& OutSightStrength, int32* UserData = nullptr,
		const FOnPendingVisibilityQueryProcessedDelegate* Delegate = nullptr) override;

	/** 기존 직렬화 설정을 유지한다. 가독성 표현에는 공통 예약 비트(16)를 사용한다. */
	UPROPERTY(VisibleDefaultsOnly, BlueprintReadOnly, Category = "PostProcess|Readability")
	int32 ReadabilityStencilValue = IOutlierReadabilityTarget::DefaultReadabilityStencilValue;

	virtual void InitializeReadabilityStencil_Implementation(bool bPreserveExistingStencil) override;

	friend class FPartnerSprintInputModeTest;
	friend class FPartnerRebootInputTest;
	friend class FPartnerMovementRecoveryTest;
protected:
	// FP 메시나 표정 Sprite가 아닌 실제 월드 메시의 본 이름을 등록한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "AI|Sight")
	TArray<FName> SightBones;

	mutable FOutlierSightBoneCache SightBoneCache;
	FOutlierBoneSight BoneSight;

	// Components
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierAbilitySystemComponent> OutlierAbilitySystemComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierVitalAttributeSet> VitalAttributeSet;

	// Move/BoostSpeed. DT_Partner_Move 기본값으로 초기화되고, Upgrade 트리(Attribute.Partner.MoveSpeed /
	// Attribute.Partner.BoostSpeed)가 실시간으로 조정한다. BindGasMobilityObservers 가 값 변경을
	// CharacterMovement / PartnerMovementComponent 에 즉시 반영한다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierPartnerMovementAttributeSet> MobilityAttributeSet;

	UPROPERTY(VisibleAnywhere, Category = "GAS")
	TObjectPtr<UOutlierPartnerCombatAttributeSet> CombatAttributeSet;

	// 빙의 성공 시 업그레이드 배율과 곱해 전달한다. Partner 본체 공격에는 사용하지 않는다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Partner|Possession", meta = (ClampMin = "1.0"))
	float BasePossessionDamageMultiplier = 1.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UPartnerVitalityComponent> PartnerVitalityComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPartnerDistanceComponent> DistanceComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPartnerSpriteAnimationComponent> FaceSpriteAnimationComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPartnerMovementComponent> MovementComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPartnerSupportComponent> SupportComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPartnerCombatComponent> CombatComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPartnerHackComponent> HackComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPartnerEMPComponent> EMPComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UOutlierUpgradeComponent> UpgradeComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<USceneComponent> ThirdPersonTiltRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<USceneComponent> FirstPersonWeaponRoot;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Attachment")
	FName FirstPersonWeaponAttachSocketName = TEXT("FirstPerson");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Attachment")
	FName ThirdPersonWeaponAttachSocketName = TEXT("ThirdPerson");

	// 권총은 장착 무기 메시를 우선 사용하고, 소켓이 없으면 Partner 본체 메시에서 같은 이름을 찾는다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Presentation")
	FName FirstPersonWeaponMuzzleSocketName = TEXT("Muzzle");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon|Presentation")
	FName ThirdPersonWeaponMuzzleSocketName = TEXT("Muzzle");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "VFX")
	TObjectPtr<UNiagaraSystem> BoostVFX;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "VFX")
	FName BoostVFXSocketPrefix = TEXT("Boost");

	// Move Data
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float MoveSpeed = 300.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float BoostSpeed = 500.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float VerticalSpeed = 300.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float Acceleration = 1800.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float Deceleration = 1600.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float SyncMoveDistance = 500.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float SyncMoveInterpSpeed = 8.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float CameraAssistStrength = 0.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Move")
	float CameraAssistInterpSpeed = 12.0f;

	// Control Data
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float LookSensitivity = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float PitchMin = -80.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float PitchMax = 80.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float LookInputDeadZone = 0.05f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float TurnInterpSpeed = 12.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float RotationLagAmount = 0.08f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float RotationLagRecoverSpeed = 10.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float CameraPitchOnMove = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float CameraRollOnTurn = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float CameraRollInterpSpeed = 8.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float MeshInertialTiltScale = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float CameraInertialTiltScale = 0.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float ViewModelInertialTiltScale = 0.8f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float InertialTiltReboundRatio = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float InertialTiltReboundMaxScale = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float InertialTiltReboundInterpMultiplier = 2.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	float InertialTiltRecoverInterpMultiplier = 1.8f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Control")
	TSoftObjectPtr<UCurveFloat> TurnFeelCurve;

	// Skill Data - Scan
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Scan")
	float ScanRange = 1000.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Scan")
	float ScanDuration = 3.0f;

	// Material-only range. Expansion speed is shared with DT ScanRange / ScanDuration.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Skill|Scan", meta = (ClampMin = "0.0", Units = "cm"))
	float ScanVisualRange = 1000.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Scan")
	float ScanCooldown = 10.0f;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Scan")
	float ScanExpandSpeed = 5.0f;

	
	// Skill Data - Hack
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Hack")
	float HackEffectiveRange = 300.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Hack")
	float HackMiniGameTime = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Hack")
	float HackCooldown = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Hack", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HackCancelCooldownRefundRate = 0.9f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Hack")
	float HackFailPenaltyTime = 3.0f;

	// Skill Data - EMP
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|EMP")
	float AreaOfEffectRange = 1500.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|EMP")
	float EMPMarkingTime = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|EMP")
	float EMPStunDuration = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|EMP")
	float AreaOfEffectCooldown = 30.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|EMP")
	int32 EMPMaxTargets = 99;

	// Skill Data - Shield
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Shield")
	float ShieldRange = 200.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Shield")
	float ShieldDuration = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Shield")
	float ShieldCooldown = 20.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Shield")
	float ShieldAmount = 100.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Shield")
	float ShieldDecayRate = 20.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill|Shield")
	float ShieldDecayDelay = 1.0f;

	// Skill Common
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill")
	float CoolDown = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill")
	float Duration = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill")
	float CastTime = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Skill")
	uint8 bRequireLineOfSight : 1 = true;

	// Boundary Data
	// Injected from the Shooter suit data on the server and shared with the Partner HUD.
	UPROPERTY(ReplicatedUsing = OnRep_SuitDisableBoundaryRadius, VisibleInstanceOnly, BlueprintReadOnly, Category = "Boundary")
	float SuitDisableBoundaryRadius = 500.0f;

	UFUNCTION()
	void OnRep_SuitDisableBoundaryRadius();

	// CameraAssist Data
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	float AssistTargetOffset = 50.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	FVector AssistTargetLocalOffset = FVector(0.0f, 0.0f, 50.0f);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	float AssistMinDistance = 100.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	float AssistMaxDistance = 800.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	float AssistMaxAngle = 90.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	float AssistDeadZoneAngle = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	float AssistInterpSpeed = 100.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "CameraAssist")
	float AssistStrength = 100.0f;

	// Replicated 
	UPROPERTY(ReplicatedUsing = OnRep_DroneMovementState, VisibleAnywhere, BlueprintReadOnly, Category = "State")
	EDroneMovementState MovementState = EDroneMovementState::Follow;

	UPROPERTY(ReplicatedUsing = OnRep_MoveMode, VisibleAnywhere, BlueprintReadOnly)
	EPartnerMoveMode MoveMode = EPartnerMoveMode::Normal;

	UPROPERTY(Replicated, VisibleAnywhere, BlueprintReadOnly)
	EPartnerBoundaryState BoundaryState = EPartnerBoundaryState::Inside;

	UPROPERTY(Replicated, VisibleAnywhere, BlueprintReadOnly)
	FVector SyncLocalOffset = FVector::ZeroVector;

	UPROPERTY(Replicated)
	uint8 bShieldActive : 1;

	UPROPERTY(Replicated)
	uint8 bScanning : 1;

	FTimerHandle BoostNoiseTimerHandle;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Noise|Boost", meta = (ClampMin = "0.05"))
	float BoostNoiseInterval = 0.5f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Noise|Boost", meta = (ClampMin = "0.0"))
	float BoostNoiseLoudness = 1.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Noise|Boost", meta = (ClampMin = "0.0"))
	float BoostNoiseMaxRange = 1000.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Noise|Boost", meta = (ClampMin = "0.0"))
	float BoostNoiseMinimumSpeed = 10.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Noise|Boost")
	FName BoostNoiseTag = TEXT("Boost");

	UPROPERTY(ReplicatedUsing = OnRep_IsAccelerate, VisibleAnywhere, BlueprintReadOnly, Category = "Move")
	uint8 bIsAccelerate : 1 = false;
	uint8 bPartnerDataInitialized : 1 = false;

	UPROPERTY(Replicated, VisibleAnywhere, BlueprintReadOnly, Category = "Partner|EnemyPossession")
	uint8 bHiddenForEnemyPossession : 1 = false;

	// DataTable
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Data")
	FDataTableRowHandle DroneMoveDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Data")
	FDataTableRowHandle DroneControlDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Data")
	FDataTableRowHandle PartnerSkillCommonDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Data")
	FDataTableRowHandle PartnerSkillDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Data")
	FDataTableRowHandle PartnerSurvivalDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Data")
	FDataTableRowHandle VitalityDataRow;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Data")
	FDataTableRowHandle PartnerCameraAssistDataRow;

	UPROPERTY()
	TObjectPtr<AShooterCharacter> CachedShooterCharacter;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UNiagaraComponent>> BoostVFXComponents;

protected:
	virtual void PostInitializeComponents() override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void OnRep_Controller() override;
	virtual void PawnClientRestart() override;
	void LogActionInputState(const TCHAR* Event) const;
	virtual void OnRep_PlayerState() override;
	virtual float ReceiveOutlierDamage(const FOutlierDamageRequest& Request) override;

	virtual void UnPossessed() override;
	void RefreshAbilitySystemActorInfo();
	virtual void SetupPlayerInputComponent(class UInputComponent* PlayerInputComponent) override;
	virtual void DoMove(float Right, float Forward) override;
	virtual void PrepareForSuitTransition() override;
	virtual void OnSuitTransitionBlockChanged() override;
	virtual bool CanResumeMovementAfterSuitTransition() const override;
	virtual bool CanRestoreFlyingAfterSuitTransition() const override { return true; }
	virtual void OnMoveInputUpdated(const FVector2D& MoveValue);
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	// AFirstPersonCharacter의 AttackAction 입력 진입점.
	// 실제 권한 처리와 무기 호출은 CombatComponent의 공개 공격 API에 위임한다.
	virtual void TryStartAttack() override;
	virtual void TryStopAttack() override;
	void HandleAttackInputCanceled();
	void HandleLaserAttackStarted();
	void HandleLaserAttackReleased();
	void HandleLaserAttackCanceled();

	UPROPERTY(ReplicatedUsing = OnRep_LaserWeapon)
	TObjectPtr<ALaserWeapon> LaserWeapon;

	UFUNCTION()
	void OnRep_LaserWeapon();
	void SetLaserWeapon(ALaserWeapon* Weapon);


	void AreaOfEffect();
	void CameraAssist();
	void StopCameraAssist();
	void TryHacking();
	void EndHacking();
	void Hacking(AActor* TargetActor);
	void TryEMP();
	//
	void Scan();
	void Shield();
	void SyncMove();
	void StopSyncMove();
	void ToggleAccelerate();
	void ReleaseAccelerate();
	void BindLocalInputSettings();
	void UnbindLocalInputSettings();
	void HandleAccelerateContextChanged(EOutlierPlayerRole SettingsRole);
	UFUNCTION()
	void HandleAccelerateModeChanged(EOutlierPlayerRole SettingsRole, EOutlierSprintInputMode Mode);
	UFUNCTION()
	void HandleAccelerateMappingsRebuilt();
	UFUNCTION()
	void HandleLocalInputSettingsInitialized(const UEnhancedInputUserSettings* Settings);
	TWeakObjectPtr<ULocalPlayerSettingsSubsystem> LocalInputSettings;
	TWeakObjectPtr<UEnhancedInputLocalPlayerSubsystem> AccelerateInputSubsystem;
	TArray<FKey> AccelerateInputKeys;
	TArray<FKey> AttackInputKeys;
	TArray<FKey> LaserAttackInputKeys;
	EOutlierSprintInputMode AccelerateInputMode = EOutlierSprintInputMode::Toggle;
	bool bAccelerateInputHeld = false;
	// 실행 중인 가속과 분리해 재부팅 중에도 Hold/Toggle의 최신 의도를 보존한다.
	bool bAccelerateRequested = false;
	bool bAccelerateNeedsFreshPress = false;
	uint8 LastDebugBoostBlockMask = 0;
	bool bRebootActionRecoveryPending = false;
	// 서버 수명주기와 요청 순번을 함께 검사해 지연된 ON이 초기화 이후 되살아나지 않게 한다.
	UPROPERTY(ReplicatedUsing = OnRep_AccelerateInputEpoch)
	uint32 AccelerateInputEpoch = 1;
	uint32 NextAccelerateInputRequest = 0;
	uint32 ProcessedAccelerateInputRequest = 0;
	UFUNCTION()
	void OnRep_AccelerateInputEpoch();
	void ApplyAccelerateInput(bool bAccelerate);
	void VerticalMove(const FInputActionValue& Value);
	void StopVerticalMove();
	void SetBoundaryOutside(bool bOutside);
	EPartnerBoundaryState GetBoundaryOutside();

	UPartnerHackComponent* GetRuntimeHackComponent() const;
	UPartnerEMPComponent* GetRuntimeEMPComponent() const;

	void HandleFlightModePreferenceChanged(EOutlierPartnerFlightMode Mode);
	void RestoreManualMoveMode();
	static bool IsManualMoveMode(EPartnerMoveMode Mode);
	EPartnerMoveMode PreferredManualMoveMode = EPartnerMoveMode::Normal;
	bool bHasLocalFlightPreference = false;
	void ApplyMoveMode(EPartnerMoveMode NewMode);
	void ApplyAccelerateState(bool bNewAccelerate);
	void RefreshMovementLoopAudio();
	void StartBoostNoiseTimer();
	void StopBoostNoiseTimer();
	void ReportBoostNoise();
	void AttachBoostVFXToMeshes();
	void AttachBoostVFXToMesh(USkeletalMeshComponent* MeshComponent);
	void CleanupBoostVFXComponents();

	UFUNCTION(Server, Reliable)
	void ServerSetManualMoveMode(EPartnerMoveMode NewMode);

	UFUNCTION(Server, Reliable)
	void ServerSetAccelerate(bool bNewAccelerate, uint32 Request, uint32 Epoch);

	void EnsurePartnerDataInitialized();
	void InitializeFromDataTables();
	void BindPartnerCooldownUIObserver();
	void UnbindPartnerCooldownUIObserver();
	void HandlePartnerCooldownEffectAdded(
		UAbilitySystemComponent* AbilitySystem,
		const FGameplayEffectSpec& EffectSpec,
		FActiveGameplayEffectHandle EffectHandle);
	void RefreshPartnerCooldownUI();
	void NotifyPartnerCooldownUI(const FGameplayTag& CooldownTag);
	void HandlePartnerCooldownTagChanged(const FGameplayTag CooldownTag, int32 NewCount);
	void HandlePartnerHackChargesChanged(bool bRecovered);
	void TryActivatePartnerSkill(const FGameplayTag& AbilityTag);
	FDelegateHandle PartnerCooldownEffectAddedHandle;
	FDelegateHandle SkillCooldownTimeChangedHandle;
	void HandleSkillCooldownTimeChanged(const FGameplayTag& CooldownTag);
	FDelegateHandle PartnerHackChargesChangedHandle;
	TMap<FGameplayTag, FDelegateHandle> PartnerCooldownTagHandles;

	void BindGasCombatObservers();
	void UnbindGasCombatObservers();
	void HandleStunMultiplierChanged(const FOnAttributeChangeData& ChangeData);
	void HandleAttackStunnedTagChanged(const FGameplayTag Tag, int32 NewCount);
	FDelegateHandle StunMultiplierChangedHandle;
	FDelegateHandle AttackStunnedTagChangedHandle;
	FWeaponDamageModifiers CachedWeaponDamageModifiers;

	void BindGasMobilityObservers();
	void UnbindGasMobilityObservers();
	void HandleMoveSpeedChanged(const FOnAttributeChangeData& ChangeData);
	void HandleBoostSpeedChanged(const FOnAttributeChangeData& ChangeData);
	void RefreshMobilityFromAttributes();
	void HandleRebootingTagChanged(const FGameplayTag Tag, int32 NewCount);
	FDelegateHandle MoveSpeedChangedHandle;
	FDelegateHandle BoostSpeedChangedHandle;
	FDelegateHandle RebootingTagChangedHandle;

	// RDG Partner KnockDown 화면 연출. 로컬로 조종 중이고 다운(State.Rebooting)이면 켜고, 아니면 끈다.
	// 남은 시간은 Reboot GE에서 읽어 늦게 들어와도 진행 중인 시점부터 맞춘다. bForceStop은 EndPlay용.
	void RefreshKnockDownPostProcess(bool bForceStop = false);
	// 연출을 켜 둔 로컬 플레이어. 빙의가 풀리면 컨트롤러가 사라지므로 끌 대상을 따로 기억한다.
	TWeakObjectPtr<ULocalPlayer> KnockDownPostProcessLocalPlayer;

	virtual void LookInput(const FInputActionValue& Value) override;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Partner|Standby", meta = (ClampMin = "0.5", Units = "s"))
	float StandbyDelay = 3.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Partner|Standby", meta = (ClampMin = "0.0", Units = "cm/s"))
	float StandbySpeedThreshold = 5.0f;

	void UpdateStandby(float DeltaSeconds);
	bool CanEnterStandby() const;
	void SetStandby(bool bNewStandby);

	UFUNCTION(Server, Unreliable)
	void ServerNotifyStandbyActivity();

	float StandbyInactiveSeconds = 0.0f;
	double NextStandbyActivityReportTime = 0.0;
	FRotator StandbyLastAimRotation = FRotator::ZeroRotator;
	bool bStandbyAimInitialized = false;
public:
	// 입력 초기화와 일반 Release를 구분한다. 컨텍스트 복귀는 실제 새 키 Press 이후에만 허용한다.
	void ResetAccelerateInput();
	virtual void ResetMovementInput() override;
	void NotifyActionKeyPressed(FKey Key);
	/** 서버에서 판정하고 복제하는 대기 상태. AnimBP의 Active / Standby 전이에 사용한다. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Replicated, Category = "Partner|Standby")
	bool bIsStandby = false;

	/** 소유 클라이언트는 활동 사실만 알리고, 대기 판정과 게임플레이 권한은 서버가 유지한다. */
	UFUNCTION(BlueprintCallable, Category = "Partner|Standby")
	void NotifyStandbyActivity();

	/** 서버에서 스킬 실행에 성공했을 때만 화난 표정을 잠시 표시한다. */
	void NotifySkillExecuted();

	virtual UAbilitySystemComponent* GetAbilitySystemComponent() const override;
	virtual void BeginJumperEffect(FName EffectId, const FJumperMovementEffect& Effect, AActor* SourceActor) override;
	virtual void EndJumperEffect(FName EffectId, AActor* SourceActor) override;
	virtual bool CanShowMeleeTargetIndicator_Implementation(const AActor* /*InstigatorActor*/) const override { return false; }
	virtual FGameplayTagContainer GetOwnedGameplayTagsForQuery() const override;
	UOutlierAbilitySystemComponent* GetOutlierAbilitySystemComponent() const
	{
		return OutlierAbilitySystemComponent;
	}
	const UOutlierVitalAttributeSet* GetVitalAttributeSet() const { return VitalAttributeSet; }
	float GetBasePossessionDamageMultiplier() const
	{
		return FMath::IsFinite(BasePossessionDamageMultiplier)
			? FMath::Max(1.0f, BasePossessionDamageMultiplier) : 1.0f;
	}
	float GetPossessedWeaponDamageMultiplier() const;
	virtual void GetWeaponDamageModifiers(FWeaponDamageModifiers& OutModifiers) const override;
	const UOutlierPartnerMovementAttributeSet* GetMobilityAttributeSet() const { return MobilityAttributeSet; }
	UPartnerVitalityComponent* GetPartnerVitalityComponent() const { return PartnerVitalityComponent; }
	bool CanAcceptInput() const;
	UPROPERTY(BlueprintAssignable, Category = "Event")
	FOnDroneMovementStateChanged OnDroneMovementStateChanged;

	UPROPERTY(BlueprintAssignable, Category = "Event")
	FOnPartnerSkillUseResult OnPartnerSkillUseResult;

public:
	APartnerCharacter();

	virtual USkeletalMeshComponent* GetWeaponMuzzleComponent(bool bFirstPerson) const override;

	virtual FName GetWeaponMuzzleSocketName(bool bFirstPerson) const override
	{
		return bFirstPerson ? FirstPersonWeaponMuzzleSocketName : ThirdPersonWeaponMuzzleSocketName;
	}

	FName GetFirstPersonWeaponAttachSocketName() const { return FirstPersonWeaponAttachSocketName; }
	FName GetThirdPersonWeaponAttachSocketName() const { return ThirdPersonWeaponAttachSocketName; }
	USceneComponent* GetFirstPersonWeaponRoot() const { return FirstPersonWeaponRoot; }

	UFUNCTION()
	void OnRep_DroneMovementState();

	UFUNCTION()
	void OnRep_MoveMode();

	UFUNCTION()
	void OnRep_IsAccelerate();

	void SetShooterCharacter(AShooterCharacter* NewShooter);

	bool IsDebugPairInvulnerable() const;
	void ConfigureSuitDisableBoundaryRadius(float Radius);
	void NotifyOffensiveActionExecuted();
	
	UFUNCTION(Client, Reliable)
	void ClientNotifySkillUseResult(EPartnerSkillType SkillType, EPartnerSkillUseResult Result);

	float GetCurrentInertialCameraPitchDegrees() const;
	float GetCurrentInertialCameraRollDegrees() const;
	USceneComponent* GetThirdPersonTiltRoot() const { return ThirdPersonTiltRoot; }
	float GetMaxInertialCameraPitchDegrees() const { return FMath::Max(CameraPitchOnMove, 0.0f); }
	float GetMaxInertialCameraRollDegrees() const { return FMath::Max(CameraRollOnTurn, 0.0f); }

	void SetMovementState(EDroneMovementState State);
	void NotifyBoundaryUI(bool bDisabled);
	void ApplyDamagedEvent(float InRatio) const;
	void NullifyDamagedEvenet() const;

	void SetEnemyPossessionProtection(bool bEnabled);
	void StopActionsForReboot(bool bPreserveActionInput = true);
	// 페어 Shooter 사망 시 진행 중인 비행/부스트/능력을 의도까지 폐기하고 관성도 멈춘다. 서버 전용.
	void StopActionsForPairDeath();
	void FinishActionsAfterReboot();
	bool CanTrackActionInputIntent() const;
	// 페어 Shooter가 사망 상태면 리스폰으로 Pawn이 교체될 때까지 Partner 입력을 막는다.
	bool IsPairShooterDead() const;
	uint32 GetActionInputEpoch() const { return AccelerateInputEpoch; }
	void RefreshEnemyDetectionForVitality();

	// 입력뿐 아니라 Ability/BP에서도 사용할 수 있는 Partner 공격 API.
	// 소유 클라이언트에서 호출하면 CombatComponent가 서버 RPC로 전달한다.
	UFUNCTION(BlueprintCallable, Category = "Partner|Combat")
	void StartWeaponAttack();

	UFUNCTION(BlueprintCallable, Category = "Partner|Combat")
	void StopWeaponAttack();

	virtual void EquipWeapon(AWeaponBase* Weapon) override;
	bool EquipSuitWeapons(ARangedWeaponBase* Pistol, ALaserWeapon* Laser);
#if WITH_EDITOR
	void RemoveEditorSuitWeapon(AWeaponBase* Weapon);
#endif
	ALaserWeapon* GetLaserWeapon() const;
	virtual FPartnerCrosshairState GetPartnerCrosshairState() const override;
	void RefreshWeaponPresentation();

	UFUNCTION(BlueprintPure, Category = "Upgrade")
	UOutlierUpgradeComponent* GetUpgradeComponent() const { return UpgradeComponent; }

	void HandleAutoReloadRequested();

	// 슈트 획득 여부를 Partner HUD 에 투영한다.
	// PlayerState 가 페어의 양쪽 캐릭터 포인터를 들고 있으므로 거기서 이 함수를 부르고,
	// 로컬 여부는 여기서 스스로 판단한다 (AShooterCharacter::RefreshShooterSuitUI 와 같은 방식).
	void RefreshPartnerSuitUI();
	void RefreshDistanceMonitoring();
	void RefreshPartnerHackChargeUI(bool bPlayRecoveryFeedback = false);
};
