// Fill out your copyright notice in the Description page of Project Settings.


#include "Weapon/WeaponBase.h"
#include "Logging/OutlierLog.h"
#include "Outlier.h"
#include "CollisionQueryParams.h"
#include "Drone/Partner/PartnerShieldSphere.h"
#include "EngineUtils.h"
#include "Weapon/FirstPickupDiagnostics.h"
#include "Components/SceneComponent.h"
#include "Components/MeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "FirstPerson/FirstPersonCharacter.h"
#include "PostProcess/OutlierStencilSubsystem.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "GameFramework/Character.h"
#include "OutlierNetUtils.h"
#include "Shooter/ShooterCharacter.h"
#include "Net/UnrealNetwork.h"
#include "Engine/DataTable.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Engine/SkeletalMesh.h"
#include "Interaction/InteractableComponent.h"
#include "Weapon/WeaponCoreRow.h"
#include "Weapon/WeaponRangeRow.h"
#include "Weapon/OutlierWeaponDataSettings.h"
#include "Shooter/Anim/ProceduralAnimValues.h"
#include "Materials/MaterialInterface.h"
#include "TimerManager.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "VisualEventSubsystem.h"
#include "VisualEffectProvider.h"
#include "ProjectionMarkDefinition.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

static TAutoConsoleVariable<int32> CVarFirstPickupTest(
	TEXT("outlier.FPFirstPickupTest"), 0,
	TEXT("Development FP pickup probe: 0=off, 1=capture, add 2=snap local pose/detail, add 4=snap local grip target. Use 1/3/5/7 in separate runs."),
	ECVF_Cheat);

void AWeaponBase::AddWeaponTraceIgnoredActors(FCollisionQueryParams& Params) const
{
	Params.AddIgnoredActor(this);
	Params.AddIgnoredActor(WeaponOwner);
	if (!WeaponOwner || !GetWorld()) return;

	// Resolve replicated shield actors directly: the recipient's visual pointer is server-only.
	for (TActorIterator<APartnerShieldSphere> It(GetWorld()); It; ++It)
	{
		if (It->GetShieldTargetActor() == WeaponOwner || It->GetOwner() == WeaponOwner)
		{
			Params.AddIgnoredActor(*It);
		}
	}
}

AWeaponBase::AWeaponBase()
{
	bReplicates = true;
	SetReplicateMovement(true);

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);

	FirstPersonWeaponMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("FirstPersonWeaponMesh"));
	FirstPersonWeaponMesh->SetupAttachment(SceneRoot);
	FirstPersonWeaponMesh->SetOnlyOwnerSee(true);
	FirstPersonWeaponMesh->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson);
	FirstPersonWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FirstPersonWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
	FirstPersonWeaponMesh->SetGenerateOverlapEvents(false);
	FirstPersonWeaponMesh->SetHiddenInGame(true);
	FirstPersonWeaponMesh->SetCastShadow(false);
	FirstPersonWeaponMesh->SetCastHiddenShadow(false);

	ThirdPersonWeaponMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("ThirdPersonWeaponMesh"));
	ThirdPersonWeaponMesh->SetupAttachment(SceneRoot);
	ThirdPersonWeaponMesh->SetOwnerNoSee(true);
	ThirdPersonWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ThirdPersonWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
	ThirdPersonWeaponMesh->SetGenerateOverlapEvents(false);
	ThirdPersonWeaponMesh->SetCastShadow(true);
	ThirdPersonWeaponMesh->SetCastHiddenShadow(false);

	ShadowWeaponMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("ShadowWeaponMesh"));
	ShadowWeaponMesh->SetupAttachment(SceneRoot);
	ShadowWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ShadowWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
	ShadowWeaponMesh->SetGenerateOverlapEvents(false);
	ShadowWeaponMesh->SetHiddenInGame(true);
	ShadowWeaponMesh->SetVisibility(true, true);
	ShadowWeaponMesh->SetOwnerNoSee(false);
	ShadowWeaponMesh->SetOnlyOwnerSee(false);
	ShadowWeaponMesh->SetRenderInMainPass(true);
	ShadowWeaponMesh->SetRenderInDepthPass(false);
	ShadowWeaponMesh->SetCastShadow(false);
	ShadowWeaponMesh->SetCastHiddenShadow(false);

	InteractionCollision = CreateDefaultSubobject<USphereComponent>(TEXT("InteractionCollision"));
	InteractionCollision->SetupAttachment(SceneRoot);

	InteractableComponent = CreateDefaultSubobject<UInteractableComponent>(TEXT("InteractableComponent"));
	// BP에서는 이 기준점의 상대 위치만 조절한다. 별도 UI 위치 보정은 적용하지 않는다.
	InteractionTargetPoint = CreateDefaultSubobject<USceneComponent>(TEXT("InteractionTargetPoint"));
	InteractionTargetPoint->SetupAttachment(GetRootComponent());
	InteractionTargetPoint->bEditableWhenInherited = true;
	InteractableComponent->InteractionTargetPointReference.ComponentProperty = GET_MEMBER_NAME_CHECKED(AWeaponBase, InteractionTargetPoint);
	InteractionCollision->SetSphereRadius(40.0f);
	InteractionCollision->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	InteractionCollision->SetCollisionObjectType(ECC_WorldDynamic);
	InteractionCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
	InteractionCollision->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	InteractionCollision->SetGenerateOverlapEvents(false);
	InteractionCollision->SetHiddenInGame(true);

	SetEquippedCollisionEnabled(false);
}

void AWeaponBase::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	if (FirstPersonWeaponMesh)
	{
		FirstPersonWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		FirstPersonWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
		FirstPersonWeaponMesh->SetGenerateOverlapEvents(false);
	}

	if (ThirdPersonWeaponMesh)
	{
		ThirdPersonWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ThirdPersonWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
		ThirdPersonWeaponMesh->SetGenerateOverlapEvents(false);
	}

	if (ShadowWeaponMesh)
	{
		if (!ShadowWeaponMesh->GetSkeletalMeshAsset() && ThirdPersonWeaponMesh)
		{
			ShadowWeaponMesh->SetSkeletalMeshAsset(ThirdPersonWeaponMesh->GetSkeletalMeshAsset());
		}
		ShadowWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShadowWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
		ShadowWeaponMesh->SetGenerateOverlapEvents(false);
	}

	if (InteractionCollision)
	{
		InteractionCollision->SetSphereRadius(40.0f);
		InteractionCollision->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		InteractionCollision->SetCollisionObjectType(ECC_WorldDynamic);
		InteractionCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
		InteractionCollision->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		InteractionCollision->SetGenerateOverlapEvents(false);
		InteractionCollision->SetHiddenInGame(true);
	}

	SetEquippedCollisionEnabled(!bIsEquipped);
}

void AWeaponBase::EnsureWeaponDataInitialized()
{
	if (bWeaponDataInitialized)
	{
		return;
	}

	InitializeFromDataTables();
	bWeaponDataInitialized = true;
}

void AWeaponBase::InitializeFromDataTables()
{
	FName CoreRangeProfileId;
	if (const FWeaponCoreRow* CoreRow = WeaponCoreRow.GetRow<FWeaponCoreRow>(TEXT("InitializeWeaponCore")))
	{
		if (!CoreRow->WeaponId.IsNone())
		{
			WeaponName = CoreRow->WeaponId;
		}

		if (CoreRow->WeaponType != EWeaponType::Unarmed)
		{
			WeaponType = CoreRow->WeaponType;
		}
		FireType = CoreRow->FireType;
		FireMode = CoreRow->FireMode;
		Damage = CoreRow->Damage;
		MovementSpeedMultiplier = FMath::Max(CoreRow->GameplayMovementSpeedMultiplier, 0.0f);
		CoreRangeProfileId = CoreRow->RangeProfileId;
		RangeProfileId = CoreRangeProfileId;

		if (CoreRow->FireRateRpm > 0.0f)
		{
			AttackInterval = 60.0f / CoreRow->FireRateRpm;
		}
	}

	InitializeRangeFromDataTable(CoreRangeProfileId);
}

void AWeaponBase::InitializeRangeFromDataTable(FName CoreRangeProfileId)
{
	const TCHAR* Context = TEXT("InitializeWeaponRange");
	// Core 프로필이 지정된 무기는 해당 프로필을 우선하고, Core가 없는 무기는 BP 설정을 사용한다.
	const bool bUseCoreRange = !CoreRangeProfileId.IsNone();
	if (bUseCoreRange && !CoreRangeTable)
	{
		CoreRangeTable = GetDefault<UOutlierWeaponDataSettings>()->RangeTable.LoadSynchronous();
	}
	const FWeaponRangeRow* RangeRow = bUseCoreRange
		? (CoreRangeTable ? CoreRangeTable->FindRow<FWeaponRangeRow>(CoreRangeProfileId, Context) : nullptr)
		: WeaponRangeRow.GetRow<FWeaponRangeRow>(Context);
	if (!bUseCoreRange && !RangeRow && WeaponRangeTable && !RangeProfileId.IsNone())
	{
		RangeRow = WeaponRangeTable->FindRow<FWeaponRangeRow>(RangeProfileId, TEXT("InitializeWeaponRange"));
	}

	if (!RangeRow)
	{
		return;
	}

	DamageFalloffStartRange = FMath::Max(RangeRow->FalloffStartRangeCm, 0.0f);
	DamageFalloffMaxRange = FMath::Max(RangeRow->MaxRangeCm, DamageFalloffStartRange);
	MinDamageMultiplier = FMath::Clamp(RangeRow->MinDamageMultiplier, 0.0f, 1.0f);

	if (DamageFalloffMaxRange > 0.0f)
	{
		EffectiveRange = DamageFalloffMaxRange;
	}
}

float AWeaponBase::GetDamageAtDistance(float DistanceCm) const
{
	if (DamageFalloffMaxRange <= DamageFalloffStartRange || DistanceCm <= DamageFalloffStartRange)
	{
		return Damage;
	}

	const float FalloffAlpha = FMath::Clamp(
		(DistanceCm - DamageFalloffStartRange) / (DamageFalloffMaxRange - DamageFalloffStartRange),
		0.0f,
		1.0f);

	return Damage * FMath::Lerp(1.0f, MinDamageMultiplier, FalloffAlpha);
}

const UProceduralAnimValues* AWeaponBase::ResolveProceduralValues() const
{
	if (const AShooterCharacter* Shooter = CachedProceduralShooter.Get())
	{
		const UProceduralAnimValues* StateValues = Shooter->GetAppliedPresentation() == EShooterPresentation::Suit
			? SuitProceduralValues.Get() : PreSuitProceduralValues.Get();
		if (StateValues)
		{
			return StateValues;
		}
	}
	return FirstPersonProceduralValues;
}

void AWeaponBase::NotifyOutlinePresentationChanged()
{
	if (UOutlierStencilSubsystem* Outlines = CachedOutlineSubsystem.Get())
	{
		Outlines->MarkTeammatesDirty();
	}
}

void AWeaponBase::RefreshProceduralPresentation()
{
	if (!bProceduralOwnerInitialized || CachedProceduralOwner.Get() != WeaponOwner.Get())
	{
		if (AShooterCharacter* PreviousShooter = CachedProceduralShooter.Get())
		{
			PreviousShooter->OnPresentationChanged.RemoveAll(this);
		}
		CachedProceduralOwner = WeaponOwner;
		CachedProceduralShooter = Cast<AShooterCharacter>(WeaponOwner.Get());
		bProceduralOwnerInitialized = true;
		if (AShooterCharacter* Shooter = CachedProceduralShooter.Get())
		{
			Shooter->OnPresentationChanged.AddUObject(this, &AWeaponBase::RefreshProceduralPresentation);
		}
	}
	SelectedProceduralValues = ResolveProceduralValues();
	if (AShooterCharacter* Shooter = CachedProceduralShooter.Get())
	{
		const bool bSuit = Shooter->GetAppliedPresentation() == EShooterPresentation::Suit;
		if (!(bSuit ? SuitProceduralValues : PreSuitProceduralValues))
		{
			OUTLIER_LOG(Weapon, LogTemp, Log, TEXT("[Procedural] Weapon=%s State=%s uses common fallback=%s"),
				*GetName(), bSuit ? TEXT("Suit") : TEXT("PreSuit"), *GetNameSafe(FirstPersonProceduralValues));
		}
	}
}

const UProceduralAnimValues* AWeaponBase::GetFirstPersonProceduralValues() const
{
	// Owner 복제 순서와 초기 장착 전 조회를 보완한다. Cast/연결은 Owner 변경 시에만 수행한다.
	if (!bProceduralOwnerInitialized || CachedProceduralOwner.Get() != WeaponOwner.Get())
	{
		const_cast<AWeaponBase*>(this)->RefreshProceduralPresentation();
	}
	// 에디터 진단에서 DA 참조를 바꿔도 선택이 고착되지 않는다. 비교는 포인터만 사용한다.
	if (SelectedProceduralValues != ResolveProceduralValues())
	{
		const_cast<AWeaponBase*>(this)->RefreshProceduralPresentation();
	}
	return SelectedProceduralValues;
}

void AWeaponBase::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	NotifyOutlinePresentationChanged();
	CachedOutlineSubsystem.Reset();
	if (AShooterCharacter* Shooter = CachedProceduralShooter.Get())
	{
		Shooter->OnPresentationChanged.RemoveAll(this);
	}
	CachedProceduralShooter.Reset();
	CachedProceduralOwner.Reset();
	SelectedProceduralValues = nullptr;
	Super::EndPlay(EndPlayReason);
}

float AWeaponBase::GetUpgradeRecoilMultiplier() const
{
	// 장착/복제 순서가 바뀐 경우에만 기존 Owner 캐시를 갱신한다. 매 발사 시 탐색하지 않는다.
	if (!bProceduralOwnerInitialized || CachedProceduralOwner.Get() != WeaponOwner.Get())
	{
		const_cast<AWeaponBase*>(this)->RefreshProceduralPresentation();
	}
	const AShooterCharacter* Shooter = CachedProceduralShooter.Get();
	return Shooter ? Shooter->GetWeaponRecoilMultiplier() : 1.0f;
}

float AWeaponBase::GetFirstPersonProceduralRecoilMultiplier() const
{
	const UProceduralAnimValues* Values = GetFirstPersonProceduralValues();
	return Values
		? FMath::Max(Values->WeaponValues.FirstPersonRecoilMultiplier, 0.0f)
		: 1.0f;
}

float AWeaponBase::GetThirdPersonProceduralRecoilMultiplier() const
{
	const UProceduralAnimValues* Values = GetFirstPersonProceduralValues();
	return Values
		? FMath::Max(Values->WeaponValues.ThirdPersonRecoilMultiplier, 0.0f)
		: 1.0f;
}

float AWeaponBase::GetThirdPersonProceduralSprintMultiplier() const
{
	const UProceduralAnimValues* Values = GetFirstPersonProceduralValues();
	return Values
		? FMath::Max(Values->WeaponValues.ThirdPersonSprintMultiplier, 0.0f)
		: 1.0f;
}

float AWeaponBase::GetThirdPersonProceduralWallOffsetMultiplier() const
{
	const UProceduralAnimValues* Values = GetFirstPersonProceduralValues();
	return Values
		? FMath::Max(Values->WeaponValues.ThirdPersonWallOffsetMultiplier, 0.0f)
		: 1.0f;
}

void AWeaponBase::SetEquippedCollisionEnabled(bool bEnabled)
{
	const ECollisionEnabled::Type CollisionType = bEnabled
		? ECollisionEnabled::QueryOnly
		: ECollisionEnabled::NoCollision;

	InteractionCollision->SetCollisionEnabled(CollisionType);
	InteractionCollision->SetCollisionResponseToAllChannels(ECR_Ignore);
	InteractionCollision->SetCollisionResponseToChannel(ECC_Visibility, bEnabled ? ECR_Block : ECR_Ignore);
	InteractionCollision->SetGenerateOverlapEvents(false);

	ThirdPersonWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ThirdPersonWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
	ThirdPersonWeaponMesh->SetGenerateOverlapEvents(false);
}

void AWeaponBase::SetPickupPresentation()
{
	NotifyOutlinePresentationChanged();
	FirstPersonWeaponMesh->SetHiddenInGame(true);
	FirstPersonWeaponMesh->SetCastShadow(false);
	FirstPersonWeaponMesh->SetCastHiddenShadow(false);
	FirstPersonWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FirstPersonWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);

	ThirdPersonWeaponMesh->SetHiddenInGame(false);
	ThirdPersonWeaponMesh->SetCastShadow(true);
	ThirdPersonWeaponMesh->SetCastHiddenShadow(false);
	if (ShadowWeaponMesh)
	{
		ShadowWeaponMesh->SetHiddenInGame(true);
		ShadowWeaponMesh->SetCastShadow(false);
		ShadowWeaponMesh->SetCastHiddenShadow(false);
	}
	SetEquippedCollisionEnabled(true);
}

void AWeaponBase::SetStowedPresentation()
{
	NotifyOutlinePresentationChanged();
	if (FirstPersonWeaponMesh)
	{
		FirstPersonWeaponMesh->SetHiddenInGame(true);
		FirstPersonWeaponMesh->SetCastShadow(false);
		FirstPersonWeaponMesh->SetCastHiddenShadow(false);
	}

	if (ThirdPersonWeaponMesh)
	{
		ThirdPersonWeaponMesh->SetHiddenInGame(true);
		ThirdPersonWeaponMesh->SetCastShadow(false);
		ThirdPersonWeaponMesh->SetCastHiddenShadow(false);
	}

	if (ShadowWeaponMesh)
	{
		ShadowWeaponMesh->SetHiddenInGame(true);
		ShadowWeaponMesh->SetCastShadow(false);
		ShadowWeaponMesh->SetCastHiddenShadow(false);
	}

	SetEquippedCollisionEnabled(false);
}

void AWeaponBase::SetEquippedPresentation()
{
	NotifyOutlinePresentationChanged();
	FirstPersonWeaponMesh->SetHiddenInGame(false);
	FirstPersonWeaponMesh->SetCastShadow(false);
	FirstPersonWeaponMesh->SetCastHiddenShadow(false);
	FirstPersonWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	FirstPersonWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);

	ThirdPersonWeaponMesh->SetHiddenInGame(false);
	ThirdPersonWeaponMesh->SetCastShadow(true);
	ThirdPersonWeaponMesh->SetCastHiddenShadow(true);
	RefreshShadowWeaponPresentation();
	SetEquippedCollisionEnabled(false);
}

void AWeaponBase::CollectStealthMeshes(
	TArray<UMeshComponent*>& OutFirstPersonMeshes,
	TArray<UMeshComponent*>& OutThirdPersonMeshes) const
{
	// 은신 머티리얼/스텐실 적용과 원상복구는 UMaterialPostProcessSubsystem 이 전담한다.
	// 무기는 자기 메시가 1인칭인지 3인칭인지만 답한다.
	TArray<UMeshComponent*> MeshComponents;
	GetComponents<UMeshComponent>(MeshComponents);

	for (UMeshComponent* MeshComponent : MeshComponents)
	{
		if (!MeshComponent)
		{
			continue;
		}

		if (MeshComponent == FirstPersonWeaponMesh
			|| (FirstPersonWeaponMesh && MeshComponent->IsAttachedTo(FirstPersonWeaponMesh)))
		{
			OutFirstPersonMeshes.Add(MeshComponent);
		}
		else if (MeshComponent == ThirdPersonWeaponMesh
			|| (ThirdPersonWeaponMesh && MeshComponent->IsAttachedTo(ThirdPersonWeaponMesh)))
		{
			OutThirdPersonMeshes.Add(MeshComponent);
		}
	}
}

void AWeaponBase::RefreshShadowWeaponPresentation()
{
	if (!ShadowWeaponMesh)
	{
		return;
	}

	AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner);
	const bool bLocalView = Shooter && Shooter->IsLocallyControlled();

	if (!ShadowWeaponMesh->GetSkeletalMeshAsset() && ThirdPersonWeaponMesh)
	{
		ShadowWeaponMesh->SetSkeletalMeshAsset(ThirdPersonWeaponMesh->GetSkeletalMeshAsset());
	}

	if (ThirdPersonWeaponMesh)
	{
		ShadowWeaponMesh->SetLeaderPoseComponent(ThirdPersonWeaponMesh);
		ThirdPersonWeaponMesh->SetCastShadow(!bLocalView);
		ThirdPersonWeaponMesh->SetCastHiddenShadow(false);
	}

	ShadowWeaponMesh->SetHiddenInGame(true);
	ShadowWeaponMesh->SetVisibility(true, true);
	ShadowWeaponMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	ShadowWeaponMesh->SetCollisionResponseToAllChannels(ECR_Ignore);
	ShadowWeaponMesh->SetGenerateOverlapEvents(false);
	ShadowWeaponMesh->SetOwnerNoSee(false);
	ShadowWeaponMesh->SetOnlyOwnerSee(false);
	ShadowWeaponMesh->SetRenderInMainPass(true);
	ShadowWeaponMesh->SetRenderInDepthPass(false);
	ShadowWeaponMesh->SetCastShadow(bLocalView);
	ShadowWeaponMesh->SetCastHiddenShadow(bLocalView);
	ShadowWeaponMesh->SetComponentTickEnabled(bLocalView);
}

void AWeaponBase::ApplyReplicatedPresentation()
{
	if (bIsEquipped)
	{
		AttachWeaponMeshesToOwner(this, WeaponOwner);

		// SetEquippedPresentation() 이 아니라 virtual 인 ShowEquippedPresentation() 을 부른다.
		// 전자는 AWeaponBase 의 무기 메시 3개만 건드리고, ARangedWeaponBase 의 sight / 탄창 /
		// 과충전 동기화는 후자에만 있다. 원래 클라에서 그걸 켜주던 유일한 경로가
		// equip 몽타주의 AnimNotify_AttachWeapon 이었는데, 리로드 복원은 몽타주를
		// 건너뛰므로 아무도 안 켜줘서 sight 가 사라진 채로 남았다.
		ShowEquippedPresentation();
		return;
	}

	// 소유자는 있는데 손에 들지 않은 상태 (비활성 슬롯).
	// OnUnequipped 가 bIsEquipped 만 내리고 WeaponOwner 는 남겨두므로 이 조합이 "권총집"을 뜻한다.
	// (OnDropped / OnOwnerLost 는 WeaponOwner 까지 지우므로 아래 월드 픽업 경로로 간다.)
	// 이 분기가 없으면 아래로 내려가 메시를 캐릭터에서 떼고 액터 루트에 붙인 뒤
	// SetPickupPresentation() 으로 보이게 만들어서, 소유 중인 무기가 액터 위치
	// (= 주웠거나 복원된 자리)에 떨어져 있는 것처럼 보인다.
	if (WeaponOwner)
	{
		AttachWeaponMeshesToOwner(this, WeaponOwner);
		SetStowedPresentation();
		return;
	}


	FirstPersonWeaponMesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	ThirdPersonWeaponMesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	if (ShadowWeaponMesh)
	{
		ShadowWeaponMesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	}

	FirstPersonWeaponMesh->AttachToComponent(
		SceneRoot,
		FAttachmentTransformRules::SnapToTargetNotIncludingScale
	);

	ThirdPersonWeaponMesh->AttachToComponent(
		SceneRoot,
		FAttachmentTransformRules::SnapToTargetNotIncludingScale
	);
	if (ShadowWeaponMesh)
	{
		ShadowWeaponMesh->AttachToComponent(
			SceneRoot,
			FAttachmentTransformRules::SnapToTargetNotIncludingScale
		);
	}

	SetPickupPresentation();
}

void AWeaponBase::OnRep_EquippedState()
{
	RefreshProceduralPresentation();
	ApplyReplicatedPresentation();
}

void AWeaponBase::BeginPlay()
{
	Super::BeginPlay();
	if (GetNetMode() != NM_DedicatedServer)
	{
		CachedOutlineSubsystem = GetWorld()->GetSubsystem<UOutlierStencilSubsystem>();
		NotifyOutlinePresentationChanged();
	}

	EnsureWeaponDataInitialized();
	CachedAudioSubsystem = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>() : nullptr;
	CachedVisualSubsystem = GetWorld()->GetSubsystem<UVisualEventSubsystem>();
	if (!ImpactAudioContextTag.IsValid())
	{
		// 레이저 타입 분리 후에도 전용 태그가 없는 무기의 기존 명중음을 유지한다.
		const bool bUsesRifleImpactAudio = WeaponType == EWeaponType::Rifle || WeaponType == EWeaponType::Laser;
		const TCHAR* Context = WeaponType == EWeaponType::Pistol ? TEXT("Audio.Context.Player.01.Type.Pistol.Hit")
			: bUsesRifleImpactAudio ? TEXT("Audio.Context.Player.01.Type.Rifle.Hit")
			: WeaponType == EWeaponType::Melee ? TEXT("Audio.Context.Player.01.Type.Melee.Hit") : nullptr;
		if (Context)
		{
			ImpactAudioContextTag = FGameplayTag::RequestGameplayTag(FName(Context));
		}
	}
}

uint8 AWeaponBase::ResolveSurfaceImpact(const FHitResult& Hit, bool* bResolvedMaterial)
{
	if (bResolvedMaterial) *bResolvedMaterial = false;
	const uint8 OriginalSurface = static_cast<uint8>(UPhysicalMaterial::DetermineSurfaceType(Hit.PhysMaterial.Get()));
	UStaticMeshComponent* Component = Cast<UStaticMeshComponent>(Hit.GetComponent());
	static const IConsoleVariable* DebugTags = IConsoleManager::Get().FindConsoleVariable(TEXT("Outlier.Audio.DebugTags"));
	auto ReportSurface = [&](const TCHAR* Reason, uint8 Surface, const FHitResult* MaterialHit = nullptr)
	{
		if (DebugTags && DebugTags->GetInt() != 0)
		{
			UE_LOG(LogOutlier, Log, TEXT("[AudioTags][WeaponSurface] Actor='%s' Component='%s' Reason='%s' OriginalPM='%s' QueryPM='%s' OriginalSurface=%d Surface=%d QueryBlocking=%d Face=%d Point=%s"),
				*GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()), Reason,
				*GetNameSafe(Hit.PhysMaterial.Get()), *GetNameSafe(MaterialHit ? MaterialHit->PhysMaterial.Get() : nullptr),
				OriginalSurface, Surface, MaterialHit && MaterialHit->bBlockingHit,
				MaterialHit ? MaterialHit->FaceIndex : INDEX_NONE, *Hit.ImpactPoint.ToString());
		}
		return Surface;
	};
	if (!Hit.bBlockingHit || Hit.bStartPenetrating || !IsValid(Component)
		|| Hit.ImpactPoint.ContainsNaN() || Hit.ImpactNormal.ContainsNaN())
	{
		return ReportSurface(TEXT("IneligibleHit"), OriginalSurface);
	}
	const FVector Normal = Hit.ImpactNormal.GetSafeNormal();
	if (Normal.IsNearlyZero())
	{
		return ReportSurface(TEXT("InvalidNormal"), OriginalSurface);
	}

	// 명중 판정을 다시 하지 않는다. 맞은 컴포넌트의 표면만 앞뒤 5cm 안에서 한 번 확인한다.
	TRACE_CPUPROFILER_EVENT_SCOPE(WeaponSurfaceMaterial);
	constexpr float TraceHalfLength = 5.0f;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(WeaponSurfaceMaterial), true);
	Params.bReturnPhysicalMaterial = true;
	FHitResult MaterialHit;
	if (Component->LineTraceComponent(MaterialHit, Hit.ImpactPoint + Normal * TraceHalfLength,
		Hit.ImpactPoint - Normal * TraceHalfLength, Params)
		&& !MaterialHit.bStartPenetrating
		&& MaterialHit.GetComponent() == Component && MaterialHit.PhysMaterial.IsValid())
	{
		// 컴포넌트 조회는 성공해도 내부 Touch 변환 때문에 bBlockingHit가 false일 수 있다.
		// 원래 공격의 Blocking 판정은 위에서 확인했고, 보완 조회는 반환값으로 성공을 판단한다.
		// 유효한 Default 재질도 조회 성공이다. 실패했을 때만 원래 재질을 사용한다.
		if (bResolvedMaterial) *bResolvedMaterial = true;
		return ReportSurface(TEXT("ComplexMaterial"),
			static_cast<uint8>(UPhysicalMaterial::DetermineSurfaceType(MaterialHit.PhysMaterial.Get())), &MaterialHit);
	}
	return ReportSurface(TEXT("QueryFallback"), OriginalSurface, &MaterialHit);
}

void AWeaponBase::PlaySurfaceImpactSound(const FHitResult& Hit, uint8 Surface, bool bUseSurfaceContext)
{
	if (!HasAuthority() || !CachedAudioSubsystem)
	{
		return;
	}
	const IVisualEffectProvider* Provider = Cast<IVisualEffectProvider>(Hit.GetActor());
	// 환경 표면음 대상이 아니면 태그 후보를 비워 대상 Provider의 고유 피격음만 사용한다.
	// 사운드 후보는 서버에서 한 번만 선택한다. Provider는 태그 후보가 모두 없을 때만 사용한다.
	CachedAudioSubsystem->PlaySurfaceAtLocationFromServer(
		WeaponOwner ? static_cast<AActor*>(WeaponOwner.Get()) : this,
		FGameplayTag::RequestGameplayTag(FName(TEXT("Audio.Type.Weapon"))),
		bUseSurfaceContext ? ImpactAudioContextTag : FGameplayTag(),
		static_cast<EPhysicalSurface>(Surface), Hit.ImpactPoint,
		Provider ? Provider->GetVisualEventSet().SoundDef : nullptr);
}

void AWeaponBase::PlaySurfaceImpactVisual(const FVector& Location, const FVector& Normal, AActor* HitActor,
	uint8 Surface, FGameplayTag Context, UProjectionMarkDefinition* FallbackDecal)
{
	if (GetNetMode() == NM_DedicatedServer || !CachedVisualSubsystem)
	{
		return;
	}
	FVisualEventSet Fallback;
	if (IVisualEffectProvider* Provider = Cast<IVisualEffectProvider>(HitActor))
	{
		Fallback = Provider->GetVisualEventSet();
	}
	if (!Fallback.DecalDef || !Fallback.DecalDef->DecalMaterial)
	{
		Fallback.DecalDef = FallbackDecal;
	}
	// 사운드는 서버 전달 경로가 담당한다. 여기서는 데칼/VFX만 항목별로 보완한다.
	Fallback.SoundDef = nullptr;
	TArray<FGameplayTag> Contexts;
	if (CachedAudioSubsystem)
	{
		CachedAudioSubsystem->GetSurfaceContextCandidates(Context, static_cast<EPhysicalSurface>(Surface), Contexts);
	}
	CachedVisualSubsystem->PlayTaggedEffectsAtLocation(Contexts, Location, Normal.GetSafeNormal().Rotation(), Fallback);
}

bool AWeaponBase::CanAttack() const
{
	return WeaponOwner != nullptr
		&& bIsEquipped;
}

bool AWeaponBase::CanBePickedUpBy(const AFirstPersonCharacter* Interactor) const
{
	if (!Interactor || bIsEquipped || bPickupConsumed || WeaponOwner != nullptr || IsPendingKillPending())
	{
		return false;
	}

	if (DropPickupBlockedInteractor.Get() == Interactor
		&& GetWorld()
		&& GetWorld()->GetTimeSeconds() < DropPickupBlockedUntilTime)
	{
		return false;
	}
	const FGameplayTagContainer PlayerCharacterInteractTag = Interactor->GetOwnedGameplayTagsForQuery();

	if(!PlayerCharacterInteractTag.IsEmpty() && !InteractableComponent->CanInteract(PlayerCharacterInteractTag))
	{
		return false;
	}
	return true;
}

void AWeaponBase::StartAttack()
{
	if (!HasAuthority())
	{
		UE_LOG(LogTemp, Warning, TEXT("%s [%s] StartAttack blocked: client call"), OutlierNet::GetNetPrefix(this), *GetName());
		return;
	}

	if (!CanAttack())
	{
		UE_LOG(LogTemp, Warning, TEXT("%s [%s] StartAttack blocked Owner=%s Equipped=%d"), OutlierNet::GetNetPrefix(this), *GetName(), *GetNameSafe(WeaponOwner), bIsEquipped ? 1 : 0);
		return;
	}

	bIsAttacking = true;
	OUTLIER_LOG(Weapon, LogTemp, Log, TEXT("%s [%s] StartAttack Owner=%s"), OutlierNet::GetNetPrefix(this), *GetName(), *GetNameSafe(WeaponOwner));
}

void AWeaponBase::StopAttack()
{
	if (!bIsAttacking)
	{
		return;
	}

	bIsAttacking = false;

	if (AShooterCharacter* Shooter = Cast<AShooterCharacter>(WeaponOwner))
	{
		Shooter->HandleWeaponAttackStoppedInternal();
	}
}

void AWeaponBase::PerformAttack()
{
	UE_LOG(LogTemp, Warning, TEXT("%s [%s] PerformAttack called on base weapon"), OutlierNet::GetNetPrefix(this), *GetName());

	bIsAttacking = false;
}

void AWeaponBase::OnEquipped(ACharacter* NewOwner)
{
	EnsureWeaponDataInitialized();

	if (!NewOwner)
	{
		UE_LOG(LogTemp, Warning, TEXT("%s [%s] OnEquipped failed: owner is null"), OutlierNet::GetNetPrefix(this), *GetName());
		return;
	}

	WeaponOwner = NewOwner;
	RefreshProceduralPresentation();
	bIsEquipped = true;
	bIsAttacking = false;
	DropPickupBlockedInteractor = nullptr;
	DropPickupBlockedUntilTime = 0.0f;

	SetOwner(NewOwner);
	AttachWeaponMeshesToOwner(this, NewOwner);

	// Equip 몽타주 Notify 전까지 1P 무기는 숨겨둘 수도 있음
	if (FirstPersonWeaponMesh)
	{
		FirstPersonWeaponMesh->SetHiddenInGame(true);
	}

	if (ThirdPersonWeaponMesh)
	{
		ThirdPersonWeaponMesh->SetHiddenInGame(true);
	}

	if (ShadowWeaponMesh)
	{
		ShadowWeaponMesh->SetHiddenInGame(true);
		ShadowWeaponMesh->SetCastShadow(false);
		ShadowWeaponMesh->SetCastHiddenShadow(false);
	}

	OUTLIER_LOG(Weapon, LogTemp, Log, TEXT("%s [%s] OnEquipped Owner=%s"), OutlierNet::GetNetPrefix(this), *GetName(), *GetNameSafe(NewOwner));
	ForceNetUpdate();
}

void AWeaponBase::AttachWeaponMeshesToOwner(AWeaponBase* Weapon, ACharacter* NewOwner)
{
	if (!Weapon || !NewOwner)
	{
		return;
	}
	// 실제 재수집은 다음 subsystem 갱신에서 수행하므로 부착 중간 상태를 렌더러에 넘기지 않는다.
	Weapon->NotifyOutlinePresentationChanged();

	if (APartnerCharacter* Partner = Cast<APartnerCharacter>(NewOwner))
	{
		// 기존 BP의 렌더링 설정과 무관하게 Partner의 1인칭 총은 전용 투영을 사용한다.
		Weapon->GetFirstPersonWeaponMesh()->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson);

		const FAttachmentTransformRules PartnerAttachRules =
			FAttachmentTransformRules::SnapToTargetNotIncludingScale;
		const FName FirstPersonSocketName = Partner->GetFirstPersonWeaponAttachSocketName();
		const FName ThirdPersonSocketName = Partner->GetThirdPersonWeaponAttachSocketName();

		if (USkeletalMeshComponent* FirstPersonReferenceMesh = Partner->GetFirstPersonMesh())
		{
			USceneComponent* FirstPersonParent = Partner->GetFirstPersonWeaponRoot();
			const bool bSocketExists = FirstPersonReferenceMesh->DoesSocketExist(FirstPersonSocketName);
			USkeletalMesh* ReferenceMeshAsset = FirstPersonReferenceMesh->GetSkeletalMeshAsset();
			if (FirstPersonParent && bSocketExists && ReferenceMeshAsset)
			{
				// 장착 순간의 자세는 제외하고 기준 포즈와 소켓에 지정한 위치·회전을 유지한다.
				const APartnerCharacter* Defaults = Partner->GetClass()->GetDefaultObject<APartnerCharacter>();
				const FTransform SocketReferenceTransform(
					ReferenceMeshAsset->GetComposedRefPoseMatrix(FirstPersonSocketName));
				const FTransform CameraRelativeTransform = SocketReferenceTransform
					* Defaults->GetFirstPersonMesh()->GetRelativeTransform()
					* Defaults->GetFirstPersonViewModelRoot()->GetRelativeTransform();
				FirstPersonParent->SetRelativeLocationAndRotation(
					CameraRelativeTransform.GetLocation(), CameraRelativeTransform.GetRotation());
			}

			if (FirstPersonParent)
			{
				Weapon->GetFirstPersonWeaponMesh()->AttachToComponent(
					FirstPersonParent,
					PartnerAttachRules);
			}

			OUTLIER_LOG(Weapon,
				LogTemp,
				Log,
				TEXT("[PartnerWeaponAttach][FP] Weapon=%s Mesh=%s StableRoot=%s ReferenceMesh=%s Socket=%s Exists=%d"),
				*GetNameSafe(Weapon),
				*GetNameSafe(Weapon->GetFirstPersonWeaponMesh()),
				*GetNameSafe(FirstPersonParent),
				*GetNameSafe(FirstPersonReferenceMesh),
				*FirstPersonSocketName.ToString(),
				bSocketExists ? 1 : 0);
		}

		if (USkeletalMeshComponent* ThirdPersonParent = Partner->GetMesh())
		{
			Weapon->GetThirdPersonWeaponMesh()->AttachToComponent(
				ThirdPersonParent,
				PartnerAttachRules,
				ThirdPersonSocketName);

			OUTLIER_LOG(Weapon,
				LogTemp,
				Log,
				TEXT("[PartnerWeaponAttach][TP] Weapon=%s Mesh=%s Parent=%s Socket=%s Exists=%d"),
				*GetNameSafe(Weapon),
				*GetNameSafe(Weapon->GetThirdPersonWeaponMesh()),
				*GetNameSafe(ThirdPersonParent),
				*ThirdPersonSocketName.ToString(),
				ThirdPersonParent->DoesSocketExist(ThirdPersonSocketName) ? 1 : 0);
		}

		return;
	}

	AShooterCharacter* Shooter = Cast<AShooterCharacter>(NewOwner);
	if (!Shooter)
	{
		return;
	}

	const EWeaponType EquippedWeaponType = Weapon->GetWeaponType();
	FName FirstPersonSocketName = Shooter->GetFirstPersonWeaponSocketByType(EquippedWeaponType);
	FName ThirdPersonSocketName = Shooter->GetThirdPersonWeaponSocketByType(EquippedWeaponType);
	const FAttachmentTransformRules WeaponAttachRules(
		EAttachmentRule::KeepRelative,
		EAttachmentRule::KeepRelative,
		EAttachmentRule::SnapToTarget,
		false
	);

	if (USkeletalMeshComponent* FirstPersonParent = Shooter->GetFirstPersonMesh())
	{
		Weapon->GetFirstPersonWeaponMesh()->AttachToComponent(
			FirstPersonParent,
			WeaponAttachRules,
			FirstPersonSocketName
		);

		if (OUTLIER_LOG_ACTIVE(Weapon, LogTemp, Log))
		{
			const bool bHasFirstPersonSocket = FirstPersonParent->DoesSocketExist(FirstPersonSocketName);
			const FTransform FirstPersonSocketTransform =
				FirstPersonParent->GetSocketTransform(FirstPersonSocketName, RTS_Component);
			const FTransform FirstPersonWeaponRelativeTransform =
				Weapon->GetFirstPersonWeaponMesh()->GetRelativeTransform();
			OUTLIER_LOG(Weapon,
				LogTemp,
				Log,
				TEXT("[WeaponAttach][FP] Weapon=%s Type=%d Parent=%s Socket=%s Exists=%d SocketLoc=%s SocketRot=%s WeaponRelLoc=%s WeaponRelRot=%s"),
				*GetNameSafe(Weapon),
				static_cast<int32>(EquippedWeaponType),
				*GetNameSafe(FirstPersonParent),
				*FirstPersonSocketName.ToString(),
				bHasFirstPersonSocket ? 1 : 0,
				*FirstPersonSocketTransform.GetLocation().ToCompactString(),
				*FirstPersonSocketTransform.Rotator().ToCompactString(),
				*FirstPersonWeaponRelativeTransform.GetLocation().ToCompactString(),
				*FirstPersonWeaponRelativeTransform.Rotator().ToCompactString()
			);
		}
	}

	if (USkeletalMeshComponent* ThirdPersonParent = Shooter->GetMesh())
	{
		Weapon->GetThirdPersonWeaponMesh()->AttachToComponent(
			ThirdPersonParent,
			WeaponAttachRules,
			ThirdPersonSocketName
		);

		if (OUTLIER_LOG_ACTIVE(Weapon, LogTemp, Log))
		{
			const bool bHasThirdPersonSocket = ThirdPersonParent->DoesSocketExist(ThirdPersonSocketName);
			const FTransform ThirdPersonSocketTransform =
				ThirdPersonParent->GetSocketTransform(ThirdPersonSocketName, RTS_Component);
			const FTransform ThirdPersonWeaponRelativeTransform =
				Weapon->GetThirdPersonWeaponMesh()->GetRelativeTransform();
			OUTLIER_LOG(Weapon,
				LogTemp,
				Log,
				TEXT("[WeaponAttach][TP] Weapon=%s Type=%d Parent=%s Socket=%s Exists=%d SocketLoc=%s SocketRot=%s WeaponRelLoc=%s WeaponRelRot=%s"),
				*GetNameSafe(Weapon),
				static_cast<int32>(EquippedWeaponType),
				*GetNameSafe(ThirdPersonParent),
				*ThirdPersonSocketName.ToString(),
				bHasThirdPersonSocket ? 1 : 0,
				*ThirdPersonSocketTransform.GetLocation().ToCompactString(),
				*ThirdPersonSocketTransform.Rotator().ToCompactString(),
				*ThirdPersonWeaponRelativeTransform.GetLocation().ToCompactString(),
				*ThirdPersonWeaponRelativeTransform.Rotator().ToCompactString()
			);
		}
	}

	if (USkeletalMeshComponent* ShadowParent = Shooter->GetShadowMesh())
	{
		Weapon->GetShadowWeaponMesh()->AttachToComponent(
			ShadowParent,
			WeaponAttachRules,
			ThirdPersonSocketName
		);
		Weapon->RefreshShadowWeaponPresentation();
	}

	OUTLIER_LOG(Weapon,
		LogTemp,
		Log,
		TEXT("[WeaponAttach] FP Socket=%s TP Socket=%s FPParent=%s TPParent=%s"),
		*FirstPersonSocketName.ToString(),
		*ThirdPersonSocketName.ToString(),
		*GetNameSafe(Shooter->GetFirstPersonMesh()),
		*GetNameSafe(Shooter->GetMesh())
	);
}

void AWeaponBase::AttachWeaponMeshesToOwnerMeshes()
{
	ACharacter* CharacterOwner = Cast<ACharacter>(WeaponOwner);
	if (!CharacterOwner)
	{
		return;
	}

	OUTLIER_LOG(Weapon,
		LogTemp,
		Log,
		TEXT("[WeaponAttach] Weapon=%s Owner=%s FP=%s TP=%s"),
		*GetNameSafe(this),
		*GetNameSafe(CharacterOwner),
		*GetNameSafe(FirstPersonWeaponMesh),
		*GetNameSafe(ThirdPersonWeaponMesh)
	);

	AttachWeaponMeshesToOwner(this, CharacterOwner);
}

void AWeaponBase::ShowEquippedPresentation()
{
	SetEquippedPresentation();
}

void AWeaponBase::OnUnequipped()
{
	RefreshProceduralPresentation();
	StopAttack();

	bIsEquipped = false;
	bIsAttacking = false;

	SetStowedPresentation();

	// OnEquipped / OnDropped 와 달리 여기만 빠져 있었다. 스토우 전이가 원격 클라에
	// 늦게(혹은 안) 도착하면 그 클라에서는 무기가 손에 든 상태로 남는다.
	ForceNetUpdate();

	OUTLIER_LOG(Weapon, LogTemp, Log, TEXT("%s [%s] OnUnequipped"), OutlierNet::GetNetPrefix(this), *GetName());
}

void AWeaponBase::OnDropped(const FTransform& DropTransform, AFirstPersonCharacter* DroppedBy)
{
	StopAttack();

	bIsEquipped = false;
	bIsAttacking = false;
	WeaponOwner = nullptr;
	RefreshProceduralPresentation();
	DropPickupBlockedInteractor = DroppedBy;
	DropPickupBlockedUntilTime = GetWorld()
		? GetWorld()->GetTimeSeconds() + DropInstigatorPickupBlockDuration
		: 0.0f;

	FirstPersonWeaponMesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	ThirdPersonWeaponMesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	if (ShadowWeaponMesh)
	{
		ShadowWeaponMesh->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	}

	FirstPersonWeaponMesh->AttachToComponent(
		SceneRoot,
		FAttachmentTransformRules::SnapToTargetNotIncludingScale
	);

	ThirdPersonWeaponMesh->AttachToComponent(
		SceneRoot,
		FAttachmentTransformRules::SnapToTargetNotIncludingScale
	);
	if (ShadowWeaponMesh)
	{
		ShadowWeaponMesh->AttachToComponent(
			SceneRoot,
			FAttachmentTransformRules::SnapToTargetNotIncludingScale
		);
	}

	SetActorTransform(DropTransform, false, nullptr, ETeleportType::TeleportPhysics);
	SetPickupPresentation();
	SetOwner(nullptr);

	OUTLIER_LOG(Weapon,
		LogTemp,
		Log,
		TEXT("%s [%s] OnDropped BlockedInteractor=%s Until=%.2f"),
		OutlierNet::GetNetPrefix(this),
		*GetName(),
		*GetNameSafe(DroppedBy),
		DropPickupBlockedUntilTime);
	ForceNetUpdate();
}

bool AWeaponBase::Interact(class AFirstPersonCharacter* Interactor)
{
	OutlierFirstPickup::FScope PickupScope(TEXT("Interact"), this);
	if (!Interactor)
	{
		UE_LOG(LogTemp, Warning, TEXT("%s [%s] Interact blocked: interactor is null"), OutlierNet::GetNetPrefix(this), *GetName());
		return false;
	}

	if (!CanBePickedUpBy(Interactor))
	{
		OUTLIER_LOG(Weapon,
			LogTemp,
			Log,
			TEXT("%s [%s] Interact blocked Owner=%s Equipped=%d Interactor=%s"),
			OutlierNet::GetNetPrefix(this),
			*GetName(),
			*GetNameSafe(WeaponOwner),
			bIsEquipped ? 1 : 0,
			*GetNameSafe(Interactor));
		return false;
	}

	OUTLIER_LOG(Weapon, LogTemp, Log, TEXT("%s [%s] Interact Interactor=%s"), OutlierNet::GetNetPrefix(this), *GetName(), *GetNameSafe(Interactor));

	// 이 액터를 그대로 넘기지 않는다. 배치 액터의 ULevel 소속은 런타임에 옮길 수 없어
	// Gameplay 서브레벨 리로드 때 장착한 무기까지 사라질 수 있다.
	// 지급 클래스로 PersistentLevel 에 하나 만들어 넘기고,
	// 원본은 소비 처리한다 (일회성 획득이므로 월드에 남아서도 안 된다).
	const TSubclassOf<AWeaponBase> GrantedClass = GetGrantedWeaponClass();
	if (!GrantedClass)
	{
		UE_LOG(LogTemp, Error,
			TEXT("%s [%s] Interact failed: no granted weapon class"),
			OutlierNet::GetNetPrefix(this), *GetName());
		return false;
	}
	AWeaponBase* GrantedWeapon = SpawnLoadoutWeapon(GetWorld(), GrantedClass, Interactor);
	if (!GrantedWeapon)
	{
		UE_LOG(LogTemp, Error,
			TEXT("%s [%s] Interact failed: could not spawn owned copy"),
			OutlierNet::GetNetPrefix(this), *GetName());
		return false;
	}

	Interactor->EquipWeapon(GrantedWeapon);

	if (Interactor->GetCurrentWeapon() != GrantedWeapon)
	{
		// 장착이 거절됐다. 방금 만든 사본만 정리하고 원본은 월드에 그대로 둔다.
		UE_LOG(LogTemp, Warning,
			TEXT("%s [%s] Interact rejected by %s; discarding spawned copy"),
			OutlierNet::GetNetPrefix(this), *GetName(), *GetNameSafe(Interactor));
		GrantedWeapon->Destroy();
		return false;
	}

	ConsumePickup();
	return true;
}

UInteractableComponent* AWeaponBase::GetInteractableComponent() const
{
	return InteractableComponent;
}

void AWeaponBase::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AWeaponBase, WeaponOwner);
	DOREPLIFETIME(AWeaponBase, bIsEquipped);
}

AWeaponBase* AWeaponBase::SpawnLoadoutWeapon(
	UWorld* World, TSubclassOf<AWeaponBase> WeaponClass, ACharacter* OwnerCharacter)
{
	OutlierFirstPickup::FScope SpawnScope(TEXT("SpawnOwnedCopy"), WeaponClass.Get());
	if (!World || !WeaponClass || !OwnerCharacter)
	{
		return nullptr;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.Owner = OwnerCharacter;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	// OverrideLevel 을 주지 않는다 -> PersistentLevel.
	// 플레이어 소유 무기는 배치 Gameplay 서브레벨의 언로드에 묶이지 않아야 한다.
	// SpawnPoint는 배치된 서브레벨과 함께 내려가지만, 소유 무기는 별도 수명으로 관리한다.

	return World->SpawnActor<AWeaponBase>(
		WeaponClass, OwnerCharacter->GetActorTransform(), SpawnParams);
}

void AWeaponBase::ConsumePickup()
{
	bPickupConsumed = true;
	SetActorEnableCollision(false);
	SetActorHiddenInGame(true);
	ForceNetUpdate();

	// 즉시 Destroy 하지 않는다. ServerInteract 는 Interact() 가 true 를 돌려준 뒤에도
	// 이 액터의 InteractableComponent 로 CommitHoldInteraction 을 부르고, 액터 참조를
	// ClientOnInteractSucceeded 로 복제한다. 한 틱 미뤄야 그 뒷단이 살아 있는 객체를 본다.
	GetWorldTimerManager().SetTimerForNextTick(this, &AWeaponBase::DestroyAfterPickup);
}

void AWeaponBase::DestroyAfterPickup()
{
	if (HasAuthority() && !IsActorBeingDestroyed())
	{
		Destroy();
	}
}

void AWeaponBase::OnOwnerLost()
{
	StopAttack();

	bIsEquipped = false;
	bIsAttacking = false;
	WeaponOwner = nullptr;
	RefreshProceduralPresentation();
	SetOwner(nullptr);

	// 무기는 일회성이다 — 소유자를 잃으면 월드에 남기지 않고 파괴한다.
	// 다시 필요해지면 PlayerState의 로드아웃 스냅샷이 클래스로부터 재생성한다.
	// 예전에는 스폰포인트 유무로 파괴/은닉이 갈렸는데, 은닉 쪽은 되돌리는 경로가 없어서
	// 리로드 한 번이면 보이지도 주울 수도 없는 액터가 그 자리에 영구히 남았다.
	if (!IsActorBeingDestroyed())
	{
		Destroy();
	}
}
