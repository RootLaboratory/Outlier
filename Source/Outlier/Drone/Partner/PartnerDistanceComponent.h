// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Drone/Partner/PartnerCharacterComponentBase.h"
#include "PartnerDistanceComponent.generated.h"

/**
 * 
 */

class ULocalPlayerUISubSystem;
class APawn;

UCLASS()
class OUTLIER_API UPartnerDistanceComponent : public UPartnerCharacterComponentBase
{
	GENERATED_BODY()

public:
	UPartnerDistanceComponent();

	/** Submitted to both players once per game flow on the first distance disconnect. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Boundary|Event", meta = (Categories = "Event"))
	FGameplayTag DisconnectEventTag;

	// Each transition has its own cooldown. Suppressed sounds are never queued.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Boundary|Audio", meta = (ClampMin = "0.0", Units = "s"))
	float ConnectionAudioCooldown = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Boundary|Audio", meta = (ClampMin = "0.0", Units = "s"))
	float DisconnectionAudioCooldown = 3.0f;

	void UpdateBoundaryState();
	void RefreshDistance();
	void RefreshActivationFromPlayerState();

	virtual void TickComponent(
		float DeltaTime,
		ELevelTick TickType,
		FActorComponentTickFunction* ThisTickFunction
	) override;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	float CalculateDistance() const;
	void CacheUISubsystem();
	// 이 머신에서 로컬로 조종 중인 Partner 또는 Shooter. 없으면 nullptr.
	APawn* GetLocalViewerPawn() const;
	void PlayBoundaryTransitionAudio(bool bOutside);

	bool bDisconnectEventSubmitted = false;

	FTimerHandle ConnectionAudioCooldownTimer;
	FTimerHandle DisconnectionAudioCooldownTimer;

private:
	UPROPERTY(Transient)
	TObjectPtr<ULocalPlayerUISubSystem> CachedSubsystem;
};
