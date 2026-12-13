// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "FirstPerson/FirstPersonCharacter.h"
#include "GameplayTagContainer.h"
#include "AbilitySystemInterface.h"
#include "Perception/AISightTargetInterface.h"
#include "Enemy/OutlierSightBoneCache.h"
#include "Enemy/OutlierBoneSight.h"
#include "Damage/OutlierDamageReceiver.h"
#include "GAS/Data/OutlierShooterSuitAbilityDataRow.h"
#include "UI/UILayerTypes.h"
#include "Interface/JumperAffectableInterface.h"
#include "PostProcess/OutlierPostProcessVolume.h"
#include "Settings/OutlierInputUserSettings.h"
#include "Shooter/Anim/WeaponWallAvoidance.h"
#include "Shooter/Anim/WeaponWallShotPose.h"
#include "ShooterCharacter.generated.h"

class UInputAction;
class UEnhancedInputLocalPlayerSubsystem;
class UEnhancedInputUserSettings;
class ULocalPlayerSettingsSubsystem;
struct FInputActionValue;
struct FAnimNotifyEventReference;
class AWeaponBase;
class UShooterHealthComponent;
class UShooterInventoryComponent;
class UShooterCombatComponent;
class UShooterMovementComponent;
class UOutlierUpgradeComponent;
class ULocalPlayerUISubSystem;
class UShooterMainWidget;
class ULocalPlayer;
enum class EWeaponType : uint8;
class UAnimMontage;
class UCurveFloat;
class UMaterialInterface;
class APartnerCharacter;
class UOutlierAbilitySystemComponent;
class UPlayerRelocationQuery;
class UOutlierArenaSubsystem;
struct FPlayerRelocationResult;
class UAbilitySystemComponent;
struct FGameplayEffectSpec;
struct FActiveGameplayEffectHandle;
class UOutlierVitalAttributeSet;
class UOutlierShieldAttributeSet;
class UOutlierWeaponAttributeSet;
class UPartnerShieldRecipientComponent;
class UDataTable;
class USphereComponent;
class USkeletalMesh;
class UAnimInstance;
class UNiagaraSystem;
class UNiagaraComponent;
class UShooterReflectionBarrier;
class UShooterTeleportLayer;
struct FOnAttributeChangeData;
class UPackageMap;
class ASuitInteraction;
class APlayerController;
class AOutlierPlayerState;
class UOutlierAudioSubsystem;
class UVisualEventSubsystem;

namespace ShooterSlideSimulationTests
{
	struct FFixture;
}

UENUM()
enum class ESuitTransitionPhase : uint8
{
	Idle,
	FadingOut,
	Applying,
	FadingIn
};

UENUM()
enum class EReloadFireInput : uint8
{
	Press,
	Release,
	Cancel
};

// Slice 5의 Controller 연결은 이 서버 단계 변경을 전달하고, 실제 완료만 아래 응답 경계로 돌려준다.
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnSuitTransitionPhaseChanged, const FGuid&, ESuitTransitionPhase);

UENUM(BlueprintType)
enum class EShooterPresentation : uint8
{
	Uninitialized,
	PreSuit,
	Suit
};

USTRUCT()
struct OUTLIER_API FShooterPresentationState
{
	GENERATED_BODY()

	UPROPERTY()
	EShooterPresentation Presentation = EShooterPresentation::Uninitialized;

	UPROPERTY()
	bool bUseLegacyMeshes = false;

	// BP 설정이 비어 있는 이전 콘텐츠에만 사용한다. 선택 상태와 함께 복제한다.
	UPROPERTY()
	TObjectPtr<USkeletalMesh> LegacyFirstPersonMesh;

	UPROPERTY()
	TObjectPtr<USkeletalMesh> LegacyThirdPersonMesh;

	bool NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bOutSuccess);
};

template<>
struct TStructOpsTypeTraits<FShooterPresentationState> : TStructOpsTypeTraitsBase2<FShooterPresentationState>
{
	enum { WithNetSerializer = true };
};

USTRUCT(BlueprintType)
struct OUTLIER_API FShooterPresentationConfiguration
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Presentation")
	TObjectPtr<USkeletalMesh> FirstPersonMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Presentation")
	TSubclassOf<UAnimInstance> FirstPersonAnimClass;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Presentation")
	TObjectPtr<USkeletalMesh> ThirdPersonMesh = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Presentation")
	TSubclassOf<UAnimInstance> ThirdPersonAnimClass;

	bool IsEmpty() const;
	bool Validate(FString& OutError) const;
};

DECLARE_MULTICAST_DELEGATE_OneParam(FOnShooterDynamicCrosshairChanged, bool /*bAiming*/);
DECLARE_MULTICAST_DELEGATE(FOnShooterPresentationChanged);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnShooterAim, bool /*bAiming*/, int32 /*WeaponStencilValue*/);

UENUM(BlueprintType)
enum class EMovementState : uint8
{
	Idle,
	Walk,
	Run,
	Crouch,
	Jump,
	Slide
};

UENUM(BlueprintType)
enum class EWeaponMode : uint8
{
	None,
	Primary,	// 주무기
	Secondary,  // 보조무기
	Melee		// 근접무기
};

UENUM(BlueprintType)
enum class ECombatState : uint8
{
	Idle,
	Fire,
	Aim,
	Reload,
	Cooldown,	// 보조무기용
	Attack,		// 근접무기용
	Recovery	// 근접 타격 이후 다음 공격 제한 구간
};

UENUM(BlueprintType)
enum class EShooterActionLock : uint8
{
	None,
	Equip,
	Reload,
	Slide
};

enum class EFirstPersonWeaponSwitchVisualPhase : uint8
{
	None,
	Lowering,
	WaitingForWeapon,
	Raising
};

UENUM(BlueprintType)
enum class ESlideEndReason : uint8
{
	Finished,       // 정상 종료
	JumpCancel,     // 점프 입력으로 끊김
	WallCancel,     // 벽 충돌로 끊김
	FallCancel,     // 지면 이탈로 끊김
	ForcedCancel    // 사망, 강제 상태 변경 등
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnCharacterDeath);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnMovementStateChanged, EMovementState, NewState);

UENUM()
enum class EShooterMontageAction : uint8
{
	Fire,
	Reload,
	Slide,
	// 기존 RPC/선택 캐시의 액션 번호는 유지한다. 3번 Equip 몽타주 경로는 제거되었다.
	MeleeAttack = 4
};

USTRUCT(BlueprintType)
struct OUTLIER_API FShooterMontageConfiguration
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonFire;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonFire;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonReload;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonReload;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonSlide;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonSlide;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonMeleeAttack;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonMeleeAttack;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonSwitch;

	UAnimMontage* GetActionMontage(EShooterMontageAction Action, bool bFirstPerson) const;
};

/**
 * 
 */
UCLASS(abstract)
class OUTLIER_API AShooterCharacter : public AFirstPersonCharacter, public IAbilitySystemInterface, public IOutlierDamageReceiver, public IAISightTargetInterface, public IJumperAffectableInterface
{
	GENERATED_BODY()

	friend class UShooterHealthComponent;
	friend class UShooterInventoryComponent;
	friend class UShooterCombatComponent;
	friend class UShooterMovementComponent;
	friend class UShooterCharacterMovementComponent;
	friend struct ShooterSlideSimulationTests::FFixture;
	friend class FShooterGroundedMovementTest;
	friend class FShooterActionIntentTest;
	friend class FShooterEquipLifecycleTest;
	friend class FShooterEquipFireTest;
	friend class FShooterEquipReloadTest;
	friend class FShooterAutoReloadRecoveryTest;
	friend class FShooterWeaponActionNotifyTest;
	friend class FShooterSprintInputModeTest;
	friend class FShooterCoyoteTimeTest;
	friend class FShooterSlidePredictionTest;
	friend class FShooterSlideFireTest;
	friend class FShooterSlideJumpTest;
	friend class FShooterSlideLifecycleTest;
	friend class FShooterPresentationConfigurationTest;
	friend class FOutlierShooterPresentationAssetsTest;
	friend class FShooterPresentationReplicationTest;
	friend class FOutlierSuitInteractionEquipTest;
	friend class FOutlierShooterPresentationAnimationTest;
	friend class FOutlierProceduralEquipReferenceOrderTest;
	friend class FOutlierSuitTransitionTest;
	friend class FOutlierSuitTeleportPlacementTest;
	friend class FOutlierSlideSuitRecoveryTest;
	friend class FOutlierTransitionRecoveryTest;
	friend class FOutlierMeleeAttackLifecycleTest;
	friend class FOutlierWallShotPoseAssetsTest;
	friend class FOutlierSightBoneTargetsTest;
	friend class FOutlierBoneSightDedicatedPoseTest;

public:
	// 조회 시 현재 TP 메시로 재검증한다. 반환 캐시의 인덱스는 다음 재검증 전까지만 유효하다.
	const FOutlierSightBoneCache& ResolveSightBoneRegistration() const;
	bool GetObservedAimPoints(const AActor* Observer, FOutlierSightObservation& Out) const;

protected:
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "AI|Sight")
	TArray<FName> SightBones;

	mutable FOutlierSightBoneCache SightBoneCache;
	FOutlierBoneSight BoneSight;
	bool bMeleeTracePoseRefreshRequested = false;

	UPROPERTY(Transient)
	TObjectPtr<UOutlierAudioSubsystem> MovementAudioSubsystem;

	UPROPERTY(Transient)
	TObjectPtr<UVisualEventSubsystem> MovementVisualSubsystem;

	void RefreshSlideAudio();

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastPlayLandingEffects(uint8 Surface, FVector_NetQuantize Location, FVector_NetQuantizeNormal Normal, FGameplayTag Context);

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierAbilitySystemComponent> OutlierAbilitySystemComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierVitalAttributeSet> VitalAttributeSet;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierShieldAttributeSet> ShieldAttributeSet;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UOutlierWeaponAttributeSet> WeaponAttributeSet;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Shield")
	TObjectPtr<UPartnerShieldRecipientComponent> PartnerShieldRecipient;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UShooterHealthComponent> HealthComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UShooterInventoryComponent> InventoryComponent;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Weapon")
	TSubclassOf<AWeaponBase> DefaultMeleeWeaponClass;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UShooterCombatComponent> CombatComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UShooterMovementComponent> MovementComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UOutlierUpgradeComponent> UpgradeComponent;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Health")
	float MaxHP = 100.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Movement")
	float WalkSpeed = 300.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Movement")
	float SprintSpeed = 600.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat")
	float LeanInterpSpeed = 8.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.1"))
	float LeanPresentationInterpSpeed = 12.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat")
	float MaxLeanAngle = 11.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.0"))
	float FirstPersonLeanWeaponYawDegrees = 5.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.0"))
	float FirstPersonLeanWeaponInterpSpeed = 8.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.0"))
	float LeanCameraSideOffset = 10.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.0"))
	float LeanCameraDownOffset = 4.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.0"))
	float LeanCameraBackwardOffset = 1.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.0"))
	float LeanCollisionRadius = 12.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat|Lean", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float LeanExposureCollisionMinAlpha = 0.1f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera")
	float AimCameraFOV = 80.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera")
	float SprintCameraFOV = 95.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "0.0"))
	float CameraFOVInterpSpeed = 12.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "0.0"))
	float AimCameraFOVInterpInSpeed = 8.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera", meta = (ClampMin = "0.0"))
	float AimCameraFOVInterpOutSpeed = 14.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera|Sensitivity", meta = (ClampMin = "0.0"))
	float AimLookSensitivityScale = 0.65f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera|Sensitivity", meta = (ClampMin = "0.0"))
	float ReloadLookSensitivityScale = 0.85f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera|Sensitivity", meta = (ClampMin = "0.0"))
	float SprintLookSensitivityScale = 1.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Slide", meta = (ClampMin = "0.01"))
	float SlideDuration = 1.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Slide")
	float MinSlideSpeed = 200.f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Slide", meta = (ToolTip = "Allow melee attacks during sliding. Does not enable melee weapon sway during sliding."))
	bool bAllowMeleeAttackWhileSliding = false;

	UPROPERTY(EditDefaultsOnly, Category = "Slide")
	float SlideWallStopDotThreshold = 0.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Slide", meta = (ClampMin = "0.0"))
	float SlideSpeedMultiplier = 1.2f;

	UPROPERTY(EditDefaultsOnly, Category = "Slide", meta = (ToolTip = "X: normalized slide time (0 to 1). Y: remaining slide start speed ratio (0 to 1). Cubic interpolation is preserved; speed cannot increase during the slide."))
	TObjectPtr<UCurveFloat> SlideSpeedCurve;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "VFX|Jump")
	TObjectPtr<UNiagaraSystem> DoubleJumpVFX;

	/** 자동 파괴되는 월드 이펙트를 소유하지 않고 시퀀서 숨김 대상으로만 추적한다. */
	TArray<TWeakObjectPtr<UNiagaraComponent>> DoubleJumpVFXComponents;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	USkeletalMeshComponent* ShadowMesh;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	TObjectPtr<USphereComponent> LeanExposureCollision;

	/// Animation Assets
	// Fire
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonFireMontage;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonFireMontage;

	// Slide
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonSlideMontage;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonSlideMontage;

	// Reload
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonReloadMontage;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonReloadMontage;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Weapon Switch")
	TObjectPtr<UAnimMontage> ThirdPersonSwitchMontage;

	// Melee Attack
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> FirstPersonMeleeAttackMontage;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Animation")
	TObjectPtr<UAnimMontage> ThirdPersonMeleeAttackMontage;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Sections")
	FName RifleMontageSectionName = TEXT("Rifle");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Sections")
	FName PistolMontageSectionName = TEXT("Pistol");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Sections|Fire")
	FName ThirdPersonRifleADSFireSectionName = TEXT("Rifle_ADS");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Sections|Fire")
	FName ThirdPersonPistolADSFireSectionName = TEXT("Pistol_ADS");

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Sections")
	FName DefaultMontageSectionName = TEXT("Default");

	// Replicated Gameplay State
	UPROPERTY(ReplicatedUsing = OnRep_MovementState, VisibleAnywhere, BlueprintReadOnly, Category = "State")
	EMovementState MovementState = EMovementState::Idle;

	UPROPERTY(Replicated, VisibleAnywhere, BlueprintReadOnly, Category = "State")
	EWeaponMode WeaponMode = EWeaponMode::None;

	UPROPERTY(Replicated, VisibleAnywhere, BlueprintReadOnly, Category = "State")
	ECombatState CombatState = ECombatState::Idle;

	UPROPERTY(ReplicatedUsing = OnRep_ActionLock, VisibleAnywhere, BlueprintReadOnly, Category = "State")
	EShooterActionLock ActionLock = EShooterActionLock::None;

	UFUNCTION()
	void OnRep_ActionLock(EShooterActionLock PreviousLock);

	// 기존 BP 조회용 이름은 유지하되, 외형 복제/적용의 입력으로 사용하지 않는다.
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Suit|Mesh")
	TObjectPtr<USkeletalMesh> AppliedSuitFirstPersonMesh;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Suit|Mesh")
	TObjectPtr<USkeletalMesh> AppliedSuitThirdPersonMesh;

	UPROPERTY(ReplicatedUsing = OnRep_PresentationState)
	FShooterPresentationState PresentationState;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Suit|Presentation")
	FShooterPresentationConfiguration PreSuitPresentation;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Suit|Presentation")
	FShooterPresentationConfiguration SuitPresentation;

	UPROPERTY(Transient)
	FShooterPresentationConfiguration InitialPresentation;
	bool bInitialPresentationCaptured = false;
	// 복제 요청과 실제 적용 결과를 분리한다. 검증 실패/Asset 미도착 시 이전 수치를 유지한다.
	EShooterPresentation AppliedPresentation = EShooterPresentation::Uninitialized;
	struct FMontageSelectionCache
	{
		TWeakObjectPtr<UAnimMontage> StateMontage;
		TWeakObjectPtr<UAnimMontage> LegacyMontage;
		TWeakObjectPtr<UAnimMontage> SelectedMontage;
		TWeakObjectPtr<USkeletalMesh> SkeletalMesh;
		bool bInitialized = false;
	};
	// 액션 5개 x 1P/3P, 마지막 항목은 3P Switch. 설정/Mesh 변경 때만 호환성을 다시 검사한다.
	mutable FMontageSelectionCache MontageSelectionCaches[11];

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GAS|Suit")
	TObjectPtr<UDataTable> ShooterSuitAbilityDataTable;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GAS|Suit|Bullet Reflection")
	TSubclassOf<UShooterReflectionBarrier> ReflectionBarrierWidgetClass;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "GAS|Suit|Quantum Leap")
	TSubclassOf<UShooterTeleportLayer> TeleportLayerWidgetClass;

	// Local Runtime State
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Combat")
	uint8 bIsSuitMenuOpen : 1 = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "State")
	uint8 bIsEquipping : 1 = false;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Weapon Switch", meta = (ClampMin = "0.05"))
	float FirstPersonSwitchLowerDuration = 0.22f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Weapon Switch", meta = (ClampMin = "0.05"))
	float FirstPersonSwitchRaiseDuration = 0.22f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Weapon Switch", meta = (ClampMin = "0.0"))
	float FirstPersonSwitchLowerDistance = 75.0f;

	EFirstPersonWeaponSwitchVisualPhase FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::None;
	TWeakObjectPtr<AWeaponBase> WeaponAtSwitchStart;
	TWeakObjectPtr<AWeaponBase> WeaponExpectedOnRaise;
	float FirstPersonSwitchLowerAlpha = 0.0f;
	float FirstPersonSwitchRaiseStartAlpha = 1.0f;
	float FirstPersonSwitchVisualElapsed = 0.0f;
	bool bFirstPersonSwitchConfirmSent = false;
	bool bProceduralEquipRaiseOnly = false;
	bool bProceduralEquipExpectedWeaponUnmapped = false;
	int32 NextProceduralSwitchId = 0;
	int32 ActiveProceduralSwitchId = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Combat")
	FGameplayTag SelectedAbilityTag;

	// Lean Runtime Data
	UPROPERTY(ReplicatedUsing = OnRep_CurrentLeanAlpha, VisibleAnywhere, BlueprintReadOnly, Category = "Combat")
	float CurrentLeanAlpha = 0.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Combat")
	float TargetLeanAlpha = 0.0f;

	float PresentedLeanAlpha = 0.0f;

	FVector  BaseFirstPersonMeshLocation = FVector::ZeroVector;
	FVector  BaseFirstPersonCameraRootLocation = FVector::ZeroVector;
	FVector  BaseFirstPersonViewLocation = FVector::ZeroVector;
	FVector  BaseFirstPersonViewModelRootLocation = FVector::ZeroVector;
	FRotator BaseFirstPersonCameraRootRotation = FRotator::ZeroRotator;
	FRotator BaseFirstPersonViewModelRootRotation = FRotator::ZeroRotator;
	FRotator BaseFirstPersonMeshRotation = FRotator::ZeroRotator;
	float BaseCameraFOV = 90.0f;
	// Timers
	FTimerHandle LeanUpdateTimerHandle;

	FTimerHandle ActionLockTimerHandle;
	UPROPERTY(Replicated)
	uint32 EquipActionGeneration = 0;

	struct FEquipFireRequest
	{
		uint32 Request = 0;
		uint32 Generation = 0;
		double Deadline = 0.0;
		bool bCompleted = false;
	};

	FEquipFireRequest LocalEquipFire;
	FEquipFireRequest ServerEquipFire;
	TWeakObjectPtr<AWeaponBase> ServerEquipFireWeapon;
	uint32 EquipInputSequence = 0;
	uint32 LastEquipFirePress = 0;
	uint32 LastEquipFireRelease = 0;
	uint32 InvalidatedEquipFireRequests = 0;
	bool bAttackButtonHeld = false;

	struct FEquipAimRequest
	{
		uint32 Request = 0;
		uint32 Generation = 0;
		double Deadline = 0.0;
		TWeakObjectPtr<AWeaponBase> Weapon;
		bool bCompleted = false;
	};

	FEquipAimRequest LocalEquipAim;
	FEquipAimRequest ServerEquipAim;
	uint32 PendingEquipAimRequest = 0;
	double PendingEquipAimDeadline = 0.0;
	uint32 LastEquipAimPress = 0;
	uint32 InvalidatedEquipAimRequests = 0;
	bool bAimButtonHeld = false;
	bool bFreshAimKeyPress = false;

	uint32 IssueEquipInputSequence();
	float GetEquipInputRequestLifetime() const;
	bool TryResolveLocalEquipFire();
	void CancelServerEquipFire();
	void ResetEquipFireInput();
	uint32 BeginEquipInputRequest();
	bool TryBufferEquipAimPress();
	void ReleaseEquipAimInput();
	void ResetLocalEquipAimInput();
	void TryResolveLocalEquipAim();
	bool AcceptBufferedEquipAimInput();
	void CancelServerEquipAim();
	virtual uint32 BeginWeaponPickupInput(AWeaponBase* Pickup) override;
	virtual void ServerInteract_Implementation(AActor* TargetActor, int32 HoldAttemptId,
		FVector_NetQuantizeNormal NodeAimDirection, uint32 WeaponPickupRequest) override;
	virtual void HandleAttackInputReleased() override;
	void HandleAttackInputCanceled();
	bool bFreshAttackKeyPress = false;
	bool bPreparingWeaponEquip = false;
	bool bAwaitingServerEquipCompletion = false;
	struct FWeaponActionNotifyContext
	{
		TWeakObjectPtr<USkeletalMeshComponent> Mesh;
		TWeakObjectPtr<AWeaponBase> Weapon;
		int32 InstanceId = INDEX_NONE;
		uint32 EquipGeneration = 0;
	};
	TArray<FWeaponActionNotifyContext> WeaponActionNotifyContexts;
	void RecordWeaponActionMontage(USkeletalMeshComponent* Mesh, UAnimMontage* Montage);
	void ResetWeaponEquipForLifecycle();
	int32 FailedProceduralSwitchId = 0;
	TWeakObjectPtr<UEnhancedInputLocalPlayerSubsystem> ActionInputSubsystem;
	TWeakObjectPtr<ULocalPlayerSettingsSubsystem> SprintSettingsSubsystem;
	TArray<FKey> SprintInputKeys;
	TArray<FKey> AimInputKeys;
	TArray<FKey> AttackInputKeys;
	void BindActionInputReset();
	void UnbindSprintSettings();
	void HandleSprintSettingsContextChanged(EOutlierPlayerRole SettingsRole);
	UFUNCTION()
	void HandleSprintInputModeChanged(EOutlierPlayerRole SettingsRole, EOutlierSprintInputMode Mode);
	UFUNCTION()
	void HandleSprintSettingsLoaded(const UEnhancedInputUserSettings* Settings);
	UFUNCTION()
	void HandleControlMappingsRebuilt();
	void FinishEquipAction(uint32 Generation);
	void RefreshActionIntentsAfterEquip();


	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Shield")
	float MaxShield = 100.0f;

	// 서버의 리로드용 새 Pawn만 예약한다. 업그레이드 투영 후 첫 Possess에서 소비한다.
	bool bPendingReloadShieldFill = false;
	FDelegateHandle HealthChangedHandle;
	FDelegateHandle ShieldChangedHandle;
	FDelegateHandle DeadTagChangedHandle;
	FDelegateHandle PartnerShieldTagChangedHandle;
	FDelegateHandle BulletReflectionTagChangedHandle;
	FDelegateHandle QuantumLeapTagChangedHandle;
	FDelegateHandle WeaponOverchargeTagChangedHandle;
	FDelegateHandle QuantumLeapChargesChangedHandle;
	FDelegateHandle ConnectionDistanceChangedHandle;
	FDelegateHandle BulletReflectionCooldownTagChangedHandle;
	FDelegateHandle WeaponOverchargeCooldownTagChangedHandle;
	FDelegateHandle StealthCooldownTagChangedHandle;
	FDelegateHandle StealthCooldownEffectAddedHandle;
	FDelegateHandle SkillCooldownTimeChangedHandle;
	void HandleSkillCooldownTimeChanged(const FGameplayTag& CooldownTag);
	FTimerHandle StealthCooldownUIRefreshTimer;
	FDelegateHandle StealthSpeedTagChangedHandle;
	FDelegateHandle PartnerRebootTagChangedHandle;
	FUILayerHandle ReflectionBarrierLayerHandle;
	FUILayerHandle TeleportLayerHandle;

	UPROPERTY(Transient)
	TObjectPtr<UShooterReflectionBarrier> ReflectionBarrierWidgetInstance;

	UPROPERTY(Transient)
	TObjectPtr<UShooterTeleportLayer> TeleportLayerWidgetInstance;

	FVector PendingReflectionVisualOrigin = FVector::ZeroVector;
	bool bHasPendingReflectionVisual = false;

	UPROPERTY()
	TObjectPtr<APartnerCharacter> CachedPartnerCharacter;

	bool bSuitDisabledByPartnerBoundary = false;
	bool bShooterSuitDataInitialized = false;
	FOutlierShooterSuitConfig ShooterSuitConfig;

	// 화면 투영 정보만 소유 클라이언트에서 받는다. 적 선정과 충돌/피해는 서버에서 다시 계산한다.
	TWeakObjectPtr<ULocalPlayer> AutoAimLocalPlayer;
	TWeakObjectPtr<ULocalPlayerUISubSystem> AutoAimUISubsystem;
	TWeakObjectPtr<UShooterMainWidget> AutoAimHUD;
	float AutoAimHorizontalFOV = 0.0f;
	float AutoAimAspectRatio = 0.0f;
	double AutoAimViewReceivedAt = -1.0;
	double AutoAimViewSentAt = -1.0;
	bool bAutoAimWasActive = false;
	void UpdateAutoAimView();

	UFUNCTION(Server, Unreliable)
	void ServerUpdateAutoAimView(float HorizontalFOV, float AspectRatio);

	// 은신 비주얼( 1인칭 / 3인칭 메시 머티리얼 교체와 페이드 )은 State.Stealthed 태그를 보고
	// UMaterialPostProcessSubsystem 이 전담한다. 머티리얼과 페이드 설정은 AOutlierPostProcessVolume 에 있다.

	// Slide
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera|Slide")
	float SlideCameraEffectInterpInSpeed = 18.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera|Slide")
	float SlideCameraEffectInterpOutSpeed = 8.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Camera|Slide")
	TObjectPtr<UCurveFloat> SlideCameraRollCurve = nullptr;

	float TargetSlideCameraEffectAlpha = 0.0f;
	float CurrentSlideCameraEffectAlpha = 0.0f;

	float SlideCameraEffectElapsedTime = 0.0f;
	float SlideCameraEffectDuration = 0.0f;

	float TargetSlideCameraRollDegrees = 0.0f;

	float ActiveSlideCameraRollDegrees = 0.0f;

protected:
	// Engine Lifecycle
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void PossessedBy(AController* NewController) override;
	virtual void OnRep_Controller() override;
	virtual void OnRep_PlayerState() override;
	void RefreshAbilitySystemActorInfo();
	void InitializeGasVitality();
	void InitializeGasSuitAbilities();
	void BindGasVitalityObservers();
	void UnbindGasVitalityObservers();
	void HandleHealthChanged(const FOnAttributeChangeData& ChangeData);
	void RefreshLowHPAudio();
	virtual void UnPossessed() override;
	void HandleShieldChanged(const FOnAttributeChangeData& ChangeData);
	void HandleDeadTagChanged(const FGameplayTag Tag, int32 NewCount);
	void HandlePartnerShieldTagChanged(const FGameplayTag Tag, int32 NewCount);
	void RefreshPartnerShieldPostProcess();
	UFUNCTION(Client, Reliable)
	void ClientSetPartnerShieldPostProcess(bool bEnabled);
	void HandleBulletReflectionTagChanged(const FGameplayTag Tag, int32 NewCount);
	void HandleQuantumLeapTagChanged(const FGameplayTag Tag, int32 NewCount);
	void PushReflectionBarrierWidget();
	void PopReflectionBarrierWidget();
	void PushTeleportLayer();
	void PopTeleportLayer();
	void NotifyLocalBulletReflected(const FVector& IncomingOrigin);
	void HandleWeaponOverchargeTagChanged(const FGameplayTag Tag, int32 NewCount);
	void RefreshWeaponOverchargeEmissive(bool bActive);
	void HandleBulletReflectionCooldownTagChanged(const FGameplayTag Tag, int32 NewCount);
	void HandleWeaponOverchargeCooldownTagChanged(const FGameplayTag Tag, int32 NewCount);
	void HandleStealthCooldownTagChanged(const FGameplayTag Tag, int32 NewCount);
	void HandleStealthCooldownEffectAdded(UAbilitySystemComponent* AbilitySystem,
		const FGameplayEffectSpec& EffectSpec, FActiveGameplayEffectHandle EffectHandle);
	void QueueStealthCooldownUIRefresh();
	void HandleStealthSpeedTagChanged(const FGameplayTag Tag, int32 NewCount);
	void RefreshShooterSuitCooldownUI();
	// 휠 아이콘 해금( = Grant )을 4개 전부 다시 계산한다. 선택 중인 능력이 잠기면 기본 제공 능력으로 되돌린다.
	void RefreshShooterSuitGrantUI();
	void HandleQuantumLeapChargesChanged(bool bRecovered);
	void HandleConnectionDistanceChanged(float Distance);
	void RefreshQuantumLeapChargeUI(bool bPlayRecoveryFeedback = false);
	bool IsShooterSuitAbilityGranted(const FGameplayTag& AbilityTag) const;
	void BindPartnerSuitStateObserver();
	void UnbindPartnerSuitStateObserver();
	void HandlePartnerRebootTagChanged(const FGameplayTag Tag, int32 NewCount);
	void RefreshShooterSuitAvailabilityUI();

	UFUNCTION(BlueprintImplementableEvent, Category = "Suit|Weapon Overcharge")
	void BP_OnWeaponOverchargeStateChanged(bool bActive);

	UFUNCTION(Client, Unreliable)
	void ClientPlayReflectionRipple(FVector_NetQuantize IncomingOrigin);

	/** 입력 액션 바인딩을 초기화한다. */
	virtual void SetupPlayerInputComponent(class UInputComponent* PlayerInputComponent) override;

	virtual void OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;

	virtual void OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust) override;

	virtual void Landed(const FHitResult& Hit) override;

	virtual void OnMovementModeChanged(EMovementMode  PrevMovementMode, uint8 PreviousCustomMode) override;
	virtual void CheckJumpInput(float DeltaTime) override;
	virtual bool CanJumpInternal_Implementation() const override;

	virtual void OnMoveInputUpdated(const FVector2D& MoveValue);

	virtual void LookInput(const FInputActionValue& Value) override;
public:
	void PlayWeaponEquipAudio();
	virtual void CollectDetachedCinematicVisuals(TArray<USceneComponent*>& OutComponents) const override;
	// Construction
	/** Constructor */
	AShooterCharacter(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	/** 발판을 걸어서 벗어난 뒤 첫 점프를 허용하는 시간. 0이면 비활성화한다. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Movement|Jump", meta = (ClampMin = "0.0", Units = "s"))
	float CoyoteTime = 0.1f;

	virtual UAbilitySystemComponent* GetAbilitySystemComponent() const override;
	virtual void BeginJumperEffect(FName EffectId, const FJumperMovementEffect& Effect, AActor* SourceActor) override;
	virtual void EndJumperEffect(FName EffectId, AActor* SourceActor) override;

	UOutlierAbilitySystemComponent* GetOutlierAbilitySystemComponent() const
	{
		return OutlierAbilitySystemComponent;
	}
	const UOutlierVitalAttributeSet* GetVitalAttributeSet() const { return VitalAttributeSet; }
	const UOutlierShieldAttributeSet* GetShieldAttributeSet() const { return ShieldAttributeSet; }
	float GetWeaponRecoilMultiplier() const;

	// Events
	UPROPERTY(BlueprintAssignable, Category = "Event")
	FOnCharacterDeath OnCharacterDeath;

	UPROPERTY(BlueprintAssignable, Category = "Event")
	FOnMovementStateChanged OnMovementStateChanged;

	FOnShooterDynamicCrosshairChanged OnShooterDynamicCrosshairChanged;
	FOnShooterAim OnShooterAimingBlur;
	// Weapon Socket Queries
	FName GetFirstPersonWeaponSocketByType(EWeaponType WeaponType) const;
	FName GetThirdPersonWeaponSocketByType(EWeaponType WeaponType) const;
	USkeletalMeshComponent* GetShadowMesh() const { return ShadowMesh; }

	// Replication / Engine Hooks
	UFUNCTION()
	void OnRep_MovementState();

	UFUNCTION()
	void OnRep_CurrentLeanAlpha();

	UFUNCTION()
	void OnRep_PresentationState();

	UFUNCTION()
	void HandlePresentationWeaponChanged(EWeaponType NewWeaponType);

	UFUNCTION()
	void HandleUpgradeStateChanged();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual FVector GetPawnViewLocation() const override;

	const FWeaponWallAvoidanceState& GetWeaponWallAvoidanceState() const { return WeaponWallAvoidanceState; }
	uint32 GetWallShotEquipmentRevision() const { return WallShotEquipmentRevision; }
	double GetLastWallCorrectionTime() const { return LastWallCorrectionTime; }
	uint32 GetLastWallCorrectionSequence() const { return LastWallCorrectionSequence; }
	// 발사용 시점은 서버가 해결한 Lean을 사용한다. 표시용 Roll/장식 오프셋은 포함하지 않는다.
	FTransform GetWallShotViewTransform() const;
	bool TryGetWallShotTransform(FTransform& OutTransform) const;
	virtual UAISense_Sight::EVisibilityResult CanBeSeenFrom(
		const FCanBeSeenFromContext& Context,
		FVector& OutSeenLocation,
		int32& OutNumberOfLoSChecksPerformed,
		int32& OutNumberOfAsyncLosCheckRequested,
		float& OutSightStrength,
		int32* UserData = nullptr,
		const FOnPendingVisibilityQueryProcessedDelegate* Delegate = nullptr) override;
	// Unreal 공통 피해 진입점을 기존 Shooter 실드 및 HP 처리로 연결한다.
	virtual float ReceiveOutlierDamage(const FOutlierDamageRequest& Request) override;
	virtual void EquipWeapon(AWeaponBase* Weapon) override;
	bool ApplySuitMeshes(USkeletalMesh* FirstPersonMeshAsset, USkeletalMesh* ThirdPersonMeshAsset);
	bool BeginSuitTransition(ASuitInteraction* Interaction, USkeletalMesh* LegacyFirstPersonMesh,
		USkeletalMesh* LegacyThirdPersonMesh);
	void CancelSuitTransition();
	// 서버에서만 호출한다. Slice 5 RPC는 자신의 소유 Controller를 Sender로 전달해야 한다.
	void AcknowledgeSuitTransition(APlayerController* Sender, const FGuid& TransitionId, ESuitTransitionPhase Phase);
	FGuid GetSuitTransitionId() const { return ActiveSuitTransitionId; }
	ESuitTransitionPhase GetSuitTransitionPhase() const { return SuitTransitionPhase; }
	FVector GetSuitTransitionPartnerDestination() const { return SuitTransitionPartnerDestination; }
	FOnSuitTransitionPhaseChanged OnSuitTransitionPhaseChanged;

	// 미연결/응답 유실도 유한하게 정리한다. 단계별 최소 시간보다 커야 한다.
	UPROPERTY(EditDefaultsOnly, Category = "Suit|Transition", meta = (ClampMin = "0.1"))
	float SuitTransitionResponseTimeout = 10.0f;
	// 서버만 선택 상태를 확정한다. 레거시 Mesh는 명시된 BP 구성을 덮어쓰지 않는다.
	bool SetSuitPresentation(bool bUseSuitPresentation, USkeletalMesh* LegacyFirstPersonMesh = nullptr,
		USkeletalMesh* LegacyThirdPersonMesh = nullptr);
	void RefreshPresentationFromPlayerState();
	EShooterPresentation GetPresentation() const { return PresentationState.Presentation; }
	EShooterPresentation GetAppliedPresentation() const { return AppliedPresentation; }
	FOnShooterPresentationChanged OnPresentationChanged;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Presentation")
	FShooterMontageConfiguration PreSuitMontages;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Animation|Presentation")
	FShooterMontageConfiguration SuitMontages;

	UAnimMontage* GetActionMontage(EShooterMontageAction Action, bool bFirstPerson) const;
	UAnimMontage* GetThirdPersonSwitchMontage() const;
	// 로컬 외형만 적용한다. 획득 판정과 상태 복제는 서버 호출 경로에서 처리한다.
	bool ApplyPresentationConfiguration(bool bUseSuitPresentation);
	virtual FGameplayTagContainer GetOwnedGameplayTagsForQuery() const override;

	// Read-only Queries
	float GetAimYawForAnimation() const;
	float GetAimPitchForAnimation() const;

	bool CanEnterCombatState(EWeaponMode InWeaponMode, ECombatState NextState) const;
	bool CanAimInCurrentState() const;
	bool CanReloadInCurrentState() const;
	bool CanFireInCurrentState() const;
	virtual bool CanInteract() const override;
	bool CanLean() const;

	bool WantsToAim() const;
	bool IsAimInputHeld() const;
	bool IsAiming() const;
	bool IsWeaponSwitchInProgress() const;
	void ResetActionInput();
	void NotifySprintKeyPressed(FKey Key);
	void NotifyAimKeyEvent(FKey Key, bool bPressed);
	void NotifyAttackKeyEvent(FKey Key, bool bPressed);
	bool IsSliding() const;
	bool AllowsMeleeAttackWhileSliding() const { return bAllowMeleeAttackWhileSliding; }
	bool IsSprinting() const;
	bool IsSlidingCanceled() const;

	void SetPartnerCharacter(APartnerCharacter* NewPartner);
	void SetSuitDisabledByPartnerBoundary(bool bDisabled);
	APartnerCharacter* GetPartnerCharacter() const { return CachedPartnerCharacter; }
	bool IsSuitDisabledByPartnerBoundary() const { return bSuitDisabledByPartnerBoundary; }

	// PlayerState 의 슈트 획득 플래그. 아직 안 먹었으면 슈트 기능 자체가 없는 것으로 본다.
	bool HasAcquiredSuit() const;

	// 슈트 능력을 실제로 쓸 수 있는 상태.
	// 획득했고(HasAcquiredSuit) + 파트너 거리 이탈로 정지되지도(IsSuitDisabledByPartnerBoundary) 않아야 한다.
	// 두 조건은 의미가 다르다 — 전자는 영구 획득, 후자는 일시 정지.
	bool IsSuitUsable() const { return HasAcquiredSuit() && !IsSuitDisabledByPartnerBoundary() && !IsSuitTransitionBlocked(); }
	bool IsShooterSuitUseDisabled() const;
	bool IsBulletReflecting() const;
	bool IsWeaponOvercharged() const;
	bool BeginWeaponOvercharge();
	void FinishWeaponOvercharge(float ShieldRecoveryDelay);
	void NotifyOffensiveActionExecuted();
	UFUNCTION(BlueprintCallable, Category = "Suit|Stealth")
	void NotifyStealthDetected();
	bool CancelActiveQuantumLeap(bool bCommitFailureCooldown = false);
	bool EndActiveBulletReflection(bool bCommitCooldown);
	bool EndActiveWeaponOvercharge(bool bCommitCooldown);
	bool EndActiveStealth(bool bCommitCooldown);
	const FGameplayTag& GetSelectedAbilityTag() const { return SelectedAbilityTag; }
	void RefreshShooterSuitUI();

	// 현재 무기의 탄약을 UI 에 다시 투영한다. 슈트 미착용이면 0.
	// 슈트 플래그와 CurrentWeapon 은 서로 다른 액터에서 따로 복제되므로 도착 순서가 보장되지 않는다.
	// 양쪽 경로에서 모두 불러 "나중에 도착한 쪽"이 항상 올바른 값을 남기게 한다.
	void RefreshShooterAmmoUI();

	void ArmReloadShieldFillOnPossess();
	bool ApplyPartnerShield(float Amount, float Duration, float HealthRegenRate = 0.0f);
	float GetCurPartnerShield() const;
	float GetMaxPartnerShield() const;
	float GetCurShield() const;
	float GetMaxShield() const;
	float GetCurHealth() const;
	float GetMaxHealth() const;
	FGameplayTag GetShooterConditionTagForUI() const { return ResolveShooterConditionTag(); }

	UFUNCTION(BlueprintPure)
	float GetCurrentLeanAlpha() const { return CurrentLeanAlpha; }
	float GetPresentedLeanAlpha() const { return IsLocallyControlled() ? PresentedLeanAlpha : CurrentLeanAlpha; }

	UFUNCTION(BlueprintPure)
	float GetCurrentLeanRollDegrees() const { return GetPresentedLeanAlpha() * MaxLeanAngle; }

	UFUNCTION(BlueprintPure)
	FVector GetCurrentLeanViewOffsetWorld() const { return GetLeanViewOffsetWorld(GetPresentedLeanAlpha()); }

	UFUNCTION(BlueprintPure)
	float GetCurrentSlideCameraRollDegrees() const { return ActiveSlideCameraRollDegrees; }

	UFUNCTION(BlueprintPure)
	float GetMaxLeanAngle() const { return MaxLeanAngle; }

	UFUNCTION(BlueprintPure)
	float GetFirstPersonLeanWeaponYawDegrees() const { return FirstPersonLeanWeaponYawDegrees; }

	UFUNCTION(BlueprintPure)
	float GetFirstPersonLeanWeaponInterpSpeed() const { return FirstPersonLeanWeaponInterpSpeed; }

	UFUNCTION(BlueprintPure)
	EMovementState GetMovementState() const { return MovementState; }

	UFUNCTION(BlueprintPure)
	ECombatState GetCombatState() const { return CombatState; }

	UFUNCTION(BlueprintPure)
	EWeaponMode GetWeaponMode() const { return WeaponMode; }

	UFUNCTION(BlueprintPure)
	EShooterActionLock GetActionLock() const { return ActionLock; }
	float GetFirstPersonSwitchLowerAlpha() const { return FirstPersonSwitchLowerAlpha; }
	float GetFirstPersonSwitchLowerDistance() const { return FirstPersonSwitchLowerDistance; }
	float GetFirstPersonSwitchLowerDuration() const { return FirstPersonSwitchLowerDuration; }

	UFUNCTION(BlueprintPure)
	bool IsActionLocked() const { return ActionLock != EShooterActionLock::None; }

	UShooterInventoryComponent* GetInventoryComponent() { return InventoryComponent; }
	const UShooterInventoryComponent* GetInventoryComponent() const { return InventoryComponent; }

	UFUNCTION(BlueprintPure, Category = "Upgrade")
	UOutlierUpgradeComponent* GetUpgradeComponent() const;

	UFUNCTION(BlueprintPure)
	bool IsReloading() const;

	UFUNCTION(BlueprintPure)
	bool IsDead() const;

	UFUNCTION(BlueprintPure, Category = "Suit|Stealth")
	bool IsStealthed() const;
	float GetStealthMovementSpeedMultiplier() const;
	bool IsAutoAimEnabled() const;
	float GetAutoAimDiameterWidthRatio() const;
	bool GetAutoAimProjection(float& OutHorizontalFOV, float& OutAspectRatio) const;
	void InitializeAutoAimLocalView(ULocalPlayer* LocalPlayer);

	void HandleWeaponAttackStoppedInternal();
	void HandleAutoReloadRequested();
	void HandleFireShotAnimation();
	void HandleMeleeAttackAnimation();
	void SetMeleeTracePoseRefreshEnabled(bool bEnabled);
	// Blueprint / Notify Entry Points
	UFUNCTION(BlueprintCallable, Category = "Animation|Notify")
	void HandleReloadCommitNotify();

	UFUNCTION(BlueprintCallable, Category = "Animation|Notify")
	void HandleMeleeHitNotify();
	void HandleMeleeTraceBeginNotify();
	void HandleMeleeTraceTickNotify();
	void HandleMeleeTraceEndNotify();

	UFUNCTION(BlueprintCallable, Category = "Animation|Notify")
	void HandleMeleeRecoveryEndNotify();

	void DoJumpStart();

	void DoJumpEnd();
protected:
	bool TryReflectIncomingDamage(
		const FOutlierDamageRequest& Request);
	bool ApplyDamageInternal(
		float DamageAmount,
		AController* EventInstigator,
		AActor* DamageCauser,
		const FGameplayTag& DamageTag);

	// Input Handlers
	virtual void TryStartAttack() override;
	virtual void TryStopAttack() override;

	void TryReload();
	void TrySwitchWeapon1();
	void TrySwitchWeapon2();
	void TrySwitchWeapon3();
	void TryCycleWeapon(bool bNext);
	void SelectWeaponByIndex(int32 SlotIndex);

	void HandleAimPressed();
	void HandleAimReleased();

	void HandleSprintPressed();
	void HandleSprintReleased();

	void HandleCrouchPressed();
	void HandleCrouchReleased();

	void TryOpenSuitMenu();
	void TryHandleSuitMenuHover();
	void TryCloseSuitMenu();
	void UpdateSuitSelection(const FInputActionValue& Value);
	void TryUseSuit();
	void TrySlide();
	void TryLean(const FInputActionValue& Value);
	void StopLean();

	void RefreshFirstPersonShadowPolicy();
	void RefreshReplicatedPresentation();
	void RefreshPresentationWeaponAttachment();
	void CaptureInitialPresentation();
	virtual void PrepareForSuitTransition() override;
	virtual void OnSuitTransitionBlockChanged() override;
	virtual bool CanResumeMovementAfterSuitTransition() const override { return !IsDead(); }
	// 검증은 상태를 변경하지 않는다. 시작/진행/commit 경계에서 필요한 조건을 조합한다.
	bool CanBeginSuitTransition(ASuitInteraction* Interaction);
	bool ValidateSuitTransitionTiming() const;
	bool ValidateSuitTransitionParticipants(bool bForReservation) const;
	bool ValidateSuitTransitionControllers() const;
	bool ValidateSuitTransitionPair() const;
	bool ValidateSuitTransitionPartnerState(bool bForReservation) const;
	bool CanCommitSuitTransition() const;
	void StartSuitTransitionPartnerQuery();
	bool IsSuitTransitionRelocationCurrent(const FGuid& TransitionId) const;
	void CompleteSuitTransitionPartnerQuery(const FGuid& TransitionId, const FPlayerRelocationResult& Result);
	float GetSuitTransitionMinimumTime(ESuitTransitionPhase Phase) const;
	bool IsSuitTransitionPhaseReady() const;
	void EnterSuitTransitionPhase(ESuitTransitionPhase Phase);
	void AdvanceSuitTransition();
	void FinishSuitTransition();
	void HandleSuitTransitionParticipantInvalidated(AFirstPersonCharacter* Participant);
	void HandleSuitTransitionPairChanged(AOutlierPlayerState* ChangedPlayerState);
	// PP Volume settings captured when this feature transition begins.
	FOutlierScreenTransitionTiming SuitTransitionTiming;
	FGuid ActiveSuitTransitionId;
	ESuitTransitionPhase SuitTransitionPhase = ESuitTransitionPhase::Idle;
	TWeakObjectPtr<ASuitInteraction> SuitTransitionInteraction;
	TWeakObjectPtr<APartnerCharacter> SuitTransitionPartner;
	UPROPERTY(Transient)
	TObjectPtr<UPlayerRelocationQuery> SuitTransitionPartnerQuery;
	TWeakObjectPtr<UOutlierArenaSubsystem> SuitTransitionArena;
	uint32 SuitTransitionGameplayGeneration = 0;
	FVector SuitTransitionPartnerDestination = FVector::ZeroVector;
	TWeakObjectPtr<APlayerController> SuitTransitionShooterController;
	TWeakObjectPtr<APlayerController> SuitTransitionPartnerController;
	TWeakObjectPtr<AOutlierPlayerState> SuitTransitionShooterPlayerState;
	TWeakObjectPtr<AOutlierPlayerState> SuitTransitionPartnerPlayerState;
	UPROPERTY(Transient)
	FShooterPresentationConfiguration SuitTransitionConfiguration;
	bool bSuitTransitionCommitted = false;
	bool bSuitTransitionCommitInProgress = false;
	bool bSuitTransitionCancelRequested = false;
	bool bSuitTransitionShooterReady = false;
	bool bSuitTransitionPartnerReady = false;
	double SuitTransitionPhaseStartedAt = 0.0;
	FTimerHandle SuitTransitionMinimumTimer;
	FTimerHandle SuitTransitionTimeoutTimer;

	bool ResolvePresentationConfiguration(bool bUseSuitPresentation,
		FShooterPresentationConfiguration& OutConfiguration, FString& OutError,
		USkeletalMesh* LegacyFirstPersonMesh = nullptr, USkeletalMesh* LegacyThirdPersonMesh = nullptr) const;
	bool ApplyValidatedPresentationConfiguration(const FShooterPresentationConfiguration& Configuration,
		EShooterPresentation NewPresentation);
	UAnimMontage* ResolvePresentationMontage(UAnimMontage* StateMontage, UAnimMontage* LegacyMontage,
		bool bFirstPerson, int32 CacheIndex) const;
	void UpdateSlideCameraEffect(float DeltaSeconds);

	// Server RPC
	UFUNCTION(Server, Reliable)
	void ServerStartAttack(AWeaponBase* ExpectedWeapon = nullptr, uint32 EquipGeneration = 0);

	UFUNCTION(Server, Reliable)
	void ServerBeginSprintExitFire(AWeaponBase* Weapon, uint32 Request, uint32 Epoch);

	UFUNCTION(Server, Reliable)
	void ServerResolveSprintExitFire(uint32 Request, uint32 Epoch, bool bFire);

	UFUNCTION(Server, Reliable)
	void ServerStopAttack(AWeaponBase* ExpectedWeapon = nullptr, uint32 EquipGeneration = 0);

	UFUNCTION(Server, Reliable)
	void ServerReload();
	UFUNCTION(Server, Reliable)
	void ServerReloadRequest(AWeaponBase* Weapon, uint32 RequestId, uint32 EquipGeneration);
	UFUNCTION(Server, Reliable)
	void ServerReloadFireInput(AWeaponBase* Weapon, uint32 RequestId, uint32 EquipGeneration,
		uint32 InputSequence, EReloadFireInput Input);
	UFUNCTION(Client, Reliable)
	void ClientReloadResult(AWeaponBase* Weapon, uint32 RequestId, uint32 EquipGeneration, bool bAccepted, bool bFinished = false);
	UFUNCTION(NetMulticast, Reliable)
	void MulticastPrepareWeaponEquip(uint32 Generation);
	UFUNCTION(Client, Reliable)
	void ClientFinishWeaponEquip(uint32 Generation);
	UFUNCTION(NetMulticast, Reliable)
	void MulticastCancelWeaponEquip(uint32 Generation);

	UFUNCTION(Server, Reliable)
	void ServerSelectWeaponByIndex(int32 SlotIndex, uint32 FireRequest = 0);

	UFUNCTION(Client, Reliable)
	void ClientAcceptEquipFire(uint32 Generation, uint32 Request, float Lifetime);

	UFUNCTION(Client, Reliable)
	void ClientAcceptEquipAim(uint32 Generation, uint32 Request, float Lifetime, AWeaponBase* TargetWeapon);
	UFUNCTION(Client, Reliable)
	void ClientRejectEquipAim(uint32 Request);

	UFUNCTION(Server, Reliable)
	void ServerResolveEquipFire(AWeaponBase* Weapon, uint32 Generation, uint32 Request, uint32 Press, bool bHeld);

	UFUNCTION(Server, Reliable)
	void ServerConfirmProceduralWeaponLowered(int32 SwitchId);

	UFUNCTION(Client, Reliable)
	void ClientBeginProceduralWeaponSwitch(int32 SwitchId, AWeaponBase* PreviousWeapon, uint32 Generation);

	UFUNCTION(Client, Reliable)
	void ClientCancelProceduralWeaponSwitch(int32 SwitchId);

	UFUNCTION(Client, Reliable)
	void ClientBeginProceduralEquipRaise(AWeaponBase* ExpectedWeapon, AWeaponBase* PreviousWeapon);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastPlayThirdPersonSwitchPhase(EWeaponType WeaponType, FName Phase);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastPlayThirdPersonSwitchRaise(EWeaponType WeaponType, FName SectionName);

	UFUNCTION(Server, Reliable)
	void ServerSetAimState(bool bNewAiming, bool bSprintIntent, uint32 InputRequest, uint32 InputEpoch, int32 AimSwitchId, bool bHoldSprint = false, bool bFireHeld = false, uint32 EquipGeneration = 0);

	UFUNCTION(Server, Reliable)
	void ServerSetSprintState(bool bNewSprinting, uint32 InputRequest, uint32 InputEpoch);

	UFUNCTION(Server, Reliable)
	void ServerRequestCrouchOrSlide();

	UFUNCTION(Server, Reliable)
	void ServerRequestUncrouch();

	UFUNCTION(Server, Reliable)
	void ServerJumpStart();

	UFUNCTION(Server, Reliable)
	void ServerJumpEnd();

	UFUNCTION(NetMulticast, Unreliable)
	void MulticastNotifyThirdPersonDoubleJump(FVector_NetQuantize WorldLocation);

	UFUNCTION(Server, Reliable)
	void ServerSetLeanTarget(float NewLeanAlpha);

	UFUNCTION(Server, Reliable)
	void ServerUseSuitAbility(FGameplayTag AbilityTag);

	UFUNCTION(Client, Reliable)
	void ClientPlayFirstPersonActionMontage(EShooterMontageAction Action, EWeaponType WeaponType, AWeaponBase* ExpectedWeapon = nullptr, uint32 EquipGeneration = 0);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastPlayThirdPersonActionMontage(EShooterMontageAction Action, EWeaponType WeaponType, bool bAimingAtShot = false);

	UFUNCTION(NetMulticast, Reliable)
	void MulticastStopSlideMontage();


public:
	void RefreshMovementState();
	void RefreshCombatState();
	void RefreshWeaponMode();
	void ResolveStateConflicts();
	void SetMovementStateImmediate(EMovementState NewState);

	// Internal Helpers
	void StopSprintInternal();
	void StopAimInternal();
	void BeginReloadInternal();
	void CancelReloadInternal();
	void FinishReloadInternal();
	bool CanStartAction(EShooterActionLock NextLock) const;
	bool CanBeginWeaponEquip() const;
	void BeginWeaponEquip(uint32 FireRequest = 0, AWeaponBase* TargetWeapon = nullptr);
	uint32 GetEquipActionGeneration() const { return EquipActionGeneration; }
	bool IsPreparingWeaponEquip() const { return bPreparingWeaponEquip; }
	bool IsWeaponEquipInputBlocked() const;
	bool IsCurrentWeaponActionNotify(USkeletalMeshComponent* Mesh, const FAnimNotifyEventReference& EventReference) const;
	void BeginActionLock(EShooterActionLock NewLock);
	void EndActionLock(EShooterActionLock LockToEnd);
	int32 BeginProceduralWeaponSwitch();
	void BeginProceduralEquipRaise(AWeaponBase* ExpectedWeapon);
	void StartLocalProceduralWeaponSwitch(int32 SwitchId);
	void StartLocalProceduralEquipRaise(AWeaponBase* ExpectedWeapon, AWeaponBase* PreviousWeapon);
	void CancelLocalProceduralWeaponSwitch();
	void UpdateLocalProceduralWeaponSwitch(float DeltaSeconds);
	void PlayProceduralSwitchThirdPersonEquip(EWeaponType PreviousWeaponType);
	FName GetThirdPersonSwitchSectionName(EWeaponType WeaponType, FName Phase) const;
	FName GetThirdPersonSwitchPairRaiseSectionName(EWeaponType PreviousWeaponType, EWeaponType NewWeaponType) const;
	void PlayThirdPersonSwitchPhase(EWeaponType WeaponType, FName Phase, FName SectionOverride = NAME_None);

	void StartLeanUpdate();
	void StopLeanUpdateIfSettled();
	void UpdateLeanStep();
	void SetLeanTarget(float NewLeanAlpha, bool bSendToServer);
	float ResolveLeanAlphaForCollision(float DesiredLeanAlpha) const;
	FVector GetLeanViewOffsetWorld(float LeanAlpha) const;
	FVector GetBaseLeanViewLocation() const;
	void UpdateWeaponWallAvoidance(float DeltaSeconds);
	// true: 실제 장착 수명 종료. false: 서버 복제에 맞춘 캐시 재구성만 수행한다.
	void ResetWeaponWallAvoidance(bool bInvalidateEquipment = true);
	// 초기 GameState 시각 복제가 지연되면 수신한 서버 시각을 로컬 진행 시계의 하한으로 사용한다.
	double WallPredictionClockOffset = -DBL_MAX;
	double GetWallAvoidanceServerTime() const;
	void PublishWeaponWallAvoidance();
	void ApplyWeaponWallAvoidanceCorrection(const FWeaponValues& Values);
	UFUNCTION()
	void OnRep_WallAvoidanceSnapshot();
	UFUNCTION()
	void OnRep_WallShotEquipmentRevision();
	UPROPERTY(ReplicatedUsing = OnRep_WallShotEquipmentRevision)
	uint32 WallShotEquipmentRevision = 0;
	UPROPERTY(ReplicatedUsing = OnRep_WallAvoidanceSnapshot)
	FWeaponWallAvoidanceSnapshot WallAvoidanceSnapshot;
	UPROPERTY(Transient)
	FWeaponWallAvoidanceSnapshot PendingWallAvoidanceSnapshot;
	TArray<FWeaponWallPredictionFrame> WallPredictionFrames;
	double LastWallCorrectionTime = -1.0;
	double NextWallSnapshotTime = 0.0;
	uint32 LastWallCorrectionSequence = 0;
#if WITH_DEV_AUTOMATION_TESTS
	uint32 LastRejectedWallCorrectionSequence = 0;
#endif
	bool bHasPendingWallCorrection = false;
	bool bWallEquipmentInvalidated = false;
	FWeaponWallAvoidanceState WeaponWallAvoidanceState;
	FWeaponWallShotPose WeaponWallShotPose;
	TWeakObjectPtr<AWeaponBase> WallAvoidanceWeapon;
	uint32 CachedWallWeaponRevision = 0;
	TWeakObjectPtr<AWeaponBase> InvalidatedWallWeapon;
	uint32 InvalidatedWallWeaponRevision = 0;
	void ApplyLeanPresentation();
	void UpdateLeanExposureCollision();
	void UpdateCameraFOV(float DeltaSeconds);
	float GetEffectiveFirstPersonAimAlpha() const;
	float GetLookSensitivityScale() const;

	bool CanStartSlide() const;
	void StopSlide(ESlideEndReason EndReason);
	void HandleSlideWallHit(const FHitResult& Hit);
	void BeginSlideCameraEffect(float CameraRollDegrees, float Duration);
	void EndSlideCameraEffect();

	void Die();
	void HandleDeath();

	FGameplayTag ResolveShooterConditionTag() const;

	FName ResolveMontageSectionNameForWeapon(EWeaponType WeaponType) const;
	FName ResolveThirdPersonFireSectionName(const UAnimMontage* Montage, EWeaponType WeaponType, bool bAimingAtShot) const;
	void PlayFirstPersonMontage(UAnimMontage* Montage);
	void PlayFirstPersonMontageForWeapon(UAnimMontage* Montage, EWeaponType WeaponType, bool bUseWeaponSection = true);
	void PlayThirdPersonMontage(UAnimMontage* Montage);
	void PlayThirdPersonMontageForWeapon(UAnimMontage* Montage, EWeaponType WeaponType, bool bUseWeaponSection = true, FName SectionOverride = NAME_None);
	void PlayFirstPersonActionMontage(EShooterMontageAction Action, EWeaponType WeaponType);
	void PlayThirdPersonActionMontage(EShooterMontageAction Action, EWeaponType WeaponType, bool bAimingAtShot = false);
	void StopFirstPersonMontage(UAnimMontage* Montage);
	void StopThirdPersonMontage(UAnimMontage* Montage);
	void StopSplitMontages(UAnimMontage* FirstPersonMontage, UAnimMontage* ThirdPersonMontage);
	// 장착은 1P Procedural Raise와 3P Switch로만 표현한다.
	void PlayEquipPresentation();
	UAnimMontage* GetFirstPersonReloadMontage() const { return GetActionMontage(EShooterMontageAction::Reload, true); }
	UAnimMontage* GetFirstPersonMeleeAttackMontage() const { return GetActionMontage(EShooterMontageAction::MeleeAttack, true); }
	UAnimMontage* GetThirdPersonMeleeAttackMontage() const { return GetActionMontage(EShooterMontageAction::MeleeAttack, false); }
	void ClearInputIntent();

	void CleanupOwnedWeapons();
};
