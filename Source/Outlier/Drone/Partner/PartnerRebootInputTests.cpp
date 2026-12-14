#if WITH_DEV_AUTOMATION_TESTS

#include "Drone/Partner/PartnerCharacter.h"
#include "Drone/Partner/PartnerCombatComponent.h"
#include "Drone/Partner/PartnerPlayerController.h"
#include "Drone/Partner/PartnerSurvivalDataRow.h"
#include "Drone/Partner/PartnerVitalityComponent.h"
#include "Camera/CameraComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GAS/Attributes/OutlierVitalAttributeSet.h"
#include "GAS/Data/OutlierVitalityDataRow.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "Input/ControllerInputTestHelpers.h"
#include "InputKeyEventArgs.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "OutlierPlayerState.h"
#include "Settings/LocalPlayerSettingsSubsystem.h"
#include "Shooter/ShooterCharacter.h"
#include "TimerManager.h"
#include "Weapon/LaserWeapon.h"
#include "Weapon/RangedWeaponBase.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPartnerRebootInputTest,
	"Outlier.Partner.RebootInputRecovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FPartnerRebootInputTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(nullptr, UWorld::StaticClass(), TEXT("PartnerRebootInputTest")));
	if (!TestNotNull(TEXT("Reboot input test world exists"), World)) return false;
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	OutlierInputTests::FLocalPlayerViewport Viewport(*World, Context);
	World->InitializeActorsForPlay(FURL());
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>();
	UClass* ControllerClass = LoadClass<APartnerPlayerController>(nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerPlayerController.BP_PartnerPlayerController_C"));
	APartnerPlayerController* Controller = ControllerClass ? World->SpawnActor<APartnerPlayerController>(ControllerClass) : nullptr;
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActor<AShooterCharacter>(
		ShooterClass, FVector(0, -10000, 0), FRotator::ZeroRotator) : nullptr;
	FActorSpawnParameters StateSpawn;
	StateSpawn.Owner = Controller;
	AOutlierPlayerState* PlayerState = World->SpawnActor<AOutlierPlayerState>(StateSpawn);
	ON_SCOPE_EXIT
	{
		if (Partner)
		{
			Partner->GetPartnerVitalityComponent()->BeginOwnerTeardown();
		}
		if (Controller)
		{
			Controller->UnPossess();
		}
		Viewport.Shutdown();
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	if (!TestNotNull(TEXT("Native Partner exists"), Partner)
		|| !TestNotNull(TEXT("Partner controller exists"), Controller)
		|| !TestNotNull(TEXT("Pair Shooter exists"), Shooter)
		|| !TestNotNull(TEXT("Partner PlayerState exists"), PlayerState)) return false;

	const UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	const APartnerCharacter* PartnerDefaults = PartnerClass ? PartnerClass->GetDefaultObject<APartnerCharacter>() : nullptr;
	USkeletalMesh* PartnerMesh = PartnerDefaults ? PartnerDefaults->GetMesh()->GetSkeletalMeshAsset() : nullptr;
	if (!TestNotNull(TEXT("Authored Partner body mesh exists"), PartnerMesh)) return false;
	Partner->GetMesh()->SetSkeletalMeshAsset(PartnerMesh);
	Partner->InputConfig = PartnerDefaults->InputConfig;

	// ReceivedPlayer can begin spectating. Attach the local player before possessing its gameplay pawn.
	PlayerState->SetShooterCharacter(Shooter);
	Controller->SetPlayerState(PlayerState);
	if (!Viewport.SetPlayer(*this, *Controller)) return false;
	Controller->Possess(Partner);
	if (!TestTrue(TEXT("Fixture is locally controlled"), Partner->IsLocallyControlled())) return false;
	Partner->AccelerateInputKeys = { EKeys::LeftShift };
	UOutlierAbilitySystemComponent* AbilitySystem = Partner->GetOutlierAbilitySystemComponent();
	AbilitySystem->InitializeForPawn(Partner);
	UPartnerCombatComponent* Combat = Partner->FindComponentByClass<UPartnerCombatComponent>();
	if (!TestNotNull(TEXT("Partner combat component exists"), Combat)) return false;
	Combat->RefreshCharacterRefsFromPlayerState();
	UPartnerVitalityComponent* Vitality = Partner->GetPartnerVitalityComponent();

	UDataTable* VitalityTable = NewObject<UDataTable>();
	VitalityTable->RowStruct = FOutlierVitalityDataRow::StaticStruct();
	FOutlierVitalityDataRow VitalityRow;
	VitalityRow.MaxHealth = 120.0f;
	VitalityTable->AddRow(TEXT("Partner"), VitalityRow);
	UDataTable* SurvivalTable = NewObject<UDataTable>();
	SurvivalTable->RowStruct = FPartnerSurvivalDataRow::StaticStruct();
	FPartnerSurvivalDataRow SurvivalRow;
	SurvivalRow.RebootTime = 0.25f;
	SurvivalTable->AddRow(TEXT("Default"), SurvivalRow);
	FDataTableRowHandle VitalityHandle;
	VitalityHandle.DataTable = VitalityTable;
	VitalityHandle.RowName = TEXT("Partner");
	FDataTableRowHandle SurvivalHandle;
	SurvivalHandle.DataTable = SurvivalTable;
	SurvivalHandle.RowName = TEXT("Default");
	if (!TestTrue(TEXT("Native vitality initializes"),
		Vitality->InitializeFromDataTables(VitalityHandle, SurvivalHandle))) return false;

	const auto Tick = [&](float Duration)
	{
		for (float Elapsed = 0.0f; Elapsed < Duration; Elapsed += 0.02f)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 0.02f);
		}
	};
	const auto PressBoost = [&]()
	{
		Controller->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			EKeys::LeftShift, IE_Pressed, uint64(0)));
		Partner->ToggleAccelerate();
	};
	const auto ReleaseBoost = [&]()
	{
		Controller->InputKey(FInputKeyEventArgs(nullptr, FInputDeviceId::CreateFromInternalId(0),
			EKeys::LeftShift, IE_Released, uint64(0)));
		Partner->ReleaseAccelerate();
	};
	const auto EnterReboot = [&]()
	{
		const uint32 Epoch = Partner->GetActionInputEpoch();
		TestTrue(TEXT("Lethal damage starts the real reboot lifecycle"),
			AbilitySystem->ApplyDamageToSelf(Partner->GetVitalAttributeSet()->GetHealth(), nullptr,
				Partner, OutlierGameplayTags::Damage::Weapon()));
		TestTrue(TEXT("Reboot effect is active"), Vitality->IsRebooting());
		TestFalse(TEXT("Reboot stops actual boost"), Partner->bIsAccelerate != 0);
		TestEqual(TEXT("Reboot preserves the current input session"), Partner->GetActionInputEpoch(), Epoch);
	};
	const auto CompleteReboot = [&]()
	{
		TestTrue(TEXT("Exact effect removal completes reboot"), Vitality->RemoveRebootEffect());
		TestFalse(TEXT("Reboot no longer blocks execution"), Vitality->IsRebooting());
	};

	Partner->AccelerateInputMode = EOutlierSprintInputMode::Hold;
	Partner->ResetAccelerateInput();
	Partner->HandleFlightModePreferenceChanged(EOutlierPartnerFlightMode::FreeMove);
	PressBoost();
	EnterReboot();
	TestEqual(TEXT("Reboot resets the active flight mode"), Partner->MoveMode, EPartnerMoveMode::Normal);
	CompleteReboot();
	TestEqual(TEXT("Reboot restores the stored free move preference"), Partner->MoveMode, EPartnerMoveMode::FreeMove);
	TestTrue(TEXT("A held boost resumes without another Press"), Partner->bIsAccelerate != 0);
	ReleaseBoost();
	PressBoost();
	EnterReboot();
	Partner->HandleFlightModePreferenceChanged(EOutlierPartnerFlightMode::AltitudeHold);
	Tick(0.35f);
	TestEqual(TEXT("Natural reboot expiry restores the latest flight preference"), Partner->MoveMode, EPartnerMoveMode::Normal);
	TestFalse(TEXT("Natural effect expiration completes reboot"), Vitality->IsRebooting());
	TestTrue(TEXT("Natural reboot completion also resumes held boost"), Partner->bIsAccelerate != 0);
	ReleaseBoost();
	EnterReboot();
	PressBoost();
	TestFalse(TEXT("New Press during reboot cannot execute boost"), Partner->bIsAccelerate != 0);
	CompleteReboot();
	TestTrue(TEXT("New Press held through completion resumes boost"), Partner->bIsAccelerate != 0);
	EnterReboot();
	ReleaseBoost();
	CompleteReboot();
	TestFalse(TEXT("Release during reboot cancels resumed boost"), Partner->bIsAccelerate != 0);
	EnterReboot();
	PressBoost();
	ReleaseBoost();
	CompleteReboot();
	TestFalse(TEXT("Press and Release during reboot never queue a boost"), Partner->bIsAccelerate != 0);

	Partner->AccelerateInputMode = EOutlierSprintInputMode::Toggle;
	Partner->ResetAccelerateInput();
	PressBoost();
	ReleaseBoost();
	EnterReboot();
	CompleteReboot();
	TestTrue(TEXT("Toggle ON intent survives reboot without a physical hold"), Partner->bIsAccelerate != 0);
	EnterReboot();
	PressBoost();
	ReleaseBoost();
	CompleteReboot();
	TestFalse(TEXT("Toggle OFF during reboot is retained"), Partner->bIsAccelerate != 0);

	Partner->AccelerateInputMode = EOutlierSprintInputMode::Hold;
	Partner->ResetAccelerateInput();
	PressBoost();
	EnterReboot();
	const uint32 OldEpoch = Partner->GetActionInputEpoch();
	Controller->FlushPressedKeys();
	Partner->ServerSetAccelerate_Implementation(true, 100, OldEpoch);
	CompleteReboot();
	TestFalse(TEXT("Focus Flush and stale ON cannot resume old boost"), Partner->bIsAccelerate != 0);
	Partner->ToggleAccelerate();
	TestFalse(TEXT("Synthetic Started after Flush cannot rearm boost"), Partner->bIsAccelerate != 0);
	ReleaseBoost();

	UClass* PistolClass = LoadClass<ARangedWeaponBase>(nullptr,
		TEXT("/Game/Blueprints/Partner/Weapon/BP_PartnerGun.BP_PartnerGun_C"));
	ARangedWeaponBase* Weapon = PistolClass ? World->SpawnActor<ARangedWeaponBase>(PistolClass) : nullptr;
	if (!TestNotNull(TEXT("Authored Partner Pistol exists"), Weapon)) return false;
	Weapon->DispatchBeginPlay();
	USkeletalMeshComponent* PistolMuzzle = Weapon->GetThirdPersonWeaponMesh();
	USkeletalMesh* PistolMesh = PistolMuzzle->GetSkeletalMeshAsset();
	Weapon->WeaponOwner = Partner;
	Weapon->bIsEquipped = true;
	Weapon->MagazineSize = 5;
	Weapon->CurrentAmmo = 0;
	Weapon->bIsAutomatic = false;
	Weapon->BurstShotCount = 0;
	Partner->CurrentWeapon = Weapon;
	Combat->ReloadDurationSeconds = 0.5f;
	Combat->StartAutoReload();
	TestTrue(TEXT("Empty magazine starts a reload before reboot"), Weapon->IsReloading());
	TestTrue(TEXT("Pistol crosshair shows the active reload"), Partner->GetPartnerCrosshairState().bPistolReloading);
	Tick(0.2f);
	const float ReloadProgress = Partner->GetPartnerCrosshairState().PistolReloadProgress;
	TestTrue(TEXT("The crosshair advances before the magazine is filled"), ReloadProgress > 0.0f && ReloadProgress < 1.0f);
	EnterReboot();
	TestFalse(TEXT("Reboot clears the interrupted reload lock"), Weapon->IsReloading());
	const FPartnerCrosshairState CancelledReloadState = Partner->GetPartnerCrosshairState();
	TestFalse(TEXT("Reboot clears the crosshair reload mode"), CancelledReloadState.bPistolReloading);
	TestEqual(TEXT("Reboot resets the crosshair reload progress"), CancelledReloadState.PistolReloadProgress, 0.0f);
	CompleteReboot();
	TestEqual(TEXT("Reboot immediately fills an empty magazine"), Weapon->GetCurrentAmmo(), 5);
	TestFalse(TEXT("Reboot completion leaves no reload timer"), World->GetTimerManager().IsTimerActive(Combat->ReloadTimerHandle));
	Weapon->CurrentAmmo = 3;
	Tick(0.6f);
	TestEqual(TEXT("Cancelled old reload cannot refill after reboot completion"), Weapon->GetCurrentAmmo(), 3);
	const FPartnerCrosshairState AmmoState = Partner->GetPartnerCrosshairState();
	TestEqual(TEXT("Crosshair receives the equipped pistol magazine size"), AmmoState.MaxAmmo, 5);
	TestEqual(TEXT("Crosshair receives the current pistol ammo"), AmmoState.CurrentAmmo, 3);

	// 시작 전 홀드와 재부팅 도중의 최신 해제를 분리해서 확인한다.
	EnterReboot();
	Combat->AllowAttackInput();
	Combat->TryStartAttack();
	TestTrue(TEXT("Attack Press during reboot records held intent"), Combat->IsAttackInputHeld());
	TestFalse(TEXT("Attack Press during reboot does not fire"), Weapon->IsAttacking());
	CompleteReboot();
	TestEqual(TEXT("Completion refills then resumes exactly one semi-auto shot"), Weapon->GetCurrentAmmo(), 4);
	Tick(0.2f);
	TestEqual(TEXT("Held semi-auto input does not repeatedly restart accepted shots"), Weapon->GetCurrentAmmo(), 4);
	TestFalse(TEXT("A duplicate completion cannot remove an already consumed reboot effect"), Vitality->RemoveRebootEffect());
	Partner->FinishActionsAfterReboot();
	TestEqual(TEXT("Duplicate completion does not refill or fire again"), Weapon->GetCurrentAmmo(), 4);
	EnterReboot();
	Combat->TryStopAttack();
	CompleteReboot();
	TestEqual(TEXT("Release during reboot fills without firing"), Weapon->GetCurrentAmmo(), 5);
	TestFalse(TEXT("Release during reboot leaves no held attack"), Combat->IsAttackInputHeld());

	EnterReboot();
	Combat->AllowAttackInput();
	Combat->TryStartAttack();
	Combat->TryStopAttack();
	CompleteReboot();
	Tick(0.1f);
	TestEqual(TEXT("Press and Release during reboot never queue a later shot"), Weapon->GetCurrentAmmo(), 5);
	EnterReboot();
	Combat->AllowAttackInput();
	Combat->TryStartAttack();
	const uint32 OldAttackEpoch = Partner->GetActionInputEpoch();
	Controller->FlushPressedKeys();
	Combat->ServerSetAttackHeld_Implementation(true, 100, OldAttackEpoch, false, nullptr);
	CompleteReboot();
	TestFalse(TEXT("Focus Flush and an old-session ON cannot retain attack input"), Combat->IsAttackInputHeld());
	TestEqual(TEXT("Focus loss prevents an old held attack from resuming"), Weapon->GetCurrentAmmo(), 5);
	Combat->TryStartAttack();
	TestFalse(TEXT("Synthetic attack Started after Flush cannot rearm attack"), Combat->IsAttackInputHeld());
	// 동일 세대 안에서도 최신 OFF보다 오래된 ON은 다시 행동을 시작할 수 없다.
	const uint32 AttackEpoch = Partner->GetActionInputEpoch();
	Combat->ServerSetAttackHeld_Implementation(false, 101, AttackEpoch, false, nullptr);
	Combat->ResetAttackInput();
	Combat->ServerSetAttackHeld_Implementation(true, 100, AttackEpoch, false, nullptr);
	TestFalse(TEXT("An older ON cannot override a newer OFF in the same session"), Combat->IsAttackInputHeld());
	Partner->ResetAccelerateInput();

	Weapon->bInfiniteAmmo = true;
	Weapon->CurrentAmmo = 2;
	EnterReboot();
	CompleteReboot();
	TestTrue(TEXT("Reboot preserves infinite ammo policy"), Weapon->bInfiniteAmmo != 0);
	TestEqual(TEXT("Reboot also refills the current infinite-ammo magazine"), Weapon->GetCurrentAmmo(), 5);
	Weapon->bInfiniteAmmo = false;

	// 발사 간격이 완료 시점에 남아 있어도 홀드 입력은 만료 후 한 번 재개한다.
	EnterReboot();
	Combat->AllowAttackInput();
	Combat->TryStartAttack();
	Weapon->PreservedAttackReadyAt = World->GetTimeSeconds() + 0.15f;
	CompleteReboot();
	TestEqual(TEXT("A remaining attack interval delays resumed fire"), Weapon->GetCurrentAmmo(), 5);
	Tick(0.3f);
	TestEqual(TEXT("Pending held input retries after the preserved interval"), Weapon->GetCurrentAmmo(), 4);
	Combat->TryStopAttack();

	// 재개 대기 중 다시 재부팅되면 이전 발사 예약은 취소되어야 한다.
	// 두 번째 재부팅에서 놓은 입력을 첫 번째 복구 타이머가 되살리지 않는지 확인한다.
	EnterReboot();
	Combat->AllowAttackInput();
	Combat->TryStartAttack();
	Weapon->PreservedAttackReadyAt = World->GetTimeSeconds() + 0.15f;
	CompleteReboot();
	TestEqual(TEXT("First reboot leaves a cooldown-delayed attack pending"), Weapon->GetCurrentAmmo(), 5);
	EnterReboot();
	Combat->TryStopAttack();
	CompleteReboot();
	Tick(0.3f);
	TestEqual(TEXT("Consecutive reboot and release cannot revive the previous pending shot"), Weapon->GetCurrentAmmo(), 5);
	TestFalse(TEXT("Consecutive reboot preserves the latest released attack intent"), Combat->IsAttackInputHeld());

	Partner->ResetAccelerateInput();
	const int32 AmmoBeforeExplicitRequest = Weapon->GetCurrentAmmo();
	const FRotator Aim(-10.0f, 35.0f, 0.0f);
	Controller->SetControlRotation(Aim);
	const FVector ViewPoint = Partner->GetFirstPersonCameraComponent()->GetComponentLocation();
	Partner->StartWeaponAttack();
	TestEqual(TEXT("Explicit Ability/BP attack remains usable without a physical key Press"),
		Weapon->GetCurrentAmmo(), AmmoBeforeExplicitRequest - 1);
	TestTrue(TEXT("Pistol starts at the Partner camera and aims along server Pitch and Yaw"),
		Weapon->LastResolvedShot.Start.Equals(ViewPoint, 0.1)
		&& Weapon->LastResolvedShot.BaseDirection.Equals(Aim.Vector(), 0.001));
	Partner->StopWeaponAttack();

	Tick(0.3f);
	const int32 AmmoBeforeMissingMuzzle = Weapon->GetCurrentAmmo();
	const uint32 ShotBeforeMissingMuzzle = Weapon->LastResolvedShot.ShotId;
	PistolMuzzle->SetSkeletalMeshAsset(nullptr);
	Partner->StartWeaponAttack();
	TestEqual(TEXT("Missing server muzzle consumes no pistol ammo"), Weapon->GetCurrentAmmo(), AmmoBeforeMissingMuzzle);
	TestEqual(TEXT("Missing server muzzle publishes no shot"), Weapon->LastResolvedShot.ShotId, ShotBeforeMissingMuzzle);
	Partner->StopWeaponAttack();
	PistolMuzzle->SetSkeletalMeshAsset(PistolMesh);

	// 시점 탄도 밖의 벽을 총구 전방에 둔다. 총구에서 탄착점으로 가는 경로만 벽에 막힌다.
	Controller->SetControlRotation(FRotator::ZeroRotator);
	const FVector CameraStart = Partner->GetFirstPersonCameraComponent()->GetComponentLocation();
	const FVector MuzzleStart = CameraStart + FVector(30.0, 100.0, 0.0);
	const FVector MuzzleOffset = MuzzleStart - PistolMuzzle->GetSocketLocation(Weapon->GetMuzzleSocketName());
	PistolMuzzle->AddWorldOffset(MuzzleOffset);
	AActor* Cover = World->SpawnActor<AActor>();
	UBoxComponent* CoverBox = NewObject<UBoxComponent>(Cover);
	Cover->SetRootComponent(CoverBox);
	CoverBox->SetBoxExtent(FVector(5.0, 25.0, 25.0));
	CoverBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	CoverBox->SetCollisionResponseToAllChannels(ECR_Ignore);
	CoverBox->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	CoverBox->RegisterComponent();
	Cover->SetActorLocation(MuzzleStart + FVector(40.0, 0.0, 0.0));
	Partner->StartWeaponAttack();
	TestTrue(TEXT("Pistol stops at cover that blocks only the muzzle path"),
		Weapon->LastResolvedShot.bOccluded && Weapon->LastResolvedShot.HitActor == Cover);
	TestEqual(TEXT("A shot that hits cover consumes one round"), Weapon->GetCurrentAmmo(), AmmoBeforeMissingMuzzle - 1);
	Partner->StopWeaponAttack();
	Cover->Destroy();
	PistolMuzzle->AddWorldOffset(-MuzzleOffset);
	Tick(0.3f);

	// 실제 레이저 에셋을 장착하고, 차징이 취소되어도 차단된 권총 입력이 살아나지 않는지 확인한다.
	UClass* LaserClass = LoadClass<ALaserWeapon>(nullptr,
		TEXT("/Game/Blueprints/Partner/Weapon/BP_PartnerLaser.BP_PartnerLaser_C"));
	if (!TestNotNull(TEXT("Partner Laser Blueprint resolves"), LaserClass))
	{
		return false;
	}
	ALaserWeapon* Laser = World->SpawnActor<ALaserWeapon>(LaserClass);
	if (!TestNotNull(TEXT("Partner Laser spawns"), Laser))
	{
		return false;
	}
	static_cast<ARangedWeaponBase*>(Laser)->InitializeFromDataTables();
	Partner->SetLaserWeapon(Laser);
	TestTrue(TEXT("Crosshair sees the equipped laser"), Partner->GetPartnerCrosshairState().bHasLaser);
	TestNull(TEXT("Partner Laser has no first-person mesh asset"), Laser->GetFirstPersonWeaponMesh()->GetSkeletalMeshAsset());
	TestNull(TEXT("Partner Laser has no third-person mesh asset"), Laser->GetThirdPersonWeaponMesh()->GetSkeletalMeshAsset());
	TestNull(TEXT("Partner Laser has no shadow mesh asset"), Laser->GetShadowWeaponMesh()->GetSkeletalMeshAsset());
	PistolMuzzle->SetSkeletalMeshAsset(nullptr);
	AddExpectedError(TEXT("[TurretDiag][LaserWeapon] MissingSocket"), EAutomationExpectedErrorFlags::Contains, 1, false);
	TestEqual(TEXT("Laser cannot charge without the equipped Pistol's third-person socket"), Laser->BeginConfiguredCharge(), 0u);

	PistolMuzzle->SetSkeletalMeshAsset(PistolMesh);
	Combat->TryStartLaserCharge();
	TestTrue(TEXT("Right press starts the equipped laser charge"), Combat->IsLaserCharging());
	TestFalse(TEXT("Pistol first-person mesh remains visible during laser charge"), Weapon->GetFirstPersonWeaponMesh()->bHiddenInGame);
	TestFalse(TEXT("Pistol third-person mesh remains visible during laser charge"), Weapon->GetThirdPersonWeaponMesh()->bHiddenInGame);
	const int32 AmmoBeforeBlockedPress = Weapon->GetCurrentAmmo();
	Partner->StartWeaponAttack();
	TestFalse(TEXT("Left press during charge is discarded"), Combat->IsAttackInputHeld());
	Combat->TryStopLaserCharge();
	TestFalse(TEXT("Early right release cancels the charge"), Combat->IsLaserCharging());
	TestEqual(TEXT("Early right release resets the crosshair"), Partner->GetPartnerCrosshairState().ChargeProgress, 0.0f);
	Tick(0.3f);
	TestEqual(TEXT("A blocked left press is never replayed"), Weapon->GetCurrentAmmo(), AmmoBeforeBlockedPress);
	Partner->StopWeaponAttack();
	Combat->TryStartLaserCharge();
	TestTrue(TEXT("Early release does not consume laser reuse cooldown"), Combat->IsLaserCharging());
	Tick(1.1f);
	const FRotator LaserReleaseAim(15.0f, -65.0f, 0.0f);
	Controller->SetControlRotation(LaserReleaseAim);
	const FVector LaserViewPoint = Partner->GetFirstPersonCameraComponent()->GetComponentLocation();
	Combat->TryStopLaserCharge();
	TestTrue(TEXT("Charged laser uses the server camera and aim at release"),
		Laser->LastResolvedShot.ShotId != 0 && Laser->LastResolvedShot.Start.Equals(LaserViewPoint, 0.1)
		&& Laser->LastResolvedShot.BaseDirection.Equals(LaserReleaseAim.Vector(), 0.001));
	Tick(Laser->GetReuseCooldown() + 0.1f);
	Combat->TryStartLaserCharge();
	TestTrue(TEXT("A new charge starts after the reuse cooldown"), Combat->IsLaserCharging());
	Partner->EquipWeapon(nullptr);
	TestFalse(TEXT("Unequipping the Pistol cancels laser charge"), Combat->IsLaserCharging());
	TestFalse(TEXT("Unequipping the Pistol clears laser charge presentation"), Laser->IsShowingCharge());
	return true;
}

#endif
