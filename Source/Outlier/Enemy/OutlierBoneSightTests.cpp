#if WITH_DEV_AUTOMATION_TESTS

#include "Enemy/OutlierBoneSight.h"
#include "Enemy/OutlierSightBoneCache.h"
#include "Enemy/VECDrone.h"
#include "Enemy/SelfDestructDrone.h"
#include "Enemy/AutoTurret.h"
#include "Enemy/EnemyAIController.h"
#include "Enemy/EnemyStateTreeComponent.h"
#include "StateTree.h"
#include "Shooter/ShooterCharacter.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "AIController.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Perception/AIPerceptionComponent.h"
#include "Perception/AIPerceptionSystem.h"
#include "Perception/AISenseConfig_Sight.h"
#include "Perception/AISense_Hearing.h"
#include "ReferenceSkeleton.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/CharacterMovementReplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "Weapon/WeaponBase.h"
#include "Shooter/Anim/FootstepNoiseTestProbe.h"
#include "Shooter/ShooterCharacterMovementComponent.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include <limits>

namespace OutlierBoneSightTests
{
	struct FWorld
	{
		UWorld* World;
		UGameInstance* Instance = nullptr;
		FWorld(bool bDedicated = false)
		{
			World = UWorld::CreateWorld(EWorldType::Game, false,
				MakeUniqueObjectName(nullptr, UWorld::StaticClass(), TEXT("BoneSightWorld")));
			World->AddToRoot();
			FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
			Context.RunAsDedicated = bDedicated;
			Context.SetCurrentWorld(World);
			if (bDedicated)
			{
				Instance = NewObject<UGameInstance>(GEngine);
				World->SetGameInstance(Instance);
				Instance->Init();
			}
			World->CreateAISystem();
			FURL URL;
			URL.AddOption(TEXT("game=/Script/Engine.GameModeBase"));
			if (bDedicated) World->SetGameMode(URL);
			World->InitializeActorsForPlay(URL);
			if (bDedicated)
			{
				URL.Port = 0;
				World->Listen(URL);
				World->BeginPlay();
			}
		}
		~FWorld()
		{
			GEngine->ShutdownWorldNetDriver(World);
			if (World->HasBegunPlay()) World->EndPlay(EEndPlayReason::Quit);
			World->DestroyWorld(true);
			if (Instance) Instance->Shutdown();
			World->SetPhysicsScene(nullptr);
			GEngine->DestroyWorldContext(World);
			World->RemoveFromRoot();
		}
	};

	USkeletalMesh* LoadBody()
	{
		return LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/1P/Workwear/3_Meshes/M_Player1_3.M_Player1_3"));
	}

	USkeletalMeshComponent* MakeMesh(AActor& Owner, USkeletalMesh* Asset)
	{
		USkeletalMeshComponent* Mesh = NewObject<USkeletalMeshComponent>(&Owner);
		Owner.SetRootComponent(Mesh);
		Mesh->SetSkeletalMeshAsset(Asset);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->RegisterComponent();
		return Mesh;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierBoneSightOcclusionTest,
	"Outlier.Enemy.SightRuntime.OcclusionAndLease",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierBoneSightOcclusionTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	FWorld Fixture;
	AActor* Target = Fixture.World->SpawnActor<AActor>();
	USkeletalMesh* Asset = LoadBody();
	if (!TestNotNull(TEXT("Actual body mesh"), Asset) || !Target) return false;
	USkeletalMeshComponent* Mesh = MakeMesh(*Target, Asset);
	Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickMontagesWhenNotRendered;
	Mesh->bEnableUpdateRateOptimizations = true;
	FOutlierBoneSight Sight;
	FOutlierSightBoneCache Registration;
	FCanBeSeenFromContext Context;
	Context.ObserverLocation = FVector(1000, 1000, 300);
	FVector Seen;
	int32 Sync = 0, Async = 0;
	float Strength = 0;
	const auto Query = [&]
	{
		Sync = Async = 0;
		return Sight.Query(*Target, Mesh, Registration, Context, Seen, Sync, Async, Strength);
	};
	for (const int32 Count : { 5, 6 })
	{
		const TArray<FName> All = { TEXT("head"), TEXT("pelvis"), TEXT("hand_l"), TEXT("hand_r"), TEXT("foot_l"), TEXT("foot_r") };
		const TConstArrayView<FName> Names(All.GetData(), Count);
		if (!TestTrue(TEXT("Actual bone indices resolve"), Registration.Resolve(Asset, Names))) continue;
		TestTrue(TEXT("First query waits for a completed pose"), Query() == UAISense_Sight::EVisibilityResult::NotVisible);
		TestEqual(TEXT("Warmup does not trace"), Sync, 0);
		TestTrue(TEXT("A query requests full pose refresh"), Mesh->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones);
		Mesh->RefreshBoneTransforms();
		TestTrue(TEXT("Unobstructed real bones are visible"), Query() == UAISense_Sight::EVisibilityResult::Visible);
		TestEqual(TEXT("Every real trace is reported"), Sync, Count);
		TestEqual(TEXT("No async traces invented"), Async, 0);
		TestEqual(TEXT("Full exposure strength"), Strength, 1.0f);

		TArray<UBoxComponent*> Blockers;
		const int32 Required = Count / 2 + Count % 2;
		// 각 광선의 중점에 작은 실제 충돌체를 둔다. 한 점 성공이 전체 판정을 우회하는지 검사한다.
		for (int32 Index = 0; Index < Count - Required + 1; ++Index)
		{
			AActor* Wall = Fixture.World->SpawnActor<AActor>();
			UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
			Wall->SetRootComponent(Box);
			Box->SetBoxExtent(FVector(0.02));
			Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Box->SetCollisionResponseToAllChannels(ECR_Ignore);
			Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
			Box->SetWorldLocation((Context.ObserverLocation + Mesh->GetBoneTransform(Registration.GetBoneIndices()[Index]).GetLocation()) * 0.5);
			Box->RegisterComponent();
			Blockers.Add(Box);
		}
		TestTrue(TEXT("One below half fails despite other visible bones"), Query() == UAISense_Sight::EVisibilityResult::NotVisible);
		TestEqual(TEXT("Occlusion traces reported exactly"), Sync, Count);
		Blockers.Last()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		for (int32 Bone : Registration.GetBoneIndices())
		{
			FHitResult Hit;
			Fixture.World->LineTraceSingleByChannel(Hit, Context.ObserverLocation, Mesh->GetBoneTransform(Bone).GetLocation(), ECC_Visibility);
			AddInfo(FString::Printf(TEXT("Count=%d Bone=%s Hit=%s Point=%s"), Count, *Mesh->GetBoneName(Bone).ToString(), *GetNameSafe(Hit.GetActor()), *Hit.ImpactPoint.ToString()));
		}
		TestTrue(TEXT("Exactly ceil half succeeds"), Query() == UAISense_Sight::EVisibilityResult::Visible);
		TestEqual(TEXT("Threshold strength"), Strength, static_cast<float>(Required) / Count);
		for (UBoxComponent* Box : Blockers) Box->GetOwner()->Destroy();
		for (int32 Observer = 0; Observer < 20; ++Observer) Query();
		TestTrue(TEXT("Observers share a single lease"), Sight.IsPoseRefreshRequested());
		for (int32 Step = 0; Step < 15; ++Step)
		{
			++GFrameCounter;
			Fixture.World->GetTimerManager().Tick(0.1f);
		}
		TestFalse(TEXT("Idle target releases pose request"), Sight.IsPoseRefreshRequested());
		TestTrue(TEXT("Original mesh policy restored"), Mesh->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::OnlyTickMontagesWhenNotRendered);
		TestTrue(TEXT("Original URO restored"), Mesh->bEnableUpdateRateOptimizations);
	}
	Sight.Shutdown();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierBoneSightHeadExposureTest,
	"Outlier.Enemy.SightRuntime.HeadExposureAndObserverSnapshots",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierBoneSightHeadExposureTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	FWorld Fixture;
	AActor* Target = Fixture.World->SpawnActor<AActor>();
	AActor* ObserverA = Fixture.World->SpawnActor<AActor>();
	AActor* ObserverB = Fixture.World->SpawnActor<AActor>();
	USkeletalMesh* Asset = LoadBody();
	if (!Target || !ObserverA || !ObserverB || !TestNotNull(TEXT("Actual Shooter TP mesh"), Asset)) return false;
	USkeletalMeshComponent* Mesh = MakeMesh(*Target, Asset);
	FOutlierBoneSight Sight;
	ON_SCOPE_EXIT { Sight.Shutdown(); };
	FOutlierSightBoneCache Registration;
	const TArray<FName> Names = { TEXT("head"), TEXT("spine_03"), TEXT("pelvis"),
		TEXT("clavicle_l"), TEXT("clavicle_r"), TEXT("calf_l"), TEXT("calf_r") };
	const FName Body[] = { TEXT("spine_03"), TEXT("pelvis"), TEXT("clavicle_l"), TEXT("clavicle_r") };
	const FOutlierSightBoneRoles Roles{ TEXT("head"), MakeArrayView(Body) };
	if (!TestTrue(TEXT("Seven real Shooter bones resolve"), Registration.Resolve(Asset, Names))) return false;
	FCanBeSeenFromContext Context;
	Context.ObserverLocation = FVector(1000, 1000, 300);
	Context.IgnoreActor = ObserverA;
	FVector Seen;
	int32 Sync = 0, Async = 0;
	float Strength = 0;
	const auto Query = [&](bool bShooterRoles = true)
	{
		Sync = Async = 0;
		return Sight.Query(*Target, Mesh, Registration, Context, Seen, Sync, Async, Strength, {}, bShooterRoles ? &Roles : nullptr);
	};
	Query();
	Mesh->RefreshBoneTransforms();
	TArray<UBoxComponent*> Blockers;
	// 실제 광선마다 작은 충돌체를 두어 머리만 열린 배치를 만든다. 새 예외가 Trace 수를 늘려서는 안 된다.
	for (int32 Index = 0; Index < Names.Num(); ++Index)
	{
		AActor* Wall = Fixture.World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
		Wall->SetRootComponent(Box);
		Box->SetBoxExtent(FVector(0.02));
		Box->SetCollisionEnabled(Index == 0 ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryOnly);
		Box->SetCollisionResponseToAllChannels(ECR_Ignore);
		Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		Box->SetWorldLocation((Context.ObserverLocation + Mesh->GetBoneTransform(Registration.GetBoneIndices()[Index]).GetLocation()) * 0.5);
		Box->RegisterComponent();
		Blockers.Add(Box);
	}
	TestTrue(TEXT("Shooter head alone passes the actual occlusion query"), Query() == UAISense_Sight::EVisibilityResult::Visible);
	TestEqual(TEXT("Head exception preserves actual strength 1/7"), Strength, 1.0f / 7.0f);
	TestEqual(TEXT("Head exception still traces exactly seven bones"), Sync, 7);
	FOutlierSightObservation A, B;
	TestTrue(TEXT("Observer A has a fresh exposure snapshot"), Sight.GetObservation(ObserverA, Mesh, Registration, A));
	TestEqual(TEXT("Only head is exposed to A"), A.HeadPoints.Num(), 1);
	TestTrue(TEXT("Head identity accompanies its point"), A.HeadBoneIndices.Num() == 1
		&& A.HeadBoneIndices[0] == Registration.GetBoneIndices()[0]);
	TestEqual(TEXT("No body points leaked through cover"), A.BodyPoints.Num(), 0);
	TestTrue(TEXT("No-role targets keep the existing half threshold"), Query(false) == UAISense_Sight::EVisibilityResult::NotVisible);
	Query();
	Context.ObserverLocation = FVector(-1000, -1000, 300);
	Context.IgnoreActor = ObserverB;
	TestTrue(TEXT("Second observer sees all parts from the other side"), Query() == UAISense_Sight::EVisibilityResult::Visible);
	TestTrue(TEXT("Observer B has its own snapshot"), Sight.GetObservation(ObserverB, Mesh, Registration, B));
	TestEqual(TEXT("B sees all four body points"), B.BodyPoints.Num(), 4);
	TestEqual(TEXT("B body identities match point count"), B.BodyBoneIndices.Num(), B.BodyPoints.Num());
	TestTrue(TEXT("B query does not replace A exposure"), Sight.GetObservation(ObserverA, Mesh, Registration, A) && A.BodyPoints.IsEmpty());
	Context.ObserverLocation = FVector(1000, 1000, 300);
	Context.IgnoreActor = ObserverA;
	Blockers[0]->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	TestTrue(TEXT("Full cover removes direct visibility"), Query() == UAISense_Sight::EVisibilityResult::NotVisible);
	TestTrue(TEXT("Failed query replaces A with an empty current snapshot"), Sight.GetObservation(ObserverA, Mesh, Registration, A)
		&& !A.bSightVisible && A.HeadPoints.IsEmpty() && A.BodyPoints.IsEmpty() && A.OtherPoints.IsEmpty());
	Blockers[2]->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	TestTrue(TEXT("One body point alone still fails discovery"), Query() == UAISense_Sight::EVisibilityResult::NotVisible);
	TestTrue(TEXT("Failed discovery still records actual exposed body for existing tracking"),
		Sight.GetObservation(ObserverA, Mesh, Registration, A) && !A.bSightVisible && A.BodyPoints.Num() == 1);
	TestTrue(TEXT("Body identity remains pelvis when earlier points are hidden"), A.BodyBoneIndices.Num() == 1
		&& A.BodyBoneIndices[0] == Registration.GetBoneIndices()[2]);
	const uint32 OldEpoch = A.Epoch;
	for (UBoxComponent* Box : Blockers) Box->GetOwner()->Destroy();
	const TArray<FName> HeadOnly = { TEXT("head") };
	Registration.Resolve(Asset, HeadOnly);
	TestFalse(TEXT("Registration replacement invalidates old snapshots before another query"), Sight.GetObservation(ObserverA, Mesh, Registration, A));
	TestTrue(TEXT("Explicit roles tolerate a valid subset registration"), Query() == UAISense_Sight::EVisibilityResult::Visible);
	TestTrue(TEXT("Subset registration starts a new exposure epoch"), Sight.GetObservation(ObserverA, Mesh, Registration, A)
		&& A.Epoch != OldEpoch && A.HeadPoints.Num() == 1 && A.BodyPoints.IsEmpty());
	++GFrameCounter;
	Fixture.World->Tick(LEVELTICK_All, 0.3f);
	TestFalse(TEXT("Observation expires even if another pose completes"), Sight.GetObservation(ObserverA, Mesh, Registration, A));
	Mesh->RefreshBoneTransforms();
	Query();
	TestTrue(TEXT("A new real query refreshes the snapshot"), Sight.GetObservation(ObserverA, Mesh, Registration, A));
	Sight.Shutdown();
	TestFalse(TEXT("Shutdown invalidates observer data"), Sight.GetObservation(ObserverA, Mesh, Registration, A));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemyHeadExposurePerceptionChainTest,
	"Outlier.Enemy.SightRuntime.HeadExposurePerceptionAwarenessAndPreparation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemyHeadExposurePerceptionChainTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	FWorld Fixture(true);
	UClass* EnemyClass = LoadClass<AVECDrone>(nullptr, TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
	UClass* TargetClass = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!EnemyClass || !TargetClass) return false;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AVECDrone* Enemy = Fixture.World->SpawnActor<AVECDrone>(EnemyClass, FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
	AShooterCharacter* Target = Fixture.World->SpawnActor<AShooterCharacter>(TargetClass, FVector(500, 0, 0), FRotator::ZeroRotator, Spawn);
	if (!Enemy || !Target) return false;
	for (ACharacter* Actor : { static_cast<ACharacter*>(Enemy), static_cast<ACharacter*>(Target) })
	{
		Actor->GetCharacterMovement()->DisableMovement();
		Actor->GetMesh()->SetAnimInstanceClass(nullptr);
	}
	Target->SetCanBeDamaged(false);
	AEnemyAIController* Controller = Cast<AEnemyAIController>(Enemy->GetController());
	UAIPerceptionSystem* Perception = UAIPerceptionSystem::GetCurrent(Fixture.World);
	if (!Controller || !Perception) return false;
	FCanBeSeenFromContext Context;
	Context.IgnoreActor = Enemy;
	Context.ObserverLocation = Enemy->GetPawnViewLocation();
	FVector Seen;
	int32 Sync = 0, Async = 0;
	float Strength = 0;
	Target->CanBeSeenFrom(Context, Seen, Sync, Async, Strength);
	Target->GetMesh()->RefreshBoneTransforms();
	const TConstArrayView<int32> Bones = Target->ResolveSightBoneRegistration().GetBoneIndices();
	if (!TestEqual(TEXT("Integration uses the real seven-bone Shooter registration"), Bones.Num(), 7)) return false;
	TArray<UBoxComponent*> Blockers;
	for (const int32 Bone : Bones)
	{
		AActor* Wall = Fixture.World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
		Wall->SetRootComponent(Box);
		Box->SetBoxExtent(FVector(0.02));
		Box->SetCollisionEnabled(Target->GetMesh()->GetBoneName(Bone) == TEXT("head")
			? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryOnly);
		Box->SetCollisionResponseToAllChannels(ECR_Ignore);
		Box->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		Box->SetWorldLocation((Context.ObserverLocation + Target->GetMesh()->GetBoneTransform(Bone).GetLocation()) * 0.5);
		Box->RegisterComponent();
		Blockers.Add(Box);
	}
	TestTrue(TEXT("Actual Shooter wrapper reports head-only sight"),
		Target->CanBeSeenFrom(Context, Seen, Sync, Async, Strength) == UAISense_Sight::EVisibilityResult::Visible);
	TestEqual(TEXT("Integration starts with real strength 1/7"), Strength, 1.0f / 7.0f);
	UAIPerceptionSystem::RegisterPerceptionStimuliSource(Fixture.World, UAISense_Sight::StaticClass(), Target);
	const auto Step = [&]
	{
		++GFrameCounter;
		Fixture.World->Tick(LEVELTICK_All, 0.025f);
		Perception->Tick(0.025f);
	};
	// 감지 bool을 주입하지 않는다. 실제 Sight callback과 저장된 Alert Tree로 인지 수치를 채운다.
	for (int32 Index = 0; Index < 40 && Enemy->GetCombatState() != EEnemyCombatState::Alert; ++Index) Step();
	if (!TestTrue(TEXT("Head-only real perception enters Alert"), Enemy->GetCombatState() == EEnemyCombatState::Alert)) return false;
	for (int32 Index = 0; Index < 4; ++Index) Step();
	TestTrue(TEXT("Head visibility accumulates instead of instantly completing awareness"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
	for (int32 Index = 0; Index < 40 && !Enemy->IsInCombat(); ++Index) Step();
	if (!TestTrue(TEXT("Head-only perception completes awareness through the production Tree"), Enemy->IsInCombat())) return false;
	Enemy->GetStateTreeComponent()->StopLogic(TEXT("Controlled head-only preparation boundary"));
	TestTrue(TEXT("Head-only visibility reaches the actual tracked target"),
		Enemy->GetTrackedTarget() == Target && Controller->IsTargetDirectlyVisible(Target));
	Enemy->ResetTargetAttackContinuity();
	FOutlierSightObservation Observation;
	TestFalse(TEXT("Observer attack lifecycle reset invalidates its old exposure snapshot"), Target->GetObservedAimPoints(Enemy, Observation));
	// 회차가 바뀐 뒤에는 새 실제 Sight 조회가 있어야 부위 조준 정보를 다시 사용할 수 있다.
	Context.ObserverLocation = Enemy->GetPawnViewLocation();
	Target->CanBeSeenFrom(Context, Seen, Sync, Async, Strength);
	Enemy->BeginTargetAttackPreparation(0.1f);
	Enemy->AdvanceTargetAttackPreparation(0.05f);
	TestTrue(TEXT("Real head-only direct visibility advances the first telegraph"),
		FMath::IsNearlyEqual(Enemy->GetTargetAttackPreparationRemaining(), 0.05f));
	Enemy->AdvanceTargetAttackPreparation(0.05f);
	TestTrue(TEXT("Head-only observation can finish the first telegraph"), Enemy->IsTargetAttackPreparationComplete());
	TestTrue(TEXT("The actual AI observer still has only the head exposure"), Target->GetObservedAimPoints(Enemy, Observation)
		&& Observation.HeadPoints.Num() == 1 && Observation.BodyPoints.IsEmpty() && Observation.OtherPoints.IsEmpty());
	// 부분 등록 wrapper 검증도 실제 포즈가 진행되는 월드에서 한다. 메시 등록 전용 fixture와 분리한다.
	FArrayProperty* SightBones = FindFProperty<FArrayProperty>(Target->GetClass(), TEXT("SightBones"));
	if (!TestNotNull(TEXT("Registered Sight list is inspectable"), SightBones)) return false;
	*SightBones->ContainerPtrToValuePtr<TArray<FName>>(Target) = { TEXT("head") };
	TestTrue(TEXT("Shooter head-only registration is visible through the public Sight wrapper"),
		Target->CanBeSeenFrom(Context, Seen, Sync, Async, Strength) == UAISense_Sight::EVisibilityResult::Visible);
	TestTrue(TEXT("Shooter public aim API returns the observer's registered head"),
		Target->GetObservedAimPoints(Enemy, Observation) && Observation.HeadPoints.Num() == 1);
	Target->GetMesh()->SetSkeletalMeshAsset(LoadObject<USkeletalMesh>(nullptr,
		TEXT("/Game/Characters/1P/Suit/3_Meshes/SKM_Player_01.SKM_Player_01")));
	TestFalse(TEXT("Shooter public aim API rejects snapshots from the previous mesh"),
		Target->GetObservedAimPoints(Enemy, Observation));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierBoneSightDefaultsTest,
	"Outlier.Enemy.SightRuntime.ProjectDefaults",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierBoneSightDefaultsTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	TestTrue(TEXT("Turrets use their finite Head/Body sight interface"),
		AAutoTurret::StaticClass()->ImplementsInterface(UAISightTargetInterface::StaticClass()));
	const TCHAR* Classes[] = {
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"),
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"),
		TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"),
		TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Explosion.BP_VECDrone_Explosion_C") };
	for (const TCHAR* Path : Classes)
	{
		UClass* Class = LoadClass<AActor>(nullptr, Path);
		if (!TestNotNull(Path, Class)) continue;
		AActor* Default = Cast<AActor>(Class->GetDefaultObject());
		const FOutlierSightBoneCache* Cache = nullptr;
		USkeletalMeshComponent* Mesh = nullptr;
		if (AShooterCharacter* Shooter = Cast<AShooterCharacter>(Default)) { Cache = &Shooter->ResolveSightBoneRegistration(); Mesh = Shooter->GetMesh(); }
		else if (APartnerCharacter* Partner = Cast<APartnerCharacter>(Default)) { Cache = &Partner->ResolveSightBoneRegistration(); Mesh = Partner->GetMesh(); }
		else if (AEnemyBase* Enemy = Cast<AEnemyBase>(Default)) { Cache = &Enemy->ResolveSightBoneRegistration(); Mesh = Enemy->GetMesh(); }
		if (!Cache || !Mesh || !TestTrue(TEXT("Actual BP inherits valid nonempty defaults"), Cache->IsValid())) continue;
		const FReferenceSkeleton& Skeleton = Mesh->GetSkeletalMeshAsset()->GetRefSkeleton();
		TArray<FVector> Points;
		for (int32 Index : Cache->GetBoneIndices())
		{
			FTransform Pose = FTransform::Identity;
			for (int32 Bone = Index; Bone != INDEX_NONE; Bone = Skeleton.GetParentIndex(Bone)) Pose = Pose * Skeleton.GetRefBonePose()[Bone];
			Points.Add(Pose.GetLocation());
			AddInfo(FString::Printf(TEXT("Default=%s Bone=%s RefPosition=%s"), Path, *Skeleton.GetBoneName(Index).ToString(), *Pose.GetLocation().ToString()));
		}
		for (int32 A = 0; A < Points.Num(); ++A)
			for (int32 B = A + 1; B < Points.Num(); ++B)
				TestTrue(TEXT("Default samples occupy distinct positions"), !Points[A].Equals(Points[B], 1.0));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierBoneSightPerceptionTest,
	"Outlier.Enemy.SightRuntime.RealPerception",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierBoneSightPerceptionTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	FWorld Fixture(true);
	if (!TestTrue(TEXT("Perception integration runs on a dedicated server"), Fixture.World->GetNetMode() == NM_DedicatedServer)) return false;
	UClass* TargetClass = LoadClass<AVECDrone>(nullptr, TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
	if (!TestNotNull(TEXT("Actual target BP"), TargetClass)) return false;
	AVECDrone* Target = Fixture.World->SpawnActor<AVECDrone>(TargetClass);
	AAIController* Observer = Fixture.World->SpawnActor<AAIController>();
	if (!Target || !Observer) return false;
	USkeletalMesh* Asset = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Enemy/VECDrone/Meshes/SKM_Drone_Rifle.SKM_Drone_Rifle"));
	if (!TestNotNull(TEXT("Actual drone body"), Asset)) return false;
	Target->GetMesh()->SetSkeletalMeshAsset(Asset);
	Target->GetMesh()->SetAnimInstanceClass(nullptr);
	Target->SetActorLocation(FVector(500, 0, 0));
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	if (!ShooterClass || !PartnerClass) return false;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(ShooterClass, FVector(500, 300, 0), FRotator::ZeroRotator, Spawn);
	APartnerCharacter* Partner = Fixture.World->SpawnActor<APartnerCharacter>(PartnerClass, FVector(500, -300, 0), FRotator::ZeroRotator, Spawn);
	if (!Shooter || !Partner) return false;
	for (ACharacter* Character : { static_cast<ACharacter*>(Shooter), static_cast<ACharacter*>(Partner) })
	{
		Character->GetMesh()->SetAnimInstanceClass(nullptr);
		Character->GetCharacterMovement()->DisableMovement();
	}
	Target->SetEnemyPossessed(true);
	UAIPerceptionComponent* Listener = NewObject<UAIPerceptionComponent>(Observer);
	Observer->SetPerceptionComponent(*Listener);
	UAISenseConfig_Sight* Config = NewObject<UAISenseConfig_Sight>(Listener);
	Config->SightRadius = Config->LoseSightRadius = 2000;
	Config->PeripheralVisionAngleDegrees = 180;
	Config->DetectionByAffiliation.bDetectEnemies = true;
	Config->DetectionByAffiliation.bDetectFriendlies = true;
	Config->DetectionByAffiliation.bDetectNeutrals = true;
	Listener->ConfigureSense(*Config);
	Listener->RegisterComponent();
	Listener->RequestStimuliListenerUpdate();
	UAIPerceptionSystem* Perception = UAIPerceptionSystem::GetCurrent(Fixture.World);
	if (!TestNotNull(TEXT("Real perception system"), Perception)) return false;
	TestTrue(TEXT("Register actual target source"), UAIPerceptionSystem::RegisterPerceptionStimuliSource(Fixture.World, UAISense_Sight::StaticClass(), Target));
	UAIPerceptionSystem::RegisterPerceptionStimuliSource(Fixture.World, UAISense_Sight::StaticClass(), Shooter);
	UAIPerceptionSystem::RegisterPerceptionStimuliSource(Fixture.World, UAISense_Sight::StaticClass(), Partner);
	const auto Advance = [&]
	{
		for (int32 Step = 0; Step < 12; ++Step)
		{
			++GFrameCounter;
			Fixture.World->Tick(LEVELTICK_All, 0.05f);
			Perception->Tick(0.05f);
		}
	};
	Advance();
	TArray<AActor*> Seen;
	Listener->GetCurrentlyPerceivedActors(UAISense_Sight::StaticClass(), Seen);
	TestTrue(TEXT("Actual Sight interface produces a perceived actor"), Seen.Contains(Target));
	TestTrue(TEXT("Shooter is perceived through its bone interface"), Seen.Contains(Shooter));
	TestTrue(TEXT("Partner is perceived through its bone interface"), Seen.Contains(Partner));
	AActor* Wall = Fixture.World->SpawnActor<AActor>();
	UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
	Wall->SetRootComponent(Box);
	Box->SetBoxExtent(FVector(10, 1000, 1000));
	Box->SetWorldLocation(FVector(250, 0, 0));
	Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	Box->SetCollisionResponseToAllChannels(ECR_Block);
	Box->RegisterComponent();
	Advance();
	Seen.Reset();
	Listener->GetCurrentlyPerceivedActors(UAISense_Sight::StaticClass(), Seen);
	TestFalse(TEXT("Real wall removes perceived sight without injected stimuli"), Seen.Contains(Target));
	TestFalse(TEXT("Real wall hides Shooter"), Seen.Contains(Shooter));
	TestFalse(TEXT("Real wall hides Partner"), Seen.Contains(Partner));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemyAlertHoldClockTest,
	"Outlier.Enemy.AlertHold.EventClockAndGates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemyAlertHoldClockTest::RunTest(const FString& Parameters)
{
	OutlierBoneSightTests::FWorld Fixture;
	AEnemyBase* Enemy = Fixture.World->SpawnActor<AEnemyBase>();
	if (!TestNotNull(TEXT("Enemy"), Enemy)) return false;
	Fixture.World->TimeSeconds = 10.0f;
	TestFalse(TEXT("No clue means no artificial hold"), Enemy->IsAlertHoldActive());
	TestTrue(TEXT("New event starts hold"), Enemy->RecordAlertClue(10.0));
	Enemy->EnterAlertFromPerception(FVector::ZeroVector);
	TestFalse(TEXT("Alert clear API cannot bypass minimum hold"), Enemy->CommitAlertToNonCombat());
	Fixture.World->TimeSeconds = 12.0f;
	TestFalse(TEXT("Duplicate cannot restart hold at reception time"), Enemy->RecordAlertClue(10.0));
	TestFalse(TEXT("Older event cannot move clock backward"), Enemy->RecordAlertClue(9.0));
	TestFalse(TEXT("Future event is invalid"), Enemy->RecordAlertClue(13.0));
	TestFalse(TEXT("Negative event is invalid"), Enemy->RecordAlertClue(-1.0));
	TestFalse(TEXT("Nonfinite event is invalid"), Enemy->RecordAlertClue(std::numeric_limits<double>::quiet_NaN()));
	TestTrue(TEXT("A new event updates hold"), Enemy->RecordAlertClue(12.0));
	Fixture.World->TimeSeconds = 15.99f;
	TestTrue(TEXT("New event holds until its original deadline"), Enemy->IsAlertHoldActive());
	Fixture.World->TimeSeconds = 16.0f;
	TestFalse(TEXT("Hold expires exactly at deadline"), Enemy->IsAlertHoldActive());
	TestTrue(TEXT("Expired hold allows existing clear path"), Enemy->CommitAlertToNonCombat());
	TestFalse(TEXT("Clear transition consumes clock"), Enemy->HasAlertClue());

	// 설정값과 사건 시각만 바꿔 경계값을 검사한다. 인지/피격 TTL을 대신하는 테스트가 아니다.
	FEnemyStat& Stat = const_cast<FEnemyStat&>(Enemy->GetRuntimeStat());
	for (float Invalid : { 0.0f, -1.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN() })
	{
		Stat.MinAlertHoldAfterClue = Invalid;
		Enemy->ClearAlertClue();
		Fixture.World->TimeSeconds = 20.0f;
		Enemy->RecordAlertClue(20.0);
		Fixture.World->TimeSeconds = 23.99f;
		TestTrue(TEXT("Invalid duration safely falls back to four seconds"), Enemy->IsAlertHoldActive());
		Fixture.World->TimeSeconds = 24.0f;
		TestFalse(TEXT("Fallback duration remains finite"), Enemy->IsAlertHoldActive());
	}
	Stat.MinAlertHoldAfterClue = 2.0f;
	Enemy->ClearAlertClue();
	Fixture.World->TimeSeconds = 30.0f;
	Enemy->RecordAlertClue(29.0);
	TestTrue(TEXT("Delayed event retains only remaining configured duration"), Enemy->IsAlertHoldActive());
	Fixture.World->TimeSeconds = 31.0f;
	TestFalse(TEXT("Delivery does not add a fresh duration"), Enemy->IsAlertHoldActive());
	Fixture.World->TimeSeconds = 40.0f;
	Enemy->RecordAlertClue(40.0);
	Enemy->EnterAlertFromPerception(FVector::ZeroVector);
	Enemy->EnterStun();
	Fixture.World->TimeSeconds = 41.0f;
	Enemy->RestoreStateAfterStun();
	TestTrue(TEXT("Short stun recovery retains the original remaining hold"), Enemy->IsAlertHoldActive());
	Fixture.World->TimeSeconds = 42.0f;
	TestFalse(TEXT("Recovery cannot restart hold"), Enemy->IsAlertHoldActive());
	Enemy->RecordAlertClue(42.0);
	Enemy->EnterStun();
	Fixture.World->TimeSeconds = 45.0f;
	Enemy->RestoreStateAfterStun();
	TestFalse(TEXT("Long stun does not pause the clue clock"), Enemy->IsAlertHoldActive());
	Enemy->EnterCombatFromRoom(FVector::ZeroVector, false);
	TestTrue(TEXT("Expired hold does not force Combat to end"), Enemy->GetCombatState() == EEnemyCombatState::Combat);
	Enemy->ClearAlertClue();
	Enemy->SetRole(ROLE_SimulatedProxy);
	TestFalse(TEXT("Client cannot advance server event clock"), Enemy->RecordAlertClue(45.0));
	Enemy->SetRole(ROLE_Authority);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemyAlertHoldHearingTest,
	"Outlier.Enemy.AlertHold.HearingAdoptionAndInvestigation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemyAlertHoldHearingTest::RunTest(const FString& Parameters)
{
	OutlierBoneSightTests::FWorld Fixture;
	AEnemyBase* Enemy = Fixture.World->SpawnActor<AEnemyBase>();
	AEnemyAIController* Controller = Fixture.World->SpawnActor<AEnemyAIController>();
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!Enemy || !Controller || !ShooterClass) return false;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(ShooterClass, FVector(500, 0, 0), FRotator::ZeroRotator);
	if (!TestNotNull(TEXT("Sound source"), Shooter)) return false;
	Controller->Possess(Enemy);
	FEnemyStat& Stat = const_cast<FEnemyStat&>(Enemy->GetRuntimeStat());
	Stat.MinAlertHoldAfterClue = 0.5f;
	Fixture.World->TimeSeconds = 10.0f;
	Enemy->EnterAlertFromPerception(FVector::ZeroVector);
	TestTrue(TEXT("Initial sound enters candidate storage"), Enemy->RecordHeardNoise(Shooter, FVector(100, 0, 0), 10.0));
	TestTrue(TEXT("Selected sound starts minimum hold"), Enemy->IsAlertHoldActive());
	Fixture.World->TimeSeconds = 11.0f;
	TestTrue(TEXT("Farther sound can be stored"), Enemy->RecordHeardNoise(Shooter, FVector(1000, 0, 0), 11.0));
	TestFalse(TEXT("Buffered unselected sound cannot extend hold"), Enemy->IsAlertHoldActive());
	Fixture.World->TimeSeconds = 12.0f;
	TestTrue(TEXT("Closer sound is accepted"), Enemy->RecordHeardNoise(Shooter, FVector(10, 0, 0), 12.0));
	TestTrue(TEXT("Newly adopted sound updates hold"), Enemy->IsAlertHoldActive());
	Fixture.World->TimeSeconds = 12.5f;
	Enemy->RefreshPerceptionGoal();
	TestFalse(TEXT("Goal reevaluation cannot restart hold"), Enemy->IsAlertHoldActive());
	FVector Destination;
	TestTrue(TEXT("Valid sound can start existing investigation"), Enemy->BeginNoiseInvestigation(Destination));
	Fixture.World->TimeSeconds = 20.0f;
	Controller->ResolveInitialAwarenessAlert();
	TestTrue(TEXT("Active investigation survives minimum hold expiry"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
	Enemy->EndNoiseInvestigation();
	Controller->ResolveInitialAwarenessAlert();
	TestTrue(TEXT("Finished investigation allows expired Alert to clear"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemySightAlertIntegrationTest,
	"Outlier.Enemy.SightRuntime.AlertAccumulationAndLifetime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemySightAlertIntegrationTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	FWorld Fixture;
	AEnemyBase* Enemy = Fixture.World->SpawnActor<AEnemyBase>();
	AEnemyAIController* Controller = Fixture.World->SpawnActor<AEnemyAIController>();
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	if (!Enemy || !Controller || !ShooterClass || !PartnerClass) return false;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(ShooterClass, FVector(500, 300, 0), FRotator::ZeroRotator, Spawn);
	APartnerCharacter* Partner = Fixture.World->SpawnActor<APartnerCharacter>(PartnerClass, FVector(500, -300, 0), FRotator::ZeroRotator, Spawn);
	if (!Shooter || !Partner) return false;
	Controller->Possess(Enemy);
	// 이 검사는 거리 곡선과 독립적인 기존 감소·경계·수명 계약을 고정 속도로 검증한다.
	const_cast<FEnemyStat&>(Enemy->GetRuntimeStat()).AwarenessNearFillDuration = 1.0f;
	const auto Stimulate = [&](AActor* Target, bool bVisible)
	{
		const FAIStimulus Stimulus(*GetDefault<UAISense_Sight>(), 1.0f,
			Target->GetActorLocation(), Enemy->GetActorLocation(),
			bVisible ? FAIStimulus::SensingSucceeded : FAIStimulus::SensingFailed);
		Controller->EnemyPerceptionComponent->RegisterStimulus(Target, Stimulus);
		Controller->EnemyPerceptionComponent->ProcessStimuli();
	};
	const auto Advance = [&](float Seconds)
	{
		// World의 큰 dt 제한에 걸리지 않도록 실제 서버 갱신 간격으로 시간을 진행한다.
		const int32 Steps = FMath::Max(1, FMath::CeilToInt(Seconds / 0.025f));
		const float Step = Seconds / Steps;
		for (int32 Index = 0; Index < Steps; ++Index)
		{
			++GFrameCounter;
			Fixture.World->Tick(LEVELTICK_TimeOnly, Step);
			Controller->ResolveInitialAwarenessAlert();
		}
	};
	const auto Progress = [&](AActor* Target)
	{
		const auto* State = Controller->AwarenessTargets.Find(Target);
		return State ? State->Progress.GetAwareness() : 0.0;
	};
	// 짧은 발견의 인지 감소와 최소 경계가 병렬로 흐르는지 실제 Controller 경로로 확인한다.
	Stimulate(Shooter, true);
	Advance(0.25f);
	Stimulate(Shooter, false);
	Advance(0.51f);
	TestEqual(TEXT("Quarter exposure decays to zero after half a second"), Progress(Shooter), 0.0);
	TestTrue(TEXT("Zero awareness still retains Alert"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
	Advance(3.4f);
	for (int32 Index = 0; Index < 100; ++Index) Controller->ResolveInitialAwarenessAlert();
	TestTrue(TEXT("Minimum hold remains active just before four seconds"), Enemy->IsAlertHoldActive());
	Advance(0.15f);
	TestTrue(TEXT("Repeated evaluation cannot postpone the original deadline"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);

	Stimulate(Shooter, true);
	Advance(0.6f);
	TestTrue(TEXT("Controller integrates 60% from world time"), FMath::IsNearlyEqual(Progress(Shooter), 0.6, 0.00001));
	for (int32 Index = 0; Index < 100; ++Index) Controller->ResolveInitialAwarenessAlert();
	TestTrue(TEXT("Repeated task evaluations cannot advance awareness"), FMath::IsNearlyEqual(Progress(Shooter), 0.6, 0.00001));
	Stimulate(Shooter, false);
	Advance(0.4f);
	TestTrue(TEXT("Concealment leaves 40% instead of resetting"), FMath::IsNearlyEqual(Progress(Shooter), 0.4, 0.00001));
	Stimulate(Partner, true);
	TestEqual(TEXT("Partner starts its own progress"), Progress(Partner), 0.0);
	Advance(0.2f);
	TestTrue(TEXT("Shooter decays while Partner accumulates"), FMath::IsNearlyEqual(Progress(Shooter), 0.3, 0.00001)
		&& FMath::IsNearlyEqual(Progress(Partner), 0.2, 0.00001));
	Controller->ForgetDetectionTarget(Partner);
	TestEqual(TEXT("Forgetting a target removes its progress"), Progress(Partner), 0.0);
	Advance(0.61f);
	TestTrue(TEXT("Zero awareness retains initial Alert until the clue deadline"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
	Advance(4.0f);
	TestTrue(TEXT("Expired hold clears Alert when no awareness remains"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);
	TestFalse(TEXT("Cleared lifetime cannot issue another transition"), Controller->ResolveInitialAwarenessAlert());

	FEnemyStat& Stat = const_cast<FEnemyStat&>(Enemy->GetRuntimeStat());
	Stat.AwarenessDecayDuration = 4.0f;
	Stimulate(Shooter, true);
	Advance(0.4f);
	Stimulate(Shooter, false);
	Advance(0.4f);
	TestTrue(TEXT("Runtime stat changes the linear decay rate"), FMath::IsNearlyEqual(Progress(Shooter), 0.3, 0.00001));
	Controller->ForgetDetectionTarget(Shooter);
	Controller->ResolveInitialAwarenessAlert();
	TestTrue(TEXT("Removed target does not erase the recent location clue"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
	Advance(4.0f);
	TestTrue(TEXT("Removed target cannot retain Alert after its original deadline"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);
	Stat.AwarenessDecayDuration = 2.0f;

	Stimulate(Shooter, true);
	Advance(0.2f);
	Enemy->EnterStun();
	TestEqual(TEXT("Stun immediately discards the previous exposure lifetime"), Controller->AwarenessTargets.Num(), 0);
	Stimulate(Shooter, false);
	Advance(0.4f);
	Enemy->RestoreStateAfterStun();
	Controller->ResolveInitialAwarenessAlert();
	TestTrue(TEXT("Hidden stun recovery retains the original minimum hold without old exposure"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
	Advance(4.0f);
	TestTrue(TEXT("Stun recovery does not restart the minimum hold"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);
	Stimulate(Partner, true);
	Advance(0.2f);
	Partner->Destroy();
	Controller->ResolveInitialAwarenessAlert();
	TestTrue(TEXT("Unobserved target death preserves the recent location clue"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
	Advance(4.0f);
	TestTrue(TEXT("Destroyed target cannot retain Alert beyond the clue deadline"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);

	Stat.AwarenessDecayDuration = 20.0f;
	Stimulate(Shooter, true);
	Advance(0.4f);
	Stimulate(Shooter, false);
	Advance(4.1f);
	TestFalse(TEXT("Minimum hold has expired while slow decay continues"), Enemy->IsAlertHoldActive());
	TestTrue(TEXT("Hold expiry does not discard remaining awareness"), Progress(Shooter) > 0.0
		&& Enemy->GetCombatState() == EEnemyCombatState::Alert);
	Advance(4.0f);
	TestTrue(TEXT("Slow decay eventually clears Alert"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);
	Stat.AwarenessDecayDuration = 2.0f;

	Stimulate(Shooter, true);
	Advance(0.6f);
	Stimulate(Shooter, false);
	Advance(0.4f);
	Stimulate(Shooter, true);
	Advance(0.61f);
	TestTrue(TEXT("Resumed awareness completes Combat through the existing commit boundary"), Enemy->IsInCombat());
	TestFalse(TEXT("Completion cannot be committed twice"), Controller->ResolveInitialAwarenessAlert());
	Controller->UnPossess();
	TestEqual(TEXT("Controller lifetime clears every target"), Controller->AwarenessTargets.Num(), 0);
	TestFalse(TEXT("Controller lifetime clears initial sight ownership"), Controller->bInitialAwarenessAlert);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemyDistanceAwarenessIntegrationTest,
	"Outlier.Enemy.SightRuntime.DistanceAwareness",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemyDistanceAwarenessIntegrationTest::RunTest(const FString& Parameters)
{
	OutlierBoneSightTests::FWorld Fixture;
	AEnemyBase* Enemy = Fixture.World->SpawnActor<AEnemyBase>();
	AEnemyAIController* Controller = Fixture.World->SpawnActor<AEnemyAIController>();
	AActor* Target = Fixture.World->SpawnActor<AActor>();
	if (!Enemy || !Controller || !Target) return false;
	USceneComponent* Root = NewObject<USceneComponent>(Target);
	Target->SetRootComponent(Root);
	Root->RegisterComponent();
	Controller->Possess(Enemy);
	const FVector Receiver(0, 0, 200);
	const auto ObserveAt = [&](double Time, const FVector& Position, bool bVisible)
	{
		Fixture.World->TimeSeconds = Time;
		Target->SetActorLocation(Position);
		Controller->ObserveInitialSight(*Enemy, *Target, bVisible, &Receiver);
	};
	const auto Progress = [&]()
	{
		return Controller->AwarenessTargets.FindChecked(Target).Progress.GetAwareness();
	};
	ObserveAt(0.0, Receiver + FVector(1500, 0, 0), true);
	ObserveAt(0.2, Receiver + FVector(300, 0, 0), true);
	TestTrue(TEXT("Controller preserves the previous far interval when the target approaches"), FMath::IsNearlyEqual(Progress(), 0.2, 0.00001));
	ObserveAt(0.3, Receiver + FVector(300, 0, 0), false);
	TestTrue(TEXT("Controller applies near acceleration only to the following visible interval"), FMath::IsNearlyEqual(Progress(), 0.6, 0.00001));
	const auto& HiddenState = Controller->AwarenessTargets.FindChecked(Target);
	const FVector LastSeen = HiddenState.LastSeenLocation;
	ObserveAt(0.5, Receiver + FVector(10000, 0, 0), false);
	TestTrue(TEXT("Hidden movement decays awareness without observing a new location"), FMath::IsNearlyEqual(Progress(), 0.5, 0.00001));
	TestTrue(TEXT("Hidden movement cannot update the sight snapshot"), Controller->AwarenessTargets.FindChecked(Target).LastSeenLocation.Equals(LastSeen));
	for (int32 Query = 0; Query < 100; ++Query) ObserveAt(0.5, Receiver, false);
	TestTrue(TEXT("Repeated controller observations cannot multiply elapsed time"), FMath::IsNearlyEqual(Progress(), 0.5, 0.00001));
	Controller->ResetInitialAwareness();
	ObserveAt(1.0, Receiver + FVector(0, 0, 900), true);
	ObserveAt(1.25, Receiver + FVector(0, 0, 900), true);
	TestTrue(TEXT("Controller uses 3D receiver distance for the interpolated rate"), FMath::IsNearlyEqual(Progress(), 0.4, 0.00001));
	Controller->UnPossess();
	TestEqual(TEXT("Unpossess clears distance observation ownership"), Controller->AwarenessTargets.Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemyHearingAwarenessIntegrationTest,
	"Outlier.Enemy.SightRuntime.HearingAccumulationAndLifetime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemyHearingAwarenessIntegrationTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	FWorld Fixture;
	AEnemyBase* Enemy = Fixture.World->SpawnActor<AEnemyBase>();
	AEnemyAIController* Controller = Fixture.World->SpawnActor<AEnemyAIController>();
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	if (!Enemy || !Controller || !ShooterClass || !PartnerClass) return false;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(ShooterClass, FVector(500, 300, 0), FRotator::ZeroRotator, Spawn);
	APartnerCharacter* Partner = Fixture.World->SpawnActor<APartnerCharacter>(PartnerClass, FVector(500, -300, 0), FRotator::ZeroRotator, Spawn);
	if (!Shooter || !Partner) return false;
	Controller->Possess(Enemy);
	// 시각/청각의 중복 합산과 수명을 검사한다. 거리별 속도는 별도 Controller 검사에서 다룬다.
	const_cast<FEnemyStat&>(Enemy->GetRuntimeStat()).AwarenessNearFillDuration = 1.0f;
	const FVector HeardLocation(300, 100, 0);
	const auto Hear = [&](AActor* Target, float Age = 0.0f)
	{
		FAIStimulus Sound(*GetDefault<UAISense_Hearing>(), 1.0f, HeardLocation, Enemy->GetActorLocation());
		Sound.SetStimulusAge(Age);
		Controller->HandleHearingStimulus(Enemy, Target, Sound);
	};
	const auto See = [&](bool bVisible)
	{
		const FAIStimulus Sight(*GetDefault<UAISense_Sight>(), 1.0f, Shooter->GetActorLocation(), Enemy->GetActorLocation(),
			bVisible ? FAIStimulus::SensingSucceeded : FAIStimulus::SensingFailed);
		Controller->EnemyPerceptionComponent->RegisterStimulus(Shooter, Sight);
		Controller->EnemyPerceptionComponent->ProcessStimuli();
	};
	const auto Advance = [&](float Seconds)
	{
		const int32 Steps = FMath::Max(1, FMath::CeilToInt(Seconds / 0.025f));
		for (int32 Index = 0; Index < Steps; ++Index)
		{
			++GFrameCounter;
			Fixture.World->Tick(LEVELTICK_TimeOnly, Seconds / Steps);
			Controller->ResolveInitialAwarenessAlert();
		}
	};
	const auto Progress = [&](AActor* Target)
	{
		const auto* State = Controller->AwarenessTargets.Find(Target);
		return State ? State->Progress.GetAwareness() : 0.0;
	};
	// 조사 후보가 가까운 소리로 가득 차도 새로 들은 대상의 인지 시간은 시작한다.
	for (int32 Index = 0; Index < 8; ++Index)
	{
		const FVector Nearby((Index & 1) ? 60 : -60, (Index & 2) ? 60 : -60, (Index & 4) ? 60 : -60);
		TestTrue(TEXT("Fill investigation candidates"), Enemy->RecordHeardNoise(Partner, Nearby, Fixture.World->GetTimeSeconds()));
	}
	Hear(Shooter);
	TestTrue(TEXT("Candidate admission cannot suppress hearing awareness"), Controller->AwarenessTargets.Contains(Shooter));
	Controller->ResetInitialAwareness();
	Enemy->ClearHeardNoise();
	See(true);
	Advance(0.4f);
	Hear(Shooter);
	Advance(0.1f);
	TestTrue(TEXT("Hearing does not add another 25% on top of sight"), FMath::IsNearlyEqual(Progress(Shooter), 0.5, 0.00001));
	See(false);
	Hear(Shooter);
	Advance(0.4f);
	TestTrue(TEXT("Hearing continues the same sight progress at quarter speed"), FMath::IsNearlyEqual(Progress(Shooter), 0.6, 0.00001));
	Hear(Partner);
	Advance(0.1f);
	TestTrue(TEXT("Partner hearing has its own progress"), FMath::IsNearlyEqual(Progress(Partner), 0.025, 0.00001));
	const double BeforeDuplicate = Progress(Shooter);
	for (int32 Index = 0; Index < 100; ++Index) { Hear(Shooter, 0.5f); Controller->ResolveInitialAwarenessAlert(); }
	TestEqual(TEXT("Old and duplicate inputs cannot multiply progress"), Progress(Shooter), BeforeDuplicate);
	Advance(0.2f);
	TestTrue(TEXT("Expiry splits hearing and decay inside the update"), FMath::IsNearlyEqual(Progress(Shooter), 0.525, 0.00001));
	Controller->UnPossess();
	TestEqual(TEXT("Controller reset clears both senses"), Controller->AwarenessTargets.Num(), 0);
	Controller->Possess(Enemy);
	Hear(Shooter, 0.6f);
	TestEqual(TEXT("A sound older than the hearing hold creates no awareness"), Controller->AwarenessTargets.Num(), 0);
	Shooter->SetActorLocation(FVector(10000, 0, 0));
	for (int32 Step = 0; Step < 16; ++Step)
	{
		Hear(Shooter);
		Advance(0.25f);
		if (Step < 15) TestFalse(TEXT("Continuous hearing cannot complete before four seconds"), Enemy->IsInCombat());
	}
	if (!Enemy->IsInCombat()) Advance(0.025f);
	TestTrue(TEXT("Hearing alone completes Combat"), Enemy->IsInCombat());
	TestTrue(TEXT("Completion remembers sound position instead of current actor position"), Enemy->GetLastKnownPlayerLocation().Equals(HeardLocation));
	TestFalse(TEXT("Hearing completion does not invent direct visibility"), Enemy->IsPlayerCurrentlyVisible());
	TestFalse(TEXT("Hearing completion does not grant hidden actor tracking"), Enemy->HasTrackableTarget());
	TestTrue(TEXT("Hearing completion enters existing investigation"), Enemy->IsNoiseInvestigationActive());
	TestTrue(TEXT("Investigation goal uses the heard coordinate"), Enemy->GetPerceptionGoal().Location.Equals(HeardLocation));
	TestFalse(TEXT("Completion cannot repeat"), Controller->ResolveInitialAwarenessAlert());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemyHearingStateTreeTest,
	"Outlier.Enemy.SightRuntime.DedicatedHearingStateTree",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemyHearingStateTreeTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	for (const TCHAR* Path : {
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"),
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"),
		TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C") })
	{
		FWorld Fixture(true);
		UClass* EnemyClass = LoadClass<AVECDrone>(nullptr, TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
		UClass* TargetClass = LoadClass<ACharacter>(nullptr, Path);
		if (!EnemyClass || !TargetClass) return false;
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AVECDrone* Enemy = Fixture.World->SpawnActor<AVECDrone>(EnemyClass, FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
		ACharacter* Target = Fixture.World->SpawnActor<ACharacter>(TargetClass, FVector(500, 0, 0), FRotator::ZeroRotator, Spawn);
		if (!Enemy || !Target) return false;
		if (AEnemyBase* Possessed = Cast<AEnemyBase>(Target)) Possessed->SetEnemyPossessed(true);
		for (ACharacter* Actor : { static_cast<ACharacter*>(Enemy), Target })
		{
			Actor->GetCharacterMovement()->DisableMovement();
			Actor->GetMesh()->SetAnimInstanceClass(nullptr);
		}
		AActor* Wall = Fixture.World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
		Wall->SetRootComponent(Box);
		Box->SetBoxExtent(FVector(10, 10000, 10000));
		Box->SetWorldLocation(FVector(250, 0, 0));
		Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		Box->RegisterComponent();
		UStateTreeComponent* Tree = Enemy->GetStateTreeComponent();
		UAIPerceptionSystem* Perception = UAIPerceptionSystem::GetCurrent(Fixture.World);
		if (!Tree || !Perception) return false;
		// 기본 청각 반경 500cm 안에 두되 벽 뒤 대상의 실제 좌표와는 구분한다.
		const FVector HeardLocation(400, 200, 0);
		for (int32 Frame = 0; Frame < 200 && !Enemy->IsInCombat(); ++Frame)
		{
			// 실제 Hearing 이벤트를 사용한다. 대상 위치와 소리 좌표를 나눠 숨은 대상 추적이 섞이지 않는지 확인한다.
			if (Frame % 10 == 0) UAISense_Hearing::ReportNoiseEvent(Fixture.World, HeardLocation, 1.0f, Target);
			++GFrameCounter;
			Fixture.World->Tick(LEVELTICK_All, 0.025f);
			Perception->Tick(0.025f);
			TestFalse(TEXT("Occlusion prevents actual sight throughout hearing acquisition"), Enemy->IsPlayerCurrentlyVisible());
			if (Frame == 80) TestTrue(TEXT("Two seconds of actual hearing remain in Alert"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
		}
		if (!Enemy->IsInCombat())
		{
			FEnemyHeardNoise Noise;
			AddInfo(FString::Printf(TEXT("Hearing fixture: Range=%.1f State=%s Enemy=%s Target=%s Heard=%d Tree=%s"),
				Enemy->GetRuntimeStat().HearingRange, *UEnum::GetValueAsString(Enemy->GetCombatState()),
				*Enemy->GetActorLocation().ToString(), *Target->GetActorLocation().ToString(), Enemy->TryGetHeardNoise(Noise),
				*FString::JoinBy(Tree->GetActiveStateNames(), TEXT("/"), [](FName Name) { return Name.ToString(); })));
		}
		if (!TestTrue(FString::Printf(TEXT("Actual Hearing and production Alert task reach Combat for %s"), Path), Enemy->IsInCombat())) return false;
		TestFalse(TEXT("Sound-only Combat has no tracked actor"), Enemy->HasTrackableTarget());
		TestTrue(TEXT("Sound-only Combat keeps the sound investigation"), Enemy->IsNoiseInvestigationActive());
		TestTrue(TEXT("Actual goal uses sound event location"), Enemy->GetPerceptionGoal().Location.Equals(HeardLocation));
		for (int32 Frame = 0; Frame < 4; ++Frame)
		{
			++GFrameCounter;
			Fixture.World->Tick(LEVELTICK_All, 0.025f);
		}
		TestFalse(TEXT("Deferred Combat event exits actual Alert branch"), Tree->GetActiveStateNames().Contains(TEXT("Alert")));
		TestFalse(TEXT("No direct sight or actor tracking is created by Combat transition"), Enemy->IsPlayerCurrentlyVisible() || Enemy->HasTrackableTarget());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemySightStateTreeTest,
	"Outlier.Enemy.SightRuntime.DedicatedStateTree",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemySightStateTreeTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	// 자극 주입 없이 실제 본 Trace→Perception 콜백→공용 Alert Task→상태 이벤트까지 검증한다.
	for (const TCHAR* TargetPath : {
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"),
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"),
		TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C") })
	{
		FWorld Fixture(true);
		UClass* EnemyClass = LoadClass<AVECDrone>(nullptr, TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
		UClass* TargetClass = LoadClass<ACharacter>(nullptr, TargetPath);
		if (!EnemyClass || !TargetClass) return false;
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AVECDrone* Enemy = Fixture.World->SpawnActor<AVECDrone>(EnemyClass, FVector::ZeroVector, FRotator::ZeroRotator, Spawn);
		ACharacter* Target = Fixture.World->SpawnActor<ACharacter>(TargetClass, FVector(500, 0, 0), FRotator::ZeroRotator, Spawn);
		if (!Enemy || !Target) return false;
		if (AEnemyBase* Possessed = Cast<AEnemyBase>(Target)) Possessed->SetEnemyPossessed(true);
		for (ACharacter* Actor : { static_cast<ACharacter*>(Enemy), Target })
		{
			Actor->GetCharacterMovement()->DisableMovement();
			Actor->GetMesh()->SetAnimInstanceClass(nullptr);
		}
		AEnemyAIController* Controller = Cast<AEnemyAIController>(Enemy->GetController());
		UStateTreeComponent* Tree = Enemy->GetStateTreeComponent();
		if (!TestNotNull(TEXT("Actual enemy AI controller"), Controller) || !TestNotNull(TEXT("Actual common StateTree component"), Tree)) return false;
		TestTrue(TEXT("Actual configured StateTree is running"), Tree->GetStateTreeRunStatus() == EStateTreeRunStatus::Running);
		UAIPerceptionSystem* Perception = UAIPerceptionSystem::GetCurrent(Fixture.World);
		UAIPerceptionSystem::RegisterPerceptionStimuliSource(Fixture.World, UAISense_Sight::StaticClass(), Target);
		const auto Step = [&]
		{
			++GFrameCounter;
			Fixture.World->Tick(LEVELTICK_All, 0.025f);
			Perception->Tick(0.025f);
		};
		for (int32 Index = 0; Index < 40 && Enemy->GetCombatState() != EEnemyCombatState::Alert; ++Index) Step();
		if (!TestTrue(FString::Printf(TEXT("Actual bone perception enters Alert for %s"), TargetPath), Enemy->GetCombatState() == EEnemyCombatState::Alert)) return false;
		// 근거리 인지의 최단 시간(0.25초)보다 짧게 노출한다. 기존 0.4초는 새 곡선에서 이미 발견 완료다.
		for (int32 Index = 0; Index < 4; ++Index) Step();
		TestTrue(TEXT("Partial exposure has not committed Combat"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
		TestTrue(TEXT("Production common tree selects Alert"), Tree->GetActiveStateNames().Contains(TEXT("Alert")));
		AActor* Wall = Fixture.World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
		Wall->SetRootComponent(Box);
		Box->SetBoxExtent(FVector(10, 1000, 1000));
		Box->SetWorldLocation(FVector(250, 0, 0));
		Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		Box->RegisterComponent();
		for (int32 Index = 0; Index < 72; ++Index) Step();
		TestFalse(TEXT("Real obstruction removes direct visibility"), Enemy->IsPlayerCurrentlyVisible());
		TestTrue(TEXT("Zero awareness retains Alert before minimum deadline"), Enemy->GetCombatState() == EEnemyCombatState::Alert);
		TestTrue(TEXT("Production tree retains Alert while minimum hold is active"), Tree->GetActiveStateNames().Contains(TEXT("Alert")));
		for (int32 Index = 0; Index < 120 && Enemy->GetCombatState() == EEnemyCombatState::Alert; ++Index) Step();
		TestTrue(TEXT("Original clue deadline permits Alert clear"), Enemy->GetCombatState() == EEnemyCombatState::NonCombat);
		Step(); Step();
		TestFalse(TEXT("Deferred clear event leaves production Alert state"), Tree->GetActiveStateNames().Contains(TEXT("Alert")));
		// 경계 탐색으로 실제 시야가 바뀌었으므로 현재 전방에 다시 노출한다.
		// 옛 위치가 시야 밖인 상태에서 벽만 없애면 재발견 입력이 되지 않는다.
		Target->SetActorLocation(Enemy->GetActorLocation()
			+ FRotator(0.0f, Enemy->GetViewRotation().Yaw, 0.0f).Vector() * 500.0f);
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		const FEnemyStat& Stat = Enemy->GetRuntimeStat();
		const double ExpectedFillDuration = OutlierEnemySight::ResolveSightFillDuration(
			FVector::Distance(Enemy->GetPawnViewLocation(), Target->GetActorLocation()),
			Stat.AwarenessNearFillDuration, Stat.AwarenessFillDuration, Stat.AwarenessNearDistance, Stat.AwarenessFarDistance);
		const double RediscoveryStartedAt = Fixture.World->GetTimeSeconds();
		for (int32 Index = 0; Index < 80 && !Enemy->IsInCombat(); ++Index) Step();
		TestTrue(TEXT("Real rediscovery fills awareness and enters Combat"), Enemy->IsInCombat());
		TestTrue(TEXT("Actual perception and production tree respect the distance fill duration within evaluation latency"),
			Fixture.World->GetTimeSeconds() - RediscoveryStartedAt <= ExpectedFillDuration + 0.15);
		Step(); Step();
		TestFalse(TEXT("Combat event exits production Alert state"), Tree->GetActiveStateNames().Contains(TEXT("Alert")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierBoneSightDedicatedPoseTest,
	"Outlier.Enemy.SightRuntime.DedicatedPoseAndPolicies",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierBoneSightDedicatedPoseTest::RunTest(const FString& Parameters)
{
	using namespace OutlierBoneSightTests;
	FWorld Fixture(true);
	if (!TestTrue(TEXT("Actual dedicated server world with a NetDriver"), Fixture.World->GetNetMode() == NM_DedicatedServer && Fixture.World->GetNetDriver())) return false;
	UClass* Class = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!Class) return false;
	FActorSpawnParameters Spawn;
	Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(Class, FVector(0, 0, 1000), FRotator::ZeroRotator, Spawn);
	APlayerController* Controller = Fixture.World->SpawnActor<APlayerController>();
	if (!Shooter || !Controller) return false;
	Controller->Possess(Shooter);
	Shooter->GetCharacterMovement()->DisableMovement();
	// 실제 원격 소유 Pawn처럼 포즈 진행은 ServerMove가 맡고, 메시 Tick은 본 평가를 맡긴다.
	// Sight가 이 엔진 스케줄을 바꾸거나 애니메이션 시간을 추가 진행해서는 안 된다.
	Controller->AcknowledgedPawn = Shooter;
	Shooter->GetMesh()->bOnlyAllowAutonomousTickPose = true;
	float MoveTime = 0.0f;
	UClass* RifleClass = LoadClass<AWeaponBase>(nullptr, TEXT("/Game/Blueprints/Weapon/BP_Rifle.BP_Rifle_C"));
	UClass* PistolClass = LoadClass<AWeaponBase>(nullptr, TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"));
	if (!TestNotNull(TEXT("Production rifle class"), RifleClass)
		|| !TestNotNull(TEXT("Production pistol class"), PistolClass)) return false;
	AWeaponBase* Rifle = Fixture.World->SpawnActor<AWeaponBase>(RifleClass, Spawn);
	AWeaponBase* Pistol = Fixture.World->SpawnActor<AWeaponBase>(PistolClass, Spawn);
	if (!Rifle || !Pistol) return false;
	FCanBeSeenFromContext Context;
	Context.ObserverLocation = FVector(1000, 0, 1200);
	FVector Seen;
	int32 Sync = 0, Async = 0;
	float Strength = 0;
	const auto Query = [&]
	{
		Sync = Async = 0;
		return Shooter->CanBeSeenFrom(Context, Seen, Sync, Async, Strength);
	};
	int32 Finalizations = 0;
	USkeletalMeshComponent* Mesh = Shooter->GetMesh();
	const FDelegateHandle Counter = Mesh->RegisterOnBoneTransformsFinalizedDelegate(
		FOnBoneTransformsFinalizedMultiCast::FDelegate::CreateLambda([&] { ++Finalizations; }));
	const auto Advance = [&](int32 Frames)
	{
		for (int32 Frame = 0; Frame < Frames; ++Frame)
		{
			Query();
			++GFrameCounter;
			MoveTime += 1.0f / 60.0f;
			FCharacterNetworkMoveData Move;
			Move.TimeStamp = MoveTime;
			Move.ControlRotation = FRotator::ZeroRotator;
			Move.Location = Shooter->GetActorLocation();
			Move.MovementMode = Shooter->GetCharacterMovement()->PackNetworkMovementMode();
			Move.CompressedMoveFlags = Shooter->GetCharacterMovement()->bWantsToCrouch
				? FSavedMove_Character::FLAG_WantsToCrouch : 0;
			Shooter->GetCharacterMovement()->ServerMove_PerformMovement(Move);
			Fixture.World->Tick(LEVELTICK_All, 1.0f / 60.0f);
		}
	};
	for (const bool bSuit : { true, false })
	{
		if (!TestTrue(TEXT("Production Suit presentation changes"), Shooter->SetSuitPresentation(bSuit))) continue;
		Shooter->AFirstPersonCharacter::EquipWeapon(bSuit ? Rifle : Pistol);
		Shooter->RefreshWeaponMode();
		Advance(15);
		TestTrue(TEXT("Unrendered dedicated bones become visible through normal world ticks"), Query() == UAISense_Sight::EVisibilityResult::Visible);
		TestEqual(TEXT("All registered bones are traced"), Sync, Shooter->ResolveSightBoneRegistration().GetBoneIndices().Num());
		const int32 Before = Finalizations;
		const double Start = FPlatformTime::Seconds();
		for (int32 Observer = 0; Observer < 100; ++Observer) Query();
		AddInfo(FString::Printf(TEXT("Suit=%d 100ObserverQueriesMs=%.4f Traces=%d PoseFinalizations=%d"), bSuit, (FPlatformTime::Seconds() - Start) * 1000, Sync * 100, Finalizations - Before));
		TestEqual(TEXT("Repeated observers do not evaluate extra animation poses"), Finalizations, Before);
		const FVector NeutralHead = Mesh->GetBoneTransform(Shooter->ResolveSightBoneRegistration().GetBoneIndices()[0]).GetLocation();
		for (const float Lean : { -1.0f, 1.0f, 0.0f })
		{
			Shooter->SetLeanTarget(Lean, false);
			Advance(30);
			TestTrue(TEXT("Fixture actually reaches the requested resolved Lean"), FMath::IsNearlyEqual(Shooter->GetCurrentLeanAlpha(), Lean, 0.05f));
			TestTrue(TEXT("Lean visibility uses current animated TP bones"), Query() == UAISense_Sight::EVisibilityResult::Visible);
			const int32 Head = Shooter->ResolveSightBoneRegistration().GetBoneIndices()[0];
			TestTrue(TEXT("Reported sight location matches evaluated world bone"), Seen.Equals(Mesh->GetBoneTransform(Head).GetLocation(), 0.01));
			if (Lean != 0.0f) TestTrue(TEXT("Actual TP head moves with Lean"), !Seen.Equals(NeutralHead, 1.0));
		}
		Shooter->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
		Shooter->HandleCrouchPressed();
		Shooter->GetCharacterMovement()->Crouch(false);
		Advance(10);
		TestTrue(TEXT("Fixture actually enters crouch"), Shooter->bIsCrouched);
		TestTrue(TEXT("Crouched pose remains a valid bone sample"), Query() == UAISense_Sight::EVisibilityResult::Visible);
		Shooter->GetCharacterMovement()->UnCrouch(false);
		Shooter->HandleCrouchReleased();
		Shooter->GetCharacterMovement()->DisableMovement();
		UAnimInstance* Animation = Mesh->GetAnimInstance();
		UAnimMontage* Montage = Shooter->GetThirdPersonMeleeAttackMontage();
		if (TestNotNull(TEXT("Production TP action montage"), Montage) && TestNotNull(TEXT("Production TP AnimInstance"), Animation))
		{
			TestTrue(TEXT("Actual montage starts"), Animation->Montage_Play(Montage) > 0.0f);
			Advance(5);
			const float Position = Animation->Montage_GetPosition(Montage);
			TestTrue(TEXT("Normal world ticks advance montage time"), Position > 0.0f);
			for (int32 Observer = 0; Observer < 20; ++Observer) Query();
			TestEqual(TEXT("Sight calls do not advance montage time"), Animation->Montage_GetPosition(Montage), Position);
			TestTrue(TEXT("Montage pose is sampled by sight"), Query() == UAISense_Sight::EVisibilityResult::Visible);
			Animation->Montage_Stop(0.0f);
		}
	}
	Shooter->SetMeleeTracePoseRefreshEnabled(true);
	Shooter->BoneSight.Shutdown();
	TestTrue(TEXT("Sight release preserves active melee refresh"), Mesh->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones);
	Query();
	Shooter->SetMeleeTracePoseRefreshEnabled(false);
	TestTrue(TEXT("Melee release preserves active sight refresh"), Mesh->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones);
	Shooter->BoneSight.Shutdown();
	TestTrue(TEXT("Both released preserve dedicated locomotion notifies"), Mesh->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPose);
	Mesh->UnregisterOnBoneTransformsFinalizedDelegate(Counter);
	return true;
}

namespace OutlierFootstepTests
{
	struct FRemoteWorld : OutlierBoneSightTests::FWorld
	{
		TArray<AShooterCharacter*> Shooters;
		TArray<APlayerController*> Controllers;
		float MoveTime = 0;
		bool bMoving = true;

		FRemoteWorld() : FWorld(true) {}

		bool Initialize(FAutomationTestBase& Test, bool bSuit, bool bSprint, int32 Count)
		{
			if (!Test.TestEqual(TEXT("Footsteps use a dedicated NetDriver world"), World->GetNetMode(), NM_DedicatedServer)) return false;
			AActor* Floor = World->SpawnActor<AActor>();
			UBoxComponent* Box = NewObject<UBoxComponent>(Floor);
			Floor->SetRootComponent(Box);
			Box->SetBoxExtent(FVector(10000, 10000, 40));
			Box->SetWorldLocation(FVector(0, 0, -40));
			Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Box->SetCollisionResponseToAllChannels(ECR_Block);
			Box->RegisterComponent();
			UClass* Class = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
			if (!Test.TestNotNull(TEXT("Production Shooter BP"), Class)) return false;
			FActorSpawnParameters Spawn;
			Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				AShooterCharacter* Shooter = World->SpawnActor<AShooterCharacter>(Class, FVector(0, 200 + Index * 800, 100), FRotator::ZeroRotator, Spawn);
				APlayerController* Controller = World->SpawnActor<APlayerController>();
				if (!Shooter || !Controller) return false;
				Controller->Possess(Shooter);
				Controller->AcknowledgedPawn = Shooter;
				if (!Test.TestTrue(TEXT("Production Suit presentation applies"), Shooter->SetSuitPresentation(bSuit))) return false;
				Shooter->GetMesh()->bOnlyAllowAutonomousTickPose = true;
				Shooter->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
				Shooters.Add(Shooter);
				Controllers.Add(Controller);
			}
			// 준비/낙하/최근 렌더 판정 구간을 측정에서 제외한다. 원격 포즈 조건은 그대로 유지한다.
			bMoving = false;
			for (int32 Frame = 0; Frame < 90; ++Frame) Step();
			if (bSprint)
			{
				for (AShooterCharacter* Shooter : Shooters)
				{
					UShooterCharacterMovementComponent* Movement = CastChecked<UShooterCharacterMovementComponent>(Shooter->GetCharacterMovement());
					Movement->ApplyActionInput(Movement->GetActionInputRequest() + 1, Movement->GetMovementInputEpoch(), true, false);
				}
			}
			bMoving = true;
			return true;
		}

		void Step(int32 MovesPerFrame = 1)
		{
			++GFrameCounter;
			for (int32 Move = 0; Move < MovesPerFrame; ++Move)
			{
				MoveTime += 1.0f / (60 * MovesPerFrame);
				for (int32 Index = 0; Index < Shooters.Num(); ++Index)
				{
					AShooterCharacter* Shooter = Shooters[Index];
					UCharacterMovementComponent* Movement = Shooter->GetCharacterMovement();
					// 감지 반경 안에서 왕복한다. 이동과 포즈 진행은 실제 ServerMove가 담당한다.
					float Direction = Shooter->GetActorForwardVector().X >= 0 ? 1.0f : -1.0f;
					if (Shooter->GetActorLocation().X > 80) Direction = -1;
					if (Shooter->GetActorLocation().X < -80) Direction = 1;
					FCharacterNetworkMoveData Data;
					Data.TimeStamp = MoveTime;
					Data.ControlRotation = FRotator(0, Direction > 0 ? 0 : 180, 0);
					Data.Location = Shooter->GetActorLocation();
					Data.MovementMode = Movement->PackNetworkMovementMode();
					Data.Acceleration = bMoving ? FVector(Direction * Movement->GetMaxAcceleration(), 0, 0) : FVector::ZeroVector;
					Movement->ServerMove_PerformMovement(Data);
				}
			}
			World->Tick(LEVELTICK_All, 1.0f / 60.0f);
			if (UAIPerceptionSystem* Perception = UAIPerceptionSystem::GetCurrent(World)) Perception->Tick(1.0f / 60.0f);
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FShooterFootstepRemoteGenerationTest,
	"Outlier.Shooter.Footsteps.RemoteGeneration", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FShooterFootstepRemoteGenerationTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	for (bool bSuit : { false, true })
	for (bool bSprint : { false, true })
	{
		OutlierFootstepTests::FRemoteWorld Fixture;
		if (!Fixture.Initialize(*this, bSuit, bSprint, 1)) return false;
		AShooterCharacter* Shooter = Fixture.Shooters[0];
		USkeletalMeshComponent* Mesh = Shooter->GetMesh();
		int32 Reports = 0, OtherMeshReports = 0;
		const FDelegateHandle Handle = OutlierFootstepTesting::Reported().AddLambda([&](USkeletalMeshComponent* Source, const FVector& Location)
		{
			if (Source->GetOwner() != Shooter) return;
			++Reports;
			if (Source != Mesh) ++OtherMeshReports;
		});
		ON_SCOPE_EXIT { OutlierFootstepTesting::Reported().Remove(Handle); };
		// 원래 정책에서 실제 Notify가 끊기는지 대조한다. 테스트는 소음 이벤트를 직접 주입하지 않는다.
		Mesh->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickMontagesWhenNotRendered;
		for (int32 Frame = 0; Frame < 180; ++Frame) Fixture.Step();
		const int32 Before = Reports;
		Shooter->SetMeleeTracePoseRefreshEnabled(true);
		Shooter->SetMeleeTracePoseRefreshEnabled(false);
		TestTrue(TEXT("Production release keeps locomotion pose updates"), Mesh->VisibilityBasedAnimTickOption == EVisibilityBasedAnimTickOption::AlwaysTickPose);
		UClass* EnemyClass = LoadClass<AVECDrone>(nullptr, TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
		if (!TestNotNull(TEXT("Production hearing enemy BP"), EnemyClass)) return false;
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AVECDrone* Enemy = Fixture.World->SpawnActor<AVECDrone>(EnemyClass, FVector(0, 0, 100), FRotator::ZeroRotator, Spawn);
		if (!TestNotNull(TEXT("Actual hearing enemy spawns"), Enemy)) return false;
		Enemy->GetCharacterMovement()->SetComponentTickEnabled(false);
		AEnemyAIController* AI = CastChecked<AEnemyAIController>(Enemy->GetController());
		// 시야 요청이 서버 포즈를 강제로 활성화해 결함을 가리지 않게 한다. 청각과 실제 트리는 그대로 실행한다.
		AI->GetPerceptionComponent()->SetSenseEnabled(UAISense_Sight::StaticClass(), false);
		bool bHeard = false, bAlerted = false;
		for (int32 Frame = 0; Frame < 240; ++Frame)
		{
			Fixture.Step();
			FEnemyHeardNoise Noise;
			bHeard |= Enemy->TryGetHeardNoise(Noise) && Noise.Source.Get() == Shooter;
			bAlerted |= Enemy->GetCombatState() == EEnemyCombatState::Alert || Enemy->GetCombatState() == EEnemyCombatState::Combat;
		}
		AddInfo(FString::Printf(TEXT("[FootstepGeneration] Suit=%d Sprint=%d OldReports=%d NewReports=%d Speed=%.1f Mesh=%s Anim=%s"),
			bSuit, bSprint, Before, Reports - Before, Shooter->GetVelocity().Size2D(), *GetNameSafe(Mesh->GetSkeletalMeshAsset()), *GetNameSafe(Mesh->GetAnimClass())));
		TestTrue(TEXT("Actual remote locomotion emits server footsteps"), Reports - Before > 0);
		TestEqual(TEXT("Only authoritative TP mesh reports footsteps"), OtherMeshReports, 0);
		TestTrue(TEXT("Actual Hearing receives the authored footsteps"), bHeard);
		TestTrue(TEXT("Actual StateTree reacts to footsteps without direct sight"), bAlerted);
		TestFalse(TEXT("Footsteps cannot manufacture direct sight"), Enemy->IsPlayerCurrentlyVisible());
		TestFalse(TEXT("Footsteps cannot grant live actor tracking"), Enemy->HasTrackableTarget());
		Fixture.bMoving = false;
		for (int32 Frame = 0; Frame < 120; ++Frame) Fixture.Step();
		const int32 Settled = Reports;
		for (int32 Frame = 0; Frame < 120; ++Frame) Fixture.Step();
		TestEqual(TEXT("Stationary Shooter emits no continuing footsteps"), Reports, Settled);
	}
	return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FShooterFootstepPerformanceTest,
	"Outlier.Shooter.Footsteps.Performance", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FShooterFootstepPerformanceTest::RunTest(const FString& Parameters)
{
	TGuardValue<uint64> FrameGuard(GFrameCounter, GFrameCounter);
	FString Csv = TEXT("Suit,Motion,Players,Trial,Policy,Frames,MillisecondsPerFrame,FootstepReports\n");
	for (bool bSuit : { false, true })
	for (int32 Motion : { 0, 1, 2 })
	for (int32 Players : { 1, 4 })
	{
		OutlierFootstepTests::FRemoteWorld Fixture;
		if (!Fixture.Initialize(*this, bSuit, Motion == 2, Players)) return false;
		Fixture.bMoving = Motion != 0;
		for (int32 Trial = 0; Trial < 5; ++Trial)
		for (int32 Order = 0; Order < 2; ++Order)
		{
			// 실행 순서를 번갈아 바꿔 캐시·시간 경과가 한 정책에만 유리하지 않도록 한다.
			const bool bAfter = ((Trial + Order) % 2) != 0;
			for (AShooterCharacter* Shooter : Fixture.Shooters)
				Shooter->GetMesh()->VisibilityBasedAnimTickOption = bAfter
					? EVisibilityBasedAnimTickOption::AlwaysTickPose : EVisibilityBasedAnimTickOption::OnlyTickMontagesWhenNotRendered;
			for (int32 Frame = 0; Frame < 60; ++Frame) Fixture.Step();
			int32 Reports = 0;
			const FDelegateHandle Handle = OutlierFootstepTesting::Reported().AddLambda([&](USkeletalMeshComponent* Mesh, const FVector& Location)
			{
				if (Mesh->GetWorld() == Fixture.World) ++Reports;
			});
			constexpr int32 Frames = 300;
			const double Start = FPlatformTime::Seconds();
			for (int32 Frame = 0; Frame < Frames; ++Frame) Fixture.Step();
			const double Milliseconds = (FPlatformTime::Seconds() - Start) * 1000.0 / Frames;
			OutlierFootstepTesting::Reported().Remove(Handle);
			Csv += FString::Printf(TEXT("%d,%s,%d,%d,%s,%d,%.6f,%d\n"), bSuit, Motion == 0 ? TEXT("Idle") : Motion == 1 ? TEXT("Walk") : TEXT("Run"), Players, Trial,
				bAfter ? TEXT("After") : TEXT("Before"), Frames, Milliseconds, Reports);
		}
	}
	const FString Path = FPaths::ProjectSavedDir() / TEXT("FootstepHearingValidation/Performance.csv");
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
	TestTrue(TEXT("Performance samples saved"), FFileHelper::SaveStringToFile(Csv, *Path));
	AddInfo(FString::Printf(TEXT("[FootstepPerformance] CSV=%s; dedicated remote ServerMove + WorldTick, 60Hz, 300 frames/sample, 5 alternating trials. Editor NullRHI CPU wall time; not a packaged load benchmark."), *FPaths::ConvertRelativePathToFull(Path)));
	return !HasAnyErrors();
}

#endif
