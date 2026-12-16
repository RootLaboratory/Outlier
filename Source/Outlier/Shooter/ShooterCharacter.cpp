// Copyright Epic Games, Inc. All Rights Reserved.

#include "ShooterCharacter.h"
#include "Logging/OutlierLog.h"
#include "Settings/LocalPlayerSettingsSubsystem.h"
#include "Shooter/ShooterCharacterMovementComponent.h"
#include "Drone/Partner/PartnerShieldRecipientComponent.h"
#include "Audio/OutlierAudioFeedback.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "Engine/GameInstance.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "VisualEventSubsystem.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimClassInterface.h"
#include "Animation/AnimMontage.h"
#include "Animation/Skeleton.h"
#include "Engine/LocalPlayer.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Curves/CurveFloat.h"
#include "DrawDebugHelpers.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "ShooterPlayerController.h"
#include "PostProcess/MaterialPostProcessSubsystem.h"
#include "PostProcess/OutlierPostProcessVolume.h"
#include "LocalPlayerUISubSystem.h"
#include "AbilityIconUI.h"
#include "ShooterMainWidget.h"
#include "Engine/GameViewportClient.h"
#include "SceneView.h"
#include "UnrealClient.h"
#include "InputActionValue.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraComponent.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Enemy/EnemyRoomSubsystem.h"
#include "TagDrivenUIGameplayTags.h"
#include "ShooterInputConfig.h"
#include "ShooterHealthComponent.h"
#include "ShooterInventoryComponent.h"
#include "ShooterCombatComponent.h"
#include "Weapon/RangedWeaponBase.h"
#include "Shooter/Anim/ProceduralAnimValues.h"
#include "ShooterFirstPersonAnimInstance.h"
#include "ShooterAnimInstance.h"
#include "ShooterMovementComponent.h"
#include "LocalPlayerPostProcessSubsystem.h"
#include "Weapon/WeaponBase.h"
#include "Weapon/FirstPickupDiagnostics.h"
#include "Weapon/RangedWeaponBase.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GAS/Attributes/OutlierVitalAttributeSet.h"
#include "GAS/Attributes/OutlierShieldAttributeSet.h"
#include "GAS/Attributes/OutlierWeaponAttributeSet.h"
#include "Upgrade/OutlierUpgradeComponent.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/GameStateBase.h"
#include "OutlierPlayerState.h"
#include "OutlierNetUtils.h"
#include "Outlier.h"
#include "UI/LocalPlayerUILayerSubsystem.h"
#include "UI/ShooterReflectionBarrier.h"
#include "UI/ShooterTeleportLayer.h"
#include "UI/UILayerGameplayTags.h"
#include "UObject/CoreNet.h"

bool FShooterPresentationState::NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bOutSuccess)
{
	uint8 Selection = static_cast<uint8>(Presentation);
	uint8 UseLegacyMeshes = bUseLegacyMeshes ? 1 : 0;
	Ar.SerializeBits(&Selection, 2);
	Ar.SerializeBits(&UseLegacyMeshes, 1);
	if (!Map)
	{
		bOutSuccess = false;
		return false;
	}

	// 상태와 호환 Mesh 쌍을 한 복제 단위로 전달해 서로 다른 갱신을 섞지 않는다.
	UObject* FirstPersonAsset = LegacyFirstPersonMesh.Get();
	UObject* ThirdPersonAsset = LegacyThirdPersonMesh.Get();
	const bool bFirstPersonMapped = Map->SerializeObject(Ar, USkeletalMesh::StaticClass(), FirstPersonAsset);
	const bool bThirdPersonMapped = Map->SerializeObject(Ar, USkeletalMesh::StaticClass(), ThirdPersonAsset);
	if (Ar.IsLoading())
	{
		Presentation = static_cast<EShooterPresentation>(Selection);
		bUseLegacyMeshes = UseLegacyMeshes != 0;
		LegacyFirstPersonMesh = Cast<USkeletalMesh>(FirstPersonAsset);
		LegacyThirdPersonMesh = Cast<USkeletalMesh>(ThirdPersonAsset);
	}
	bOutSuccess = !Ar.IsError() && Selection <= static_cast<uint8>(EShooterPresentation::Suit);
	return bFirstPersonMapped && bThirdPersonMapped;
}

UAnimMontage* FShooterMontageConfiguration::GetActionMontage(EShooterMontageAction Action, bool bFirstPerson) const
{
	switch (Action)
	{
	case EShooterMontageAction::Fire: return bFirstPerson ? FirstPersonFire.Get() : ThirdPersonFire.Get();
	case EShooterMontageAction::Reload: return bFirstPerson ? FirstPersonReload.Get() : ThirdPersonReload.Get();
	case EShooterMontageAction::Slide: return bFirstPerson ? FirstPersonSlide.Get() : ThirdPersonSlide.Get();
	case EShooterMontageAction::MeleeAttack: return bFirstPerson ? FirstPersonMeleeAttack.Get() : ThirdPersonMeleeAttack.Get();
	default: return nullptr;
	}
}

UAnimMontage* AShooterCharacter::ResolvePresentationMontage(UAnimMontage* StateMontage, UAnimMontage* LegacyMontage,
	bool bFirstPerson, int32 CacheIndex) const
{
	const USkeletalMeshComponent* Component = bFirstPerson ? GetFirstPersonMesh() : GetMesh();
	USkeletalMesh* MeshAsset = Component ? Component->GetSkeletalMeshAsset() : nullptr;
	FMontageSelectionCache& Cache = MontageSelectionCaches[CacheIndex];
	if (Cache.bInitialized && Cache.StateMontage.Get() == StateMontage
		&& Cache.LegacyMontage.Get() == LegacyMontage && Cache.SkeletalMesh.Get() == MeshAsset)
	{
		return Cache.SelectedMontage.Get();
	}
	Cache.bInitialized = true;
	Cache.StateMontage = StateMontage;
	Cache.LegacyMontage = LegacyMontage;
	Cache.SkeletalMesh = MeshAsset;
	Cache.SelectedMontage.Reset();
	// 명시된 상태 몽타주가 잘못된 경우 다른 설정으로 숨기지 않는다. 미지정일 때만 공통 설정을 사용한다.
	UAnimMontage* Candidate = StateMontage ? StateMontage : LegacyMontage;
	if (Candidate && MeshAsset && Candidate->GetSkeleton()
		&& Candidate->GetSkeleton()->IsCompatibleMesh(MeshAsset, false))
	{
		Cache.SelectedMontage = Candidate;
	}
	else if (Candidate)
	{
		UE_LOG(LogTemp, Warning, TEXT("[PresentationMontage] %s rejected incompatible %s montage=%s Mesh=%s"),
			*GetName(), bFirstPerson ? TEXT("1P") : TEXT("3P"), *GetNameSafe(Candidate), *GetNameSafe(MeshAsset));
	}
	return Cache.SelectedMontage.Get();
}

UAnimMontage* AShooterCharacter::GetActionMontage(EShooterMontageAction Action, bool bFirstPerson) const
{
	UAnimMontage* LegacyMontage = nullptr;
	switch (Action)
	{
	case EShooterMontageAction::Fire: LegacyMontage = bFirstPerson ? FirstPersonFireMontage.Get() : ThirdPersonFireMontage.Get(); break;
	case EShooterMontageAction::Reload: LegacyMontage = bFirstPerson ? FirstPersonReloadMontage.Get() : ThirdPersonReloadMontage.Get(); break;
	case EShooterMontageAction::Slide: LegacyMontage = bFirstPerson ? FirstPersonSlideMontage.Get() : ThirdPersonSlideMontage.Get(); break;
	case EShooterMontageAction::MeleeAttack: LegacyMontage = bFirstPerson ? FirstPersonMeleeAttackMontage.Get() : ThirdPersonMeleeAttackMontage.Get(); break;
	default: return nullptr;
	}
	const FShooterMontageConfiguration& Configuration = AppliedPresentation == EShooterPresentation::Suit
		? SuitMontages : PreSuitMontages;
	return ResolvePresentationMontage(Configuration.GetActionMontage(Action, bFirstPerson), LegacyMontage,
		bFirstPerson, static_cast<int32>(Action) * 2 + (bFirstPerson ? 0 : 1));
}

UAnimMontage* AShooterCharacter::GetThirdPersonSwitchMontage() const
{
	const FShooterMontageConfiguration& Configuration = AppliedPresentation == EShooterPresentation::Suit
		? SuitMontages : PreSuitMontages;
	return ResolvePresentationMontage(Configuration.ThirdPersonSwitch, ThirdPersonSwitchMontage, false, 10);
}

bool FShooterPresentationConfiguration::IsEmpty() const
{
	return !FirstPersonMesh && !FirstPersonAnimClass && !ThirdPersonMesh && !ThirdPersonAnimClass;
}

bool FShooterPresentationConfiguration::Validate(FString& OutError) const
{
	OutError.Reset();
	const auto ValidateMeshAndAnimation = [&OutError](const TCHAR* ViewName,
		USkeletalMesh* Mesh, UClass* AnimClass, UClass* RequiredParent)
	{
		if (!IsValid(Mesh) || !IsValid(AnimClass))
		{
			OutError = FString::Printf(TEXT("%s requires both Mesh and AnimClass."), ViewName);
			return false;
		}
		if (!AnimClass->IsChildOf(RequiredParent) || AnimClass->HasAnyClassFlags(CLASS_Abstract))
		{
			OutError = FString::Printf(TEXT("%s AnimClass must be a concrete child of %s."),
				ViewName, *RequiredParent->GetName());
			return false;
		}

		const IAnimClassInterface* AnimInterface = IAnimClassInterface::GetFromClass(AnimClass);
		USkeleton* AnimSkeleton = AnimInterface ? AnimInterface->GetTargetSkeleton() : nullptr;
		// 이름 일치가 아닌 엔진의 런타임 호환 검사로 Mesh/ABP 조합을 먼저 검증한다.
		if (!Mesh->GetSkeleton() || !AnimSkeleton || !AnimSkeleton->IsCompatibleMesh(Mesh, false))
		{
			OutError = FString::Printf(TEXT("%s Mesh %s and AnimClass %s require compatible Skeletons."),
				ViewName, *GetNameSafe(Mesh), *GetNameSafe(AnimClass));
			return false;
		}
		return true;
	};

	return ValidateMeshAndAnimation(TEXT("1P"), FirstPersonMesh, FirstPersonAnimClass.Get(),
		UShooterFirstPersonAnimInstance::StaticClass())
		&& ValidateMeshAndAnimation(TEXT("3P"), ThirdPersonMesh, ThirdPersonAnimClass.Get(),
			UShooterAnimInstance::StaticClass());
}

namespace
{
TAutoConsoleVariable<int32> CVarDrawShooterCrouchCapsule(
	TEXT("outlier.Debug.DrawShooterCrouchCapsule"),
	0,
	TEXT("Draws each Shooter's current collision capsule while crouched. 0: off, 1: on"),
	ECVF_Cheat);

// 1인칭 뷰모델 프레이밍 실험용(로컬 표시 전용). 원본 FP 애니메이션이 head 본 위치 눈 기준으로 제작됐는지 확인하려고
// ViewModelRoot를 카메라 공간에서 옮긴다. 측정값: 카메라가 head보다 팔 공간 기준 25.3cm 앞/6.0cm 아래/1.8cm 옆에 있다.
TAutoConsoleVariable<int32> CVarFPViewModelEyeAlign(
	TEXT("outlier.FPViewModelEyeAlign"),
	0,
	TEXT("1: moves the first-person viewmodel by the measured head-eye offset (camera space X+25.3 Y+1.8 Z-6.0) so the camera sits at the head bone. 0: off"),
	ECVF_Cheat);

TAutoConsoleVariable<float> CVarFPViewModelOffsetX(
	TEXT("outlier.FPViewModelOffsetX"), 0.0f,
	TEXT("Additional first-person viewmodel offset along camera forward (cm), applied on top of outlier.FPViewModelEyeAlign"),
	ECVF_Cheat);

TAutoConsoleVariable<float> CVarFPViewModelOffsetY(
	TEXT("outlier.FPViewModelOffsetY"), 0.0f,
	TEXT("Additional first-person viewmodel offset along camera right (cm)"),
	ECVF_Cheat);

TAutoConsoleVariable<float> CVarFPViewModelOffsetZ(
	TEXT("outlier.FPViewModelOffsetZ"), 0.0f,
	TEXT("Additional first-person viewmodel offset along camera up (cm)"),
	ECVF_Cheat);

FVector GetFirstPersonViewModelDebugOffset()
{
	const FVector EyeAlignOffset = CVarFPViewModelEyeAlign.GetValueOnGameThread() != 0
		? FVector(25.3f, 1.8f, -6.0f)
		: FVector::ZeroVector;
	return EyeAlignOffset + FVector(
		CVarFPViewModelOffsetX.GetValueOnGameThread(),
		CVarFPViewModelOffsetY.GetValueOnGameThread(),
		CVarFPViewModelOffsetZ.GetValueOnGameThread());
}

AActor* ResolveDamageSource(AController* EventInstigator, AActor* DamageCauser)
{
	APawn* InstigatorPawn = EventInstigator ? EventInstigator->GetPawn() : nullptr;
	AActor* CauserOwner = DamageCauser ? DamageCauser->GetOwner() : nullptr;
	if (IsValid(InstigatorPawn))
	{
		return InstigatorPawn;
	}
	if (IsValid(EventInstigator))
	{
		return EventInstigator;
	}
	if (IsValid(CauserOwner))
	{
		return CauserOwner;
	}
	return IsValid(DamageCauser) ? DamageCauser : nullptr;
}
}

FName AShooterCharacter::GetFirstPersonWeaponSocketByType(EWeaponType WeaponType) const
{
	return InventoryComponent ? InventoryComponent->GetFirstPersonWeaponSocketByType(WeaponType) : NAME_None;
}

FName AShooterCharacter::GetThirdPersonWeaponSocketByType(EWeaponType WeaponType) const
{
	return InventoryComponent ? InventoryComponent->GetThirdPersonWeaponSocketByType(WeaponType) : NAME_None;
}

UOutlierUpgradeComponent* AShooterCharacter::GetUpgradeComponent() const
{
	return UpgradeComponent;
}

AShooterCharacter::AShooterCharacter(const FObjectInitializer& ObjectInitializer)
	: AFirstPersonCharacter(ObjectInitializer.SetDefaultSubobjectClass<UShooterCharacterMovementComponent>(
		ACharacter::CharacterMovementComponentName))
{
	SightBones = { TEXT("head"), TEXT("spine_03"), TEXT("pelvis"), TEXT("clavicle_l"), TEXT("clavicle_r"), TEXT("calf_l"), TEXT("calf_r") };

	PrimaryActorTick.bCanEverTick = true;
	OwnedQueryTags.AddTag(OutlierGameplayTags::Actor::Role::Shooter());

	OutlierAbilitySystemComponent = CreateDefaultSubobject<UOutlierAbilitySystemComponent>(
		TEXT("AbilitySystemComponent"));
	OutlierAbilitySystemComponent->SetReplicationMode(EGameplayEffectReplicationMode::Mixed);
	VitalAttributeSet = CreateDefaultSubobject<UOutlierVitalAttributeSet>(TEXT("VitalAttributeSet"));
	ShieldAttributeSet = CreateDefaultSubobject<UOutlierShieldAttributeSet>(TEXT("ShieldAttributeSet"));
	PartnerShieldRecipient = CreateDefaultSubobject<UPartnerShieldRecipientComponent>(TEXT("PartnerShieldRecipient"));
	WeaponAttributeSet = CreateDefaultSubobject<UOutlierWeaponAttributeSet>(TEXT("WeaponAttributeSet"));

	GetCharacterMovement()->MaxWalkSpeed = WalkSpeed;
	GetCharacterMovement()->bCanWalkOffLedgesWhenCrouching = true;
	JumpMaxCount = 2;

	ShadowMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("ShadowMesh"));
	ShadowMesh->SetupAttachment(GetCapsuleComponent());
	ShadowMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ShadowMesh->SetOnlyOwnerSee(false);
	ShadowMesh->SetOwnerNoSee(false);
	ShadowMesh->SetCastShadow(false);
	ShadowMesh->SetCastHiddenShadow(false);
	ShadowMesh->SetRenderInMainPass(true);
	ShadowMesh->SetRenderInDepthPass(false);

	LeanExposureCollision = CreateDefaultSubobject<USphereComponent>(TEXT("LeanExposureCollision"));
	LeanExposureCollision->SetupAttachment(GetCapsuleComponent());
	LeanExposureCollision->InitSphereRadius(LeanCollisionRadius);
	LeanExposureCollision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	LeanExposureCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
	LeanExposureCollision->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
	LeanExposureCollision->SetGenerateOverlapEvents(false);
	LeanExposureCollision->SetCanEverAffectNavigation(false);

	
	HealthComponent = CreateDefaultSubobject<UShooterHealthComponent>(TEXT("HealthComponent"));
	InventoryComponent = CreateDefaultSubobject<UShooterInventoryComponent>(TEXT("InventoryComponent"));
	CombatComponent = CreateDefaultSubobject<UShooterCombatComponent>(TEXT("CombatComponent"));
	MovementComponent = CreateDefaultSubobject<UShooterMovementComponent>(TEXT("MovementComponent"));
	UpgradeComponent = CreateDefaultSubobject<UOutlierUpgradeComponent>(TEXT("UpgradeComponent"));
	if (UpgradeComponent)
	{
		UpgradeComponent->SetUpgradeRole(EOutlierUpgradeRole::Shooter);
	}
}

void AShooterCharacter::BeginJumperEffect(
	FName EffectId,
	const FJumperMovementEffect& Effect,
	AActor* SourceActor)
{
	/*UE_LOG(LogTemp, Warning,
		TEXT("[JumperDebug] Shooter BeginJumperEffect Character=%s EffectId=%s Direction=%s Ascend=%.2f Descend=%.2f Source=%s"),
		*GetNameSafe(this),
		*EffectId.ToString(),
		*Effect.Direction.ToCompactString(),
		Effect.AscendMultiplier,
		Effect.DescendMultiplier,
		*GetNameSafe(SourceActor));*/
}

void AShooterCharacter::EndJumperEffect(FName EffectId, AActor* SourceActor)
{
	/*UE_LOG(LogTemp, Warning,
		TEXT("[JumperDebug] Shooter EndJumperEffect Character=%s EffectId=%s Source=%s"),
		*GetNameSafe(this),
		*EffectId.ToString(),
		*GetNameSafe(SourceActor));*/
}

void AShooterCharacter::BeginPlay()
{
	Super::BeginPlay();
	MovementAudioSubsystem = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>() : nullptr;
	MovementVisualSubsystem = GetWorld()->GetSubsystem<UVisualEventSubsystem>();
	RefreshSlideAudio();
	CaptureInitialPresentation();
	OnWeaponChanged.AddUniqueDynamic(this, &AShooterCharacter::HandlePresentationWeaponChanged);
	if (UpgradeComponent)
	{
		UpgradeComponent->OnUpgradeStateChanged.AddUniqueDynamic(this, &AShooterCharacter::HandleUpgradeStateChanged);
	}
	// Apply the crouched ledge policy after Blueprint defaults have been loaded.
	GetCharacterMovement()->bCanWalkOffLedges = true;
	GetCharacterMovement()->bCanWalkOffLedgesWhenCrouching = true;
	RefreshAbilitySystemActorInfo();
	BindGasVitalityObservers();
	RefreshPartnerShieldPostProcess();
	RefreshLowHPAudio();
	InitializeGasVitality();
	InitializeGasSuitAbilities();
	if (!SelectedAbilityTag.IsValid() && OutlierAbilitySystemComponent)
	{
		SelectedAbilityTag = OutlierAbilitySystemComponent->GetDefaultShooterSuitAbilityTag();
	}

	RefreshFirstPersonShadowPolicy();

	if (USceneComponent* CameraRoot = GetFirstPersonCameraRoot())
	{
		BaseFirstPersonCameraRootLocation = CameraRoot->GetRelativeLocation();
		BaseFirstPersonCameraRootRotation = CameraRoot->GetRelativeRotation();
		// CameraRoot와 실제 카메라의 원점은 BP에서 다를 수 있다. 표시가 시작되기 전
		// 장착 기준을 캐시해 서버 시점에도 같은 authored 위치를 쓰고, 이후 Lean은 한 번만 더한다.
		const FVector CameraOffset = FirstPersonCamera ? FirstPersonCamera->GetRelativeLocation() : FVector::ZeroVector;
		BaseFirstPersonViewLocation = CameraRoot->GetRelativeTransform().TransformPosition(CameraOffset);
	}
	if (LeanExposureCollision)
	{
		LeanExposureCollision->SetSphereRadius(LeanCollisionRadius, false);
		UpdateLeanExposureCollision();
	}
	if (FirstPersonCamera)
	{
		BaseCameraFOV = FirstPersonCamera->FieldOfView;
	}

	if (USceneComponent* ViewModelRoot = GetFirstPersonViewModelRoot())
	{
		BaseFirstPersonViewModelRootLocation = ViewModelRoot->GetRelativeLocation();
		BaseFirstPersonViewModelRootRotation = ViewModelRoot->GetRelativeRotation();
	}

	if (FirstPersonMesh)
	{
		// 공통 벽 상태를 갱신한 뒤 AnimInstance가 같은 프레임 결과를 읽도록 순서를 고정한다.
		FirstPersonMesh->AddTickPrerequisiteActor(this);
		BaseFirstPersonMeshLocation = FirstPersonMesh->GetRelativeLocation();
		BaseFirstPersonMeshRotation = FirstPersonMesh->GetRelativeRotation();
	}

	OUTLIER_LOG(Animation, LogTemp,
		Log,
		TEXT("%s [FPAnimDiag][FramingBefore] Owner=%s ViewRootRelLoc=%s ViewRootRelRot=%s Mesh=%s Asset=%s Skeleton=%s MeshRelLoc=%s MeshRelRot=%s MeshRelScale=%s"),
		OutlierNet::GetNetPrefix(this),
		*GetName(),
		GetFirstPersonViewModelRoot() ? *GetFirstPersonViewModelRoot()->GetRelativeLocation().ToCompactString() : TEXT("None"),
		GetFirstPersonViewModelRoot() ? *GetFirstPersonViewModelRoot()->GetRelativeRotation().ToCompactString() : TEXT("None"),
		*GetNameSafe(FirstPersonMesh),
		FirstPersonMesh ? *GetNameSafe(FirstPersonMesh->GetSkeletalMeshAsset()) : TEXT("None"),
		FirstPersonMesh && FirstPersonMesh->GetSkeletalMeshAsset() ? *GetNameSafe(FirstPersonMesh->GetSkeletalMeshAsset()->GetSkeleton()) : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeLocation().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeRotation().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeScale3D().ToCompactString() : TEXT("None"));

	if (USceneComponent* ViewModelRoot = GetFirstPersonViewModelRoot())
	{
		if (FirstPersonMesh && !BaseFirstPersonMeshLocation.IsNearlyZero())
		{
			// 뷰모델 루트를 단일 프레이밍 앵커로 쓰고, 메시는 로컬 원점에 유지한다
			BaseFirstPersonViewModelRootLocation += BaseFirstPersonMeshLocation;
			ViewModelRoot->SetRelativeLocation(BaseFirstPersonViewModelRootLocation);
			BaseFirstPersonMeshLocation = FVector::ZeroVector;
			FirstPersonMesh->SetRelativeLocation(BaseFirstPersonMeshLocation);
		}
	}

	OUTLIER_LOG(Animation, LogTemp,
		Log,
		TEXT("%s [FPAnimDiag][FramingAfter] Owner=%s ViewRootRelLoc=%s ViewRootRelRot=%s MeshRelLoc=%s MeshRelRot=%s MeshWorldLoc=%s"),
		OutlierNet::GetNetPrefix(this),
		*GetName(),
		GetFirstPersonViewModelRoot() ? *GetFirstPersonViewModelRoot()->GetRelativeLocation().ToCompactString() : TEXT("None"),
		GetFirstPersonViewModelRoot() ? *GetFirstPersonViewModelRoot()->GetRelativeRotation().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeLocation().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeRotation().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetComponentLocation().ToCompactString() : TEXT("None"));

	RefreshWeaponMode();
	RefreshMovementState();
	RefreshCombatState();
	RefreshShooterSuitCooldownUI();

	// BeginPlay보다 먼저 받은 선택은 그대로 적용한다. 서버만 PlayerState에서 선택을 복원한다.
	if (PresentationState.Presentation != EShooterPresentation::Uninitialized)
	{
		RefreshReplicatedPresentation();
	}
	else if (HasAuthority() && GetPlayerState<AOutlierPlayerState>())
	{
		RefreshPresentationFromPlayerState();
	}
	else if (PreSuitPresentation.IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("%s PreSuitPresentation is unset; keeping the initial Mesh/ABP configuration."), *GetName());
	}
	else if (HasAuthority())
	{
		SetSuitPresentation(false);
	}
	else
	{
		ApplyPresentationConfiguration(false);
	}
	RefreshPresentationWeaponAttachment();
}

void AShooterCharacter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	UpdateLocalProceduralWeaponSwitch(DeltaSeconds);

	UpdateSlideCameraEffect(DeltaSeconds);
	UpdateCameraFOV(DeltaSeconds);
	UpdateWeaponWallAvoidance(DeltaSeconds);

	if (IsLocallyControlled())
	{
		PresentedLeanAlpha = ResolveLeanAlphaForCollision(FMath::FInterpTo(
			PresentedLeanAlpha, CurrentLeanAlpha, DeltaSeconds, LeanPresentationInterpSpeed));
		ApplyLeanPresentation();
		if (USceneComponent* ViewModelRoot = GetFirstPersonViewModelRoot())
		{
			const FVector DesiredViewModelRootLocation =
				BaseFirstPersonViewModelRootLocation + GetFirstPersonViewModelDebugOffset();
			if (!ViewModelRoot->GetRelativeLocation().Equals(DesiredViewModelRootLocation, 0.01f))
			{
				ViewModelRoot->SetRelativeLocation(DesiredViewModelRootLocation);
			}
		}
	}

	if (CVarDrawShooterCrouchCapsule.GetValueOnGameThread() != 0
		&& bIsCrouched)
	{
		const UCapsuleComponent* Capsule = GetCapsuleComponent();
		DrawDebugCapsule(
			GetWorld(),
			Capsule->GetComponentLocation(),
			Capsule->GetScaledCapsuleHalfHeight(),
			Capsule->GetScaledCapsuleRadius(),
			Capsule->GetComponentQuat(),
			FColor::Green,
			false,
			0.0f,
			0,
			2.0f);
	}
}

void AShooterCharacter::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	BoneSight.Shutdown();
	ResetWeaponWallAvoidance();
	if (UMaterialPostProcessSubsystem* PPS = GetWorld()->GetSubsystem<UMaterialPostProcessSubsystem>())
		PPS->SetPartnerShieldPostProcess(this, false);
	UnbindSprintSettings();
	if (auto* Subsystem = ActionInputSubsystem.Get())
	{
		Subsystem->ControlMappingsRebuiltDelegate.RemoveDynamic(this, &AShooterCharacter::HandleControlMappingsRebuilt);
		Subsystem->OnPostUserSettingsInitialized.RemoveAll(this);
	}
	ActionInputSubsystem.Reset();
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetSlideForLifecycle();
	if (MovementAudioSubsystem) MovementAudioSubsystem->ClearPredictedMovementAudio(this);
	OutlierAudioFeedback::StopLoops(this);
	InitializeAutoAimLocalView(nullptr);
	CancelSuitTransition();
	OnSuitTransitionPhaseChanged.Clear();
	OnWeaponChanged.RemoveDynamic(this, &AShooterCharacter::HandlePresentationWeaponChanged);
	if (UpgradeComponent)
	{
		UpgradeComponent->OnUpgradeStateChanged.RemoveDynamic(this, &AShooterCharacter::HandleUpgradeStateChanged);
	}
	PopTeleportLayer();
	PopReflectionBarrierWidget();
	UnbindPartnerSuitStateObserver();
	CancelActiveQuantumLeap();
	EndActiveBulletReflection(false);
	EndActiveWeaponOvercharge(false);
	EndActiveStealth(false);

	if (HasAuthority())
	{
		CleanupOwnedWeapons();
	}

	if (OutlierAbilitySystemComponent)
	{
		UnbindGasVitalityObservers();
		OutlierAbilitySystemComponent->ClearForPawn(this);
	}

	Super::EndPlay(EndPlayReason);
}

void AShooterCharacter::PossessedBy(AController* NewController)
{
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetCoyoteTime();
	Super::PossessedBy(NewController);
	RefreshLowHPAudio();
	RefreshAbilitySystemActorInfo();
	RefreshPartnerShieldPostProcess();
	// PS 업그레이드가 ASC에 반영된 최종 최대치로 리로드 쉴드를 한 번만 채운다.
	if (HasAuthority() && bPendingReloadShieldFill
		&& GetPlayerState<AOutlierPlayerState>() && OutlierAbilitySystemComponent)
	{
		bPendingReloadShieldFill = false;
		const float MissingShield = HasAcquiredSuit() ? FMath::Max(GetMaxShield() - GetCurShield(), 0.0f) : 0.0f;
		if (MissingShield > 0.0f
			&& !OutlierAbilitySystemComponent->ApplyShieldRecoveryToSelf(MissingShield))
		{
			UE_LOG(LogOutlier, Warning,
				TEXT("[ReloadShield] Failed to fill shield after upgrade projection Pawn=%s MissingShield=%.2f"),
				*GetNameSafe(this), MissingShield);
		}
		ForceNetUpdate();
	}
	RefreshPresentationFromPlayerState();

	RefreshFirstPersonShadowPolicy();
	RefreshShooterSuitCooldownUI();
	if (CombatComponent)
	{
		// Loadout이 Possess보다 먼저 복원된 경우에도 현재 빈 탄창을 다시 평가한다.
		CombatComponent->RequestAutoReloadRecovery();
	}
}

void AShooterCharacter::UnPossessed()
{
	ResetWeaponEquipForLifecycle();
	if (HasAuthority()) ClientSetPartnerShieldPostProcess(false);
	if (UMaterialPostProcessSubsystem* PPS = GetWorld()->GetSubsystem<UMaterialPostProcessSubsystem>())
		PPS->SetPartnerShieldPostProcess(this, false);
	ClearInputIntent();
	if (MovementAudioSubsystem) MovementAudioSubsystem->ClearPredictedMovementAudio(this);
	InitializeAutoAimLocalView(nullptr);
	AutoAimViewReceivedAt = -1.0;
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetCoyoteTime();
	// 서버의 상태도 종료해야 원격 인스턴스의 RepNotify가 남은 슬라이딩 반복음을 정리한다.
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetSlideForLifecycle();
	OutlierAudioFeedback::StopLoops(this);
	Super::UnPossessed();
	BindActionInputReset();
}

void AShooterCharacter::OnRep_Controller()
{
	if (!Controller) ResetWeaponEquipForLifecycle();
	if (MovementAudioSubsystem) MovementAudioSubsystem->ClearPredictedMovementAudio(this);
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetCoyoteTime();
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetSlideForLifecycle();
	Super::OnRep_Controller();
	BindActionInputReset();
	RefreshLowHPAudio();
	RefreshAbilitySystemActorInfo();
	RefreshPartnerShieldPostProcess();
	RefreshShooterSuitCooldownUI();

	RefreshFirstPersonShadowPolicy();
	RefreshShooterSuitUI();
}

void AShooterCharacter::OnRep_PlayerState()
{
	Super::OnRep_PlayerState();
	RefreshAbilitySystemActorInfo();
	RefreshLowHPAudio();
	// 클라이언트의 PlayerState 도착 순서로 선택을 바꾸지 않고 Pawn의 복제 구성만 재적용한다.
	if (HasActorBegunPlay())
	{
		RefreshReplicatedPresentation();
	}
	RefreshShooterSuitUI();
}

float AShooterCharacter::GetWeaponRecoilMultiplier() const
{
	return WeaponAttributeSet ? WeaponAttributeSet->GetRecoilMultiplier() : 1.0f;
}

UAbilitySystemComponent* AShooterCharacter::GetAbilitySystemComponent() const
{
	return OutlierAbilitySystemComponent;
}

void AShooterCharacter::ArmReloadShieldFillOnPossess()
{
	if (HasAuthority())
	{
		bPendingReloadShieldFill = true;
	}
}

float AShooterCharacter::GetCurPartnerShield() const
{
	return ShieldAttributeSet ? ShieldAttributeSet->GetPartnerShield() : 0.0f;
}

float AShooterCharacter::GetMaxPartnerShield() const
{
	return ShieldAttributeSet ? ShieldAttributeSet->GetMaxPartnerShield() : 0.0f;
}

float AShooterCharacter::GetCurShield() const
{
	return ShieldAttributeSet ? ShieldAttributeSet->GetShield() : 0.0f;
}

float AShooterCharacter::GetMaxShield() const
{
	return ShieldAttributeSet ? ShieldAttributeSet->GetMaxShield() : 0.0f;
}

float AShooterCharacter::GetCurHealth() const
{
	return VitalAttributeSet ? VitalAttributeSet->GetHealth() : 0.0f;
}

float AShooterCharacter::GetMaxHealth() const
{
	return VitalAttributeSet ? VitalAttributeSet->GetMaxHealth() : 0.0f;
}

bool AShooterCharacter::IsDead() const
{
	return OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead());
}

void AShooterCharacter::RefreshAbilitySystemActorInfo()
{
	if (OutlierAbilitySystemComponent)
	{
		OutlierAbilitySystemComponent->InitializeForPawn(this);
	}

	if (UpgradeComponent)
	{
		UpgradeComponent->SyncFromPlayerState();
	}
}

void AShooterCharacter::InitializeGasVitality()
{
	if (!HasAuthority() || !OutlierAbilitySystemComponent)
	{
		return;
	}

	// 초기화는 한 묶음으로 확정하여 중간 속성값의 피해 연출을 만들지 않는다.
	OutlierAbilitySystemComponent->BeginVitalityPresentation(EOutlierVitalityUpdatePolicy::Immediate);
	OutlierAbilitySystemComponent->SetNumericAttributeBase(
		UOutlierVitalAttributeSet::GetMaxHealthAttribute(),
		FMath::Max(MaxHP, 0.0f));
	OutlierAbilitySystemComponent->SetNumericAttributeBase(
		UOutlierVitalAttributeSet::GetHealthAttribute(),
		FMath::Max(MaxHP, 0.0f));
	OutlierAbilitySystemComponent->SetNumericAttributeBase(
		UOutlierShieldAttributeSet::GetMaxShieldAttribute(),
		FMath::Max(MaxShield, 0.0f));
	OutlierAbilitySystemComponent->SetNumericAttributeBase(
		UOutlierShieldAttributeSet::GetShieldAttribute(),
		HasAcquiredSuit() ? FMath::Max(MaxShield, 0.0f) : 0.0f);
	OutlierAbilitySystemComponent->SetNumericAttributeBase(
		UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(),
		0.0f);
	OutlierAbilitySystemComponent->SetNumericAttributeBase(
		UOutlierShieldAttributeSet::GetPartnerShieldAttribute(),
		0.0f);
	OutlierAbilitySystemComponent->EndVitalityPresentation();
}

void AShooterCharacter::InitializeGasSuitAbilities()
{
	if (bShooterSuitDataInitialized || !OutlierAbilitySystemComponent)
	{
		return;
	}

	FString Error;
	FOutlierShooterSuitConfig ResolvedConfig;
	if (!OutlierShooterSuitData::TryResolveConfiguration(
		ShooterSuitAbilityDataTable, ResolvedConfig, Error))
	{
#if UE_BUILD_SHIPPING
		UE_LOG(LogOutlier, Error, TEXT("[GAS.ShooterSuit] %s"), *Error);
		return;
#else
		checkf(false, TEXT("[GAS.ShooterSuit] %s"), *Error);
		return;
#endif
	}

	ShooterSuitConfig = ResolvedConfig;
	bShooterSuitDataInitialized = true;
	if (HasAuthority())
	{
		const bool bConfigured = OutlierAbilitySystemComponent->ConfigureShooterSuitAbilities(ShooterSuitConfig);
		checkf(bConfigured, TEXT("Shooter suit abilities must configure on authority."));
		if (CachedPartnerCharacter)
		{
			HandleConnectionDistanceChanged(OutlierAbilitySystemComponent->GetShooterSuitConfig().MaxPartnerDistance);
		}
	}
}

void AShooterCharacter::BindGasVitalityObservers()
{
	if (!OutlierAbilitySystemComponent || HealthChangedHandle.IsValid())
	{
		return;
	}

	HealthChangedHandle = OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierVitalAttributeSet::GetHealthAttribute()).AddUObject(
			this, &AShooterCharacter::HandleHealthChanged);
	ShieldChangedHandle = OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierShieldAttributeSet::GetShieldAttribute()).AddUObject(
			this, &AShooterCharacter::HandleShieldChanged);
	DeadTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::Dead()).AddUObject(
			this, &AShooterCharacter::HandleDeadTagChanged);
	PartnerShieldTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::PartnerShielded(), EGameplayTagEventType::NewOrRemoved).AddUObject(
			this, &AShooterCharacter::HandlePartnerShieldTagChanged);
	BulletReflectionTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::BulletReflecting()).AddUObject(
			this, &AShooterCharacter::HandleBulletReflectionTagChanged);
	QuantumLeapTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::QuantumLeaping()).AddUObject(
			this, &AShooterCharacter::HandleQuantumLeapTagChanged);
	WeaponOverchargeTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::WeaponOvercharged()).AddUObject(
			this, &AShooterCharacter::HandleWeaponOverchargeTagChanged);
	ConnectionDistanceChangedHandle = OutlierAbilitySystemComponent->OnShooterConnectionDistanceChanged.AddUObject(
		this, &AShooterCharacter::HandleConnectionDistanceChanged);
	QuantumLeapChargesChangedHandle = OutlierAbilitySystemComponent->OnQuantumLeapChargesChanged.AddUObject(
		this, &AShooterCharacter::HandleQuantumLeapChargesChanged);
	BulletReflectionCooldownTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::Cooldown::Shooter::BulletReflection()).AddUObject(
			this, &AShooterCharacter::HandleBulletReflectionCooldownTagChanged);
	WeaponOverchargeCooldownTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::Cooldown::Shooter::WeaponOvercharge()).AddUObject(
			this, &AShooterCharacter::HandleWeaponOverchargeCooldownTagChanged);
	StealthCooldownTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::Cooldown::Shooter::Stealth()).AddUObject(
			this, &AShooterCharacter::HandleStealthCooldownTagChanged);
	StealthCooldownEffectAddedHandle = OutlierAbilitySystemComponent->OnActiveGameplayEffectAddedDelegateToSelf.AddUObject(
		this, &AShooterCharacter::HandleStealthCooldownEffectAdded);
	SkillCooldownTimeChangedHandle = OutlierAbilitySystemComponent->OnSkillCooldownTimeChanged.AddUObject(
		this, &AShooterCharacter::HandleSkillCooldownTimeChanged);
	StealthSpeedTagChangedHandle = OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::ShooterStealthSpeedBoost()).AddUObject(
			this, &AShooterCharacter::HandleStealthSpeedTagChanged);
}

void AShooterCharacter::UnbindGasVitalityObservers()
{
	GetWorldTimerManager().ClearTimer(StealthCooldownUIRefreshTimer);
	if (!OutlierAbilitySystemComponent)
	{
		return;
	}

	OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierVitalAttributeSet::GetHealthAttribute()).Remove(HealthChangedHandle);
	OutlierAbilitySystemComponent->GetGameplayAttributeValueChangeDelegate(
		UOutlierShieldAttributeSet::GetShieldAttribute()).Remove(ShieldChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::Dead()).Remove(DeadTagChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::PartnerShielded(), EGameplayTagEventType::NewOrRemoved).Remove(PartnerShieldTagChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::BulletReflecting()).Remove(BulletReflectionTagChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::QuantumLeaping()).Remove(QuantumLeapTagChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::WeaponOvercharged()).Remove(WeaponOverchargeTagChangedHandle);
	OutlierAbilitySystemComponent->OnQuantumLeapChargesChanged.Remove(QuantumLeapChargesChangedHandle);
	OutlierAbilitySystemComponent->OnShooterConnectionDistanceChanged.Remove(ConnectionDistanceChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::Cooldown::Shooter::BulletReflection()).Remove(BulletReflectionCooldownTagChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::Cooldown::Shooter::WeaponOvercharge()).Remove(WeaponOverchargeCooldownTagChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::Cooldown::Shooter::Stealth()).Remove(StealthCooldownTagChangedHandle);
	OutlierAbilitySystemComponent->OnActiveGameplayEffectAddedDelegateToSelf.Remove(StealthCooldownEffectAddedHandle);
	OutlierAbilitySystemComponent->OnSkillCooldownTimeChanged.Remove(SkillCooldownTimeChangedHandle);
	OutlierAbilitySystemComponent->RegisterGameplayTagEvent(
		OutlierGameplayTags::State::ShooterStealthSpeedBoost()).Remove(StealthSpeedTagChangedHandle);

	HealthChangedHandle.Reset();
	ShieldChangedHandle.Reset();
	DeadTagChangedHandle.Reset();
	PartnerShieldTagChangedHandle.Reset();
	BulletReflectionTagChangedHandle.Reset();
	QuantumLeapTagChangedHandle.Reset();
	WeaponOverchargeTagChangedHandle.Reset();
	QuantumLeapChargesChangedHandle.Reset();
	ConnectionDistanceChangedHandle.Reset();
	BulletReflectionCooldownTagChangedHandle.Reset();
	WeaponOverchargeCooldownTagChangedHandle.Reset();
	StealthCooldownTagChangedHandle.Reset();
	StealthCooldownEffectAddedHandle.Reset();
	SkillCooldownTimeChangedHandle.Reset();
	StealthSpeedTagChangedHandle.Reset();
}

void AShooterCharacter::HandlePartnerShieldTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	if (HasAuthority()) ClientSetPartnerShieldPostProcess(NewCount > 0 && !IsDead());
	else if (IsLocallyControlled()) ClientSetPartnerShieldPostProcess_Implementation(NewCount > 0 && !IsDead());
}

void AShooterCharacter::RefreshPartnerShieldPostProcess()
{
	if (!OutlierAbilitySystemComponent) return;
	const bool bEnabled = !IsDead() && OutlierAbilitySystemComponent->HasMatchingGameplayTag(
		OutlierGameplayTags::State::PartnerShielded());
	if (HasAuthority()) ClientSetPartnerShieldPostProcess(bEnabled);
	else if (IsLocallyControlled()) ClientSetPartnerShieldPostProcess_Implementation(bEnabled);
}

void AShooterCharacter::ClientSetPartnerShieldPostProcess_Implementation(bool bEnabled)
{
	if (bEnabled && !IsLocallyControlled()) return;
	if (UMaterialPostProcessSubsystem* PPS = GetWorld()->GetSubsystem<UMaterialPostProcessSubsystem>())
		PPS->SetPartnerShieldPostProcess(this, bEnabled && !IsDead());
}

void AShooterCharacter::HandleHealthChanged(const FOnAttributeChangeData& ChangeData)
{
	RefreshLowHPAudio();
	if (HasAuthority() && ChangeData.OldValue > 0.0f && ChangeData.NewValue <= 0.0f)
	{
		Die();
	}
}

void AShooterCharacter::HandleShieldChanged(const FOnAttributeChangeData& ChangeData)
{
	if (IsLocallyControlled())
	{
		if (UMaterialPostProcessSubsystem* PPS = GetWorld()->GetSubsystem<UMaterialPostProcessSubsystem>())
		{
			const float MaxValue = GetMaxShield();
			PPS->UpdateDamagedPostProcess(
				MaxValue > 0.0f ? ChangeData.NewValue / MaxValue : 0.0f,
				FVector4(0, 0, 1, 0));
			PPS->SetPostProcessEnabled(EOutlierPostProcessMaterialType::Damaged, true);
		}
	}

	if (HasAuthority() && !IsDead() && ChangeData.OldValue > 0.0f && ChangeData.NewValue <= 0.0f)
	{
		OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.01.State.Shield.Empty"));
	}
}

void AShooterCharacter::HandleDeadTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	(void)Tag;
	if (NewCount > 0)
	{
		if (HasAuthority()) ClientSetPartnerShieldPostProcess(false);
		if (IsLocallyControlled()) ClientSetPartnerShieldPostProcess_Implementation(false);
		if (MovementAudioSubsystem) MovementAudioSubsystem->ClearPredictedMovementAudio(this);
		OutlierAudioFeedback::StopLoops(this);
		CancelActiveQuantumLeap(false);
		if (OutlierAbilitySystemComponent)
		{
			OutlierAbilitySystemComponent->ResetShooterQuantumLeapTransientState();
		}
		EndActiveBulletReflection(false);
		EndActiveWeaponOvercharge(false);
		EndActiveStealth(false);
		HandleDeath();
	}
}

void AShooterCharacter::HandleBulletReflectionTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	(void)Tag;
	const bool bReflectionActive = NewCount > 0;

	if (!IsLocallyControlled())
	{
		return;
	}

	if (bReflectionActive)
	{
		PushReflectionBarrierWidget();
	}
	else
	{
		PopReflectionBarrierWidget();
	}
}

void AShooterCharacter::HandleQuantumLeapTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	(void)Tag;
	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("[TeleportDebug] StateChanged Shooter=%s Local=%d NewCount=%d LayerClass=%s"),
		*GetNameSafe(this),
		IsLocallyControlled() ? 1 : 0,
		NewCount,
		*GetNameSafe(TeleportLayerWidgetClass));
	if (!IsLocallyControlled())
	{
		return;
	}

	if (NewCount > 0)
	{
		PushTeleportLayer();
	}
	else
	{
		PopTeleportLayer();
	}
}

void AShooterCharacter::PushTeleportLayer()
{
	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("[TeleportDebug] PushBegin Shooter=%s LayerClass=%s Controller=%s"),
		*GetNameSafe(this),
		*GetNameSafe(TeleportLayerWidgetClass),
		*GetNameSafe(GetController()));
	if (TeleportLayerHandle.IsValid() || !TeleportLayerWidgetClass)
	{
		UE_LOG(
			LogTemp,
			Error,
			TEXT("[TeleportDebug] PushSkipped ExistingHandle=%d MissingLayerClass=%d"),
			TeleportLayerHandle.IsValid() ? 1 : 0,
			TeleportLayerWidgetClass ? 0 : 1);
		return;
	}

	APlayerController* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr;
	if (!LayerSubsystem)
	{
		UE_LOG(LogTemp, Error, TEXT("[TeleportDebug] PushFailed LayerSubsystem is null"));
		return;
	}

	UShooterTeleportLayer* TeleportLayer = CreateWidget<UShooterTeleportLayer>(
		PlayerController,
		TeleportLayerWidgetClass);
	if (!TeleportLayer)
	{
		UE_LOG(LogTemp, Error, TEXT("[TeleportDebug] PushFailed CreateWidget returned null"));
		return;
	}
	TeleportLayerWidgetInstance = TeleportLayer;
	TeleportLayerHandle = LayerSubsystem->PushWidget(
		UILayerTags::Backdrop(),
		TeleportLayer,
		FirstPersonInputModeTags::UI(),
		this,
		EUILayerFocusTarget::None,
		false,
		false);
	if (!TeleportLayerHandle.IsValid())
	{
		TeleportLayerWidgetInstance = nullptr;
		UE_LOG(LogTemp, Error, TEXT("[TeleportDebug] PushFailed UILayer PushWidget returned invalid handle"));
		return;
	}
	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("[TeleportDebug] PushSuccess Layer=%s Handle=%d"),
		*GetNameSafe(TeleportLayer),
		TeleportLayerHandle.Id);

	TeleportLayer->StartTeleportAnimation();
}

void AShooterCharacter::PopTeleportLayer()
{
	if (!TeleportLayerHandle.IsValid())
	{
		return;
	}

	APlayerController* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	if (ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr)
	{
		LayerSubsystem->PopLayer(TeleportLayerHandle);
	}

	TeleportLayerHandle.Reset();
	TeleportLayerWidgetInstance = nullptr;
}

void AShooterCharacter::PushReflectionBarrierWidget()
{
	if (ReflectionBarrierLayerHandle.IsValid() || !ReflectionBarrierWidgetClass)
	{
		return;
	}

	APlayerController* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr;
	if (!LayerSubsystem)
	{
		return;
	}

	UShooterReflectionBarrier* BarrierWidget = CreateWidget<UShooterReflectionBarrier>(
		PlayerController,
		ReflectionBarrierWidgetClass);
	if (!BarrierWidget)
	{
		return;
	}
	ReflectionBarrierWidgetInstance = BarrierWidget;

	ReflectionBarrierLayerHandle = LayerSubsystem->PushWidget(
		UILayerTags::Backdrop(),
		BarrierWidget,
		FirstPersonInputModeTags::UI(),
		this,
		EUILayerFocusTarget::None,
		false,
		false);
	if (!ReflectionBarrierLayerHandle.IsValid())
	{
		ReflectionBarrierWidgetInstance = nullptr;
		return;
	}

	if (bHasPendingReflectionVisual)
	{
		ReflectionBarrierWidgetInstance->PlayHitRipple(PendingReflectionVisualOrigin);
		bHasPendingReflectionVisual = false;
	}
}

void AShooterCharacter::PopReflectionBarrierWidget()
{
	if (!ReflectionBarrierLayerHandle.IsValid())
	{
		return;
	}

	APlayerController* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	if (ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr)
	{
		LayerSubsystem->PopLayer(ReflectionBarrierLayerHandle);
	}

	ReflectionBarrierLayerHandle.Reset();
	ReflectionBarrierWidgetInstance = nullptr;
	bHasPendingReflectionVisual = false;
}

void AShooterCharacter::NotifyLocalBulletReflected(const FVector& IncomingOrigin)
{
	if (!IsLocallyControlled())
	{
		return;
	}

	if (IsValid(ReflectionBarrierWidgetInstance))
	{
		ReflectionBarrierWidgetInstance->PlayHitRipple(IncomingOrigin);
		return;
	}

	// The cosmetic multicast can arrive before the replicated reflection tag
	// creates the local barrier widget. Preserve the latest hit for that frame.
	PendingReflectionVisualOrigin = IncomingOrigin;
	bHasPendingReflectionVisual = true;
}

void AShooterCharacter::HandleWeaponOverchargeTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	(void)Tag;
	const bool bOverchargeActive = NewCount > 0;
	if (!bOverchargeActive)
	{
		AutoAimViewReceivedAt = -1.0;
	}
	if (IsLocallyControlled())
	{
		if (const APlayerController* PlayerController = Cast<APlayerController>(GetController()))
		{
			if (ULocalPlayer* LocalPlayer = PlayerController->GetLocalPlayer())
			{
				if (ULocalPlayerPostProcessSubsystem* PPSubsystem =
					LocalPlayer->GetSubsystem<ULocalPlayerPostProcessSubsystem>())
				{
					PPSubsystem->SetOverlayEnabled(bOverchargeActive);
				}
				if (ULocalPlayerUISubSystem* UISubsystem = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
				{
					UISubsystem->OnRep_WeaponOverchargeChanged(bOverchargeActive);
				}
			}
		}
	}

	RefreshWeaponOverchargeEmissive(bOverchargeActive);

	BP_OnWeaponOverchargeStateChanged(bOverchargeActive);
	if (!bOverchargeActive && CombatComponent)
	{
		CombatComponent->ResumeHeldFireAfterWeaponOvercharge();
	}
}

void AShooterCharacter::RefreshWeaponOverchargeEmissive(bool bActive)
{
	// 태그는 서버 / 오너 / 시뮬레이티드 프록시 모두에 복제되므로 별도 Multicast RPC 가 필요 없다.
	// 연출은 각 머신이 자기 MID 로 직접 처리한다.
	if (GetNetMode() == NM_DedicatedServer)
	{
		return;
	}

	// 과충전은 주무기( 라이플 ) 전용이라 원거리 무기만 연출 대상이다.
	ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(GetCurrentWeapon());

	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("%s [%s] OverchargeEmissive Active=%d Weapon=%s Role=%d"),
		OutlierNet::GetNetPrefix(this),
		*GetName(),
		bActive ? 1 : 0,
		*GetNameSafe(RangedWeapon),
		static_cast<int32>(GetLocalRole()));

	if (RangedWeapon)
	{
		RangedWeapon->SetOverchargeEmissiveActive(bActive);
	}
}

void AShooterCharacter::HandleStealthSpeedTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	(void)Tag;
	(void)NewCount;
	// 서버와 소유 클라이언트 모두 태그의 시작/종료 시점에 속도를 갱신한다.
	RefreshMovementState();
}

// 쿨타임 감소는 제거 후 재부여로 처리되므로, 다음 틱에도 태그가 없을 때만 실제 재사용 가능으로 본다.
static void QueueShooterSkillReadyAudio(AShooterCharacter* Character, const FGameplayTag& CooldownTag, int32 NewCount)
{
	if (NewCount > 0 || !Character->HasAuthority())
	{
		return;
	}
	const TWeakObjectPtr<AShooterCharacter> WeakCharacter(Character);
	Character->GetWorldTimerManager().SetTimerForNextTick([WeakCharacter, CooldownTag]()
	{
		AShooterCharacter* Shooter = WeakCharacter.Get();
		const UOutlierAbilitySystemComponent* AbilitySystem = Shooter ? Shooter->GetOutlierAbilitySystemComponent() : nullptr;
		if (!AbilitySystem || Shooter->IsDead() || AbilitySystem->HasMatchingGameplayTag(CooldownTag))
		{
			return;
		}
		OutlierAudioFeedback::Owner(Shooter, TEXT("Audio.Context.Player.01.Skill.Ready"));
	});
}

void AShooterCharacter::HandleStealthCooldownTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	QueueShooterSkillReadyAudio(this, Tag, NewCount);
	QueueStealthCooldownUIRefresh();
}

void AShooterCharacter::HandleStealthCooldownEffectAdded(UAbilitySystemComponent* AbilitySystem,
	const FGameplayEffectSpec& EffectSpec, FActiveGameplayEffectHandle EffectHandle)
{
	// 복제 중 기존 효과가 새 효과로 교체돼도 태그 개수는 그대로일 수 있다.
	// 효과 추가도 감지해야 암살자의 일격으로 줄어든 잔여 시간이 오너 HUD에 반영된다.
	if (EffectSpec.Def && EffectSpec.Def->GetGrantedTags().HasTagExact(
		OutlierGameplayTags::Cooldown::Shooter::Stealth()))
	{
		QueueStealthCooldownUIRefresh();
	}
}

void AShooterCharacter::HandleSkillCooldownTimeChanged(const FGameplayTag& CooldownTag)
{
	if (CooldownTag == OutlierGameplayTags::Cooldown::Shooter::BulletReflection()
		|| CooldownTag == OutlierGameplayTags::Cooldown::Shooter::WeaponOvercharge()
		|| CooldownTag == OutlierGameplayTags::Cooldown::Shooter::Stealth()
		|| CooldownTag == OutlierGameplayTags::Cooldown::Shooter::QuantumLeapRetry())
	{
		// 태그 수가 그대로인 시간 변경도 반영한다. 복제 적용이 끝난 최종 상태를 기존 큐로 전달한다.
		QueueStealthCooldownUIRefresh();
	}
}

void AShooterCharacter::QueueStealthCooldownUIRefresh()
{
	if (!IsLocallyControlled() || GetWorldTimerManager().TimerExists(StealthCooldownUIRefreshTimer))
	{
		return;
	}
	// 제거/재부여 중간의 0초로 완료 연출이 켜지지 않도록 최종 상태만 전달한다.
	StealthCooldownUIRefreshTimer = GetWorldTimerManager().SetTimerForNextTick(this,
		&AShooterCharacter::RefreshShooterSuitCooldownUI);
}

void AShooterCharacter::HandleBulletReflectionCooldownTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	QueueShooterSkillReadyAudio(this, Tag, NewCount);
	if (IsLocallyControlled())
	{
		RefreshShooterSuitCooldownUI();
	}
}

void AShooterCharacter::HandleWeaponOverchargeCooldownTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	QueueShooterSkillReadyAudio(this, Tag, NewCount);
	if (IsLocallyControlled())
	{
		RefreshShooterSuitCooldownUI();
	}
}

void AShooterCharacter::RefreshShooterSuitCooldownUI()
{
	if (!IsLocallyControlled() || !OutlierAbilitySystemComponent)
	{
		return;
	}

	AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController());
	if (!ShooterController)
	{
		return;
	}
	ULocalPlayerUISubSystem* UISubsystem = nullptr;
	if (ULocalPlayer* LocalPlayer = ShooterController->GetLocalPlayer())
	{
		UISubsystem = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>();
	}
	const auto ApplyCooldown = [ShooterController, UISubsystem](
		const FGameplayTag& AbilityTag,
		float Remaining)
	{
		// 0초도 전달해야 막대가 다시 점등되고 실제 쿨타임 종료의 회복 연출을 재생할 수 있다.
		if (ShooterController->AbilityUIInstance)
		{
			ShooterController->AbilityUIInstance->ApplyCooldownIfMatches(AbilityTag, Remaining);
		}
		if (UISubsystem)
		{
			UISubsystem->OnAbilityUsed(AbilityTag, Remaining);
		}
	};
	RefreshQuantumLeapChargeUI();
	ApplyCooldown(
		OutlierGameplayTags::Ability::Shooter::BulletReflection(),
		OutlierAbilitySystemComponent->GetShooterBulletReflectionCooldownRemaining());
	ApplyCooldown(
		OutlierGameplayTags::Ability::Shooter::WeaponOvercharge(),
		OutlierAbilitySystemComponent->GetShooterWeaponOverchargeCooldownRemaining());
	ApplyCooldown(
		OutlierGameplayTags::Ability::Shooter::Stealth(),
		OutlierAbilitySystemComponent->GetShooterStealthCooldownRemaining());
}

void AShooterCharacter::HandleUpgradeStateChanged()
{
	RefreshShooterSuitGrantUI();
	RefreshQuantumLeapChargeUI();
}

void AShooterCharacter::HandleQuantumLeapChargesChanged(bool bRecovered)
{
	if (bRecovered && HasAuthority() && !IsDead())
	{
		OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.01.Skill.Ready"));
	}
	RefreshQuantumLeapChargeUI(bRecovered);
}

void AShooterCharacter::RefreshQuantumLeapChargeUI(bool bPlayRecoveryFeedback)
{
	if (!IsLocallyControlled() || !OutlierAbilitySystemComponent)
	{
		return;
	}
	const AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController());
	ULocalPlayer* LocalPlayer = ShooterController ? ShooterController->GetLocalPlayer() : nullptr;
	ULocalPlayerUISubSystem* UI = LocalPlayer ? LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>() : nullptr;
	if (!UI)
	{
		return;
	}

	// 최대치와 잔여 횟수는 같은 서버 상태에서 읽는다. 클라이언트 업그레이드 캐시로 충전을 예측 지급하지 않는다.
	const FOutlierQuantumLeapChargeState& State = OutlierAbilitySystemComponent->GetShooterQuantumLeapChargeState();
	const float Remaining = OutlierAbilitySystemComponent->GetShooterQuantumLeapCooldownRemaining();
	const FGameplayTag AbilityTag = OutlierGameplayTags::Ability::Shooter::QuantumLeap();
	UI->SetShooterAbilityChargeState(AbilityTag, State.CurrentCharges, State.MaxCharges,
		State.RechargeDuration, Remaining, bPlayRecoveryFeedback);
	if (ShooterController->AbilityUIInstance)
	{
		if (UAbilityIconUI* Icon = ShooterController->AbilityUIInstance->GetAbilityIcon(AbilityTag))
		{
			Icon->SetChargePresentation(State.CurrentCharges > 0, State.RechargeDuration, Remaining);
		}
	}
}

bool AShooterCharacter::IsShooterSuitAbilityGranted(const FGameplayTag& AbilityTag) const
{
	// 발동 게이트와 같은 규칙을 쓰되, 근거 태그는 ASC 대신 업그레이드 캐시에서 읽는다.
	// 캐시는 복제된 노드 목록으로 클라에서 직접 계산되므로 서버 투영 GE 가 도착했는지와 무관하다.
	return OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->IsShooterSuitAbilityGranted(
			AbilityTag,
			UpgradeComponent && UpgradeComponent->HasUpgradeTag(AbilityTag));
}

void AShooterCharacter::RefreshShooterSuitGrantUI()
{
	if (!IsLocallyControlled())
	{
		return;
	}

	AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController());
	if (!ShooterController)
	{
		return;
	}

	// 이벤트로 바뀐 것만 반영하지 않고 매번 4개를 전부 다시 계산한다.
	// 기본 제공 능력은 Grant 이벤트가 오지 않고, 폰 교체 전 위젯 상태도 남아 있기 때문이다.
	if (UShooterAbilityUI* AbilityUI = ShooterController->AbilityUIInstance)
	{
		const FGameplayTag AbilityTags[] =
		{
			OutlierGameplayTags::Ability::Shooter::QuantumLeap(),
			OutlierGameplayTags::Ability::Shooter::BulletReflection(),
			OutlierGameplayTags::Ability::Shooter::WeaponOvercharge(),
			OutlierGameplayTags::Ability::Shooter::Stealth(),
		};
		for (const FGameplayTag& AbilityTag : AbilityTags)
		{
			AbilityUI->SetAbilityUnlocked(AbilityTag, IsShooterSuitAbilityGranted(AbilityTag));
		}
	}

	if (!SelectedAbilityTag.IsValid() || IsShooterSuitAbilityGranted(SelectedAbilityTag))
	{
		return;
	}

	// 업그레이드 초기화 등으로 선택 중인 능력의 Grant 가 빠졌다. 기본 제공 능력으로 되돌린다.
	// 기본 제공 능력이 없으면 되돌릴 곳이 없으므로 선택을 그대로 둔다.
	const FGameplayTag DefaultAbilityTag = OutlierAbilitySystemComponent
		? OutlierAbilitySystemComponent->GetDefaultShooterSuitAbilityTag()
		: FGameplayTag();
	if (!DefaultAbilityTag.IsValid())
	{
		return;
	}

	SelectedAbilityTag = DefaultAbilityTag;
	if (ULocalPlayer* LocalPlayer = ShooterController->GetLocalPlayer())
	{
		if (ULocalPlayerUISubSystem* UISubsystem = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
		{
			UISubsystem->OnCurrentAbilityChanged(SelectedAbilityTag);
		}
	}
	RefreshShooterSuitCooldownUI();
}

bool AShooterCharacter::HasAcquiredSuit() const
{
	const AOutlierPlayerState* OutlierPS = GetPlayerState<AOutlierPlayerState>();
	return OutlierPS && OutlierPS->GetAcquiredSuit();
}

void AShooterCharacter::RefreshShooterAmmoUI()
{
	if (!IsLocallyControlled())
	{
		return;
	}

	const AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController());
	ULocalPlayer* LocalPlayer = ShooterController ? ShooterController->GetLocalPlayer() : nullptr;
	ULocalPlayerUISubSystem* UISubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>()
		: nullptr;
	if (!UISubsystem)
	{
		return;
	}

	const bool bSuitAcquired = HasAcquiredSuit();
	const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(CurrentWeapon);
	const bool bShowAmmo = bSuitAcquired && RangedWeapon != nullptr;
	const bool bShowMeleeInfiniteAmmo = bSuitAcquired
		&& CurrentWeapon
		&& CurrentWeapon->GetWeaponType() == EWeaponType::Melee;
	UISubsystem->OnRep_InfiniteAmmoDisplayChanged(bShowMeleeInfiniteAmmo);
	UISubsystem->OnRep_AmmoCountChanged(
		bShowAmmo ? RangedWeapon->GetCurrentAmmo() : 0,
		bShowAmmo ? RangedWeapon->GetMagazineSize() : 0);
}

void AShooterCharacter::RefreshShooterSuitUI()
{
	if (!IsLocallyControlled())
	{
		return;
	}

	// 선택 능력 보정이 아래 OnCurrentAbilityChanged 보다, 해금이 쿨타임 투영( 잠긴 아이콘은 거부 )보다 먼저여야 한다.
	RefreshShooterSuitGrantUI();

	if (AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController()))
	{
		ShooterController->RefreshShooterSuitHUDFromPlayerState();

		if (ULocalPlayerUISubSystem* UISubsystem = ShooterController->GetLocalPlayer()
			? ShooterController->GetLocalPlayer()->GetSubsystem<ULocalPlayerUISubSystem>()
			: nullptr)
		{
			UISubsystem->OnCurrentAbilityChanged(SelectedAbilityTag);

			// 캐릭터가 교체되면 이전 캐릭터의 과충전 해제 신호가 오지 않을 수 있어 현재 태그로 다시 맞춘다.
			UISubsystem->OnRep_WeaponOverchargeChanged(
				OutlierAbilitySystemComponent
				&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(
					OutlierGameplayTags::State::WeaponOvercharged()));
		}
	}

	RefreshShooterAmmoUI();
	RefreshShooterSuitAvailabilityUI();
	RefreshShooterSuitCooldownUI();
}

void AShooterCharacter::RefreshFirstPersonShadowPolicy()
{
	const bool bLocalView = IsLocallyControlled();

	if (USkeletalMeshComponent* ThirdPersonMesh = GetMesh())
	{
		ThirdPersonMesh->SetOwnerNoSee(bLocalView);
		ThirdPersonMesh->SetCastShadow(!bLocalView);
		ThirdPersonMesh->SetCastHiddenShadow(false);
		if (bLocalView || BoneSight.IsPoseRefreshRequested() || bMeleeTracePoseRefreshRequested)
		{
			// 로컬 표시와 서버의 시야·근접 판정은 각각 최신 본을 요구한다.
			// 하나라도 활성 상태면 렌더 여부와 관계없이 같은 TP 포즈를 갱신한다.
			ThirdPersonMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
		}
		else
		{
			// 서버에서도 이동 애니메이션을 진행해야 시야 밖 플레이어의 발소리 Notify가 청각 단서를 보고한다.
			// 최신 본이 필요 없는 평상시에는 포즈만 진행한다. 시야/근접 요청이 끝나도 이 정책으로 복귀한다.
			ThirdPersonMesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPose;
		}
	}

	if (FirstPersonMesh)
	{
		FirstPersonMesh->SetOnlyOwnerSee(true);
		FirstPersonMesh->SetCastShadow(false);
		FirstPersonMesh->SetCastHiddenShadow(false);
	}

	if (ShadowMesh)
	{
		USkeletalMeshComponent* ThirdPersonMesh = GetMesh();
		if (ThirdPersonMesh)
		{
			if (!ShadowMesh->GetSkeletalMeshAsset())
			{
				ShadowMesh->SetSkeletalMeshAsset(ThirdPersonMesh->GetSkeletalMeshAsset());
			}
			ShadowMesh->SetLeaderPoseComponent(ThirdPersonMesh);
		}

		ShadowMesh->SetOnlyOwnerSee(false);
		ShadowMesh->SetOwnerNoSee(false);
		ShadowMesh->SetHiddenInGame(true);
		ShadowMesh->SetVisibility(true, true);
		ShadowMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShadowMesh->SetRenderInMainPass(true);
		ShadowMesh->SetRenderInDepthPass(false);
		ShadowMesh->SetCastShadow(bLocalView);
		ShadowMesh->SetCastHiddenShadow(bLocalView);
		ShadowMesh->SetComponentTickEnabled(bLocalView);
	}

	if (AWeaponBase* EquippedWeapon = GetCurrentWeapon())
	{
		EquippedWeapon->RefreshShadowWeaponPresentation();
	}
}

void AShooterCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	// Set up Action Bindings
	UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent);
	UShooterInputConfig* ShooterInputConfig = Cast<UShooterInputConfig>(InputConfig);
	if (!EnhancedInputComponent || !ShooterInputConfig) {
		UE_LOG(LogTemp, Warning, TEXT("EnhancedInputComponent or Shooter InputConfig is Null"));
		return;
	}

	if (ShooterInputConfig->AttackAction)
	{
		EnhancedInputComponent->BindAction(ShooterInputConfig->AttackAction, ETriggerEvent::Canceled,
			this, &AShooterCharacter::HandleAttackInputCanceled);
	}

	// Jumping
	EnhancedInputComponent->BindAction(ShooterInputConfig->JumpAction, ETriggerEvent::Started,   this, &AShooterCharacter::DoJumpStart);
	EnhancedInputComponent->BindAction(ShooterInputConfig->JumpAction, ETriggerEvent::Completed, this, &AShooterCharacter::DoJumpEnd);

	// Switch Weapon
	EnhancedInputComponent->BindAction(ShooterInputConfig->SwitchWeapon1Action, ETriggerEvent::Started,  this, &AShooterCharacter::TrySwitchWeapon1);
	EnhancedInputComponent->BindAction(ShooterInputConfig->SwitchWeapon2Action, ETriggerEvent::Started,  this, &AShooterCharacter::TrySwitchWeapon2);
	EnhancedInputComponent->BindAction(ShooterInputConfig->SwitchWeapon3Action, ETriggerEvent::Started,  this, &AShooterCharacter::TrySwitchWeapon3);
	if (ShooterInputConfig->NextWeaponAction)
	{
		EnhancedInputComponent->BindAction(ShooterInputConfig->NextWeaponAction, ETriggerEvent::Started,
			this, &AShooterCharacter::TryCycleWeapon, true);
	}
	if (ShooterInputConfig->PreviousWeaponAction)
	{
		EnhancedInputComponent->BindAction(ShooterInputConfig->PreviousWeaponAction, ETriggerEvent::Started,
			this, &AShooterCharacter::TryCycleWeapon, false);
	}

	// Sprint
	EnhancedInputComponent->BindAction(ShooterInputConfig->SprintAction,		ETriggerEvent::Started,   this, &AShooterCharacter::HandleSprintPressed);
	EnhancedInputComponent->BindAction(ShooterInputConfig->SprintAction,		ETriggerEvent::Completed, this, &AShooterCharacter::HandleSprintReleased);
	EnhancedInputComponent->BindAction(ShooterInputConfig->SprintAction,		ETriggerEvent::Canceled,  this, &AShooterCharacter::HandleSprintReleased);

	// Crouch
	EnhancedInputComponent->BindAction(ShooterInputConfig->CrouchAction,		ETriggerEvent::Started,   this, &AShooterCharacter::HandleCrouchPressed);
	EnhancedInputComponent->BindAction(ShooterInputConfig->CrouchAction,		ETriggerEvent::Completed, this, &AShooterCharacter::HandleCrouchReleased);
	EnhancedInputComponent->BindAction(ShooterInputConfig->CrouchAction,		ETriggerEvent::Canceled,  this, &AShooterCharacter::HandleCrouchReleased);

	// Lean
	EnhancedInputComponent->BindAction(ShooterInputConfig->LeanAction,			ETriggerEvent::Triggered, this, &AShooterCharacter::TryLean);
	EnhancedInputComponent->BindAction(ShooterInputConfig->LeanAction,			ETriggerEvent::Completed, this, &AShooterCharacter::TryLean);

	// Suit Menu Hold
	EnhancedInputComponent->BindAction(ShooterInputConfig->SuitMenuHoldAction, ETriggerEvent::Started,   this, &AShooterCharacter::TryOpenSuitMenu);
	EnhancedInputComponent->BindAction(ShooterInputConfig->SuitMenuHoldAction, ETriggerEvent::Triggered, this, &AShooterCharacter::TryHandleSuitMenuHover);
	EnhancedInputComponent->BindAction(ShooterInputConfig->SuitMenuHoldAction, ETriggerEvent::Completed, this, &AShooterCharacter::TryCloseSuitMenu);

	// Suit Navigate
	EnhancedInputComponent->BindAction(ShooterInputConfig->SuitNavigateAction, ETriggerEvent::Triggered, this, &AShooterCharacter::UpdateSuitSelection);

	// Suit Use
	EnhancedInputComponent->BindAction(ShooterInputConfig->SuitUseAction,		ETriggerEvent::Started,   this, &AShooterCharacter::TryUseSuit);

	// Reload
	EnhancedInputComponent->BindAction(ShooterInputConfig->ReloadAction,		ETriggerEvent::Started,   this, &AShooterCharacter::TryReload);

	// Aim
	EnhancedInputComponent->BindAction(ShooterInputConfig->AimAction,			ETriggerEvent::Started,   this, &AShooterCharacter::HandleAimPressed);
	EnhancedInputComponent->BindAction(ShooterInputConfig->AimAction,			ETriggerEvent::Completed, this, &AShooterCharacter::HandleAimReleased);
	EnhancedInputComponent->BindAction(ShooterInputConfig->AimAction,			ETriggerEvent::Canceled,  this, &AShooterCharacter::HandleAimReleased);
	BindActionInputReset();
}

void AShooterCharacter::BindActionInputReset()
{
	UnbindSprintSettings();
	if (auto* Previous = ActionInputSubsystem.Get())
	{
		Previous->ControlMappingsRebuiltDelegate.RemoveDynamic(this, &AShooterCharacter::HandleControlMappingsRebuilt);
		Previous->OnPostUserSettingsInitialized.RemoveAll(this);
	}
	ActionInputSubsystem.Reset();
	SprintInputKeys.Reset();
	AimInputKeys.Reset();
	AttackInputKeys.Reset();
	const auto* PlayerController = Cast<APlayerController>(GetController());
	ULocalPlayer* LocalPlayer = PlayerController ? PlayerController->GetLocalPlayer() : nullptr;
	if (!LocalPlayer) return;
	if (auto* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(LocalPlayer))
	{
		ActionInputSubsystem = Subsystem;
		Subsystem->ControlMappingsRebuiltDelegate.AddUniqueDynamic(this, &AShooterCharacter::HandleControlMappingsRebuilt);
		Subsystem->OnPostUserSettingsInitialized.AddUniqueDynamic(this, &AShooterCharacter::HandleSprintSettingsLoaded);
		if (const auto* Config = Cast<UShooterInputConfig>(InputConfig))
		{
			if (Config->SprintAction)
			{
				SprintInputKeys = Subsystem->QueryKeysMappedToAction(Config->SprintAction);
			}
			if (Config->AimAction)
			{
				AimInputKeys = Subsystem->QueryKeysMappedToAction(Config->AimAction);
			}
			if (Config->AttackAction)
			{
				AttackInputKeys = Subsystem->QueryKeysMappedToAction(Config->AttackAction);
			}
		}
	}
	if (auto* Settings = LocalPlayer->GetSubsystem<ULocalPlayerSettingsSubsystem>())
	{
		SprintSettingsSubsystem = Settings;
		Settings->OnSprintInputModeChanged.AddUniqueDynamic(this, &AShooterCharacter::HandleSprintInputModeChanged);
		Settings->OnInputSettingsContextChanged.AddUObject(this, &AShooterCharacter::HandleSprintSettingsContextChanged);
		CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())
			->SetSprintInputMode(Settings->GetSprintInputMode(EOutlierPlayerRole::Shooter));
	}
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->RequireFreshSprintPress();
}

void AShooterCharacter::UnbindSprintSettings()
{
	if (auto* Settings = SprintSettingsSubsystem.Get())
	{
		Settings->OnSprintInputModeChanged.RemoveAll(this);
		Settings->OnInputSettingsContextChanged.RemoveAll(this);
	}
	SprintSettingsSubsystem.Reset();
}

void AShooterCharacter::HandleSprintInputModeChanged(EOutlierPlayerRole SettingsRole, EOutlierSprintInputMode Mode)
{
	if (!IsLocallyControlled() || SettingsRole != EOutlierPlayerRole::Shooter) return;
	auto* Movement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	if (Movement->GetSprintInputMode() == Mode) return;
	Movement->SetSprintInputMode(Mode);
	StopSprintInternal();
	RefreshMovementState();
	// 방식 변경은 Sprint만 초기화한다. 진행 중인 Aim/Fire 입력은 그대로 전달한다.
	if (!HasAuthority()) ServerSetAimState(WantsToAim(), false, Movement->GetActionInputRequest(),
		Movement->GetMovementInputEpoch(), Movement->GetAimInputSwitchId(),
		Movement->IsLiveHoldSprintInput(), Movement->GetFireInputIntent(), EquipActionGeneration);
}

void AShooterCharacter::HandleSprintSettingsContextChanged(EOutlierPlayerRole SettingsRole)
{
	if (!IsLocallyControlled()) return;
	if (const auto* Settings = SprintSettingsSubsystem.Get())
	{
		CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())
			->SetSprintInputMode(Settings->GetSprintInputMode(EOutlierPlayerRole::Shooter));
	}
	ResetActionInput();
}

void AShooterCharacter::HandleSprintSettingsLoaded(const UEnhancedInputUserSettings* Settings)
{
	// 로드 알림의 구독 순서에 기대지 않고 전달된 저장 객체에서 현재 역할 값을 읽는다.
	if (!IsLocallyControlled()) return;
	if (const auto* InputSettings = Cast<UOutlierInputUserSettings>(Settings))
	{
		HandleSprintInputModeChanged(EOutlierPlayerRole::Shooter,
			InputSettings->GetSprintInputMode(EOutlierPlayerRole::Shooter));
	}
}

void AShooterCharacter::NotifySprintKeyPressed(FKey Key)
{
	if (SprintInputKeys.Contains(Key))
	{
		CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->NotifyFreshSprintPress();
	}
}

void AShooterCharacter::NotifyAimKeyEvent(FKey Key, bool bPressed)
{
	if (AimInputKeys.Contains(Key))
	{
		bFreshAimKeyPress = bPressed;
		if (bPressed && !bAimButtonHeld)
		{
			// 입력 이벤트 순서로 교체 전 홀드를 구분한다. Enhanced Input의 Started는 같은 프레임 뒤에 올 수 있다.
			LastEquipAimPress = IssueEquipInputSequence();
		}
	}
}

void AShooterCharacter::NotifyAttackKeyEvent(FKey Key, bool bPressed)
{
	if (AttackInputKeys.Contains(Key))
	{
		bFreshAttackKeyPress = bPressed;
	}
}

void AShooterCharacter::HandleControlMappingsRebuilt()
{
	const auto* Config = Cast<UShooterInputConfig>(InputConfig);
	const auto* Subsystem = ActionInputSubsystem.Get();
	if (!IsLocallyControlled() || !Config || !Subsystem) return;
	SprintInputKeys = Config->SprintAction ? Subsystem->QueryKeysMappedToAction(Config->SprintAction) : TArray<FKey>();
	const bool bMissingSprint = Config->SprintAction && Subsystem->QueryKeysMappedToAction(Config->SprintAction).IsEmpty();
	AimInputKeys = Config->AimAction ? Subsystem->QueryKeysMappedToAction(Config->AimAction) : TArray<FKey>();
	bFreshAimKeyPress = false;
	const bool bMissingAim = Config->AimAction && AimInputKeys.IsEmpty();
	AttackInputKeys = Config->AttackAction ? Subsystem->QueryKeysMappedToAction(Config->AttackAction) : TArray<FKey>();
	const bool bMissingAttack = Config->AttackAction && AttackInputKeys.IsEmpty();
	if (!bMissingSprint && !bMissingAim && !bMissingAttack) return;
	// 일반 Release와 컨텍스트 종료를 구분한다. 키 재설정으로 액션이 계속 유효하면 의도는 유지한다.
	auto* Movement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	if (bMissingAttack && CombatComponent)
	{
		// 컨텍스트 종료는 일반 Release와 다르다. 예약 첫 발까지 폐기한 뒤 홀드를 내린다.
		ResetEquipFireInput();
		CombatComponent->CancelPendingSprintExitFire();
		HandleAttackInputCanceled();
	}
	Movement->CancelActionInput(bMissingSprint, bMissingAim);
	if (bMissingSprint)
	{
		Movement->RequireFreshSprintPress();
		StopSprintInternal();
	}
	if (bMissingAim)
	{
		ReleaseEquipAimInput();
		StopAimInternal();
	}
	RefreshActionIntentsAfterEquip();
	if (!HasAuthority()) ServerSetAimState(WantsToAim(), Movement->GetSprintInputIntent(),
		Movement->GetActionInputRequest(), Movement->GetMovementInputEpoch(), Movement->GetAimInputSwitchId(),
		Movement->IsLiveHoldSprintInput(), Movement->GetFireInputIntent(), EquipActionGeneration);
}

void AShooterCharacter::ResetActionInput()
{
	if (!IsLocallyControlled()) return;
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->RequireFreshSprintPress();
	const bool bHasEquipFireInput = LocalEquipFire.Request != 0 || IsWeaponEquipInputBlocked();
	ClearInputIntent();
	if (bHasEquipFireInput)
	{
		// 포커스 초기화는 예약과 함께 이전 장착의 Release 대기도 해제한다.
		TryStopAttack();
	}
	StopSprintInternal();
	RefreshActionIntentsAfterEquip();
	auto* Movement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	// 포커스 초기화는 이동이 일시 정지해도 서버에 전달한다. 단순 키 Release에서는 호출하지 않는다.
	const uint32 Request = Movement->RecordActionInput(false);
	if (!HasAuthority()) ServerSetAimState(false, false, Request, Movement->GetMovementInputEpoch(), 0,
		Movement->IsLiveHoldSprintInput(), false, EquipActionGeneration);
}

void AShooterCharacter::OnStartCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnStartCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);

	RefreshMovementState();
}

void AShooterCharacter::OnEndCrouch(float HalfHeightAdjust, float ScaledHalfHeightAdjust)
{
	Super::OnEndCrouch(HalfHeightAdjust, ScaledHalfHeightAdjust);

	RefreshMovementState();
}

void AShooterCharacter::Landed(const FHitResult& Hit)
{
	Super::Landed(Hit);

	// 소유자는 실제 로컬 착지에서 먼저 요청한다. 서버/원격은 같은 공중 체류 키로 확정음을 전달한다.
	if ((HasAuthority() || IsLocallyControlled()) && Hit.bBlockingHit && !IsDead())
	{
		FHitResult SurfaceHit = Hit;
		if (!Hit.PhysMaterial.IsValid())
		{
			FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(ShooterLandingSurface), false, this);
			QueryParams.bReturnPhysicalMaterial = true;
			if (InventoryComponent)
			{
				for (EWeaponSlot Slot : { EWeaponSlot::Primary, EWeaponSlot::Secondary, EWeaponSlot::Melee })
				{
					if (AWeaponBase* Weapon = InventoryComponent->GetWeaponInSlot(Slot))
					{
						QueryParams.AddIgnoredActor(Weapon);
					}
				}
			}
			FHitResult MaterialHit;
			const FVector TraceStart = Hit.ImpactPoint + FVector::UpVector * 15.0f;
			if (GetWorld()->LineTraceSingleByChannel(MaterialHit, TraceStart,
				Hit.ImpactPoint - FVector::UpVector * 30.0f, ECC_Visibility, QueryParams)
				&& MaterialHit.GetComponent() == Hit.GetComponent())
			{
				// 보완 Trace가 다른 물체를 맞혀도 원래 착지 판정/위치를 교체하지 않는다.
				SurfaceHit.PhysMaterial = MaterialHit.PhysMaterial;
			}
		}
		const EPhysicalSurface Surface = UPhysicalMaterial::DetermineSurfaceType(SurfaceHit.PhysMaterial.Get());
		const FGameplayTag LandingContext = OutlierAudioFeedback::Tag(TEXT("Audio.Context.Player.01.Movement.Land"));
		if (MovementAudioSubsystem)
		{
			// 착지 사운드와 시각 효과가 같은 표면 후보를 사용한다.
			const auto* Movement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
			MovementAudioSubsystem->PlayMovementSurfaceAudio(this, LandingContext, Surface,
				Hit.ImpactPoint, Movement->GetMovementAudioEventId(true));
		}
		if (HasAuthority())
		{
			MulticastPlayLandingEffects(static_cast<uint8>(Surface), Hit.ImpactPoint, Hit.ImpactNormal, LandingContext);
		}
	}

	if (IsSliding())
	{
		StopSlide(ESlideEndReason::JumpCancel);
	}

	RefreshMovementState();
}

void AShooterCharacter::MulticastPlayLandingEffects_Implementation(uint8 Surface,
	FVector_NetQuantize Location, FVector_NetQuantizeNormal Normal, FGameplayTag Context)
{
	if (GetNetMode() == NM_DedicatedServer || !MovementAudioSubsystem || !MovementVisualSubsystem) return;
	TArray<FGameplayTag> Contexts;
	MovementAudioSubsystem->GetSurfaceContextCandidates(Context, static_cast<EPhysicalSurface>(Surface), Contexts);
	// 이 RPC에는 사운드를 넣지 않아 Relevant 오디오와 Listen 호스트의 중복 재생을 막는다.
	MovementVisualSubsystem->PlayTaggedEffectsAtLocation(Contexts, Location, Normal.Rotation(), FVisualEventSet());
}

void AShooterCharacter::RefreshSlideAudio()
{
	if (!MovementAudioSubsystem || GetNetMode() == NM_DedicatedServer) return;
	// 예측 진입과 RepNotify가 겹쳐도 Subsystem의 emitter+Context 키가 하나의 요청만 유지한다.
	MovementAudioSubsystem->SetLocalEmitterLoop(this,
		OutlierAudioFeedback::Tag(TEXT("Audio.Type.Player")),
		OutlierAudioFeedback::Tag(TEXT("Audio.Context.Player.01.Movement.Sliding")), IsSliding() && !IsDead());
}

void AShooterCharacter::OnMovementModeChanged(EMovementMode  PrevMovementMode, uint8 PreviousCustomMode)
{
	Super::OnMovementModeChanged(PrevMovementMode, PreviousCustomMode);

	if (IsSliding() && GetCharacterMovement()->IsFalling())
	{
		StopSlide(ESlideEndReason::FallCancel);
	}

	if (GetCharacterMovement()->IsFalling())
	{
		if (CombatComponent)
		{
			CombatComponent->SuspendAimInternal();
		}
	}

	RefreshMovementState();
	RefreshCombatState();

	if (!GetCharacterMovement()->IsFalling()
		&& PrevMovementMode == MOVE_Falling
		&& CombatComponent)
	{
		CombatComponent->RestoreAimIfRequested();
	}
}

bool AShooterCharacter::CanJumpInternal_Implementation() const
{
	const auto* JumpMovement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	if (JumpMovement->IsFalling() && JumpCurrentCount == 0 && !bWasJumping
		&& !JumpMovement->IsCoyoteJumpAttempt() && !JumpMovement->HasCoyoteOpportunity())
	{
		return false;
	}
	if (IsSuitTransitionBlocked() || !Super::CanJumpInternal_Implementation())
	{
		return false;
	}
	// 입력 경로뿐 아니라 실제 점프 판정에서 제한해 클라이언트 예측과 서버 이동 처리에 같은 규칙을 적용한다.
	// 슈트 전에도 첫 점프의 누르고 있기 동작은 유지하되, 버튼을 다시 눌러 시작하는 추가 점프는 막는다.
	const bool bContinuingJumpHold = bWasJumping && bPressedJump
		&& JumpKeyHoldTime < GetJumpMaxHoldTime();
	return !IsDead() && (HasAcquiredSuit() || JumpCurrentCount == 0 || bContinuingJumpHold
		|| JumpMovement->IsCoyoteJumpAttempt());
}

void AShooterCharacter::CheckJumpInput(float DeltaTime)
{
	auto* JumpMovement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	// 로컬 예측/서버/보정 재생 모두 같은 이동의 점프 판정 전에 Slide 입력을 소비한다.
	JumpMovement->ApplyMovementInput();
	JumpMovement->PrepareJumpInput(DeltaTime);
	const int32 PreviousJumpCount = JumpCurrentCount;
	const bool bWasOnGround = JumpMovement->IsMovingOnGround();
	Super::CheckJumpInput(DeltaTime);
	JumpMovement->FinishJumpInput();

	// 입력 예약/실패에는 재생하지 않는다. 보정 재생은 저장 이동 키를 재사용하므로 같은 소리를 반복하지 않는다.
	// 짧은 Press/Release는 성공 직후 홀드를 종료해 bWasJumping이 false여도 이륙한 점프다.
	if ((HasAuthority() || IsLocallyControlled()) && JumpCurrentCount > PreviousJumpCount && MovementAudioSubsystem)
	{
		const UCapsuleComponent* Capsule = GetCapsuleComponent();
		const FVector FootLocation = Capsule->GetComponentLocation()
			- FVector::UpVector * Capsule->GetScaledCapsuleHalfHeight();
		EPhysicalSurface Surface = SurfaceType_Default;
		// 지상 출발에만 짧게 조회한다. 2단 점프는 표면과 무관한 전용 태그를 사용한다.
		if (bWasOnGround)
		{
			FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(ShooterJumpSurface), false, this);
			QueryParams.bReturnPhysicalMaterial = true;
			if (InventoryComponent)
			{
				for (EWeaponSlot Slot : { EWeaponSlot::Primary, EWeaponSlot::Secondary, EWeaponSlot::Melee })
				{
					if (AWeaponBase* Weapon = InventoryComponent->GetWeaponInSlot(Slot))
					{
						QueryParams.AddIgnoredActor(Weapon);
					}
				}
			}
			FHitResult SurfaceHit;
			if (GetWorld()->LineTraceSingleByChannel(SurfaceHit, FootLocation + FVector::UpVector * 15.0f,
				FootLocation - FVector::UpVector * 80.0f, ECC_Visibility, QueryParams))
			{
				Surface = UPhysicalMaterial::DetermineSurfaceType(SurfaceHit.PhysMaterial.Get());
			}
		}
		const FGameplayTag JumpAudioContext = JumpCurrentCount == 2
			? OutlierAudioFeedback::Tag(TEXT("Audio.Context.Player.01.Movement.DoubleJump"))
			: OutlierAudioFeedback::Tag(TEXT("Audio.Context.Player.01.Movement.Jump"));
		MovementAudioSubsystem->PlayMovementSurfaceAudio(this,
			JumpAudioContext, Surface, FootLocation,
			JumpMovement->GetMovementAudioEventId(false));
	}

	// Jump()는 입력만 예약한다. 엔진이 실제 점프에 성공해 횟수를 1에서 2로 올린 뒤 서버에서만 알린다.
	if (HasAuthority() && PreviousJumpCount == 1 && JumpCurrentCount == 2)
	{
		const UCapsuleComponent* Capsule = GetCapsuleComponent();
		const FVector FootLocation = Capsule->GetComponentLocation()
			- FVector::UpVector * Capsule->GetScaledCapsuleHalfHeight();
		MulticastNotifyThirdPersonDoubleJump(FootLocation);
	}
}

void AShooterCharacter::OnMoveInputUpdated(const FVector2D& MoveValue)
{
  Super::OnMoveInputUpdated(MoveValue);

	if (MovementComponent)
	{
		MovementComponent->RefreshMovementState();
	}
}

void AShooterCharacter::LookInput(const FInputActionValue& Value)
{
	// 사망 후에도 Pawn을 Possess한 채 두므로 시선 회전을 직접 막는다. 새 Pawn은 영향을 받지 않는다.
	if (bIsSuitMenuOpen || IsDead()) return;

	FVector2D LookAxisVector = Value.Get<FVector2D>();
	LookAxisVector *= GetLookSensitivityScale() * GetMouseSensitivity();

	DoAim(LookAxisVector.X, -LookAxisVector.Y);
}

void AShooterCharacter::TryReload()
{
	if (CombatComponent)
	{
		CombatComponent->TryReload();
	}
}

void AShooterCharacter::ServerReload_Implementation()
{
	if (CombatComponent)
	{
		CombatComponent->TryReload();
	}
}

void AShooterCharacter::ServerReloadRequest_Implementation(AWeaponBase* Weapon, uint32 RequestId, uint32 EquipGeneration)
{
	if (CombatComponent) CombatComponent->HandleServerReloadRequest(Weapon, RequestId, EquipGeneration);
}

void AShooterCharacter::ClientReloadResult_Implementation(AWeaponBase* Weapon, uint32 RequestId, uint32 EquipGeneration, bool bAccepted, bool bFinished)
{
	if (CombatComponent) CombatComponent->HandleReloadResult(Weapon, RequestId, EquipGeneration, bAccepted, bFinished);
}

void AShooterCharacter::TrySwitchWeapon1()
{
	if (InventoryComponent)
	{
		InventoryComponent->TrySwitchWeapon1();
	}
}

void AShooterCharacter::TrySwitchWeapon2()
{
	if (InventoryComponent)
	{
		InventoryComponent->TrySwitchWeapon2();
	}
}

void AShooterCharacter::TryCycleWeapon(bool bNext)
{
	if (InventoryComponent)
	{
		InventoryComponent->TryCycleWeapon(bNext);
	}
}

void AShooterCharacter::TrySwitchWeapon3()
{
	if (InventoryComponent)
	{
		InventoryComponent->TrySwitchWeapon3();
	}
}

void AShooterCharacter::SelectWeaponByIndex(int32 SlotIndex)
{
	if (InventoryComponent)
	{
		InventoryComponent->SelectWeaponByIndex(SlotIndex);
	}
}

void AShooterCharacter::HandleAimPressed()
{
	if (CombatComponent)
	{
		CombatComponent->HandleAimPressed();
	}
}

void AShooterCharacter::HandleAimReleased()
{
	if (CombatComponent)
	{
		CombatComponent->HandleAimReleased();
	}
}

void AShooterCharacter::HandleSprintPressed()
{
	// 나중의 Sprint 입력은 대기 Aim을 취소한다. Equip은 기존대로 Sprint 시작을 막는다.
	LastEquipAimPress = 0;
	if (MovementComponent)
	{
		MovementComponent->HandleSprintPressed();
	}
}

void AShooterCharacter::HandleSprintReleased()
{
	if (MovementComponent)
	{
		MovementComponent->HandleSprintReleased();
	}
}

void AShooterCharacter::HandleCrouchPressed()
{
	if (MovementComponent)
	{
		MovementComponent->HandleCrouchPressed();
	}
}

void AShooterCharacter::HandleCrouchReleased()
{
	if (MovementComponent)
	{
		MovementComponent->HandleCrouchReleased();
	}
}

void AShooterCharacter::TryOpenSuitMenu()
{
	if (IsDead())
	{
		return;
	}

	// 슈트를 얻기 전에는 능력 선택 휠 자체를 열지 않는다.
	// MainWidget 게이트와 같은 PlayerState 플래그 하나를 본다.
	if (!HasAcquiredSuit())
	{
		return;
	}

	bIsSuitMenuOpen = true;

	// 마우스 커서 표시
	AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController());
	if (!ShooterController || !ShooterController->AbilityUIInstance)
	{
		return;
	}

	ShooterController->AbilityUIInstance->SetVisibility(ESlateVisibility::Visible);
	ShooterController->AbilityUIInstance->BeginRelativeSelection();
}

void AShooterCharacter::TryHandleSuitMenuHover()
{
	if (!bIsSuitMenuOpen) return;

	AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController());
	if (!ShooterController || !ShooterController->AbilityUIInstance)
	{
		return;
	}

	UShooterAbilityUI* AbilityUI = ShooterController->AbilityUIInstance;
	AbilityUI->TryHovering();

	// 휠을 닫는 한 프레임에만 선택을 계산하면 위젯 Geometry가 사라져 기본 Stealth가 남을 수 있다.
	// 유효한 영역을 가리키는 동안 선택 태그를 보존하되, 매 프레임 UI 선택 이벤트는 방송하지 않는다.
	FGameplayTag HoveredAbilityTag;
	if (AbilityUI->TryGetHoveredAbility(HoveredAbilityTag, false)
		&& HoveredAbilityTag != SelectedAbilityTag)
	{
		SelectedAbilityTag = HoveredAbilityTag;
	}

}

void AShooterCharacter::TryCloseSuitMenu()
{
	if (!bIsSuitMenuOpen)
	{
		return;
	}

	bIsSuitMenuOpen = false;

	// 라디얼 UI 숨김
	// 마우스 커서 숨김

	AShooterPlayerController* ShooterController = Cast<AShooterPlayerController>(GetController());
	if (ShooterController && ShooterController->AbilityUIInstance)
	{
		UShooterAbilityUI* AbilityUI = ShooterController->AbilityUIInstance;
		// Collapsed 이후에는 CachedGeometry를 신뢰할 수 없으므로 반드시 위젯을 숨기기 전에 최종 선택을 확정한다.
		FGameplayTag FinalAbilityTag;
		if (AbilityUI->TryGetHoveredAbility(FinalAbilityTag))
		{
			SelectedAbilityTag = FinalAbilityTag;
		}
		AbilityUI->SetVisibility(ESlateVisibility::Collapsed);
	}
	else if (!ShooterController || !ShooterController->AbilityUIInstance)
	{
		UE_LOG(LogTemp, Error, TEXT("Null: AbilityUIInstance"));
	}
}

void AShooterCharacter::UpdateSuitSelection(const FInputActionValue& Value)
{
	if (!bIsSuitMenuOpen)
	{
		return;
	}

	const FVector2D Input = Value.Get<FVector2D>();

	const float Angle = FMath::Atan2(Input.Y, Input.X);
	//SelectedSuitIndex = ConvertAngleToSuitIndex(Angle); Suit쪽 로직?
}

void AShooterCharacter::TryUseSuit()
{
	if (IsDead() || !SelectedAbilityTag.IsValid())
	{
		return;
	}
	ServerUseSuitAbility(SelectedAbilityTag);
}

void AShooterCharacter::ServerUseSuitAbility_Implementation(FGameplayTag AbilityTag)
{
	if (IsDead() || !AbilityTag.IsValid())
	{
		return;
	}

	// 능력 발동 성공 여부와 관계없이 능력 입력 시 근접 공격부터 취소한다.
	if (CombatComponent)
	{
		CombatComponent->CancelMeleeAttack();
	}

	const bool bCancellingActiveStealth = IsStealthed()
		&& AbilityTag.MatchesTagExact(OutlierGameplayTags::Ability::Shooter::Stealth());
	const bool bActivated = !IsDead()
		&& (!IsShooterSuitUseDisabled() || bCancellingActiveStealth)
		&& OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->TryActivateShooterSuitAbility(AbilityTag);
	if (!bActivated && !IsDead())
	{
		OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.01.Skill.Unavailable"));
	}
}

void AShooterCharacter::TrySlide()
{
	if (MovementComponent)
	{
		MovementComponent->TrySlide();
	}
}

void AShooterCharacter::TryLean(const FInputActionValue& Value)
{
	SetLeanTarget(Value.Get<float>(), true);
}

void AShooterCharacter::StopLean()
{
	SetLeanTarget(0.0f, true);
}

void AShooterCharacter::UpdateSlideCameraEffect(float DeltaSeconds)
{
	if (!IsLocallyControlled())
	{
		return;
	}

	const float InterpSpeed = TargetSlideCameraEffectAlpha > CurrentSlideCameraEffectAlpha
		? SlideCameraEffectInterpInSpeed
		: SlideCameraEffectInterpOutSpeed;

	CurrentSlideCameraEffectAlpha = FMath::FInterpTo(
		CurrentSlideCameraEffectAlpha,
		TargetSlideCameraEffectAlpha,
		DeltaSeconds,
		InterpSpeed
	);

	if (TargetSlideCameraEffectAlpha > KINDA_SMALL_NUMBER)
	{
		SlideCameraEffectElapsedTime += DeltaSeconds;
	}

	const float NormalizedSlideCameraTime = SlideCameraEffectDuration > KINDA_SMALL_NUMBER
		? FMath::Clamp(SlideCameraEffectElapsedTime / SlideCameraEffectDuration, 0.0f, 1.0f)
		: 0.0f;
	const float RollCurveAlpha = SlideCameraRollCurve
		? SlideCameraRollCurve->GetFloatValue(NormalizedSlideCameraTime)
		: 1.0f;

	ActiveSlideCameraRollDegrees = TargetSlideCameraRollDegrees * RollCurveAlpha * CurrentSlideCameraEffectAlpha;

	if (CurrentSlideCameraEffectAlpha <= KINDA_SMALL_NUMBER &&
		TargetSlideCameraEffectAlpha <= KINDA_SMALL_NUMBER)
	{
		SlideCameraEffectElapsedTime = 0.0f;
		SlideCameraEffectDuration = 0.0f;
		TargetSlideCameraRollDegrees = 0.0f;
		ActiveSlideCameraRollDegrees = 0.0f;
	}
}

void AShooterCharacter::OnRep_MovementState()
{
	OnMovementStateChanged.Broadcast(MovementState);
}

void AShooterCharacter::OnRep_ActionLock(EShooterActionLock PreviousLock)
{
	if (!IsLocallyControlled()) return;
	const auto* Movement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	// 늦게 도착한 Slide 잠금/해제가 소유자의 예측 결과를 되돌리지 않게 한다.
	// Reload/Equip 등 다른 서버 잠금은 기존 복제 경로가 계속 담당한다.
	if (ActionLock == EShooterActionLock::Slide && !Movement->IsSlideSimulating())
	{
		ActionLock = PreviousLock == EShooterActionLock::Slide ? EShooterActionLock::None : PreviousLock;
	}
	else if (ActionLock == EShooterActionLock::None && Movement->IsSlideSimulating())
	{
		ActionLock = EShooterActionLock::Slide;
	}
	if (ActionLock == EShooterActionLock::Equip && CombatComponent) CombatComponent->SuspendAimInternal();
	RefreshActionIntentsAfterEquip();
}

void AShooterCharacter::OnRep_CurrentLeanAlpha()
{
	ApplyLeanPresentation();
}

void AShooterCharacter::OnRep_PresentationState()
{
	// 초기 구성 캡처 전에 외형을 바꾸면 fallback 기준까지 덮어쓰므로 BeginPlay에서 적용한다.
	if (HasActorBegunPlay())
	{
		RefreshReplicatedPresentation();
	}
}

void AShooterCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME_CONDITION(AShooterCharacter, MovementState, COND_SkipOwner);
	DOREPLIFETIME(AShooterCharacter, WeaponMode);
	DOREPLIFETIME(AShooterCharacter, CombatState);
	DOREPLIFETIME(AShooterCharacter, ActionLock);
	DOREPLIFETIME_CONDITION(AShooterCharacter, EquipActionGeneration, COND_OwnerOnly);
	DOREPLIFETIME(AShooterCharacter, CurrentLeanAlpha);
	DOREPLIFETIME(AShooterCharacter, WallShotEquipmentRevision);
	DOREPLIFETIME_CONDITION(AShooterCharacter, WallAvoidanceSnapshot, COND_OwnerOnly);
	DOREPLIFETIME(AShooterCharacter, PresentationState);
}

FVector AShooterCharacter::GetBaseLeanViewLocation() const
{
	if (!HasActorBegunPlay())
	{
		return Super::GetPawnViewLocation();
	}

	return GetActorTransform().TransformPosition(BaseFirstPersonViewLocation);
}

FVector AShooterCharacter::GetLeanViewOffsetWorld(float LeanAlpha) const
{
	const float ClampedLeanAlpha = FMath::Clamp(LeanAlpha, -1.0f, 1.0f);
	const float LeanAbs = FMath::Abs(ClampedLeanAlpha);
	if (LeanAbs <= KINDA_SMALL_NUMBER)
	{
		return FVector::ZeroVector;
	}

	const FRotator ViewYawRotation(0.0f, GetControlRotation().Yaw, 0.0f);
	const FVector ViewForward = ViewYawRotation.Vector();
	const FVector ViewRight = FRotationMatrix(ViewYawRotation).GetScaledAxis(EAxis::Y);
	const float EasedLeanAbs = FMath::InterpEaseInOut(0.0f, 1.0f, LeanAbs, 2.0f);

	return
		(ViewRight * ClampedLeanAlpha * LeanCameraSideOffset) -
		(FVector::UpVector * EasedLeanAbs * LeanCameraDownOffset) -
		(ViewForward * EasedLeanAbs * LeanCameraBackwardOffset);
}

FVector AShooterCharacter::GetPawnViewLocation() const
{
	return GetBaseLeanViewLocation() + GetLeanViewOffsetWorld(CurrentLeanAlpha);
}

FTransform AShooterCharacter::GetWallShotViewTransform() const
{
	const FRotator Aim = GetBaseAimRotation();
	return FTransform(FRotator(Aim.Pitch, Aim.Yaw, 0.0f), GetPawnViewLocation());
}

bool AShooterCharacter::TryGetWallShotTransform(FTransform& OutTransform) const
{
	const AWeaponBase* Weapon = GetCurrentWeapon();
	if ((!HasAuthority() && !IsLocallyControlled()) || IsDead() || !IsValid(Weapon)
		|| !Weapon->IsA<ARangedWeaponBase>())
	{
		return false;
	}
	const FTransform View = GetWallShotViewTransform();
	if (View.ContainsNaN()) return false;
	if (WeaponWallAvoidanceState.GetShotBlendAlpha() == 0.0f)
	{
		OutTransform = View;
		return true;
	}
	if (WallAvoidanceWeapon.Get() != Weapon) return false;
	const UProceduralAnimValues* Values = Weapon->GetFirstPersonProceduralValues();
	FTransform Muzzle;
	return Values && WeaponWallShotPose.Evaluate(WeaponWallAvoidanceState, Values->WeaponValues,
		WeaponWallAvoidanceState.AimAlpha, View, Muzzle)
		&& WeaponWallAvoidanceState.ResolveShotTransform(View, Muzzle, OutTransform);
}

void AShooterCharacter::ResetWeaponWallAvoidance(bool bInvalidateEquipment)
{
	// 서버 세대가 먼저 복제됐더라도 무효화할 대상은 이전 캐시가 실제로 사용한 쌍이다.
	// 같은 Actor 재장착 중에는 새 세대가 확인되기 전까지 이 쌍의 지연 보정을 다시 받지 않는다.
	if (bInvalidateEquipment && WallAvoidanceWeapon.IsValid())
	{
		InvalidatedWallWeapon = WallAvoidanceWeapon;
		InvalidatedWallWeaponRevision = CachedWallWeaponRevision;
	}
	// 여러 장착/외형 콜백은 다음 캐시 생성 전까지 하나의 장착 세대로 묶는다.
	if (bInvalidateEquipment && HasAuthority() && !bWallEquipmentInvalidated) ++WallShotEquipmentRevision;
	bWallEquipmentInvalidated = true;
	WeaponWallAvoidanceState.Reset();
	WeaponWallShotPose.Reset();
	WallAvoidanceWeapon.Reset();
	WallPredictionFrames.Reset();
	bHasPendingWallCorrection = false;
	PendingWallAvoidanceSnapshot = FWeaponWallAvoidanceSnapshot();
	NextWallSnapshotTime = 0.0;
}

double AShooterCharacter::GetWallAvoidanceServerTime() const
{
	const UWorld* World = GetWorld();
	if (World)
	{
		const double LocalTime = World->GetTimeSeconds();
		const double SynchronizedTime = World->GetGameState()
			? World->GetGameState()->GetServerWorldTimeSeconds() : LocalTime;
		return HasAuthority() ? SynchronizedTime : FMath::Max(SynchronizedTime, LocalTime + WallPredictionClockOffset);
	}
	return 0.0;
}

void AShooterCharacter::OnRep_WallShotEquipmentRevision()
{
	// 서버 세대 확인은 새 로컬 해제 이벤트가 아니다. 현재 쌍을 무효화하지 않고 캐시만 다시 만든다.
	// 무기 참조와 세대의 RepNotify 순서는 고정되어 있지 않으므로 다음 갱신에서 둘을 확인한다.
	ResetWeaponWallAvoidance(false);
	OnRep_WallAvoidanceSnapshot();
}

void AShooterCharacter::OnRep_WallAvoidanceSnapshot()
{
	if (HasAuthority() || !IsLocallyControlled()) return;
	if (WallAvoidanceSnapshot.Sequence <= LastWallCorrectionSequence) return;
	const double Now = GetWallAvoidanceServerTime();
	if (GetWorld() && FMath::IsFinite(WallAvoidanceSnapshot.ServerTime)
		&& WallAvoidanceSnapshot.ServerTime > Now + 0.05)
	{
		// GameState의 최초 시각 동기화보다 상태가 먼저 도착할 수 있다. 수신 시각은 서버의
		// 현재 시각 하한이므로, 과거 입력 이력도 같은 차이만큼 옮겨 서로 다른 시계를 섞지 않는다.
		const double Shift = WallAvoidanceSnapshot.ServerTime - Now;
		WallPredictionClockOffset = WallAvoidanceSnapshot.ServerTime - GetWorld()->GetTimeSeconds();
		for (FWeaponWallPredictionFrame& Frame : WallPredictionFrames) Frame.ServerTime += Shift;
	}
	PendingWallAvoidanceSnapshot = WallAvoidanceSnapshot;
	bHasPendingWallCorrection = true;
}

void AShooterCharacter::PublishWeaponWallAvoidance()
{
	if (!HasAuthority() || !GetWorld()) return;
	const double Now = GetWallAvoidanceServerTime();
	if (Now < NextWallSnapshotTime) return;
	NextWallSnapshotTime = Now + 0.1;
	const FWeaponWallAvoidanceState& Previous = WallAvoidanceSnapshot.State;
	const bool bEquipmentChanged = WallAvoidanceSnapshot.Weapon != GetCurrentWeapon()
		|| WallAvoidanceSnapshot.EquipmentRevision != WallShotEquipmentRevision;
	const bool bChanged = !FMath::IsNearlyEqual(Previous.AimAlpha, WeaponWallAvoidanceState.AimAlpha, 0.0001f)
		|| !FMath::IsNearlyEqual(Previous.GetShotBlendAlpha(), WeaponWallAvoidanceState.GetShotBlendAlpha(), 0.0001f)
		|| !Previous.ViewModelWallOffsetLoc.Equals(WeaponWallAvoidanceState.ViewModelWallOffsetLoc, 0.0001)
		|| !Previous.ViewModelWallOffsetRot.Equals(WeaponWallAvoidanceState.ViewModelWallOffsetRot, 0.0001);
	// 안정된 일반 사격/ADS는 멈추고, 회피 중에는 잃어버린 상태도 다음 제한 주기에 복구한다.
	if (!bEquipmentChanged && !bChanged && WeaponWallAvoidanceState.GetShotBlendAlpha() == 0.0f) return;
	WallAvoidanceSnapshot.Weapon = GetCurrentWeapon();
	WallAvoidanceSnapshot.EquipmentRevision = WallShotEquipmentRevision;
	++WallAvoidanceSnapshot.Sequence;
	WallAvoidanceSnapshot.ServerTime = Now;
	WallAvoidanceSnapshot.State = WeaponWallAvoidanceState;
}

void AShooterCharacter::ApplyWeaponWallAvoidanceCorrection(const FWeaponValues& Values)
{
	if (!bHasPendingWallCorrection || HasAuthority() || !IsLocallyControlled()) return;
	const FWeaponWallAvoidanceSnapshot& Snapshot = PendingWallAvoidanceSnapshot;
	// 같은 Actor를 재장착해도 과거 세대의 보정은 받지 않는다. 미해결 참조는 다음 갱신까지 기다린다.
	if (!Snapshot.MatchesEquipment(GetCurrentWeapon(), WallShotEquipmentRevision,
		InvalidatedWallWeapon.Get(), InvalidatedWallWeaponRevision))
	{
#if WITH_DEV_AUTOMATION_TESTS
		if (Snapshot.Sequence != LastRejectedWallCorrectionSequence)
		{
			LastRejectedWallCorrectionSequence = Snapshot.Sequence;
			OUTLIER_LOG(Shooter, LogTemp, Display, TEXT("[WallShotCorrectionReject] Reason=EquipmentPair Shooter=%s Sequence=%u Revision=%u SnapshotRevision=%u Current=%s SnapshotWeapon=%s Invalidated=%s InvalidatedRevision=%u"),
				*GetName(), Snapshot.Sequence, WallShotEquipmentRevision, Snapshot.EquipmentRevision,
				*GetNameSafe(GetCurrentWeapon()), *GetNameSafe(Snapshot.Weapon.Get()),
				*GetNameSafe(InvalidatedWallWeapon.Get()), InvalidatedWallWeaponRevision);
		}
#endif
		return;
	}
	if (Snapshot.Sequence <= LastWallCorrectionSequence)
	{
		bHasPendingWallCorrection = false;
		return;
	}
	FWeaponWallAvoidanceState Corrected;
	const double Now = GetWallAvoidanceServerTime();
	if (Snapshot.Reconcile(GetWorld(), this, GetCurrentWeapon(), Values, Now, LastWallCorrectionTime,
		WallPredictionFrames, Corrected))
	{
		const float PredictionAlpha = OUTLIER_LOG_ACTIVE(Shooter, LogTemp, Verbose)
			? WeaponWallAvoidanceState.GetShotBlendAlpha() : 0.0f;
		WeaponWallAvoidanceState = Corrected;
		LastWallCorrectionTime = Snapshot.ServerTime;
		LastWallCorrectionSequence = Snapshot.Sequence;
		bHasPendingWallCorrection = false;
		OUTLIER_LOG(Shooter, LogTemp, Verbose, TEXT("[WallShotCorrection] Shooter=%s Revision=%u Sequence=%u Age=%.3f AlphaError=%.6f ReplayUsesCurrentCollision=1"),
			*GetName(), WallShotEquipmentRevision, Snapshot.Sequence, Now - Snapshot.ServerTime,
			PredictionAlpha - Corrected.GetShotBlendAlpha());
	}
	else
	{
#if WITH_DEV_AUTOMATION_TESTS
		if (Snapshot.Sequence != LastRejectedWallCorrectionSequence)
		{
			LastRejectedWallCorrectionSequence = Snapshot.Sequence;
			OUTLIER_LOG(Shooter, LogTemp, Display, TEXT("[WallShotCorrectionReject] Reason=ReplayWindow Shooter=%s Sequence=%u Revision=%u Now=%.6f ServerTime=%.6f LastAppliedTime=%.6f Frames=%d"),
				*GetName(), Snapshot.Sequence, WallShotEquipmentRevision, Now, Snapshot.ServerTime,
				LastWallCorrectionTime, WallPredictionFrames.Num());
		}
#endif
		if (Now - Snapshot.ServerTime > 0.75) bHasPendingWallCorrection = false;
	}
}

void AShooterCharacter::UpdateWeaponWallAvoidance(float DeltaSeconds)
{
	AWeaponBase* Weapon = GetCurrentWeapon();
	const bool bWeaponChanged = WallAvoidanceWeapon.Get() != Weapon;
	if (bWeaponChanged)
	{
		ResetWeaponWallAvoidance();
		WallAvoidanceWeapon = Weapon;
		CachedWallWeaponRevision = WallShotEquipmentRevision;
	}
	if ((!HasAuthority() && !IsLocallyControlled()) || IsDead() || !IsValid(Weapon)
		|| !Weapon->IsA<ARangedWeaponBase>())
	{
		WeaponWallAvoidanceState.Reset();
		PublishWeaponWallAvoidance();
		return;
	}
	const bool bWallPoseReady = WeaponWallShotPose.TryInitialize(*this, *Weapon, GetWorld()->GetTimeSeconds());
	if (bWeaponChanged)
	{
		if (!bWallPoseReady)
		{
			UE_LOG(LogTemp, Warning, TEXT("[WallShotPose] Shooter=%s Weapon=%s: %s"),
				*GetName(), *GetNameSafe(Weapon), *WeaponWallShotPose.GetDiagnostic());
		}
		bWallEquipmentInvalidated = false;
		// 참조/세대가 서로 다른 순서로 복제되어도 캐시가 준비된 뒤 최신 상태를 다시 확인한다.
		if (!HasAuthority()) OnRep_WallAvoidanceSnapshot();
	}
	const UProceduralAnimValues* Values = Weapon->GetFirstPersonProceduralValues();
	if (!Values && bWeaponChanged)
	{
		UE_LOG(LogTemp, Warning, TEXT("[WallShotPose] Shooter=%s Weapon=%s: missing wall configuration"),
			*GetName(), *GetNameSafe(Weapon));
	}
	const FVector DetectionOrigin = GetBaseLeanViewLocation();
	const FRotator AimRotation = GetBaseAimRotation();
	FWeaponWallClearanceProbe ClearanceProbe;
	if (Values && bWallPoseReady)
	{
		const FTransform View = GetWallShotViewTransform();
		FTransform Muzzle;
		// 서버 사격과 같은 시점 및 캐시를 사용한다. 회피 오프셋을 빼서 해제 판정의 순환을 끊는다.
		if (WeaponWallShotPose.Evaluate({}, Values->WeaponValues, WeaponWallAvoidanceState.AimAlpha, View, Muzzle))
		{
			ClearanceProbe = { View.GetLocation(), Muzzle.GetLocation(), Muzzle.GetUnitAxis(EAxis::X),
				true, !FMath::IsNearlyZero(CurrentLeanAlpha) };
		}
	}
	// 기존 Actor 갱신에서 한 번 예측한 뒤 보정을 소비한다. 사격/AnimBP 조회는 시간을 진행시키지 않는다.
	WeaponWallAvoidanceState.Update(GetWorld(), this, Weapon, DetectionOrigin,
		AimRotation, DeltaSeconds, Values ? &Values->WeaponValues : nullptr, 0.0f, ClearanceProbe);
	if (Values)
	{
		WeaponWallAvoidanceState.UpdateAim(IsAiming(), DeltaSeconds, Values->WeaponValues);
		if (!HasAuthority() && IsLocallyControlled())
		{
			constexpr int32 MaxPredictionFrames = 128;
			if (WallPredictionFrames.Max() < MaxPredictionFrames + 1) WallPredictionFrames.Reserve(MaxPredictionFrames + 1);
			const double Now = GetWallAvoidanceServerTime();
			if (!WallPredictionFrames.IsEmpty() && Now < WallPredictionFrames.Last().ServerTime) WallPredictionFrames.Reset();
			WallPredictionFrames.Add({Now, DeltaSeconds, DetectionOrigin, AimRotation, IsAiming(), ClearanceProbe});
			int32 Expired = 0;
			while (Expired < WallPredictionFrames.Num()
				&& (WallPredictionFrames.Num() - Expired > MaxPredictionFrames || Now - WallPredictionFrames[Expired].ServerTime > 1.0)) ++Expired;
			if (Expired > 0) WallPredictionFrames.RemoveAt(0, Expired, EAllowShrinking::No);
			ApplyWeaponWallAvoidanceCorrection(Values->WeaponValues);
		}
	}
	PublishWeaponWallAvoidance();
}

const FOutlierSightBoneCache& AShooterCharacter::ResolveSightBoneRegistration() const
{
	SightBoneCache.Resolve(GetMesh() ? GetMesh()->GetSkeletalMeshAsset() : nullptr, SightBones);
	return SightBoneCache;
}

UAISense_Sight::EVisibilityResult AShooterCharacter::CanBeSeenFrom(
	const FCanBeSeenFromContext& Context,
	FVector& OutSeenLocation,
	int32& OutNumberOfLoSChecksPerformed,
	int32& OutNumberOfAsyncLosCheckRequested,
	float& OutSightStrength,
	int32* UserData,
	const FOnPendingVisibilityQueryProcessedDelegate* Delegate)
{
	// Shooter의 실제 등록 본에만 머리 예외와 조준 역할을 부여한다. 다른 플레이어 모델은 기존 판정을 유지한다.
	static const FName BodyBones[] = { TEXT("spine_03"), TEXT("pelvis"), TEXT("clavicle_l"), TEXT("clavicle_r") };
	const FOutlierSightBoneRoles Roles{ TEXT("head"), MakeArrayView(BodyBones) };
	return BoneSight.Query(*this, GetMesh(), ResolveSightBoneRegistration(), Context,
		OutSeenLocation, OutNumberOfLoSChecksPerformed, OutNumberOfAsyncLosCheckRequested,
		OutSightStrength, [this] { RefreshFirstPersonShadowPolicy(); }, &Roles);
}

bool AShooterCharacter::GetObservedAimPoints(const AActor* Observer, FOutlierSightObservation& Out) const
{
	if (HasAuthority()) return BoneSight.GetObservation(Observer, GetMesh(), ResolveSightBoneRegistration(), Out);
	Out = FOutlierSightObservation();
	return false;
}

FGameplayTagContainer AShooterCharacter::GetOwnedGameplayTagsForQuery() const
{
	FGameplayTagContainer GameplayTags = Super::GetOwnedGameplayTagsForQuery();
	if (OutlierAbilitySystemComponent)
	{
		FGameplayTagContainer AbilitySystemTags;
		OutlierAbilitySystemComponent->GetOwnedGameplayTags(AbilitySystemTags);
		GameplayTags.AppendTags(AbilitySystemTags);
	}
	return GameplayTags;
}

float AShooterCharacter::GetStealthMovementSpeedMultiplier() const
{
	// 능력 설정은 서버 ASC에만 등록된다. 클라이언트 예측 이동은 직접 읽어 둔 동일 DT를 사용한다.
	const FOutlierShooterSuitAbilityDataRow& StealthConfig = HasAuthority()
		&& OutlierAbilitySystemComponent && OutlierAbilitySystemComponent->IsShooterSuitConfigured()
		? OutlierAbilitySystemComponent->GetShooterSuitConfig().Stealth : ShooterSuitConfig.Stealth;
	return 1.0f + StealthConfig.MovementSpeedBonusPercent / 100.0f;
}

bool AShooterCharacter::IsStealthed() const
{
	return OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed());
}

void AShooterCharacter::EquipWeapon(AWeaponBase* Weapon)
{
	if (InventoryComponent)
	{
		InventoryComponent->HandleEquipWeapon(Weapon, GetActiveWeaponPickupRequest());
	}
}

void AShooterCharacter::CaptureInitialPresentation()
{
	if (bInitialPresentationCaptured)
	{
		return;
	}
	bInitialPresentationCaptured = true;
	if (USkeletalMeshComponent* Mesh1P = GetFirstPersonMesh())
	{
		InitialPresentation.FirstPersonMesh = Mesh1P->GetSkeletalMeshAsset();
		InitialPresentation.FirstPersonAnimClass = Mesh1P->GetAnimClass();
	}
	if (USkeletalMeshComponent* Mesh3P = GetMesh())
	{
		InitialPresentation.ThirdPersonMesh = Mesh3P->GetSkeletalMeshAsset();
		InitialPresentation.ThirdPersonAnimClass = Mesh3P->GetAnimClass();
	}
}

bool AShooterCharacter::ResolvePresentationConfiguration(bool bUseSuitPresentation,
	FShooterPresentationConfiguration& OutConfiguration, FString& OutError,
	USkeletalMesh* LegacyFirstPersonMesh, USkeletalMesh* LegacyThirdPersonMesh) const
{
	OutConfiguration = bUseSuitPresentation ? SuitPresentation : PreSuitPresentation;
	if (OutConfiguration.IsEmpty())
	{
		// 에셋 이전 기간에만 초기 ABP를 사용한다. 일부만 지정된 설정은 보완하지 않는다.
		OutConfiguration = InitialPresentation;
		if (bUseSuitPresentation && (LegacyFirstPersonMesh || LegacyThirdPersonMesh))
		{
			OutConfiguration.FirstPersonMesh = LegacyFirstPersonMesh;
			OutConfiguration.ThirdPersonMesh = LegacyThirdPersonMesh;
		}
	}
	return OutConfiguration.Validate(OutError);
}

bool AShooterCharacter::ApplyPresentationConfiguration(bool bUseSuitPresentation)
{
	CaptureInitialPresentation();
	FShooterPresentationConfiguration Configuration;
	FString Error;
	// 1P와 3P를 모두 검증한 뒤 교체한다. 실패하면 현재 Mesh/ABP와 무기 부착을 유지한다.
	if (!ResolvePresentationConfiguration(bUseSuitPresentation, Configuration, Error,
		PresentationState.LegacyFirstPersonMesh, PresentationState.LegacyThirdPersonMesh))
	{
		UE_LOG(LogTemp, Warning, TEXT("%s rejected %s presentation: %s"),
			*GetName(), bUseSuitPresentation ? TEXT("Suit") : TEXT("PreSuit"), *Error);
		return false;
	}
	if ((bUseSuitPresentation ? SuitPresentation : PreSuitPresentation).IsEmpty())
	{
		UE_LOG(LogTemp, Warning, TEXT("%s %s presentation is unset; using the validated legacy configuration."),
			*GetName(), bUseSuitPresentation ? TEXT("Suit") : TEXT("PreSuit"));
	}
	return ApplyValidatedPresentationConfiguration(Configuration,
		bUseSuitPresentation ? EShooterPresentation::Suit : EShooterPresentation::PreSuit);
}

bool AShooterCharacter::ApplyValidatedPresentationConfiguration(const FShooterPresentationConfiguration& Configuration,
	EShooterPresentation NewPresentation)
{
	USkeletalMeshComponent* Mesh1P = GetFirstPersonMesh();
	USkeletalMeshComponent* Mesh3P = GetMesh();
	if (!Mesh1P || !Mesh3P || !ShadowMesh)
	{
		UE_LOG(LogTemp, Warning, TEXT("%s cannot apply presentation without 1P, 3P and Shadow components."), *GetName());
		return false;
	}

	const bool bPresentationChanged = AppliedPresentation != NewPresentation;
	const bool bAnimationChanged = Mesh1P->GetSkeletalMeshAsset() != Configuration.FirstPersonMesh
		|| Mesh1P->GetAnimClass() != Configuration.FirstPersonAnimClass.Get()
		|| Mesh1P->GetAnimationMode() != EAnimationMode::AnimationBlueprint
		|| Mesh3P->GetSkeletalMeshAsset() != Configuration.ThirdPersonMesh
		|| Mesh3P->GetAnimClass() != Configuration.ThirdPersonAnimClass.Get()
		|| Mesh3P->GetAnimationMode() != EAnimationMode::AnimationBlueprint;
	if (bPresentationChanged || bAnimationChanged)
	{
		// 이전 Skeleton의 종료 콜백이 새 상태를 완료하지 않도록 교체 전에 액션과 연결을 정리한다.
		CancelServerEquipFire();
		CancelServerEquipAim();
		if (CombatComponent)
		{
			CombatComponent->CancelReloadInternal();
			CombatComponent->CancelMeleeAttack();
		}
		if (InventoryComponent)
		{
			InventoryComponent->CancelPendingWeaponSwitch();
		}
		CancelLocalProceduralWeaponSwitch();
		EndActionLock(EShooterActionLock::Equip);
		if (AWeaponBase* Weapon = GetCurrentWeapon())
		{
			Weapon->StopAttack();
		}
		// Linked 목록은 공개 const 조회 API로 읽고, 각 인스턴스의 몽타주만 중단한다.
		for (const USkeletalMeshComponent* Component : { Mesh1P, Mesh3P })
		{
			if (UAnimInstance* Instance = Component->GetAnimInstance())
			{
				Instance->Montage_Stop(0.0f);
			}
			for (UAnimInstance* LinkedInstance : Component->GetLinkedAnimInstances())
			{
				if (LinkedInstance)
				{
					LinkedInstance->Montage_Stop(0.0f);
				}
			}
		}
	}
	// 새 AnimInstance가 생성되는 순간부터 새 상태의 DA를 읽게 한다. 위 검증 실패 시에는 변경하지 않는다.
	AppliedPresentation = NewPresentation;

	const auto ApplyMeshAndAnimation = [](USkeletalMeshComponent* Component,
		USkeletalMesh* MeshAsset, UClass* AnimClass)
	{
		if (Component->GetSkeletalMeshAsset() == MeshAsset && Component->GetAnimClass() == AnimClass
			&& Component->GetAnimationMode() == EAnimationMode::AnimationBlueprint)
		{
			return false;
		}

		// 이전 인스턴스의 델리게이트/포즈를 정리한 뒤 새 Skeleton과 ABP를 초기화한다.
		Component->SetAnimInstanceClass(nullptr);
		Component->SetSkeletalMesh(MeshAsset, true);
		Component->SetAnimInstanceClass(AnimClass);
		return true;
	};

	const bool bFirstPersonChanged = ApplyMeshAndAnimation(Mesh1P,
		Configuration.FirstPersonMesh, Configuration.FirstPersonAnimClass.Get());
	const bool bThirdPersonChanged = ApplyMeshAndAnimation(Mesh3P,
		Configuration.ThirdPersonMesh, Configuration.ThirdPersonAnimClass.Get());
	if (bThirdPersonChanged)
	{
		// Suit 변경 직후 이전 메시의 본 인덱스를 폐기한다. 새 목록 검증은 실제 조회 시 한 번 수행한다.
		SightBoneCache.Invalidate();
	}
	const bool bShadowChanged = ShadowMesh->GetSkeletalMeshAsset() != Configuration.ThirdPersonMesh;
	if (bShadowChanged)
	{
		ShadowMesh->SetLeaderPoseComponent(nullptr);
		ShadowMesh->SetSkeletalMesh(Configuration.ThirdPersonMesh, true);
	}
	ShadowMesh->SetLeaderPoseComponent(Mesh3P);
	RefreshFirstPersonShadowPolicy();
	if (bPresentationChanged || bFirstPersonChanged || bThirdPersonChanged)
	{
		// 같은 무기라도 새 팔 Mesh/ABP의 기준 자세와 소켓으로 다시 계산해야 한다.
		// 클라이언트의 늦은 외형 복제는 이미 받은 서버 장착 세대를 무효화하지 않는다.
		ResetWeaponWallAvoidance(HasAuthority());
		OnPresentationChanged.Broadcast();
		// 같은 Mesh/ABP로 상태만 바뀌어도 캐시는 리셋한다. Linked graph의 독립 인스턴스도 포함한다.
		const auto RefreshAnimation = [](UAnimInstance* Instance)
		{
			if (UShooterFirstPersonAnimInstance* FirstPerson = Cast<UShooterFirstPersonAnimInstance>(Instance))
			{
				FirstPerson->RefreshPresentationState();
			}
			if (UShooterAnimInstance* ThirdPerson = Cast<UShooterAnimInstance>(Instance))
			{
				ThirdPerson->RefreshPresentationState();
			}
		};
		for (const USkeletalMeshComponent* Component : { Mesh1P, Mesh3P })
		{
			RefreshAnimation(Component->GetAnimInstance());
			for (UAnimInstance* LinkedInstance : Component->GetLinkedAnimInstances())
			{
				RefreshAnimation(LinkedInstance);
			}
		}
	}

	// 포즈 연결이 끝난 뒤 기존 소켓 부착과 그림자 무기 표현을 새 Mesh에 맞춘다.
	if (bFirstPersonChanged || bThirdPersonChanged || bShadowChanged)
	{
		if (AWeaponBase* EquippedWeapon = GetCurrentWeapon())
		{
			EquippedWeapon->AttachWeaponMeshesToOwnerMeshes();
			EquippedWeapon->RefreshShadowWeaponPresentation();
		}
	}
	return true;
}

bool AShooterCharacter::ApplySuitMeshes(
	USkeletalMesh* FirstPersonMeshAsset,
	USkeletalMesh* ThirdPersonMeshAsset)
{
	return SetSuitPresentation(true, FirstPersonMeshAsset, ThirdPersonMeshAsset);
}

bool AShooterCharacter::SetSuitPresentation(bool bUseSuitPresentation,
	USkeletalMesh* LegacyFirstPersonMesh, USkeletalMesh* LegacyThirdPersonMesh)
{
	if (!HasAuthority())
	{
		return false;
	}

	CaptureInitialPresentation();
	FShooterPresentationConfiguration Configuration;
	FString Error;
	if (!ResolvePresentationConfiguration(bUseSuitPresentation, Configuration, Error,
		LegacyFirstPersonMesh, LegacyThirdPersonMesh))
	{
		UE_LOG(LogTemp, Warning, TEXT("%s rejected authoritative %s presentation: %s"),
			*GetName(), bUseSuitPresentation ? TEXT("Suit") : TEXT("PreSuit"), *Error);
		return false;
	}
	if (!ApplyValidatedPresentationConfiguration(Configuration,
		bUseSuitPresentation ? EShooterPresentation::Suit : EShooterPresentation::PreSuit))
	{
		return false;
	}

	FShooterPresentationState NewState;
	NewState.Presentation = bUseSuitPresentation ? EShooterPresentation::Suit : EShooterPresentation::PreSuit;
	// 명시된 BP 설정은 Asset 참조를 복제하지 않는다. 레거시 콘텐츠만 호환 Mesh 쌍을 전달한다.
	if (bUseSuitPresentation && SuitPresentation.IsEmpty()
		&& (LegacyFirstPersonMesh || LegacyThirdPersonMesh))
	{
		NewState.bUseLegacyMeshes = true;
		NewState.LegacyFirstPersonMesh = LegacyFirstPersonMesh;
		NewState.LegacyThirdPersonMesh = LegacyThirdPersonMesh;
	}

	const bool bStateChanged = PresentationState.Presentation != NewState.Presentation
		|| PresentationState.bUseLegacyMeshes != NewState.bUseLegacyMeshes
		|| PresentationState.LegacyFirstPersonMesh != NewState.LegacyFirstPersonMesh
		|| PresentationState.LegacyThirdPersonMesh != NewState.LegacyThirdPersonMesh;
	PresentationState = NewState;
	AppliedSuitFirstPersonMesh = bUseSuitPresentation ? Configuration.FirstPersonMesh : nullptr;
	AppliedSuitThirdPersonMesh = bUseSuitPresentation ? Configuration.ThirdPersonMesh : nullptr;
	if ((bUseSuitPresentation ? SuitPresentation : PreSuitPresentation).IsEmpty() && bStateChanged)
	{
		UE_LOG(LogTemp, Warning, TEXT("%s %s presentation is unset; using the validated legacy configuration."),
			*GetName(), bUseSuitPresentation ? TEXT("Suit") : TEXT("PreSuit"));
	}
	if (bStateChanged)
	{
		ForceNetUpdate();
	}
	return true;
}

void AShooterCharacter::RefreshPresentationFromPlayerState()
{
	if (!HasAuthority())
	{
		return;
	}
	if (const AOutlierPlayerState* PS = GetPlayerState<AOutlierPlayerState>())
	{
		SetSuitPresentation(PS->GetAcquiredSuit(), PS->GetSuitFirstPersonMesh(), PS->GetSuitThirdPersonMesh());
	}
}

void AShooterCharacter::RefreshReplicatedPresentation()
{
	if (PresentationState.Presentation == EShooterPresentation::Uninitialized)
	{
		return;
	}
	// 미해결 Asset 참조를 초기 구성으로 대체하지 않는다. 참조가 해결된 RepNotify에서 쌍을 적용한다.
	if (PresentationState.bUseLegacyMeshes
		&& (!PresentationState.LegacyFirstPersonMesh || !PresentationState.LegacyThirdPersonMesh))
	{
		return;
	}
	const bool bUseSuitPresentation = PresentationState.Presentation == EShooterPresentation::Suit;
	if (ApplyPresentationConfiguration(bUseSuitPresentation))
	{
		AppliedSuitFirstPersonMesh = bUseSuitPresentation ? GetFirstPersonMesh()->GetSkeletalMeshAsset() : nullptr;
		AppliedSuitThirdPersonMesh = bUseSuitPresentation ? GetMesh()->GetSkeletalMeshAsset() : nullptr;
		RefreshPresentationWeaponAttachment();
	}
}

void AShooterCharacter::HandlePresentationWeaponChanged(EWeaponType NewWeaponType)
{
	ResetWeaponWallAvoidance();
	(void)NewWeaponType;
	// 교체로 중단된 몽타주의 NotifyEnd가 누락되어도 이전 무기의 애니메이션 반복음은 남기지 않는다.
	if (MovementAudioSubsystem) MovementAudioSubsystem->StopAnimationAudioLoops(this);
	RefreshPresentationWeaponAttachment();
	if (HasAuthority() || IsLocallyControlled()) RefreshActionIntentsAfterEquip();
}

void AShooterCharacter::RefreshPresentationWeaponAttachment()
{
	// 참조 보완을 위한 재부착은 현재 장착 세대를 무효화하지 않는다.
	// 실제 외형/무기 변경은 각 변경 경계에서 이미 벽 상태와 기준 자세를 초기화한다.
	// CurrentWeapon이 외형보다 늦게 도착해도 재부착한다. Owner가 미도착하면 무기의 RepNotify가 보완한다.
	if (AWeaponBase* EquippedWeapon = GetCurrentWeapon())
	{
		EquippedWeapon->AttachWeaponMeshesToOwnerMeshes();
		EquippedWeapon->RefreshShadowWeaponPresentation();
	}
}

float AShooterCharacter::GetAimYawForAnimation() const
{
	return FRotator::NormalizeAxis(GetBaseAimRotation().Yaw - GetActorRotation().Yaw);
}

float AShooterCharacter::GetAimPitchForAnimation() const
{
	return FRotator::NormalizeAxis(GetBaseAimRotation().Pitch);
}

bool AShooterCharacter::CanEnterCombatState(EWeaponMode InWeaponMode, ECombatState NextState) const
{
	return CombatComponent ? CombatComponent->CanEnterCombatState(InWeaponMode, NextState) : false;
}

bool AShooterCharacter::CanAimInCurrentState() const
{
	return CombatComponent ? CombatComponent->CanAimInCurrentState() : false;
}

bool AShooterCharacter::CanReloadInCurrentState() const
{
	return CombatComponent ? CombatComponent->CanReloadInCurrentState() : false;
}

bool AShooterCharacter::CanFireInCurrentState() const
{
	return CombatComponent ? CombatComponent->CanFireInCurrentState() : false;
}

bool AShooterCharacter::CanInteract() const
{
	return !IsDead() && Super::CanInteract();
}

bool AShooterCharacter::CanLean() const
{
	return !IsDead()
		&& !IsWeaponEquipInputBlocked()
		&& !IsSuitTransitionBlocked()
		&& !IsSprinting()
		&& !GetCharacterMovement()->IsFalling()
		&& !IsSliding()
		&& !IsReloading();
}

bool AShooterCharacter::WantsToAim() const
{
	return CombatComponent ? CombatComponent->WantsToAim() : false;
}

bool AShooterCharacter::IsAimInputHeld() const
{
	const APlayerController* PlayerController = Cast<APlayerController>(GetController());
	if (!PlayerController || AimInputKeys.IsEmpty())
	{
		return WantsToAim();
	}

	// 전투 상태가 조준을 잠시 중지해도 매핑된 키를 놓았는지는 따로 확인할 수 있다.
	return AimInputKeys.ContainsByPredicate([PlayerController](const FKey& Key)
	{
		return PlayerController->IsInputKeyDown(Key);
	});
}

bool AShooterCharacter::IsAiming() const
{
	return CombatComponent ? CombatComponent->IsAiming() : false;
}

bool AShooterCharacter::IsSliding() const
{
	return MovementComponent ? MovementComponent->IsSliding() : false;
}

bool AShooterCharacter::IsSprinting() const
{
	return MovementComponent ? MovementComponent->IsSprinting() : false;
}

bool AShooterCharacter::IsSlidingCanceled() const
{
	return MovementComponent ? MovementComponent->IsSlidingCanceled() : false;
}

bool AShooterCharacter::IsReloading() const
{
	return CombatComponent ? CombatComponent->IsReloading() : false;
}

void AShooterCharacter::RefreshWeaponMode()
{
	if (CombatComponent)
	{
		CombatComponent->RefreshWeaponMode();
	}
}

void AShooterCharacter::RefreshCombatState()
{
	if (CombatComponent)
	{
		CombatComponent->RefreshCombatState();
	}
}

void AShooterCharacter::ResolveStateConflicts()
{
	if (CombatComponent)
	{
		CombatComponent->ResolveStateConflicts();
	}
}

void AShooterCharacter::StopSprintInternal()
{
	if (MovementComponent)
	{
		MovementComponent->StopSprintInternal();
	}
}

void AShooterCharacter::StopAimInternal()
{
	if (CombatComponent)
	{
		CombatComponent->StopAimInternal();
	}
}

void AShooterCharacter::BeginReloadInternal()
{
	if (CombatComponent)
	{
		CombatComponent->BeginReloadInternal();
	}
}

void AShooterCharacter::CancelReloadInternal()
{
	if (CombatComponent)
	{
		CombatComponent->CancelReloadInternal();
	}
}

void AShooterCharacter::FinishReloadInternal()
{
	if (CombatComponent)
	{
		CombatComponent->FinishReloadInternal();
	}
}

void AShooterCharacter::HandleReloadCommitNotify()
{
	if (CombatComponent)
	{
		CombatComponent->HandleReloadCommitNotify();
	}
}

void AShooterCharacter::HandleMeleeHitNotify()
{
	if (CombatComponent)
	{
		CombatComponent->HandleMeleeHitNotify();
	}
}

void AShooterCharacter::HandleMeleeTraceBeginNotify()
{
	if (CombatComponent)
	{
		CombatComponent->HandleMeleeTraceBeginNotify();
	}
}

void AShooterCharacter::HandleMeleeTraceTickNotify()
{
	if (CombatComponent)
	{
		CombatComponent->HandleMeleeTraceTickNotify();
	}
}

void AShooterCharacter::HandleMeleeTraceEndNotify()
{
	if (CombatComponent)
	{
		CombatComponent->HandleMeleeTraceEndNotify();
	}
}

void AShooterCharacter::SetMeleeTracePoseRefreshEnabled(bool bEnabled)
{
	if (!HasAuthority() || IsLocallyControlled())
	{
		return;
	}

	// 시야 갱신과 근접 판정은 독립된 요구다. 한쪽 종료가 다른 쪽 포즈 갱신을 끄지 않는다.
	bMeleeTracePoseRefreshRequested = bEnabled;
	RefreshFirstPersonShadowPolicy();
}

void AShooterCharacter::HandleMeleeRecoveryEndNotify()
{
	if (CombatComponent)
	{
		CombatComponent->HandleMeleeRecoveryEndNotify();
	}
}

bool AShooterCharacter::CanStartAction(EShooterActionLock NextLock) const
{
	const bool bCanOverrideSlideLock =
		ActionLock == EShooterActionLock::Slide &&
		(NextLock == EShooterActionLock::Reload || NextLock == EShooterActionLock::Equip);

	return !IsDead()
		&& NextLock != EShooterActionLock::None
		&& !IsSuitTransitionBlocked()
		&& (ActionLock == EShooterActionLock::None || bCanOverrideSlideLock);
}

bool AShooterCharacter::CanBeginWeaponEquip() const
{
	return !IsDead() && !IsSuitTransitionBlocked() && !IsWeaponEquipInputBlocked()
		&& (ActionLock == EShooterActionLock::None || ActionLock == EShooterActionLock::Reload
			|| ActionLock == EShooterActionLock::Slide);
}

bool AShooterCharacter::IsWeaponEquipInputBlocked() const
{
	return bPreparingWeaponEquip || bAwaitingServerEquipCompletion
		|| ActionLock == EShooterActionLock::Equip || IsWeaponSwitchInProgress();
}

void AShooterCharacter::BeginWeaponEquip(uint32 FireRequest, AWeaponBase* TargetWeapon)
{
	// 유효성 검사가 끝난 요청만 진입한다. 세대/잠금을 먼저 바꿔 취소 콜백의 행동 복원을 막는다.
	CancelServerEquipFire();
	CancelServerEquipAim();
	BeginActionLock(EShooterActionLock::Equip);
	MulticastPrepareWeaponEquip(EquipActionGeneration);

	const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(TargetWeapon);
	if (!HasAuthority() || FireRequest == 0)
	{
		return;
	}
	if (!IsValid(CurrentWeapon) || !IsValid(RangedWeapon))
	{
		ClientRejectEquipAim(FireRequest);
		return;
	}

	// 서버가 실제 교체를 수락한 뒤에만 요청을 장착 세대와 목적지 무기에 연결한다.
	const float Lifetime = GetEquipInputRequestLifetime();
	ServerEquipAim = {FireRequest, EquipActionGeneration, GetWorld()->GetTimeSeconds() + Lifetime, TargetWeapon, false};
	ClientAcceptEquipAim(EquipActionGeneration, FireRequest, Lifetime, TargetWeapon);
	if (!RangedWeapon->IsAutomaticFire())
	{
		return;
	}
	ServerEquipFire = {FireRequest, EquipActionGeneration, GetWorld()->GetTimeSeconds() + Lifetime, false};
	ServerEquipFireWeapon = TargetWeapon;
	ClientAcceptEquipFire(EquipActionGeneration, FireRequest, Lifetime);
}

void AShooterCharacter::MulticastPrepareWeaponEquip_Implementation(uint32 Generation)
{
	if (Generation < EquipActionGeneration || IsDead() || IsSuitTransitionBlocked())
	{
		return;
	}
	EquipActionGeneration = Generation;
	LocalEquipFire = {};
	LocalEquipAim = {};
	TGuardValue<bool> PreparingGuard(bPreparingWeaponEquip, true);
	bAwaitingServerEquipCompletion = IsLocallyControlled();
	WeaponActionNotifyContexts.Reset();
	if (CombatComponent) CombatComponent->PrepareForWeaponEquip();
	if (CurrentWeapon) CurrentWeapon->StopAttack();
	StopSlide(ESlideEndReason::ForcedCancel);
	StopSprintInternal();
	auto* ShooterMovement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	ShooterMovement->RequireFreshSprintPress();
	ShooterMovement->CancelActionInput(true, true);
	ShooterMovement->RecordFireInput(false);
	TargetLeanAlpha = CurrentLeanAlpha = PresentedLeanAlpha = 0.0f;
	GetWorldTimerManager().ClearTimer(LeanUpdateTimerHandle);
	ApplyLeanPresentation();
	UpdateLeanExposureCollision();
	// 이전 행동만 중지한다. 이동/피격 등 다른 시스템의 몽타주와 타이머는 건드리지 않는다.
	for (EShooterMontageAction Action : {EShooterMontageAction::Fire, EShooterMontageAction::Reload,
		EShooterMontageAction::Slide, EShooterMontageAction::MeleeAttack})
	{
		StopFirstPersonMontage(GetActionMontage(Action, true));
		StopThirdPersonMontage(GetActionMontage(Action, false));
	}
}

void AShooterCharacter::ClientFinishWeaponEquip_Implementation(uint32 Generation)
{
	if (Generation != EquipActionGeneration) return;
	bAwaitingServerEquipCompletion = false;
	// None 복제가 중간에 합쳐져도 소유자는 서버 완료를 확실하게 받는다.
	EndActionLock(EShooterActionLock::Equip);
	RefreshActionIntentsAfterEquip();
}

void AShooterCharacter::ResetWeaponEquipForLifecycle()
{
	TGuardValue<bool> PreparingGuard(bPreparingWeaponEquip, true);
	const bool bAuthority = HasAuthority();
	if (InventoryComponent && bAuthority) InventoryComponent->CancelPendingWeaponSwitch();
	const uint32 Generation = EquipActionGeneration + (bAuthority ? 1 : 0);
	// The actor channel is closing on destruction, but local cleanup still runs.
	if (bAuthority && !IsActorBeingDestroyed())
	{
		MulticastCancelWeaponEquip(Generation);
	}
	else
	{
		MulticastCancelWeaponEquip_Implementation(Generation);
	}
}

void AShooterCharacter::MulticastCancelWeaponEquip_Implementation(uint32 Generation)
{
	if (Generation < EquipActionGeneration)
	{
		return;
	}
	TGuardValue<bool> PreparingGuard(bPreparingWeaponEquip, true);
	ResetEquipFireInput();
	ResetLocalEquipAimInput();
	ServerEquipAim = {};
	EquipActionGeneration = Generation;
	bAwaitingServerEquipCompletion = false;
	WeaponActionNotifyContexts.Reset();
	FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::None;
	FirstPersonSwitchLowerAlpha = 0.0f;
	ActiveProceduralSwitchId = 0;
	WeaponAtSwitchStart.Reset();
	WeaponExpectedOnRaise.Reset();
	bProceduralEquipRaiseOnly = false;
	bProceduralEquipExpectedWeaponUnmapped = false;
	// 새 수명은 이전 Equip 완료/Notify를 받지 않는다. 다른 시스템의 잠금은 그대로 둔다.
	EndActionLock(EShooterActionLock::Equip);
}

void AShooterCharacter::BeginActionLock(EShooterActionLock NewLock)
{
	// 새 행동은 이전 달리기 복귀 공격을 취소한다. 잠금 종료 뒤 첫 발이 늦게 튀어나오지 않는다.
	if (NewLock != EShooterActionLock::Slide && CombatComponent) CombatComponent->CancelPendingSprintExitFire();
	ActionLock = NewLock;
	bIsEquipping = (ActionLock == EShooterActionLock::Equip);
	GetWorldTimerManager().ClearTimer(ActionLockTimerHandle);
	if (NewLock == EShooterActionLock::Equip)
	{
		++EquipActionGeneration;
		if (CombatComponent) CombatComponent->SuspendAimInternal();
	}
	RefreshMovementState();
}

void AShooterCharacter::EndActionLock(EShooterActionLock LockToEnd)
{
	if (ActionLock != LockToEnd)
	{
		return;
	}

	ActionLock = EShooterActionLock::None;
	bIsEquipping = false;
	GetWorldTimerManager().ClearTimer(ActionLockTimerHandle);
	RefreshActionIntentsAfterEquip();
}

bool AShooterCharacter::IsWeaponSwitchInProgress() const
{
	return IsLocallyControlled() && FirstPersonSwitchVisualPhase != EFirstPersonWeaponSwitchVisualPhase::None;
}

void AShooterCharacter::RefreshActionIntentsAfterEquip()
{
	RefreshMovementState();
	if (!CombatComponent) return;
	CombatComponent->RefreshWeaponMode();
	// 서버 잠금과 소유자 Raise는 서로 다른 순서로 끝날 수 있다. 마지막으로 끝난 경계가
	// 현재 홀드만 재평가하며, 과거 입력을 다시 주입하거나 새 ADS 명령을 만들지 않는다.
	if (!IsWeaponEquipInputBlocked())
	{
		if (!Cast<ARangedWeaponBase>(CurrentWeapon)) CombatComponent->StopAimInternal();
		CombatComponent->RestoreAimIfRequested();
	}
	RefreshCombatState();
	if (CombatComponent)
	{
		// Equip/행동 잠금이 끝난 뒤 현재 무기만 평가한다. 실제 시작은 이전 행동의
		// 정리 콜백을 벗어난 다음 프레임에 서버에서 수행한다.
		CombatComponent->RequestAutoReloadRecovery();
	}
	TryResolveLocalEquipAim();
	TryResolveLocalEquipFire();
}

void AShooterCharacter::FinishEquipAction(uint32 Generation)
{
	// 이전 교체의 지연 완료가 새 Equip 잠금을 풀지 못하게 한다.
	if (Generation != EquipActionGeneration)
	{
		return;
	}
	if (HasAuthority() && ServerEquipFire.Generation == Generation && ServerEquipFire.Request != 0)
	{
		ServerEquipFire.bCompleted = CurrentWeapon == ServerEquipFireWeapon.Get();
	}
	if (HasAuthority() && ServerEquipAim.Generation == Generation && ServerEquipAim.Request != 0
		&& !ServerEquipAim.bCompleted)
	{
		if (IsValid(CurrentWeapon) && CurrentWeapon == ServerEquipAim.Weapon.Get()
			&& GetWorld()->GetTimeSeconds() < ServerEquipAim.Deadline)
		{
			ServerEquipAim.bCompleted = true;
		}
		else
		{
			CancelServerEquipAim();
		}
	}
	EndActionLock(EShooterActionLock::Equip);
	if (HasAuthority()) ClientFinishWeaponEquip(Generation);
}

bool AShooterCharacter::ApplyDamageInternal(
	float DamageAmount,
	AController* EventInstigator,
	AActor* DamageCauser,
	const FGameplayTag& DamageTag)
{
	return HealthComponent
		&& HealthComponent->ApplyDamage(DamageAmount, EventInstigator, DamageCauser, DamageTag);
}

float AShooterCharacter::ReceiveOutlierDamage(const FOutlierDamageRequest& Request)
{
	if (!HasAuthority() || !CanBeDamaged() || Request.DamageAmount <= 0.0f
		|| OutlierDamage::IsEditorInvulnerable(this))
	{
		return 0.0f;
	}
	const bool bDeveloperInvincible = OutlierDamage::IsDeveloperInvincible(this);
	if (bDeveloperInvincible && !IsDead() && Request.bHasDamageOrigin)
	{
		// 실제 피해량은 0으로 유지하고 기존 UI의 방향 인디케이터만 사용한다.
		ClientShowDamageFeedback(Request.DamageOrigin, 0.0f);
	}
	if (TryReflectIncomingDamage(Request))
	{
		return 0.0f;
	}
	if (bDeveloperInvincible)
	{
		// 피격에 따른 실드 회복 지연은 보존한다. 체력/실드 소비와 피해 기반 스킬 효과는 실행하지 않는다.
		if (HealthComponent && !IsDead())
		{
			HealthComponent->GetHit();
			OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.01.State.Hit"));
		}
		return 0.0f;
	}
	const float DamageAmount = Request.DamageAmount;

	const bool bApplied = ApplyDamageInternal(
		DamageAmount,
		Request.EventInstigator,
		Request.DamageCauser,
		Request.DamageTag);
	if (bApplied)
	{
		OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.01.State.Hit"));
		// 사망 정리가 먼저 끝난 경우에는 해제 버프나 새 쿨타임을 만들지 않는다.
		if (OutlierAbilitySystemComponent && !IsDead())
		{
			OutlierAbilitySystemComponent->NotifyShooterStealthDamage();
		}
		const UOutlierVitalAttributeSet* VitalSet = OutlierAbilitySystemComponent
			? OutlierAbilitySystemComponent->GetSet<UOutlierVitalAttributeSet>()
			: nullptr;
		ClientShowDamageFeedback(Request.DamageOrigin, VitalSet ? VitalSet->GetLastHealthDamage() : 0.0f,
			VitalSet ? VitalSet->GetLastShieldDamage() : 0.0f);
	}

	return bApplied ? DamageAmount : 0.0f;
}

bool AShooterCharacter::TryReflectIncomingDamage(const FOutlierDamageRequest& Request)
{
	if (!OutlierAbilitySystemComponent
		|| !GetWorld()
		|| !OutlierAbilitySystemComponent->HasMatchingGameplayTag(
			OutlierGameplayTags::State::BulletReflecting()))
	{
		return false;
	}
	if (Request.bReflectedDamage)
	{
		return false;
	}
	if (!Request.DamageTag.MatchesTag(OutlierGameplayTags::Damage::Weapon())
		&& !Request.DamageTag.MatchesTagExact(OutlierGameplayTags::Damage::Explosion()))
	{
		return false;
	}

	AActor* DamageSource = ResolveDamageSource(Request.EventInstigator, Request.DamageCauser);
	if (!DamageSource)
	{
		return false;
	}

	const float ReflectionRadius = ShooterSuitConfig.BulletReflection.ReflectionRadius;
	const FVector ReflectionEnd = Request.DamageOrigin;
	if (ReflectionRadius <= 0.0f
		|| FVector::DistSquared(GetActorLocation(), ReflectionEnd) > FMath::Square(ReflectionRadius))
	{
		return false;
	}

	FVector ReflectionStart = Request.HitResult.ImpactPoint;
	if (ReflectionStart.IsNearlyZero())
	{
		ReflectionStart = GetActorLocation();
	}
	if (ReflectionStart.Equals(ReflectionEnd, KINDA_SMALL_NUMBER))
	{
		return false;
	}

	FCollisionQueryParams Params(SCENE_QUERY_STAT(ShooterBulletReflection), false, this);
	if (CurrentWeapon)
	{
		Params.AddIgnoredActor(CurrentWeapon);
	}
	FHitResult ReflectedHit;
	const bool bHit = GetWorld()->LineTraceSingleByChannel(
		ReflectedHit,
		ReflectionStart,
		ReflectionEnd,
		ECC_PhysicsBody,
		Params);
	AActor* ReflectedTarget = bHit ? ReflectedHit.GetActor() : nullptr;
	if (!ReflectedTarget && DamageSource->GetActorLocation().Equals(ReflectionEnd, 100.0f))
	{
		ReflectedTarget = DamageSource;
		ReflectedHit.HitObjectHandle = FActorInstanceHandle(DamageSource);
		ReflectedHit.bBlockingHit = true;
		ReflectedHit.Location = ReflectionEnd;
		ReflectedHit.ImpactPoint = ReflectionEnd;
	}

	if (ReflectedTarget && ReflectedTarget != this)
	{
		FOutlierDamageRequest ReflectedRequest;
		const float ReflectDamageMult = OutlierAbilitySystemComponent
			->GetShooterSuitConfig().BulletReflection.ReflectDamageMult;
		ReflectedRequest.DamageAmount = Request.DamageAmount * ReflectDamageMult;
		ReflectedRequest.DamageTag = Request.DamageTag;
		ReflectedRequest.AdaptationDamageCategory = EOutlierAdaptationDamageCategory::Gun;
		ReflectedRequest.HitResult = ReflectedHit;
		ReflectedRequest.DamageOrigin = ReflectionStart;
		ReflectedRequest.bHasDamageOrigin = true;
		ReflectedRequest.bReflectedDamage = true;
		ReflectedRequest.EventInstigator = GetController();
		ReflectedRequest.DamageCauser = CurrentWeapon ? static_cast<AActor*>(CurrentWeapon) : this;
		OutlierDamage::Apply(ReflectedTarget, ReflectedRequest);
	}
	OutlierAudioFeedback::Owner(this, TEXT("Audio.Context.Player.01.Skill.Reflect.Hit"));
	ClientPlayReflectionRipple(Request.DamageOrigin);

	// 팀과 관계없이 유효한 공격은 중간 충돌체 유무와 관계없이 보호막에서 소거된다.
	return true;
}

void AShooterCharacter::ClientPlayReflectionRipple_Implementation(
	FVector_NetQuantize IncomingOrigin)
{
	NotifyLocalBulletReflected(IncomingOrigin);
}

void AShooterCharacter::HandleWeaponAttackStoppedInternal()
{
	if (CombatComponent)
	{
		CombatComponent->HandleWeaponAttackStopped();
	}
}

void AShooterCharacter::HandleAutoReloadRequested()
{
	if (CombatComponent)
	{
		CombatComponent->HandleAutoReloadRequested();
	}
}

void AShooterCharacter::HandleFireShotAnimation()
{
	UAnimMontage* FirstPersonMontage = GetActionMontage(EShooterMontageAction::Fire, true);
	UAnimMontage* ThirdPersonMontage = GetActionMontage(EShooterMontageAction::Fire, false);

	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("%s %s HandleFireShotAnimation WeaponType=%d FP=%s TP=%s Local=%d Authority=%d"),
		OutlierNet::GetNetPrefix(this),
		*GetName(),
		static_cast<int32>(GetWeaponType()),
		*GetNameSafe(FirstPersonMontage),
		*GetNameSafe(ThirdPersonMontage),
		IsLocallyControlled() ? 1 : 0,
		HasAuthority() ? 1 : 0);

	// 발사 시점의 서버 ADS 상태를 함께 보낸다. 클라이언트의 Aim 복제 도착 순서로 섹션이 달라지지 않게 한다.
	MulticastPlayThirdPersonActionMontage(EShooterMontageAction::Fire, GetWeaponType(), IsAiming());

	if (IsLocallyControlled())
	{
		PlayFirstPersonActionMontage(EShooterMontageAction::Fire, GetWeaponType());
		return;
	}

	ClientPlayFirstPersonActionMontage(EShooterMontageAction::Fire, GetWeaponType(), CurrentWeapon, EquipActionGeneration);
}

void AShooterCharacter::HandleMeleeAttackAnimation()
{
	MulticastPlayThirdPersonActionMontage(EShooterMontageAction::MeleeAttack, GetWeaponType());

	if (IsLocallyControlled())
	{
		PlayFirstPersonActionMontage(EShooterMontageAction::MeleeAttack, GetWeaponType());
		return;
	}

	ClientPlayFirstPersonActionMontage(EShooterMontageAction::MeleeAttack, GetWeaponType(), CurrentWeapon, EquipActionGeneration);
}

void AShooterCharacter::StartLeanUpdate()
{
	if (GetWorldTimerManager().IsTimerActive(LeanUpdateTimerHandle))
	{
		return;
	}

	GetWorldTimerManager().SetTimer(
		LeanUpdateTimerHandle,
		this,
		&AShooterCharacter::UpdateLeanStep,
		1.0f / 60.0f,
		true
	);
}

void AShooterCharacter::SetLeanTarget(float NewLeanAlpha, bool bSendToServer)
{
	if (!FMath::IsFinite(NewLeanAlpha))
	{
		NewLeanAlpha = 0.0f;
	}

	float ClampedLeanAlpha = FMath::Clamp(NewLeanAlpha, -1.0f, 1.0f);
	if (FMath::Abs(ClampedLeanAlpha) <= KINDA_SMALL_NUMBER || !CanLean())
	{
		ClampedLeanAlpha = 0.0f;
	}

	if (FMath::IsNearlyEqual(TargetLeanAlpha, ClampedLeanAlpha, 0.01f))
	{
		return;
	}

	TargetLeanAlpha = ClampedLeanAlpha;
	StartLeanUpdate();

	if (bSendToServer && !HasAuthority())
	{
		ServerSetLeanTarget(ClampedLeanAlpha);
	}
}

float AShooterCharacter::ResolveLeanAlphaForCollision(float DesiredLeanAlpha) const
{
	const FVector TraceStart = GetBaseLeanViewLocation();
	const FVector DesiredOffset = GetLeanViewOffsetWorld(DesiredLeanAlpha);
	if (DesiredOffset.IsNearlyZero() || LeanCollisionRadius <= KINDA_SMALL_NUMBER)
	{
		return DesiredLeanAlpha;
	}

	FHitResult Hit;
	FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(ShooterLeanCamera), false, this);
	QueryParams.AddIgnoredActor(this);
	const bool bHit = GetWorld() && GetWorld()->SweepSingleByChannel(
		Hit,
		TraceStart,
		TraceStart + DesiredOffset,
		FQuat::Identity,
		ECC_Visibility,
		FCollisionShape::MakeSphere(LeanCollisionRadius),
		QueryParams);
	if (!bHit)
	{
		return DesiredLeanAlpha;
	}

	return Hit.bStartPenetrating
		? 0.0f
		: DesiredLeanAlpha * FMath::Clamp(Hit.Time, 0.0f, 1.0f);
}

void AShooterCharacter::ApplyLeanPresentation()
{
	if (!IsLocallyControlled())
	{
		return;
	}

	if (USceneComponent* CameraRoot = GetFirstPersonCameraRoot())
	{
		const FVector LocalLeanOffset = GetActorTransform().InverseTransformVectorNoScale(
			GetCurrentLeanViewOffsetWorld());
		CameraRoot->SetRelativeLocation(BaseFirstPersonCameraRootLocation + LocalLeanOffset);
	}
}

void AShooterCharacter::UpdateLeanExposureCollision()
{
	if (!LeanExposureCollision || !HasAuthority())
	{
		return;
	}

	LeanExposureCollision->SetWorldLocation(GetPawnViewLocation());
	const bool bExposeLeanHead = !IsDead()
		&& FMath::Abs(CurrentLeanAlpha) >= LeanExposureCollisionMinAlpha;
	LeanExposureCollision->SetCollisionEnabled(
		bExposeLeanHead ? ECollisionEnabled::QueryOnly : ECollisionEnabled::NoCollision);
}

void AShooterCharacter::StopLeanUpdateIfSettled()
{
	if (FMath::IsNearlyEqual(CurrentLeanAlpha, TargetLeanAlpha, KINDA_SMALL_NUMBER))
	{
		CurrentLeanAlpha = TargetLeanAlpha;
		if (FMath::IsNearlyZero(TargetLeanAlpha, KINDA_SMALL_NUMBER))
		{
			GetWorldTimerManager().ClearTimer(LeanUpdateTimerHandle);
		}
	}
}

void AShooterCharacter::UpdateLeanStep()
{
	const float DesiredLeanAlpha = FMath::FInterpTo(
		CurrentLeanAlpha,
		TargetLeanAlpha,
		1.0f / 60.0f,
		LeanInterpSpeed);
	CurrentLeanAlpha = ResolveLeanAlphaForCollision(DesiredLeanAlpha);
	ApplyLeanPresentation();
	UpdateLeanExposureCollision();

	if (FirstPersonMesh)
	{
		FirstPersonMesh->SetRelativeLocation(BaseFirstPersonMeshLocation);
		FirstPersonMesh->SetRelativeRotation(BaseFirstPersonMeshRotation);
	}

	StopLeanUpdateIfSettled();
}

void AShooterCharacter::UpdateCameraFOV(float DeltaSeconds)
{
	if (!IsLocallyControlled() || !FirstPersonCamera)
	{
		return;
	}

	const float EffectiveAimAlpha = IsSprinting() ? 0.0f : GetEffectiveFirstPersonAimAlpha();
	float TargetFOV = BaseCameraFOV;
	float FOVInterpSpeed = CameraFOVInterpSpeed;
	if (IsSprinting())
	{
		TargetFOV = SprintCameraFOV;
	}
	else if (EffectiveAimAlpha > KINDA_SMALL_NUMBER)
	{
		TargetFOV = FMath::Lerp(BaseCameraFOV, AimCameraFOV, EffectiveAimAlpha);
		FOVInterpSpeed = TargetFOV < FirstPersonCamera->FieldOfView
			? AimCameraFOVInterpInSpeed
			: AimCameraFOVInterpOutSpeed;
	}
	else if (FirstPersonCamera->FieldOfView < BaseCameraFOV)
	{
		FOVInterpSpeed = AimCameraFOVInterpOutSpeed;
	}

	const float NewFOV = FMath::FInterpTo(
		FirstPersonCamera->FieldOfView,
		TargetFOV,
		DeltaSeconds,
		FOVInterpSpeed
	);
	FirstPersonCamera->SetFieldOfView(NewFOV);
	UpdateAutoAimView();
}

bool AShooterCharacter::IsAutoAimEnabled() const
{
	return !IsDead() && GetWeaponMode() == EWeaponMode::Primary
		&& GetWeaponType() == EWeaponType::Rifle && CurrentWeapon
		&& IsWeaponOvercharged() && OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(
			OutlierGameplayTags::Upgrade::Shooter::WeaponOvercharge::AutoAim());
}

float AShooterCharacter::GetAutoAimDiameterWidthRatio() const
{
	const auto& Config = HasAuthority() && OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->IsShooterSuitConfigured()
		? OutlierAbilitySystemComponent->GetShooterSuitConfig() : ShooterSuitConfig;
	return Config.WeaponOvercharge.AutoAimDiameterWidthRatio;
}

void AShooterCharacter::InitializeAutoAimLocalView(ULocalPlayer* LocalPlayer)
{
	if (UShooterMainWidget* HUD = AutoAimHUD.Get())
	{
		HUD->SetAutoAimPresentation(false);
	}
	AutoAimHUD.Reset();
	AutoAimLocalPlayer = LocalPlayer;
	AutoAimUISubsystem = LocalPlayer ? LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>() : nullptr;
	AutoAimViewSentAt = -1.0;
	bAutoAimWasActive = false;
}

void AShooterCharacter::UpdateAutoAimView()
{
	const bool bActive = IsAutoAimEnabled();
	// HUD가 늦게 생성되거나 교체돼도 캐시된 Subsystem에서 새 인스턴스만 다시 연결한다.
	if (bActive || bAutoAimWasActive)
	{
		if (ULocalPlayerUISubSystem* UI = AutoAimUISubsystem.Get())
		{
			UMainUIBase* MainUI = UI->GetMainUI();
			if (AutoAimHUD.Get() != MainUI)
			{
				if (UShooterMainWidget* PreviousHUD = AutoAimHUD.Get())
				{
					PreviousHUD->SetAutoAimPresentation(false);
				}
				AutoAimHUD = Cast<UShooterMainWidget>(MainUI);
			}
			if (UShooterMainWidget* HUD = AutoAimHUD.Get())
			{
				HUD->SetAutoAimPresentation(bActive);
			}
		}
	}
	if (!bActive)
	{
		bAutoAimWasActive = false;
		AutoAimViewSentAt = -1.0;
		return;
	}
	bAutoAimWasActive = true;
	ULocalPlayer* LocalPlayer = AutoAimLocalPlayer.Get();
	UGameViewportClient* ViewportClient = LocalPlayer ? LocalPlayer->ViewportClient.Get() : nullptr;
	if (!ViewportClient || !ViewportClient->Viewport) return;
	FSceneViewProjectionData Projection;
	if (!LocalPlayer->GetProjectionData(ViewportClient->Viewport, Projection)) return;
	const FIntRect ViewRect = Projection.GetConstrainedViewRect();
	const FIntPoint ViewportSize = ViewportClient->Viewport->GetSizeXY();
	if (ViewRect.Width() <= 0 || ViewportSize.X <= 0 || ViewportSize.Y <= 0) return;

	// 실제 투영 행렬에서 가로 FOV를 복원한다. 검은 여백이 있어도 전체 화면 가로폭 기준 원과 맞춘다.
	const double TanHalfFOV = double(ViewportSize.X) / ViewRect.Width() / Projection.ProjectionMatrix.M[0][0];
	const float HorizontalFOV = FMath::RadiansToDegrees(2.0 * FMath::Atan(TanHalfFOV));
	const float AspectRatio = float(ViewportSize.X) / ViewportSize.Y;
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bChanged = !FMath::IsNearlyEqual(HorizontalFOV, AutoAimHorizontalFOV, 0.01f)
		|| !FMath::IsNearlyEqual(AspectRatio, AutoAimAspectRatio, 0.001f);
	// FOV 보간 중에는 최대 20Hz, 정지 중에는 0.25초 간격으로만 전송한다. 타깃/명중점은 보내지 않는다.
	if (AutoAimViewSentAt < 0.0 || (Now - AutoAimViewSentAt >= 0.05
		&& (bChanged || Now - AutoAimViewSentAt >= 0.25)))
	{
		AutoAimHorizontalFOV = HorizontalFOV;
		AutoAimAspectRatio = AspectRatio;
		AutoAimViewSentAt = Now;
		ServerUpdateAutoAimView(HorizontalFOV, AspectRatio);
	}
}

void AShooterCharacter::ServerUpdateAutoAimView_Implementation(float HorizontalFOV, float AspectRatio)
{
	if (!IsAutoAimEnabled() || !FMath::IsFinite(HorizontalFOV) || !FMath::IsFinite(AspectRatio)
		|| HorizontalFOV < 5.0f || HorizontalFOV > 170.0f || AspectRatio < 0.25f || AspectRatio > 8.0f) return;
	const double Now = GetWorld()->GetTimeSeconds();
	if (AutoAimViewReceivedAt >= 0.0 && Now - AutoAimViewReceivedAt < 0.025) return;
	AutoAimHorizontalFOV = HorizontalFOV;
	AutoAimAspectRatio = AspectRatio;
	AutoAimViewReceivedAt = Now;
}

bool AShooterCharacter::GetAutoAimProjection(float& OutHorizontalFOV, float& OutAspectRatio) const
{
	// 오래된 화면 정보로 넓은 범위의 적을 보정하지 않는다. 미수신 시에는 기존 방향으로 발사한다.
	if (!HasAuthority() || AutoAimViewReceivedAt < 0.0
		|| GetWorld()->GetTimeSeconds() - AutoAimViewReceivedAt > 1.0) return false;
	OutHorizontalFOV = AutoAimHorizontalFOV;
	OutAspectRatio = AutoAimAspectRatio;
	return true;
}

float AShooterCharacter::GetEffectiveFirstPersonAimAlpha() const
{
	if (!IsAiming())
	{
		return 0.0f;
	}

	const USkeletalMeshComponent* Mesh1P = GetFirstPersonMesh();
	const UShooterFirstPersonAnimInstance* FirstPersonAnimInstance = Mesh1P
		? Cast<UShooterFirstPersonAnimInstance>(Mesh1P->GetAnimInstance())
		: nullptr;
	return FirstPersonAnimInstance
		? FMath::Clamp(FirstPersonAnimInstance->GetViewModelAimAlpha(), 0.0f, 1.0f)
		: 1.0f;
}

float AShooterCharacter::GetLookSensitivityScale() const
{
	if (IsReloading())
	{
		return ReloadLookSensitivityScale;
	}

	if (IsAiming())
	{
		return FMath::Lerp(1.0f, AimLookSensitivityScale, GetEffectiveFirstPersonAimAlpha());
	}

	if (IsSprinting())
	{
		return SprintLookSensitivityScale;
	}

	return 1.0f;
}

void AShooterCharacter::Die()
{
	ResetWeaponWallAvoidance();
	if (HealthComponent)
	{
		HealthComponent->Die();
	}
}

void AShooterCharacter::TryStartAttack()
{
	if (IsLocallyControlled())
	{
		const bool bNewReloadPress = bFreshAttackKeyPress && !bAttackButtonHeld;
		bFreshAttackKeyPress = false;
		if (!bAttackButtonHeld)
		{
			bAttackButtonHeld = true;
			LastEquipFirePress = IssueEquipInputSequence();
		}
		if (TryResolveLocalEquipFire())
		{
			return;
		}
		// 장착 예약이 입력을 소유하지 않을 때만 실제 새 Press를 현재 장전에 전달한다.
		if (bNewReloadPress && CombatComponent && CombatComponent->RouteReloadFireInput(LastEquipFirePress, EReloadFireInput::Press))
		{
			return;
		}
	}

	if (CombatComponent)
	{
		CombatComponent->TryStartAttack();
	}
}

void AShooterCharacter::HandleAttackInputReleased()
{
	if (IsLocallyControlled() && bAttackButtonHeld)
	{
		bAttackButtonHeld = false;
		LastEquipFireRelease = IssueEquipInputSequence();
		if (CombatComponent)
		{
			CombatComponent->RouteReloadFireInput(LastEquipFireRelease, EReloadFireInput::Release);
		}
	}
	TryStopAttack();
}

void AShooterCharacter::HandleAttackInputCanceled()
{
	bFreshAttackKeyPress = false;
	if (IsLocallyControlled() && CombatComponent)
	{
		CombatComponent->RouteReloadFireInput(IssueEquipInputSequence(), EReloadFireInput::Cancel);
	}
	HandleAttackInputReleased();
}

void AShooterCharacter::ServerReloadFireInput_Implementation(AWeaponBase* Weapon, uint32 RequestId,
	uint32 EquipGeneration, uint32 InputSequence, EReloadFireInput Input)
{
	if (CombatComponent)
	{
		CombatComponent->HandleReloadFireInput(Weapon, RequestId, EquipGeneration, InputSequence, Input);
	}
}

void AShooterCharacter::ServerStartAttack_Implementation(AWeaponBase* ExpectedWeapon, uint32 EquipGeneration)
{
	if (ExpectedWeapon != CurrentWeapon || EquipGeneration != EquipActionGeneration) return;
	if (CombatComponent)
	{
		CombatComponent->TryStartAttack();
	}
}

void AShooterCharacter::ServerBeginSprintExitFire_Implementation(AWeaponBase* Weapon, uint32 Request, uint32 Epoch)
{
	if (CombatComponent) CombatComponent->BeginSprintExitFire(Weapon, Request, Epoch);
}

void AShooterCharacter::ServerResolveSprintExitFire_Implementation(uint32 Request, uint32 Epoch, bool bFire)
{
	if (CombatComponent) CombatComponent->ResolveSprintExitFire(Request, Epoch, bFire);
}

void AShooterCharacter::TryStopAttack()
{
	if (CombatComponent)
	{
		CombatComponent->TryStopAttack();
	}
}


void AShooterCharacter::ServerStopAttack_Implementation(AWeaponBase* ExpectedWeapon, uint32 EquipGeneration)
{
	if (ExpectedWeapon != CurrentWeapon || EquipGeneration != EquipActionGeneration) return;
	if (CombatComponent)
	{
		CombatComponent->TryStopAttack();
	}
}

void AShooterCharacter::DoJumpStart()
{
	if (MovementComponent)
	{
		MovementComponent->DoJumpStart();
	}
}

void AShooterCharacter::DoJumpEnd()
{
	if (MovementComponent)
	{
		MovementComponent->DoJumpEnd();
	}
}

void AShooterCharacter::BeginSlideCameraEffect(float CameraRollDegrees, float Duration)
{
	if (!IsLocallyControlled())
	{
		return;
	}

	TargetSlideCameraEffectAlpha = 1.0f;
	SlideCameraEffectElapsedTime = 0.0f;
	SlideCameraEffectDuration = FMath::Max(Duration, KINDA_SMALL_NUMBER);
	TargetSlideCameraRollDegrees = CameraRollDegrees;
}

void AShooterCharacter::EndSlideCameraEffect()
{
	if (!IsLocallyControlled())
	{
		return;
	}

	TargetSlideCameraEffectAlpha = 0.0f;
}

void AShooterCharacter::RefreshMovementState()
{
	if (MovementComponent)
	{
		MovementComponent->RefreshMovementState();
	}
}

void AShooterCharacter::SetMovementStateImmediate(EMovementState NewState)
{
	if (MovementComponent)
	{
		MovementComponent->SetMovementStateImmediate(NewState);
	}
}

bool AShooterCharacter::CanStartSlide() const
{
	return MovementComponent ? MovementComponent->CanStartSlide() : false;
}

void AShooterCharacter::StopSlide(ESlideEndReason EndReason)
{
	if (MovementComponent)
	{
		MovementComponent->StopSlide(EndReason);
	}
}

void AShooterCharacter::HandleSlideWallHit(const FHitResult& Hit)
{
	if (MovementComponent)
	{
		MovementComponent->HandleSlideWallHit(Hit);
	}
}

void AShooterCharacter::HandleDeath()
{
	ResetWeaponEquipForLifecycle();
	ResetWeaponWallAvoidance();
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetCoyoteTime();
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())->ResetSlideForLifecycle();
	CancelSuitTransition();
	ClearInputIntent();
	if (InventoryComponent && HasAuthority())
	{
		InventoryComponent->CancelPendingWeaponSwitch();
	}
	StopThirdPersonMontage(GetThirdPersonSwitchMontage());
	FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::None;
	FirstPersonSwitchLowerAlpha = 0.0f;
	ActiveProceduralSwitchId = 0;
	WeaponAtSwitchStart.Reset();
	WeaponExpectedOnRaise.Reset();
	bProceduralEquipRaiseOnly = false;
	ActionLock = EShooterActionLock::None;
	bIsEquipping = false;
	TargetLeanAlpha = 0.0f;
	CurrentLeanAlpha = 0.0f;
	PresentedLeanAlpha = 0.0f;
	if (ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(CurrentWeapon))
	{
		RangedWeapon->CancelLocalRecoilPresentation();
	}

	StopAimInternal();
	CancelReloadInternal();
	StopSprintInternal();
	if (CombatComponent)
	{
		CombatComponent->CancelMeleeAttack();
	}
	TryStopAttack();

	StopJumping();
	GetWorldTimerManager().ClearTimer(ActionLockTimerHandle);
	GetWorldTimerManager().ClearTimer(LeanUpdateTimerHandle);

	if (USceneComponent* CameraRoot = GetFirstPersonCameraRoot())
	{
		CameraRoot->SetRelativeLocation(BaseFirstPersonCameraRootLocation);
		CameraRoot->SetRelativeRotation(BaseFirstPersonCameraRootRotation);
	}
	UpdateLeanExposureCollision();

	if (FirstPersonMesh)
	{
		FirstPersonMesh->SetRelativeLocation(BaseFirstPersonMeshLocation);
		FirstPersonMesh->SetRelativeRotation(BaseFirstPersonMeshRotation);
	}

	if (USceneComponent* ViewModelRoot = GetFirstPersonViewModelRoot())
	{
		ViewModelRoot->SetRelativeLocation(BaseFirstPersonViewModelRootLocation);
		ViewModelRoot->SetRelativeRotation(BaseFirstPersonViewModelRootRotation);
	}

	GetCharacterMovement()->DisableMovement();

	DisableInput(Cast<APlayerController>(GetController()));

	RefreshCombatState();
	RefreshMovementState();
	OnCharacterDeath.Broadcast();
}

void AShooterCharacter::ClearInputIntent()
{
	bFreshAttackKeyPress = false;
	if (IsLocallyControlled() && CombatComponent)
	{
		CombatComponent->RouteReloadFireInput(IssueEquipInputSequence(), EReloadFireInput::Cancel);
	}
	ResetEquipFireInput();
	// 입력 초기화는 이전 홀드만 끝낸다. 진행 중인 교체에는 새 물리 Press를 다시 받을 수 있다.
	ReleaseEquipAimInput();
	auto* Movement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	Movement->RequireFreshSprintPress();
	Movement->CancelActionInput(true, true);
	Movement->RecordFireInput(false);
	if (CombatComponent)
	{
		CombatComponent->ClearInputIntent();
		CombatComponent->SuspendAimInternal();
	}

	if (MovementComponent)
	{
		MovementComponent->ClearInputIntent();
	}
}

void AShooterCharacter::CleanupOwnedWeapons()
{
	if (InventoryComponent)
	{
		InventoryComponent->CleanupOwnedWeapons();
	}
}

FGameplayTag AShooterCharacter::ResolveShooterConditionTag() const
{
	FGameplayTag ConditionTag = TagDrivenUITags::Condition::Shooter::HP();

	if (GetCurShield() > 0.0f)
	{
		ConditionTag = TagDrivenUITags::Condition::Shooter::Shield();
	}

	if (GetCurPartnerShield() > 0.0f)
	{
		ConditionTag = TagDrivenUITags::Condition::Shooter::PartnerShield();
	}

	return ConditionTag;
}

FName AShooterCharacter::ResolveMontageSectionNameForWeapon(EWeaponType WeaponType) const
{
	switch (WeaponType)
	{
	case EWeaponType::Rifle:
		return RifleMontageSectionName;
	case EWeaponType::Pistol:
		return PistolMontageSectionName;
	default:
		return DefaultMontageSectionName;
	}
}

namespace
{
	const TCHAR* GetThirdPersonSwitchWeaponPrefix(EWeaponType WeaponType)
	{
		switch (WeaponType)
		{
		case EWeaponType::Rifle: return TEXT("Rifle");
		case EWeaponType::Pistol: return TEXT("Pistol");
		default: return TEXT("Melee");
		}
	}
}

FName AShooterCharacter::GetThirdPersonSwitchSectionName(EWeaponType WeaponType, FName Phase) const
{
	return FName(*FString::Printf(TEXT("%s_%s"), GetThirdPersonSwitchWeaponPrefix(WeaponType), *Phase.ToString()));
}

FName AShooterCharacter::GetThirdPersonSwitchPairRaiseSectionName(
	EWeaponType PreviousWeaponType, EWeaponType NewWeaponType) const
{
	if (PreviousWeaponType == EWeaponType::Unarmed || NewWeaponType == EWeaponType::Unarmed ||
		PreviousWeaponType == NewWeaponType)
	{
		return NAME_None;
	}
	return FName(*FString::Printf(TEXT("%sTo%s_Raise"),
		GetThirdPersonSwitchWeaponPrefix(PreviousWeaponType),
		GetThirdPersonSwitchWeaponPrefix(NewWeaponType)));
}

void AShooterCharacter::PlayThirdPersonSwitchPhase(EWeaponType WeaponType, FName Phase, FName SectionOverride)
{
	OutlierFirstPickup::FScope Scope(TEXT("ThirdPersonSwitchMontage"), this);
	static const FName LowerPhase(TEXT("Lower"));
	static const FName RaisePhase(TEXT("Raise"));
	UAnimMontage* SwitchMontage = GetThirdPersonSwitchMontage();
	if (!SwitchMontage || (Phase != LowerPhase && Phase != RaisePhase))
	{
		return;
	}

	UAnimInstance* AnimInstance = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	const FName GenericSection = GetThirdPersonSwitchSectionName(WeaponType, Phase);
	const FName Section = SectionOverride != NAME_None && SwitchMontage->IsValidSectionName(SectionOverride)
		? SectionOverride : GenericSection;
	if (!AnimInstance || !SwitchMontage->IsValidSlot(TEXT("UpperBody")) ||
		!SwitchMontage->IsValidSectionName(Section))
	{
		UE_LOG(LogTemp, Warning, TEXT("[TPWeaponSwitch] Invalid montage or section %s Montage=%s"),
			*Section.ToString(), *GetNameSafe(SwitchMontage));
		if (AnimInstance && AnimInstance->Montage_IsActive(SwitchMontage))
		{
			AnimInstance->Montage_Stop(0.1f, SwitchMontage);
		}
		return;
	}

	if (!AnimInstance->Montage_IsPlaying(SwitchMontage))
	{
		if (AnimInstance->Montage_Play(SwitchMontage) <= 0.0f)
		{
			UE_LOG(LogTemp, Warning, TEXT("[TPWeaponSwitch] Could not play %s"),
				*GetNameSafe(SwitchMontage));
			return;
		}
	}

	if (Phase == LowerPhase)
	{
		const FName Lowered = GetThirdPersonSwitchSectionName(WeaponType, TEXT("Lowered"));
		if (!SwitchMontage->IsValidSectionName(Lowered))
		{
			UE_LOG(LogTemp, Warning, TEXT("[TPWeaponSwitch] Missing hold section %s"), *Lowered.ToString());
			AnimInstance->Montage_Stop(0.1f, SwitchMontage);
			return;
		}
		AnimInstance->Montage_SetNextSection(Section, Lowered, SwitchMontage);
		AnimInstance->Montage_SetNextSection(Lowered, Lowered, SwitchMontage);
	}
	else
	{
		AnimInstance->Montage_SetNextSection(Section, NAME_None, SwitchMontage);
	}
	AnimInstance->Montage_JumpToSection(Section, SwitchMontage);
	OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[TPWeaponSwitch] Section=%s WeaponType=%d Montage=%s Position=%.3f"),
		*Section.ToString(), static_cast<int32>(WeaponType), *GetNameSafe(SwitchMontage),
		AnimInstance->Montage_GetPosition(SwitchMontage));
}

void AShooterCharacter::MulticastPlayThirdPersonSwitchPhase_Implementation(EWeaponType WeaponType, FName Phase)
{
	PlayThirdPersonSwitchPhase(WeaponType, Phase);
}

void AShooterCharacter::MulticastPlayThirdPersonSwitchRaise_Implementation(EWeaponType WeaponType, FName SectionName)
{
	PlayThirdPersonSwitchPhase(WeaponType, TEXT("Raise"), SectionName);
}

namespace
{
float GetMontageSectionDurationOrFullLength(const UAnimMontage* Montage, FName SectionName)
{
	if (!Montage)
	{
		return 0.0f;
	}

	if (SectionName == NAME_None)
	{
		return Montage->GetPlayLength();
	}

	const int32 SectionIndex = Montage->GetSectionIndex(SectionName);
	if (SectionIndex == INDEX_NONE)
	{
		return Montage->GetPlayLength();
	}

	return Montage->GetSectionLength(SectionIndex);
}
}

void AShooterCharacter::PlayFirstPersonActionMontage(EShooterMontageAction Action, EWeaponType WeaponType)
{
	if (IsSuitTransitionBlocked()) { return; }
	const bool bUseWeaponSection = Action != EShooterMontageAction::Slide && Action != EShooterMontageAction::MeleeAttack;
	PlayFirstPersonMontageForWeapon(GetActionMontage(Action, true), WeaponType, bUseWeaponSection);
}
FName AShooterCharacter::ResolveThirdPersonFireSectionName(
	const UAnimMontage* Montage, EWeaponType WeaponType, bool bAimingAtShot) const
{
	FName ADSSection = NAME_None;
	if (bAimingAtShot)
	{
		switch (WeaponType)
		{
		case EWeaponType::Rifle: ADSSection = ThirdPersonRifleADSFireSectionName; break;
		case EWeaponType::Pistol: ADSSection = ThirdPersonPistolADSFireSectionName; break;
		default: break;
		}
	}
	// 현재 PreSuit/Suit 몽타주에 ADS 섹션이 있을 때만 사용한다. 미연결 에셋은 기존 일반 발사를 유지한다.
	return Montage && !ADSSection.IsNone() && Montage->IsValidSectionName(ADSSection)
		? ADSSection : ResolveMontageSectionNameForWeapon(WeaponType);
}

void AShooterCharacter::PlayThirdPersonActionMontage(EShooterMontageAction Action, EWeaponType WeaponType, bool bAimingAtShot)
{
	if (IsSuitTransitionBlocked()) { return; }
	const bool bUseWeaponSection = Action != EShooterMontageAction::Slide && Action != EShooterMontageAction::MeleeAttack;
	UAnimMontage* Montage = GetActionMontage(Action, false);
	// ADS 분기는 3P Fire에만 적용한다. Reload/Slide/Melee와 1P의 기존 섹션 선택은 변경하지 않는다.
	const FName SectionOverride = Action == EShooterMontageAction::Fire
		? ResolveThirdPersonFireSectionName(Montage, WeaponType, bAimingAtShot) : NAME_None;
	PlayThirdPersonMontageForWeapon(Montage, WeaponType, bUseWeaponSection, SectionOverride);
}
void AShooterCharacter::PlayFirstPersonMontage(UAnimMontage* Montage)
{
	PlayFirstPersonMontageForWeapon(Montage, GetWeaponType());
}

void AShooterCharacter::PlayFirstPersonMontageForWeapon(UAnimMontage* Montage, EWeaponType WeaponType, bool bUseWeaponSection)
{
	if (!IsLocallyControlled())
	{
		return;
	}
	if (!Montage || !FirstPersonMesh)
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("%s %s PlayFirstPersonMontageForWeapon missing configuration Montage=%s FirstPersonMesh=%s WeaponType=%d"),
			OutlierNet::GetNetPrefix(this),
			*GetName(),
			*GetNameSafe(Montage),
			*GetNameSafe(FirstPersonMesh),
			static_cast<int32>(WeaponType));
		return;
	}

	if (UAnimInstance* FirstPersonAnimInstance = FirstPersonMesh->GetAnimInstance())
	{
		const FName SectionName = bUseWeaponSection ? ResolveMontageSectionNameForWeapon(WeaponType) : NAME_None;
		OUTLIER_LOG(Shooter,
			LogTemp,
			Log,
			TEXT("%s %s PlayFirstPersonMontageForWeapon Montage=%s Section=%s SectionValid=%d UseSection=%d AnimInstance=%s WeaponType=%d"),
			OutlierNet::GetNetPrefix(this),
			*GetName(),
			*GetNameSafe(Montage),
			*SectionName.ToString(),
			(SectionName != NAME_None && Montage->IsValidSectionName(SectionName)) ? 1 : 0,
			bUseWeaponSection ? 1 : 0,
			*GetNameSafe(FirstPersonAnimInstance),
			static_cast<int32>(WeaponType));

		FirstPersonAnimInstance->Montage_Play(
			Montage,
			1.0f,
			EMontagePlayReturnType::MontageLength,
			0.0f,
			false);
		RecordWeaponActionMontage(FirstPersonMesh, Montage);
		if (SectionName != NAME_None && Montage->IsValidSectionName(SectionName))
		{
			FirstPersonAnimInstance->Montage_JumpToSection(SectionName, Montage);
		}
		else if (bUseWeaponSection)
		{
			UE_LOG(
				LogTemp,
				Warning,
				TEXT("%s %s PlayFirstPersonMontageForWeapon no valid section Montage=%s Section=%s"),
				OutlierNet::GetNetPrefix(this),
				*GetName(),
				*GetNameSafe(Montage),
				*SectionName.ToString());
		}
	}
	else
	{
		UE_LOG(
			LogTemp,
			Warning,
			TEXT("%s %s PlayFirstPersonMontageForWeapon missing AnimInstance Mesh=%s Montage=%s"),
			OutlierNet::GetNetPrefix(this),
			*GetName(),
			*GetNameSafe(FirstPersonMesh),
			*GetNameSafe(Montage));
	}
}

void AShooterCharacter::PlayThirdPersonMontage(UAnimMontage* Montage)
{
	PlayThirdPersonMontageForWeapon(Montage, GetWeaponType());
}

void AShooterCharacter::PlayThirdPersonMontageForWeapon(UAnimMontage* Montage, EWeaponType WeaponType, bool bUseWeaponSection, FName SectionOverride)
{
	if (!Montage)
	{
		UE_LOG(LogTemp, Warning, TEXT("%s %s [TPMontage] skipped: montage is null WeaponType=%d Mesh=%s"),
			OutlierNet::GetNetPrefix(this),
			*GetName(),
			static_cast<int32>(WeaponType),
			*GetNameSafe(GetMesh()));
		return;
	}

	if (USkeletalMeshComponent* ThirdPersonMesh = GetMesh())
	{
		if (UAnimInstance* ThirdPersonAnimInstance = ThirdPersonMesh->GetAnimInstance())
		{
			const FName SectionName = !SectionOverride.IsNone() ? SectionOverride
				: (bUseWeaponSection ? ResolveMontageSectionNameForWeapon(WeaponType) : NAME_None);
			const bool bSectionValid = SectionName != NAME_None && Montage->IsValidSectionName(SectionName);
			if ((bUseWeaponSection || !SectionOverride.IsNone()) && !bSectionValid)
			{
				UE_LOG(LogTemp, Warning, TEXT("%s %s [TPMontage] no valid section Montage=%s Section=%s"),
					OutlierNet::GetNetPrefix(this), *GetName(), *GetNameSafe(Montage), *SectionName.ToString());
				return;
			}
			OUTLIER_LOG(Shooter,
				LogTemp,
				Log,
				TEXT("%s %s [TPMontage] Request Montage=%s Length=%.3f SlotUpperBody=%d Section=%s SectionValid=%d UseSection=%d AnimInstance=%s Mesh=%s WeaponType=%d"),
				OutlierNet::GetNetPrefix(this),
				*GetName(),
				*GetNameSafe(Montage),
				Montage->GetPlayLength(),
				Montage->IsValidSlot(FName(TEXT("UpperBody"))) ? 1 : 0,
				*SectionName.ToString(),
				bSectionValid ? 1 : 0,
				bUseWeaponSection ? 1 : 0,
				*GetNameSafe(ThirdPersonAnimInstance),
				*GetNameSafe(ThirdPersonMesh),
				static_cast<int32>(WeaponType));

			const float PlayedLength = ThirdPersonAnimInstance->Montage_Play(
				Montage,
				1.0f,
				EMontagePlayReturnType::MontageLength,
				0.0f,
				false);
			RecordWeaponActionMontage(GetMesh(), Montage);
			OUTLIER_LOG(Shooter,
				LogTemp,
				Log,
				TEXT("%s %s [TPMontage] Montage_Play Result=%.3f IsActive=%d Current=%s"),
				OutlierNet::GetNetPrefix(this),
				*GetName(),
				PlayedLength,
				ThirdPersonAnimInstance->Montage_IsActive(Montage) ? 1 : 0,
				*GetNameSafe(ThirdPersonAnimInstance->GetCurrentActiveMontage()));

			if (SectionName != NAME_None && bSectionValid)
			{
				ThirdPersonAnimInstance->Montage_JumpToSection(SectionName, Montage);
				OUTLIER_LOG(Shooter,
					LogTemp,
					Log,
					TEXT("%s %s [TPMontage] JumpToSection Section=%s Position=%.3f"),
					OutlierNet::GetNetPrefix(this),
					*GetName(),
					*SectionName.ToString(),
					ThirdPersonAnimInstance->Montage_GetPosition(Montage));
			}
		}
		else
		{
			UE_LOG(
				LogTemp,
				Warning,
				TEXT("%s %s [TPMontage] missing AnimInstance Mesh=%s Montage=%s"),
				OutlierNet::GetNetPrefix(this),
				*GetName(),
				*GetNameSafe(ThirdPersonMesh),
				*GetNameSafe(Montage));
		}
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("%s %s [TPMontage] missing ThirdPersonMesh Montage=%s"),
			OutlierNet::GetNetPrefix(this),
			*GetName(),
			*GetNameSafe(Montage));
	}
}

void AShooterCharacter::StopFirstPersonMontage(UAnimMontage* Montage)
{
	if (!Montage || !IsLocallyControlled() || !FirstPersonMesh)
	{
		return;
	}

	if (UAnimInstance* FirstPersonAnimInstance = FirstPersonMesh->GetAnimInstance())
	{
		FirstPersonAnimInstance->Montage_Stop(0.0f, Montage);
	}
}

void AShooterCharacter::StopThirdPersonMontage(UAnimMontage* Montage)
{
	if (!Montage)
	{
		return;
	}

	if (USkeletalMeshComponent* ThirdPersonMesh = GetMesh())
	{
		if (UAnimInstance* ThirdPersonAnimInstance = ThirdPersonMesh->GetAnimInstance())
		{
			ThirdPersonAnimInstance->Montage_Stop(0.0f, Montage);
		}
	}
}

void AShooterCharacter::StopSplitMontages(UAnimMontage* FirstPersonMontage, UAnimMontage* ThirdPersonMontage)
{
	if (IsLocallyControlled())
	{
		StopFirstPersonMontage(FirstPersonMontage);
		return;
	}

	StopThirdPersonMontage(ThirdPersonMontage);
}

void AShooterCharacter::PlayEquipPresentation()
{
	if (ActionLock != EShooterActionLock::Equip && !CanStartAction(EShooterActionLock::Equip))
	{
		return;
	}

	const EWeaponType EquippedWeaponType = GetWeaponType();
	// 신규 장착은 Raise만 실행한다. 1P는 Procedural, 3P는 현재 presentation의 Switch를 사용한다.
	UAnimMontage* ThirdPersonMontage = GetThirdPersonSwitchMontage();
	const FName ThirdPersonSectionName = GetThirdPersonSwitchSectionName(EquippedWeaponType, TEXT("Raise"));
	const float ThirdPersonEquipLockDuration =
		ThirdPersonMontage && ThirdPersonMontage->IsValidSectionName(ThirdPersonSectionName)
			? GetMontageSectionDurationOrFullLength(ThirdPersonMontage, ThirdPersonSectionName) : 0.0f;
	// 3P 에셋이 없어도 1P Procedural Raise 시간 이후 잠금은 정상 종료한다.
	const float EquipLockDuration = FMath::Max(
		FMath::IsFinite(FirstPersonSwitchRaiseDuration) ? FirstPersonSwitchRaiseDuration : 0.0f,
		FMath::IsFinite(ThirdPersonEquipLockDuration) ? ThirdPersonEquipLockDuration : 0.0f);

	if (ActionLock != EShooterActionLock::Equip) BeginWeaponEquip();

	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("%s %s PlayEquipPresentation WeaponType=%d TPSection=%s SectionValidTP=%d FPLock=%.3f TPLock=%.3f Lock=%.3f TP=%s Authority=%d"),
		OutlierNet::GetNetPrefix(this),
		*GetName(),
		static_cast<int32>(EquippedWeaponType),
		*ThirdPersonSectionName.ToString(),
		(ThirdPersonMontage && ThirdPersonMontage->IsValidSectionName(ThirdPersonSectionName)) ? 1 : 0,
		FirstPersonSwitchRaiseDuration,
		ThirdPersonEquipLockDuration,
		EquipLockDuration,
		*GetNameSafe(ThirdPersonMontage),
		HasAuthority() ? 1 : 0);

	if (HasAuthority())
	{
		PlayWeaponEquipAudio();
		MulticastPlayThirdPersonSwitchPhase(EquippedWeaponType, TEXT("Raise"));
	}

	if (EquipLockDuration > 0.0f)
	{
		FTimerDelegate EquipEndDelegate;
		EquipEndDelegate.BindUObject(this, &AShooterCharacter::FinishEquipAction, EquipActionGeneration);
		GetWorldTimerManager().SetTimer(ActionLockTimerHandle, EquipEndDelegate, EquipLockDuration, false);
	}
	else
	{
		FinishEquipAction(EquipActionGeneration);
	}
}

int32 AShooterCharacter::BeginProceduralWeaponSwitch()
{
	const int32 SwitchId = ++NextProceduralSwitchId;
	if (HasAuthority() && GetThirdPersonSwitchMontage())
	{
		MulticastPlayThirdPersonSwitchPhase(GetWeaponType(), TEXT("Lower"));
	}
	if (IsLocallyControlled())
	{
		StartLocalProceduralWeaponSwitch(SwitchId);
	}
	else
	{
		ClientBeginProceduralWeaponSwitch(SwitchId, CurrentWeapon, EquipActionGeneration);
	}
	return SwitchId;
}

void AShooterCharacter::BeginProceduralEquipRaise(AWeaponBase* ExpectedWeapon)
{
	if (!ExpectedWeapon)
	{
		return;
	}
	if (IsLocallyControlled())
	{
		StartLocalProceduralEquipRaise(ExpectedWeapon, CurrentWeapon);
	}
	else if (HasAuthority())
	{
		ClientBeginProceduralEquipRaise(ExpectedWeapon, CurrentWeapon);
	}
}

void AShooterCharacter::StartLocalProceduralWeaponSwitch(int32 SwitchId)
{
	if (CombatComponent) CombatComponent->CancelPendingSprintExitFire();
	if (CombatComponent) CombatComponent->SuspendAimInternal();
	ActiveProceduralSwitchId = SwitchId;
	WeaponAtSwitchStart = CurrentWeapon;
	WeaponExpectedOnRaise.Reset();
	bProceduralEquipRaiseOnly = false;
	bProceduralEquipExpectedWeaponUnmapped = false;
	FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::Lowering;
	FirstPersonSwitchVisualElapsed = 0.0f;
	FirstPersonSwitchLowerAlpha = 0.0f;
	bFirstPersonSwitchConfirmSent = false;
}

void AShooterCharacter::StartLocalProceduralEquipRaise(AWeaponBase* ExpectedWeapon, AWeaponBase* PreviousWeapon)
{
	if (CombatComponent) CombatComponent->CancelPendingSprintExitFire();
	if (CombatComponent) CombatComponent->SuspendAimInternal();
	OutlierFirstPickup::FScope Scope(TEXT("StartLocalRaise"), ExpectedWeapon);
	ActiveProceduralSwitchId = 0;
	WeaponAtSwitchStart = PreviousWeapon;
	WeaponExpectedOnRaise = ExpectedWeapon;
	bProceduralEquipRaiseOnly = true;
	// A newly spawned weapon may not be mapped when its owning-client RPC arrives.
	bProceduralEquipExpectedWeaponUnmapped = ExpectedWeapon == nullptr;
	FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon;
	FirstPersonSwitchVisualElapsed = 0.0f;
	FirstPersonSwitchLowerAlpha = 1.0f;
	bFirstPersonSwitchConfirmSent = true;
}

void AShooterCharacter::CancelLocalProceduralWeaponSwitch()
{
	LocalEquipFire = {};
	LocalEquipAim = {};
	if (FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::None) return;
	FirstPersonSwitchRaiseStartAlpha = FirstPersonSwitchLowerAlpha;
	FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::Raising;
	FirstPersonSwitchVisualElapsed = 0.0f;
	bFirstPersonSwitchConfirmSent = true;
}

void AShooterCharacter::UpdateLocalProceduralWeaponSwitch(float DeltaSeconds)
{
	if (!IsLocallyControlled() || FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::None)
	{
		return;
	}

	FirstPersonSwitchVisualElapsed += FMath::Max(DeltaSeconds, 0.0f);
	if (FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::Lowering)
	{
		const float T = FMath::Clamp(FirstPersonSwitchVisualElapsed /
			(FMath::IsFinite(FirstPersonSwitchLowerDuration) ? FMath::Max(FirstPersonSwitchLowerDuration, 0.05f) : 0.05f), 0.0f, 1.0f);
		FirstPersonSwitchLowerAlpha = FMath::SmoothStep(0.0f, 1.0f, T);
		if (T >= 1.0f && !bFirstPersonSwitchConfirmSent)
		{
			bFirstPersonSwitchConfirmSent = true;
			FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon;
			FirstPersonSwitchVisualElapsed = 0.0f;
			OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[FPWeaponSwitch] Lowered id=%d old=%s"),
				ActiveProceduralSwitchId, *GetNameSafe(WeaponAtSwitchStart.Get()));
			ServerConfirmProceduralWeaponLowered(ActiveProceduralSwitchId);
		}
	}
	else if (FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon)
	{
		if (CurrentWeapon &&
			(bProceduralEquipRaiseOnly
				? (bProceduralEquipExpectedWeaponUnmapped
					? CurrentWeapon != WeaponAtSwitchStart.Get()
					: CurrentWeapon == WeaponExpectedOnRaise.Get())
				: CurrentWeapon != WeaponAtSwitchStart.Get()))
		{
			if (LocalEquipAim.Request != 0 && LocalEquipAim.Generation == EquipActionGeneration)
			{
				// 획득 RPC에서 무기 참조가 아직 없으면 정상 Raise에 들어간 무기를 사용한다.
				if (LocalEquipAim.Weapon.IsExplicitlyNull())
				{
					LocalEquipAim.Weapon = CurrentWeapon;
				}
				else if (LocalEquipAim.Weapon.Get() != CurrentWeapon)
				{
					LocalEquipAim = {};
				}
			}
			FirstPersonSwitchRaiseStartAlpha = FirstPersonSwitchLowerAlpha;
			FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::Raising;
			FirstPersonSwitchVisualElapsed = 0.0f;
			OUTLIER_LOG(Shooter, LogTemp, Log, TEXT("[FPWeaponSwitch] Raise id=%d new=%s"),
				ActiveProceduralSwitchId, *GetNameSafe(CurrentWeapon));
		}
		else if (FirstPersonSwitchVisualElapsed > 3.5f)
		{
			StopAimInternal();
			CancelLocalProceduralWeaponSwitch();
		}
	}
	else if (FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::Raising)
	{
		const float T = FMath::Clamp(FirstPersonSwitchVisualElapsed /
			(FMath::IsFinite(FirstPersonSwitchRaiseDuration) ? FMath::Max(FirstPersonSwitchRaiseDuration, 0.05f) : 0.05f), 0.0f, 1.0f);
		FirstPersonSwitchLowerAlpha = FirstPersonSwitchRaiseStartAlpha *
			(1.0f - FMath::SmoothStep(0.0f, 1.0f, T));
		if (T >= 1.0f)
		{
			// 취소 복구 Raise는 예약을 먼저 비운다. 정상 Raise만 발사 준비를 완료한다.
			if (LocalEquipFire.Request != 0 && LocalEquipFire.Generation == EquipActionGeneration)
			{
				LocalEquipFire.bCompleted = true;
			}
			if (LocalEquipAim.Request != 0 && LocalEquipAim.Generation == EquipActionGeneration)
			{
				if (IsValid(CurrentWeapon) && CurrentWeapon == LocalEquipAim.Weapon.Get())
				{
					LocalEquipAim.bCompleted = true;
				}
				else
				{
					LocalEquipAim = {};
				}
			}
			FirstPersonSwitchVisualPhase = EFirstPersonWeaponSwitchVisualPhase::None;
			FirstPersonSwitchLowerAlpha = 0.0f;
			WeaponAtSwitchStart.Reset();
			WeaponExpectedOnRaise.Reset();
			bProceduralEquipRaiseOnly = false;
			bProceduralEquipExpectedWeaponUnmapped = false;
			ActiveProceduralSwitchId = 0;
			RefreshActionIntentsAfterEquip();
		}
	}
}

void AShooterCharacter::ClientBeginProceduralWeaponSwitch_Implementation(int32 SwitchId, AWeaponBase* PreviousWeapon, uint32 Generation)
{
	if (!IsLocallyControlled() || Generation != EquipActionGeneration || IsDead() || IsSuitTransitionBlocked()) return;
	StartLocalProceduralWeaponSwitch(SwitchId);
	// CurrentWeapon 복제가 RPC보다 먼저 도착해도 Lower의 이전 무기 기준은 서버가 넘긴 값을 사용한다.
	WeaponAtSwitchStart = PreviousWeapon;
}

void AShooterCharacter::ClientCancelProceduralWeaponSwitch_Implementation(int32 SwitchId)
{
	if (!IsLocallyControlled()) return;
	if (SwitchId == ActiveProceduralSwitchId)
	{
		FailedProceduralSwitchId = SwitchId;
		StopAimInternal();
		CancelLocalProceduralWeaponSwitch();
	}
}

void AShooterCharacter::ClientBeginProceduralEquipRaise_Implementation(AWeaponBase* ExpectedWeapon, AWeaponBase* PreviousWeapon)
{
	if (!IsLocallyControlled() || IsDead() || IsSuitTransitionBlocked()) return;
	StartLocalProceduralEquipRaise(ExpectedWeapon, PreviousWeapon);
}

void AShooterCharacter::ServerConfirmProceduralWeaponLowered_Implementation(int32 SwitchId)
{
	if (InventoryComponent)
	{
		InventoryComponent->FinishPendingWeaponSwitch(SwitchId);
	}
}

void AShooterCharacter::PlayProceduralSwitchThirdPersonEquip(EWeaponType PreviousWeaponType)
{
	const EWeaponType EquippedWeaponType = GetWeaponType();
	const UAnimMontage* Montage = GetThirdPersonSwitchMontage();
	const FName PairSection = GetThirdPersonSwitchPairRaiseSectionName(PreviousWeaponType, EquippedWeaponType);
	FName SectionName = GetThirdPersonSwitchSectionName(EquippedWeaponType, TEXT("Raise"));
	// 전용 Pair Section이 없으면 같은 Switch의 일반 Raise를 사용한다. 구형 Equip 경로와는 섞지 않는다.
	if (Montage && PairSection != NAME_None)
	{
		if (Montage->IsValidSectionName(PairSection))
		{
			SectionName = PairSection;
		}
		else
		{
			UE_LOG(LogTemp, Warning, TEXT("[TPWeaponSwitch] Missing pair section %s; falling back to %s"),
				*PairSection.ToString(), *SectionName.ToString());
		}
	}
	const float MontageDuration = Montage && Montage->IsValidSectionName(SectionName)
		? GetMontageSectionDurationOrFullLength(Montage, SectionName) : 0.0f;
	const float EquipLockDuration = FMath::Max(
		FMath::IsFinite(MontageDuration) ? MontageDuration : 0.0f,
		FMath::IsFinite(FirstPersonSwitchRaiseDuration) ? FirstPersonSwitchRaiseDuration : 0.0f);

	// Switch가 없으면 3P 재생은 건너뛰되 1P Raise와 장착 잠금 종료는 유지한다.
	MulticastPlayThirdPersonSwitchRaise(EquippedWeaponType, SectionName);
	FTimerDelegate EquipEndDelegate;
	EquipEndDelegate.BindUObject(this, &AShooterCharacter::FinishEquipAction, EquipActionGeneration);
	if (EquipLockDuration > 0.0f)
	{
		GetWorldTimerManager().SetTimer(ActionLockTimerHandle, EquipEndDelegate, EquipLockDuration, false);
	}
	else
	{
		FinishEquipAction(EquipActionGeneration);
	}
}

void AShooterCharacter::ServerSelectWeaponByIndex_Implementation(int32 SlotIndex, uint32 FireRequest)
{
	const uint32 PreviousGeneration = EquipActionGeneration;
	if (InventoryComponent)
	{
		InventoryComponent->SelectWeaponByIndex(SlotIndex, FireRequest);
	}
	if (FireRequest != 0 && PreviousGeneration == EquipActionGeneration)
	{
		ClientRejectEquipAim(FireRequest);
	}
}

void AShooterCharacter::ServerInteract_Implementation(AActor* TargetActor, int32 HoldAttemptId,
	FVector_NetQuantizeNormal NodeAimDirection, uint32 WeaponPickupRequest)
{
	const uint32 PreviousGeneration = EquipActionGeneration;
	Super::ServerInteract_Implementation(TargetActor, HoldAttemptId, NodeAimDirection, WeaponPickupRequest);
	if (WeaponPickupRequest != 0 && PreviousGeneration == EquipActionGeneration)
	{
		ClientRejectEquipAim(WeaponPickupRequest);
	}
}

uint32 AShooterCharacter::IssueEquipInputSequence()
{
	if (++EquipInputSequence == 0)
	{
		++EquipInputSequence;
	}
	return EquipInputSequence;
}

uint32 AShooterCharacter::BeginWeaponPickupInput(AWeaponBase* Pickup)
{
	return IsValid(Pickup) && IsValid(CurrentWeapon) && !IsWeaponEquipInputBlocked() ? BeginEquipInputRequest() : 0;
}

uint32 AShooterCharacter::BeginEquipInputRequest()
{
	PendingEquipAimRequest = IssueEquipInputSequence();
	PendingEquipAimDeadline = GetWorld()->GetTimeSeconds() + GetEquipInputRequestLifetime();
	return PendingEquipAimRequest;
}

bool AShooterCharacter::TryBufferEquipAimPress()
{
	if (!IsLocallyControlled())
	{
		return false;
	}

	const double Now = GetWorld()->GetTimeSeconds();
	const bool bAwaitingEquip = (PendingEquipAimRequest != 0 && Now < PendingEquipAimDeadline)
		|| (LocalEquipAim.Request != 0 && LocalEquipAim.Generation == EquipActionGeneration
			&& Now < LocalEquipAim.Deadline && IsWeaponEquipInputBlocked());
	const bool bHasMappedInput = ActionInputSubsystem.IsValid();
	const bool bPhysicalPress = !bHasMappedInput || bFreshAimKeyPress;
	bFreshAimKeyPress = false;
	if (!bAimButtonHeld && bPhysicalPress)
	{
		bAimButtonHeld = true;
		if (bAwaitingEquip && !bHasMappedInput)
		{
			LastEquipAimPress = IssueEquipInputSequence();
		}
	}
	return bAwaitingEquip;
}

void AShooterCharacter::ReleaseEquipAimInput()
{
	bAimButtonHeld = false;
	bFreshAimKeyPress = false;
	LastEquipAimPress = 0;
}

void AShooterCharacter::ResetLocalEquipAimInput()
{
	ReleaseEquipAimInput();
	LocalEquipAim = {};
	PendingEquipAimRequest = 0;
	InvalidatedEquipAimRequests = EquipInputSequence;
}

void AShooterCharacter::ClientAcceptEquipAim_Implementation(uint32 Generation, uint32 Request, float Lifetime,
	AWeaponBase* TargetWeapon)
{
	const double Now = GetWorld()->GetTimeSeconds();
	if (!IsLocallyControlled() || IsDead() || IsSuitTransitionBlocked() || Generation != EquipActionGeneration
		|| PendingEquipAimRequest == 0 || Now >= PendingEquipAimDeadline || Request == 0
		|| static_cast<int32>(Request - InvalidatedEquipAimRequests) <= 0
		|| static_cast<int32>(Request - PendingEquipAimRequest) > 0)
	{
		return;
	}

	// 수락 통지 전의 Press도 요청보다 나중에 눌렸고 아직 홀드 중이면 사용할 수 있다.
	if (PendingEquipAimRequest == Request)
	{
		PendingEquipAimRequest = 0;
	}
	LocalEquipAim = {Request, Generation, Now + Lifetime, TargetWeapon, false};
}

void AShooterCharacter::ClientRejectEquipAim_Implementation(uint32 Request)
{
	if (PendingEquipAimRequest == Request)
	{
		PendingEquipAimRequest = 0;
	}
	if (LocalEquipAim.Request == Request)
	{
		LocalEquipAim = {};
	}
}

void AShooterCharacter::TryResolveLocalEquipAim()
{
	if (!IsLocallyControlled() || LocalEquipAim.Request == 0)
	{
		return;
	}
	if (LocalEquipAim.Generation != EquipActionGeneration || GetWorld()->GetTimeSeconds() >= LocalEquipAim.Deadline
		|| IsDead() || IsSuitTransitionBlocked() || LocalEquipAim.Weapon.IsStale())
	{
		LocalEquipAim = {};
		return;
	}
	if (!LocalEquipAim.bCompleted || IsWeaponEquipInputBlocked() || !IsValid(CurrentWeapon))
	{
		return;
	}

	// 마지막 완료 경계에서 최신 홀드를 한 번 소비한다. Airborne 등은 이후 기존 Aim 복구가 처리한다.
	const bool bStartAim = CurrentWeapon == LocalEquipAim.Weapon.Get() && CombatComponent
		&& bAimButtonHeld && LastEquipAimPress != 0
		&& static_cast<int32>(LastEquipAimPress - LocalEquipAim.Request) > 0;
	LocalEquipAim = {};
	if (!bStartAim)
	{
		return;
	}

	auto* Movement = CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement());
	const uint32 InputSequence = Movement->RecordActionInput(true, /*bBufferedEquipAim=*/true);
	const bool bSprint = Movement->GetSprintInputIntent();
	const uint32 Epoch = Movement->GetMovementInputEpoch();
	const int32 AimSwitchId = Movement->GetAimInputSwitchId();
	const bool bHoldSprint = Movement->IsLiveHoldSprintInput();
	const bool bFire = Movement->GetFireInputIntent();
	if (HasAuthority())
	{
		Movement->ApplyActionInput(InputSequence, Epoch, bSprint, true, AimSwitchId, bHoldSprint, bFire, EquipActionGeneration);
		return;
	}
	CombatComponent->ApplyBufferedEquipAim();
	ServerSetAimState(true, bSprint, InputSequence, Epoch, AimSwitchId, bHoldSprint, bFire, EquipActionGeneration);
}

bool AShooterCharacter::AcceptBufferedEquipAimInput()
{
	if (ServerEquipAim.Request == 0 || !ServerEquipAim.bCompleted || ServerEquipAim.Generation != EquipActionGeneration
		|| !IsValid(CurrentWeapon) || CurrentWeapon != ServerEquipAim.Weapon.Get())
	{
		return false;
	}
	if (ServerEquipAim.Deadline == 0.0)
	{
		// 이후 이동 입력에는 같은 홀드가 실릴 수 있지만, 해제된 예약을 다시 시작할 수 없다.
		return WantsToAim();
	}
	if (GetWorld()->GetTimeSeconds() >= ServerEquipAim.Deadline)
	{
		return false;
	}
	ServerEquipAim.Deadline = 0.0;
	return true;
}

void AShooterCharacter::CancelServerEquipAim()
{
	const uint32 Request = ServerEquipAim.Request;
	ServerEquipAim = {};
	if (Request != 0)
	{
		ClientRejectEquipAim(Request);
	}
}

float AShooterCharacter::GetEquipInputRequestLifetime() const
{
	const auto ValidDuration = [](float Duration)
	{
		return FMath::IsFinite(Duration) ? FMath::Max(Duration, 0.0f) : 0.0f;
	};
	const UAnimMontage* SwitchMontage = GetThirdPersonSwitchMontage();
	const float LocalRaise = ValidDuration(FirstPersonSwitchRaiseDuration);
	const float ServerRaise = SwitchMontage ? ValidDuration(SwitchMontage->GetPlayLength()) : 0.0f;
	// 무기 참조 대기 상한과 전송 여유는 Lower/Raise 시간에 별도로 더한다.
	return ValidDuration(FirstPersonSwitchLowerDuration) + FMath::Max(LocalRaise, ServerRaise) + 3.5f + 3.0f;
}

void AShooterCharacter::ClientAcceptEquipFire_Implementation(uint32 Generation, uint32 Request, float Lifetime)
{
	if (!IsLocallyControlled() || IsDead() || IsSuitTransitionBlocked() || Generation != EquipActionGeneration
		|| Request == 0 || static_cast<int32>(Request - InvalidatedEquipFireRequests) <= 0)
	{
		return;
	}

	// 요청을 보낸 뒤 수락 통지를 받기 전의 Press도 같은 물리 입력 순번으로 확인한다.
	LocalEquipFire = {Request, Generation, GetWorld()->GetTimeSeconds() + Lifetime, false};
}

bool AShooterCharacter::TryResolveLocalEquipFire()
{
	if (!IsLocallyControlled() || LocalEquipFire.Request == 0)
	{
		return false;
	}
	if (LocalEquipFire.Generation != EquipActionGeneration || GetWorld()->GetTimeSeconds() >= LocalEquipFire.Deadline)
	{
		LocalEquipFire = {};
		return false;
	}
	if (!LocalEquipFire.bCompleted || IsWeaponEquipInputBlocked() || !IsValid(CurrentWeapon) || !CombatComponent)
	{
		return true;
	}

	// 서버 완료·로컬 Raise 완료·현재 무기가 모두 준비된 순간에만 한 번 전달한다.
	const FEquipFireRequest Completed = LocalEquipFire;
	LocalEquipFire = {};
	const uint32 Press = LastEquipFirePress != 0 && static_cast<int32>(LastEquipFirePress - Completed.Request) > 0
		? LastEquipFirePress : 0;
	const bool bReleased = LastEquipFireRelease != 0 && static_cast<int32>(LastEquipFireRelease - Completed.Request) > 0;
	if (Press == 0 && !bReleased)
	{
		return true;
	}

	// Release만 있었더라도 새 세대로 전달해야 이후 정상 Press가 서버의 이전 래치에 막히지 않는다.
	const bool bHeld = Press != 0 && bAttackButtonHeld;
	if (!HasAuthority())
	{
		CombatComponent->ApplyBufferedEquipFireIntent(bHeld);
	}
	ServerResolveEquipFire(CurrentWeapon, Completed.Generation, Completed.Request, Press, bHeld);
	return true;
}

void AShooterCharacter::ServerResolveEquipFire_Implementation(AWeaponBase* Weapon, uint32 Generation,
	uint32 Request, uint32 Press, bool bHeld)
{
	if (!HasAuthority() || !CombatComponent || Request == 0 || Request != ServerEquipFire.Request
		|| Generation != EquipActionGeneration || Generation != ServerEquipFire.Generation
		|| !ServerEquipFire.bCompleted || IsWeaponEquipInputBlocked() || IsDead() || IsSuitTransitionBlocked()
		|| GetWorld()->GetTimeSeconds() >= ServerEquipFire.Deadline
		|| !IsValid(Weapon) || Weapon != CurrentWeapon || Weapon != ServerEquipFireWeapon.Get())
	{
		return;
	}
	if ((Press == 0 && bHeld) || (Press != 0 && static_cast<int32>(Press - Request) <= 0))
	{
		return;
	}

	// 발사 또는 StopAttack 콜백이 다른 행동을 갱신하기 전에 같은 요청을 소비한다.
	CancelServerEquipFire();
	if (Press != 0)
	{
		CombatComponent->StartBufferedEquipFire(bHeld);
	}
	else
	{
		CombatComponent->TryStopAttack();
	}
}

void AShooterCharacter::CancelServerEquipFire()
{
	ServerEquipFire = {};
	ServerEquipFireWeapon.Reset();
}

void AShooterCharacter::ResetEquipFireInput()
{
	LocalEquipFire = {};
	InvalidatedEquipFireRequests = EquipInputSequence;
	LastEquipFirePress = 0;
	LastEquipFireRelease = 0;
	bAttackButtonHeld = false;
	CancelServerEquipFire();
}

void AShooterCharacter::ServerSetAimState_Implementation(bool bNewAiming, bool bSprintIntent, uint32 InputRequest, uint32 InputEpoch, int32 AimSwitchId, bool bHoldSprint, bool bFireHeld, uint32 EquipGeneration)
{
	CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())
		->ApplyActionInput(InputRequest, InputEpoch, bSprintIntent, bNewAiming, AimSwitchId, bHoldSprint, bFireHeld, EquipGeneration);
}

void AShooterCharacter::ServerSetSprintState_Implementation(bool bNewSprinting, uint32 InputRequest, uint32 InputEpoch)
{
	if (!MovementComponent)
	{
		return;
	}

	// 전투의 기존 Sprint 해제 요청만 보존한다. 이동 입력의 시작/해제는 packed 이동에서 처리한다.
	if (!bNewSprinting)
	{
		CastChecked<UShooterCharacterMovementComponent>(GetCharacterMovement())
			->ApplyActionInput(InputRequest, InputEpoch, false, false);
	}
}

void AShooterCharacter::ServerRequestCrouchOrSlide_Implementation()
{
	// 기존 BP API는 유지하되 이동 패킷과 같은 요청을 두 번 실행하지 않는다.
}

void AShooterCharacter::ServerRequestUncrouch_Implementation()
{
	// 앉기 해제도 저장 이동에 담긴 홀드 변경만 처리한다.
}

void AShooterCharacter::ServerJumpStart_Implementation()
{
	// Slide 취소를 포함한 점프 입력은 이동 패킷에서만 처리한다.
}

void AShooterCharacter::ServerJumpEnd_Implementation()
{
	// 기존 BP 호출과의 호환용이다. 종료 입력도 이동 패킷에서 복원하므로 여기서는 중복 처리하지 않는다.
}

void AShooterCharacter::MulticastNotifyThirdPersonDoubleJump_Implementation(FVector_NetQuantize WorldLocation)
{
	// 멀티캐스트는 서버와 소유자에게도 실행되므로 3인칭 관찰자에게만 이펙트를 재생한다.
	if (GetNetMode() == NM_DedicatedServer || IsLocallyControlled() || !DoubleJumpVFX)
	{
		return;
	}

	DoubleJumpVFXComponents.RemoveAll([](const TWeakObjectPtr<UNiagaraComponent>& Component)
	{
		return !Component.IsValid();
	});
	if (UNiagaraComponent* Component = UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, DoubleJumpVFX, WorldLocation))
	{
		DoubleJumpVFXComponents.Add(Component);
	}
}

void AShooterCharacter::CollectDetachedCinematicVisuals(TArray<USceneComponent*>& OutComponents) const
{
	Super::CollectDetachedCinematicVisuals(OutComponents);
	for (const TWeakObjectPtr<UNiagaraComponent>& Component : DoubleJumpVFXComponents)
	{
		if (Component.IsValid()) OutComponents.AddUnique(Component.Get());
	}
}

void AShooterCharacter::ServerSetLeanTarget_Implementation(float NewLeanAlpha)
{
	SetLeanTarget(NewLeanAlpha, false);
}

void AShooterCharacter::ClientPlayFirstPersonActionMontage_Implementation(EShooterMontageAction Action, EWeaponType WeaponType, AWeaponBase* ExpectedWeapon, uint32 EquipGeneration)
{
	if (!IsLocallyControlled() || ExpectedWeapon != CurrentWeapon || EquipGeneration != EquipActionGeneration || IsWeaponEquipInputBlocked()) return;
	if (Action == EShooterMontageAction::Reload && !IsReloading()) return;
	if (Action == EShooterMontageAction::Reload && GetActionMontage(EShooterMontageAction::Reload, true) && FirstPersonMesh)
	{
		if (UAnimInstance* FirstPersonAnimInstance = FirstPersonMesh->GetAnimInstance())
		{
			if (FirstPersonAnimInstance->Montage_IsPlaying(GetActionMontage(EShooterMontageAction::Reload, true)))
			{
				return;
			}
		}
	}

	PlayFirstPersonActionMontage(Action, WeaponType);
}

void AShooterCharacter::MulticastStopSlideMontage_Implementation()
{
	// 소유자는 예측/보정의 종료를 따른다. 관찰자는 시작 multicast와 같은 reliable 순서로 종료한다.
	if (IsLocallyControlled()) return;
	StopSplitMontages(GetActionMontage(EShooterMontageAction::Slide, true), GetActionMontage(EShooterMontageAction::Slide, false));
}

void AShooterCharacter::MulticastPlayThirdPersonActionMontage_Implementation(EShooterMontageAction Action, EWeaponType WeaponType, bool bAimingAtShot)
{
	// 소유자의 Slide 연출은 로컬 예측/보정 결과가 담당한다. 서버 승인 RPC로 다시 시작하지 않는다.
	if (Action == EShooterMontageAction::Slide && IsLocallyControlled()) return;
	OUTLIER_LOG(Shooter,
		LogTemp,
		Log,
		TEXT("%s %s [TPMontage] Multicast received Action=%d WeaponType=%d ADSAtShot=%d Local=%d Authority=%d"),
		OutlierNet::GetNetPrefix(this),
		*GetName(),
		static_cast<int32>(Action),
		static_cast<int32>(WeaponType),
		bAimingAtShot ? 1 : 0,
		IsLocallyControlled() ? 1 : 0,
		HasAuthority() ? 1 : 0);

	PlayThirdPersonActionMontage(Action, WeaponType, bAimingAtShot);
}

void AShooterCharacter::SetPartnerCharacter(APartnerCharacter* NewPartner)
{
	if (CachedPartnerCharacter == NewPartner)
	{
		RefreshShooterSuitAvailabilityUI();
		return;
	}

	if (HasAuthority() && CachedPartnerCharacter && !NewPartner)
	{
		EndActiveWeaponOvercharge(false);
	}
	CancelSuitTransition();
	UnbindPartnerSuitStateObserver();
	CachedPartnerCharacter = NewPartner;
	BindPartnerSuitStateObserver();
	if (HasAuthority() && CachedPartnerCharacter && bShooterSuitDataInitialized)
	{
		HandleConnectionDistanceChanged(OutlierAbilitySystemComponent->GetShooterSuitConfig().MaxPartnerDistance);
	}
	RefreshShooterSuitAvailabilityUI();
}

void AShooterCharacter::HandleConnectionDistanceChanged(float Distance)
{
	if (HasAuthority() && CachedPartnerCharacter)
	{
		CachedPartnerCharacter->ConfigureSuitDisableBoundaryRadius(Distance);
	}
}

void AShooterCharacter::SetSuitDisabledByPartnerBoundary(bool bDisabled)
{
	bSuitDisabledByPartnerBoundary = bDisabled;
	if (HasAuthority() && bDisabled)
	{
		CancelActiveQuantumLeap(true);
		EndActiveBulletReflection(true);
		EndActiveWeaponOvercharge(true);
	}

	RefreshShooterSuitAvailabilityUI();
}

bool AShooterCharacter::IsShooterSuitUseDisabled() const
{
	const UAbilitySystemComponent* PartnerAbilitySystem = IsValid(CachedPartnerCharacter)
		? CachedPartnerCharacter->GetAbilitySystemComponent()
		: nullptr;
	return IsSuitTransitionBlocked() || bSuitDisabledByPartnerBoundary
		|| (PartnerAbilitySystem
			&& PartnerAbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting()));
}

void AShooterCharacter::BindPartnerSuitStateObserver()
{
	if (!IsValid(CachedPartnerCharacter) || PartnerRebootTagChangedHandle.IsValid())
	{
		return;
	}

	if (UAbilitySystemComponent* PartnerAbilitySystem = CachedPartnerCharacter->GetAbilitySystemComponent())
	{
		PartnerRebootTagChangedHandle = PartnerAbilitySystem->RegisterGameplayTagEvent(
			OutlierGameplayTags::State::Rebooting()).AddUObject(
				this, &AShooterCharacter::HandlePartnerRebootTagChanged);
	}
}

void AShooterCharacter::UnbindPartnerSuitStateObserver()
{
	if (PartnerRebootTagChangedHandle.IsValid() && IsValid(CachedPartnerCharacter))
	{
		if (UAbilitySystemComponent* PartnerAbilitySystem = CachedPartnerCharacter->GetAbilitySystemComponent())
		{
			PartnerAbilitySystem->RegisterGameplayTagEvent(
				OutlierGameplayTags::State::Rebooting()).Remove(PartnerRebootTagChangedHandle);
		}
	}
	PartnerRebootTagChangedHandle.Reset();
}

void AShooterCharacter::HandlePartnerRebootTagChanged(const FGameplayTag Tag, int32 NewCount)
{
	if (NewCount > 0)
	{
		CancelSuitTransition();
	}
	(void)Tag;
	(void)NewCount;
	RefreshShooterSuitAvailabilityUI();
}

void AShooterCharacter::RefreshShooterSuitAvailabilityUI()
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
		if (IsShooterSuitUseDisabled())
		{
			SubSystem->OnAbilityDisabledByDistance();
		}
		else
		{
			SubSystem->OnAbilityEnabledByDistance();
		}
		// 슈트 잠금은 전환/재부팅도 포함하므로, 연결 표시는 경계 플래그만 따른다.
		SubSystem->OnPartnerConnectionChanged(bSuitDisabledByPartnerBoundary);
	}
}

void AShooterCharacter::NotifyOffensiveActionExecuted()
{
	if (HasAuthority() && OutlierAbilitySystemComponent)
	{
		OutlierAbilitySystemComponent->BeginShooterStealthAttack();
	}
}

void AShooterCharacter::NotifyStealthDetected()
{
	// 감지는 더 이상 은신 해제 조건이 아니다. 기존 Blueprint 호출 호환성을 위해 진입점만 유지한다.
}

bool AShooterCharacter::EndActiveStealth(bool bCommitCooldown)
{
	return HasAuthority()
		&& OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->EndActiveShooterStealth(bCommitCooldown);
}

bool AShooterCharacter::EndActiveBulletReflection(bool bCommitCooldown)
{
	return HasAuthority()
		&& OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->EndActiveShooterBulletReflection(bCommitCooldown);
}

bool AShooterCharacter::EndActiveWeaponOvercharge(bool bCommitCooldown)
{
	return HasAuthority()
		&& OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->EndActiveShooterWeaponOvercharge(bCommitCooldown);
}

bool AShooterCharacter::CancelActiveQuantumLeap(bool bCommitFailureCooldown)
{
	return HasAuthority()
		&& OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->CancelActiveShooterQuantumLeap(bCommitFailureCooldown);
}

bool AShooterCharacter::IsBulletReflecting() const
{
	return OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(
			OutlierGameplayTags::State::BulletReflecting());
}

bool AShooterCharacter::IsWeaponOvercharged() const
{
	return OutlierAbilitySystemComponent
		&& OutlierAbilitySystemComponent->HasMatchingGameplayTag(
			OutlierGameplayTags::State::WeaponOvercharged());
}

bool AShooterCharacter::BeginWeaponOvercharge()
{
	if (!HasAuthority() || GetWeaponMode() != EWeaponMode::Primary)
	{
		return false;
	}

	ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(GetCurrentWeapon());
	if (!RangedWeapon || !OutlierAbilitySystemComponent)
	{
		return false;
	}

	// 과충전은 재장전을 즉시 취소한 뒤 현재 주무기 탄창을 가득 채운 상태로 시작한다.
	// 액션 잠금 해제 중 전투 상태를 다시 읽으므로 무기 쪽 Reload부터 내려야 한다.
	// 반대 순서면 아직 켜진 무기 플래그가 Combat의 Reload를 다시 살려 발사를 막는다.
	RangedWeapon->CancelReload();
	CancelReloadInternal();
	RangedWeapon->CancelLocalRecoilPresentation();
	RangedWeapon->RefillMagazineForWeaponOvercharge();
	if (CombatComponent)
	{
		CombatComponent->ResumeHeldFireAfterWeaponOvercharge();
	}
	return true;
}

void AShooterCharacter::FinishWeaponOvercharge(float ShieldRecoveryDelay)
{
	if (HasAuthority() && HealthComponent)
	{
		HealthComponent->DelayShieldRecovery(ShieldRecoveryDelay);
	}
}
bool AShooterCharacter::ApplyPartnerShield(float Amount, float Duration, float HealthRegenRate)
{
	return PartnerShieldRecipient && PartnerShieldRecipient->ApplyShield(Amount, Duration, HealthRegenRate);
}

void AShooterCharacter::RefreshLowHPAudio()
{
	const float Health = GetCurHealth();
	OutlierAudioFeedback::Loop(this, TEXT("Audio.Context.Player.01.State.LowHP"),
		OutlierAudioFeedback::ShouldPlayShooterLowHP(IsLocallyControlled(), IsDead(), Health),
		TEXT("Audio.Type.Player"), true);
}

void AShooterCharacter::PlayWeaponEquipAudio()
{
	if (!HasAuthority()) return;
		const TCHAR* Context = nullptr;
		switch (GetWeaponType())
		{
		case EWeaponType::Pistol: Context = TEXT("Audio.Context.Player.01.Type.Pistol.Change"); break;
		case EWeaponType::Rifle: Context = TEXT("Audio.Context.Player.01.Type.Rifle.Change"); break;
		case EWeaponType::Melee: Context = TEXT("Audio.Context.Player.01.Type.Melee.change"); break;
		default: break;
		}
		if (Context) OutlierAudioFeedback::Owner(this, Context, TEXT("Audio.Type.Weapon"));
}
