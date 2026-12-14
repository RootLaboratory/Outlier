#if WITH_DEV_AUTOMATION_TESTS

#include "Components/BoxComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/StateTreeComponent.h"
#include "Drone/Partner/HackableComponent.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Enemy/AutoTurret.h"
#include "Enemy/EnemyAdaptationSubsystem.h"
#include "Enemy/EnemyBase.h"
#include "Enemy/EnemyPoolDefinition.h"
#include "Enemy/EnemyPoolSubsystem.h"
#include "Enemy/EnemyRoomSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EnvironmentQuery/EnvQueryManager.h"
#include "EngineUtils.h"
#include "GameFramework/GameStateBase.h"
#include "HAL/IConsoleManager.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "Network/OutlierArenaSubsystem.h"
#include "OutlierPlayerState.h"
#include "Room/RoomCombatBarrier.h"
#include "Room/RoomCombatDefinition.h"
#include "Room/RoomCombatSpawnPoint.h"
#include "Room/RoomCombatSubsystem.h"
#include "Room/RoomTagComponent.h"
#include "Room/RoomVolume.h"
#include "Save/OutlierSaveSubSystem.h"
#include "Shooter/ShooterCharacter.h"
#include "UObject/UnrealType.h"
#include "GameplayTags/OutlierGameplayTags.h"

namespace
{
	FRoomCombatRoomDefinition& AddRoomDefinition(
		URoomCombatDefinition* Definition,
		FGameplayTag RoomTag)
	{
		FRoomCombatRoomDefinition& RoomDefinition =
			Definition->RoomDefinitions.AddDefaulted_GetRef();
		RoomDefinition.RoomTag = RoomTag;
		return RoomDefinition;
	}

	void AddSingleWaveDefinition(URoomCombatDefinition* Definition, FGameplayTag RoomTag)
	{
		FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
		FRoomCombatPhaseDefinition Phase;
		Phase.StartPolicy = ERoomCombatPhaseStartPolicy::InitialDetection;
		Phase.Waves.AddDefaulted();
		RoomDefinition.CombatPhases.Add(Phase);
	}

	void AddStealthThenHackDefinition(URoomCombatDefinition* Definition, FGameplayTag RoomTag)
	{
		FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
		FRoomCombatEnemyEntry EnemyEntry;
		EnemyEntry.EnemyClass = AEnemyBase::StaticClass();

		FRoomCombatPhaseDefinition InitialPhase;
		InitialPhase.StartPolicy = ERoomCombatPhaseStartPolicy::InitialDetection;
		InitialPhase.Waves.AddDefaulted();
		FRoomCombatWaveDefinition ReinforcementWave;
		ReinforcementWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		ReinforcementWave.Enemies.Add(EnemyEntry);
		InitialPhase.Waves.Add(ReinforcementWave);
		RoomDefinition.CombatPhases.Add(InitialPhase);

		FRoomCombatPhaseDefinition HackPhase;
		// 기존 암살/해킹 테스트는 즉시 트리거 정책을 검증한다. 전환 딜레이는 별도로 검증한다.
		HackPhase.DelayBeforeStartSeconds = 0.0f;
		HackPhase.StartPolicy = ERoomCombatPhaseStartPolicy::HackTrigger;
		FRoomCombatWaveDefinition HackWave;
		HackWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		HackWave.Enemies.Add(EnemyEntry);
		HackPhase.Waves.Add(HackWave);
		RoomDefinition.CombatPhases.Add(HackPhase);
	}

	void AddSpawnWaveDefinition(
		URoomCombatDefinition* Definition,
		FGameplayTag RoomTag,
		int32 EnemyCount)
	{
		FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
		FRoomCombatPhaseDefinition Phase;
		Phase.StartPolicy = ERoomCombatPhaseStartPolicy::InitialDetection;
		Phase.Waves.AddDefaulted();

		FRoomCombatWaveDefinition SpawnWave;
		SpawnWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		FRoomCombatEnemyEntry& EnemyEntry = SpawnWave.Enemies.AddDefaulted_GetRef();
		EnemyEntry.EnemyClass = AEnemyBase::StaticClass();
		EnemyEntry.Count = EnemyCount;
		Phase.Waves.Add(SpawnWave);
		RoomDefinition.CombatPhases.Add(Phase);
	}

	void AddWaveProgressDefinition(URoomCombatDefinition* Definition, FGameplayTag RoomTag)
	{
		FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
		FRoomCombatPhaseDefinition Phase;
		Phase.StartPolicy = ERoomCombatPhaseStartPolicy::InitialDetection;

		FRoomCombatWaveDefinition& PreplacedWave = Phase.Waves.AddDefaulted_GetRef();
		PreplacedWave.NextWaveRemainingRatio = 0.5f;

		FRoomCombatWaveDefinition& ReinforcementWave = Phase.Waves.AddDefaulted_GetRef();
		ReinforcementWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		ReinforcementWave.NextWaveRemainingRatio = 0.5f;
		FRoomCombatEnemyEntry& ReinforcementEntry =
			ReinforcementWave.Enemies.AddDefaulted_GetRef();
		ReinforcementEntry.EnemyClass = AEnemyBase::StaticClass();
		ReinforcementEntry.Count = 2;

		FRoomCombatWaveDefinition& FinalWave = Phase.Waves.AddDefaulted_GetRef();
		FinalWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		FRoomCombatEnemyEntry& FinalEntry = FinalWave.Enemies.AddDefaulted_GetRef();
		FinalEntry.EnemyClass = AEnemyBase::StaticClass();
		FinalEntry.Count = 1;

		RoomDefinition.CombatPhases.Add(Phase);
	}

	void AddWaveTurretDefinition(
		URoomCombatDefinition* Definition,
		FGameplayTag RoomTag,
		int32 ExpectedTurretCount)
	{
		FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
		FRoomCombatPhaseDefinition& Phase = RoomDefinition.CombatPhases.AddDefaulted_GetRef();
		Phase.StartPolicy = ERoomCombatPhaseStartPolicy::HackTrigger;
		FRoomCombatWaveDefinition& Wave = Phase.Waves.AddDefaulted_GetRef();
		Wave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		Wave.ExpectedWaveTurretCount = ExpectedTurretCount;
	}

	void AddMixedWaveTurretDefinition(
		URoomCombatDefinition* Definition,
		FGameplayTag RoomTag,
		int32 ExpectedTurretCount)
	{
		FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
		FRoomCombatPhaseDefinition& Phase = RoomDefinition.CombatPhases.AddDefaulted_GetRef();
		Phase.StartPolicy = ERoomCombatPhaseStartPolicy::InitialDetection;
		Phase.Waves.AddDefaulted();

		FRoomCombatWaveDefinition& MixedWave = Phase.Waves.AddDefaulted_GetRef();
		MixedWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		MixedWave.ExpectedWaveTurretCount = ExpectedTurretCount;
		FRoomCombatEnemyEntry& EnemyEntry = MixedWave.Enemies.AddDefaulted_GetRef();
		EnemyEntry.EnemyClass = AEnemyBase::StaticClass();
		EnemyEntry.Count = 1;
	}

	AEnemyBase* SpawnTestEnemy(UWorld* World, FGameplayTag RoomTag)
	{
		AEnemyBase* Enemy = World->SpawnActor<AEnemyBase>(
			AEnemyBase::StaticClass(),
			FTransform::Identity,
			FActorSpawnParameters());
		if (Enemy && Enemy->GetRoomTagComp())
		{
			Enemy->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
		}
		return Enemy;
	}

	void DispatchBeginPlayForTest(AActor* Actor)
	{
		// InitializeActorsForPlay만 호출한 자동화 World는 지연 스폰 Actor에 BeginPlay를 보내지 않을 수 있다.
		// 실제 맵 배치와 같은 등록 경로를 검증하도록, 아직 시작하지 않은 Actor만 명시적으로 시작한다.
		if (Actor && !Actor->HasActorBegunPlay())
		{
			Actor->DispatchBeginPlay();
		}
	}

	ARoomCombatBarrier* SpawnTestBarrier(UWorld* World, FGameplayTag RoomTag)
	{
		ARoomCombatBarrier* Barrier = World->SpawnActorDeferred<ARoomCombatBarrier>(
			ARoomCombatBarrier::StaticClass(), FTransform::Identity);
		if (!Barrier)
		{
			return nullptr;
		}
		FStructProperty* RoomTagProperty = FindFProperty<FStructProperty>(
			ARoomCombatBarrier::StaticClass(), TEXT("RoomTag"));
		if (!RoomTagProperty)
		{
			Barrier->Destroy();
			return nullptr;
		}
		*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(Barrier) = RoomTag;
		Barrier->FinishSpawning(FTransform::Identity);
		DispatchBeginPlayForTest(Barrier);
		return Barrier;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatWeightedSpawnPointTest,
	"Outlier.Room.WeightedSpawnPoint",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatWeightedSpawnPointTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const TArray<float> Weights = { 2.0f, 1.0f };
	TArray<int32> AssignedCounts = { 0, 0 };
	for (int32 RequestIndex = 0; RequestIndex < 6; ++RequestIndex)
	{
		const int32 SelectedIndex = RoomCombat::SelectWeightedSpawnPoint(
			Weights,
			AssignedCounts,
			RequestIndex);
		if (TestTrue(TEXT("A weighted candidate is selected"),
			AssignedCounts.IsValidIndex(SelectedIndex)))
		{
			++AssignedCounts[SelectedIndex];
		}
	}

	TestEqual(TEXT("Weight 2 receives four of six assignments"), AssignedCounts[0], 4);
	TestEqual(TEXT("Weight 1 receives two of six assignments"), AssignedCounts[1], 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatSubsystemRuntimeTest,
	"Outlier.Room.CombatRuntime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatSubsystemRuntimeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Room combat runtime world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	World->InitializeActorsForPlay(FURL());

	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* CombatSubsystem = World->GetSubsystem<URoomCombatSubsystem>();
	if (!TestNotNull(TEXT("Room combat subsystem is created"), CombatSubsystem))
	{
		CleanupWorld();
		return false;
	}

	const FGameplayTag FirstRoomTag = FGameplayTag::RequestGameplayTag(
		FName(TEXT("Room.Level01.1")));
	const FGameplayTag SecondRoomTag = FGameplayTag::RequestGameplayTag(
		FName(TEXT("Room.Level01.2")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddSingleWaveDefinition(Definition, FirstRoomTag);
	AddSingleWaveDefinition(Definition, SecondRoomTag);
	CombatSubsystem->SetCombatDefinitionForTesting(Definition);
	ARoomVolume* FirstRoom = World->SpawnActor<ARoomVolume>();
	ARoomVolume* SecondRoom = World->SpawnActor<ARoomVolume>();
	AEnemyBase* FirstEnemy = SpawnTestEnemy(World, FirstRoomTag);
	AEnemyBase* SecondEnemy = SpawnTestEnemy(World, SecondRoomTag);
	if (!TestNotNull(TEXT("First RoomVolume is spawned"), FirstRoom)
		|| !TestNotNull(TEXT("Second RoomVolume is spawned"), SecondRoom)
		|| !TestNotNull(TEXT("First preplaced Enemy is spawned"), FirstEnemy)
		|| !TestNotNull(TEXT("Second preplaced Enemy is spawned"), SecondEnemy))
	{
		CleanupWorld();
		return false;
	}

	TestTrue(TEXT("First Room registers"),
		CombatSubsystem->RegisterRoom(FirstRoom, FirstRoomTag));
	TestTrue(TEXT("Second Room registers"),
		CombatSubsystem->RegisterRoom(SecondRoom, SecondRoomTag));
	TestTrue(TEXT("A registered Room can be queried"),
		CombatSubsystem->IsRoomRegistered(FirstRoomTag));
	TestTrue(TEXT("Navigation resolves the exact registered room"),
		CombatSubsystem->GetRegisteredRoomVolume(FirstRoomTag) == FirstRoom);
	TestNull(TEXT("Invalid room tag does not resolve another room"),
		CombatSubsystem->GetRegisteredRoomVolume(FGameplayTag()));
	CombatSubsystem->RegisterPreplacedEnemy(FirstEnemy);
	CombatSubsystem->RegisterPreplacedEnemy(SecondEnemy);
	TestEqual(TEXT("A preplaced Enemy is counted"),
		CombatSubsystem->GetAliveEnemyCount(FirstRoomTag), 1);

	TestTrue(TEXT("Initial detection starts the first Room"),
		CombatSubsystem->NotifyRoomCombatStarted(FirstRoomTag));
	TestEqual(TEXT("The first Room enters Combat"),
		CombatSubsystem->GetRoomState(FirstRoomTag), ERoomCombatState::Combat);
	TestTrue(TEXT("Repeated alerts for the active Room are accepted"),
		CombatSubsystem->NotifyRoomCombatStarted(FirstRoomTag));
	TestFalse(TEXT("Another Room cannot start while combat is active"),
		CombatSubsystem->NotifyRoomCombatStarted(SecondRoomTag));
	TestEqual(TEXT("Combat reserves only the first Room"),
		CombatSubsystem->GetActiveCombatRoomTag(), FirstRoomTag);
	TestEqual(TEXT("The other Room remains dormant"),
		CombatSubsystem->GetRoomState(SecondRoomTag), ERoomCombatState::Dormant);

	ARoomCombatSpawnPoint* ActiveSpawnPoint =
		World->SpawnActor<ARoomCombatSpawnPoint>();
	ARoomCombatSpawnPoint* OtherRoomSpawnPoint =
		World->SpawnActor<ARoomCombatSpawnPoint>();
	ARoomCombatSpawnPoint* GroupSpawnPoint =
		World->SpawnActor<ARoomCombatSpawnPoint>();
	if (!TestNotNull(TEXT("Active SpawnPoint is spawned"), ActiveSpawnPoint)
		|| !TestNotNull(TEXT("Other Room SpawnPoint is spawned"), OtherRoomSpawnPoint)
		|| !TestNotNull(TEXT("Activation group SpawnPoint is spawned"), GroupSpawnPoint))
	{
		CleanupWorld();
		return false;
	}

	FGameplayTagContainer FirstRoomSpawnTags;
	FirstRoomSpawnTags.AddTag(FirstRoomTag);
	FGameplayTagContainer SecondRoomSpawnTags;
	SecondRoomSpawnTags.AddTag(SecondRoomTag);
	GroupSpawnPoint->SetRuntimeActive(false);

	TestTrue(TEXT("Active SpawnPoint registers"), CombatSubsystem->RegisterSpawnPoint(
		ActiveSpawnPoint,
		FirstRoomTag,
		FirstRoomSpawnTags,
		FGameplayTag()));
	TestTrue(TEXT("Other Room SpawnPoint registers"), CombatSubsystem->RegisterSpawnPoint(
		OtherRoomSpawnPoint,
		SecondRoomTag,
		SecondRoomSpawnTags,
		FGameplayTag()));
	TestTrue(TEXT("Activation group SpawnPoint registers"), CombatSubsystem->RegisterSpawnPoint(
		GroupSpawnPoint,
		FirstRoomTag,
		FirstRoomSpawnTags,
		SecondRoomTag));
	TestTrue(TEXT("Duplicate registration is idempotent"), CombatSubsystem->RegisterSpawnPoint(
		ActiveSpawnPoint,
		FirstRoomTag,
		FirstRoomSpawnTags,
		FGameplayTag()));
	TestEqual(TEXT("Duplicate registration does not add another entry"),
		CombatSubsystem->GetRegisteredSpawnPointCount(FirstRoomTag), 2);
	UStaticMeshComponent* SpawnVisual = ActiveSpawnPoint->FindComponentByClass<UStaticMeshComponent>();
	if (!TestNotNull(TEXT("SpawnPoint visual component"), SpawnVisual))
	{
		CleanupWorld();
		return false;
	}
	const ECollisionEnabled::Type InitialSpawnCollision = SpawnVisual->GetCollisionEnabled();

	TArray<ARoomCombatSpawnPoint*> EligibleSpawnPoints;
	CombatSubsystem->GetEligibleSpawnPoints(
		FirstRoomTag,
		FirstRoomTag,
		EligibleSpawnPoints);
	TestEqual(TEXT("Only the active matching SpawnPoint is eligible"),
		EligibleSpawnPoints.Num(), 1);
	TestTrue(TEXT("The eligible SpawnPoint belongs to the active Room"),
		EligibleSpawnPoints.Contains(ActiveSpawnPoint));

	CombatSubsystem->GetEligibleSpawnPoints(
		FirstRoomTag,
		SecondRoomTag,
		EligibleSpawnPoints);
	TestTrue(TEXT("A mismatched required SpawnPoint tag returns no candidates"),
		EligibleSpawnPoints.IsEmpty());
	CombatSubsystem->GetEligibleSpawnPoints(
		SecondRoomTag,
		FGameplayTag(),
		EligibleSpawnPoints);
	TestTrue(TEXT("An inactive combat Room returns no SpawnPoint candidates"),
		EligibleSpawnPoints.IsEmpty());

	CombatSubsystem->SetActivationGroupActive(
		FirstRoomTag,
		SecondRoomTag,
		true);
	CombatSubsystem->GetEligibleSpawnPoints(
		FirstRoomTag,
		FirstRoomTag,
		EligibleSpawnPoints);
	TestEqual(TEXT("Activating a group adds its SpawnPoint to the candidates"),
		EligibleSpawnPoints.Num(), 2);
	CombatSubsystem->GetEligibleSpawnPoints(
		FirstRoomTag,
		FGameplayTag(),
		EligibleSpawnPoints);
	TestEqual(TEXT("An empty required tag accepts every active SpawnPoint"),
		EligibleSpawnPoints.Num(), 2);
	const FGameplayTag ParentSpawnTag = FGameplayTag::RequestGameplayTag(
		FName(TEXT("Room.Level01")));
	CombatSubsystem->GetEligibleSpawnPoints(
		FirstRoomTag,
		ParentSpawnTag,
		EligibleSpawnPoints);
	TestEqual(TEXT("A parent required tag accepts child SpawnPoint tags"),
		EligibleSpawnPoints.Num(), 2);

	GroupSpawnPoint->Destroy();
	TestEqual(TEXT("SpawnPoint EndPlay unregisters its entry"),
		CombatSubsystem->GetRegisteredSpawnPointCount(FirstRoomTag), 1);

	CombatSubsystem->NotifyEnemyDefeated(FirstEnemy);
	TestEqual(TEXT("The last defeated Enemy clears a single-Wave Room"),
		CombatSubsystem->GetRoomState(FirstRoomTag), ERoomCombatState::Cleared);
	TestTrue(TEXT("Clear marks the SpawnPoint without removing its Actor"),
		IsValid(ActiveSpawnPoint) && ActiveSpawnPoint->IsRoomCleared());
	TestTrue(TEXT("SpawnPoint replicates its cleared presentation to clients"),
		ActiveSpawnPoint->GetIsReplicated());
	TestFalse(TEXT("A cleared SpawnPoint is ineligible even when its group is enabled"),
		ActiveSpawnPoint->IsRuntimeActive());
	TestTrue(TEXT("Clear keeps the SpawnPoint mesh visible"), SpawnVisual->IsVisible());
	TestEqual(TEXT("Clear preserves SpawnPoint collision"),
		SpawnVisual->GetCollisionEnabled(), InitialSpawnCollision);
	TestFalse(TEXT("Uncleared Room SpawnPoint remains available"),
		OtherRoomSpawnPoint->IsRoomCleared());
	ARoomCombatSpawnPoint* LateClearedPoint = World->SpawnActor<ARoomCombatSpawnPoint>();
	TestTrue(TEXT("Late SpawnPoint registers after Room clear"),
		CombatSubsystem->RegisterSpawnPoint(LateClearedPoint, FirstRoomTag,
			FGameplayTagContainer(), FGameplayTag()));
	TestTrue(TEXT("Late SpawnPoint inherits cleared state"), LateClearedPoint->IsRoomCleared());
	CombatSubsystem->UnregisterRoom(FirstRoom);
	TestNull(TEXT("Unregistered room cannot be used for navigation"),
		CombatSubsystem->GetRegisteredRoomVolume(FirstRoomTag));
	ARoomCombatSpawnPoint* BeforeRoomPoint = World->SpawnActor<ARoomCombatSpawnPoint>();
	TestTrue(TEXT("SpawnPoint can register before restored Room"),
		CombatSubsystem->RegisterSpawnPoint(BeforeRoomPoint, FirstRoomTag,
			FGameplayTagContainer(), FGameplayTag()));
	TestTrue(TEXT("SpawnPoint loaded first reads saved Room completion"),
		BeforeRoomPoint->IsRoomCleared());
	TestTrue(TEXT("Room can register after its SpawnPoints"),
		CombatSubsystem->RegisterRoom(FirstRoom, FirstRoomTag));
	TestTrue(TEXT("Restored Room remains cleared"),
		CombatSubsystem->GetRoomState(FirstRoomTag) == ERoomCombatState::Cleared);
	UOutlierSaveSubSystem* SaveSubsystem = World->GetGameInstance()
		? World->GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr;
	if (TestNotNull(TEXT("Save subsystem"), SaveSubsystem))
	{
		CombatSubsystem->UnregisterRoom(FirstRoom);
		SaveSubsystem->SetWorldProgressState(
			EOutlierWorldProgressType::CompletedEncounter, FirstRoomTag.GetTagName(), false);
		TestTrue(TEXT("Room can register after rollback"),
			CombatSubsystem->RegisterRoom(FirstRoom, FirstRoomTag));
		TestFalse(TEXT("Checkpoint rollback restores normal SpawnPoint appearance"),
			ActiveSpawnPoint->IsRoomCleared() || BeforeRoomPoint->IsRoomCleared());
		TestTrue(TEXT("Checkpoint rollback restores SpawnPoint eligibility"),
			ActiveSpawnPoint->IsRuntimeActive());
	}
	TestFalse(TEXT("Completing the phase releases the active Room"),
		CombatSubsystem->GetActiveCombatRoomTag().IsValid());
	TestFalse(TEXT("Ordinary unregistration is not treated as a defeat"),
		CombatSubsystem->GetRoomState(SecondRoomTag) == ERoomCombatState::Cleared);
	CombatSubsystem->UnregisterEnemy(SecondEnemy);
	TestEqual(TEXT("EndPlay-style unregistration leaves the Room dormant"),
		CombatSubsystem->GetRoomState(SecondRoomTag), ERoomCombatState::Dormant);

	const FGameplayTag StealthRoomTag = FGameplayTag::RequestGameplayTag(
		FName(TEXT("Room.Level01.3")));
	AddStealthThenHackDefinition(Definition, StealthRoomTag);
	ARoomVolume* StealthRoom = World->SpawnActor<ARoomVolume>();
	AEnemyBase* StealthEnemy = SpawnTestEnemy(World, StealthRoomTag);
	if (!TestNotNull(TEXT("Stealth RoomVolume is spawned"), StealthRoom)
		|| !TestNotNull(TEXT("Stealth preplaced Enemy is spawned"), StealthEnemy))
	{
		CleanupWorld();
		return false;
	}

	TestTrue(TEXT("Stealth Room registers"), CombatSubsystem->RegisterRoom(
		StealthRoom,
		StealthRoomTag));
	CombatSubsystem->RegisterPreplacedEnemy(StealthEnemy);
	CombatSubsystem->NotifyEnemyDefeated(StealthEnemy);
	TestEqual(TEXT("Undetected elimination cancels the current phase reinforcements"),
		CombatSubsystem->GetRoomState(StealthRoomTag),
		ERoomCombatState::WaitingForTrigger);
	TestEqual(TEXT("Undetected elimination advances only to the next phase"),
		CombatSubsystem->GetCurrentCombatPhaseIndex(StealthRoomTag), 1);
	UOutlierSaveSubSystem* Saves = GameInstance->GetSubsystem<UOutlierSaveSubSystem>();
	const FOutlierRoomPhaseProgress* SavedPhase = Saves
		? Saves->GetCurrentRoomPhaseProgress().Find(StealthRoomTag) : nullptr;
	TestTrue(TEXT("Completed phase is tracked for the next checkpoint"), SavedPhase != nullptr);
	if (SavedPhase)
	{
		TestEqual(TEXT("The next phase is the restore target"), SavedPhase->NextPhaseIndex, 1);
	}
	CombatSubsystem->ResetRuntimeCombatState();
	TestTrue(TEXT("Room re-registers after reset"),
		CombatSubsystem->RegisterRoom(StealthRoom, StealthRoomTag));
	TestEqual(TEXT("Room resumes at the saved phase"),
		CombatSubsystem->GetCurrentCombatPhaseIndex(StealthRoomTag), 1);
	TestEqual(TEXT("Trigger phase waits after restore"),
		CombatSubsystem->GetRoomState(StealthRoomTag), ERoomCombatState::WaitingForTrigger);
	AEnemyBase* SkippedEnemy = SpawnTestEnemy(World, StealthRoomTag);
	if (TestNotNull(TEXT("Skipped preplaced enemy is spawned"), SkippedEnemy))
	{
		CombatSubsystem->RegisterPreplacedEnemy(SkippedEnemy);
		TestEqual(TEXT("Completed phase enemy is not counted again"),
			CombatSubsystem->GetAliveEnemyCount(StealthRoomTag), 0);
	}

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatWaveSpawnRuntimeTest,
	"Outlier.Room.WaveSpawnRuntime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatWaveSpawnRuntimeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Wave spawn runtime world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Wave spawn runtime world creates an authority game mode"),
		World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	auto CleanupWorld = [World]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* CombatSubsystem = World->GetSubsystem<URoomCombatSubsystem>();
	UEnemyPoolSubsystem* PoolSubsystem = World->GetSubsystem<UEnemyPoolSubsystem>();
	if (!TestNotNull(TEXT("Room combat subsystem is created"), CombatSubsystem)
		|| !TestNotNull(TEXT("Enemy pool subsystem is created"), PoolSubsystem))
	{
		CleanupWorld();
		return false;
	}

	UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
	FEnemyPoolEntry& PoolEntry = PoolDefinition->Entries.AddDefaulted_GetRef();
	PoolEntry.EnemyClass = AEnemyBase::StaticClass();
	PoolEntry.PrewarmCount = 3;
	PoolEntry.MaxCount = 3;
	TestTrue(TEXT("Wave spawn pool prewarms"), PoolSubsystem->PrewarmPool(PoolDefinition));

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(
		FName(TEXT("Room.Level01.1")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddSpawnWaveDefinition(Definition, RoomTag, 4);
	CombatSubsystem->SetCombatDefinitionForTesting(Definition);
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	AEnemyBase* PreplacedEnemy = SpawnTestEnemy(World, RoomTag);
	ARoomCombatSpawnPoint* FirstSpawnPoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(),
		FTransform(FVector(2000.0f, 0.0f, 0.0f)));
	ARoomCombatSpawnPoint* SecondSpawnPoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(),
		FTransform(FVector(-2000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Wave spawn Room is spawned"), Room)
		|| !TestNotNull(TEXT("Wave spawn preplaced Enemy is spawned"), PreplacedEnemy)
		|| !TestNotNull(TEXT("First wave SpawnPoint is spawned"), FirstSpawnPoint)
		|| !TestNotNull(TEXT("Second wave SpawnPoint is spawned"), SecondSpawnPoint))
	{
		CleanupWorld();
		return false;
	}

	TestTrue(TEXT("Wave spawn Room registers"), CombatSubsystem->RegisterRoom(
		Room,
		RoomTag));
	CombatSubsystem->RegisterPreplacedEnemy(PreplacedEnemy);
	TestTrue(TEXT("First wave SpawnPoint registers"), CombatSubsystem->RegisterSpawnPoint(
		FirstSpawnPoint,
		RoomTag,
		FGameplayTagContainer(),
		FGameplayTag()));
	TestTrue(TEXT("Second wave SpawnPoint registers"), CombatSubsystem->RegisterSpawnPoint(
		SecondSpawnPoint,
		RoomTag,
		FGameplayTagContainer(),
		FGameplayTag()));
	TestTrue(TEXT("Initial detection starts the spawn test Room"),
		CombatSubsystem->NotifyRoomCombatStarted(RoomTag));

	SecondSpawnPoint->SetForceSpawnLocationFailureForTesting(true);
	TestFalse(TEXT("A request cannot start another combat phase"),
		CombatSubsystem->StartWaveSpawning(RoomTag, 1, 1));
	TestFalse(TEXT("A request cannot use a negative Wave index"),
		CombatSubsystem->StartWaveSpawning(RoomTag, 0, -1));
	TestFalse(TEXT("A request cannot skip past the next Wave"),
		CombatSubsystem->StartWaveSpawning(RoomTag, 0, 2));
	TestTrue(TEXT("The fixed roster wave starts"),
		CombatSubsystem->StartWaveSpawning(RoomTag, 0, 1));
	TestFalse(TEXT("A pending Wave cannot be started twice"),
		CombatSubsystem->StartWaveSpawning(RoomTag, 0, 1));
	TestEqual(TEXT("Equal weights assign two requests to the first SpawnPoint"),
		CombatSubsystem->GetAssignedSpawnCount(RoomTag, FirstSpawnPoint), 2);
	TestEqual(TEXT("Equal weights assign two requests to the second SpawnPoint"),
		CombatSubsystem->GetAssignedSpawnCount(RoomTag, SecondSpawnPoint), 2);
	TestEqual(TEXT("Location failures remain pending"),
		CombatSubsystem->GetPendingSpawnCount(RoomTag), 2);
	TestEqual(TEXT("Only successful leases enter the alive count"),
		CombatSubsystem->GetAliveEnemyCount(RoomTag), 3);

	SecondSpawnPoint->SetForceSpawnLocationFailureForTesting(false);
	CombatSubsystem->RetryPendingSpawnsForTesting();
	TestEqual(TEXT("Pool exhaustion leaves one request pending"),
		CombatSubsystem->GetPendingSpawnCount(RoomTag), 1);
	TestEqual(TEXT("Pool expands only to its configured maximum"),
		PoolSubsystem->GetLeasedCount(AEnemyBase::StaticClass()), 3);

	AEnemyBase* ReturnedEnemy = nullptr;
	for (TActorIterator<AEnemyBase> EnemyIt(World); EnemyIt; ++EnemyIt)
	{
		if (EnemyIt->IsPoolManaged()
			&& EnemyIt->GetEnemyPoolState() != EEnemyPoolState::Idle)
		{
			ReturnedEnemy = *EnemyIt;
			break;
		}
	}
	if (TestNotNull(TEXT("A leased Enemy is available for return"), ReturnedEnemy))
	{
		TestTrue(TEXT("A leased Enemy returns to the pool"), PoolSubsystem->ReturnEnemy(
			ReturnedEnemy,
			ReturnedEnemy->GetPoolGameplayGeneration(),
			ReturnedEnemy->GetPoolLeaseSerial()));
	}
	CombatSubsystem->RetryPendingSpawnsForTesting();
	TestEqual(TEXT("A returned Enemy satisfies the final pending request"),
		CombatSubsystem->GetPendingSpawnCount(RoomTag), 0);
	TestEqual(TEXT("Wave baseline is captured after every request succeeds"),
		CombatSubsystem->GetWaveBaselineEnemyCount(RoomTag), 4);
	TestEqual(TEXT("Every successful pooled Enemy is counted once"),
		CombatSubsystem->GetAliveEnemyCount(RoomTag), 4);
	TestEqual(TEXT("The pool remains capped after reuse"),
		PoolSubsystem->GetTotalCount(AEnemyBase::StaticClass()), 3);

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatWaveProgressRuntimeTest,
	"Outlier.Room.WaveProgressRuntime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatWaveProgressRuntimeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Wave progress runtime world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Wave progress runtime world creates an authority game mode"),
		World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	auto CleanupWorld = [World]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* CombatSubsystem = World->GetSubsystem<URoomCombatSubsystem>();
	UEnemyPoolSubsystem* PoolSubsystem = World->GetSubsystem<UEnemyPoolSubsystem>();
	if (!TestNotNull(TEXT("Wave progress Room combat subsystem is created"), CombatSubsystem)
		|| !TestNotNull(TEXT("Wave progress Enemy pool subsystem is created"), PoolSubsystem))
	{
		CleanupWorld();
		return false;
	}

	UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
	FEnemyPoolEntry& PoolEntry = PoolDefinition->Entries.AddDefaulted_GetRef();
	PoolEntry.EnemyClass = AEnemyBase::StaticClass();
	PoolEntry.PrewarmCount = 3;
	PoolEntry.MaxCount = 3;
	TestTrue(TEXT("Wave progress pool prewarms"), PoolSubsystem->PrewarmPool(PoolDefinition));

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(
		FName(TEXT("Room.Level01.1")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddWaveProgressDefinition(Definition, RoomTag);
	CombatSubsystem->SetCombatDefinitionForTesting(Definition);
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	ARoomCombatSpawnPoint* SpawnPoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(),
		FTransform(FVector(5000.0f, 0.0f, 0.0f)));
	AEnemyBase* FirstPreplaced = SpawnTestEnemy(World, RoomTag);
	AEnemyBase* SecondPreplaced = SpawnTestEnemy(World, RoomTag);
	AEnemyBase* ThirdPreplaced = SpawnTestEnemy(World, RoomTag);
	if (!TestNotNull(TEXT("Wave progress Room is spawned"), Room)
		|| !TestNotNull(TEXT("Wave progress SpawnPoint is spawned"), SpawnPoint)
		|| !TestNotNull(TEXT("First Wave progress preplaced Enemy is spawned"), FirstPreplaced)
		|| !TestNotNull(TEXT("Second Wave progress preplaced Enemy is spawned"), SecondPreplaced)
		|| !TestNotNull(TEXT("Third Wave progress preplaced Enemy is spawned"), ThirdPreplaced))
	{
		CleanupWorld();
		return false;
	}

	FirstPreplaced->SetActorLocation(FVector(-5000.0f, 0.0f, 0.0f));
	SecondPreplaced->SetActorLocation(FVector(-5200.0f, 0.0f, 0.0f));
	ThirdPreplaced->SetActorLocation(FVector(-5400.0f, 0.0f, 0.0f));
	TestTrue(TEXT("Wave progress Room registers"), CombatSubsystem->RegisterRoom(
		Room,
		RoomTag));
	CombatSubsystem->RegisterPreplacedEnemy(FirstPreplaced);
	CombatSubsystem->RegisterPreplacedEnemy(SecondPreplaced);
	CombatSubsystem->RegisterPreplacedEnemy(ThirdPreplaced);
	TestTrue(TEXT("Wave progress SpawnPoint registers"), CombatSubsystem->RegisterSpawnPoint(
		SpawnPoint,
		RoomTag,
		FGameplayTagContainer(),
		FGameplayTag()));
	TestTrue(TEXT("Initial detection starts Wave progress combat"),
		CombatSubsystem->NotifyRoomCombatStarted(RoomTag));
	TestEqual(TEXT("Preplaced Wave captures its starting baseline"),
		CombatSubsystem->GetWaveBaselineEnemyCount(RoomTag), 3);

	SpawnPoint->SetForceSpawnLocationFailureForTesting(true);
	CombatSubsystem->NotifyEnemyDefeated(FirstPreplaced);
	TestEqual(TEXT("A ratio above the threshold keeps the current Wave"),
		CombatSubsystem->GetCurrentWaveIndex(RoomTag), 0);
	CombatSubsystem->NotifyEnemyDefeated(SecondPreplaced);
	TestEqual(TEXT("Falling below the threshold starts the next Wave"),
		CombatSubsystem->GetCurrentWaveIndex(RoomTag), 1);
	TestEqual(TEXT("A Wave with pending spawns has no finalized baseline"),
		CombatSubsystem->GetWaveBaselineEnemyCount(RoomTag), INDEX_NONE);
	TestEqual(TEXT("Failed reinforcement locations remain pending"),
		CombatSubsystem->GetPendingSpawnCount(RoomTag), 2);

	CombatSubsystem->NotifyEnemyDefeated(ThirdPreplaced);
	TestEqual(TEXT("Zero alive Enemies does not finish combat while spawns are pending"),
		CombatSubsystem->GetRoomState(RoomTag), ERoomCombatState::Combat);
	TestEqual(TEXT("Pending requests survive the momentary zero alive count"),
		CombatSubsystem->GetPendingSpawnCount(RoomTag), 2);

	SpawnPoint->SetForceSpawnLocationFailureForTesting(false);
	CombatSubsystem->RetryPendingSpawnsForTesting();
	TestEqual(TEXT("Completing reinforcement spawns clears Pending"),
		CombatSubsystem->GetPendingSpawnCount(RoomTag), 0);
	TestEqual(TEXT("Reinforcement Wave stores a fresh baseline"),
		CombatSubsystem->GetWaveBaselineEnemyCount(RoomTag), 2);

	TArray<AEnemyBase*> ReinforcementEnemies;
	for (TActorIterator<AEnemyBase> EnemyIt(World); EnemyIt; ++EnemyIt)
	{
		if (EnemyIt->IsPoolManaged()
			&& EnemyIt->GetEnemyPoolState() != EEnemyPoolState::Idle)
		{
			ReinforcementEnemies.Add(*EnemyIt);
		}
	}
	if (TestEqual(TEXT("The reinforcement Wave leased two Enemies"),
		ReinforcementEnemies.Num(), 2))
	{
		CombatSubsystem->NotifyEnemyDefeated(ReinforcementEnemies[0]);
	}
	TestEqual(TEXT("The exact ratio boundary starts the final Wave"),
		CombatSubsystem->GetCurrentWaveIndex(RoomTag), 2);
	TestEqual(TEXT("The final Wave baseline includes a previous Wave survivor"),
		CombatSubsystem->GetWaveBaselineEnemyCount(RoomTag), 2);

	TArray<AEnemyBase*> FinalTrackedEnemies;
	for (TActorIterator<AEnemyBase> EnemyIt(World); EnemyIt; ++EnemyIt)
	{
		if (EnemyIt->IsPoolManaged()
			&& EnemyIt->GetEnemyPoolState() != EEnemyPoolState::Idle
			&& !ReinforcementEnemies.IsEmpty()
			&& *EnemyIt != ReinforcementEnemies[0])
		{
			FinalTrackedEnemies.Add(*EnemyIt);
		}
	}
	TestEqual(TEXT("The final Wave tracks the survivor and newly spawned Enemy"),
		FinalTrackedEnemies.Num(), 2);
	for (AEnemyBase* Enemy : FinalTrackedEnemies)
	{
		CombatSubsystem->NotifyEnemyDefeated(Enemy);
	}
	TestEqual(TEXT("The last Wave completes only after every tracked Enemy dies"),
		CombatSubsystem->GetRoomState(RoomTag), ERoomCombatState::Cleared);
	TestEqual(TEXT("Completing the phase clears the Wave baseline"),
		CombatSubsystem->GetWaveBaselineEnemyCount(RoomTag), INDEX_NONE);

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatTriggeredSequenceTest,
	"Outlier.Room.TriggeredSequenceRuntime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatTriggeredSequenceTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Sequence test world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	UGameInstance* GameInstance = World->GetGameInstance();
	GameInstance->Init();
	TestTrue(TEXT("Sequence world has authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		if (URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>())
		{
			Combat->CombatEventObserverForTesting = nullptr;
		}
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	UEnemyPoolSubsystem* Pool = World->GetSubsystem<UEnemyPoolSubsystem>();
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	ARoomVolume* OtherRoom = World->SpawnActor<ARoomVolume>();
	AActor* Requester = World->SpawnActor<AActor>();
	ARoomCombatSpawnPoint* Point = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(5000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Combat subsystem"), Combat) || !TestNotNull(TEXT("Pool subsystem"), Pool)
		|| !TestNotNull(TEXT("Room"), Room) || !TestNotNull(TEXT("Other Room"), OtherRoom)
		|| !TestNotNull(TEXT("Requester"), Requester) || !TestNotNull(TEXT("Spawn point"), Point))
	{
		CleanupWorld();
		return false;
	}

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	const FGameplayTag OtherTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.2")));
	const FGameplayTag GroupTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.3")));
	// 배치 인스턴스의 RoomTag 설정을 재현해 실제 EndPlay 등록 해제 경로도 검증한다.
	FStructProperty* RoomTagProperty = FindFProperty<FStructProperty>(ARoomVolume::StaticClass(), TEXT("RoomTag"));
	if (!TestNotNull(TEXT("RoomTag property"), RoomTagProperty))
	{
		CleanupWorld();
		return false;
	}
	*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(Room) = RoomTag;
	*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(OtherRoom) = OtherTag;
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
	for (int32 Index = 0; Index < 2; ++Index)
	{
		FRoomCombatPhaseDefinition& Phase = RoomDefinition.CombatPhases.AddDefaulted_GetRef();
		Phase.StartPolicy = Index == 0 ? ERoomCombatPhaseStartPolicy::HackTrigger
			: ERoomCombatPhaseStartPolicy::Automatic;
		FRoomCombatWaveDefinition& Wave = Phase.Waves.AddDefaulted_GetRef();
		Wave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		Wave.Enemies.AddDefaulted_GetRef().EnemyClass = AEnemyBase::StaticClass();
	}
	FRoomCombatRoomDefinition OtherRoomDefinition = RoomDefinition;
	OtherRoomDefinition.RoomTag = OtherTag;
	Definition->RoomDefinitions.Add(MoveTemp(OtherRoomDefinition));
	Combat->SetCombatDefinitionForTesting(Definition);
	TestTrue(TEXT("Sequence Room registers"), Combat->RegisterRoom(Room, RoomTag));
	TestTrue(TEXT("Other Room registers"), Combat->RegisterRoom(OtherRoom, OtherTag));
	ARoomCombatBarrier* Barrier = SpawnTestBarrier(World, RoomTag);
	if (!TestNotNull(TEXT("Sequence barrier"), Barrier))
	{
		CleanupWorld();
		return false;
	}
	TestFalse(TEXT("Barrier starts open"), Barrier->IsBlocked());
	Point->SetRuntimeActive(false);
	Point->SetForceSpawnLocationFailureForTesting(true);
	TestTrue(TEXT("Inactive group point registers"), Combat->RegisterSpawnPoint(
		Point, RoomTag, FGameplayTagContainer(), GroupTag));

	UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
	FEnemyPoolEntry& Entry = PoolDefinition->Entries.AddDefaulted_GetRef();
	Entry.EnemyClass = AEnemyBase::StaticClass();
	Entry.PrewarmCount = 1;
	Entry.MaxCount = 1;
	TestTrue(TEXT("Sequence pool prewarms"), Pool->PrewarmPool(PoolDefinition));
	int32 Starts = 0;
	int32 Phases = 0;
	int32 Clears = 0;
	int32 Cancels = 0;
	Combat->CombatEventObserverForTesting = [&](FGameplayTag EventRoom, ERoomCombatEvent Event, int32 Phase)
	{
		TestEqual(TEXT("Events identify the affected Room"), EventRoom, RoomTag);
		switch (Event)
		{
		case ERoomCombatEvent::SequenceStarted:
			++Starts;
			TestTrue(TEXT("Start observers see blocked exits"), Combat->IsExitBlocked(RoomTag));
			break;
		case ERoomCombatEvent::PhaseCompleted:
			++Phases;
			if (Phase == 0)
			{
				TestTrue(TEXT("Intermediate phase keeps exits blocked"), Combat->IsExitBlocked(RoomTag));
				TestEqual(TEXT("Intermediate phase keeps the Room reserved"),
					Combat->GetActiveCombatRoomTag(), RoomTag);
			}
			break;
		case ERoomCombatEvent::RoomCleared:
			++Clears;
			TestFalse(TEXT("Clear observers see open exits"), Combat->IsExitBlocked(RoomTag));
			break;
		case ERoomCombatEvent::Cancelled:
			++Cancels;
			TestFalse(TEXT("Cancel observers see open exits"), Combat->IsExitBlocked(RoomTag));
			break;
		}
	};

	FRoomCombatTriggerContext Context;
	FRoomCombatTriggerContext OtherContext;
	TestFalse(TEXT("Invalid groups cannot create a context"),
		Combat->CreateTriggerContext(Requester, RoomTag, FGameplayTag(), Context));
	TestTrue(TEXT("Hack captures context"), Combat->CreateTriggerContext(Requester, RoomTag, GroupTag, Context));
	TestTrue(TEXT("Context creation does not reserve another Room"),
		Combat->CreateTriggerContext(Requester, OtherTag, GroupTag, OtherContext));
	TestFalse(TEXT("Context creation does not block exits"), Combat->IsExitBlocked(RoomTag));
	FRoomCombatTriggerContext StaleGeneration = Context;
	++StaleGeneration.GameplayGeneration;
	TestFalse(TEXT("Wrong Generation is rejected"), Combat->StartTriggeredSequence(Requester, StaleGeneration));
	TestFalse(TEXT("Another requester cannot use the context"), Combat->StartTriggeredSequence(OtherRoom, Context));
	AActor* ExpiringRequester = World->SpawnActor<AActor>();
	FRoomCombatTriggerContext ExpiredContext;
	if (TestNotNull(TEXT("Temporary requester"), ExpiringRequester))
	{
		Combat->CreateTriggerContext(ExpiringRequester, RoomTag, GroupTag, ExpiredContext);
		ExpiringRequester->Destroy();
		TestFalse(TEXT("Destroyed requester cannot complete a hack"),
			Combat->StartTriggeredSequence(ExpiringRequester, ExpiredContext));
	}
	Definition->RoomDefinitions[0].CombatPhases[1].Waves[0].Enemies[0].Count = 0;
	TestFalse(TEXT("Invalid later roster rejects the entire start"), Combat->StartTriggeredSequence(Requester, Context));
	TestFalse(TEXT("Invalid start does not activate the group"), Point->IsRuntimeActive());
	TestEqual(TEXT("Invalid start leaves the Room waiting"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
	TestEqual(TEXT("Invalid start emits no start event"), Starts, 0);
	Definition->RoomDefinitions[0].CombatPhases[1].Waves[0].Enemies[0].Count = 1;
	TestTrue(TEXT("Delayed sequence starts"), Combat->StartTriggeredSequenceWithSpawnDelay(Requester, Context, 3.0f));
	TestTrue(TEXT("Started sequence blocks its barrier"), Barrier->IsBlocked());
	TestTrue(TEXT("Group point activates"), Point->IsRuntimeActive());
	TestEqual(TEXT("Location failure remains pending"), Combat->GetPendingSpawnCount(RoomTag), 1);
	TestFalse(TEXT("Duplicate success is rejected"), Combat->StartTriggeredSequence(Requester, Context));
	TestFalse(TEXT("Concurrent Room is rejected"), Combat->StartTriggeredSequence(Requester, OtherContext));

	ARoomCombatSpawnPoint* LatePoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(7000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Late point"), LatePoint)) { CleanupWorld(); return false; }
	LatePoint->SetRuntimeActive(false);
	LatePoint->SetForceSpawnLocationFailureForTesting(true);
	Combat->RegisterSpawnPoint(LatePoint, RoomTag, FGameplayTagContainer(), GroupTag);
	TestTrue(TEXT("Late registration inherits active group"), LatePoint->IsRuntimeActive());
	Point->SetForceSpawnLocationFailureForTesting(false);
	LatePoint->SetForceSpawnLocationFailureForTesting(false);
	Combat->RetryPendingSpawnsForTesting();
	TestEqual(TEXT("Spawn retries cannot bypass the initial delay"), Combat->GetAliveEnemyCount(RoomTag), 0);
	++GFrameCounter;
	World->GetTimerManager().Tick(0.0f);
	++GFrameCounter;
	World->GetTimerManager().Tick(2.99f);
	TestEqual(TEXT("Barrier remains blocked during the delay"), Barrier->IsBlocked(), true);
	TestEqual(TEXT("No enemies spawn before three seconds"), Combat->GetAliveEnemyCount(RoomTag), 0);
	++GFrameCounter;
	World->GetTimerManager().Tick(0.02f);
	TestEqual(TEXT("First phase spawns"), Combat->GetAliveEnemyCount(RoomTag), 1);
	AEnemyBase* Enemy = nullptr;
	for (TActorIterator<AEnemyBase> It(World); It; ++It)
	{
		if (It->IsPoolManaged() && It->GetEnemyPoolState() != EEnemyPoolState::Idle) { Enemy = *It; break; }
	}
	if (!TestNotNull(TEXT("First leased Enemy"), Enemy)) { CleanupWorld(); return false; }
	Combat->NotifyEnemyDefeated(Enemy);
	TestEqual(TEXT("The second phase starts automatically"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
	TestTrue(TEXT("Automatic successor waits for its default phase delay"), Combat->IsPhaseDelayPending(RoomTag));
	TestEqual(TEXT("Delay identifies the next phase"), Combat->GetPendingCombatPhaseIndex(RoomTag), 1);
	TestEqual(TEXT("Phase delay does not queue the next roster early"), Combat->GetPendingSpawnCount(RoomTag), 0);
	TestEqual(TEXT("Phase delay retains Combat"), Combat->GetRoomState(RoomTag), ERoomCombatState::Combat);
	TestTrue(TEXT("Phase delay retains the barrier"), Barrier->IsBlocked());
	TestEqual(TEXT("Phase completion is emitted before delayed start"), Phases, 1);
	Combat->NotifyEnemyDefeated(Enemy);
	TestEqual(TEXT("Duplicate defeat does not complete another phase"), Phases, 1);
	Combat->RetryPendingSpawnsForTesting();
	++GFrameCounter;
	World->GetTimerManager().Tick(0.0f);
	++GFrameCounter;
	World->GetTimerManager().Tick(2.99f);
	TestTrue(TEXT("Default phase delay has not elapsed at 2.99 seconds"), Combat->IsPhaseDelayPending(RoomTag));
	TestTrue(TEXT("Remaining phase delay is positive before expiry"), Combat->GetPhaseDelayRemainingSeconds(RoomTag) > 0.0f);
	TestEqual(TEXT("No automatic roster is queued before expiry"), Combat->GetPendingSpawnCount(RoomTag), 0);
	++GFrameCounter;
	World->GetTimerManager().Tick(0.02f);
	TestFalse(TEXT("Default phase delay finishes after three seconds"), Combat->IsPhaseDelayPending(RoomTag));
	TestEqual(TEXT("Finished phase delay has no remaining time"), Combat->GetPhaseDelayRemainingSeconds(RoomTag), 0.0f);
	UOutlierSaveSubSystem* Saves = World->GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>();
	if (!TestNotNull(TEXT("Sequence save subsystem is initialized"), Saves))
	{
		CleanupWorld();
		return false;
	}
	const FOutlierRoomPhaseProgress* SavedAutomaticPhase = Saves
		? Saves->GetCurrentRoomPhaseProgress().Find(RoomTag) : nullptr;
	TestTrue(TEXT("Automatic phase boundary records the next phase"), SavedAutomaticPhase != nullptr);
	if (SavedAutomaticPhase)
	{
		TestEqual(TEXT("Automatic phase restores from Wave 1"), SavedAutomaticPhase->NextPhaseIndex, 1);
		TestTrue(TEXT("Automatic phase retains exit blocking"), SavedAutomaticPhase->bExitBlockActive);
	}
	TestEqual(TEXT("Pool exhaustion in next phase remains pending"), Combat->GetPendingSpawnCount(RoomTag), 1);
	TestTrue(TEXT("The next phase keeps its group active"), Point->IsRuntimeActive());
	TestEqual(TEXT("No intermediate clear event"), Clears, 0);
	Pool->ReturnEnemy(Enemy, Enemy->GetPoolGameplayGeneration(), Enemy->GetPoolLeaseSerial());
	Combat->RetryPendingSpawnsForTesting();
	TestEqual(TEXT("Returned pool Enemy satisfies automatic phase"), Combat->GetAliveEnemyCount(RoomTag), 1);
	Combat->NotifyEnemyDefeated(Enemy);
	Combat->NotifyEnemyDefeated(Enemy);
	TestEqual(TEXT("All phases clear the Room"), Combat->GetRoomState(RoomTag), ERoomCombatState::Cleared);
	TestTrue(TEXT("Final clear records the completed encounter"), Saves && Saves->HasWorldProgress(
		EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName()));
	TestFalse(TEXT("Final clear removes unfinished phase progress"), Saves
		&& Saves->GetCurrentRoomPhaseProgress().Contains(RoomTag));
	TestEqual(TEXT("Each started phase emits one start event"), Starts, 2);
	TestEqual(TEXT("Both phases complete once"), Phases, 2);
	TestEqual(TEXT("Exactly one overall clear event"), Clears, 1);
	TestFalse(TEXT("All group points deactivate"), Point->IsRuntimeActive() || LatePoint->IsRuntimeActive());
	TestFalse(TEXT("Final completion releases the active Room"),
		Combat->GetActiveCombatRoomTag().IsValid());
	Combat->UnregisterSpawnPoint(LatePoint);
	LatePoint->SetRuntimeActive(true);
	Combat->RegisterSpawnPoint(LatePoint, RoomTag, FGameplayTagContainer(), GroupTag);
	TestFalse(TEXT("Registration after Clear retains the disabled group state"), LatePoint->IsRuntimeActive());
	TestFalse(TEXT("Completed context cannot restart"), Combat->StartTriggeredSequence(Requester, Context));
	Pool->ReturnEnemy(Enemy, Enemy->GetPoolGameplayGeneration(), Enemy->GetPoolLeaseSerial());

	// The following cancellation scenarios represent a fresh encounter. Keep the
	// completed-progress assertions above, then clear it before re-registration.
	// 이후 재진입 검증은 0초 설정으로 기존 즉시 전환 경로도 함께 확인한다.
	Definition->RoomDefinitions[0].CombatPhases[1].DelayBeforeStartSeconds = 0.0f;
	Saves->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
	Saves->RestoreCurrentRoomPhaseProgress(TMap<FGameplayTag, FOutlierRoomPhaseProgress>());
	Combat->UnregisterRoom(Room);
	Combat->RegisterRoom(Room, RoomTag);
	TestFalse(TEXT("Old context cannot target re-registered Room"), Combat->StartTriggeredSequence(Requester, Context));
	Combat->CreateTriggerContext(Requester, RoomTag, GroupTag, Context);
	Point->SetForceSpawnLocationFailureForTesting(true);
	LatePoint->SetForceSpawnLocationFailureForTesting(true);
	TestTrue(TEXT("New Room lifetime can start"), Combat->StartTriggeredSequence(Requester, Context));
	Combat->UnregisterRoom(Room);
	TestEqual(TEXT("Unregister cancels once"), Cancels, 1);
	TestEqual(TEXT("Unregister does not clear again"), Clears, 1);
	TestEqual(TEXT("Unregister removes pending work"), Combat->GetPendingSpawnCount(RoomTag), 0);
	TestFalse(TEXT("Unregister deactivates group"), Point->IsRuntimeActive());

	Combat->RegisterRoom(Room, RoomTag);
	Combat->CreateTriggerContext(Requester, RoomTag, GroupTag, Context);
	Combat->StartTriggeredSequenceWithSpawnDelay(Requester, Context, 3.0f);
	TestTrue(TEXT("New sequence blocks before Reset"), Barrier->IsBlocked());
	Combat->ResetRuntimeCombatState();
	Combat->ResetRuntimeCombatState();
	TestFalse(TEXT("Reset opens an active barrier"), Barrier->IsBlocked());
	TestEqual(TEXT("Reset cancellation is idempotent"), Cancels, 2);
	TestEqual(TEXT("Reset does not count as a clear"), Clears, 1);
	TestFalse(TEXT("Reset deactivates group"), Point->IsRuntimeActive());
	TestEqual(TEXT("Reset removes pending work"), Combat->GetPendingSpawnCount(RoomTag), 0);
	++GFrameCounter;
	World->GetTimerManager().Tick(0.0f);
	++GFrameCounter;
	World->GetTimerManager().Tick(3.1f);
	TestEqual(TEXT("Cancelled delay cannot spawn after Reset"), Combat->GetAliveEnemyCount(RoomTag), 0);
	Combat->RegisterRoom(Room, RoomTag);
	TestFalse(TEXT("Reset invalidates previous contexts"), Combat->StartTriggeredSequence(Requester, Context));

	// 실제 BP 델리게이트 수신 중 Reset되는 경우와 같은 재진입을 재현한다.
	int32 ReentrantCancels = 0;
	Combat->CombatEventObserverForTesting = [&](FGameplayTag, ERoomCombatEvent Event, int32)
	{
		if (Event == ERoomCombatEvent::SequenceStarted) { Combat->ResetRuntimeCombatState(); }
		if (Event == ERoomCombatEvent::Cancelled)
		{
			++ReentrantCancels;
			Combat->ResetRuntimeCombatState();
		}
	};
	Combat->CreateTriggerContext(Requester, RoomTag, GroupTag, Context);
	TestTrue(TEXT("Accepted start may be synchronously cancelled by its listener"),
		Combat->StartTriggeredSequence(Requester, Context));
	TestEqual(TEXT("Reentrant reset cancels only once"), ReentrantCancels, 1);
	TestFalse(TEXT("Reentrant reset leaves no active Room"), Combat->GetActiveCombatRoomTag().IsValid());
	TestEqual(TEXT("Reentrant reset does not resume spawning"), Combat->GetPendingSpawnCount(RoomTag), 0);
	TestEqual(TEXT("No pooled Enemy is leased after cancelled start"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 0);

	Combat->RegisterRoom(Room, RoomTag);
	Point->SetForceSpawnLocationFailureForTesting(false);
	Combat->RegisterSpawnPoint(Point, RoomTag, FGameplayTagContainer(), GroupTag);
	Combat->CombatEventObserverForTesting = [&](FGameplayTag, ERoomCombatEvent Event, int32 Phase)
	{
		if (Event == ERoomCombatEvent::PhaseCompleted && Phase == 0)
		{
			Combat->ResetRuntimeCombatState();
		}
	};
	Combat->CreateTriggerContext(Requester, RoomTag, GroupTag, Context);
	Combat->StartTriggeredSequence(Requester, Context);
	TestEqual(TEXT("Reentrant phase test has one living Enemy"), Combat->GetAliveEnemyCount(RoomTag), 1);
	Combat->NotifyEnemyDefeated(Enemy);
	TestFalse(TEXT("Phase listener reset leaves exits open"), Combat->IsExitBlocked(RoomTag));
	TestFalse(TEXT("Phase listener reset disables group"), Point->IsRuntimeActive());
	TestEqual(TEXT("Phase listener reset cancels the queued automatic phase"), Combat->GetPendingSpawnCount(RoomTag), 0);
	Pool->ReturnEnemy(Enemy, Enemy->GetPoolGameplayGeneration(), Enemy->GetPoolLeaseSerial());
	// 새 Room 수명을 다시 만든 뒤에도 이전 Phase 타이머가 이어지지 않아야 한다.
	Combat->CombatEventObserverForTesting = nullptr;
	for (bool bUnregisterOnly : {false, true})
	{
		Combat->ResetRuntimeCombatState();
		// 월드 진행과 Phase 진행은 별도 저장소다. 둘 다 비워야 첫 차수부터 새로 시작한다.
		Saves->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
		Saves->RestoreCurrentRoomPhaseProgress(TMap<FGameplayTag, FOutlierRoomPhaseProgress>());
		Definition->RoomDefinitions[0].CombatPhases[1].DelayBeforeStartSeconds = 1.25f;
		Combat->RegisterRoom(Room, RoomTag);
		Point->SetRuntimeActive(true);
		Combat->RegisterSpawnPoint(Point, RoomTag, FGameplayTagContainer(), GroupTag);
		Combat->CreateTriggerContext(Requester, RoomTag, GroupTag, Context);
		if (!TestTrue(TEXT("Lifetime cancellation starts the initial phase"), Combat->StartTriggeredSequence(Requester, Context))
			|| !TestEqual(TEXT("Lifetime cancellation has one living Enemy"), Combat->GetAliveEnemyCount(RoomTag), 1))
		{
			CleanupWorld();
			return false;
		}
		Combat->NotifyEnemyDefeated(Enemy);
		Pool->ReturnEnemy(Enemy, Enemy->GetPoolGameplayGeneration(), Enemy->GetPoolLeaseSerial());
		TestTrue(TEXT("Lifetime cancellation has a pending Phase delay"), Combat->IsPhaseDelayPending(RoomTag));
		if (bUnregisterOnly)
		{
			Combat->UnregisterRoom(Room);
		}
		else
		{
			Combat->ResetRuntimeCombatState();
		}
		Saves->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
		Saves->RestoreCurrentRoomPhaseProgress(TMap<FGameplayTag, FOutlierRoomPhaseProgress>());
		Combat->RegisterRoom(Room, RoomTag);
		++GFrameCounter;
		World->GetTimerManager().Tick(0.0f);
		++GFrameCounter;
		World->GetTimerManager().Tick(1.3f);
		TestFalse(TEXT("Cancelled timer cannot delay a new Room lifetime"), Combat->IsPhaseDelayPending(RoomTag));
		TestEqual(TEXT("Cancelled timer cannot advance a new Room lifetime"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
		TestEqual(TEXT("Cancelled timer cannot lease an Enemy"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 0);
	}
	if (Saves)
	{
		// 완료 Encounter보다 차수 스냅샷이 우선되지 않으므로 독립된 재시작 상태를 만든다.
		Saves->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
		Saves->RestoreCurrentRoomPhaseProgress(TMap<FGameplayTag, FOutlierRoomPhaseProgress>());
		FOutlierRoomPhaseProgress RestoredPhase;
		RestoredPhase.NextPhaseIndex = 1;
		RestoredPhase.bExitBlockActive = true;
		RestoredPhase.bTriggeredSequenceActive = true;
		RestoredPhase.ActivationGroupTag = GroupTag;
		Saves->SetCurrentRoomPhaseProgress(RoomTag, RestoredPhase);
		Combat->UnregisterRoom(Room);
		Combat->RegisterRoom(Room, RoomTag);
		TestEqual(TEXT("Restored automatic phase waits for pair readiness"),
			Combat->GetRoomState(RoomTag), ERoomCombatState::Dormant);
		TestEqual(TEXT("Restored automatic phase skips completed phase"),
			Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
		TestTrue(TEXT("Restored automatic phase retains exit block"), Combat->IsExitBlocked(RoomTag));

		// 외부 차수 복원도 남은 타이머를 저장하지 않고 전체 설정 시간부터 다시 기다린다.
		Combat->UnregisterRoom(Room);
		Definition->RoomDefinitions[0].CombatPhases[1].StartPolicy = ERoomCombatPhaseStartPolicy::ExternalTrigger;
		Combat->RegisterRoom(Room, RoomTag);
		TestEqual(TEXT("Restored external phase waits for a trigger"),
			Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
		TestTrue(TEXT("Restored external phase reapplies the full delay"), Combat->IsPhaseDelayPending(RoomTag));
		TestTrue(TEXT("Restored external phase captures a fresh context"),
			Combat->CreateTriggerContext(Requester, RoomTag, GroupTag, Context));
		TestFalse(TEXT("Restored external phase rejects a trigger before its delay"),
			Combat->StartTriggeredSequence(Requester, Context));
		++GFrameCounter;
		World->GetTimerManager().Tick(0.0f);
		++GFrameCounter;
		World->GetTimerManager().Tick(1.3f);
		TestFalse(TEXT("Restored external delay eventually ends"), Combat->IsPhaseDelayPending(RoomTag));
		TestEqual(TEXT("Restored external delay does not start without a new request"),
			Combat->GetAliveEnemyCount(RoomTag), 0);
	}
	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatExternalTriggerTest,
	"Outlier.Room.ExternalTrigger",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatExternalTriggerTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("External trigger world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("External trigger world has authority"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	UEnemyPoolSubsystem* Pool = World->GetSubsystem<UEnemyPoolSubsystem>();
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	ARoomVolume* OtherRoom = World->SpawnActor<ARoomVolume>();
	AActor* Requester = World->SpawnActor<AActor>();
	ARoomCombatSpawnPoint* Point = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(5000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Combat"), Combat) || !TestNotNull(TEXT("Pool"), Pool)
		|| !TestNotNull(TEXT("Room"), Room) || !TestNotNull(TEXT("Other Room"), OtherRoom)
		|| !TestNotNull(TEXT("Requester"), Requester)
		|| !TestNotNull(TEXT("Point"), Point))
	{
		CleanupWorld();
		return false;
	}
	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	const FGameplayTag OtherRoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.2")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
	for (int32 Index = 0; Index < 2; ++Index)
	{
		FRoomCombatPhaseDefinition& Phase = RoomDefinition.CombatPhases.AddDefaulted_GetRef();
		Phase.StartPolicy = ERoomCombatPhaseStartPolicy::ExternalTrigger;
		Phase.DelayBeforeStartSeconds = 1.5f;
		FRoomCombatWaveDefinition& Wave = Phase.Waves.AddDefaulted_GetRef();
		Wave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		Wave.Enemies.AddDefaulted_GetRef().EnemyClass = AEnemyBase::StaticClass();
	}
	FRoomCombatPhaseDefinition& OtherPhase = AddRoomDefinition(Definition, OtherRoomTag)
		.CombatPhases.AddDefaulted_GetRef();
	OtherPhase.StartPolicy = ERoomCombatPhaseStartPolicy::ExternalTrigger;
	FRoomCombatWaveDefinition& OtherWave = OtherPhase.Waves.AddDefaulted_GetRef();
	OtherWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
	OtherWave.Enemies.AddDefaulted_GetRef().EnemyClass = AEnemyBase::StaticClass();
	Combat->SetCombatDefinitionForTesting(Definition);
	TestTrue(TEXT("Room registers"), Combat->RegisterRoom(Room, RoomTag));
	TestTrue(TEXT("Other room registers"), Combat->RegisterRoom(OtherRoom, OtherRoomTag));
	TestEqual(TEXT("External first phase waits"), Combat->GetRoomState(RoomTag),
		ERoomCombatState::WaitingForTrigger);
	TestTrue(TEXT("Default point registers"), Combat->RegisterSpawnPoint(
		Point, RoomTag, FGameplayTagContainer(), FGameplayTag()));
	UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
	FEnemyPoolEntry& Entry = PoolDefinition->Entries.AddDefaulted_GetRef();
	Entry.EnemyClass = AEnemyBase::StaticClass();
	Entry.PrewarmCount = 1;
	Entry.MaxCount = 1;
	TestTrue(TEXT("Pool prewarms"), Pool->PrewarmPool(PoolDefinition));
	FRoomCombatTriggerContext FirstContext;
	TestTrue(TEXT("External context needs no activation group"),
		Combat->CreateTriggerContext(Requester, RoomTag, FGameplayTag(), FirstContext));
	TestTrue(TEXT("External event starts phase 1"), Combat->StartTriggeredSequence(Requester, FirstContext));
	ARoomCombatBarrier* Barrier = SpawnTestBarrier(World, RoomTag);
	if (!TestNotNull(TEXT("Late-loaded combat barrier"), Barrier))
	{
		CleanupWorld();
		return false;
	}
	TestTrue(TEXT("Late-loaded barrier reads the active Room state"), Barrier->IsBlocked());
	UBoxComponent* BarrierCollision = Barrier->FindComponentByClass<UBoxComponent>();
	if (!TestNotNull(TEXT("Barrier blocking collision"), BarrierCollision))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("Active barrier blocks movement"), BarrierCollision->GetCollisionEnabled(),
		ECollisionEnabled::QueryAndPhysics);
	TestEqual(TEXT("First phase leases one Enemy"), Combat->GetAliveEnemyCount(RoomTag), 1);
	AEnemyBase* LeasedEnemy = nullptr;
	for (TActorIterator<AEnemyBase> It(World); It; ++It)
	{
		if (It->IsPoolManaged() && It->GetEnemyPoolState() != EEnemyPoolState::Idle)
		{
			LeasedEnemy = *It;
			break;
		}
	}
	if (!TestNotNull(TEXT("First phase Enemy"), LeasedEnemy))
	{
		CleanupWorld();
		return false;
	}
	Combat->NotifyEnemyDefeated(LeasedEnemy);
	TestEqual(TEXT("Next external phase waits instead of starting automatically"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
	TestEqual(TEXT("Second phase is selected"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
	TestTrue(TEXT("Exit remains blocked during external wait"), Combat->IsExitBlocked(RoomTag));
	TestTrue(TEXT("Barrier remains blocked during external wait"), Barrier->IsBlocked());
	FRoomCombatReconnectContext WaitingContext;
	TestTrue(TEXT("External phase wait remains a valid reconnect destination"),
		Combat->GetReconnectContext(WaitingContext));
	TestTrue(TEXT("Waiting reconnect still targets the blocked Room"),
		WaitingContext.RoomTag == RoomTag);
	TestEqual(TEXT("External wait keeps the Room reserved"),
		Combat->GetActiveCombatRoomTag(), RoomTag);
	FRoomCombatTriggerContext OtherContext;
	TestFalse(TEXT("Another Room cannot start while this Room holds the barrier"),
		Combat->CreateTriggerContext(Requester, OtherRoomTag, FGameplayTag(), OtherContext));
	TestFalse(TEXT("Old context cannot start the next phase"),
		Combat->StartTriggeredSequence(Requester, FirstContext));
	FRoomCombatTriggerContext SecondContext;
	TestTrue(TEXT("Next event captures the waiting phase"),
		Combat->CreateTriggerContext(Requester, RoomTag, FGameplayTag(), SecondContext));
	TestTrue(TEXT("External phase also observes its configured delay"), Combat->IsPhaseDelayPending(RoomTag));
	TestFalse(TEXT("An early external request is rejected, not queued"),
		Combat->StartTriggeredSequence(Requester, SecondContext));
	Pool->ReturnEnemy(LeasedEnemy, LeasedEnemy->GetPoolGameplayGeneration(),
		LeasedEnemy->GetPoolLeaseSerial());
	++GFrameCounter;
	World->GetTimerManager().Tick(0.0f);
	++GFrameCounter;
	World->GetTimerManager().Tick(1.49f);
	TestFalse(TEXT("An external request cannot bypass the last delay fraction"),
		Combat->StartTriggeredSequence(Requester, SecondContext));
	++GFrameCounter;
	World->GetTimerManager().Tick(0.02f);
	TestFalse(TEXT("Custom external delay expires"), Combat->IsPhaseDelayPending(RoomTag));
	TestEqual(TEXT("Delay expiry alone does not replay a rejected trigger"), Combat->GetAliveEnemyCount(RoomTag), 0);
	TestEqual(TEXT("External phase still waits after delay expiry"), Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
	TestTrue(TEXT("Second event starts phase 2"), Combat->StartTriggeredSequence(Requester, SecondContext));
	TestEqual(TEXT("Second phase leases one Enemy"), Combat->GetAliveEnemyCount(RoomTag), 1);
	Combat->NotifyEnemyDefeated(LeasedEnemy);
	TestEqual(TEXT("Last external phase clears the Room"), Combat->GetRoomState(RoomTag),
		ERoomCombatState::Cleared);
	TestFalse(TEXT("Clear opens the barrier"), Barrier->IsBlocked());
	TestFalse(TEXT("Clear invalidates the waiting reconnect context"),
		Combat->IsReconnectContextCurrent(WaitingContext));
	TestEqual(TEXT("Clear disables barrier collision"), BarrierCollision->GetCollisionEnabled(),
		ECollisionEnabled::NoCollision);
	// 전투 사망 통보는 풀 반환을 대신하지 않는다. 다음 시나리오 전에 남은 대여를 정리한다.
	TestTrue(TEXT("Completed external phase returns its Enemy to the pool"),
		Pool->ReturnEnemy(LeasedEnemy, LeasedEnemy->GetPoolGameplayGeneration(),
			LeasedEnemy->GetPoolLeaseSerial()));
	Combat->ResetRuntimeCombatState();
	TestFalse(TEXT("Reset leaves the barrier open"), Barrier->IsBlocked());
	TestFalse(TEXT("Reset cannot revive the previous phase wait"),
		Combat->IsReconnectContextCurrent(WaitingContext));

	// 0초 외부 차수는 완료 이벤트 안에서도 즉시 시작할 수 있다. 시작을 막는 임시 대기 상태를 노출하지 않는다.
	Definition->RoomDefinitions[0].CombatPhases[1].DelayBeforeStartSeconds = 0.0f;
	Combat->RegisterRoom(Room, RoomTag);
	Point->SetRuntimeActive(true);
	Combat->RegisterSpawnPoint(Point, RoomTag, FGameplayTagContainer(), FGameplayTag());
	bool bStartedFromCompletionEvent = false;
	Combat->CombatEventObserverForTesting = [&](FGameplayTag, ERoomCombatEvent Event, int32 PhaseIndex)
	{
		if (Event == ERoomCombatEvent::PhaseCompleted && PhaseIndex == 0)
		{
			FRoomCombatTriggerContext ImmediateContext;
			TestFalse(TEXT("Zero delay is ready inside the completion event"), Combat->IsPhaseDelayPending(RoomTag));
			TestTrue(TEXT("Completion event can capture the next external phase"),
				Combat->CreateTriggerContext(Requester, RoomTag, FGameplayTag(), ImmediateContext));
			bStartedFromCompletionEvent = Combat->StartTriggeredSequence(Requester, ImmediateContext);
		}
	};
	Combat->CreateTriggerContext(Requester, RoomTag, FGameplayTag(), FirstContext);
	TestTrue(TEXT("Zero delay regression starts its first phase"), Combat->StartTriggeredSequence(Requester, FirstContext));
	if (!TestEqual(TEXT("Zero delay regression has one living Enemy"), Combat->GetAliveEnemyCount(RoomTag), 1))
	{
		Combat->CombatEventObserverForTesting = nullptr;
		CleanupWorld();
		return false;
	}
	Combat->NotifyEnemyDefeated(LeasedEnemy);
	TestTrue(TEXT("Zero delay external phase starts reentrantly from completion"), bStartedFromCompletionEvent);
	TestEqual(TEXT("Reentrant external start retains Combat"), Combat->GetRoomState(RoomTag), ERoomCombatState::Combat);
	Combat->CombatEventObserverForTesting = nullptr;
	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatPhaseCompletionReleaseTest,
	"Outlier.Room.PhaseCompletionRelease",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatPhaseCompletionReleaseTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Phase release world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	World->InitializeActorsForPlay(FURL());
	ON_SCOPE_EXIT
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	UEnemyPoolSubsystem* Pool = World->GetSubsystem<UEnemyPoolSubsystem>();
	UOutlierSaveSubSystem* Saves = GameInstance->GetSubsystem<UOutlierSaveSubSystem>();
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	AActor* Requester = World->SpawnActor<AActor>();
	ARoomCombatSpawnPoint* Point = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(5000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Combat"), Combat) || !TestNotNull(TEXT("Pool"), Pool)
		|| !TestNotNull(TEXT("Saves"), Saves) || !TestNotNull(TEXT("Room"), Room)
		|| !TestNotNull(TEXT("Requester"), Requester) || !TestNotNull(TEXT("Point"), Point))
	{
		return false;
	}
	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	ARoomCombatBarrier* Barrier = SpawnTestBarrier(World, RoomTag);
	if (!TestNotNull(TEXT("Room barrier"), Barrier))
	{
		return false;
	}
	UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
	FEnemyPoolEntry& PoolEntry = PoolDefinition->Entries.AddDefaulted_GetRef();
	PoolEntry.EnemyClass = AEnemyBase::StaticClass();
	PoolEntry.PrewarmCount = 1;
	PoolEntry.MaxCount = 1;
	TestTrue(TEXT("Phase restart pool prewarms"), Pool->PrewarmPool(PoolDefinition));

	// 같은 배치 전투를 기본 유지/명시적 해제/암살/미완료 소환 경로로 각각 진행한다.
	// 이전 시나리오의 저장 진행을 비워 각 경계가 독립적인 새 전투인지 보장한다.
	for (int32 Scenario = 0; Scenario < 5; ++Scenario)
	{
		const bool bRelease = Scenario != 0;
		const bool bStealth = Scenario == 2;
		const bool bPendingSpawn = Scenario == 3;
		const bool bPendingTurret = Scenario == 4;
		Combat->ResetRuntimeCombatState();
		Saves->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
		Saves->RestoreCurrentRoomPhaseProgress(TMap<FGameplayTag, FOutlierRoomPhaseProgress>());
		URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
		FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
		FRoomCombatPhaseDefinition Initial;
		Initial.bReleaseCombatOnCompletion = bRelease;
		Initial.Waves.AddDefaulted();
		if (bPendingSpawn || bPendingTurret)
		{
			FRoomCombatWaveDefinition& Reinforcements = Initial.Waves.AddDefaulted_GetRef();
			Reinforcements.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
			if (bPendingSpawn)
			{
				Reinforcements.Enemies.AddDefaulted_GetRef().EnemyClass = AEnemyBase::StaticClass();
			}
			else
			{
				Reinforcements.ExpectedWaveTurretCount = 1;
			}
		}
		RoomDefinition.CombatPhases.Add(Initial);
		FRoomCombatPhaseDefinition External;
		External.StartPolicy = ERoomCombatPhaseStartPolicy::ExternalTrigger;
		External.DelayBeforeStartSeconds = 0.0f;
		FRoomCombatWaveDefinition& ExternalWave = External.Waves.AddDefaulted_GetRef();
		ExternalWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		ExternalWave.Enemies.AddDefaulted_GetRef().EnemyClass = AEnemyBase::StaticClass();
		RoomDefinition.CombatPhases.Add(External);
		Combat->SetCombatDefinitionForTesting(Definition);
		TestTrue(TEXT("Initial room registers"), Combat->RegisterRoom(Room, RoomTag));
		Point->SetRuntimeActive(true);
		Point->SetForceSpawnLocationFailureForTesting(bPendingSpawn);
		Combat->RegisterSpawnPoint(Point, RoomTag, FGameplayTagContainer(), FGameplayTag());
		AEnemyBase* FirstEnemy = SpawnTestEnemy(World, RoomTag);
		AEnemyBase* LastEnemy = SpawnTestEnemy(World, RoomTag);
		if (!TestNotNull(TEXT("First placed Enemy"), FirstEnemy)
			|| !TestNotNull(TEXT("Last placed Enemy"), LastEnemy))
		{
			return false;
		}
		Combat->RegisterPreplacedEnemy(FirstEnemy);
		Combat->RegisterPreplacedEnemy(LastEnemy);
		int32 CompletedPhases = 0;
		int32 ClearedRooms = 0;
		Combat->CombatEventObserverForTesting = [&](FGameplayTag, ERoomCombatEvent Event, int32)
		{
			CompletedPhases += Event == ERoomCombatEvent::PhaseCompleted ? 1 : 0;
			ClearedRooms += Event == ERoomCombatEvent::RoomCleared ? 1 : 0;
		};
		if (!bStealth)
		{
			// 실제 감지 경로와 같이 합류 준비를 확정해야 전투 점유와 출구 봉쇄가 함께 시작된다.
			FRoomCombatPreparationContext Preparation;
			TestTrue(TEXT("Placed combat reserves its preparation"),
				Combat->BeginInitialDetectionPreparation(RoomTag, Requester, Preparation));
			TestTrue(TEXT("Placed combat starts after preparation"),
				Combat->CompleteInitialDetectionPreparation(Preparation));
			TestTrue(TEXT("Placed combat holds exits"), Barrier->IsBlocked());
		}
		Combat->NotifyEnemyDefeated(FirstEnemy);
		TestEqual(TEXT("One living placed Enemy keeps Phase0"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
		TestEqual(TEXT("One living placed Enemy cannot complete a phase"), CompletedPhases, 0);
		if (!bStealth)
		{
			TestTrue(TEXT("One living placed Enemy keeps ownership"), Combat->IsRoomCombatReserved(RoomTag));
		}
		Combat->NotifyEnemyDefeated(LastEnemy);
		if (bPendingSpawn || bPendingTurret)
		{
			TestEqual(TEXT("Incomplete reinforcements keep Phase0"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
			TestTrue(TEXT("Incomplete reinforcements keep ownership"), Combat->IsRoomCombatReserved(RoomTag));
			TestTrue(TEXT("Incomplete reinforcements keep the barrier"), Barrier->IsBlocked());
			TestEqual(TEXT("Incomplete reinforcements do not emit completion"), CompletedPhases, 0);
			TestEqual(TEXT("The expected work remains pending"),
				bPendingSpawn ? Combat->GetPendingSpawnCount(RoomTag) : Combat->GetPendingActivationCount(RoomTag), 1);
		}
		else
		{
			TestEqual(TEXT("Completion selects Phase1"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
			TestEqual(TEXT("Phase1 waits for its external event"),
				Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
			TestEqual(TEXT("Only an explicit release opens exits"), Combat->IsExitBlocked(RoomTag), !bRelease);
			TestEqual(TEXT("Barrier reads the settled completion boundary"), Barrier->IsBlocked(), !bRelease);
			TestEqual(TEXT("Only an explicit release frees ownership"), Combat->HasActiveCombatReservation(), !bRelease);
			TestEqual(TEXT("A placed phase completes once"), CompletedPhases, 1);
			TestEqual(TEXT("A phase release is not a room clear"), ClearedRooms, 0);
			TestFalse(TEXT("Phase0 does not record encounter completion"), Saves->HasWorldProgress(
				EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName()));
			Combat->NotifyEnemyDefeated(LastEnemy);
			TestEqual(TEXT("A duplicate defeat cannot complete Phase1"), CompletedPhases, 1);
			const FOutlierRoomPhaseProgress* Progress = Saves->GetCurrentRoomPhaseProgress().Find(RoomTag);
			if (!TestNotNull(TEXT("The boundary records phase progress"), Progress))
			{
				Combat->CombatEventObserverForTesting = nullptr;
				return false;
			}
			TestEqual(TEXT("The snapshot keeps Phase1"), Progress->NextPhaseIndex, 1);
			TestEqual(TEXT("The snapshot keeps the released block state"), Progress->bExitBlockActive, !bRelease);
			TestFalse(TEXT("The boundary does not resume an already started phase"), Progress->bResumeCurrentPhase);
			if (Scenario == 1)
			{
				// 실제 재로드처럼 Room 런타임만 폐기하고 저장된 외부 대기 경계를 복원한다.
				Combat->ResetRuntimeCombatState();
				TestTrue(TEXT("Released room re-registers"), Combat->RegisterRoom(Room, RoomTag));
				TestEqual(TEXT("Restore skips the completed placed phase"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
				TestEqual(TEXT("Restore still needs an external event"), Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
				TestFalse(TEXT("Restore keeps ownership released"), Combat->HasActiveCombatReservation());
				TestFalse(TEXT("Restore keeps the barrier open"), Barrier->IsBlocked());
				Combat->RegisterPreplacedEnemy(FirstEnemy);
				TestEqual(TEXT("Phase0 Enemy cannot rejoin the restored phase"), Combat->GetAliveEnemyCount(RoomTag), 0);
				Point->SetRuntimeActive(true);
				Combat->RegisterSpawnPoint(Point, RoomTag, FGameplayTagContainer(), FGameplayTag());
				FRoomCombatTriggerContext Context;
				TestTrue(TEXT("Phase1 accepts a fresh context"), Combat->CreateTriggerContext(Requester, RoomTag, FGameplayTag(), Context));
				TestTrue(TEXT("Phase1 starts with delayed spawning"), Combat->StartTriggeredSequenceWithSpawnDelay(Requester, Context, 3.0f));
				TestTrue(TEXT("Phase1 reacquires ownership before spawning"), Combat->IsRoomCombatReserved(RoomTag));
				TestTrue(TEXT("Phase1 blocks exits before spawning"), Barrier->IsBlocked());
				TestEqual(TEXT("Phase1 waits three seconds before leasing"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 0);
				++GFrameCounter;
				World->GetTimerManager().Tick(0.0f);
				++GFrameCounter;
				World->GetTimerManager().Tick(3.1f);
				TestEqual(TEXT("Phase1 eventually spawns its own roster"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 1);
				TestFalse(TEXT("An accepted Phase1 context cannot restart combat"), Combat->StartTriggeredSequence(Requester, Context));
			}
		}
		Combat->CombatEventObserverForTesting = nullptr;
		Combat->ResetRuntimeCombatState();
		FirstEnemy->Destroy();
		LastEnemy->Destroy();
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatUpgradeInitialPhaseFinishTest,
	"Outlier.Room.UpgradeInitialPhaseFinish",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatUpgradeInitialPhaseFinishTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	// 미발각 배치 적, 소환 중인 전투, 아군화된 Pool 적이 남은 전투를 각각 문 닫힘 경계에서 정리한다.
	for (int32 Run = 0; Run < 6; ++Run)
	{
		const int32 Scenario = Run % 3;
		const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
			EUniqueObjectNameOptions::GloballyUnique);
		FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
		if (!TestNotNull(TEXT("Upgrade phase finish world exists"), World))
		{
			GEngine->DestroyWorldContext(World);
			return false;
		}
		World->AddToRoot();
		WorldContext.SetCurrentWorld(World);
		UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
		World->SetGameInstance(GameInstance);
		GameInstance->Init();
		TestTrue(TEXT("Upgrade phase finish world has authority"), World->SetGameMode(FURL()));
		World->InitializeActorsForPlay(FURL());
		ON_SCOPE_EXIT
		{
			GEngine->ShutdownWorldNetDriver(World);
			World->DestroyWorld(true);
			GameInstance->Shutdown();
			World->SetPhysicsScene(nullptr);
			GEngine->DestroyWorldContext(World);
			World->RemoveFromRoot();
		};
		URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
		UEnemyPoolSubsystem* Pool = World->GetSubsystem<UEnemyPoolSubsystem>();
		UEnemyAdaptationSubsystem* Adaptation = World->GetSubsystem<UEnemyAdaptationSubsystem>();
		UOutlierArenaSubsystem* Arena = World->GetSubsystem<UOutlierArenaSubsystem>();
		UOutlierSaveSubSystem* Saves = GameInstance->GetSubsystem<UOutlierSaveSubSystem>();
		ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
		ARoomVolume* OtherRoom = World->SpawnActor<ARoomVolume>();
		AActor* Requester = World->SpawnActor<AActor>();
		ARoomCombatSpawnPoint* Point = World->SpawnActor<ARoomCombatSpawnPoint>(
			ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(5000.0f, 0.0f, 0.0f)));
		if (!TestNotNull(TEXT("Combat"), Combat) || !TestNotNull(TEXT("Pool"), Pool)
			|| !TestNotNull(TEXT("Adaptation"), Adaptation) || !TestNotNull(TEXT("Arena"), Arena)
			|| !TestNotNull(TEXT("Saves"), Saves) || !TestNotNull(TEXT("Room"), Room)
			|| !TestNotNull(TEXT("Other Room"), OtherRoom) || !TestNotNull(TEXT("Requester"), Requester)
			|| !TestNotNull(TEXT("SpawnPoint"), Point))
		{
			return false;
		}
		Adaptation->OnWorldBeginPlay(*World);
		const int32 Generation = static_cast<int32>(Arena->GetGameplayGeneration());
		const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
		const FGameplayTag OtherTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.2")));
		FStructProperty* RoomTagProperty = FindFProperty<FStructProperty>(ARoomVolume::StaticClass(), TEXT("RoomTag"));
		if (!TestNotNull(TEXT("RoomVolume exposes its configured room tag"), RoomTagProperty)) return false;
		*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(Room) = RoomTag;
		*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(OtherRoom) = OtherTag;
		URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
		AddMixedWaveTurretDefinition(Definition, RoomTag, 2);
		FRoomCombatRoomDefinition& RoomDefinition = Definition->RoomDefinitions[0];
		RoomDefinition.CombatPhases[0].bReleaseCombatOnCompletion = true;
		RoomDefinition.CombatPhases[0].Waves[1].Enemies[0].Count = 2;
		FRoomCombatPhaseDefinition External;
		External.StartPolicy = ERoomCombatPhaseStartPolicy::ExternalTrigger;
		External.DelayBeforeStartSeconds = 0.0f;
		FRoomCombatWaveDefinition& ExternalWave = External.Waves.AddDefaulted_GetRef();
		ExternalWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
		ExternalWave.ExpectedWaveTurretCount = 1;
		RoomDefinition.CombatPhases.Add(External);
		AddSingleWaveDefinition(Definition, OtherTag);
		Combat->SetCombatDefinitionForTesting(Definition);
		TestTrue(TEXT("Upgrade combat Room registers"), Combat->RegisterRoom(Room, RoomTag));
		TestTrue(TEXT("Unrelated Room registers"), Combat->RegisterRoom(OtherRoom, OtherTag));
		AEnemyBase* Enemy = SpawnTestEnemy(World, RoomTag);
		AEnemyBase* Ally = SpawnTestEnemy(World, RoomTag);
		AEnemyBase* OtherEnemy = SpawnTestEnemy(World, OtherTag);
		if (!TestNotNull(TEXT("Phase0 hostile"), Enemy) || !TestNotNull(TEXT("Phase0 ally"), Ally)
			|| !TestNotNull(TEXT("Unrelated hostile"), OtherEnemy))
		{
			return false;
		}
		Combat->RegisterPreplacedEnemy(Enemy);
		Combat->RegisterPreplacedEnemy(Ally);
		Combat->RegisterPreplacedEnemy(OtherEnemy);
		Ally->SetEnemyPossessed(true);
		Combat->NotifyEnemyAllied(Ally);
		TestEqual(TEXT("An allied phase actor is excluded from alive tracking"), Combat->GetAliveEnemyCount(RoomTag), 1);
		auto SpawnTurret = [World, RoomTag](int32 Phase, int32 Wave, FName Id)
		{
			AAutoTurret* Turret = World->SpawnActorDeferred<AAutoTurret>(AAutoTurret::StaticClass(), FTransform::Identity);
			if (Turret)
			{
				Turret->ConfigureWaveRegistrationForTesting(RoomTag, Phase, Wave, Id);
				Turret->FinishSpawning(FTransform::Identity);
				DispatchBeginPlayForTest(Turret);
			}
			return Turret;
		};
		AAutoTurret* InitialTurret = SpawnTurret(0, 1, TEXT("Turret.Upgrade.Initial"));
		AAutoTurret* NextTurret = SpawnTurret(1, 0, TEXT("Turret.Upgrade.Next"));
		if (!TestNotNull(TEXT("Initial phase turret"), InitialTurret) || !TestNotNull(TEXT("Next phase turret"), NextTurret))
		{
			return false;
		}
		UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
		FEnemyPoolEntry& Entry = PoolDefinition->Entries.AddDefaulted_GetRef();
		Entry.EnemyClass = AEnemyBase::StaticClass();
		Entry.PrewarmCount = 1;
		Entry.MaxCount = 1;
		TestTrue(TEXT("Upgrade phase pool prewarms"), Pool->PrewarmPool(PoolDefinition));
		Point->SetRuntimeActive(true);
		Point->SetForceSpawnLocationFailureForTesting(Scenario == 1);
		Combat->RegisterSpawnPoint(Point, RoomTag, FGameplayTagContainer(), FGameplayTag());
		AEnemyBase* Leased = nullptr;
		int32 LeaseGeneration = INDEX_NONE;
		int32 LeaseSerial = INDEX_NONE;
		if (Scenario > 0)
		{
			FRoomCombatPreparationContext Preparation;
			TestTrue(TEXT("Initial phase begins preparing"), Combat->BeginInitialDetectionPreparation(RoomTag, Requester, Preparation));
			TestTrue(TEXT("Initial phase begins combat"), Combat->CompleteInitialDetectionPreparation(Preparation));
			TestTrue(TEXT("The unfinished mixed Wave starts"), Combat->StartWaveSpawning(RoomTag, 0, 1));
			TestTrue(TEXT("Unfinished spawn work remains"), Combat->GetPendingSpawnCount(RoomTag) > 0);
			TestEqual(TEXT("The mixed Wave is waiting for deployment"), Combat->GetPendingActivationCount(RoomTag), 2);
			if (Scenario == 2)
			{
				for (TActorIterator<AEnemyBase> It(World); It; ++It)
				{
					if (It->IsPoolManaged() && It->GetEnemyPoolState() != EEnemyPoolState::Idle)
					{
						Leased = *It;
						break;
					}
				}
				if (!TestNotNull(TEXT("The mixed Wave leased an Enemy"), Leased)) return false;
				LeaseGeneration = Leased->GetPoolGameplayGeneration();
				LeaseSerial = Leased->GetPoolLeaseSerial();
				Leased->SetEnemyPossessed(true);
				Combat->NotifyEnemyAllied(Leased);
			}
		}
		const int32 TurretGeneration = InitialTurret->GetRoomWaveGameplayGeneration();
		const int32 ActivationSerial = InitialTurret->GetRoomWaveActivationSerial();
#if WITH_EDITOR
		if (Run >= 3)
		{
			TestFalse(TEXT("Editor cleanup rejects non-PIE worlds"), Combat->FinishRoomCombatForEditor(RoomTag));
			TGuardValue<TEnumAsByte<EWorldType::Type>> PIE(World->WorldType, EWorldType::PIE);
			TestFalse(TEXT("Editor cleanup rejects unknown rooms"), Combat->FinishRoomCombatForEditor(FGameplayTag()));
			TestTrue(TEXT("Editor finishes the whole room"), Combat->FinishRoomCombatForEditor(RoomTag));
			TestTrue(TEXT("Editor removes hostile and allied actors without kills"),
				Enemy->IsActorBeingDestroyed() && !Enemy->IsDead() && Ally->IsActorBeingDestroyed());
			TestTrue(TEXT("Editor removes turrets in all phases"), InitialTurret->IsActorBeingDestroyed() && NextTurret->IsActorBeingDestroyed());
			TestFalse(TEXT("Editor preserves unrelated room actors"), OtherEnemy->IsActorBeingDestroyed());
			TestEqual(TEXT("Editor cancels pending spawns"), Combat->GetPendingSpawnCount(RoomTag), 0);
			TestEqual(TEXT("Editor cancels pending activations"), Combat->GetPendingActivationCount(RoomTag), 0);
			TestEqual(TEXT("Editor returns pool leases"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 0);
			TestEqual(TEXT("Editor clears the room without starting the next phase"), Combat->GetRoomState(RoomTag), ERoomCombatState::Cleared);
			TestFalse(TEXT("Editor releases room reservation"), Combat->IsRoomCombatReserved(RoomTag));
			TestFalse(TEXT("Editor releases exit blocking"), Combat->IsExitBlocked(RoomTag));
			TestTrue(TEXT("Editor records encounter completion"), Saves->HasWorldProgress(
				EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName()));
			TestFalse(TEXT("Repeated editor cleanup is rejected"), Combat->FinishRoomCombatForEditor(RoomTag));
			Point->SetForceSpawnLocationFailureForTesting(false);
			Combat->RetryPendingSpawnsForTesting();
			World->GetTimerManager().Tick(5.0f);
			TestEqual(TEXT("Cancelled work cannot respawn enemies"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 0);
			TestEqual(TEXT("Cleanup remains cleared after delayed callbacks"), Combat->GetRoomState(RoomTag), ERoomCombatState::Cleared);
			continue;
		}
#endif
		TestFalse(TEXT("A missing Volume cannot finish a phase"), Combat->FinishInitialPhaseForUpgrade(nullptr, Generation));
		TestFalse(TEXT("A stale generation cannot finish the initial phase"), Combat->FinishInitialPhaseForUpgrade(Room, Generation + 1));
		TestFalse(TEXT("Another registered Volume cannot impersonate the target phase"), Combat->FinishInitialPhaseForUpgrade(OtherRoom, Generation));
		Definition->RoomDefinitions[0].CombatPhases[0].bReleaseCombatOnCompletion = false;
		TestFalse(TEXT("An ordinary phase cannot be force-finished"), Combat->FinishInitialPhaseForUpgrade(Room, Generation));
		Definition->RoomDefinitions[0].CombatPhases[0].bReleaseCombatOnCompletion = true;
		TestFalse(TEXT("Rejected requests preserve the hostile"), Enemy->IsActorBeingDestroyed());
		TestFalse(TEXT("Rejected requests preserve the allied actor"), Ally->IsActorBeingDestroyed());
		TestTrue(TEXT("Door close finishes its initial phase"), Combat->FinishInitialPhaseForUpgrade(Room, Generation));
		TestTrue(TEXT("The hostile is removed without a damage death"), Enemy->IsActorBeingDestroyed() && !Enemy->IsDead());
		TestTrue(TEXT("An allied actor is also removed"), Ally->IsActorBeingDestroyed());
		TestTrue(TEXT("The initial phase turret is removed"), InitialTurret->IsActorBeingDestroyed());
		TestFalse(TEXT("The next phase turret remains"), NextTurret->IsActorBeingDestroyed());
		TestFalse(TEXT("An unrelated room Enemy remains"), OtherEnemy->IsActorBeingDestroyed());
		TestEqual(TEXT("The unrelated Room retains its enemy"), Combat->GetAliveEnemyCount(OtherTag), 1);
		TestEqual(TEXT("The next phase retains its turret registration"), Combat->GetRegisteredWaveTurretCount(RoomTag, 1, 0), 1);
		TestEqual(TEXT("Forced finish selects Phase1"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
		TestEqual(TEXT("Phase1 waits for the door event"), Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
		TestFalse(TEXT("Forced finish releases combat ownership"), Combat->IsRoomCombatReserved(RoomTag));
		TestFalse(TEXT("Forced finish removes exit blocking"), Combat->IsExitBlocked(RoomTag));
		TestEqual(TEXT("Forced finish cancels pending spawns"), Combat->GetPendingSpawnCount(RoomTag), 0);
		TestEqual(TEXT("Forced finish cancels pending deployments"), Combat->GetPendingActivationCount(RoomTag), 0);
		TestEqual(TEXT("Forced finish returns every phase lease"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 0);
		TestTrue(TEXT("Turret cleanup is not recorded as a kill"), Saves->GetCurrentDestroyedTurretIds().IsEmpty());
		TestFalse(TEXT("Initial cleanup is not encounter completion"), Saves->HasWorldProgress(
			EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName()));
		const FOutlierRoomPhaseProgress* Progress = Saves->GetCurrentRoomPhaseProgress().Find(RoomTag);
		if (TestNotNull(TEXT("Forced finish records the existing phase boundary"), Progress))
		{
			TestEqual(TEXT("Forced finish saves Phase1"), Progress->NextPhaseIndex, 1);
			TestFalse(TEXT("Forced finish saves the released block state"), Progress->bExitBlockActive);
			TestFalse(TEXT("Forced finish does not resume old combat"), Progress->bResumeCurrentPhase);
		}
		TestFalse(TEXT("A duplicate close cannot finish Phase1"), Combat->FinishInitialPhaseForUpgrade(Room, Generation));

		// 종료 전 토큰으로 늦게 온 소환/전개 완료와 사망 통보는 새 대기 경계를 바꾸면 안 된다.
		TestFalse(TEXT("A late turret deployment cannot complete the next phase"),
			Combat->NotifyWaveTurretDeploymentFinished(InitialTurret, TurretGeneration, ActivationSerial));
		Combat->NotifyEnemyDefeated(Enemy);
		if (Leased)
		{
			Leased->CompletePoolSpawnPresentation(LeaseGeneration, LeaseSerial);
			TestEqual(TEXT("A late spawn presentation cannot reclaim a returned lease"), Leased->GetEnemyPoolState(), EEnemyPoolState::Idle);
		}
		Point->SetForceSpawnLocationFailureForTesting(false);
		Combat->RetryPendingSpawnsForTesting();
		TestEqual(TEXT("Cancelled requests cannot respawn after cleanup"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 0);
		TestEqual(TEXT("Late callbacks retain Phase1"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
		TestEqual(TEXT("Late callbacks leave Phase1 waiting"), Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
#if WITH_EDITOR
		if (Scenario == 1)
		{
			TGuardValue<TEnumAsByte<EWorldType::Type>> PIE(World->WorldType, EWorldType::PIE);
			TestTrue(TEXT("Editor also finishes a room waiting for its next trigger"), Combat->FinishRoomCombatForEditor(RoomTag));
			TestTrue(TEXT("Waiting room cleanup removes its remaining turret"), NextTurret->IsActorBeingDestroyed());
			TestEqual(TEXT("Waiting room becomes cleared"), Combat->GetRoomState(RoomTag), ERoomCombatState::Cleared);
		}
#endif
		if (Scenario == 0)
		{
			// 재로드 시 터렛이 Room보다 먼저 등록될 수 있다. 저장 진행과 Room 복원 양쪽 경로에서
			// 정리된 Phase0만 제거하고 아직 시작하지 않은 Phase1의 배치 터렛은 유지한다.
			NextTurret->Destroy();
			Combat->ResetRuntimeCombatState();
			AAutoTurret* BeforeRoomTurret = SpawnTurret(0, 1, TEXT("Turret.Upgrade.Initial.BeforeRoom"));
			if (TestNotNull(TEXT("Phase0 turret loads before its Room"), BeforeRoomTurret))
			{
				TestTrue(TEXT("Saved progress removes a Phase0 turret before Room registration"), BeforeRoomTurret->IsActorBeingDestroyed());
			}
			TestTrue(TEXT("The Room restores its released boundary"), Combat->RegisterRoom(Room, RoomTag));
			AAutoTurret* AfterRoomTurret = SpawnTurret(0, 1, TEXT("Turret.Upgrade.Initial.AfterRoom"));
			AAutoTurret* RestoredNextTurret = SpawnTurret(1, 0, TEXT("Turret.Upgrade.Next.Restored"));
			if (TestNotNull(TEXT("Phase0 turret loads after its Room"), AfterRoomTurret))
			{
				TestTrue(TEXT("Restored runtime removes a Phase0 turret"), AfterRoomTurret->IsActorBeingDestroyed());
			}
			if (TestNotNull(TEXT("Phase1 turret restores"), RestoredNextTurret))
			{
				TestFalse(TEXT("Restore preserves the waiting Phase1 turret"), RestoredNextTurret->IsActorBeingDestroyed());
				TestEqual(TEXT("Restore keeps Phase1 turret registration"), Combat->GetRegisteredWaveTurretCount(RoomTag, 1, 0), 1);
			}
			TestEqual(TEXT("Restored Phase0 has no registered turrets"), Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 1), 0);
			TestEqual(TEXT("Turret registration does not advance restored Phase1"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
			TestFalse(TEXT("Restored turret cleanup does not block exits"), Combat->IsExitBlocked(RoomTag));
			TestTrue(TEXT("Restored turret cleanup still records no kill"), Saves->GetCurrentDestroyedTurretIds().IsEmpty());
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatWaveTurretWaitingStateTest,
	"Outlier.Room.WaveTurretWaitingState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatWaveTurretWaitingStateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Turret waiting-state test world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	TestTrue(TEXT("Wave turret waiting world creates an authority game mode"),
		World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	UEnemyAdaptationSubsystem* Adaptation = World->GetSubsystem<UEnemyAdaptationSubsystem>();
	if (!TestNotNull(TEXT("Room combat subsystem"), Combat)
		|| !TestNotNull(TEXT("Enemy adaptation subsystem"), Adaptation))
	{
		CleanupWorld();
		return false;
	}
	// 자동화 World에는 실제 World BeginPlay 통지가 없으므로 배치 Enemy 등록 창을 직접 연다.
	Adaptation->OnWorldBeginPlay(*World);

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddWaveTurretDefinition(Definition, RoomTag, 1);
	Combat->SetCombatDefinitionForTesting(Definition);

	AAutoTurret* WaitingTurret = World->SpawnActorDeferred<AAutoTurret>(
		AAutoTurret::StaticClass(),
		FTransform::Identity);
	if (!TestNotNull(TEXT("Deferred waiting turret"), WaitingTurret))
	{
		CleanupWorld();
		return false;
	}

	WaitingTurret->ConfigureWaveRegistrationForTesting(
		RoomTag, 0, 0, TEXT("Turret.Waiting.1"));
	WaitingTurret->FinishSpawning(FTransform::Identity);
	DispatchBeginPlayForTest(WaitingTurret);
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	if (!TestNotNull(TEXT("Turret waiting-state Room"), Room))
	{
		CleanupWorld();
		return false;
	}
	TestTrue(TEXT("Turret waiting-state Room registers"), Combat->RegisterRoom(Room, RoomTag));

	TestEqual(TEXT("Configured turret registers itself for its Wave"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 1);
	TestEqual(TEXT("Configured turret uses the explicit WaitingForWave state"),
		WaitingTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::WaitingForWave);
	TestTrue(TEXT("Configured turret waits for its Room Wave"),
		WaitingTurret->IsWaitingForRoomWaveActivation());
	TestFalse(TEXT("Waiting turret is not an adaptation target"),
		Adaptation->IsEnemyRegistered(WaitingTurret));
	TestEqual(TEXT("Waiting turret is excluded from Room alive tracking"),
		Combat->GetAliveEnemyCount(RoomTag), 0);
	TestFalse(TEXT("Waiting turret cannot use perception"),
		WaitingTurret->CanUseEnemyPerception());
	TestFalse(TEXT("Waiting turret cannot share Room targets"),
		WaitingTurret->CanUseRoomTargetSharing());
	TestNotEqual(TEXT("Waiting turret StateTree is not running"),
		WaitingTurret->GetStateTreeComponent()->GetStateTreeRunStatus(),
		EStateTreeRunStatus::Running);
	TestFalse(TEXT("Waiting turret cannot receive damage"), WaitingTurret->CanBeDamaged());
	TestEqual(TEXT("Waiting turret body collision is disabled"),
		WaitingTurret->GetMesh()->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
	if (UHackableComponent* Hackable = WaitingTurret->GetHackableComponent();
		TestNotNull(TEXT("Waiting turret hackable component"), Hackable))
	{
		TestTrue(TEXT("Waiting turret hacking remains locked"),
			Hackable->HackTags.HasTagExact(OutlierGameplayTags::State::Locked()));
	}
	TestTrue(TEXT("Waiting preparation restores the initial lifecycle state"),
		WaitingTurret->PrepareForRoomWaveActivation());
	TestEqual(TEXT("Repeated preparation preserves the lifecycle state"),
		WaitingTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::WaitingForWave);
	TestTrue(TEXT("Repeated waiting preparation is idempotent"),
		WaitingTurret->PrepareForRoomWaveActivation());
	TestFalse(TEXT("Repeated preparation does not register the turret"),
		Adaptation->IsEnemyRegistered(WaitingTurret));
	WaitingTurret->Destroy();
	TestEqual(TEXT("EndPlay unregisters the configured Wave turret"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 0);

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatWaveTurretActivationTest,
	"Outlier.Room.WaveTurretActivation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatWaveTurretActivationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Wave turret activation test world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	TestTrue(TEXT("Wave turret activation world creates an authority game mode"),
		World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	UEnemyPoolSubsystem* Pool = World->GetSubsystem<UEnemyPoolSubsystem>();
	UEnemyRoomSubsystem* EnemyRooms = World->GetSubsystem<UEnemyRoomSubsystem>();
	UEnemyAdaptationSubsystem* Adaptation = World->GetSubsystem<UEnemyAdaptationSubsystem>();
	UOutlierSaveSubSystem* SaveSubsystem = GameInstance->GetSubsystem<UOutlierSaveSubSystem>();
	if (!TestNotNull(TEXT("Room combat subsystem"), Combat)
		|| !TestNotNull(TEXT("Enemy pool subsystem"), Pool)
		|| !TestNotNull(TEXT("Enemy room subsystem"), EnemyRooms)
		|| !TestNotNull(TEXT("Enemy adaptation subsystem"), Adaptation)
		|| !TestNotNull(TEXT("Runtime save subsystem"), SaveSubsystem))
	{
		CleanupWorld();
		return false;
	}
	Adaptation->OnWorldBeginPlay(*World);

	UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
	FEnemyPoolEntry& PoolEntry = PoolDefinition->Entries.AddDefaulted_GetRef();
	PoolEntry.EnemyClass = AEnemyBase::StaticClass();
	PoolEntry.PrewarmCount = 1;
	PoolEntry.MaxCount = 1;
	TestTrue(TEXT("Mixed Wave pool prewarms"), Pool->PrewarmPool(PoolDefinition));

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddMixedWaveTurretDefinition(Definition, RoomTag, 2);
	Combat->SetCombatDefinitionForTesting(Definition);

	auto SpawnConfiguredTurret = [World, RoomTag](FName PersistentId)
	{
		AAutoTurret* Turret = World->SpawnActorDeferred<AAutoTurret>(
			AAutoTurret::StaticClass(), FTransform::Identity);
		if (Turret)
		{
			Turret->ConfigureWaveRegistrationForTesting(RoomTag, 0, 1, PersistentId);
			Turret->FinishSpawning(FTransform::Identity);
			DispatchBeginPlayForTest(Turret);
		}
		return Turret;
	};

	AAutoTurret* FirstTurret = SpawnConfiguredTurret(TEXT("Turret.Activation.1"));
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	AEnemyBase* PreplacedEnemy = SpawnTestEnemy(World, RoomTag);
	ARoomCombatSpawnPoint* SpawnPoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(),
		FTransform(FVector(2000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("First Wave turret"), FirstTurret)
		|| !TestNotNull(TEXT("Wave turret Room"), Room)
		|| !TestNotNull(TEXT("Wave turret preplaced Enemy"), PreplacedEnemy)
		|| !TestNotNull(TEXT("Wave turret SpawnPoint"), SpawnPoint))
	{
		CleanupWorld();
		return false;
	}

	TestTrue(TEXT("Wave turret Room registers"), Combat->RegisterRoom(Room, RoomTag));
	Combat->RegisterPreplacedEnemy(PreplacedEnemy);
	TestTrue(TEXT("Mixed Wave SpawnPoint registers"), Combat->RegisterSpawnPoint(
		SpawnPoint, RoomTag, FGameplayTagContainer(), FGameplayTag()));
	const FVector SharedTargetLocation(900.0f, 800.0f, 700.0f);
	EnemyRooms->SetActiveRoomTargetForTesting(RoomTag, SharedTargetLocation);
	TestTrue(TEXT("Initial detection starts the mixed Wave Room"),
		Combat->NotifyRoomCombatStarted(RoomTag));
	TestTrue(TEXT("Pool and turret mixed Wave starts"),
		Combat->StartWaveSpawning(RoomTag, 0, 1));

	TestEqual(TEXT("The registered turret begins deploying"),
		FirstTurret->GetTurretLifecycleState(), EAutoTurretLifecycleState::Deploying);
	TestEqual(TEXT("Both expected turrets remain pending"),
		Combat->GetPendingActivationCount(RoomTag), 2);
	TestEqual(TEXT("The Pool request completes independently"),
		Combat->GetPendingSpawnCount(RoomTag), 0);
	TestEqual(TEXT("The baseline waits for turret deployment"),
		Combat->GetWaveBaselineEnemyCount(RoomTag), INDEX_NONE);

	const int32 FirstGeneration = FirstTurret->GetRoomWaveGameplayGeneration();
	const int32 FirstActivationSerial = FirstTurret->GetRoomWaveActivationSerial();
	FirstTurret->NotifyDeploySequenceFinished(FirstGeneration + 1, FirstActivationSerial);
	TestEqual(TEXT("A stale generation cannot consume a pending turret activation"),
		Combat->GetPendingActivationCount(RoomTag), 2);
	FirstTurret->NotifyDeploySequenceFinished(FirstGeneration, FirstActivationSerial + 1);
	TestEqual(TEXT("A stale activation serial cannot consume a pending turret activation"),
		Combat->GetPendingActivationCount(RoomTag), 2);
	FirstTurret->NotifyDeploySequenceFinished(FirstGeneration, FirstActivationSerial);
	TestEqual(TEXT("One completed turret leaves one activation pending"),
		Combat->GetPendingActivationCount(RoomTag), 1);
	TestEqual(TEXT("One turret cannot finalize the Wave baseline"),
		Combat->GetWaveBaselineEnemyCount(RoomTag), INDEX_NONE);
	TestTrue(TEXT("Activated turret joins adaptation"),
		Adaptation->IsEnemyRegistered(FirstTurret));
	TestTrue(TEXT("Activated turret inherits the active Room target"),
		FirstTurret->HasSharedTargetContact());
	TestEqual(TEXT("Activated turret inherits the shared target location"),
		FirstTurret->GetSharedTargetLocation(), SharedTargetLocation);

	AAutoTurret* LateTurret = SpawnConfiguredTurret(TEXT("Turret.Activation.2"));
	if (!TestNotNull(TEXT("Late Wave turret"), LateTurret))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("Late registration starts the pending deployment"),
		LateTurret->GetTurretLifecycleState(), EAutoTurretLifecycleState::Deploying);
	const int32 LateGeneration = LateTurret->GetRoomWaveGameplayGeneration();
	const int32 LateActivationSerial = LateTurret->GetRoomWaveActivationSerial();
	LateTurret->NotifyDeploySequenceFinished(LateGeneration, LateActivationSerial);
	TestEqual(TEXT("Every turret activation completes"),
		Combat->GetPendingActivationCount(RoomTag), 0);
	TestEqual(TEXT("Baseline includes preplaced, Pool, and both turret Enemies"),
		Combat->GetWaveBaselineEnemyCount(RoomTag), 4);
	TestEqual(TEXT("Every mixed Wave Enemy is tracked once"),
		Combat->GetAliveEnemyCount(RoomTag), 4);
	TestTrue(TEXT("Late turret also inherits the active Room target"),
		LateTurret->HasSharedTargetContact());

	LateTurret->NotifyDeploySequenceFinished(LateGeneration, LateActivationSerial);
	TestEqual(TEXT("Duplicate completion does not change the alive count"),
		Combat->GetAliveEnemyCount(RoomTag), 4);

	TestTrue(TEXT("The active turret accepts the dead state"),
		FirstTurret->GetOutlierAbilitySystemComponent()->ApplyDeadStateToSelf());
	FirstTurret->BeginDeathForPoolTesting();
	TestEqual(TEXT("A dead turret immediately leaves the Room alive count"),
		Combat->GetAliveEnemyCount(RoomTag), 3);
	TestEqual(TEXT("A dead turret remains in presentation state until its sequence completes"),
		FirstTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::DeadPresentation);
	TestFalse(TEXT("A dead turret actor is not destroyed"), FirstTurret->IsActorBeingDestroyed());
	TestFalse(TEXT("A dead turret cannot receive damage"), FirstTurret->CanBeDamaged());
	TestFalse(TEXT("A dead turret leaves enemy adaptation tracking"),
		Adaptation->IsEnemyRegistered(FirstTurret));
	TestFalse(TEXT("A dead turret no longer shares Room targets"),
		FirstTurret->CanUseRoomTargetSharing());
	TestTrue(TEXT("A dead turret keeps actor collision enabled"),
		FirstTurret->GetActorEnableCollision());
	TestEqual(TEXT("A dead turret keeps body Hitscan collision"),
		FirstTurret->GetMesh()->GetCollisionEnabled(), ECollisionEnabled::QueryOnly);
	if (UBoxComponent* BlockingBox = FirstTurret->FindComponentByClass<UBoxComponent>();
		TestNotNull(TEXT("Wave turret blocking collision exists"), BlockingBox))
	{
		TestEqual(TEXT("A dead turret keeps Pawn blocking collision"),
			BlockingBox->GetCollisionEnabled(), ECollisionEnabled::QueryAndPhysics);
	}
	TestTrue(TEXT("A dead turret is recorded by stable Id"),
		SaveSubsystem->IsTurretDestroyed(TEXT("Turret.Activation.1")));

	FirstTurret->NotifyDeathSequenceFinished(FirstGeneration, FirstActivationSerial + 1);
	TestEqual(TEXT("A stale death completion preserves the presentation state"),
		FirstTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::DeadPresentation);
	FirstTurret->NotifyDeathSequenceFinished(FirstGeneration, FirstActivationSerial);
	TestEqual(TEXT("Death sequence completion fixes the final persistent state"),
		FirstTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::DeadPersistent);
	TestFalse(TEXT("The persistent dead turret actor remains in the World"),
		FirstTurret->IsActorBeingDestroyed());
	FirstTurret->NotifyDeathSequenceFinished(FirstGeneration, FirstActivationSerial);
	TestEqual(TEXT("Duplicate death completion preserves the final state"),
		FirstTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::DeadPersistent);

	// Gameplay 서브레벨 재로드를 흉내 내어 같은 Stable ID Actor가 최종 사망 자세로 바로 복원되는지 확인한다.
	FirstTurret->Destroy();
	AAutoTurret* RestoredTurret = SpawnConfiguredTurret(TEXT("Turret.Activation.1"));
	if (!TestNotNull(TEXT("Destroyed Wave turret can be reloaded"), RestoredTurret))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("A saved turret skips deployment and restores the final dead state"),
		RestoredTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::DeadPersistent);
	TestFalse(TEXT("A restored dead turret does not rejoin Room alive tracking"),
		Adaptation->IsEnemyRegistered(RestoredTurret));
	TestEqual(TEXT("A restored dead turret does not register as a future Wave activation"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 1), 1);
	TestFalse(TEXT("A restored dead turret cannot receive damage"),
		RestoredTurret->CanBeDamaged());
	TestTrue(TEXT("A restored dead turret keeps its collision"),
		RestoredTurret->GetActorEnableCollision());

	// 같은 체크포인트에서 사망 ID가 없는 터렛은 최종 사망 자세가 아니라 다음 Wave 대기 상태로 돌아온다.
	LateTurret->Destroy();
	AAutoTurret* RestoredAliveTurret = SpawnConfiguredTurret(TEXT("Turret.Activation.2"));
	if (!TestNotNull(TEXT("An unsaved Wave turret can be reloaded"), RestoredAliveTurret))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("Only a saved destroyed turret restores DeadPersistent"),
		RestoredAliveTurret->GetTurretLifecycleState(),
		EAutoTurretLifecycleState::WaitingForWave);
	TestFalse(TEXT("An unsaved reloaded turret is alive"), RestoredAliveTurret->IsDead());

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatGameplayActorReloadTest,
	"Outlier.Room.GameplayActorReload",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatGameplayActorReloadTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Gameplay actor reload test world"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	TestTrue(TEXT("Gameplay actor reload world creates an authority game mode"),
		World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	UOutlierSaveSubSystem* Save = GameInstance->GetSubsystem<UOutlierSaveSubSystem>();
	if (!TestNotNull(TEXT("Room combat subsystem"), Combat)
		|| !TestNotNull(TEXT("Save subsystem"), Save))
	{
		CleanupWorld();
		return false;
	}

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	const FName TurretId(TEXT("Turret.GameplayReload.1"));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddMixedWaveTurretDefinition(Definition, RoomTag, 1);
	Combat->SetCombatDefinitionForTesting(Definition);

	auto SpawnRoom = [World, RoomTag]()
	{
		ARoomVolume* Room = World->SpawnActorDeferred<ARoomVolume>(
			ARoomVolume::StaticClass(), FTransform::Identity);
		if (Room)
		{
			FStructProperty* TagProperty = FindFProperty<FStructProperty>(
				ARoomVolume::StaticClass(), TEXT("RoomTag"));
			if (!TagProperty)
			{
				Room->Destroy();
				return static_cast<ARoomVolume*>(nullptr);
			}
			*TagProperty->ContainerPtrToValuePtr<FGameplayTag>(Room) = RoomTag;
			Room->FinishSpawning(FTransform::Identity);
			DispatchBeginPlayForTest(Room);
		}
		return Room;
	};
	auto SpawnPoint = [World, RoomTag]()
	{
		ARoomCombatSpawnPoint* Point = World->SpawnActorDeferred<ARoomCombatSpawnPoint>(
			ARoomCombatSpawnPoint::StaticClass(), FTransform::Identity);
		if (Point)
		{
			FStructProperty* TagProperty = FindFProperty<FStructProperty>(
				ARoomCombatSpawnPoint::StaticClass(), TEXT("RoomTag"));
			if (!TagProperty)
			{
				Point->Destroy();
				return static_cast<ARoomCombatSpawnPoint*>(nullptr);
			}
			*TagProperty->ContainerPtrToValuePtr<FGameplayTag>(Point) = RoomTag;
			Point->FinishSpawning(FTransform::Identity);
			DispatchBeginPlayForTest(Point);
		}
		return Point;
	};
	auto SpawnEnemy = [World, RoomTag]()
	{
		AEnemyBase* Enemy = World->SpawnActorDeferred<AEnemyBase>(
			AEnemyBase::StaticClass(), FTransform::Identity);
		if (Enemy)
		{
			// 순수 C++ Enemy에는 StatRow가 없으므로 BeginPlay에서 체력 0으로 사망하지 않게 한다.
			if (FStructProperty* StatProperty = FindFProperty<FStructProperty>(
				AEnemyBase::StaticClass(), TEXT("RuntimeStat")))
			{
				StatProperty->ContainerPtrToValuePtr<FEnemyStat>(Enemy)->Health = 100.0f;
			}
			if (URoomTagComponent* RoomComponent = Enemy->GetRoomTagComp())
			{
				RoomComponent->AssignDefaultRoomTag(RoomTag);
			}
			Enemy->FinishSpawning(FTransform::Identity);
			if (IsValid(Enemy))
			{
				DispatchBeginPlayForTest(Enemy);
			}
		}
		return Enemy;
	};
	auto SpawnTurret = [World, RoomTag, TurretId]()
	{
		AAutoTurret* Turret = World->SpawnActorDeferred<AAutoTurret>(
			AAutoTurret::StaticClass(), FTransform::Identity);
		if (Turret)
		{
			Turret->ConfigureWaveRegistrationForTesting(RoomTag, 0, 1, TurretId);
			Turret->FinishSpawning(FTransform::Identity);
			DispatchBeginPlayForTest(Turret);
		}
		return Turret;
	};

	// 첫 로드는 SpawnPoint/Enemy/Turret가 Room보다 먼저 등록되는 순서를 재현한다.
	ARoomCombatSpawnPoint* OldPoint = SpawnPoint();
	AEnemyBase* OldEnemy = SpawnEnemy();
	AAutoTurret* OldTurret = SpawnTurret();
	ARoomVolume* OldRoom = SpawnRoom();
	if (!TestNotNull(TEXT("First-load SpawnPoint"), OldPoint)
		|| !TestNotNull(TEXT("First-load Enemy"), OldEnemy)
		|| !TestNotNull(TEXT("First-load turret"), OldTurret)
		|| !TestNotNull(TEXT("First-load Room"), OldRoom))
	{
		CleanupWorld();
		return false;
	}
	TestTrue(TEXT("First load registers Room"), Combat->IsRoomRegistered(RoomTag));
	TestEqual(TEXT("First load registers SpawnPoint"),
		Combat->GetRegisteredSpawnPointCount(RoomTag), 1);
	TestEqual(TEXT("First load registers preplaced Enemy"),
		Combat->GetAliveEnemyCount(RoomTag), 1);
	TestEqual(TEXT("First load registers Wave turret"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 1), 1);

	// Arena Reset은 이전 세대 등록부를 비운다. 이후 Actor EndPlay가 와도 완료/사망으로 세지 않는다.
	Combat->ResetRuntimeCombatState();
	TestFalse(TEXT("Reset removes Room registration"), Combat->IsRoomRegistered(RoomTag));
	TestEqual(TEXT("Reset removes SpawnPoint registration"),
		Combat->GetRegisteredSpawnPointCount(RoomTag), 0);
	TestEqual(TEXT("Reset removes Wave turret registration"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 1), 0);
	OldRoom->Destroy();
	OldPoint->Destroy();
	OldEnemy->Destroy();
	OldTurret->Destroy();
	TestFalse(TEXT("Actor EndPlay does not complete the old encounter"),
		Save->HasWorldProgress(EOutlierWorldProgressType::CompletedEncounter,
			RoomTag.GetTagName()));

	Save->SetWorldProgressState(
		EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName(), true);
	TSet<FName> DestroyedTurretIds;
	DestroyedTurretIds.Add(TurretId);
	Save->RestoreCurrentDestroyedTurretIds(DestroyedTurretIds);
	// 재로드는 Room이 먼저 등장해도 저장된 완료 상태가 뒤늦은 Actor에 재적용되어야 한다.
	ARoomVolume* NewRoom = SpawnRoom();
	ARoomCombatSpawnPoint* NewPoint = SpawnPoint();
	AEnemyBase* NewEnemy = SpawnEnemy();
	AAutoTurret* NewTurret = SpawnTurret();
	if (TestNotNull(TEXT("Reloaded Room"), NewRoom)
		&& TestNotNull(TEXT("Reloaded SpawnPoint"), NewPoint)
		&& TestNotNull(TEXT("Reloaded Enemy"), NewEnemy)
		&& TestNotNull(TEXT("Reloaded turret"), NewTurret))
	{
		TestEqual(TEXT("Saved Room completion restores"),
			Combat->GetRoomState(RoomTag), ERoomCombatState::Cleared);
		TestTrue(TEXT("Reloaded SpawnPoint keeps its mesh but is cleared"),
			NewPoint->IsRoomCleared());
		TestFalse(TEXT("Saved encounter does not reactivate a preplaced Enemy"),
			IsValid(NewEnemy));
		TestEqual(TEXT("Saved turret death restores without deploy animation"),
			NewTurret->GetTurretLifecycleState(), EAutoTurretLifecycleState::DeadPersistent);
		TestEqual(TEXT("Reloaded Room has one SpawnPoint registration"),
			Combat->GetRegisteredSpawnPointCount(RoomTag), 1);
	}
	Combat->ResetRuntimeCombatState();
	if (IsValid(NewRoom))
	{
		NewRoom->Destroy();
	}
	if (IsValid(NewPoint))
	{
		NewPoint->Destroy();
	}
	if (IsValid(NewTurret))
	{
		NewTurret->Destroy();
	}
	// 전체 Encounter 정리는 개별 터렛 처치 목록 없이 저장된다. 실제 복원 API를 거쳐
	// Room 전/후 등록 모두에서 남은 터렛과 배치 적이 재등장하지 않는지 대조한다.
	const FOutlierWorldProgressSnapshot CompletedProgress = Save->GetCurrentWorldProgress();
	Save->RestoreCurrentDestroyedTurretIds(TSet<FName>());
	for (bool bRoomFirst : {true, false})
	{
		Save->RestoreCurrentWorldProgress(CompletedProgress);
		ARoomVolume* CompletedRoom = bRoomFirst ? SpawnRoom() : nullptr;
		AEnemyBase* RemainingEnemy = SpawnEnemy();
		AAutoTurret* RemainingTurret = SpawnTurret();
		ARoomCombatSpawnPoint* CompletedPoint = SpawnPoint();
		TestTrue(TEXT("Completed encounter suppresses placed Enemy before or after Room registration"),
			RemainingEnemy && RemainingEnemy->IsActorBeingDestroyed());
		TestTrue(TEXT("Completed encounter suppresses an unrecorded surviving turret"),
			RemainingTurret && RemainingTurret->IsActorBeingDestroyed());
		if (!bRoomFirst) CompletedRoom = SpawnRoom();
		TestEqual(TEXT("Completed restore remains cleared"), Combat->GetRoomState(RoomTag), ERoomCombatState::Cleared);
		TestEqual(TEXT("Completed restore has no live enemies"), Combat->GetAliveEnemyCount(RoomTag), 0);
		TestEqual(TEXT("Completed restore has no remaining turret registration"),
			Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 1), 0);
		TestTrue(TEXT("Completed restore clears SpawnPoint"), CompletedPoint && CompletedPoint->IsRoomCleared());
		TestTrue(TEXT("Restore cleanup does not manufacture turret kills"), Save->GetCurrentDestroyedTurretIds().IsEmpty());
		Combat->ResetRuntimeCombatState();
		if (IsValid(CompletedRoom)) CompletedRoom->Destroy();
		if (IsValid(CompletedPoint)) CompletedPoint->Destroy();
	}
	Save->SetWorldProgressState(
		EOutlierWorldProgressType::CompletedEncounter, RoomTag.GetTagName(), false);
	Save->RestoreCurrentDestroyedTurretIds(TSet<FName>());
	// 체크포인트 이전으로 롤백하면 완료/사망 표시를 새 Actor에 이어붙이지 않는다.
	ARoomCombatSpawnPoint* RolledBackPoint = SpawnPoint();
	AAutoTurret* RolledBackTurret = SpawnTurret();
	AEnemyBase* RolledBackEnemy = SpawnEnemy();
	ARoomVolume* RolledBackRoom = SpawnRoom();
	if (TestNotNull(TEXT("Rolled-back SpawnPoint"), RolledBackPoint)
		&& TestNotNull(TEXT("Rolled-back turret"), RolledBackTurret)
		&& TestNotNull(TEXT("Rolled-back Enemy"), RolledBackEnemy)
		&& TestNotNull(TEXT("Rolled-back Room"), RolledBackRoom))
	{
		TestEqual(TEXT("Rollback restores dormant Room"),
			Combat->GetRoomState(RoomTag), ERoomCombatState::Dormant);
		TestFalse(TEXT("Rollback restores active SpawnPoint presentation"),
			RolledBackPoint->IsRoomCleared());
		TestEqual(TEXT("Rollback restores preplaced Enemy tracking"),
			Combat->GetAliveEnemyCount(RoomTag), 1);
		TestEqual(TEXT("Rollback restores Wave turret waiting state"),
			RolledBackTurret->GetTurretLifecycleState(),
			EAutoTurretLifecycleState::WaitingForWave);
	}

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatWaveTurretReloadSafetyTest,
	"Outlier.Room.WaveTurretReloadSafety",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatWaveTurretReloadSafetyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Turret reload-safety test world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	TestTrue(TEXT("Turret reload-safety world creates an authority game mode"),
		World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	if (!TestNotNull(TEXT("Room combat subsystem"), Combat))
	{
		CleanupWorld();
		return false;
	}

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	FRoomCombatRoomDefinition& RoomDefinition = AddRoomDefinition(Definition, RoomTag);
	FRoomCombatPhaseDefinition& Phase = RoomDefinition.CombatPhases.AddDefaulted_GetRef();
	Phase.StartPolicy = ERoomCombatPhaseStartPolicy::InitialDetection;
	Phase.Waves.AddDefaulted();
	FRoomCombatWaveDefinition& TurretWave = Phase.Waves.AddDefaulted_GetRef();
	TurretWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
	TurretWave.ExpectedWaveTurretCount = 1;
	Combat->SetCombatDefinitionForTesting(Definition);

	AAutoTurret* Turret = World->SpawnActorDeferred<AAutoTurret>(
		AAutoTurret::StaticClass(), FTransform::Identity);
	if (Turret)
	{
		Turret->ConfigureWaveRegistrationForTesting(RoomTag, 0, 1, TEXT("Turret.ReloadSafety.1"));
		Turret->FinishSpawning(FTransform::Identity);
		DispatchBeginPlayForTest(Turret);
	}
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	AEnemyBase* PreplacedEnemy = SpawnTestEnemy(World, RoomTag);
	if (!TestNotNull(TEXT("Reload-safety Wave turret"), Turret)
		|| !TestNotNull(TEXT("Reload-safety Room"), Room)
		|| !TestNotNull(TEXT("Reload-safety preplaced Enemy"), PreplacedEnemy))
	{
		CleanupWorld();
		return false;
	}

	TestTrue(TEXT("Reload-safety Room registers"), Combat->RegisterRoom(Room, RoomTag));
	Combat->RegisterPreplacedEnemy(PreplacedEnemy);
	TestTrue(TEXT("Reload-safety combat starts"), Combat->NotifyRoomCombatStarted(RoomTag));
	TestTrue(TEXT("Reload-safety turret Wave starts"), Combat->StartWaveSpawning(RoomTag, 0, 1));
	const int32 DeployingGeneration = Turret->GetRoomWaveGameplayGeneration();
	const int32 DeployingSerial = Turret->GetRoomWaveActivationSerial();
	TestEqual(TEXT("Turret enters Deploying before Room unload"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::Deploying);

	Combat->UnregisterRoom(Room);
	TestEqual(TEXT("Room unload resets a deploying turret immediately"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::WaitingForWave);
	TestFalse(TEXT("Room unload clears a deploying turret dead state"), Turret->IsDead());
	Turret->NotifyDeploySequenceFinished(DeployingGeneration, DeployingSerial);
	TestEqual(TEXT("A pre-unload deploy callback cannot reactivate the turret"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::WaitingForWave);

	TestTrue(TEXT("Room can register again after unload"), Combat->RegisterRoom(Room, RoomTag));
	TestTrue(TEXT("Combat can restart after Room registration"), Combat->NotifyRoomCombatStarted(RoomTag));
	TestTrue(TEXT("Turret Wave can restart after Room registration"),
		Combat->StartWaveSpawning(RoomTag, 0, 1));
	const int32 ActiveGeneration = Turret->GetRoomWaveGameplayGeneration();
	const int32 ActiveSerial = Turret->GetRoomWaveActivationSerial();
	Turret->NotifyDeploySequenceFinished(ActiveGeneration, ActiveSerial);
	TestEqual(TEXT("Turret reaches Active before Arena reset"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::Active);
	const FVector AimTarget = Turret->GetPawnViewLocation()
		+ FVector(1000.0f, 1000.0f, 300.0f);
	Turret->UpdateTurretAimAtLocation(AimTarget, 10.0f, false);
	TestFalse(TEXT("Active turret turns toward its target before reset"),
		Turret->GetViewRotation().Equals(Turret->GetActorRotation()));

	Combat->ResetRuntimeCombatState();
	TestEqual(TEXT("Arena reset returns an active turret to WaitingForWave"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::WaitingForWave);
	TestFalse(TEXT("Arena reset clears the deployed flag"), Turret->IsDeployed());
	TestFalse(TEXT("Arena reset clears the deploying flag"), Turret->IsDeploying());
	TestTrue(TEXT("Arena reset restores the turret's neutral aim"),
		Turret->GetViewRotation().Equals(Turret->GetActorRotation()));
	TestTrue(TEXT("Arena reset clears the previous aim target"),
		Turret->GetCurrentTurretAimLocation().IsZero());
	TestEqual(TEXT("Arena reset clears pending activation state"),
		Combat->GetPendingActivationCount(RoomTag), 0);
	Turret->NotifyDeploySequenceFinished(ActiveGeneration, ActiveSerial);
	TestEqual(TEXT("A pre-reset deploy callback cannot change the reset turret"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::WaitingForWave);

	TestTrue(TEXT("Wave turret can register after Arena reset"),
		Combat->RegisterWaveTurret(Turret, RoomTag, 0, 1));
	TestTrue(TEXT("Room can register after Arena reset"), Combat->RegisterRoom(Room, RoomTag));
	Combat->RegisterPreplacedEnemy(PreplacedEnemy);
	TestTrue(TEXT("Combat restarts for death-presentation reset"),
		Combat->NotifyRoomCombatStarted(RoomTag));
	TestTrue(TEXT("Turret Wave restarts for death-presentation reset"),
		Combat->StartWaveSpawning(RoomTag, 0, 1));
	const int32 DeathGeneration = Turret->GetRoomWaveGameplayGeneration();
	const int32 DeathSerial = Turret->GetRoomWaveActivationSerial();
	Turret->NotifyDeploySequenceFinished(DeathGeneration, DeathSerial);
	TestTrue(TEXT("Reload-safety turret accepts the dead state"),
		Turret->GetOutlierAbilitySystemComponent()->ApplyDeadStateToSelf());
	Turret->BeginDeathForPoolTesting();
	TestEqual(TEXT("Turret enters DeadPresentation before Arena reset"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::DeadPresentation);

	Combat->ResetRuntimeCombatState();
	TestEqual(TEXT("Arena reset returns a death-presenting turret to WaitingForWave"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::WaitingForWave);
	TestFalse(TEXT("Arena reset removes the turret dead GameplayEffect"), Turret->IsDead());
	Turret->NotifyDeathSequenceFinished(DeathGeneration, DeathSerial);
	TestEqual(TEXT("A pre-reset death callback cannot restore the dead presentation"),
		Turret->GetTurretLifecycleState(), EAutoTurretLifecycleState::WaitingForWave);

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatWaveTurretRegistrationTest,
	"Outlier.Room.WaveTurretRegistration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatWaveTurretRegistrationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Turret hatch test world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	TestTrue(TEXT("Wave turret registration world creates an authority game mode"),
		World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	if (!TestNotNull(TEXT("Room combat subsystem"), Combat))
	{
		CleanupWorld();
		return false;
	}

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddWaveTurretDefinition(Definition, RoomTag, 2);
	Combat->SetCombatDefinitionForTesting(Definition);

	auto SpawnConfiguredTurret = [World, RoomTag](
		int32 PhaseIndex, int32 WaveIndex, FName PersistentId)
	{
		AAutoTurret* Turret = World->SpawnActorDeferred<AAutoTurret>(
			AAutoTurret::StaticClass(),
			FTransform::Identity);
		if (Turret)
		{
			Turret->ConfigureWaveRegistrationForTesting(
				RoomTag, PhaseIndex, WaveIndex, PersistentId);
			Turret->FinishSpawning(FTransform::Identity);
			DispatchBeginPlayForTest(Turret);
		}
		return Turret;
	};

	AAutoTurret* FirstTurret = SpawnConfiguredTurret(0, 0, TEXT("Turret.Registration.1"));
	if (!TestNotNull(TEXT("First Wave turret"), FirstTurret))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("BeginPlay registers the first configured Wave turret"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 1);
	TestFalse(TEXT("A Wave turret registration requires a valid RoomTag"),
		Combat->RegisterWaveTurret(FirstTurret, FGameplayTag(), 0, 0));
	AddExpectedErrorPlain(
		TEXT("[RoomCombat] Wave turret has an invalid Room/Wave."),
		EAutomationExpectedErrorFlags::Contains,
		1);
	TestFalse(TEXT("A Wave turret registration rejects an undefined phase"),
		Combat->RegisterWaveTurret(FirstTurret, RoomTag, 1, 0));
	TestTrue(TEXT("Registering the same turret twice is idempotent"),
		Combat->RegisterWaveTurret(FirstTurret, RoomTag, 0, 0));
	TestEqual(TEXT("Duplicate calls do not inflate the registered count"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 1);

	AddExpectedErrorPlain(
		TEXT("[Checkpoint] Duplicate stable Id Kind=WaveTurret Id=Turret.Registration.1"),
		EAutomationExpectedErrorFlags::Contains,
		1);
	AddExpectedErrorPlain(
		TEXT("[RoomCombat] Wave turret Stable ID registration failed."),
		EAutomationExpectedErrorFlags::Contains,
		1);
	AAutoTurret* DuplicateIdTurret =
		SpawnConfiguredTurret(0, 0, TEXT("Turret.Registration.1"));
	TestEqual(TEXT("A duplicate PersistentTurretId is not registered"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 1);
	AddExpectedErrorPlain(
		TEXT("[Checkpoint] Invalid stable Id Kind=WaveTurret Id=None"),
		EAutomationExpectedErrorFlags::Contains,
		1);
	AddExpectedErrorPlain(
		TEXT("[RoomCombat] Wave turret Stable ID registration failed."),
		EAutomationExpectedErrorFlags::Contains,
		1);
	AAutoTurret* MissingIdTurret = SpawnConfiguredTurret(0, 0, NAME_None);
	TestEqual(TEXT("A missing PersistentTurretId is not registered"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 1);

	AAutoTurret* SecondTurret = SpawnConfiguredTurret(0, 0, TEXT("Turret.Registration.2"));
	if (!TestNotNull(TEXT("Second Wave turret"), SecondTurret))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("BeginPlay registers a second unique Wave turret"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 2);

	AddExpectedErrorPlain(
		TEXT("[RoomCombat] Wave turret count exceeds Wave definition."),
		EAutomationExpectedErrorFlags::Contains,
		1);
	AAutoTurret* OverflowTurret = SpawnConfiguredTurret(0, 0, TEXT("Turret.Registration.3"));
	if (!TestNotNull(TEXT("Overflow turret"), OverflowTurret))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("BeginPlay rejects registrations beyond the Wave expectation"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 2);

	TArray<AAutoTurret*> RegisteredTurrets;
	Combat->GetRegisteredWaveTurrets(RoomTag, 0, 0, RegisteredTurrets);
	TestEqual(TEXT("The exact Room/phase/Wave query returns both turrets"),
		RegisteredTurrets.Num(), 2);
	Combat->GetRegisteredWaveTurrets(RoomTag, 0, 1, RegisteredTurrets);
	TestEqual(TEXT("A different Wave does not receive the turrets"), RegisteredTurrets.Num(), 0);

	OverflowTurret->Destroy();
	FirstTurret->Destroy();
	TestEqual(TEXT("Turret EndPlay releases one Wave slot"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 1);
	AAutoTurret* ReplacementTurret =
		SpawnConfiguredTurret(0, 0, TEXT("Turret.Registration.3"));
	if (!TestNotNull(TEXT("Replacement turret"), ReplacementTurret))
	{
		CleanupWorld();
		return false;
	}
	TestEqual(TEXT("Replacement turret fills the released slot"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 2);

	if (!TestNotNull(TEXT("Duplicate ID turret"), DuplicateIdTurret)
		|| !TestNotNull(TEXT("Missing ID turret"), MissingIdTurret))
	{
		CleanupWorld();
		return false;
	}

	Combat->ResetRuntimeCombatState();
	TestEqual(TEXT("Arena runtime reset clears Wave turret registrations"),
		Combat->GetRegisteredWaveTurretCount(RoomTag, 0, 0), 0);

	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatInitialDetectionPreparationTest,
	"Outlier.Room.InitialDetectionPreparation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatInitialDetectionPreparationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Preparation test world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	TestTrue(TEXT("Preparation test has authority"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};

	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	const FGameplayTag OtherRoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.2")));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddSpawnWaveDefinition(Definition, RoomTag, 1);
	AddSingleWaveDefinition(Definition, OtherRoomTag);
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	ARoomVolume* OtherRoom = World->SpawnActor<ARoomVolume>();
	AEnemyBase* Enemy = SpawnTestEnemy(World, RoomTag);
	AActor* FirstPlayer = World->SpawnActor<AActor>();
	AActor* SecondPlayer = World->SpawnActor<AActor>();
	if (!TestNotNull(TEXT("Combat subsystem exists"), Combat)
		|| !TestNotNull(TEXT("Room exists"), Room)
		|| !TestNotNull(TEXT("Other room exists"), OtherRoom)
		|| !TestNotNull(TEXT("Preplaced enemy exists"), Enemy)
		|| !TestNotNull(TEXT("First detected actor exists"), FirstPlayer)
		|| !TestNotNull(TEXT("Second detected actor exists"), SecondPlayer))
	{
		CleanupWorld();
		return false;
	}

	Combat->SetCombatDefinitionForTesting(Definition);
	TestTrue(TEXT("Room registers"), Combat->RegisterRoom(Room, RoomTag));
	TestTrue(TEXT("Other room registers"), Combat->RegisterRoom(OtherRoom, OtherRoomTag));
	if (UBoxComponent* RoomBox = Cast<UBoxComponent>(Room->GetRootComponent()))
	{
		RoomBox->SetBoxExtent(FVector(500.0f, 500.0f, 500.0f));
		TestTrue(TEXT("Room contains an interior location"),
			Room->ContainsWorldLocation(FVector(100.0f, 0.0f, 0.0f)));
		TestFalse(TEXT("Room rejects a location outside its box"),
			Room->ContainsWorldLocation(FVector(600.0f, 0.0f, 0.0f)));
	}
	Combat->RegisterPreplacedEnemy(Enemy);
	ARoomCombatBarrier* Barrier = SpawnTestBarrier(World, RoomTag);
	if (!TestNotNull(TEXT("Initial detection barrier"), Barrier))
	{
		CleanupWorld();
		return false;
	}
	ARoomCombatBarrier* OtherBarrier = SpawnTestBarrier(World, RoomTag);
	FStructProperty* FallbackProperty = FindFProperty<FStructProperty>(
		ARoomCombatBarrier::StaticClass(), TEXT("JoinFallbackLocalOffset"));
	if (!TestNotNull(TEXT("Second entrance barrier"), OtherBarrier)
		|| !TestNotNull(TEXT("Per-instance fallback editor property"), FallbackProperty))
	{
		CleanupWorld();
		return false;
	}
	*FallbackProperty->ContainerPtrToValuePtr<FVector>(Barrier) = FVector(250, 0, 0);
	*FallbackProperty->ContainerPtrToValuePtr<FVector>(OtherBarrier) = FVector(450, 0, 0);
	TestTrue(TEXT("Each entrance keeps its own fallback location"),
		(OtherBarrier->GetJoinFallbackLocation() - Barrier->GetJoinFallbackLocation())
			.Equals(FVector(200, 0, 0)));
	TestTrue(TEXT("Barrier collision is checked even while hidden"),
		Barrier->OverlapsJoinCapsule(FVector::ZeroVector, 40.0f, 90.0f));
	TestFalse(TEXT("The production detection path cannot start without a player pair"),
		Combat->TryStartInitialDetectionForPlayers(RoomTag));
	TestEqual(TEXT("Missing players leave the Room dormant"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::Dormant);
	FRoomCombatPreparationContext FirstContext;
	TestTrue(TEXT("First detection reserves the room"),
		Combat->BeginInitialDetectionPreparation(RoomTag, FirstPlayer, FirstContext));
	TestEqual(TEXT("Room is preparing"), Combat->GetRoomState(RoomTag), ERoomCombatState::Preparing);
	TestEqual(TEXT("Wave baseline is not committed"), Combat->GetWaveBaselineEnemyCount(RoomTag), INDEX_NONE);
	TestTrue(TEXT("The preplaced enemy cannot begin attacking"), Combat->IsEnemyAttackBlocked(Enemy));
	TestFalse(TEXT("No exit barrier is active during preparation"), Combat->IsExitBlocked(RoomTag));
	TestFalse(TEXT("Preparation leaves the placed barrier open"), Barrier->IsBlocked());
	TestEqual(TEXT("Preparation reserves the Room"),
		Combat->GetActiveCombatRoomTag(), RoomTag);
	TestFalse(TEXT("The old direct start cannot bypass preparation"), Combat->NotifyRoomCombatStarted(RoomTag));

	FRoomCombatPreparationContext RepeatedContext;
	TestTrue(TEXT("A repeated detection is idempotent"),
		Combat->BeginInitialDetectionPreparation(RoomTag, SecondPlayer, RepeatedContext));
	TestTrue(TEXT("First detected player remains the anchor"),
		RepeatedContext.AnchorPlayer.Get() == FirstPlayer);
	FRoomCombatPreparationContext OtherContext;
	TestFalse(TEXT("Another room cannot prepare concurrently"),
		Combat->BeginInitialDetectionPreparation(OtherRoomTag, SecondPlayer, OtherContext));
	FRoomCombatPreparationContext WrongContext = FirstContext;
	WrongContext.GameplayGeneration += 1;
	TestFalse(TEXT("A different generation cannot complete preparation"),
		Combat->CompleteInitialDetectionPreparation(WrongContext));
	WrongContext = FirstContext;
	WrongContext.AnchorPlayer = SecondPlayer;
	TestFalse(TEXT("A different player cannot complete preparation"),
		Combat->CompleteInitialDetectionPreparation(WrongContext));
	TestTrue(TEXT("The original context completes preparation"),
		Combat->CompleteInitialDetectionPreparation(FirstContext));
	TestEqual(TEXT("Room enters combat"), Combat->GetRoomState(RoomTag), ERoomCombatState::Combat);
	TestEqual(TEXT("Preplaced Wave baseline is committed"), Combat->GetWaveBaselineEnemyCount(RoomTag), 1);
	TestTrue(TEXT("The entrance closes before the first Wave advances"), Barrier->IsBlocked());
	TestTrue(TEXT("Every entrance of the Room closes"), OtherBarrier->IsBlocked());
	TestFalse(TEXT("Attack gate opens after preparation"), Combat->IsEnemyAttackBlocked(Enemy));
	FRoomCombatReconnectContext ReconnectContext;
	TestTrue(TEXT("A blocked Room provides a reconnect context"),
		Combat->GetReconnectContext(ReconnectContext));
	TestTrue(TEXT("The reconnect context belongs to the current Room lifetime"),
		Combat->IsReconnectContextCurrent(ReconnectContext));
	FRoomCombatReconnectContext WrongReconnectContext = ReconnectContext;
	WrongReconnectContext.GameplayGeneration += 1;
	TestFalse(TEXT("A different generation cannot rejoin the Room"),
		Combat->IsReconnectContextCurrent(WrongReconnectContext));
	if (FStructProperty* RoomTagProperty = FindFProperty<FStructProperty>(
		ARoomVolume::StaticClass(), TEXT("RoomTag")))
	{
		*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(Room) = RoomTag;
	}
	APartnerCharacter* ReconnectingPartner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(), FTransform(FVector(800.0f, 0.0f, 0.0f)));
	if (TestNotNull(TEXT("Reconnecting Partner exists"), ReconnectingPartner))
	{
		ReconnectingPartner->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
		TestFalse(TEXT("Reconnect does not accept a stale generation"),
			Combat->TryPlaceReconnectingPlayer(ReconnectingPartner, nullptr, WrongReconnectContext));
		TestTrue(TEXT("Without an anchor, reconnect uses a safe entrance fallback"),
			Combat->TryPlaceReconnectingPlayer(ReconnectingPartner, nullptr, ReconnectContext));
		TestTrue(TEXT("Reconnected Partner is inside the active Room"),
			Room->ContainsWorldLocation(ReconnectingPartner->GetActorLocation()));
	}
	TestFalse(TEXT("Preparation cannot complete twice"),
		Combat->CompleteInitialDetectionPreparation(FirstContext));

	Combat->ResetRuntimeCombatState();
	TestFalse(TEXT("Reset invalidates the reconnect context"),
		Combat->IsReconnectContextCurrent(ReconnectContext));
	if (IsValid(ReconnectingPartner))
	{
		TestFalse(TEXT("Old Room lifetime cannot place a reconnecting player after Reset"),
			Combat->TryPlaceReconnectingPlayer(ReconnectingPartner, nullptr, ReconnectContext));
	}
	TestFalse(TEXT("Reset opens the entrance"), Barrier->IsBlocked());
	TestFalse(TEXT("Reset invalidates the previous context"),
		Combat->CompleteInitialDetectionPreparation(FirstContext));
	TestFalse(TEXT("Reset releases the attack gate"), Combat->IsEnemyAttackBlocked(Enemy));
	TestFalse(TEXT("Reset releases the active Room"),
		Combat->GetActiveCombatRoomTag().IsValid());
	TestTrue(TEXT("The room can register for a new lifetime"), Combat->RegisterRoom(Room, RoomTag));
	Combat->RegisterPreplacedEnemy(Enemy);
	FRoomCombatPreparationContext NewContext;
	TestTrue(TEXT("A new room lifetime can prepare"),
		Combat->BeginInitialDetectionPreparation(RoomTag, FirstPlayer, NewContext));
	TestFalse(TEXT("An old room registration cannot complete the new preparation"),
		Combat->CompleteInitialDetectionPreparation(FirstContext));
	Combat->NotifyEnemyDefeated(Enemy);
	TestEqual(TEXT("Defeating all placed enemies keeps the room preparing"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::Preparing);
	TestEqual(TEXT("No reinforcement starts before regroup completes"),
		Combat->GetPendingSpawnCount(RoomTag), 0);
	TestTrue(TEXT("Preparation completes even without surviving placed enemies"),
		Combat->CompleteInitialDetectionPreparation(NewContext));
	TestEqual(TEXT("The room remains in combat for the next Wave"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::Combat);
	TestEqual(TEXT("Wave 2 starts after regroup"), Combat->GetCurrentWaveIndex(RoomTag), 1);
	TestEqual(TEXT("Wave 2 reinforcement remains pending until a spawn point is available"),
		Combat->GetPendingSpawnCount(RoomTag), 1);
	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatInitialDetectionRecoveryTest,
	"Outlier.Room.InitialDetectionRecovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatInitialDetectionRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	IConsoleVariable* RetrySeconds = IConsoleManager::Get().FindConsoleVariable(
		TEXT("outlier.RoomCombat.InitialDetectionRetrySeconds"));
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!TestNotNull(TEXT("Retry interval setting"), RetrySeconds)
		|| !TestNotNull(TEXT("Concrete Shooter class"), ShooterClass)) return false;
	const float PreviousRetrySeconds = RetrySeconds->GetFloat();
	RetrySeconds->Set(1.0f, ECVF_SetByCode);
	ON_SCOPE_EXIT { RetrySeconds->Set(PreviousRetrySeconds, ECVF_SetByCode); };

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(nullptr, UWorld::StaticClass(), TEXT("JoinRecoveryTest")));
	if (!TestNotNull(TEXT("Recovery world"), World)) return false;
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	World->CreateAISystem();
	World->SetGameMode(FURL());
	World->InitializeActorsForPlay(FURL());
	ON_SCOPE_EXIT
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(false);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	UEnvQueryManager* QueryManager = UEnvQueryManager::GetCurrent(World);
	if (!TestNotNull(TEXT("Recovery world EQS manager"), QueryManager)) return false;
	auto CompleteJoinQueries = [QueryManager]
	{
		// 합류 결과만 완료한다. 준비/재시도 시간이나 Pawn 이동 시뮬레이션은 진행하지 않는다.
		for (int32 Index = 0; Index < 100; ++Index) QueryManager->Tick(0.01f);
	};

	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(TEXT("Room.Level01.1"));
	const FGameplayTag OtherTag = FGameplayTag::RequestGameplayTag(TEXT("Room.Level01.2"));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddSpawnWaveDefinition(Definition, RoomTag, 1);
	AddSingleWaveDefinition(Definition, OtherTag);
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	ARoomVolume* OtherRoom = World->SpawnActor<ARoomVolume>();
	AEnemyBase* Enemy = SpawnTestEnemy(World, RoomTag);
	AEnemyBase* OtherEnemy = SpawnTestEnemy(World, OtherTag);
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = World->SpawnActor<AShooterCharacter>(
		ShooterClass, FTransform::Identity, SpawnParameters);
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(), FTransform(FVector(2000, 0, 0)), SpawnParameters);
	AOutlierPlayerState* PlayerState = World->SpawnActor<AOutlierPlayerState>();
	AGameStateBase* GameState = World->GetGameState();
	if (!GameState)
	{
		GameState = World->SpawnActor<AGameStateBase>();
		World->SetGameState(GameState);
	}
	if (!TestNotNull(TEXT("Combat"), Combat) || !TestNotNull(TEXT("Room"), Room)
		|| !TestNotNull(TEXT("Other Room"), OtherRoom) || !TestNotNull(TEXT("Enemy"), Enemy)
		|| !TestNotNull(TEXT("Other enemy"), OtherEnemy) || !TestNotNull(TEXT("Shooter"), Shooter)
		|| !TestNotNull(TEXT("Partner"), Partner) || !TestNotNull(TEXT("Player state"), PlayerState)
		|| !TestNotNull(TEXT("Game state"), GameState)) return false;
	UBoxComponent* Box = Cast<UBoxComponent>(Room->GetRootComponent());
	FStructProperty* TagProperty = FindFProperty<FStructProperty>(ARoomVolume::StaticClass(), TEXT("RoomTag"));
	if (!TestNotNull(TEXT("Room box"), Box) || !TestNotNull(TEXT("Room tag property"), TagProperty)) return false;
	*TagProperty->ContainerPtrToValuePtr<FGameplayTag>(Room) = RoomTag;
	*TagProperty->ContainerPtrToValuePtr<FGameplayTag>(OtherRoom) = OtherTag;
	OtherRoom->SetActorLocation(FVector(10000, 0, 0));
	// 집계용 적을 기준 Shooter와 겹쳐 두면 모든 가림 Trace가 시작부터 적 캡슐에 막힌다.
	// 실제 전투 배치처럼 기준 위치를 비워 두고, 적은 각 방의 다른 위치에 둔다.
	Enemy->SetActorLocation(FVector(0, 400, 0));
	OtherEnemy->SetActorLocation(FVector(10000, 400, 0));
	Shooter->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
	Partner->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
	PlayerState->SetShooterCharacter(Shooter);
	PlayerState->SetPartnerCharacter(Partner);
	PlayerState->SetAcquiredSuit(true);
	GameState->PlayerArray.AddUnique(PlayerState);
	Combat->SetCombatDefinitionForTesting(Definition);
	TestTrue(TEXT("Room registers"), Combat->RegisterRoom(Room, RoomTag));
	Combat->RegisterPreplacedEnemy(Enemy);
	ARoomCombatBarrier* JoinBarrier = SpawnTestBarrier(World, RoomTag);
	if (!TestNotNull(TEXT("Forced join barrier"), JoinBarrier)) return false;
	JoinBarrier->SetActorLocation(FVector(0, 0, -10000));

	// 중심은 방 안이지만 합류 캡슐 전체를 수용할 수 없는 방으로 실제 탐색 실패를 만든다.
	Box->SetBoxExtent(FVector(20, 20, 20));
	const FVector OriginalPartnerLocation = Partner->GetActorLocation();
	TestFalse(TEXT("Unsafe nearby and missing fallback reject production join"),
		Combat->TryStartInitialDetectionForPlayers(RoomTag));
	TestEqual(TEXT("EQS acceptance keeps the room preparing until its result"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::Preparing);
	TestTrue(TEXT("Pending join still blocks enemy attack"), Combat->IsEnemyAttackBlocked(Enemy));
	TestFalse(TEXT("Pending join does not close the barrier"), JoinBarrier->IsBlocked());
	TestFalse(TEXT("Pending join grants no protection"), Partner->GetOutlierAbilitySystemComponent()
		->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	CompleteJoinQueries();
	TestEqual(TEXT("Failed join releases Preparing"), Combat->GetRoomState(RoomTag), ERoomCombatState::Dormant);
	TestFalse(TEXT("Failed join releases its reservation"), Combat->GetActiveCombatRoomTag().IsValid());
	TestFalse(TEXT("Failed join leaves barriers open"), Combat->IsExitBlocked(RoomTag));
	TestFalse(TEXT("Failed join releases the attack gate"), Combat->IsEnemyAttackBlocked(Enemy));
	TestEqual(TEXT("Failed join does not advance the Wave"), Combat->GetCurrentWaveIndex(RoomTag), 0);
	TestEqual(TEXT("Failed join does not commit a baseline"), Combat->GetWaveBaselineEnemyCount(RoomTag), INDEX_NONE);
	TestTrue(TEXT("Failed join never forces an unsafe teleport"), Partner->GetActorLocation().Equals(OriginalPartnerLocation));
	Box->SetBoxExtent(FVector(500, 500, 500));
	TestFalse(TEXT("A now-safe room cannot retry immediately"), Combat->TryStartInitialDetectionForPlayers(RoomTag));
	for (int32 TickIndex = 0; TickIndex < 5; ++TickIndex) World->Tick(LEVELTICK_All, 0.1f);
	TestFalse(TEXT("Detection inside the one-second interval is rejected"), Combat->TryStartInitialDetectionForPlayers(RoomTag));
	for (int32 TickIndex = 0; TickIndex < 6; ++TickIndex) World->Tick(LEVELTICK_All, 0.1f);
	TestEqual(TEXT("Time passing alone does not retry"), Combat->GetRoomState(RoomTag), ERoomCombatState::Dormant);
	TestFalse(TEXT("A new detection after the interval starts a pending join"),
		Combat->TryStartInitialDetectionForPlayers(RoomTag));
	CompleteJoinQueries();
	TestTrue(TEXT("Partner actually joined the room"), Room->ContainsWorldLocation(Partner->GetActorLocation()));
	TestEqual(TEXT("Successful retry enters combat"), Combat->GetRoomState(RoomTag), ERoomCombatState::Combat);

	// 같은 Room 등록 수명 안에서 시도만 교체해 이전 완료/취소가 새 시도를 건드리지 못함을 검증한다.
	Combat->ResetRuntimeCombatState();
	Combat->RegisterRoom(Room, RoomTag);
	Combat->RegisterPreplacedEnemy(Enemy);
	FRoomCombatPreparationContext First, Second, Repeated, Invalid;
	TestTrue(TEXT("Reset also removes the retry wait"), Combat->BeginInitialDetectionPreparation(RoomTag, Shooter, First));
	TestTrue(TEXT("First preparation cancels"), Combat->CancelInitialDetectionPreparation(First));
	TestFalse(TEXT("Begin API also enforces retry interval"), Combat->BeginInitialDetectionPreparation(RoomTag, Shooter, Second));
	RetrySeconds->Set(0.0f, ECVF_SetByCode);
	// 이미 기록된 대기 시각은 설정 변경으로 건너뛰지 않는다.
	for (int32 TickIndex = 0; TickIndex < 11; ++TickIndex) World->Tick(LEVELTICK_All, 0.1f);
	TestTrue(TEXT("Second preparation starts"), Combat->BeginInitialDetectionPreparation(RoomTag, Shooter, Second));
	TestTrue(TEXT("Retry gets a distinct attempt ID"), First.PreparationId != Second.PreparationId);
	TestTrue(TEXT("Repeated begin preserves its attempt"), Combat->BeginInitialDetectionPreparation(RoomTag, Partner, Repeated));
	TestEqual(TEXT("Repeated context uses the same attempt"), Repeated.PreparationId, Second.PreparationId);
	TestFalse(TEXT("Old completion cannot finish a newer attempt"), Combat->CompleteInitialDetectionPreparation(First));
	TestFalse(TEXT("Old cancellation cannot cancel a newer attempt"), Combat->CancelInitialDetectionPreparation(First));
	Invalid = Second;
	++Invalid.GameplayGeneration;
	TestFalse(TEXT("Wrong generation cannot cancel"), Combat->CancelInitialDetectionPreparation(Invalid));
	TestTrue(TEXT("New attempt still owns the reservation"), Combat->GetActiveCombatRoomTag() == RoomTag);
	TestTrue(TEXT("Second preparation cancels"), Combat->CancelInitialDetectionPreparation(Second));
	Combat->RegisterRoom(OtherRoom, OtherTag);
	Combat->RegisterPreplacedEnemy(OtherEnemy);
	FRoomCombatPreparationContext Other;
	TestTrue(TEXT("Other room can reserve after failure"), Combat->BeginInitialDetectionPreparation(OtherTag, Shooter, Other));
	TestTrue(TEXT("Other room starts combat"), Combat->CompleteInitialDetectionPreparation(Other));
	TestFalse(TEXT("Old cancellation cannot affect another room"), Combat->CancelInitialDetectionPreparation(Second));
	TestEqual(TEXT("Other combat reservation survives"), Combat->GetActiveCombatRoomTag(), OtherTag);

	Combat->ResetRuntimeCombatState();
	TestFalse(TEXT("Reset rejects old completion"), Combat->CompleteInitialDetectionPreparation(Other));
	TestFalse(TEXT("Reset rejects old cancellation"), Combat->CancelInitialDetectionPreparation(Other));
	Combat->RegisterRoom(Room, RoomTag);
	Combat->RegisterPreplacedEnemy(Enemy);
	TestTrue(TEXT("Fresh registration prepares"), Combat->BeginInitialDetectionPreparation(RoomTag, Shooter, First));
	Combat->UnregisterRoom(Room);
	Combat->RegisterRoom(Room, RoomTag);
	Combat->RegisterPreplacedEnemy(Enemy);
	TestTrue(TEXT("Reloaded room prepares"), Combat->BeginInitialDetectionPreparation(RoomTag, Shooter, Second));
	TestFalse(TEXT("Unloaded registration cannot complete"), Combat->CompleteInitialDetectionPreparation(First));
	TestFalse(TEXT("Unloaded registration cannot cancel"), Combat->CancelInitialDetectionPreparation(First));
	Combat->NotifyEnemyDefeated(Enemy);
	TestTrue(TEXT("Preparation can cancel after its last enemy dies"), Combat->CancelInitialDetectionPreparation(Second));
	TestTrue(TEXT("An already-detected empty phase can prepare again"), Combat->BeginInitialDetectionPreparation(RoomTag, Shooter, Repeated));
	TestEqual(TEXT("Cancellation does not record a stealth phase completion"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
	TestTrue(TEXT("Empty phase resumes only after join confirmation"), Combat->CompleteInitialDetectionPreparation(Repeated));
	TestEqual(TEXT("Reinforcements resume after confirmed join"), Combat->GetCurrentWaveIndex(RoomTag), 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FRoomCombatStartHoldTest,
	"Outlier.Room.StartHold",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatStartHoldTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Start hold world exists"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* GameInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GameInstance);
	GameInstance->Init();
	TestTrue(TEXT("Start hold world has authority"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());
	auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	ARoomVolume* TriggerRoom = World->SpawnActor<ARoomVolume>();
	AActor* Owner = World->SpawnActor<AActor>();
	AActor* OtherOwner = World->SpawnActor<AActor>();
	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	const FGameplayTag TriggerRoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.2")));
	AEnemyBase* Enemy = SpawnTestEnemy(World, RoomTag);
	if (!TestNotNull(TEXT("Combat subsystem"), Combat) || !TestNotNull(TEXT("Detection room"), Room)
		|| !TestNotNull(TEXT("Trigger room"), TriggerRoom) || !TestNotNull(TEXT("Owner"), Owner)
		|| !TestNotNull(TEXT("Other owner"), OtherOwner) || !TestNotNull(TEXT("Preplaced enemy"), Enemy))
	{
		CleanupWorld();
		return false;
	}
	const FGuid EarlyExecution = FGuid::NewGuid();
	TestTrue(TEXT("A safe arrival volume can be reserved before its combat definition exists"),
		Combat->AcquireRoomStartHold(TriggerRoomTag, EarlyExecution, Owner));
	TestFalse(TEXT("Another owner cannot steal an unregistered room reservation"),
		Combat->AcquireRoomStartHold(TriggerRoomTag, FGuid::NewGuid(), OtherOwner));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddSingleWaveDefinition(Definition, RoomTag);
	FRoomCombatPhaseDefinition& TriggerPhase = AddRoomDefinition(Definition, TriggerRoomTag)
		.CombatPhases.AddDefaulted_GetRef();
	TriggerPhase.StartPolicy = ERoomCombatPhaseStartPolicy::ExternalTrigger;
	TriggerPhase.DelayBeforeStartSeconds = 0.0f;
	FRoomCombatWaveDefinition& TriggerWave = TriggerPhase.Waves.AddDefaulted_GetRef();
	TriggerWave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
	TriggerWave.Enemies.AddDefaulted_GetRef().EnemyClass = AEnemyBase::StaticClass();
	Combat->SetCombatDefinitionForTesting(Definition);
	TestTrue(TEXT("Detection room registers"), Combat->RegisterRoom(Room, RoomTag));
	TestTrue(TEXT("Trigger room registers"), Combat->RegisterRoom(TriggerRoom, TriggerRoomTag));
	Combat->RegisterPreplacedEnemy(Enemy);
	FRoomCombatTriggerContext EarlyTrigger;
	TestFalse(TEXT("Late registration remains held before its first trigger"),
		Combat->CreateTriggerContext(Owner, TriggerRoomTag, FGameplayTag(), EarlyTrigger));
	Combat->ReleaseRoomStartHold(EarlyExecution);
	TestTrue(TEXT("Release recognizes the newly bound registration lifetime"),
		Combat->CreateTriggerContext(Owner, TriggerRoomTag, FGameplayTag(), EarlyTrigger));

	const FGuid Execution = FGuid::NewGuid();
	const FGuid OtherExecution = FGuid::NewGuid();
	TestFalse(TEXT("An invalid execution cannot reserve the room"),
		Combat->AcquireRoomStartHold(RoomTag, FGuid(), Owner));
	TestTrue(TEXT("An arrival reserves its room before teleport"),
		Combat->AcquireRoomStartHold(RoomTag, Execution, Owner));
	TestTrue(TEXT("Repeated acquisition by the same execution is idempotent"),
		Combat->AcquireRoomStartHold(RoomTag, Execution, Owner));
	TestFalse(TEXT("A competing execution cannot replace the reservation"),
		Combat->AcquireRoomStartHold(RoomTag, OtherExecution, Owner));
	TestFalse(TEXT("The execution id does not let another owner take the reservation"),
		Combat->AcquireRoomStartHold(RoomTag, Execution, OtherOwner));
	Combat->ReleaseRoomStartHold(OtherExecution);
	TestTrue(TEXT("A stale release leaves preplaced attacks blocked"), Combat->IsEnemyAttackBlocked(Enemy));
	FRoomCombatPreparationContext Preparation;
	TestFalse(TEXT("Detection preparation cannot bypass the arrival reservation"),
		Combat->BeginInitialDetectionPreparation(RoomTag, Owner, Preparation));
	TestFalse(TEXT("Direct combat start cannot bypass the arrival reservation"),
		Combat->NotifyRoomCombatStarted(RoomTag));
	TestEqual(TEXT("Blocked starts keep the room dormant"), Combat->GetRoomState(RoomTag), ERoomCombatState::Dormant);
	TestFalse(TEXT("A different room remains available"), Combat->IsExitBlocked(TriggerRoomTag));

	FRoomCombatTriggerContext Trigger;
	TestTrue(TEXT("A trigger context can exist before the reservation"),
		Combat->CreateTriggerContext(Owner, TriggerRoomTag, FGameplayTag(), Trigger));
	TestTrue(TEXT("The same execution may reserve its separate trigger room"),
		Combat->AcquireRoomStartHold(TriggerRoomTag, Execution, Owner));
	FRoomCombatTriggerContext BlockedTrigger;
	TestFalse(TEXT("A reserved room cannot issue a new trigger context"),
		Combat->CreateTriggerContext(Owner, TriggerRoomTag, FGameplayTag(), BlockedTrigger));
	TestFalse(TEXT("A context captured before arrival cannot start combat during arrival"),
		Combat->StartTriggeredSequence(Owner, Trigger));
	TestFalse(TEXT("A delayed spawn request cannot bypass the reservation"),
		Combat->StartTriggeredSequenceWithSpawnDelay(Owner, Trigger, 0.25f));
	TestEqual(TEXT("No wave is queued while the room is held"), Combat->GetPendingSpawnCount(TriggerRoomTag), 0);

	Combat->ReleaseRoomStartHold(Execution);
	TestFalse(TEXT("Matching release opens the preplaced attack gate"), Combat->IsEnemyAttackBlocked(Enemy));
	TestTrue(TEXT("Matching release makes external triggers available again"),
		Combat->CreateTriggerContext(Owner, TriggerRoomTag, FGameplayTag(), BlockedTrigger));
	TestTrue(TEXT("A new execution can reserve after release"),
		Combat->AcquireRoomStartHold(RoomTag, OtherExecution, OtherOwner));
	Combat->ReleaseRoomStartHold(Execution);
	TestTrue(TEXT("A late old release cannot open the new execution's attack gate"),
		Combat->IsEnemyAttackBlocked(Enemy));

	Combat->UnregisterRoom(Room);
	TestTrue(TEXT("The same tag can register with a new room lifetime"), Combat->RegisterRoom(Room, RoomTag));
	Combat->RegisterPreplacedEnemy(Enemy);
	TestTrue(TEXT("Unregister removes the old lifetime's reservation"),
		Combat->AcquireRoomStartHold(RoomTag, Execution, Owner));
	Combat->ResetRuntimeCombatState();
	TestTrue(TEXT("The room can register after reset"), Combat->RegisterRoom(Room, RoomTag));
	Combat->RegisterPreplacedEnemy(Enemy);
	TestTrue(TEXT("Reset removes all execution reservations"),
		Combat->AcquireRoomStartHold(RoomTag, OtherExecution, OtherOwner));
	Combat->ReleaseRoomStartHold(OtherExecution);
	TestTrue(TEXT("Normal direct detection start works after cleanup"), Combat->NotifyRoomCombatStarted(RoomTag));
	TestFalse(TEXT("A reservation cannot pause combat which already started"),
		Combat->AcquireRoomStartHold(RoomTag, Execution, Owner));
	Combat->UnregisterRoom(TriggerRoom);
	TestTrue(TEXT("An unregistered safe room accepts an arrival hold"),
		Combat->AcquireRoomStartHold(TriggerRoomTag, Execution, Owner));
	Combat->ReleaseRoomStartHold(Execution);
	TestTrue(TEXT("Releasing a never-registered hold allows another arrival"),
		Combat->AcquireRoomStartHold(TriggerRoomTag, OtherExecution, OtherOwner));
	CleanupWorld();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRoomCombatAlliedEnemyTest,
	"Outlier.Room.AlliedEnemyProgress",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FRoomCombatAlliedEnemyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false,
		MakeUniqueObjectName(nullptr, UWorld::StaticClass(), TEXT("AlliedEnemyTest")));
	if (!TestNotNull(TEXT("World"), World)) return false;
	World->AddToRoot();
	Context.SetCurrentWorld(World);
	UGameInstance* GI = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(GI);
	GI->Init();
	World->InitializeActorsForPlay(FURL());
	ON_SCOPE_EXIT
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GI->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	const FGameplayTag Tag = FGameplayTag::RequestGameplayTag(TEXT("Room.Level01.1"));
	const FGameplayTag StealthTag = FGameplayTag::RequestGameplayTag(TEXT("Room.Level01.2"));
	const FGameplayTag PoolTag = FGameplayTag::RequestGameplayTag(TEXT("Room.Level01.3"));
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	AddSingleWaveDefinition(Definition, Tag);
	AddSingleWaveDefinition(Definition, StealthTag);
	AddSpawnWaveDefinition(Definition, PoolTag, 1);
	Combat->SetCombatDefinitionForTesting(Definition);
	ARoomVolume* Room = World->SpawnActor<ARoomVolume>();
	AEnemyBase* First = SpawnTestEnemy(World, Tag);
	AEnemyBase* Last = SpawnTestEnemy(World, Tag);
	if (!TestNotNull(TEXT("Room"), Room) || !TestNotNull(TEXT("First"), First)
		|| !TestNotNull(TEXT("Last"), Last)) return false;
	TestTrue(TEXT("Register Room"), Combat->RegisterRoom(Room, Tag));
	Combat->RegisterPreplacedEnemy(First);
	Combat->RegisterPreplacedEnemy(Last);
	TestTrue(TEXT("Start combat"), Combat->NotifyRoomCombatStarted(Tag));
	Combat->NotifyEnemyAllied(First);
	TestEqual(TEXT("An unsuccessful hack cannot remove an enemy"), Combat->GetAliveEnemyCount(Tag), 2);
	First->SetEnemyPossessed(true);
	Combat->NotifyEnemyAllied(First);
	TestEqual(TEXT("A committed ally leaves the hostile count"), Combat->GetAliveEnemyCount(Tag), 1);
	Combat->RegisterPreplacedEnemy(First);
	TestEqual(TEXT("Repeated registration does not count an ally again"), Combat->GetAliveEnemyCount(Tag), 1);
	TestFalse(TEXT("Alliance does not kill"), First->IsDead());
	Combat->NotifyEnemyAllied(First);
	Combat->NotifyEnemyDefeated(First);
	TestEqual(TEXT("Duplicate notification and later death cannot remove another enemy"),
		Combat->GetAliveEnemyCount(Tag), 1);
	TestEqual(TEXT("A remaining hostile keeps combat active"), Combat->GetRoomState(Tag), ERoomCombatState::Combat);
	Last->SetEnemyPossessed(true);
	Combat->NotifyEnemyAllied(Last);
	TestEqual(TEXT("Last ally clears the hostile count"), Combat->GetAliveEnemyCount(Tag), 0);
	TestEqual(TEXT("Last ally completes the Room without waiting for death"),
		Combat->GetRoomState(Tag), ERoomCombatState::Cleared);
	Combat->NotifyEnemyDefeated(Last);
	TestEqual(TEXT("Later death keeps the completed state"), Combat->GetRoomState(Tag), ERoomCombatState::Cleared);
	ARoomVolume* StealthRoom = World->SpawnActor<ARoomVolume>();
	AEnemyBase* StealthEnemy = SpawnTestEnemy(World, StealthTag);
	if (!TestNotNull(TEXT("Stealth Room"), StealthRoom) || !TestNotNull(TEXT("Stealth Enemy"), StealthEnemy)) return false;
	TestTrue(TEXT("Register stealth Room"), Combat->RegisterRoom(StealthRoom, StealthTag));
	Combat->RegisterPreplacedEnemy(StealthEnemy);
	TestEqual(TEXT("Undetected Room starts dormant"), Combat->GetRoomState(StealthTag), ERoomCombatState::Dormant);
	StealthEnemy->SetEnemyPossessed(true);
	Combat->NotifyEnemyAllied(StealthEnemy);
	TestEqual(TEXT("Last stealth ally completes the current phase"), Combat->GetRoomState(StealthTag), ERoomCombatState::Cleared);
	Combat->NotifyEnemyDefeated(StealthEnemy);
	TestEqual(TEXT("Stealth ally death cannot repeat completion"), Combat->GetRoomState(StealthTag), ERoomCombatState::Cleared);
	UEnemyPoolSubsystem* Pool = World->GetSubsystem<UEnemyPoolSubsystem>();
	UEnemyPoolDefinition* PoolDefinition = NewObject<UEnemyPoolDefinition>(World);
	FEnemyPoolEntry& PoolEntry = PoolDefinition->Entries.AddDefaulted_GetRef();
	PoolEntry.EnemyClass = AEnemyBase::StaticClass();
	PoolEntry.PrewarmCount = 1;
	PoolEntry.MaxCount = 1;
	TestTrue(TEXT("Prewarm ally cleanup pool"), Pool->PrewarmPool(PoolDefinition));
	ARoomVolume* PoolRoom = World->SpawnActor<ARoomVolume>();
	ARoomCombatSpawnPoint* Point = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(5000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Pool Room"), PoolRoom) || !TestNotNull(TEXT("SpawnPoint"), Point)) return false;
	TestTrue(TEXT("Register pool Room"), Combat->RegisterRoom(PoolRoom, PoolTag));
	AEnemyBase* PoolPreplaced = SpawnTestEnemy(World, PoolTag);
	if (!TestNotNull(TEXT("Pool preplaced Enemy"), PoolPreplaced)) return false;
	Combat->RegisterPreplacedEnemy(PoolPreplaced);
	TestTrue(TEXT("Register pool SpawnPoint"), Combat->RegisterSpawnPoint(Point, PoolTag, FGameplayTagContainer(), FGameplayTag()));
	TestTrue(TEXT("Start pool Room"), Combat->NotifyRoomCombatStarted(PoolTag));
	TestTrue(TEXT("Start pool Wave"), Combat->StartWaveSpawning(PoolTag, 0, 1));
	AEnemyBase* Leased = nullptr;
	for (TActorIterator<AEnemyBase> It(World); It; ++It)
	{
		if (It->IsPoolManaged() && It->GetDefaultRoomTag() == PoolTag) Leased = *It;
	}
	if (!TestNotNull(TEXT("Leased Enemy"), Leased)) return false;
	if (Leased->GetEnemyPoolState() == EEnemyPoolState::SpawnPresentation)
	{
		Leased->CompletePoolSpawnPresentation(Leased->GetPoolGameplayGeneration(), Leased->GetPoolLeaseSerial());
	}
	if (!TestEqual(TEXT("The leased ally candidate is active"),
		Leased->GetEnemyPoolState(), EEnemyPoolState::CombatActive)) return false;
	Combat->NotifyEnemyDefeated(PoolPreplaced);
	Leased->SetEnemyPossessed(true);
	Combat->NotifyEnemyAllied(Leased);
	TestEqual(TEXT("Pool ally is excluded"), Combat->GetAliveEnemyCount(PoolTag), 0);
	Combat->UnregisterRoom(PoolRoom);
	TestEqual(TEXT("Room unregister still returns its allied lease"), Leased->GetEnemyPoolState(), EEnemyPoolState::Idle);
	return true;
}

#endif
