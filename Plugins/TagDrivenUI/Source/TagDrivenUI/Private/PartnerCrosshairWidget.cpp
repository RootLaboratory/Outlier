#include "PartnerCrosshairWidget.h"

#include "Components/Image.h"
#include "GameFramework/Pawn.h"
#include "Materials/MaterialInstanceDynamic.h"

void UPartnerCrosshairWidget::NativeConstruct()
{
	Super::NativeConstruct();
	RefreshWeaponMaterials();
}

void UPartnerCrosshairWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	RefreshWeaponMaterials();
}

void UPartnerCrosshairWidget::RefreshWeaponMaterials()
{
	if (!PistolAmmoImage && !LaserChargeImage)
	{
		return;
	}

	static const FName MaxAmmoParameter(TEXT("MaxAmmo"));
	static const FName CurrentAmmoParameter(TEXT("CurrentAmmo"));
	static const FName IsReloadingParameter(TEXT("IsReloading"));
	static const FName ReloadProgressParameter(TEXT("ReloadProgress"));
	static const FName HasLaserParameter(TEXT("HasLaser"));
	static const FName ChargeProgressParameter(TEXT("ChargeProgress"));

	// 현재 소유 Pawn에서 읽으므로 장착 복제가 늦거나 빙의 대상이 바뀌어도 다음 프레임에 동기화된다.
	const IPartnerCrosshairStateSource* Source = Cast<IPartnerCrosshairStateSource>(GetOwningPlayerPawn());
	const FPartnerCrosshairState State = Source ? Source->GetPartnerCrosshairState() : FPartnerCrosshairState{};
	UMaterialInstanceDynamic* Ammo = PistolAmmoImage ? PistolAmmoImage->GetDynamicMaterial() : nullptr;
	const bool bAmmoMaterialChanged = AmmoMaterial.Get() != Ammo;
	if (Ammo)
	{
		if (bAmmoMaterialChanged || PreviousState.MaxAmmo != State.MaxAmmo || PreviousState.CurrentAmmo != State.CurrentAmmo)
		{
			Ammo->SetScalarParameterValue(MaxAmmoParameter, State.MaxAmmo);
			Ammo->SetScalarParameterValue(CurrentAmmoParameter, State.CurrentAmmo);
		}
		if (bAmmoMaterialChanged || PreviousState.bPistolReloading != State.bPistolReloading)
		{
			Ammo->SetScalarParameterValue(IsReloadingParameter, State.bPistolReloading ? 1.0f : 0.0f);
		}
		if (bAmmoMaterialChanged || PreviousState.PistolReloadProgress != State.PistolReloadProgress)
		{
			Ammo->SetScalarParameterValue(ReloadProgressParameter, State.PistolReloadProgress);
		}
	}

	// 완충 유지 중에는 진행률이 1에 머물러 MID를 다시 갱신할 필요가 없다.
	UMaterialInstanceDynamic* Charge = LaserChargeImage ? LaserChargeImage->GetDynamicMaterial() : nullptr;
	if (Charge && (ChargeMaterial.Get() != Charge || PreviousState.bHasLaser != State.bHasLaser
		|| PreviousState.ChargeProgress != State.ChargeProgress))
	{
		Charge->SetScalarParameterValue(HasLaserParameter, State.bHasLaser ? 1.0f : 0.0f);
		Charge->SetScalarParameterValue(ChargeProgressParameter, State.ChargeProgress);
	}

	AmmoMaterial = Ammo;
	ChargeMaterial = Charge;
	PreviousState = State;
}
