#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Misc/AutomationTest.h"
#include "Misc/DataValidation.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "UObject/UnrealType.h"
#include "Weapon/RangedWeaponBase.h"
#include "Weapon/WeaponBloomRow.h"
#include "Weapon/WeaponCoreRow.h"
#include "Weapon/WeaponRangeRow.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWeaponProfileTablesTest,
	"Outlier.Weapon.FourTables.Runtime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWeaponProfileTablesTest::RunTest(const FString&)
{
	const UDataTable* Core = LoadObject<UDataTable>(nullptr, TEXT("/Game/Datas/Weapon/DT_WeaponCore.DT_WeaponCore"));
	const UDataTable* Bloom = LoadObject<UDataTable>(nullptr, TEXT("/Game/Datas/Weapon/DT_WeaponBloom.DT_WeaponBloom"));
	const UDataTable* Recoil = LoadObject<UDataTable>(nullptr, TEXT("/Game/Datas/Weapon/DT_WeaponRecoil.DT_WeaponRecoil"));
	const UDataTable* Range = LoadObject<UDataTable>(nullptr, TEXT("/Game/Datas/Weapon/DT_WeaponRange.DT_WeaponRange"));
	if (!TestNotNull(TEXT("Saved Core"), Core) || !TestNotNull(TEXT("Saved bloom profiles"), Bloom)
		|| !TestNotNull(TEXT("Saved recoil profiles"), Recoil)
		|| !TestNotNull(TEXT("Saved range profiles"), Range))
	{
		return false;
	}
	TestEqual(TEXT("Saved CSV weapon rows resolve at runtime"), Core->GetRowNames().Num(), 8);
	const FWeaponBloomRow* PistolAir = Bloom->FindRow<FWeaponBloomRow>(TEXT("Pistol_Air"), TEXT("Verify SVN pistol bloom"));
	if (TestNotNull(TEXT("Pistol retains its SVN Air bloom row"), PistolAir))
	{
		TestEqual(TEXT("Pistol airborne state"), PistolAir->MoveState, EWeaponMoveState::Air);
		TestEqual(TEXT("Pistol airborne minimum"), PistolAir->MinBloom, 4.0f);
		TestEqual(TEXT("Pistol airborne maximum"), PistolAir->MaxBloom, 7.0f);
		TestEqual(TEXT("Pistol airborne increase per shot"), PistolAir->IncPerShot, 1.0f);
		TestEqual(TEXT("Pistol airborne recovery"), PistolAir->RecoveryRate, 1.0f);
	}
	Bloom->ForeachRow<FWeaponBloomRow>(TEXT("Verify pistol bloom states"), [this](const FName&, const FWeaponBloomRow& Row)
	{
		if (Row.BloomProfileId == TEXT("Partner_Pistol_Bloom"))
		{
			TestEqual(TEXT("Partner Pistol bloom applies regardless of aim mode"), Row.AimMode, EWeaponAimMode::Any);
		}
	});
	Recoil->ForeachRow<FWeaponRecoilRow>(TEXT("Verify Partner Pistol recoil modes"), [this](const FName&, const FWeaponRecoilRow& Row)
	{
		if (Row.RecoilProfileId == TEXT("Partner_Pistol_Recoil"))
		{
			TestEqual(TEXT("Partner Pistol recoil applies regardless of aim mode"), Row.AimMode, EWeaponAimMode::Any);
		}
	});
	for (const FName Key : Core->GetRowNames())
	{
		const FWeaponCoreRow* Row = Core->FindRow<FWeaponCoreRow>(Key, TEXT("Verify saved weapon profiles"));
		FDataValidationContext Validation;
		TestTrue(Key.ToString(), Row && Row->IsDataValid(Validation) == EDataValidationResult::Valid);
	}
	for (const FName Key : { FName(TEXT("Partner_Pistol")), FName(TEXT("Partner_Laser")) })
	{
		const FWeaponCoreRow* Row = Core->FindRow<FWeaponCoreRow>(Key, TEXT("Verify Partner range profiles"));
		if (!TestNotNull(Key.ToString(), Row))
		{
			continue;
		}
		TestEqual(Key.ToString() + TEXT(" selects its own range"), Row->RangeProfileId, FName(Key.ToString() + TEXT("_Range")));
		const bool bLaser = Key == TEXT("Partner_Laser");
		if (bLaser)
		{
			TestEqual(TEXT("Partner Laser time to full charge"), Row->ChargeDurationSeconds, 1.0f);
			TestEqual(TEXT("Partner Laser full charge hold limit"), Row->MaxChargeHoldSeconds, 30.0f);
			TestEqual(TEXT("Partner Laser uses a 2.5-second reuse cooldown"), Row->ReuseCooldownSeconds, 2.5f);
			TestEqual(TEXT("Partner Laser has no separate burst cooldown"), Row->PostBurstCooldownSeconds, 0.0f);
		}
		const FWeaponRangeRow* Profile = Range->FindRow<FWeaponRangeRow>(Row->RangeProfileId, TEXT("Verify Partner range values"));
		if (TestNotNull(Key.ToString() + TEXT(" range profile"), Profile))
		{
			TestEqual(TEXT("Configured damage falloff start"), Profile->FalloffStartRangeCm, bLaser ? 5000.0f : 2000.0f);
			TestEqual(TEXT("Preserved maximum range"), Profile->MaxRangeCm, 5000.0f);
			TestEqual(TEXT("Configured minimum damage multiplier"), Profile->MinDamageMultiplier, bLaser ? 1.0f : 0.2f);
		}
	}

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(nullptr, UWorld::StaticClass(), TEXT("WeaponProfileProbeWorld")), GetTransientPackage());
	if (!TestNotNull(TEXT("Runtime probe world"), World))
	{
		return false;
	}
	World->AddToRoot();
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();

	struct FCase
	{
		const TCHAR* Path;
		EWeaponType Type;
		float RecoilMultiplier;
		FVector4 BloomRanges;
		FName HipRecoil;
		FName ADSRecoil;
		FName CoreRow;
	};
	const FCase Cases[] = {
		{TEXT("Weapon/BP_Rifle"), EWeaponType::Rifle, 1, FVector4(1.2, 2.5, 0.08, 1), TEXT("Rifle_Recoil_Hip"), TEXT("Rifle_Recoil_ADS"), TEXT("Rifle")},
		{TEXT("Weapon/BP_Pistol"), EWeaponType::Pistol, 1, FVector4(1.2, 2.5, 0.1, 1), TEXT("Pistol_Recoil_Hip"), TEXT("Pistol_Recoil_ADS"), TEXT("Pistol")},
		{TEXT("Weapon/BP_Hammer"), EWeaponType::Melee, 0, FVector4(), NAME_None, NAME_None, TEXT("Wrench")},
		{TEXT("Enemy/VECDrone/Weapon/BP_Gun"), EWeaponType::Rifle, 1, FVector4(1.2, 2.5, 1.2, 2.5), TEXT("Enemy_Gun_Recoil_Hip"), TEXT("Enemy_Gun_Recoil_ADS"), TEXT("Enemy_Gun")},
		{TEXT("Partner/Weapon/BP_PartnerGun"), EWeaponType::Pistol, 1, FVector4(1.2, 2.5, 1.2, 2.5), TEXT("Partner_Pistol_Recoil_Any"), TEXT("Partner_Pistol_Recoil_Any"), TEXT("Partner_Pistol")},
		{TEXT("Partner/Weapon/BP_PartnerLaser"), EWeaponType::Laser, 0, FVector4(0.08, 0.1, 0.08, 0.1), NAME_None, NAME_None, TEXT("Partner_Laser")},
		{TEXT("Enemy/Turret/Weapon/BP_TurretRifle"), EWeaponType::Rifle, 0, FVector4(2.5, 4.5, 2.5, 4.5), TEXT("Turret_Burst_Recoil_Any"), TEXT("Turret_Burst_Recoil_Any"), TEXT("Turret_Burst")},
		{TEXT("Enemy/Turret/Weapon/BP_TurretGunAudio"), EWeaponType::Rifle, 0, FVector4(2.5, 4.5, 2.5, 4.5), TEXT("Turret_Burst_Recoil_Any"), TEXT("Turret_Burst_Recoil_Any"), TEXT("Turret_Burst")},
		{TEXT("Enemy/Turret/Weapon/BP_TurretLaser"), EWeaponType::Laser, 0, FVector4(0, 0, 0, 0), NAME_None, NAME_None, TEXT("Turret_Sniper")},
		{TEXT("Tutorial/BP_TutoPistol"), EWeaponType::Pistol, 1, FVector4(1.2, 2.5, 0.1, 1), NAME_None, NAME_None, NAME_None},
	};

	for (const FCase& Case : Cases)
	{
		const FString Path = FString(TEXT("/Game/Blueprints/")) + Case.Path;
		const FString Leaf = FPaths::GetCleanFilename(Path);
		UClass* Class = LoadClass<AWeaponBase>(nullptr, *(Path + TEXT(".") + Leaf + TEXT("_C")));
		if (!TestNotNull(Path, Class))
		{
			continue;
		}
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AWeaponBase* Weapon = World->SpawnActor<AWeaponBase>(Class, FVector(0, 0, 1000), FRotator::ZeroRotator, Spawn);
		if (!TestNotNull(Path, Weapon))
		{
			continue;
		}
		if (!Weapon->HasActorBegunPlay())
		{
			Weapon->DispatchBeginPlay();
		}
		TestEqual(Leaf + TEXT(" type"), Weapon->GetWeaponType(), Case.Type);
		const FStructProperty* CoreProperty = FindFProperty<FStructProperty>(Class, TEXT("WeaponCoreRow"));
		TestEqual(Leaf + TEXT(" Core row"), CoreProperty->ContainerPtrToValuePtr<FDataTableRowHandle>(Weapon)->RowName, Case.CoreRow);
		if (ARangedWeaponBase* Ranged = Cast<ARangedWeaponBase>(Weapon))
		{
			const FFloatProperty* Multiplier = FindFProperty<FFloatProperty>(Class, TEXT("RecoilMultiplier"));
			const FFloatProperty* Min = FindFProperty<FFloatProperty>(Class, TEXT("BloomMin"));
			const FFloatProperty* Max = FindFProperty<FFloatProperty>(Class, TEXT("BloomMax"));
			const FStructProperty* Active = FindFProperty<FStructProperty>(Class, TEXT("ActiveRecoilProfile"));
			TestEqual(Leaf + TEXT(" recoil multiplier"), Multiplier->GetPropertyValue_InContainer(Ranged), Case.RecoilMultiplier);
			const FWeaponRecoilRow Empty;
			for (const bool bADS : {false, true})
			{
				Ranged->SetAiming(bADS);
				const FString Label = Leaf + (bADS ? TEXT(" ADS") : TEXT(" Hip"));
				TestEqual(Label + TEXT(" bloom min"), Min->GetPropertyValue_InContainer(Ranged), float(bADS ? Case.BloomRanges.Z : Case.BloomRanges.X));
				TestEqual(Label + TEXT(" bloom max"), Max->GetPropertyValue_InContainer(Ranged), float(bADS ? Case.BloomRanges.W : Case.BloomRanges.Y));
				const FName ProfileName = bADS ? Case.ADSRecoil : Case.HipRecoil;
				const FWeaponRecoilRow* Expected = ProfileName.IsNone() ? &Empty : Recoil->FindRow<FWeaponRecoilRow>(ProfileName, *Label);
				TestTrue(Label + TEXT(" recoil profile"),
					Expected && Active->Struct->CompareScriptStruct(Expected, Active->ContainerPtrToValuePtr<void>(Ranged), 0));
			}
			if (Case.CoreRow == TEXT("Pistol"))
			{
				const FBoolProperty* Infinite = FindFProperty<FBoolProperty>(Class, TEXT("bInfiniteAmmo"));
				TestFalse(TEXT("Pistol loads finite ammo from the saved CSV"), Infinite->GetPropertyValue_InContainer(Ranged));
				TestEqual(TEXT("Pistol has one round"), Ranged->GetCurrentAmmo(), 1);
				TestEqual(TEXT("Pistol reuse cooldown stays three seconds"), Ranged->GetReuseCooldown(), 3.0f);
				TestEqual(TEXT("Pistol effective range stays 50 meters"), Ranged->GetEffectiveRange(), 5000.0f);
			}
			else if (Case.CoreRow == TEXT("Turret_Sniper"))
			{
				TestEqual(TEXT("Laser turret stays at 500 meters"), Ranged->GetEffectiveRange(), 50000.0f);
			}
			else if (Case.CoreRow == TEXT("Partner_Pistol"))
			{
				TestEqual(TEXT("Partner Pistol effective range stays 50 meters"), Ranged->GetEffectiveRange(), 5000.0f);
			}
			else if (Case.CoreRow == TEXT("Partner_Laser"))
			{
				TestEqual(TEXT("Partner Laser initializes as HitScan"), Ranged->GetFireType(), EWeaponFireType::HitScan);
				TestEqual(TEXT("Partner Laser initializes in Charge mode"), Ranged->GetFireMode(), EWeaponFireMode::Charge);
				TestEqual(TEXT("Partner Laser initializes with the GAS reuse cooldown"), Ranged->GetReuseCooldown(), 2.5f);
				TestEqual(TEXT("Partner Laser effective range is 50 meters"), Ranged->GetEffectiveRange(), 5000.0f);
			}
			UE_LOG(LogTemp, Display, TEXT("WEAPON_PROFILE_RUNTIME %s type=%d Hip=%.2f/%.2f ADS=%.2f/%.2f recoil=%.2f"),
				*Leaf, int32(Weapon->GetWeaponType()), Case.BloomRanges.X, Case.BloomRanges.Y,
				Case.BloomRanges.Z, Case.BloomRanges.W, Multiplier->GetPropertyValue_InContainer(Ranged));
		}
		Weapon->Destroy();
	}
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

#endif
