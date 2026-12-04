#pragma once

#include "PartnerCrosshairStateSource.h"
#include "StaticCrossHair.h"
#include "PartnerCrosshairWidget.generated.h"

class UMaterialInstanceDynamic;

UCLASS(Abstract, Blueprintable)
class TAGDRIVENUI_API UPartnerCrosshairWidget : public UStaticCrossHair
{
	GENERATED_BODY()

protected:
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	// 중앙 표시는 기존 CrossHairImage를 사용하고, 피드백 이미지는 Designer에서 각각 연결한다.
	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional), Category = "Partner|Crosshair")
	TObjectPtr<UImage> LaserChargeImage;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional), Category = "Partner|Crosshair")
	TObjectPtr<UImage> PistolAmmoImage;

private:
	void RefreshWeaponMaterials();

	TWeakObjectPtr<UMaterialInstanceDynamic> AmmoMaterial;
	TWeakObjectPtr<UMaterialInstanceDynamic> ChargeMaterial;
	FPartnerCrosshairState PreviousState;
};
