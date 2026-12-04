#pragma once

#include "UObject/Interface.h"
#include "PartnerCrosshairStateSource.generated.h"

struct FPartnerCrosshairState
{
	int32 MaxAmmo = 0;
	int32 CurrentAmmo = 0;
	float PistolReloadProgress = 0.0f;
	bool bPistolReloading = false;
	float ChargeProgress = 0.0f;
	bool bHasLaser = false;
};

UINTERFACE(meta = (CannotImplementInterfaceInBlueprint))
class TAGDRIVENUI_API UPartnerCrosshairStateSource : public UInterface
{
	GENERATED_BODY()
};

class TAGDRIVENUI_API IPartnerCrosshairStateSource
{
	GENERATED_BODY()

public:
	virtual FPartnerCrosshairState GetPartnerCrosshairState() const = 0;
};
