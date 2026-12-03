#include "GAS/Cues/OutlierStunCueNotify.h"

#include "Components/MeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/Character.h"
#include "Enemy/EnemyBase.h"
#include "Enemy/VECDrone.h"
#include "Enemy/VECDroneMovementComponent.h"
#include "Engine/Texture.h"
#include "MaterialShared.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "NiagaraComponent.h"
#include "NiagaraComponentPoolMethodEnum.h"

DEFINE_LOG_CATEGORY_STATIC(LogOutlierStunOverlay, Log, All);

namespace
{
const FName DroneStunAmountParameter(TEXT("StunAmount"));
constexpr float DroneStunAmbientAmount = 0.25f;
constexpr float DroneNiagaraPulseThreshold = 0.35f;
}

AOutlierStunCueNotify::AOutlierStunCueNotify()
{
	DeriveGameplayCueTagFromAssetName();

	// Different stun sources share one visual instance on the affected actor.
	bUniqueInstancePerInstigator = false;
	bUniqueInstancePerSourceObject = false;
	bAllowMultipleOnActiveEvents = false;
	bAllowMultipleWhileActiveEvents = false;
	bAutoAttachToOwner = true;
	bAutoDestroyOnRemove = true;
	DefaultPlacementInfo.AttachPolicy = EGameplayCueNotify_AttachPolicy::AttachToTarget;
}

void AOutlierStunCueNotify::DeriveGameplayCueTagFromAssetName()
{
	// UE's asset-name fallback restores an inherited tag without restoring its
	// registry name. This cue always represents the shared Stun GE, regardless
	// of the Blueprint's name, so keep both values synchronized.
	GameplayCueTag = OutlierGameplayTags::Cue::Status::Stun();
	GameplayCueName = GameplayCueTag.GetTagName();
}

bool AOutlierStunCueNotify::WhileActive_Implementation(AActor* Target, const FGameplayCueParameters& Parameters)
{
	const bool bResult = Super::WhileActive_Implementation(Target, Parameters);
	if (!bLoopingEffectsRemoved && GetNetMode() != NM_DedicatedServer)
	{
		ApplyOverlayMaterials(Target);
		const AVECDrone* Drone = Cast<AVECDrone>(Target);
		if (Drone && !ShakingDrone.IsValid())
		{
			DronePulseSystems.Reset();
			for (UFXSystemComponent* Effect : LoopingSpawnResults.FxSystemComponents)
			{
				UNiagaraComponent* Niagara = Cast<UNiagaraComponent>(Effect);
				if (IsValid(Niagara) && Niagara->PoolingMethod != ENCPoolMethod::FreeInPool
					&& Niagara->GetRenderingEnabled() && Niagara->IsVisible() && !Niagara->bHiddenInGame)
				{
					DronePulseSystems.Add(Niagara);
					Niagara->OnSystemFinished.AddUniqueDynamic(this, &AOutlierStunCueNotify::OnDroneNiagaraFinished);
				}
			}
			UVECDroneMovementComponent* Movement = Drone->GetVECMovementComponent();
			if (Movement && Movement->StartStunShake(this, DroneShakePeriod, DroneShakeLocalDirection,
				DroneShakeTiltDegrees, DroneShakeRecoverySpeed))
			{
				ShakingDrone = Movement;
			}
		}
	}
	return bResult;
}

bool AOutlierStunCueNotify::OnRemove_Implementation(AActor* Target, const FGameplayCueParameters& Parameters)
{
	StopDroneShake();
	RestoreOverlayMaterials();
	return Super::OnRemove_Implementation(Target, Parameters);
}

bool AOutlierStunCueNotify::Recycle()
{
	StopDroneShake();
	RestoreOverlayMaterials();
	return Super::Recycle();
}

void AOutlierStunCueNotify::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	StopDroneShake();
	RestoreOverlayMaterials();
	Super::EndPlay(EndPlayReason);
}

void AOutlierStunCueNotify::UpdateDroneElectricPulse(float Strength)
{
	const bool bShowNiagara = Strength >= DroneNiagaraPulseThreshold;
	const bool bWasShowingNiagara = LastDronePulseStrength >= DroneNiagaraPulseThreshold;
	if (bShowNiagara != bWasShowingNiagara)
	{
		// 월드 매니저가 갱신하는 Niagara에도 표시 변경을 반영하면서 시뮬레이션은 계속 유지한다.
		SetDroneNiagaraRendering(bShowNiagara);
	}
	else if (FMath::IsNearlyEqual(LastDronePulseStrength, Strength, 0.002f))
	{
		return;
	}
	LastDronePulseStrength = Strength;

	// 머티리얼의 기존 전기 흐름은 유지하고, 전체 밝기를 메시 기울임과 같은 펄스로 조절한다.
	const float PulseAmount = FMath::Lerp(DroneStunAmbientAmount, 1.0f, Strength);
	for (const FDroneOverlayPulse& Pulse : DroneOverlayPulses)
	{
		if (UMaterialInstanceDynamic* Material = Pulse.Material.Get())
		{
			Material->SetScalarParameterByIndex(Pulse.ScalarIndex, Pulse.BaseAmount * PulseAmount);
		}
	}
}

void AOutlierStunCueNotify::SetDroneNiagaraRendering(bool bEnabled)
{
	for (const TWeakObjectPtr<UNiagaraComponent>& System : DronePulseSystems)
	{
		if (UNiagaraComponent* Niagara = System.Get())
		{
			Niagara->SetVisibility(bEnabled);
		}
	}
}

void AOutlierStunCueNotify::OnDroneNiagaraFinished(UNiagaraComponent* Niagara)
{
	// 자동 반환 직전에 표시 상태와 구독을 복원해 다음 풀 사용자가 이 펄스를 물려받지 않게 한다.
	Niagara->SetVisibility(true);
	Niagara->OnSystemFinished.RemoveDynamic(this, &AOutlierStunCueNotify::OnDroneNiagaraFinished);
	DronePulseSystems.RemoveSingleSwap(TWeakObjectPtr<UNiagaraComponent>(Niagara));
	const int32 EffectIndex = LoopingSpawnResults.FxSystemComponents.IndexOfByKey(Niagara);
	if (EffectIndex != INDEX_NONE)
	{
		LoopingSpawnResults.FxSystemComponents[EffectIndex] = nullptr;
	}
}

void AOutlierStunCueNotify::StopDroneShake()
{
	if (UVECDroneMovementComponent* Movement = ShakingDrone.Get())
	{
		Movement->StopStunShake(this);
	}
	ShakingDrone.Reset();
	DroneOverlayPulses.Reset();
	for (const TWeakObjectPtr<UNiagaraComponent>& System : DronePulseSystems)
	{
		if (UNiagaraComponent* Niagara = System.Get())
		{
			Niagara->OnSystemFinished.RemoveDynamic(this, &AOutlierStunCueNotify::OnDroneNiagaraFinished);
			Niagara->SetVisibility(true);
		}
	}
	DronePulseSystems.Reset();
	LastDronePulseStrength = 1.0f;
}

void AOutlierStunCueNotify::ApplyOverlayMaterials(AActor* Target)
{
	if (!IsValid(Target) || StunOverlayMaterials.IsEmpty() || !OverlayLayers.IsEmpty())
	{
		return;
	}
	const AEnemyBase* Enemy = Cast<AEnemyBase>(Target);
	if (!Enemy)
	{
		return;
	}
	const EEnemyType EnemyType = Enemy->GetRuntimeStat().Type;
	const bool bIsVECDrone = Enemy->IsA<AVECDrone>();
	switch (EnemyType)
	{
	case EEnemyType::Gun:
	case EEnemyType::Melee:
	case EEnemyType::Mortar:
	case EEnemyType::Sniper:
		break;
	default:
		// Niagara remains owned by Super::WhileActive, independently of overlays.
		return;
	}
	const TObjectPtr<UTexture>* ConfiguredTexture = StunOverlayTexturesByEnemyType.Find(EnemyType);
	UTexture* TypeTexture = ConfiguredTexture ? ConfiguredTexture->Get() : nullptr;

	// CharacterMesh0 is the world/third-person body. Never collect view-model,
	// weapon or other mesh components from the actor.
	const ACharacter* Character = Cast<ACharacter>(Target);
	if (!Character || !IsValid(Character->GetMesh()))
	{
		return;
	}
	TArray<UMeshComponent*, TInlineAllocator<1>> Meshes;
	Meshes.Add(Character->GetMesh());
	for (UMeshComponent* Mesh : Meshes)
	{
		if (!IsValid(Mesh) || Mesh->GetNumMaterials() == 0)
		{
			continue;
		}
		USkeletalMeshComponent* SkeletalSource = Cast<USkeletalMeshComponent>(Mesh);
		UStaticMeshComponent* StaticSource = Cast<UStaticMeshComponent>(Mesh);
		if (!SkeletalSource && !StaticSource)
		{
			continue;
		}

		for (int32 LayerIndex = 0; LayerIndex < StunOverlayMaterials.Num(); ++LayerIndex)
		{
			UMaterialInterface* Material = StunOverlayMaterials[LayerIndex];
			if (!Material)
			{
				continue;
			}
			// Checking usage via CheckMaterialUsage would allow PIE to auto-recompile
			// during scene-proxy creation, which caused the original rendering crash.
			const UMaterial* BaseMaterial = Material->GetMaterial();
			if (SkeletalSource && (!BaseMaterial || (!BaseMaterial->bUsedAsSpecialEngineMaterial
				&& !BaseMaterial->GetUsageByFlag(MATUSAGE_SkeletalMesh))))
			{
				UE_LOG(LogOutlierStunOverlay, Warning,
					TEXT("Skipping stun overlay %s: enable Used with Skeletal Mesh on its parent material, compile and save before playing."),
					*Material->GetPathName());
				continue;
			}
			if (!IsTranslucentBlendMode(Material->GetBlendMode()))
			{
				UE_LOG(LogOutlierStunOverlay, Warning,
					TEXT("Skipping stun overlay %s: ordered full-mesh layers require a translucent blend mode."),
					*Material->GetPathName());
				continue;
			}
			// One private instance per layer/cue prevents simultaneous enemies from
			// overwriting each other's type-specific texture or the BP's source asset.
			UMaterialInstanceDynamic* LayerMaterial = UMaterialInstanceDynamic::Create(Material, this);
			if (TypeTexture && !StunOverlayTextureParameterName.IsNone())
			{
				LayerMaterial->SetTextureParameterValue(StunOverlayTextureParameterName, TypeTexture);
			}
			float BaseAmount = 0.0f;
			int32 ScalarIndex = INDEX_NONE;
			if (bIsVECDrone && Material->GetScalarParameterValue(DroneStunAmountParameter, BaseAmount)
				&& LayerMaterial->InitializeScalarParameterAndGetIndex(DroneStunAmountParameter, BaseAmount, ScalarIndex))
			{
				DroneOverlayPulses.Add({LayerMaterial, ScalarIndex, BaseAmount});
			}

			UMeshComponent* Layer = nullptr;
			if (SkeletalSource)
			{
				USkeletalMeshComponent* SkeletalLayer = NewObject<USkeletalMeshComponent>(this, NAME_None, RF_Transient);
				SkeletalLayer->SetSkeletalMeshAsset(SkeletalSource->GetSkeletalMeshAsset());
				SkeletalLayer->SetLeaderPoseComponent(SkeletalSource);
				Layer = SkeletalLayer;
			}
			else
			{
				UStaticMeshComponent* StaticLayer = NewObject<UStaticMeshComponent>(this, NAME_None, RF_Transient);
				StaticLayer->SetStaticMesh(StaticSource->GetStaticMesh());
				StaticLayer->SetForceDisableNanite(true);
				Layer = StaticLayer;
			}
			Layer->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Layer->SetGenerateOverlapEvents(false);
			Layer->SetCanEverAffectNavigation(false);
			Layer->SetCastShadow(false);
			Layer->SetRenderInDepthPass(false);
			Layer->SetRenderCustomDepth(false);
			Layer->SetVisibleInRayTracing(false);
			Layer->SetReceivesDecals(false);
			Layer->bUseAttachParentBound = true;
			Layer->SetVisibility(Mesh->IsVisible());
			Layer->SetHiddenInGame(Mesh->bHiddenInGame);
			Layer->SetOwnerNoSee(Mesh->bOwnerNoSee);
			Layer->SetOnlyOwnerSee(Mesh->bOnlyOwnerSee);
			Layer->SetComponentTickEnabled(false);
			Layer->SetTranslucentSortPriority(static_cast<int32>(FMath::Clamp<int64>(
				static_cast<int64>(Mesh->TranslucencySortPriority) + LayerIndex + 1, MIN_int32, MAX_int32)));
			// Every entry covers every section; array indices are never material-slot indices.
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
			{
				Layer->SetMaterial(Slot, LayerMaterial);
			}
			// The looping cue does not run the base actor's WhileActive visibility reset.
			SetActorHiddenInGame(false);
			Layer->AttachToComponent(Mesh, FAttachmentTransformRules::SnapToTargetIncludingScale);
			OverlayLayers.Add(Layer);
			Layer->RegisterComponent();
		}
	}
}

void AOutlierStunCueNotify::RestoreOverlayMaterials()
{
	for (UMeshComponent* Layer : OverlayLayers)
	{
		if (IsValid(Layer))
		{
			Layer->DestroyComponent();
		}
	}
	OverlayLayers.Reset();
}
