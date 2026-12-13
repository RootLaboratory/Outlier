#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "AIController.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "TimerManager.h"
#include "Weapon/LaserWeapon.h"
#include "NiagaraComponent.h"
#include "Weapon/LaserWeaponFeedbackDefinition.h"
#include "TrailEffectDefinition.h"
#include "Weapon/WeaponCoreRow.h"
#include "Weapon/WeaponBloomRow.h"

namespace
{
	struct FLaserTestWorld
	{
		UWorld* World = nullptr;
		FLaserTestWorld()
		{
			const FName Name = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), TEXT("LaserTestWorld"));
			FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
			World = UWorld::CreateWorld(EWorldType::Game, false, Name, GetTransientPackage());
			World->AddToRoot();
			Context.SetCurrentWorld(World);
			World->InitializeActorsForPlay(FURL());
		}
		~FLaserTestWorld()
		{
			GEngine->ShutdownWorldNetDriver(World);
			World->DestroyWorld(true);
			World->SetPhysicsScene(nullptr);
			GEngine->DestroyWorldContext(World);
			World->RemoveFromRoot();
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierLaserWeaponConfigurationTest,
	"Outlier.Weapon.Laser.DataDrivenConfiguration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierLaserWeaponConfigurationTest::RunTest(const FString& Parameters)
{
	FLaserTestWorld Fixture;
	ALaserWeapon* Weapon = Fixture.World->SpawnActor<ALaserWeapon>();
	if (!TestNotNull(TEXT("Laser weapon spawns"), Weapon)) return false;
	UDataTable* Table = NewObject<UDataTable>(Weapon);
	Table->RowStruct = FWeaponCoreRow::StaticStruct();
	FWeaponCoreRow Row;
	Row.FireType = EWeaponFireType::HitScan;
	Row.WeaponType = EWeaponType::Laser;
	Row.FireMode = EWeaponFireMode::Charge;
	Row.MagazineSize = 1;
	Row.bInfiniteAmmo = false;
	Row.BurstShotCount = 20;
	Row.PostBurstCooldownSeconds = 8.0f;
	Row.ReuseCooldownSeconds = 2.0f;
	UDataTable* BloomTable = NewObject<UDataTable>(Weapon);
	BloomTable->RowStruct = FWeaponBloomRow::StaticStruct();
	FWeaponBloomRow BloomDefaults;
	BloomDefaults.BloomProfileId = TEXT("TestLaserBloom");
	BloomDefaults.MoveState = EWeaponMoveState::Default;
	BloomDefaults.MinBloom = 0.25f;
	BloomDefaults.MaxBloom = 1.0f;
	BloomDefaults.IncPerShot = 0.5f;
	BloomDefaults.RecoveryRate = 3.0f;
	BloomTable->AddRow(TEXT("LaserDefaults"), BloomDefaults);
	FWeaponBloomRow AimBloom = BloomDefaults;
	AimBloom.AimMode = EWeaponAimMode::ADS;
	AimBloom.MoveState = EWeaponMoveState::StillOrCrouch;
	AimBloom.MinBloom = 0.125f;
	AimBloom.MaxBloom = 0.125f;
	AimBloom.IncPerShot = 0.0f;
	AimBloom.RecoveryRate = 0.0f;
	BloomTable->AddRow(TEXT("LaserADS"), AimBloom);
	Row.BloomProfileId = BloomDefaults.BloomProfileId;
	Weapon->CoreBloomTable = BloomTable;
	Table->AddRow(TEXT("TestLaser"), Row);
	Weapon->WeaponCoreRow.DataTable = Table;
	Weapon->WeaponCoreRow.RowName = TEXT("TestLaser");
	Weapon->InitializeFromDataTables();
	TestEqual(TEXT("Laser uses the trace type from Core"), Weapon->GetFireType(), EWeaponFireType::HitScan);
	TestTrue(TEXT("Laser uses the charge mode from its Core row"), Weapon->GetFireMode() == EWeaponFireMode::Charge);
	TestEqual(TEXT("Laser reads its weapon type from Core"), Weapon->GetWeaponType(), EWeaponType::Laser);
	TestEqual(TEXT("Burst limit comes from Core"), Weapon->BurstShotCount, 20);
	TestFalse(TEXT("Automatic timer is disabled"), Weapon->bIsAutomatic != 0);
	TestFalse(TEXT("Laser reads the finite ammo setting"), Weapon->bInfiniteAmmo != 0);
	Weapon->ConsumeAmmo();
	TestEqual(TEXT("Finite laser consumes ammunition"), Weapon->GetCurrentAmmo(), 0);
	TestEqual(TEXT("Initial spread comes from the default row"), Weapon->GetCurrentSpread(), 0.25f);
	Weapon->ApplyBloomPerShot();
	TestEqual(TEXT("Spread increment comes from the default row"), Weapon->GetCurrentSpread(), 0.75f);
	TestEqual(TEXT("Recovery rate comes from the default row"), Weapon->BloomRecoveryRate, 3.0f);
	Weapon->SetAiming(true);
	TestEqual(TEXT("Matching ADS row overrides the default"), Weapon->GetCurrentSpread(), 0.125f);
	Weapon->SetAiming(false);
	TestEqual(TEXT("Missing Hip row restores the default"), Weapon->GetCurrentSpread(), 0.25f);
	TestEqual(TEXT("Default recovery rate is restored"), Weapon->BloomRecoveryRate, 3.0f);
	TestEqual(TEXT("Post-burst cooldown comes from Core"), Weapon->PostBurstCooldownSeconds, 8.0f);
	TestEqual(TEXT("Reuse cooldown comes from Core"), Weapon->GetReuseCooldown(), 2.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierLaserWeaponPresentationTest,
	"Outlier.Weapon.Laser.ShotAndCancellation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierLaserWeaponPresentationTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FLaserTestWorld Fixture;
	ACharacter* Owner = Fixture.World->SpawnActor<ACharacter>();
	AAIController* Controller = Fixture.World->SpawnActor<AAIController>();
	ALaserWeapon* Weapon = Fixture.World->SpawnActor<ALaserWeapon>();
	if (!TestNotNull(TEXT("Owner"), Owner) || !TestNotNull(TEXT("Controller"), Controller)
		|| !TestNotNull(TEXT("Weapon"), Weapon)) return false;
	Controller->Possess(Owner);
	Weapon->OnEquipped(Owner);
	Controller->SetControlRotation(FRotator::ZeroRotator);
	FVector ViewLocation;
	FRotator ViewRotation;
	Controller->GetPlayerViewPoint(ViewLocation, ViewRotation);
	// 카메라는 +X를 보고 있어도 실제 소켓이 +Y를 향하면 그 방향으로 발사해야 한다.
	UClass* PistolClass = LoadClass<ARangedWeaponBase>(nullptr,
		TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"));
	UClass* LaserClass = LoadClass<ALaserWeapon>(nullptr,
		TEXT("/Game/Blueprints/Partner/Weapon/BP_PartnerLaser.BP_PartnerLaser_C"));
	if (!TestNotNull(TEXT("Authored fixture pistol"), PistolClass)
		|| !TestNotNull(TEXT("Authored laser configuration"), LaserClass))
	{
		return false;
	}
	const ARangedWeaponBase* Pistol = PistolClass->GetDefaultObject<ARangedWeaponBase>();
	USkeletalMeshComponent* MuzzleMesh = Weapon->ThirdPersonWeaponMesh;
	MuzzleMesh->SetSkeletalMeshAsset(Pistol->GetFirstPersonWeaponMesh()->GetSkeletalMeshAsset());
	Weapon->WeaponAudioContextTag = LaserClass->GetDefaultObject<ALaserWeapon>()->WeaponAudioContextTag;
	const FName MuzzleSocket = Pistol->GetMuzzleSocketName();
	const FName ChargeSocket = Pistol->GetLeftHandIKSocketName();
	Weapon->MuzzleSocketName = MuzzleSocket;
	if (!TestTrue(TEXT("Fixture has distinct authored muzzle and charge sockets"),
		ChargeSocket != MuzzleSocket && MuzzleMesh->GetSocketByName(MuzzleSocket) && MuzzleMesh->GetSocketByName(ChargeSocket))
		|| !TestTrue(TEXT("Fixture uses the authored laser audio context"), Weapon->WeaponAudioContextTag.IsValid()))
	{
		return false;
	}
	const auto AimWeaponSocket = [&](FName Socket)
	{
		const FQuat SocketRotation = MuzzleMesh->GetSocketTransform(Socket, RTS_Component).GetRotation();
		MuzzleMesh->SetWorldLocationAndRotation(ViewLocation + FVector(0.0f, 50.0f, 0.0f),
			FRotator(0.0f, 90.0f, 0.0f).Quaternion() * SocketRotation.Inverse());
	};
	AimWeaponSocket(MuzzleSocket);
	FTransform ShotTransform;
	if (!TestTrue(TEXT("Laser resolves an actual socket"), Weapon->ResolveShotTransform(NAME_None, ShotTransform))) return false;
	TestTrue(TEXT("Socket forward overrides camera direction"), ShotTransform.GetUnitAxis(EAxis::X).Equals(FVector::RightVector, 0.001));
	ULaserWeaponFeedbackDefinition* Feedback = NewObject<ULaserWeaponFeedbackDefinition>(Weapon);
	Feedback->ChargeEffect = NewObject<UTrailEffectDefinition>(Feedback);
	Feedback->ChargeEffect->AttachSocketName = ChargeSocket;
	Weapon->FeedbackDefinition = Feedback;
	USkeletalMeshComponent* ResolvedComponent = nullptr;
	FName ResolvedSocket;
	TestTrue(TEXT("Charge and shot share the configured socket"),
		Weapon->ResolveLaserMuzzle(NAME_None, ResolvedComponent, ResolvedSocket, ShotTransform)
		&& ResolvedSocket == ChargeSocket);
	Feedback->ChargeEffect->AttachSocketName = TEXT("MissingSocket");
	TestFalse(TEXT("Missing socket cannot fall back to camera fire"), Weapon->ResolveShotTransform(NAME_None, ShotTransform));
	Feedback->ChargeEffect->AttachSocketName = ChargeSocket;
	AimWeaponSocket(ChargeSocket);
	Weapon->ResolveShotTransform(NAME_None, ShotTransform);
	TestFalse(TEXT("Laser uses only its Charge/Trail/Impact presentation"), Weapon->ShouldPlayDefaultFireFX());
	const FVector ShotStart = ShotTransform.GetLocation();
	AActor* Wall = Fixture.World->SpawnActor<AActor>();
	UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
	Wall->SetRootComponent(Box);
	Box->SetBoxExtent(FVector(10.0f, 100.0f, 100.0f));
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionResponseToAllChannels(ECR_Block);
	Box->RegisterComponent();
	Box->SetBoxExtent(FVector(100.0f, 10.0f, 100.0f));
	Wall->SetActorLocation(ShotStart + FVector(0.0f, 300.0f, 0.0f));
	const uint32 ChargeId = Weapon->BeginCharge(0.25f, 0.25f);
	TestNotEqual(TEXT("Telegraph starts a server charge"), ChargeId, 0u);
	const FLaserWeaponPresentation Telegraph = Weapon->LaserPresentation;
	TestTrue(TEXT("Telegraph alone does not start an attack"), !Weapon->IsAttacking());
	TestEqual(TEXT("Duplicate begin leaves charge in progress"), Weapon->BeginCharge(1.0f, 0.5f), 0u);
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	TestTrue(TEXT("Crosshair progress follows the server charge clock"),
		FMath::IsNearlyEqual(Weapon->GetChargePresentationProgress(), 0.5f));
	TestFalse(TEXT("The pending charge cannot fire before its deadline"), Weapon->FireAttackCharge(ChargeId));
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	TestTrue(TEXT("Charge is ready exactly at its deadline"), Weapon->IsAttackChargeReady(ChargeId));
	Weapon->StartAttack();
	Weapon->PerformAttack();
	TestTrue(TEXT("An ordinary attack request cannot consume a charge"),
		Weapon->LaserPresentation.Phase == ELaserWeaponPresentationPhase::Telegraph);
	TestTrue(TEXT("The valid request commits at the deadline"), Weapon->FireAttackCharge(ChargeId));
	TestFalse(TEXT("The same request cannot commit again"), Weapon->FireAttackCharge(ChargeId));
	TestTrue(TEXT("Actual shot enters firing presentation"),
		Weapon->LaserPresentation.Phase == ELaserWeaponPresentationPhase::Firing);
	TestEqual(TEXT("Firing immediately clears crosshair charge"), Weapon->GetChargePresentationProgress(), 0.0f);
	TestEqual(TEXT("Exactly one shot advances the presentation once"),
		Weapon->LaserPresentation.Revision, Telegraph.Revision + 1);
	TestFalse(TEXT("Single shot finishes attacking immediately"), Weapon->IsAttacking());
	TestFalse(TEXT("No automatic fire timer remains"),
		Fixture.World->GetTimerManager().IsTimerActive(Weapon->AutoFireTimerHandle));
	TestTrue(TEXT("Actual collision endpoint stops at the wall rather than aim target"),
		Weapon->LaserPresentation.bHasImpact
		&& FMath::IsNearlyEqual(Weapon->LaserPresentation.EndPoint.Y, ShotStart.Y + 290.0, 1.0)
		&& FMath::IsNearlyEqual(Weapon->LaserPresentation.EndPoint.X, ShotStart.X, 1.0));
	TestTrue(TEXT("Beam starts at the same server socket as damage trace"),
		Weapon->LaserPresentation.ShotStart.Equals(ShotStart, 1.0));
	TestTrue(TEXT("Internal single-shot StopAttack preserves beam presentation"),
		Weapon->LocalPresentation.Phase == ELaserWeaponPresentationPhase::Firing);
	const uint32 FiredRevision = Weapon->LaserPresentation.Revision;
	Fixture.World->Tick(LEVELTICK_All, 0.05f);
	TestEqual(TEXT("World tick does not emit a second shot"), Weapon->LaserPresentation.Revision, FiredRevision);
	Weapon->StopAttack();
	TestTrue(TEXT("External cancellation clears server presentation"),
		Weapon->LaserPresentation.Phase == ELaserWeaponPresentationPhase::Idle);
	const uint32 CancelRevision = Weapon->LocalPresentation.Revision;
	Weapon->ApplyPresentation(Telegraph);
	TestEqual(TEXT("Late telegraph snapshot cannot resurrect cancelled presentation"),
		Weapon->LocalPresentation.Revision, CancelRevision);
	Weapon->Tick(0.01f);
	TestFalse(TEXT("Idle laser does not keep ticking"), Weapon->IsActorTickEnabled());
	const uint32 UnequipChargeId = Weapon->BeginCharge(1.0f, 0.25f);
	Weapon->OnUnequipped();
	TestFalse(TEXT("Unequip invalidates the charge"), Weapon->IsAttackChargeActive(UnequipChargeId));
	TestTrue(TEXT("Unequip clears presentation"),
		Weapon->LaserPresentation.Phase == ELaserWeaponPresentationPhase::Idle);
	Weapon->OnEquipped(Owner);
	const uint32 HeldChargeId = Weapon->BeginCharge(0.125f, 0.25f, 0.25f);
	++GFrameCounter;
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	++GFrameCounter;
	Fixture.World->Tick(LEVELTICK_All, 0.0625f);
	TestTrue(TEXT("Full charge remains visible while held"),
		Weapon->IsAttackChargeReady(HeldChargeId) && Weapon->IsShowingCharge());
	TestEqual(TEXT("Held full charge pins crosshair progress"), Weapon->GetChargePresentationProgress(), 1.0f);
	Weapon->ChargeComponent = NewObject<UNiagaraComponent>(Weapon);
	// TimerManager는 같은 엔진 프레임에서 여러 번 진행되지 않는다.
	for (int32 Frame = 0; Frame < 2; ++Frame)
	{
		++GFrameCounter;
		Fixture.World->Tick(LEVELTICK_All, 0.125f);
	}
	TestFalse(TEXT("Hold expiry ends charge presentation"), Weapon->IsShowingCharge());
	TestEqual(TEXT("Hold expiry clears crosshair charge"), Weapon->GetChargePresentationProgress(), 0.0f);
	TestNull(TEXT("Hold expiry destroys the charge effect"), Weapon->ChargeComponent.Get());
	const uint32 EarlyCancelCharge = Weapon->BeginCharge(1.0f, 0.25f);
	TestNotEqual(TEXT("A new charge can be started before early cancellation"), EarlyCancelCharge, 0u);
	TestTrue(TEXT("Early charge can be cancelled"), Weapon->CancelAttackCharge(EarlyCancelCharge));
	TestEqual(TEXT("Early cancellation clears crosshair charge"), Weapon->GetChargePresentationProgress(), 0.0f);
	const uint32 HiddenChargeId = Weapon->BeginCharge(1.0f, 0.25f);
	TestFalse(TEXT("An old request cannot cancel the new charge"), Weapon->CancelAttackCharge(UnequipChargeId));
	TestTrue(TEXT("New charge remains active"), Weapon->IsAttackChargeActive(HiddenChargeId));
	Owner->SetActorHiddenInGame(true);
	Weapon->Tick(0.01f);
	TestFalse(TEXT("Hidden owner invalidates the charge"), Weapon->IsAttackChargeActive(HiddenChargeId));
	TestTrue(TEXT("Hidden owner cancels telegraph"),
		Weapon->LaserPresentation.Phase == ELaserWeaponPresentationPhase::Idle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierWeaponChargeReleaseTest,
	"Outlier.Weapon.Laser.SharedReleaseContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierWeaponChargeReleaseTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FLaserTestWorld Fixture;
	ACharacter* Owner = Fixture.World->SpawnActor<ACharacter>();
	AAIController* Controller = Fixture.World->SpawnActor<AAIController>();
	UClass* PistolClass = LoadClass<ARangedWeaponBase>(nullptr,
		TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"));
	if (!TestNotNull(TEXT("Concrete ranged weapon class"), PistolClass))
	{
		return false;
	}
	ARangedWeaponBase* Weapon = Fixture.World->SpawnActor<ARangedWeaponBase>(PistolClass);
	if (!TestNotNull(TEXT("Owner"), Owner) || !TestNotNull(TEXT("Controller"), Controller)
		|| !TestNotNull(TEXT("Ranged weapon"), Weapon))
	{
		return false;
	}
	Controller->Possess(Owner);

	UDataTable* Table = NewObject<UDataTable>(Weapon);
	Table->RowStruct = FWeaponCoreRow::StaticStruct();
	FWeaponCoreRow Row;
	Row.FireMode = EWeaponFireMode::Charge;
	Row.FireType = EWeaponFireType::HitScan;
	Row.MagazineSize = 5;
	Row.FireRateRpm = 600.0f;
	Table->AddRow(TEXT("TestCharge"), Row);
	Weapon->WeaponCoreRow.DataTable = Table;
	Weapon->WeaponCoreRow.RowName = TEXT("TestCharge");
	Weapon->InitializeFromDataTables();
	Weapon->OnEquipped(Owner);

	const int32 StartingAmmo = Weapon->GetCurrentAmmo();
	const uint32 EarlyRelease = Weapon->BeginAttackCharge(0.25f);
	TestNotEqual(TEXT("Data-driven ranged weapon can begin a charge"), EarlyRelease, 0u);
	TestFalse(TEXT("Release before full charge cancels"), Weapon->ReleaseAttackCharge(EarlyRelease));
	TestFalse(TEXT("Early release leaves no pending request"), Weapon->IsAttackChargeActive(EarlyRelease));
	const uint32 HeldCharge = Weapon->BeginAttackCharge(0.25f);
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	TestTrue(TEXT("Held charge reaches full charge"), Weapon->IsAttackChargeReady(HeldCharge));
	TestEqual(TEXT("Holding past full charge costs no ammo"), Weapon->GetCurrentAmmo(), StartingAmmo);
	TestFalse(TEXT("Stale release does not fire or cancel the current charge"), Weapon->ReleaseAttackCharge(EarlyRelease));
	TestTrue(TEXT("Normal release after full charge fires once"), Weapon->ReleaseAttackCharge(HeldCharge));
	TestFalse(TEXT("Duplicate release does not fire"), Weapon->ReleaseAttackCharge(HeldCharge));
	TestEqual(TEXT("Release consumes one round"), Weapon->GetCurrentAmmo(), StartingAmmo - 1);
	TestEqual(TEXT("A new charge waits for the existing shot cooldown"), Weapon->BeginAttackCharge(0.0f), 0u);
	// 월드 시간을 직접 진행할 때도 TimerManager가 두 호출을 별도 프레임으로 처리하게 한다.
	++GFrameCounter;
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	++GFrameCounter;
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	const uint32 CancelledCharge = Weapon->BeginAttackCharge(0.0f);
	TestTrue(TEXT("Zero duration is immediately ready"), Weapon->IsAttackChargeReady(CancelledCharge));
	TestTrue(TEXT("Cancel after full charge clears the request"), Weapon->CancelAttackCharge(CancelledCharge));
	TestFalse(TEXT("A canceled full charge does not fire on release"), Weapon->ReleaseAttackCharge(CancelledCharge));
	TestEqual(TEXT("Cancel does not consume ammo"), Weapon->GetCurrentAmmo(), StartingAmmo - 1);

	const uint32 LimitedCharge = Weapon->BeginAttackCharge(0.25f, 0.25f);
	for (int32 Frame = 0; Frame < 3; ++Frame)
	{
		++GFrameCounter;
		Fixture.World->Tick(LEVELTICK_All, 0.125f);
	}
	TestTrue(TEXT("Charge may fire during its full hold window"), Weapon->IsAttackChargeReady(LimitedCharge));
	++GFrameCounter;
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	TestFalse(TEXT("Charge may no longer fire at the exact hold expiration"), Weapon->IsAttackChargeReady(LimitedCharge));
	++GFrameCounter;
	Fixture.World->Tick(LEVELTICK_All, 0.125f);
	TestFalse(TEXT("Hold expiration clears the request without needing release"), Weapon->IsAttackChargeActive(LimitedCharge));
	TestFalse(TEXT("Release after hold expiration cannot fire"), Weapon->ReleaseAttackCharge(LimitedCharge));
	TestEqual(TEXT("Hold expiration does not consume ammo"), Weapon->GetCurrentAmmo(), StartingAmmo - 1);
	const uint32 NextCharge = Weapon->BeginAttackCharge(0.0f);
	TestTrue(TEXT("A new press can start immediately after expiration"), Weapon->IsAttackChargeReady(NextCharge));
	Weapon->CancelAttackCharge(NextCharge);
	return true;
}

#endif
