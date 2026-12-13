#if WITH_DEV_AUTOMATION_TESTS

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Curves/CurveFloat.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Enemy/EnemyBase.h"
#include "Enemy/EnemyPoolDefinition.h"
#include "Enemy/EnemyPoolSubsystem.h"
#include "GameFramework/PlayerController.h"
#include "Interaction/InteractableDoor.h"
#include "Misc/AutomationTest.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "Network/OutlierArenaSubsystem.h"
#include "OutlierArenaSettings.h"
#include "OutlierPlayerState.h"
#include "Interaction/Level1SuitUpgradeDoor.h"
#include "Room/RoomTagComponent.h"
#include "Room/RoomCombatDefinition.h"
#include "Room/RoomCombatSpawnPoint.h"
#include "Room/RoomCombatSubsystem.h"
#include "Room/RoomVolume.h"
#include "Save/OutlierSaveSubSystem.h"
#include "Save/OutlierCheckpoint.h"
#include "Shooter/ShooterCharacter.h"
#include "TimerManager.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FLevel1SuitUpgradeDoorTest,
	"Outlier.Interaction.Level1SuitUpgradeDoor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLevel1SuitUpgradeDoorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	// 이 검사는 문/Room 복원만 격리한다. 실제 스트리밍 예약/확정은 Arena 전환 자동화가 담당한다.
	const auto AdvanceTestGeneration = [](UWorld* TestWorld)
	{
		return ++TestWorld->GetSubsystem<UOutlierArenaSubsystem>()->GameplayGeneration;
	};
	const FName WorldName = MakeUniqueObjectName(
		nullptr, UWorld::StaticClass(), NAME_None, EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Level 1 door test world is created"), World))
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
	const auto CleanupWorld = [World, GameInstance]()
	{
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		GameInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	};
	const auto BeginActor = [](AActor* Actor)
	{
		if (Actor && !Actor->HasActorBegunPlay())
		{
			Actor->DispatchBeginPlay();
		}
	};

	const FGameplayTag RoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01")));
	const FGameplayTag EntryRoomTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Room.Level01.1")));
	URoomCombatSubsystem* Combat = World->GetSubsystem<URoomCombatSubsystem>();
	URoomCombatDefinition* Definition = NewObject<URoomCombatDefinition>(World);
	FRoomCombatRoomDefinition& RoomDefinition = Definition->RoomDefinitions.AddDefaulted_GetRef();
	RoomDefinition.RoomTag = RoomTag;
	FRoomCombatPhaseDefinition& Phase = RoomDefinition.CombatPhases.AddDefaulted_GetRef();
	Phase.StartPolicy = ERoomCombatPhaseStartPolicy::ExternalTrigger;
	Phase.ExpectedStartSpawnPointCount = 2;
	FRoomCombatWaveDefinition& Wave = Phase.Waves.AddDefaulted_GetRef();
	Wave.SpawnMode = ERoomCombatWaveSpawnMode::SpawnFromObjects;
	Wave.RequiredSpawnPointTag = RoomTag;
	Wave.Enemies.AddDefaulted_GetRef().EnemyClass = AEnemyBase::StaticClass();
	Combat->SetCombatDefinitionForTesting(Definition);
	int32 CombatStartCount = 0;
	Combat->CombatEventObserverForTesting = [&CombatStartCount](
		FGameplayTag, ERoomCombatEvent Event, int32)
	{
		if (Event == ERoomCombatEvent::SequenceStarted)
		{
			++CombatStartCount;
		}
	};
	const TStrongObjectPtr<UEnemyPoolDefinition> PoolDefinition(NewObject<UEnemyPoolDefinition>(World));
	FEnemyPoolEntry& PoolEntry = PoolDefinition->Entries.AddDefaulted_GetRef();
	PoolEntry.EnemyClass = AEnemyBase::StaticClass();
	PoolEntry.PrewarmCount = 1;
	PoolEntry.MaxCount = 1;
	TGuardValue<TSoftObjectPtr<UEnemyPoolDefinition>> ScopedPoolDefinition(
		GetMutableDefault<UOutlierArenaSettings>()->EnemyPoolDefinition, TSoftObjectPtr<UEnemyPoolDefinition>(PoolDefinition.Get()));
	UEnemyPoolSubsystem* Pool = World->GetSubsystem<UEnemyPoolSubsystem>();
	TestTrue(TEXT("First Wave Enemy pool is ready"), Pool->PrewarmPool(PoolDefinition.Get()));
	ARoomVolume* Room = World->SpawnActorDeferred<ARoomVolume>(
		ARoomVolume::StaticClass(), FTransform::Identity);
	UCurveFloat* Curve = NewObject<UCurveFloat>(GetTransientPackage());
	Curve->FloatCurve.AddKey(0.0f, 0.0f);
	Curve->FloatCurve.AddKey(1.0f, 1.0f);
	if (!TestNotNull(TEXT("Room is spawned"), Room))
	{
		CleanupWorld();
		return false;
	}
	if (FStructProperty* RoomTagProperty = FindFProperty<FStructProperty>(
		ARoomVolume::StaticClass(), TEXT("RoomTag")))
	{
		*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(Room) = EntryRoomTag;
	}
	CastChecked<UBoxComponent>(Room->GetRootComponent())->SetBoxExtent(FVector(500.0f));
	Room->FinishSpawning(FTransform::Identity);
	BeginActor(Room);
	// 입장 Volume은 전투 Definition에 등록하지 않는다. 전투 Volume은 별도 태그와 위치를 가진다.
	ARoomVolume* CombatRoom = World->SpawnActorDeferred<ARoomVolume>(
		ARoomVolume::StaticClass(), FTransform(FVector(3000.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Combat Room is spawned"), CombatRoom))
	{
		CleanupWorld();
		return false;
	}
	if (FStructProperty* RoomTagProperty = FindFProperty<FStructProperty>(
		ARoomVolume::StaticClass(), TEXT("RoomTag")))
	{
		*RoomTagProperty->ContainerPtrToValuePtr<FGameplayTag>(CombatRoom) = RoomTag;
	}
	CastChecked<UBoxComponent>(CombatRoom->GetRootComponent())->SetBoxExtent(FVector(500.0f));
	CombatRoom->FinishSpawning(FTransform(FVector(3000.0f, 0.0f, 0.0f)));
	BeginActor(CombatRoom);
	TestEqual(TEXT("ExternalTrigger room waits for the door"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
	AOutlierCheckpoint* Checkpoint = World->SpawnActorDeferred<AOutlierCheckpoint>(
		AOutlierCheckpoint::StaticClass(), FTransform(FVector(1500.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Entrance checkpoint is spawned"), Checkpoint))
	{
		CleanupWorld();
		return false;
	}
	if (FNameProperty* IdProperty = FindFProperty<FNameProperty>(
		AOutlierCheckpoint::StaticClass(), TEXT("CheckpointId")))
	{
		*IdProperty->ContainerPtrToValuePtr<FName>(Checkpoint) = TEXT("Test.Level1.Entrance");
	}
	Checkpoint->FinishSpawning(FTransform(FVector(1500.0f, 0.0f, 0.0f)));
	BeginActor(Checkpoint);
	ALevel1SuitUpgradeDoor* Door = World->SpawnActorDeferred<ALevel1SuitUpgradeDoor>(
		ALevel1SuitUpgradeDoor::StaticClass(), FTransform::Identity);
	if (!TestNotNull(TEXT("Level 1 door is spawned"), Door))
	{
		CleanupWorld();
		return false;
	}
	Door->DoorCurve = Curve;
	Door->DoorId = TEXT("Test.Level1Door.Door");
	Door->TargetRoomVolume = Room;
	Door->CombatRoomVolume = CombatRoom;
	Door->EntranceCheckpoint = Checkpoint;
	Door->FinishSpawning(FTransform::Identity);
	BeginActor(Door);
	// 이 테스트에는 서버 GameMode와 디스크 저장이 없으므로 저장 성공 경계를 직접 설정한다.
	const auto SupplyUpgradeSave = [Door]()
	{
		Door->bUpgradeSaveCommitted = true;
	};
	const auto AdvanceDelay = [World](float Seconds)
	{
		++GFrameCounter;
		World->GetTimerManager().Tick(0.0f);
		++GFrameCounter;
		World->GetTimerManager().Tick(Seconds);
	};
	TestFalse(TEXT("Level 1 door starts closed without a motion"), Door->IsDoorOpen());
	int32 OpenedCount = 0;
	Door->OnLevel1DoorOpened.AddLambda([&OpenedCount](AActor*, uint32) { ++OpenedCount; });

	AOutlierPlayerState* ShooterPS = World->SpawnActor<AOutlierPlayerState>();
	AOutlierPlayerState* PartnerPS = World->SpawnActor<AOutlierPlayerState>();
	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass
		? World->SpawnActor<AShooterCharacter>(
			ShooterClass, FTransform(FVector(1000.0f, 0.0f, 0.0f)))
		: nullptr;
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(), FTransform(FVector(1100.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Shooter Blueprint class"), ShooterClass)
		|| !TestNotNull(TEXT("Shooter state"), ShooterPS)
		|| !TestNotNull(TEXT("Partner state"), PartnerPS)
		|| !TestNotNull(TEXT("Shooter character"), Shooter)
		|| !TestNotNull(TEXT("Partner character"), Partner))
	{
		CleanupWorld();
		return false;
	}
	ShooterPS->SetPairId(1);
	PartnerPS->SetPairId(1);
	ShooterPS->SetPlayerRole(EOutlierPlayerRole::Shooter);
	PartnerPS->SetPlayerRole(EOutlierPlayerRole::Partner);
	ShooterPS->SetShooterCharacter(Shooter);
	PartnerPS->SetPartnerCharacter(Partner);
	Shooter->GetRoomTagComp()->AssignDefaultRoomTag(EntryRoomTag);
	Partner->GetRoomTagComp()->AssignDefaultRoomTag(EntryRoomTag);
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	TestFalse(TEXT("Room tag alone keeps the default door closed"), Door->IsDoorOpen());
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	TestFalse(TEXT("One player inside keeps the default door closed"), Door->IsDoorOpen());
	Shooter->SetActorLocation(FVector(1000.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, false);
	Partner->SetActorLocation(FVector(200.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Partner, true);
	TestFalse(TEXT("Incomplete pair entry keeps the default door closed"), Door->IsDoorOpen());
	// 캡슐 오버랩은 원점이 Box 경계(500) 안으로 들어오기 전에 발생할 수 있다.
	Shooter->SetActorLocation(FVector(550.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	TestFalse(TEXT("Capsule overlap alone does not complete entry"), Door->bEntrySealed);
	Shooter->SetActorLocation(FVector(0.0f, 0.0f, 450.0f));
	World->Tick(LEVELTICK_All, 0.11f);
	TestFalse(TEXT("Capsule crossing the Room ceiling does not complete entry"), Door->bEntrySealed);
	Shooter->SetActorLocation(FVector(480.0f, 0.0f, 0.0f));
	World->Tick(LEVELTICK_All, 0.11f);
	TestFalse(TEXT("Capsule still crossing the Room boundary does not complete entry"), Door->bEntrySealed);
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	// 단순 Automation 월드의 반복 Tick은 GFrameCounter를 올리지 않아 타이머를 재실행하지 않는다.
	// 위치가 완전히 들어온 뒤 입장 이벤트를 보내 동일한 서버 입장 판정을 확인한다.
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	TestFalse(TEXT("Entry event starts closing after both capsules fully enter"), Door->IsDoorOpen());
	TestTrue(TEXT("Default closed door completes the close gate without animation"), Door->bCloseFinished);
	TestFalse(TEXT("Default closed door needs no closing Tick"), Door->IsActorTickEnabled());
	Shooter->SetActorLocation(FVector(1000.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, false);
	TestTrue(TEXT("Leaving during close cancels the entry and reopens"), Door->IsDoorOpen());
	// 이후 기존 개방 시작 및 안전 재진입 회귀 검증은 명시적으로 열린 초기 상태를 사용한다.
	Door->bInitiallyOpen = true;
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	TestFalse(TEXT("Both players reentering starts a fresh close"), Door->IsDoorOpen());
	Room->OnRoomActorOverlapChanged.Broadcast(Partner, true);

	const uint32 Generation = World->GetSubsystem<UOutlierArenaSubsystem>()->GetGameplayGeneration();
	SupplyUpgradeSave();
	ShooterPS->SetAcquiredSuit(true);
	PartnerPS->SetAcquiredSuit(true);
	ShooterPS->ReportStatAllocatorUIOpened(Generation);
	ShooterPS->ReportStatAllocatorUIClosed(Generation);
	TestFalse(TEXT("One completed UI does not reopen"), Door->IsDoorOpen());
	PartnerPS->ReportStatAllocatorUIOpened(Generation);
	PartnerPS->ReportStatAllocatorUIClosed(Generation);
	TestTrue(TEXT("Shooter UI completion is recorded"),
		ShooterPS->IsStatAllocatorUICompletedForGeneration(Generation));
	TestTrue(TEXT("Partner UI completion is recorded"),
		PartnerPS->IsStatAllocatorUICompletedForGeneration(Generation));
	TestFalse(TEXT("Both UIs wait for close animation"), Door->IsDoorOpen());
	TestEqual(TEXT("Opening has not completed"), OpenedCount, 0);
	TestTrue(TEXT("Door ticks while closing"), Door->IsActorTickEnabled());
	Partner->SetActorLocation(FVector(1000.0f, 0.0f, 0.0f));
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestTrue(TEXT("Close completion rechecks location even without an overlap event"), Door->IsDoorOpen());
	TestEqual(TEXT("Cancelled close does not broadcast opening"), OpenedCount, 0);
	Partner->SetActorLocation(FVector(200.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Partner, true);
	TestFalse(TEXT("Reentry closes the door after a missed overlap"), Door->IsDoorOpen());
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestTrue(TEXT("Door reopens after close animation"), Door->IsDoorOpen());
	TestEqual(TEXT("Opening request is not completion"), OpenedCount, 0);
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestEqual(TEXT("Server opening completes once"), OpenedCount, 1);
	if (FBoolProperty* ActiveProperty = FindFProperty<FBoolProperty>(
		AOutlierCheckpoint::StaticClass(), TEXT("bActivationConditionSatisfied")))
	{
		TestTrue(TEXT("Entrance checkpoint is available independently of opening"),
			ActiveProperty->GetPropertyValue_InContainer(Checkpoint));
	}
	TestEqual(TEXT("Door waits for the configured SpawnPoint roster"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
	ARoomCombatSpawnPoint* FirstPoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(300.0f, 0.0f, 0.0f)));
	ARoomCombatSpawnPoint* SecondPoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(-300.0f, 0.0f, 0.0f)));
	ARoomCombatSpawnPoint* ThirdPoint = World->SpawnActor<ARoomCombatSpawnPoint>(
		ARoomCombatSpawnPoint::StaticClass(), FTransform(FVector(0.0f, 300.0f, 0.0f)));
	if (!TestNotNull(TEXT("First SpawnPoint"), FirstPoint)
		|| !TestNotNull(TEXT("Second SpawnPoint"), SecondPoint)
		|| !TestNotNull(TEXT("Third SpawnPoint"), ThirdPoint))
	{
		CleanupWorld();
		return false;
	}
	TestTrue(TEXT("Unmatched SpawnPoint registers"), Combat->RegisterSpawnPoint(
		FirstPoint, RoomTag, FGameplayTagContainer(), FGameplayTag()));
	TestEqual(TEXT("An untagged point does not count toward the roster"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
	FGameplayTagContainer MatchingTags;
	MatchingTags.AddTag(RoomTag);
	TestTrue(TEXT("First matching SpawnPoint registers"), Combat->RegisterSpawnPoint(
		SecondPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestEqual(TEXT("One of two matching points cannot start combat"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);
	TestTrue(TEXT("Second matching SpawnPoint registers"), Combat->RegisterSpawnPoint(
		ThirdPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestTrue(TEXT("Ready roster blocks exits immediately after the door opens"), Combat->IsExitBlocked(RoomTag));
	TestEqual(TEXT("Ready roster does not spawn immediately"), Combat->GetAliveEnemyCount(RoomTag), 0);
	if (FBoolProperty* CommittedProperty = FindFProperty<FBoolProperty>(
		AOutlierCheckpoint::StaticClass(), TEXT("bCheckpointCommitted")))
	{
		CommittedProperty->SetPropertyValue_InContainer(Checkpoint, true);
	}
	Checkpoint->OnCheckpointCommitted.Broadcast(Checkpoint);
	TestEqual(TEXT("Arrival save does not replay sequence start"), CombatStartCount, 1);
	AdvanceDelay(2.99f);
	TestEqual(TEXT("Enemy spawning waits for the full three seconds"), Combat->GetAliveEnemyCount(RoomTag), 0);
	AdvanceDelay(0.02f);
	TestEqual(TEXT("Successful upgrade save reserves combat before delayed spawning"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::Combat);
	TestEqual(TEXT("The first wave spawns its pooled enemy after the delay"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 1);
	TestEqual(TEXT("Door starts the sequence once"), CombatStartCount, 1);
	UOutlierSaveSubSystem* Save = GameInstance->GetSubsystem<UOutlierSaveSubSystem>();
	TestTrue(TEXT("Open door progress is recorded for restore"),
		Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, Door->DoorId));
	Door->OnDoorMotionFinished.Broadcast(Door, true);
	TestEqual(TEXT("Duplicate completion is ignored"), OpenedCount, 1);
	TestEqual(TEXT("Duplicate completion does not restart combat"), CombatStartCount, 1);
	const uint32 NextGeneration = AdvanceTestGeneration(World);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReloadStarted.Broadcast(NextGeneration);
	Door->OnDoorMotionFinished.Broadcast(Door, true);
	TestEqual(TEXT("Old door completion does not advance a new generation"), OpenedCount, 1);
	TestEqual(TEXT("Old door completion does not restart combat"), CombatStartCount, 1);
	TestTrue(TEXT("The persistent door still has its saved open state"), Door->IsDoorOpen());
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(Generation);
	TestEqual(TEXT("Old ready signal cannot restore the new generation"), CombatStartCount, 1);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(NextGeneration);
	TestTrue(TEXT("Restored open door does not replay its animation"), Door->IsDoorOpen());
	TestEqual(TEXT("Restore does not emit another opening completion"), OpenedCount, 1);
	TestEqual(TEXT("Restored door waits for its Room"), CombatStartCount, 1);
	TestTrue(TEXT("Reloaded Room registers"), Combat->RegisterRoom(CombatRoom, RoomTag));
	TestEqual(TEXT("Restored door waits for its SpawnPoints"), CombatStartCount, 1);
	TestTrue(TEXT("Reloaded first matching point registers"), Combat->RegisterSpawnPoint(
		SecondPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestEqual(TEXT("One restored point is not enough"), CombatStartCount, 1);
	TestTrue(TEXT("Reloaded second matching point registers"), Combat->RegisterSpawnPoint(
		ThirdPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestTrue(TEXT("Restored sequence blocks exits before delayed spawning"), Combat->IsExitBlocked(RoomTag));
	AdvanceDelay(3.01f);
	TestEqual(TEXT("Restored open door resumes combat once"), CombatStartCount, 2);
	TestEqual(TEXT("The restored wave spawns from the reconfigured pool"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 1);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(NextGeneration);
	TestEqual(TEXT("Duplicate ready signal does not restart combat"), CombatStartCount, 2);

	TestTrue(TEXT("The encounter completion is recorded"),
		Save->RecordCompletedEncounter(RoomTag.GetTagName()));
	const uint32 ClearedGeneration = AdvanceTestGeneration(World);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReloadStarted.Broadcast(ClearedGeneration);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(ClearedGeneration);
	TestTrue(TEXT("Cleared encounter keeps the door open"), Door->IsDoorOpen());
	TestTrue(TEXT("Cleared Room registers"), Combat->RegisterRoom(CombatRoom, RoomTag));
	TestEqual(TEXT("Completed encounter does not respawn Wave 1"), CombatStartCount, 2);
	TestEqual(TEXT("Completed Room restores as cleared"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::Cleared);

	// 초기 스냅샷에는 이 문의 개방·전투 완료 기록이 없다. 페어를 밖으로 옮겨 초기 상태를 확인한다.
	Shooter->SetActorLocation(FVector(1000.0f, 0.0f, 0.0f));
	Partner->SetActorLocation(FVector(1100.0f, 0.0f, 0.0f));
	Save->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
	Save->ResetRuntimeCheckpointState();
	ShooterPS->SetAcquiredSuit(false);
	PartnerPS->SetAcquiredSuit(false);
	if (FBoolProperty* CommittedProperty = FindFProperty<FBoolProperty>(
		AOutlierCheckpoint::StaticClass(), TEXT("bCheckpointCommitted")))
	{
		CommittedProperty->SetPropertyValue_InContainer(Checkpoint, false);
	}
	const uint32 InitialGeneration = AdvanceTestGeneration(World);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReloadStarted.Broadcast(InitialGeneration);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(InitialGeneration);
	TestTrue(TEXT("Initial snapshot restores the open entrance"), Door->IsDoorOpen());
	TestEqual(TEXT("Initial snapshot does not start combat"), CombatStartCount, 2);
	TestTrue(TEXT("Initial Room registers"), Combat->RegisterRoom(CombatRoom, RoomTag));
	TestEqual(TEXT("Initial Room waits for its external trigger"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);

	FOutlierCheckpointSnapshot BeforeEntrance;
	BeforeEntrance.CheckpointId = TEXT("Test.BeforeLevel1Entrance");
	BeforeEntrance.SuitSnapshot.bAcquired = true;
	TestTrue(TEXT("A pre-entrance checkpoint can be selected"),
		Save->CommitCheckpointSnapshotForTesting(BeforeEntrance));
	ShooterPS->SetAcquiredSuit(true);
	PartnerPS->SetAcquiredSuit(true);
	const uint32 SuitGeneration = AdvanceTestGeneration(World);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReloadStarted.Broadcast(SuitGeneration);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(SuitGeneration);
	TestTrue(TEXT("Suit ownership alone does not seal the restored entrance"), Door->IsDoorOpen());
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	Partner->SetActorLocation(FVector(200.0f, 0.0f, 0.0f));
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	Room->OnRoomActorOverlapChanged.Broadcast(Partner, true);
	TestFalse(TEXT("Both suited players entering after a pre-entrance checkpoint close the door"),
		Door->IsDoorOpen());

	// 안전 거절은 봉쇄 성공이 아니다. Level 1은 페어가 방 안에 있으면
	// 안전 범위가 비고 개방 모션이 끝난 뒤 기존 입장 타이머로 다시 닫는다.
	APlayerController* SafetyController = World->SpawnActor<APlayerController>();
	if (!TestNotNull(TEXT("Safety fixture controller exists"), SafetyController))
	{
		CleanupWorld();
		return false;
	}
	Shooter->GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	SafetyController->Possess(Shooter);
	Door->SafetyRegionLeft->SetRelativeLocation(Shooter->GetActorLocation());
	Door->SafetyRegionLeft->SetBoxExtent(FVector(40.0f));
	FPhysScene* SafetyPhysicsScene = World->GetPhysicsScene();
	if (!TestNotNull(TEXT("Entry safety fixture has a physics scene"), SafetyPhysicsScene))
	{
		CleanupWorld();
		return false;
	}
	// 프레임 없는 테스트 World에서는 물리 등록을 직접 반영한다. 실제 보호 대상이
	// 감지되는 전제부터 확인한 뒤, 닫기 거절과 진행 대기를 검증한다.
	SafetyPhysicsScene->ProcessDeferredCreatePhysicsState();
	SafetyPhysicsScene->Flush();
	if (!TestTrue(TEXT("Entry safety fixture is player controlled"),
		Shooter->GetController() == SafetyController && SafetyController->GetPawn() == Shooter)
		|| !TestTrue(TEXT("Entry safety fixture is physically detected"), Door->HasBlockingPlayer()))
	{
		CleanupWorld();
		return false;
	}
	Save->RestoreCurrentWorldProgress(FOutlierWorldProgressSnapshot());
	Save->ResetRuntimeCheckpointState();
	const uint32 SafetyGeneration = AdvanceTestGeneration(World);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReloadStarted.Broadcast(SafetyGeneration);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(SafetyGeneration);
	TestTrue(TEXT("Safety rejection retains the open entrance"), Door->IsDoorOpen());
	TestFalse(TEXT("Safety rejection does not record door progression"),
		Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, Door->DoorId));
	const int32 OpenedBeforeSafety = OpenedCount;
	const int32 CombatBeforeSafety = CombatStartCount;
	AdvanceDelay(0.11f);
	TestTrue(TEXT("An occupied entrance stays open while waiting for safety clearance"), Door->IsDoorOpen());
	TestFalse(TEXT("A blocked close does not start door motion"), Door->IsActorTickEnabled());
	TestEqual(TEXT("A blocked close does not complete opening"), OpenedCount, OpenedBeforeSafety);
	TestEqual(TEXT("A blocked close does not begin combat"), CombatStartCount, CombatBeforeSafety);

	// Level 1 retries its entry gate while the pair remains inside. Generic doors
	// still require a new close request; this child owns the entry recheck timer.
	Shooter->SetActorLocation(FVector(350.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	TestFalse(TEXT("Player has cleared the safety region"), Door->HasBlockingPlayer());
	AdvanceDelay(0.11f);
	TestFalse(TEXT("Safety clearance retries the Level 1 close without a new overlap"), Door->IsDoorOpen());
	TestTrue(TEXT("The retried close starts door motion"), Door->IsActorTickEnabled());
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	ShooterPS->OnPlayerCharactersChanged.Broadcast(ShooterPS);
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestFalse(TEXT("A retried close still waits for paired UI completion"), Door->IsDoorOpen());
	TestFalse(TEXT("Completed close stops motion while waiting for UI"), Door->IsActorTickEnabled());
	TestEqual(TEXT("Closing alone does not complete Level 1 opening"), OpenedCount, OpenedBeforeSafety);
	TestEqual(TEXT("Closing alone does not start combat"), CombatStartCount, CombatBeforeSafety);

	const uint32 InterruptedGeneration = AdvanceTestGeneration(World);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReloadStarted.Broadcast(InterruptedGeneration);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(InterruptedGeneration);
	TestFalse(TEXT("Clear entry starts closing before interruption"), Door->IsDoorOpen());
	static_cast<AActor*>(Door)->Tick(0.4f);
	const FVector BeforeSafetyReversal = Door->DoorMeshLeft->GetRelativeLocation();
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	if (!TestTrue(TEXT("Mid-close entry is physically detected"), Door->HasBlockingPlayer()))
	{
		CleanupWorld();
		return false;
	}
	static_cast<AActor*>(Door)->Tick(0.7f);
	TestTrue(TEXT("Interrupted entry reverses toward open"), Door->IsDoorOpen());
	TestTrue(TEXT("Interrupted entry does not move farther closed"),
		Door->DoorMeshLeft->GetRelativeLocation().Equals(BeforeSafetyReversal));
	TestFalse(TEXT("Safety opening does not record successful Level 1 progression"),
		Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, Door->DoorId));
	Shooter->SetActorLocation(FVector(350.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	Room->OnRoomActorOverlapChanged.Broadcast(Shooter, true);
	AdvanceDelay(0.11f);
	TestTrue(TEXT("Clearance during safety opening cannot reverse it toward closed"), Door->IsDoorOpen());
	TestTrue(TEXT("Safety opening continues until its motion finishes"), Door->IsActorTickEnabled());
	static_cast<AActor*>(Door)->Tick(0.5f);
	TestFalse(TEXT("Safety opening finishes without continued door Tick"), Door->IsActorTickEnabled());
	TestEqual(TEXT("Safety opening does not emit Level 1 completion"), OpenedCount, OpenedBeforeSafety);
	TestEqual(TEXT("Safety opening does not begin combat"), CombatStartCount, CombatBeforeSafety);
	AdvanceDelay(0.11f);
	TestFalse(TEXT("A completed safety opening retries a clear paired entrance"), Door->IsDoorOpen());
	static_cast<AActor*>(Door)->Tick(1.1f);

	// A reload creates a new entry gate. Old UI signals cannot complete it, and
	// unrelated Pawns cannot bypass the current pair's safety obstruction.
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	const uint32 OverlapGeneration = AdvanceTestGeneration(World);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReloadStarted.Broadcast(OverlapGeneration);
	World->GetSubsystem<UOutlierArenaSubsystem>()->OnArenaGameplayReady.Broadcast(OverlapGeneration);
	ShooterPS->ReportStatAllocatorUIOpened(InterruptedGeneration);
	ShooterPS->ReportStatAllocatorUIClosed(InterruptedGeneration);
	AdvanceDelay(0.11f);
	TestTrue(TEXT("The new generation waits while its entrance is obstructed"), Door->IsDoorOpen());
	TestFalse(TEXT("Old UI completion cannot seal the new entrance"), Door->bEntrySealed);
	APartnerCharacter* UnpairedPartner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(), FTransform(FVector(1800.0f, 0.0f, 0.0f)));
	if (!TestNotNull(TEXT("Unpaired reentry fixture exists"), UnpairedPartner))
	{
		CleanupWorld();
		return false;
	}
	Room->OnRoomActorOverlapChanged.Broadcast(UnpairedPartner, false);
	UnpairedPartner->SetActorLocation(FVector(300.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->ProcessDeferredCreatePhysicsState();
	SafetyPhysicsScene->Flush();
	Room->OnRoomActorOverlapChanged.Broadcast(UnpairedPartner, true);
	TestTrue(TEXT("An unpaired Pawn cannot bypass the occupied entrance"), Door->IsDoorOpen());

	// Generic door safety preserves an already saved open state on interruption.
	AInteractableDoor* SavedDoor = World->SpawnActor<AInteractableDoor>();
	if (!TestNotNull(TEXT("Previously saved door exists"), SavedDoor))
	{
		CleanupWorld();
		return false;
	}
	SavedDoor->DoorId = TEXT("Test.Safety.PreviouslyOpen");
	SavedDoor->DoorCurve = Curve;
	SavedDoor->bInitiallyOpen = true;
	BeginActor(SavedDoor);
	SavedDoor->SafetyRegionLeft->SetRelativeLocation(FVector(100.0f, 0.0f, 0.0f));
	SavedDoor->SafetyRegionLeft->SetBoxExtent(FVector(40.0f));
	Save->SetWorldProgressState(EOutlierWorldProgressType::OpenedDoor, SavedDoor->DoorId, true);
	Shooter->SetActorLocation(FVector(350.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	TestTrue(TEXT("Previously saved door accepts a clear close"), SavedDoor->TrySetDoorOpen(false));
	static_cast<AActor*>(SavedDoor)->Tick(0.4f);
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	static_cast<AActor*>(SavedDoor)->Tick(0.7f);
	TestTrue(TEXT("Cancellation restores the door's earlier open progress"),
		Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, SavedDoor->DoorId));
	static_cast<AActor*>(SavedDoor)->Tick(0.5f);
	Shooter->SetActorLocation(FVector(350.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	AdvanceDelay(0.11f);
	TestFalse(TEXT("The new generation retries after safety clearance"), Door->IsDoorOpen());
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestFalse(TEXT("Fresh close waits for UI completion in its own generation"), Door->IsDoorOpen());
	ShooterPS->ReportStatAllocatorUIOpened(OverlapGeneration);
	ShooterPS->ReportStatAllocatorUIClosed(OverlapGeneration);
	TestFalse(TEXT("One UI completion still cannot reopen after safety retry"), Door->IsDoorOpen());
	SupplyUpgradeSave();
	PartnerPS->ReportStatAllocatorUIOpened(OverlapGeneration);
	PartnerPS->ReportStatAllocatorUIClosed(OverlapGeneration);
	TestTrue(TEXT("Both current-generation UIs request normal opening after the retried close"), Door->IsDoorOpen());
	TestEqual(TEXT("Normal opening request is not Level1 completion"), OpenedCount, OpenedBeforeSafety);
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestEqual(TEXT("Successful retry completes Level1 opening once"), OpenedCount, OpenedBeforeSafety + 1);
	TestTrue(TEXT("Successful retry records normal open progress"),
		Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, Door->DoorId));
	if (FBoolProperty* ActiveProperty = FindFProperty<FBoolProperty>(
		AOutlierCheckpoint::StaticClass(), TEXT("bActivationConditionSatisfied")))
	{
		TestTrue(TEXT("Entrance checkpoint remains active after normal opening"),
			ActiveProperty->GetPropertyValue_InContainer(Checkpoint));
	}
	TestEqual(TEXT("Successful opening waits for the restored combat roster"), CombatStartCount, CombatBeforeSafety);
	TestTrue(TEXT("Retry combat room registers"), Combat->RegisterRoom(CombatRoom, RoomTag));
	TestTrue(TEXT("Retry first matching spawn point registers"), Combat->RegisterSpawnPoint(
		SecondPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestTrue(TEXT("Retry second matching spawn point registers"), Combat->RegisterSpawnPoint(
		ThirdPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestEqual(TEXT("Ready retry roster starts the saved sequence immediately"), CombatStartCount, CombatBeforeSafety + 1);
	if (FBoolProperty* CommittedProperty = FindFProperty<FBoolProperty>(
		AOutlierCheckpoint::StaticClass(), TEXT("bCheckpointCommitted")))
	{
		CommittedProperty->SetPropertyValue_InContainer(Checkpoint, true);
	}
	Checkpoint->OnCheckpointCommitted.Broadcast(Checkpoint);
	TestEqual(TEXT("Checkpoint confirmation cannot replay the retry sequence"), CombatStartCount, CombatBeforeSafety + 1);
	AdvanceDelay(3.01f);
	TestEqual(TEXT("Upgrade delay starts combat once after retry"), CombatStartCount, CombatBeforeSafety + 1);
	Checkpoint->OnCheckpointCommitted.Broadcast(Checkpoint);
	Room->OnRoomActorOverlapChanged.Broadcast(Partner, true);
	Door->OnDoorMotionFinished.Broadcast(Door, true);
	TestEqual(TEXT("Duplicate retry completions do not replay Level1 opening"), OpenedCount, OpenedBeforeSafety + 1);
	TestEqual(TEXT("Duplicate retry signals do not restart combat"), CombatStartCount, CombatBeforeSafety + 1);

	// 같은 Volume의 Phase0 배치 전투와 Phase1 문 이벤트를 검증한다. 위의 기존 단일 외부 차수
	// 회귀와 fixture를 공유하되, 리로드 경계에서 전투·문·저장 상태를 모두 끊고 새 구성을 적용한다.
	UOutlierArenaSubsystem* Arena = World->GetSubsystem<UOutlierArenaSubsystem>();
	const uint32 BoundaryGeneration = AdvanceTestGeneration(World);
	Arena->OnArenaGameplayReloadStarted.Broadcast(BoundaryGeneration);
	Save->ResetRuntimeCheckpointState();
	FRoomCombatPhaseDefinition MainPhase = RoomDefinition.CombatPhases[0];
	MainPhase.DelayBeforeStartSeconds = 0.0f;
	RoomDefinition.CombatPhases.Reset();
	FRoomCombatPhaseDefinition& InitialPhase = RoomDefinition.CombatPhases.AddDefaulted_GetRef();
	InitialPhase.bReleaseCombatOnCompletion = true;
	InitialPhase.Waves.AddDefaulted();
	RoomDefinition.CombatPhases.Add(MainPhase);
	RoomDefinition.CombatPhases.Add(MainPhase);
	TestEqual(TEXT("The door locates its external phase after the preplaced fight"),
		Combat->GetFirstExternalTriggerPhaseIndex(RoomTag), 1);
	Door->TargetRoomVolume = CombatRoom;
	CombatRoom->SetActorLocation(FVector::ZeroVector);
	Shooter->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
	Partner->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
	TestTrue(TEXT("Combined room registers its initial detection phase"), Combat->RegisterRoom(CombatRoom, RoomTag));
	AEnemyBase* InitialEnemy = World->SpawnActor<AEnemyBase>();
	if (!TestNotNull(TEXT("Preplaced fight fixture exists"), InitialEnemy))
	{
		CleanupWorld();
		return false;
	}
	InitialEnemy->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
	Combat->RegisterPreplacedEnemy(InitialEnemy);
	TestTrue(TEXT("The preplaced fight starts"), Combat->NotifyRoomCombatStarted(RoomTag));
	Arena->OnArenaGameplayReady.Broadcast(BoundaryGeneration);
	Door->EvaluateReopen();
	TestEqual(TEXT("Closing starts without prematurely finishing Phase0"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
	TestEqual(TEXT("The remaining Phase0 enemy survives before close completion"), Combat->GetAliveEnemyCount(RoomTag), 1);
	TestFalse(TEXT("Closing cannot commit an upgrade save"), Door->bUpgradeSaveCommitted);
	TestFalse(TEXT("Before closing finishes there is no failed-save retry"),
		World->GetTimerManager().IsTimerActive(Door->UpgradeSaveRetryTimer));
	TestFalse(TEXT("Closing does not record door progression"),
		Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, Door->DoorId));

	// 이전 세대의 닫힘 통지는 실제 닫힘 완료가 아니다. 같은 Actor가 아직 살아 있어도
	// 전투 정리나 닫힘 완료 플래그를 현재 세대에 적용하지 않아야 한다.
	Door->GameplayGeneration = BoundaryGeneration - 1;
	Door->HandleDoorMotionFinished(Door, false);
	Door->EvaluateReopen();
	TestEqual(TEXT("A stale generation cannot finish Phase0"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
	TestFalse(TEXT("A stale generation cannot confirm closing"), Door->bCloseFinished);
	Door->GameplayGeneration = BoundaryGeneration;

	// 실제 안전 감지로 닫힘을 중단한다. 안전 개방 완료는 정상 닫힘 완료를 대신하지 않는다.
	static_cast<AActor*>(Door)->Tick(0.4f);
	Shooter->SetActorLocation(FVector(100.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	if (!TestTrue(TEXT("Phase0 safety fixture detects the paired player"), Door->HasBlockingPlayer()))
	{
		CleanupWorld();
		return false;
	}
	static_cast<AActor*>(Door)->Tick(0.7f);
	TestTrue(TEXT("Safety interrupts closing toward open"), Door->IsDoorOpen());
	TestEqual(TEXT("Safety reopening cannot finish Phase0"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
	TestEqual(TEXT("Safety reopening preserves the remaining Phase0 enemy"), Combat->GetAliveEnemyCount(RoomTag), 1);
	Shooter->SetActorLocation(FVector(350.0f, 0.0f, 0.0f));
	SafetyPhysicsScene->Flush();
	static_cast<AActor*>(Door)->Tick(0.5f);
	TestEqual(TEXT("Safety opening completion does not finish Phase0"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 0);
	AdvanceDelay(0.11f);
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestFalse(TEXT("The normal close completes without either upgrade UI confirmation"),
		ShooterPS->IsStatAllocatorUICompletedForGeneration(BoundaryGeneration)
		|| PartnerPS->IsStatAllocatorUICompletedForGeneration(BoundaryGeneration));
	TestEqual(TEXT("Normal closing forcibly selects the door's external phase"),
		Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
	TestEqual(TEXT("Normal closing removes the remaining Phase0 enemy from combat"),
		Combat->GetAliveEnemyCount(RoomTag), 0);
	TestFalse(TEXT("The upgrade interval releases the combined room reservation"),
		Combat->IsRoomCombatReserved(RoomTag));
	TestFalse(TEXT("The upgrade interval releases the combined room exit block"), Combat->IsExitBlocked(RoomTag));
	TestFalse(TEXT("Phase0 cleanup alone does not open the door before the upgrade UIs finish"), Door->IsDoorOpen());
	TestFalse(TEXT("Phase0 cleanup alone does not attempt upgrade saving"),
		World->GetTimerManager().IsTimerActive(Door->UpgradeSaveRetryTimer));
	ShooterPS->ReportStatAllocatorUIOpened(BoundaryGeneration);
	ShooterPS->ReportStatAllocatorUIClosed(BoundaryGeneration);
	PartnerPS->ReportStatAllocatorUIOpened(BoundaryGeneration);
	PartnerPS->ReportStatAllocatorUIClosed(BoundaryGeneration);
	TestFalse(TEXT("An unavailable disk save keeps the completed-upgrade door closed"), Door->IsDoorOpen());
	TestFalse(TEXT("Failed upgrade save does not retain opened-door progression"),
		Save->HasWorldProgress(EOutlierWorldProgressType::OpenedDoor, Door->DoorId));
	TestTrue(TEXT("Completed UIs retry upgrade saving after the close released combat"),
		World->GetTimerManager().IsTimerActive(Door->UpgradeSaveRetryTimer));
	// 디스크 저장 없는 fixture이므로 성공 경계만 주입한다. 실제 저장 실패/성공의 디스크 원자성은
	// Save 테스트가 맡고, 이 테스트는 성공 전 대기와 성공 후 문/전투 순서를 확인한다.
	SupplyUpgradeSave();
	Door->EvaluateReopen();
	const int32 BeforeMainStart = CombatStartCount;
	static_cast<AActor*>(Door)->Tick(1.1f);
	TestTrue(TEXT("The upgrade interval opens the door after save success"), Door->IsDoorOpen());
	TestTrue(TEXT("Main first matching point registers"), Combat->RegisterSpawnPoint(
		SecondPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestTrue(TEXT("Main second matching point registers"), Combat->RegisterSpawnPoint(
		ThirdPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestTrue(TEXT("Main fight reserves and blocks the room before spawning"),
		Combat->IsRoomCombatReserved(RoomTag) && Combat->IsExitBlocked(RoomTag));
	TestEqual(TEXT("Main fight does not spawn on door completion"), Combat->GetAliveEnemyCount(RoomTag), 0);
	AdvanceDelay(2.99f);
	TestEqual(TEXT("Main fight waits for the full spawn delay"), Combat->GetAliveEnemyCount(RoomTag), 0);
	AdvanceDelay(0.02f);
	TestEqual(TEXT("Main fight starts exactly once"), CombatStartCount, BeforeMainStart + 1);
	TestEqual(TEXT("The main fight spawns its pooled enemy after the delay"), Pool->GetLeasedCount(AEnemyBase::StaticClass()), 1);
	TestEqual(TEXT("Main fight starts Phase1 instead of replaying Phase0"),
		Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);

	// Phase0 경계 저장의 ID는 입구 ID와 다르다. 열린 문과 Phase1 대기 진행도가 있으면
	// ID 차이만으로 본 전투를 이미 시작했다고 판단하지 않고 준비된 명단에서 한 번 재개한다.
	FOutlierCheckpointSnapshot UpgradeBoundary;
	UpgradeBoundary.CheckpointId = TEXT("Room.Level01.Phase.1");
	UpgradeBoundary.RoomTag = RoomTag;
	UpgradeBoundary.NextPhaseIndex = 1;
	UpgradeBoundary.SaveReason = EOutlierCheckpointSaveReason::PhaseTransition;
	UpgradeBoundary.RoomPhaseProgress.Add(RoomTag).NextPhaseIndex = 1;
	const auto RestoreBoundary = [Arena, Save, Door, this, World, AdvanceTestGeneration](const FOutlierCheckpointSnapshot& Snapshot)
	{
		const uint32 RestoredGeneration = AdvanceTestGeneration(World);
		Arena->OnArenaGameplayReloadStarted.Broadcast(RestoredGeneration);
		Save->ResetRuntimeCheckpointState();
		TestTrue(TEXT("The boundary checkpoint is selected"), Save->CommitCheckpointSnapshotForTesting(Snapshot));
		Save->RestoreCurrentRoomPhaseProgress(Snapshot.RoomPhaseProgress);
		Save->SetWorldProgressState(EOutlierWorldProgressType::OpenedDoor, Door->DoorId, true);
		Arena->OnArenaGameplayReady.Broadcast(RestoredGeneration);
	};
	RestoreBoundary(UpgradeBoundary);
	TestTrue(TEXT("Upgrade boundary restore snaps the door open"), Door->IsDoorOpen());
	TestFalse(TEXT("A different checkpoint ID does not mark waiting Phase1 as started"), Door->bCombatStartSucceeded);
	const int32 BeforeBoundaryResume = CombatStartCount;
	TestTrue(TEXT("Waiting Phase1 room registers after restore"), Combat->RegisterRoom(CombatRoom, RoomTag));
	TestFalse(TEXT("Waiting Phase1 restore does not reserve the room before the roster is ready"),
		Combat->IsRoomCombatReserved(RoomTag));
	TestTrue(TEXT("Restored main first point registers"), Combat->RegisterSpawnPoint(
		SecondPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestTrue(TEXT("Restored main second point registers"), Combat->RegisterSpawnPoint(
		ThirdPoint, RoomTag, MatchingTags, FGameplayTag()));
	TestTrue(TEXT("Restored main fight reapplies exit blocking before spawning"), Combat->IsExitBlocked(RoomTag));
	AdvanceDelay(3.01f);
	TestEqual(TEXT("Waiting Phase1 resumes once after its saved door boundary"),
		CombatStartCount, BeforeBoundaryResume + 1);
	Door->ReconcileRestoredProgress();
	TestEqual(TEXT("Repeated restore reconciliation cannot start Phase1 twice"),
		CombatStartCount, BeforeBoundaryResume + 1);

	UpgradeBoundary.CheckpointId = TEXT("Room.Level01.Phase.2");
	UpgradeBoundary.NextPhaseIndex = 2;
	UpgradeBoundary.RoomPhaseProgress.FindChecked(RoomTag).NextPhaseIndex = 2;
	RestoreBoundary(UpgradeBoundary);
	TestTrue(TEXT("A later phase restore marks the door's first combat as already handled"), Door->bCombatStartSucceeded);
	TestTrue(TEXT("Later external phase room registers"), Combat->RegisterRoom(CombatRoom, RoomTag));
	TestEqual(TEXT("Later restore retains Phase2"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 2);
	// 문 플래그 외에도 현재 차수를 검사해 후속 외부 차수의 시작 권한을 가져가지 않음을 확인한다.
	Door->bCombatStartSucceeded = false;
	TestFalse(TEXT("The door cannot start a later external phase"), Door->TryStartCombat());
	TestEqual(TEXT("Rejected door request leaves the later phase waiting"),
		Combat->GetRoomState(RoomTag), ERoomCombatState::WaitingForTrigger);

	// 이미 닫힌 문은 Timeline 완료를 기다릴 수 없다. 입장 확정 경로 자체가 같은 Phase0 정리를 수행한다.
	const uint32 ClosedEntryGeneration = AdvanceTestGeneration(World);
	Arena->OnArenaGameplayReloadStarted.Broadcast(ClosedEntryGeneration);
	Save->ResetRuntimeCheckpointState();
	Door->bInitiallyOpen = false;
	TestTrue(TEXT("Initially closed fixture room registers"), Combat->RegisterRoom(CombatRoom, RoomTag));
	AEnemyBase* ClosedEntryEnemy = World->SpawnActor<AEnemyBase>();
	if (!TestNotNull(TEXT("Initially closed fixture has a remaining Phase0 enemy"), ClosedEntryEnemy))
	{
		CleanupWorld();
		return false;
	}
	ClosedEntryEnemy->GetRoomTagComp()->AssignDefaultRoomTag(RoomTag);
	Combat->RegisterPreplacedEnemy(ClosedEntryEnemy);
	TestTrue(TEXT("Initially closed fixture starts Phase0"), Combat->NotifyRoomCombatStarted(RoomTag));
	Arena->OnArenaGameplayReady.Broadcast(ClosedEntryGeneration);
	TestTrue(TEXT("An already closed entry confirms its close gate immediately"), Door->bCloseFinished);
	TestFalse(TEXT("An already closed entry needs no door animation"), Door->IsActorTickEnabled());
	TestEqual(TEXT("An already closed entry forcibly finishes Phase0"), Combat->GetCurrentCombatPhaseIndex(RoomTag), 1);
	TestEqual(TEXT("An already closed entry removes remaining Phase0 combatants"), Combat->GetAliveEnemyCount(RoomTag), 0);
	TestFalse(TEXT("An already closed entry releases combat reservation"), Combat->IsRoomCombatReserved(RoomTag));
	TestFalse(TEXT("An already closed entry waits for upgrade UI completion"), Door->bUpgradeSaveCommitted);
	TestFalse(TEXT("An already closed entry remains closed during upgrades"), Door->IsDoorOpen());

	CleanupWorld();
	return true;
}

#endif
