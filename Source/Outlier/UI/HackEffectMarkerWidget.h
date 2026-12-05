#pragma once

#include "UI/TargetPointHudWidget.h"
#include "HackEffectMarkerWidget.generated.h"

UCLASS(Abstract, Blueprintable, HideCategories = ("Interaction|HUD"))
class OUTLIER_API UHackEffectMarkerWidget : public UTargetPointWidget
{
	GENERATED_BODY()

public:
	FVector2D GetFallbackSize() const { return FallbackSize; }

protected:
	virtual void NativeOnInitialized() override;

private:
	UPROPERTY(EditDefaultsOnly, Category = "Marker Size", meta = (ClampMin = "1.0", Units = "cm"))
	float ReferenceDistance = 850.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Marker Size", meta = (ClampMin = "0.0"))
	FVector2D DistanceScaleWeightRange = FVector2D(0.5, 1.2);

	UPROPERTY(EditDefaultsOnly, Category = "Marker Size", meta = (ClampMin = "0.01"))
	float MinSizeScale = 0.5f;

	UPROPERTY(EditDefaultsOnly, Category = "Marker Size", meta = (ClampMin = "0.01"))
	float MaxSizeScale = 1.2f;

	// Used on any axis for which the WBP has no desired size.
	UPROPERTY(EditDefaultsOnly, Category = "Marker Size", meta = (ClampMin = "1.0"))
	FVector2D FallbackSize = FVector2D(48.0, 48.0);

	UPROPERTY(EditDefaultsOnly, Category = "Marker Layout")
	bool bClampToViewportEdges = false;
};
