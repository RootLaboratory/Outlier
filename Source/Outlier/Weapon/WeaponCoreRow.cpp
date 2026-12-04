#include "Weapon/WeaponCoreRow.h"

#if WITH_EDITOR
#include "Misc/DataValidation.h"
#include "Weapon/OutlierWeaponDataSettings.h"
#include "Weapon/WeaponBloomRow.h"
#include "Weapon/WeaponRangeRow.h"
#include "Weapon/WeaponRecoilRow.h"

EDataValidationResult FWeaponCoreRow::IsDataValid(FDataValidationContext& Context) const
{
	EDataValidationResult Result = EDataValidationResult::Valid;
	const auto ValidateNonNegative = [&Context, &Result](float Value, const TCHAR* FieldName)
	{
		if (!FMath::IsFinite(Value) || Value < 0.0f)
		{
			Context.AddError(FText::FromString(FString::Printf(TEXT("%s must be finite and non-negative."), FieldName)));
			Result = EDataValidationResult::Invalid;
		}
	};

	ValidateNonNegative(StunDurationSeconds, TEXT("StunDurationSeconds"));
	ValidateNonNegative(ReuseCooldownSeconds, TEXT("ReuseCooldownSeconds"));
	ValidateNonNegative(ChargeDurationSeconds, TEXT("ChargeDurationSeconds"));
	ValidateNonNegative(MaxChargeHoldSeconds, TEXT("MaxChargeHoldSeconds"));
	const auto ValidateField = [&Context, &Result](bool bValid, const TCHAR* Message)
	{
		if (!bValid)
		{
			Context.AddError(FText::FromString(Message));
			Result = EDataValidationResult::Invalid;
		}
	};
	const TCHAR* LookupContext = TEXT("ValidateWeaponCore");
	const UOutlierWeaponDataSettings* Settings = GetDefault<UOutlierWeaponDataSettings>();
	const UDataTable* BloomTable = Settings->BloomTable.LoadSynchronous();
	const UDataTable* RecoilTable = Settings->RecoilTable.LoadSynchronous();
	const UDataTable* RangeTable = Settings->RangeTable.LoadSynchronous();
	bool bHasBloomDefault = false;
	bool bHasRecoilDefault = false;
	if (BloomTable && !BloomProfileId.IsNone())
	{
		BloomTable->ForeachRow<FWeaponBloomRow>(LookupContext, [this, &bHasBloomDefault](const FName&, const FWeaponBloomRow& Row)
		{
			bHasBloomDefault |= Row.BloomProfileId == BloomProfileId && Row.MoveState == EWeaponMoveState::Default;
		});
	}
	if (RecoilTable && !RecoilProfileId.IsNone())
	{
		RecoilTable->ForeachRow<FWeaponRecoilRow>(LookupContext, [this, &bHasRecoilDefault](const FName&, const FWeaponRecoilRow& Row)
		{
			bHasRecoilDefault |= Row.RecoilProfileId == RecoilProfileId && Row.AimMode == EWeaponAimMode::Any;
		});
	}
	ValidateField(WeaponType != EWeaponType::Unarmed, TEXT("WeaponType must be set."));
	ValidateField(bHasBloomDefault, TEXT("BloomProfileId must have a Default row in DT_WeaponBloom."));
	ValidateField(bHasRecoilDefault, TEXT("RecoilProfileId must have an Any row in DT_WeaponRecoil."));
	ValidateField(RangeTable && !RangeProfileId.IsNone() && RangeTable->FindRow<FWeaponRangeRow>(RangeProfileId, LookupContext, false),
		TEXT("RangeProfileId must select a row in DT_WeaponRange."));
	return Result;
}
#endif
