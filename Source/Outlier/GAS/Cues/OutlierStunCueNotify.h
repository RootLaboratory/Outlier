#pragma once

#include "CoreMinimal.h"
#include "GameplayCueNotify_Looping.h"
#include "Enemy/EnemyStat.h"
#include "OutlierStunCueNotify.generated.h"

class UMaterialInterface;
class UMaterialInstanceDynamic;
class UMeshComponent;
class UNiagaraComponent;
class UTexture;
class UVECDroneMovementComponent;

/**
 * Shared presentation for EMP and weapon stuns.
 * Create a Blueprint child in /Game/GameplayCues and assign the desired Niagara
 * system in Looping Effects -> Looping Particles and full-mesh layers in Stun Overlay Materials.
 * The ASC owns their lifetime through State.Stunned.
 */
UCLASS(Blueprintable, meta = (DisplayName = "Outlier Stun Looping Cue"))
class OUTLIER_API AOutlierStunCueNotify : public AGameplayCueNotify_Looping
{
	GENERATED_BODY()

public:
	AOutlierStunCueNotify();
	void UpdateDroneElectricPulse(float Strength);

protected:
	/** Third-person Character mesh only. Full-mesh translucent layers in array order (last on top). Null entries are skipped. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Stun|Overlay")
	TArray<TObjectPtr<UMaterialInterface>> StunOverlayMaterials;

	/** Reuses RuntimeStat.Type. Gun/Melee/Mortar/Sniper use overlays; Turret uses Niagara only.
	 * Missing or null entries keep the material's default texture. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Stun|Overlay")
	TMap<EEnemyType, TObjectPtr<UTexture>> StunOverlayTexturesByEnemyType;

	/** Texture parameter on every overlay material instance. None disables texture injection. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Stun|Overlay")
	FName StunOverlayTextureParameterName = TEXT("StunTexture");

	UPROPERTY(EditDefaultsOnly, Category = "Stun|Drone Shake", meta = (ClampMin = "0.05", Units = "s"))
	float DroneShakePeriod = 0.65f;

	UPROPERTY(EditDefaultsOnly, Category = "Stun|Drone Shake")
	FVector DroneShakeLocalDirection = FVector(0.0, 1.0, 0.35);

	UPROPERTY(EditDefaultsOnly, Category = "Stun|Drone Shake", meta = (ClampMin = "0.0", Units = "deg"))
	float DroneShakeTiltDegrees = 6.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Stun|Drone Shake", meta = (ClampMin = "0.1"))
	float DroneShakeRecoverySpeed = 9.0f;

	virtual bool WhileActive_Implementation(AActor* Target, const FGameplayCueParameters& Parameters) override;
	virtual bool OnRemove_Implementation(AActor* Target, const FGameplayCueParameters& Parameters) override;
	virtual bool Recycle() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** Keep the shared cue registered even when the Blueprint is named GC_Stun. */
	virtual void DeriveGameplayCueTagFromAssetName() override;

private:
	struct FDroneOverlayPulse
	{
		TWeakObjectPtr<UMaterialInstanceDynamic> Material;
		int32 ScalarIndex = INDEX_NONE;
		float BaseAmount = 0.0f;
	};

	void ApplyOverlayMaterials(AActor* Target);
	void RestoreOverlayMaterials();
	void SetDroneNiagaraRendering(bool bEnabled);
	void StopDroneShake();

	UFUNCTION()
	void OnDroneNiagaraFinished(UNiagaraComponent* Niagara);

	TWeakObjectPtr<UVECDroneMovementComponent> ShakingDrone;
	TArray<FDroneOverlayPulse, TInlineAllocator<2>> DroneOverlayPulses;
	TArray<TWeakObjectPtr<UNiagaraComponent>, TInlineAllocator<1>> DronePulseSystems;
	float LastDronePulseStrength = 1.0f;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMeshComponent>> OverlayLayers;
};
