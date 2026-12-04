#pragma once

#include "Engine/DeveloperSettings.h"
#include "OutlierWeaponDataSettings.generated.h"

class UDataTable;

UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Outlier Weapon Data"))
class OUTLIER_API UOutlierWeaponDataSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UPROPERTY(Config, EditAnywhere, Category = "Profiles")
	TSoftObjectPtr<UDataTable> BloomTable;

	UPROPERTY(Config, EditAnywhere, Category = "Profiles")
	TSoftObjectPtr<UDataTable> RecoilTable;

	UPROPERTY(Config, EditAnywhere, Category = "Profiles")
	TSoftObjectPtr<UDataTable> RangeTable;
};
