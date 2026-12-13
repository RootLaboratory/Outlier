#include "Network/OutlierArenaCapacityBots.h"

#if !UE_BUILD_SHIPPING

#include "AIController.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Drone/Partner/PartnerEMPComponent.h"
#include "Drone/Partner/PartnerHackComponent.h"
#include "Drone/Partner/PartnerPlayerController.h"
#include "Enemy/AutoTurret.h"
#include "Enemy/EnemyBase.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "NavigationSystem.h"
#include "Network/OutlierArenaSubsystem.h"
#include "OutlierGameMode.h"
#include "OutlierPlayerState.h"
#include "Room/RoomCombatSpawnPoint.h"
#include "Room/RoomCombatSubsystem.h"
#include "Room/RoomVolume.h"
#include "Shooter/ShooterCharacter.h"
#include "Shooter/ShooterCombatComponent.h"
#include "Shooter/ShooterInventoryComponent.h"
#include "Upgrade/OutlierPresetStageIds.h"
#include "Weapon/RangedWeaponBase.h"

#include <type_traits>

namespace ArenaCapacityBots
{
bool UsesMixedEnemyWave(const UWorld& World)
{
	static const bool bWorkerOptedIn =
		FParse::Param(FCommandLine::Get(), TEXT("OutlierArenaWorker"))
		&& FPlatformMisc::GetEnvironmentVariable(TEXT("OUTLIER_ARENA_CAPACITY_MIXED_WAVE")) == TEXT("1");
	return bWorkerOptedIn && World.GetNetMode() == NM_DedicatedServer;
}

namespace
{
struct FDriver
{
	TWeakObjectPtr<APawn> Pawn;
	TWeakObjectPtr<AEnemyBase> Target;
	TWeakObjectPtr<AEnemyBase> HackTarget;
	double NextDecision = 0;
	double NextAction = 0;
	double ReleaseFireAt = 0;
	double BeginHoldAt = 0;
	double CompleteHoldAt = 0;
	int32 Action = 0;
	uint32 HoldId = 0;
};

struct FRun
{
	FCounts Counts;
	FDriver Shooter;
	FDriver Partner;
	TWeakObjectPtr<AAIController> ProxyControllers[2];
	TWeakObjectPtr<AOutlierPlayerState> ProxyStates[2];
	FGameplayTag RoomTag;
	TOptional<FVector> StagingPoint;
	uint32 StagedGeneration = 0;
	TOptional<uint32> RestartGeneration;
	double NextSetup = 0;
	double LastActive = 0;
	double PhaseOffset = 0;
	int32 PreviousWave = INDEX_NONE;
	int32 PreviousPhase = INDEX_NONE;
	bool bStaged = false;
	bool bEverActive = false;
	bool bPartnerPossessing = false;
};

TWeakObjectPtr<UWorld> CurrentWorld;
FRun Run;

double GetPhaseOffset()
{
	int32 Slot = INDEX_NONE;
	if (!FParse::Value(FCommandLine::Get(), TEXT("ArenaSlot="), Slot))
	{
		FString Label;
		if (FParse::Value(FCommandLine::Get(), TEXT("OutlierArenaCapacityClient="), Label)
			&& Label.StartsWith(TEXT("Slot")))
		{
			Slot = FCString::Atoi(*Label + 4);
		}
	}
	// Fixed permutation keeps comparable slots on the same schedule when Worker count changes.
	return ((uint32(FMath::Max(0, Slot)) * 73u) % 97u) * 0.027;
}

FRun& GetRun(UWorld& World)
{
	if (CurrentWorld.Get() != &World)
	{
		CurrentWorld = &World;
		Run = FRun();
		Run.PhaseOffset = GetPhaseOffset();
	}
	return Run;
}

bool FindStagingPoint(UWorld& World, ARoomVolume& Room, FVector& OutGround)
{
	const FBox Bounds = Room.GetComponentsBoundingBox(true);
	const FVector Center = Bounds.GetCenter();
	const FVector Extent = Bounds.GetExtent();
	const UNavigationSystemV1* Nav = UNavigationSystemV1::GetCurrent(&World);
	for (const FVector2D Offset : {FVector2D(0, 0), FVector2D(.3, 0), FVector2D(-.3, 0), FVector2D(0, .3), FVector2D(0, -.3)})
	{
		const FVector Probe = Center + FVector(Offset.X * Extent.X, Offset.Y * Extent.Y, 0);
		FHitResult Hit;
		FNavLocation Floor;
		if (World.LineTraceSingleByChannel(Hit, Probe + FVector(0, 0, Extent.Z * .8),
			Probe - FVector(0, 0, Extent.Z * 1.2), ECC_WorldStatic) && Hit.ImpactNormal.Z > .6)
		{
			OutGround = Hit.ImpactPoint;
		}
		else if (Nav && Nav->ProjectPointToNavigation(Probe, Floor, FVector(650, 650, 1400)))
		{
			OutGround = Floor.Location;
		}
		else
		{
			continue;
		}
		if (Room.ContainsWorldLocation(OutGround + FVector(0, 0, 100))
			&& Room.ContainsWorldLocation(OutGround + FVector(0, 130, 170)))
		{
			return true;
		}
	}
	return false;
}

bool PlaceMixedWaveTurrets(UWorld& World, ARoomVolume& Room, const FVector& PlayerGround)
{
	const TSubclassOf<AAutoTurret> Laser = LoadClass<AAutoTurret>(nullptr,
		TEXT("/Game/Blueprints/Enemy/Turret/BP_LaserTurret.BP_LaserTurret_C"));
	const TSubclassOf<AAutoTurret> Burst = LoadClass<AAutoTurret>(nullptr,
		TEXT("/Game/Blueprints/Enemy/Turret/BP_RifleTurret.BP_RifleTurret_C"));
	if (!Laser || !Burst) return false;

	// Stage the four real wave actors in the room's streamed level so checkpoint reload owns their lifetime.
	const FVector Extent = Room.GetComponentsBoundingBox(true).GetExtent();
	const FVector Offsets[] = {
		FVector(0.35 * Extent.X, 0.25 * Extent.Y, 0), FVector(-0.35 * Extent.X, 0.25 * Extent.Y, 0),
		FVector(0.35 * Extent.X, -0.25 * Extent.Y, 0), FVector(-0.35 * Extent.X, -0.25 * Extent.Y, 0)
	};
	TArray<FTransform, TInlineAllocator<4>> Transforms;
	for (const FVector& Offset : Offsets)
	{
		const FVector Probe = PlayerGround + Offset;
		FHitResult Floor;
		if (!World.LineTraceSingleByChannel(Floor, Probe + FVector(0, 0, 350), Probe - FVector(0, 0, 250), ECC_WorldStatic)
			|| Floor.ImpactNormal.Z < 0.6 || !Room.ContainsWorldLocation(Floor.ImpactPoint + FVector(0, 0, 100)))
		{
			return false;
		}
		Transforms.Emplace(FRotator(0, (PlayerGround - Floor.ImpactPoint).Rotation().Yaw, 0), Floor.ImpactPoint);
	}
	FActorSpawnParameters Spawn;
	Spawn.OverrideLevel = Room.GetLevel();
	Spawn.bDeferConstruction = true;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	TArray<AAutoTurret*, TInlineAllocator<4>> Turrets;
	for (int32 Index = 0; Index < Transforms.Num(); ++Index)
	{
		const FTransform& Transform = Transforms[Index];
		AAutoTurret* Turret = World.SpawnActor<AAutoTurret>(Index < 2 ? Laser : Burst, Transform, Spawn);
		if (!Turret)
		{
			for (AAutoTurret* Placed : Turrets) Placed->Destroy();
			return false;
		}
		Turret->ConfigureArenaCapacityWave(Room.GetRoomTag(), FName(*FString::Printf(TEXT("ArenaCapacityTurret%d"), Index)));
		Turret->FinishSpawning(Transform);
		Turrets.Add(Turret);
	}
	URoomCombatSubsystem* Combat = World.GetSubsystem<URoomCombatSubsystem>();
	if (!Combat || Combat->GetRegisteredWaveTurretCount(Room.GetRoomTag(), 0, 0) != Turrets.Num())
	{
		for (AAutoTurret* Placed : Turrets) Placed->Destroy();
		return false;
	}
	return true;
}

template <typename T>
T* SpawnProxy(UWorld& World, AOutlierGameMode& Mode, FRun& State, int32 Index,
	const TCHAR* ClassPath, const FVector& Location, EOutlierPlayerRole Role)
{
	UClass* Class = LoadClass<T>(nullptr, ClassPath);
	if (!Class) return nullptr;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AAIController* Controller = World.SpawnActor<AAIController>();
	AOutlierPlayerState* PlayerState = World.SpawnActor<AOutlierPlayerState>();
	T* Pawn = World.SpawnActor<T>(Class, Location, FRotator::ZeroRotator, Spawn);
	if (!Controller || !PlayerState || !Pawn)
	{
		if (Pawn) Pawn->Destroy();
		if (PlayerState) PlayerState->Destroy();
		if (Controller) Controller->Destroy();
		return nullptr;
	}
	PlayerState->SetOwner(Controller);
	PlayerState->SetPlayerRole(Role);
	PlayerState->SetPairId(1);
	Controller->SetPlayerState(PlayerState);
	Controller->Possess(Pawn);
	Pawn->SetPlayerState(PlayerState);
	World.GetGameState()->AddPlayerState(PlayerState);
	if constexpr (std::is_same_v<T, AShooterCharacter>) PlayerState->SetShooterCharacter(Pawn);
	else PlayerState->SetPartnerCharacter(Pawn);
	State.ProxyControllers[Index] = Controller;
	State.ProxyStates[Index] = PlayerState;
	Mode.RefreshPairLinks(PlayerState);
	return Pawn;
}

void DestroyProxies(FRun& State)
{
	for (int32 Index = 0; Index < 2; ++Index)
	{
		if (AAIController* Controller = State.ProxyControllers[Index].Get())
		{
			if (APawn* Pawn = Controller->GetPawn()) Pawn->Destroy();
			Controller->Destroy();
		}
		if (AOutlierPlayerState* PlayerState = State.ProxyStates[Index].Get()) PlayerState->Destroy();
		State.ProxyControllers[Index].Reset();
		State.ProxyStates[Index].Reset();
	}
}

bool EquipPair(UWorld& World, AOutlierGameMode& Mode, AShooterCharacter& Shooter, APartnerCharacter& Partner)
{
	AOutlierPlayerState* ShooterState = Shooter.GetPlayerState<AOutlierPlayerState>();
	AOutlierPlayerState* PartnerState = Partner.GetPlayerState<AOutlierPlayerState>();
	UShooterInventoryComponent* Inventory = Shooter.GetInventoryComponent();
	if (!ShooterState || !PartnerState || !Inventory) return false;

	ShooterState->SetAcquiredSuit(true);
	PartnerState->SetAcquiredSuit(true);
	if (!Inventory->GetWeaponInSlot(EWeaponSlot::Melee)) Inventory->InitializeDefaultMeleeWeapon(ShooterState);
	if (!Inventory->GetWeaponInSlot(EWeaponSlot::Primary))
	{
		AWeaponBase* Rifle = AWeaponBase::SpawnLoadoutWeapon(&World, Mode.RestoreRifleClass.Get(), &Shooter);
		if (!Rifle || !Inventory->EquipSuitRifle(Rifle))
		{
			if (Rifle) Rifle->Destroy();
			return false;
		}
	}
	if (!IsValid(Partner.GetCurrentWeapon()))
	{
		UClass* PistolClass = LoadClass<ARangedWeaponBase>(nullptr,
			TEXT("/Game/Blueprints/Partner/Weapon/BP_PartnerGun.BP_PartnerGun_C"));
		AWeaponBase* Pistol = AWeaponBase::SpawnLoadoutWeapon(&World, PistolClass, &Partner);
		if (!Pistol) return false;
		Partner.EquipWeapon(Pistol);
		Pistol->ShowEquippedPresentation();
	}
	if (UPartnerHackComponent* Hack = Partner.FindComponentByClass<UPartnerHackComponent>())
	{
		Hack->RefreshCharacterRefsFromPlayerState();
	}
	Inventory->SelectWeaponSlot(EWeaponSlot::Primary);
	return IsValid(Inventory->GetWeaponInSlot(EWeaponSlot::Melee));
}

AEnemyBase* AimAtEnemy(UWorld& World, APawn& Pawn)
{
	AEnemyBase* Best = nullptr;
	double BestDistance = FMath::Square(6000.0);
	for (TActorIterator<AEnemyBase> It(&World); It; ++It)
	{
		AEnemyBase* Enemy = *It;
		if (Enemy == &Pawn || Enemy->IsHidden() || Enemy->IsDead() || Enemy->IsEnemyPossessed()
			|| (Enemy->IsPoolManaged() && Enemy->GetEnemyPoolState() != EEnemyPoolState::CombatActive))
		{
			continue;
		}
		const double Distance = FVector::DistSquared(Pawn.GetActorLocation(), Enemy->GetActorLocation());
		if (Distance >= BestDistance) continue;
		BestDistance = Distance;
		Best = Enemy;
	}
	return Best;
}

void DrivePawn(UWorld& World, AController& Controller, APawn& Pawn, FDriver& Bot, FCounts& Counts,
	double Now, double PhaseOffset)
{
	if (Bot.Pawn.Get() != &Pawn)
	{
		const bool bPossessed = Pawn.IsA<AEnemyBase>();
		const uint32 HoldId = Bot.HoldId;
		Bot = FDriver();
		Bot.HoldId = HoldId;
		Bot.Pawn = &Pawn;
		const double RoleOffset = Pawn.IsA<AShooterCharacter>() ? 0.4 : 0.85;
		Bot.NextAction = Now + (bPossessed ? 3.0 : RoleOffset + PhaseOffset);
		if (bPossessed) ++Counts.PossessionObserved;
	}

	AShooterCharacter* Shooter = Cast<AShooterCharacter>(&Pawn);
	APartnerCharacter* Partner = Cast<APartnerCharacter>(&Pawn);
	AEnemyBase* Possessed = Cast<AEnemyBase>(&Pawn);
	if ((!Shooter && !Partner && !Possessed) || (Shooter && Shooter->IsDead()) || (Partner && !Partner->CanAcceptInput())) return;

	if (Now >= Bot.NextDecision)
	{
		Bot.NextDecision = Now + 0.24;
		Bot.Target = AimAtEnemy(World, Pawn);
	}
	const AEnemyBase* Target = Bot.Target.Get();
	if (Target)
	{
		const FVector Delta = Target->GetActorLocation() - Pawn.GetPawnViewLocation();
		Controller.SetControlRotation(Delta.Rotation());
		const FVector Forward = Delta.GetSafeNormal2D();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
		const double DesiredRange = Shooter && Shooter->GetWeaponType() == EWeaponType::Melee ? 125.0 : 650.0;
		Pawn.AddMovementInput(Forward, Delta.Size2D() > DesiredRange ? 0.8f : 0.f);
		Pawn.AddMovementInput(Right, FMath::Fmod(Now + PhaseOffset, 2.0) < 1.0 ? 0.4f : -0.4f);
		++Counts.MoveInputs;
	}

	UShooterCombatComponent* Combat = Shooter ? Shooter->FindComponentByClass<UShooterCombatComponent>() : nullptr;
	if (Bot.ReleaseFireAt > 0 && Now >= Bot.ReleaseFireAt)
	{
		Bot.ReleaseFireAt = 0;
		if (Combat) Combat->TryStopAttack();
		if (Partner) Partner->StopWeaponAttack();
	}

	UPartnerHackComponent* Hack = Partner ? Partner->FindComponentByClass<UPartnerHackComponent>() : nullptr;
	if (Hack && Bot.BeginHoldAt > 0 && Now >= Bot.BeginHoldAt)
	{
		Bot.BeginHoldAt = 0;
		if (AEnemyBase* Candidate = Bot.Target.Get())
		{
			++Bot.HoldId;
			Bot.HackTarget = Candidate;
			Hack->ServerBeginHackHold(Candidate, Bot.HoldId);
			Bot.CompleteHoldAt = Now + 0.95;
		}
	}
	if (Hack && Bot.CompleteHoldAt > 0 && Now >= Bot.CompleteHoldAt)
	{
		Bot.CompleteHoldAt = 0;
		if (AEnemyBase* Candidate = Bot.HackTarget.Get()) Hack->ServerTryStartHack(Candidate, Bot.HoldId);
		Bot.HackTarget.Reset();
	}
	if (Now < Bot.NextAction || !Target) return;

	++Bot.Action;
	if (Combat)
	{
		UShooterInventoryComponent* Inventory = Shooter->GetInventoryComponent();
		const int32 Phase = Bot.Action % 8;
		Bot.NextAction = Now + 1.0;
		switch (Phase)
		{
		case 0:
			if (Inventory) Inventory->SelectWeaponSlot(EWeaponSlot::Primary);
			break;
		case 4:
			Combat->TryReload();
			++Counts.ReloadInputs;
			Bot.NextAction = Now + 2.0;
			break;
		case 5:
			if (Inventory) Inventory->SelectWeaponSlot(EWeaponSlot::Melee);
			break;
		default:
			if (Shooter->GetWeaponType() == EWeaponType::Melee) ++Counts.MeleeInputs;
			else ++Counts.ShotInputs;
			Combat->TryStartAttack();
			Bot.ReleaseFireAt = Now + 0.45;
			break;
		}
	}
	else if (Partner)
	{
		Bot.NextAction = Now + 1.25;
		if (Bot.Action % 8 == 4)
		{
			if (UPartnerEMPComponent* EMP = Partner->FindComponentByClass<UPartnerEMPComponent>()) EMP->TryEMP();
			++Counts.PartnerSkillInputs;
		}
		else if (Bot.Action % 8 == 7 && Hack)
		{
			Hack->TryHack();
			Bot.BeginHoldAt = Now + 0.35;
			++Counts.PossessionInputs;
		}
		else
		{
			Partner->StartWeaponAttack();
			Bot.ReleaseFireAt = Now + 0.30;
			++Counts.ShotInputs;
		}
	}
	else if (APartnerPlayerController* PC = Cast<APartnerPlayerController>(&Controller))
	{
		PC->ReleaseEnemyPossession();
		Bot.NextAction = Now + 1.0;
	}
}

void Restart(UOutlierArenaSubsystem& Arena, AOutlierGameMode& Mode, FRun& State,
	APlayerController* ShooterController, bool bProxyPair)
{
	const uint32 Generation = Arena.GetGameplayGeneration();
	if ((State.RestartGeneration.IsSet() && State.RestartGeneration.GetValue() == Generation)
		|| !Arena.IsGameplayLevelsReady()) return;
	if (bProxyPair)
	{
		const uint32 Reserved = Arena.ReserveGameplayGeneration();
		if (!Reserved) return;
		if (Arena.CommitGameplayGeneration(Reserved) && Arena.ReloadGameplayLevels(Reserved, false))
		{
			DestroyProxies(State);
			State.RestartGeneration = Generation;
			++State.Counts.RestartRequests;
		}
		else
		{
			Arena.CancelGameplayGeneration(Reserved);
		}
	}
	else if (ShooterController && Mode.RequestPresetRespawn(ShooterController, OutlierPresetStageIds::Level1))
	{
		State.RestartGeneration = Generation;
		++State.Counts.RestartRequests;
	}
}

void DriveServer(UWorld& World, FRun& State, double Now, bool bAllowProxyPair)
{
	AOutlierGameMode* Mode = World.GetAuthGameMode<AOutlierGameMode>();
	URoomCombatSubsystem* Rooms = World.GetSubsystem<URoomCombatSubsystem>();
	UOutlierArenaSubsystem* Arena = World.GetSubsystem<UOutlierArenaSubsystem>();
	if (!Mode || !Rooms || !Arena || !World.GetGameState()) return;

	APlayerController* ShooterController = nullptr;
	AShooterCharacter* Shooter = nullptr;
	APartnerCharacter* Partner = nullptr;
	bool bPartnerPossessing = false;
	State.Counts.RealPlayers = 0;
	for (FConstPlayerControllerIterator It = World.GetPlayerControllerIterator(); It; ++It)
	{
		APlayerController* PC = It->Get();
		AOutlierPlayerState* PlayerState = PC ? PC->GetPlayerState<AOutlierPlayerState>() : nullptr;
		if (!PlayerState || !PC->GetNetConnection() || PlayerState->GetPairId() == INDEX_NONE) continue;
		if (PlayerState->IsShooterPlayer())
		{
			ShooterController = PC;
			Shooter = Cast<AShooterCharacter>(PC->GetPawn());
			++State.Counts.RealPlayers;
		}
		else if (PlayerState->IsPartnerPlayer())
		{
			Partner = PlayerState->GetPartnerCharacter();
			bPartnerPossessing = IsValid(PC->GetPawn()) && PC->GetPawn()->IsA<AEnemyBase>();
			++State.Counts.RealPlayers;
		}
	}
	if (bPartnerPossessing && !State.bPartnerPossessing) ++State.Counts.PossessionObserved;
	State.bPartnerPossessing = bPartnerPossessing;

	const bool bProxyPair = bAllowProxyPair && State.Counts.RealPlayers == 0;
	const uint32 Generation = Arena->GetGameplayGeneration();
	if (State.StagedGeneration != Generation)
	{
		State.StagedGeneration = Generation;
		State.bStaged = false;
		State.StagingPoint.Reset();
		State.bEverActive = false;
		State.PreviousWave = INDEX_NONE;
		State.PreviousPhase = INDEX_NONE;
	}
	if (!State.RoomTag.IsValid()) State.RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01")), false);
	const ERoomCombatState RoomState = Rooms->GetRoomState(State.RoomTag);
	State.Counts.ActiveRooms = RoomState == ERoomCombatState::Combat ? 1 : 0;
	State.Counts.AliveEnemies = Rooms->GetAliveEnemyCount(State.RoomTag);
	State.Counts.WaveBaselineEnemies = Rooms->GetWaveBaselineEnemyCount(State.RoomTag);
	if (State.Counts.ActiveRooms > 0 && State.Counts.AliveEnemies > 0)
	{
		State.bEverActive = true;
		State.LastActive = Now;
		const int32 Phase = Rooms->GetCurrentCombatPhaseIndex(State.RoomTag);
		const int32 Wave = Rooms->GetCurrentWaveIndex(State.RoomTag);
		if (Wave != INDEX_NONE && (Phase != State.PreviousPhase || Wave != State.PreviousWave))
		{
			++State.Counts.WaveStarts;
			State.PreviousPhase = Phase;
			State.PreviousWave = Wave;
		}
	}
	if (bProxyPair)
	{
		AAIController* ProxyShooter = State.ProxyControllers[0].Get();
		AAIController* ProxyPartner = State.ProxyControllers[1].Get();
		Shooter = ProxyShooter ? Cast<AShooterCharacter>(ProxyShooter->GetPawn()) : nullptr;
		Partner = ProxyPartner ? Cast<APartnerCharacter>(ProxyPartner->GetPawn()) : nullptr;
		State.Counts.ProxyPawns = int32(Shooter != nullptr) + int32(Partner != nullptr);
		if (State.bStaged && ProxyShooter && Shooter)
			DrivePawn(World, *ProxyShooter, *Shooter, State.Shooter, State.Counts, Now, State.PhaseOffset);
		if (State.bStaged && ProxyPartner && Partner)
			DrivePawn(World, *ProxyPartner, *Partner, State.Partner, State.Counts, Now, State.PhaseOffset);
	}
	else
	{
		State.Counts.ProxyPawns = 0;
	}
	// The checkpoint recovery handshake must release the new pair before benchmark restaging.
	if (!bProxyPair && Mode->IsArenaGameplayTransitionLocked()) return;
	if (State.NextSetup == 0) State.NextSetup = Now + State.PhaseOffset;
	if (Now < State.NextSetup) return;
	State.NextSetup = Now + 0.5;
	const bool bShooterDied = Shooter && Shooter->IsDead();
	if ((bProxyPair && bShooterDied) || (State.bEverActive && (bShooterDied
		|| RoomState == ERoomCombatState::Cleared
		|| (Now - State.LastActive > 20.0 + State.PhaseOffset && State.Counts.AliveEnemies == 0))))
	{
		Restart(*Arena, *Mode, State, ShooterController, bProxyPair);
		return;
	}
	if (!Arena->IsGameplayLevelsReady()) return;
	ARoomVolume* Room = Rooms->GetRegisteredRoomVolume(State.RoomTag);
	if (!Room) return;

	if (!State.StagingPoint.IsSet())
	{
		FVector Ground;
		if (!FindStagingPoint(World, *Room, Ground)) return;
		State.StagingPoint = Ground;
	}
	const FVector Ground = State.StagingPoint.GetValue();
	if (bProxyPair && !Shooter && !Partner)
	{
		Shooter = SpawnProxy<AShooterCharacter>(World, *Mode, State, 0,
			TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"), Ground + FVector(0, 0, 100),
			EOutlierPlayerRole::Shooter);
		Partner = SpawnProxy<APartnerCharacter>(World, *Mode, State, 1,
			TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"), Ground + FVector(0, 130, 170),
			EOutlierPlayerRole::Partner);
		if (!Shooter || !Partner)
		{
			DestroyProxies(State);
			return;
		}
		Mode->RefreshPairLinks(Shooter->GetPlayerState<AOutlierPlayerState>());
		World.GetWorldSettings()->SetPauserPlayerState(nullptr);
	}
	if (!Shooter || !Partner) return;
	if (!State.bStaged)
	{
		if (!EquipPair(World, *Mode, *Shooter, *Partner)) return;
		if (UsesMixedEnemyWave(World) && !PlaceMixedWaveTurrets(World, *Room, Ground)) return;
		Shooter->SetActorLocation(Ground + FVector(0, 0, 100), false, nullptr, ETeleportType::TeleportPhysics);
		Partner->SetActorLocation(Ground + FVector(0, 130, 170), false, nullptr, ETeleportType::TeleportPhysics);
		Room->RefreshOverlappingRoomAssignments();
		State.bStaged = true;
	}
	if (RoomState == ERoomCombatState::Dormant)
	{
		Rooms->TryStartInitialDetectionForPlayers(State.RoomTag);
	}
	if (RoomState == ERoomCombatState::WaitingForTrigger)
	{
		TArray<FGameplayTag> Groups = { FGameplayTag() };
		for (TActorIterator<ARoomCombatSpawnPoint> It(&World); It; ++It)
		{
			if (It->GetRoomTag() == State.RoomTag) Groups.AddUnique(It->GetActivationGroupTag());
		}
		for (const FGameplayTag Group : Groups)
		{
			FRoomCombatTriggerContext Context;
			if (Rooms->CreateTriggerContext(Shooter, State.RoomTag, Group, Context)
				&& Rooms->StartTriggeredSequence(Shooter, Context)) break;
		}
	}
}
}

void Tick(UWorld& World, double Now, bool bAllowProxyPair)
{
	FRun& State = GetRun(World);
	if (World.GetNetMode() == NM_DedicatedServer)
	{
		DriveServer(World, State, Now, bAllowProxyPair);
	}
	else if (World.GetNetMode() == NM_Client)
	{
		AFirstPersonPlayerController* PC = Cast<AFirstPersonPlayerController>(World.GetFirstPlayerController());
		APawn* Pawn = PC && PC->IsLocalController() && !PC->IsArenaPlacementInputLocked() ? PC->GetPawn() : nullptr;
		if (Pawn)
		{
			DrivePawn(World, *PC, *Pawn, Pawn->IsA<AShooterCharacter>() ? State.Shooter : State.Partner,
				State.Counts, Now, State.PhaseOffset);
		}
	}
}

FCounts Snapshot(UWorld& World)
{
	return GetRun(World).Counts;
}

bool ManagesProxyDeath(const AShooterCharacter& Shooter)
{
	const AAIController* Proxy = Run.ProxyControllers[0].Get();
	return CurrentWorld.Get() == Shooter.GetWorld() && Proxy && Proxy->GetPawn() == &Shooter;
}
}

#else

namespace ArenaCapacityBots
{
void Tick(UWorld&, double, bool) {}
FCounts Snapshot(UWorld&) { return {}; }
bool ManagesProxyDeath(const AShooterCharacter&) { return false; }
}

#endif
