#if WITH_DEV_AUTOMATION_TESTS

#include "OutlierEditor/Tests/SuitInteractionTestActors.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Animation/Skeleton.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Curves/CurveFloat.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EnvironmentQuery/EnvQueryManager.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "FirstPerson/PlayerRelocationEQS.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "UObject/StrongObjectPtr.h"
#include "EngineUtils.h"
#include "Misc/AutomationTest.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "AbilitySystemComponent.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "TimerManager.h"
#include "ReferenceSkeleton.h"
#include "OutlierPlayerState.h"
#include "PostProcess/OutlierPostProcessVolume.h"
#include "Save/OutlierCheckpointSnapshot.h"
#include "Shooter/ShooterCharacter.h"
#include "Shooter/ShooterAnimInstance.h"
#include "Shooter/ShooterFirstPersonAnimInstance.h"
#include "Shooter/ShooterCombatComponent.h"
#include "Shooter/ShooterCharacterMovementComponent.h"
#include "Shooter/ShooterMovementComponent.h"
#include "Shooter/Anim/ProceduralAnimValues.h"
#include "Shooter/ShooterInventoryComponent.h"
#include "UObject/UnrealType.h"
#include "AmmoUI.h"
#include "AbilityIconUI.h"
#include "LocalPlayerUISubSystem.h"
#include "MainUIBase.h"
#include "Engine/LocalPlayer.h"
#include "Misc/ScopeExit.h"
#include "Shooter/ShooterPlayerController.h"
#include "Drone/Partner/PartnerCombatComponent.h"
#include "Components/Image.h"
#include "Engine/Texture2D.h"
#include "Materials/Material.h"

namespace
{
struct FScopedSuitInteractionTestWorld
{
	UWorld* World = nullptr;
	UGameInstance* Instance = nullptr;
	uint64 LastSimulatedFrame = 0;

	bool Initialize(FAutomationTestBase& Test)
	{
		const FName WorldName = MakeUniqueObjectName(
			nullptr,
			UWorld::StaticClass(),
			NAME_None,
			EUniqueObjectNameOptions::GloballyUnique);
		FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
		World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
		if (!Test.TestNotNull(TEXT("Transient Suit interaction world is created"), World))
		{
			return false;
		}

		World->AddToRoot();
		WorldContext.SetCurrentWorld(World);
		Instance = NewObject<UGameInstance>(GEngine);
		World->SetGameInstance(Instance);
		Instance->OnWorldChanged(nullptr, World);
		Instance->Init();
		World->CreateAISystem();
		if (!Test.TestTrue(TEXT("Transient Suit world creates an authority game mode"), World->SetGameMode(FURL())))
		{
			return false;
		}
		World->InitializeActorsForPlay(FURL());
		return true;
	}
	void CompleteQueries()
	{
		// 비동기 목적지 응답만 처리한다. 암전 최소 시간이나 준비 timeout은 진행하지 않는다.
		for (int32 Index = 0; Index < 100; ++Index)
			UEnvQueryManager::GetCurrent(World)->Tick(0.01f);
	}

	void AdvanceTime(float Duration, TFunction<void()> BeforeTick = {})
	{
		// 동기 테스트는 엔진 프레임을 넘기지 않는다. TimerManager의 프레임당 1회 Tick 제한을
		// 피하도록 테스트 프레임을 진행하고, 종료 시 전역 카운터를 원래 값으로 복구한다.
		TGuardValue<uint64> RestoreFrameCounter(GFrameCounter, GFrameCounter);
		// 같은 월드의 다음 호출도 새 프레임이어야 한다. 번호를 재사용하면 Actor/Component의
		// TickVisitedGFrameCounter와 충돌하여 월드 시간만 흐르고 실제 이동 Tick은 생략된다.
		GFrameCounter = FMath::Max(GFrameCounter, LastSimulatedFrame);
		// 첫 Tick은 Pending 타이머를 활성화한다. 큰 Delta 한 번 대신 작은 프레임들로 만료까지 진행한다.
		constexpr float Step = 1.0f / 60.0f;
		for (float Remaining = Duration; Remaining > KINDA_SMALL_NUMBER; Remaining -= Step)
		{
			++GFrameCounter;
			if (BeforeTick) BeforeTick();
			World->Tick(LEVELTICK_All, FMath::Min(Step, Remaining));
		}
		LastSimulatedFrame = GFrameCounter;
	}

	void Shutdown()
	{
		if (!World)
		{
			return;
		}

		if (World->AreActorsInitialized())
		{
			for (AActor* Actor : FActorRange(World))
			{
				if (Actor)
				{
					Actor->RouteEndPlay(EEndPlayReason::LevelTransition);
				}
			}
		}

		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		if (Instance) Instance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		if (World->IsRooted())
		{
			World->RemoveFromRoot();
		}
		World = nullptr;
	}

	~FScopedSuitInteractionTestWorld()
	{
		Shutdown();
	}
};

template <typename TObjectType>
TObjectType* ReadObjectProperty(const UObject* Object, FName PropertyName)
{
	const FObjectProperty* Property = Object
		? FindFProperty<FObjectProperty>(Object->GetClass(), PropertyName)
		: nullptr;
	return Property
		? Cast<TObjectType>(Property->GetObjectPropertyValue_InContainer(Object))
		: nullptr;
}

bool LoadSuitPresentationConfiguration(FAutomationTestBase& Test, FShooterPresentationConfiguration& Configuration)
{
	Configuration.FirstPersonMesh = LoadObject<USkeletalMesh>(nullptr,
		TEXT("/Game/Characters/1P/Suit/1_Meshes/SKM_Player1_POV01.SKM_Player1_POV01"));
	Configuration.FirstPersonAnimClass = LoadClass<UAnimInstance>(nullptr,
		TEXT("/Game/Characters/1P/Suit/1_Meshes/Animations/ABP_FPS_ShooterArm.ABP_FPS_ShooterArm_C"));
	Configuration.ThirdPersonMesh = LoadObject<USkeletalMesh>(nullptr,
		TEXT("/Game/Characters/1P/Suit/3_Meshes/SKM_Player_01.SKM_Player_01"));
	Configuration.ThirdPersonAnimClass = LoadClass<UAnimInstance>(nullptr,
		TEXT("/Game/Characters/1P/Suit/3_Meshes/Animations/ABP_Shooter.ABP_Shooter_C"));
	FString Error;
	if (!Test.TestTrue(TEXT("Explicit Suit test assets form valid Mesh/ABP pairs"), Configuration.Validate(Error)))
	{
		Test.AddError(Error);
		return false;
	}
	return true;
}

bool ValidatePresentationAssetMontage(FAutomationTestBase& Test, const FString& Label,
	UAnimMontage* Montage, USkeletalMesh* MeshAsset, bool bRequired, const TArray<FName>& RequiredSections)
{
	if (!Montage)
	{
		return !bRequired || Test.TestNotNull(*Label, Montage);
	}

	bool bValid = Test.TestTrue(*(Label + TEXT(" has animation tracks")), !Montage->SlotAnimTracks.IsEmpty());
	USkeleton* MontageSkeleton = Montage->GetSkeleton();
	bValid &= Test.TestTrue(*(Label + TEXT(" matches the presentation Skeleton")),
		MeshAsset && MontageSkeleton && MontageSkeleton->IsCompatibleMesh(MeshAsset, false));
	for (const FSlotAnimationTrack& Track : Montage->SlotAnimTracks)
	{
		bValid &= Test.TestTrue(*(Label + TEXT(" registers Slot ") + Track.SlotName.ToString()),
			MontageSkeleton && MontageSkeleton->ContainsSlotName(Track.SlotName));
		bValid &= Test.TestTrue(*(Label + TEXT(" has animation segments in Slot ") + Track.SlotName.ToString()),
			!Track.AnimTrack.AnimSegments.IsEmpty());
	}
	for (const FName Section : RequiredSections)
	{
		bValid &= Test.TestTrue(*(Label + TEXT(" has Section ") + Section.ToString()),
			Montage->IsValidSectionName(Section));
	}
	return bValid;
}

bool HasPresentationAssetSocket(USkeletalMesh* MeshAsset, FName SocketName)
{
	// 부착 API처럼 명시적 Socket과 본 이름을 모두 허용한다. 존재 여부만 검사하며 위치는 시각 검증 대상이다.
	return MeshAsset && !SocketName.IsNone()
		&& (MeshAsset->FindSocket(SocketName) || MeshAsset->GetRefSkeleton().FindBoneIndex(SocketName) != INDEX_NONE);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierSuitInteractionEquipTest,
	"Outlier.Interaction.Suit.Equip",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierSuitInteractionEquipTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this))
	{
		return false;
	}

	UWorld* World = TestWorld.World;
	FShooterPresentationConfiguration PreSuitConfiguration;
	if (!LoadSuitPresentationConfiguration(*this, PreSuitConfiguration))
	{
		return false;
	}
	FShooterPresentationConfiguration SuitConfiguration = PreSuitConfiguration;
	SuitConfiguration.FirstPersonMesh = DuplicateObject<USkeletalMesh>(PreSuitConfiguration.FirstPersonMesh, GetTransientPackage());
	SuitConfiguration.ThirdPersonMesh = DuplicateObject<USkeletalMesh>(PreSuitConfiguration.ThirdPersonMesh, GetTransientPackage());
	SuitConfiguration.FirstPersonAnimClass = LoadClass<UAnimInstance>(nullptr,
		TEXT("/Game/Characters/1P/Suit/1_Meshes/Animations/ABP_FP_ArmsProcedural.ABP_FP_ArmsProcedural_C"));
	FString ConfigurationError;
	if (!TestTrue(TEXT("Alternate Suit ABP is compatible"), SuitConfiguration.Validate(ConfigurationError)))
	{
		AddError(ConfigurationError);
		return false;
	}
	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(
		nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActorDeferred<AShooterCharacter>(
		ShooterClass, FTransform::Identity, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn) : nullptr;
	if (Shooter)
	{
		Shooter->PreSuitPresentation = PreSuitConfiguration;
		Shooter->SuitPresentation = SuitConfiguration;
		Shooter->FinishSpawning(FTransform::Identity);
	}
	APartnerCharacter* Partner = PartnerClass
		? World->SpawnActor<APartnerCharacter>(PartnerClass)
		: nullptr;
	UStaticMesh* SuitDisplayAsset = NewObject<UStaticMesh>(GetTransientPackage());
	USkeletalMesh* FirstPersonSuitMesh = SuitConfiguration.FirstPersonMesh;
	USkeletalMesh* ThirdPersonSuitMesh = SuitConfiguration.ThirdPersonMesh;

	ASuitInteractionTestActor* Suit = World->SpawnActorDeferred<ASuitInteractionTestActor>(
		ASuitInteractionTestActor::StaticClass(),
		FTransform::Identity,
		nullptr,
		nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (Suit)
	{
		Suit->Configure(SuitDisplayAsset, FirstPersonSuitMesh, ThirdPersonSuitMesh);
		Suit->FinishSpawning(FTransform::Identity);
	}

	if (!TestNotNull(TEXT("Shooter Blueprint spawns"), Shooter)
		|| !TestNotNull(TEXT("Partner spawns"), Partner)
		|| !TestNotNull(TEXT("Suit interaction spawns"), Suit))
	{
		return false;
	}
	if (!Shooter->HasActorBegunPlay())
	{
		Shooter->DispatchBeginPlay();
	}
	if (!Partner->HasActorBegunPlay())
	{
		Partner->DispatchBeginPlay();
	}
	if (!Suit->HasActorBegunPlay())
	{
		Suit->DispatchBeginPlay();
	}

	Shooter->SetPartnerCharacter(Partner);
	Partner->SetShooterCharacter(Shooter);
	ASuitTransitionTestPlayerController* ShooterController = World->SpawnActor<ASuitTransitionTestPlayerController>();
	ASuitTransitionTestPlayerController* PartnerController = World->SpawnActor<ASuitTransitionTestPlayerController>();
	if (!TestNotNull(TEXT("Shooter Controller spawns"), ShooterController)
		|| !TestNotNull(TEXT("Partner Controller spawns"), PartnerController))
	{
		return false;
	}
	ShooterController->Possess(Shooter);
	PartnerController->Possess(Partner);
	AOutlierPlayerState* ShooterPS = World->SpawnActor<AOutlierPlayerState>();
	AOutlierPlayerState* PartnerPS = World->SpawnActor<AOutlierPlayerState>();
	if (!TestNotNull(TEXT("Shooter PlayerState spawns"), ShooterPS)
		|| !TestNotNull(TEXT("Partner PlayerState spawns"), PartnerPS))
	{
		return false;
	}
	Shooter->SetPlayerState(ShooterPS);
	Partner->SetPlayerState(PartnerPS);
	ShooterPS->SetPlayerRole(EOutlierPlayerRole::Shooter);
	PartnerPS->SetPlayerRole(EOutlierPlayerRole::Partner);
	ShooterPS->SetPairId(0);
	PartnerPS->SetPairId(0);
	ShooterPS->SetShooterCharacter(Shooter);
	ShooterPS->SetPartnerCharacter(Partner);
	PartnerPS->SetShooterCharacter(Shooter);
	PartnerPS->SetPartnerCharacter(Partner);
	TestTrue(TEXT("Before acquisition the complete PreSuit configuration is used"),
		Shooter->GetFirstPersonMesh()->GetSkeletalMeshAsset() == PreSuitConfiguration.FirstPersonMesh
		&& Shooter->GetFirstPersonMesh()->GetAnimClass() == PreSuitConfiguration.FirstPersonAnimClass.Get());

	UStaticMeshComponent* SuitDisplayMesh = ReadObjectProperty<UStaticMeshComponent>(Suit, TEXT("SuitDisplayMesh"));
	AWeaponBase* StoredShooterRifle = ReadObjectProperty<AWeaponBase>(Suit, TEXT("StoredShooterRifle"));
	ARangedWeaponBase* StoredPartnerWeapon = ReadObjectProperty<ARangedWeaponBase>(Suit, TEXT("StoredPartnerPistol"));
	ALaserWeapon* StoredPartnerLaser = ReadObjectProperty<ALaserWeapon>(Suit, TEXT("StoredPartnerLaser"));
	TestNotNull(TEXT("Suit owns a world display Static Mesh"), SuitDisplayMesh);
	if (SuitDisplayMesh)
	{
		TestEqual(
			TEXT("Suit display mesh blocks the interaction trace channel"),
			SuitDisplayMesh->GetCollisionResponseToChannel(ECC_Visibility),
			ECR_Block);
	}
	TestNotNull(TEXT("Suit pre-spawns the Shooter Rifle"), StoredShooterRifle);
	TestNotNull(TEXT("Suit pre-spawns the Partner pistol"), StoredPartnerWeapon);
	TestNotNull(TEXT("Suit pre-spawns the Partner laser"), StoredPartnerLaser);
	if (StoredShooterRifle && StoredPartnerWeapon)
	{
		TestTrue(TEXT("Stored Shooter Rifle is hidden"), StoredShooterRifle->IsHidden());
		TestFalse(TEXT("Stored Shooter Rifle collision is disabled"), StoredShooterRifle->GetActorEnableCollision());
		TestFalse(
			TEXT("Stored Shooter Rifle does not cast a hidden third-person shadow"),
			StoredShooterRifle->GetThirdPersonWeaponMesh()->bCastHiddenShadow);
		TestTrue(TEXT("Stored Partner weapon is hidden"), StoredPartnerWeapon->IsHidden());
		TestFalse(TEXT("Stored Partner weapon collision is disabled"), StoredPartnerWeapon->GetActorEnableCollision());
		TestFalse(
			TEXT("Stored Partner weapon does not cast a hidden third-person shadow"),
			StoredPartnerWeapon->GetThirdPersonWeaponMesh()->bCastHiddenShadow);
	}

	TestFalse(TEXT("Partner cannot activate the Suit interaction"), Suit->Interact(Partner));

	// 일부만 지정된 외형은 무기 지급/소비 이전에 거부되어 재시도 가능한 상태를 유지한다.
	Shooter->SuitPresentation.ThirdPersonAnimClass = nullptr;
	TestFalse(TEXT("Invalid Suit presentation rejects acquisition"), Suit->Interact(Shooter));
	TestNull(TEXT("Rejected acquisition grants no Shooter weapon"), Shooter->GetCurrentWeapon());
	TestNull(TEXT("Rejected acquisition grants no Partner weapon"), Partner->GetCurrentWeapon());
	TestNull(TEXT("Rejected acquisition grants no Partner laser"), Partner->GetLaserWeapon());
	TestFalse(TEXT("Rejected acquisition does not unlock Suit"), ShooterPS->GetAcquiredSuit());
	TestTrue(TEXT("Rejected acquisition preserves the PreSuit Mesh/ABP and selection"),
		Shooter->GetPresentation() == EShooterPresentation::PreSuit
		&& Shooter->GetFirstPersonMesh()->GetSkeletalMeshAsset() == PreSuitConfiguration.FirstPersonMesh
		&& Shooter->GetFirstPersonMesh()->GetAnimClass() == PreSuitConfiguration.FirstPersonAnimClass.Get());
	TestFalse(TEXT("Rejected acquisition does not consume the Interaction"), Suit->IsHidden());
	TestTrue(TEXT("Rejected acquisition keeps stored Shooter Rifle"), StoredShooterRifle && StoredShooterRifle->IsHidden());
	Shooter->SuitPresentation = SuitConfiguration;
	// 완료 신호는 실제 Controller 응답 경계에 명시적으로 넣는다. 빈 연출 연결 지점은 응답하지 않는다.
	// 서버가 예약 시 볼륨에서 시간을 읽으므로, CDO나 Shooter의 임시 스냅샷 대신 테스트 월드만 설정한다.
	AOutlierPostProcessVolume* TimingVolume = World->SpawnActor<AOutlierPostProcessVolume>();
	if (!TestNotNull(TEXT("Suit timing volume spawns"), TimingVolume)) { return false; }
	TimingVolume->bUnbound = true;
	TimingVolume->ScreenTransitionTiming.FadeOutDuration = 0.0f;
	TimingVolume->ScreenTransitionTiming.BlackHoldDuration = 0.0f;
	TimingVolume->ScreenTransitionTiming.FadeInDuration = 0.0f;
	TestTrue(TEXT("Shooter reserves the Suit interaction"), Suit->Interact(Shooter));
	const FGuid TransitionId = Shooter->GetSuitTransitionId();
	TestFalse(TEXT("Reservation is not acquisition"), ShooterPS->GetAcquiredSuit());
	TestNull(TEXT("Reservation grants no weapon"), Shooter->GetCurrentWeapon());
	TestTrue(TEXT("Reservation blocks both participants"), Shooter->IsSuitTransitionBlocked() && Partner->IsSuitTransitionBlocked());
	TestTrue(TEXT("Fade out request reaches both owning controllers with the same ID"),
		ShooterController->FadeOutRequests == 1 && PartnerController->FadeOutRequests == 1
		&& ShooterController->LastRequestedId == TransitionId && PartnerController->LastRequestedId == TransitionId);
	ShooterController->NotifySuitFadeOutFinished(TransitionId);
	TestFalse(TEXT("One ready participant cannot commit"), ShooterPS->GetAcquiredSuit());
	PartnerController->NotifySuitFadeOutFinished(TransitionId);
	TestFalse(TEXT("Pending placement cannot acquire a suit before EQS completes"), ShooterPS->GetAcquiredSuit());
	TestWorld.CompleteQueries();
	TestTrue(TEXT("Committed transition waits for applied presentation"), Shooter->GetSuitTransitionPhase() == ESuitTransitionPhase::Applying);
	TestTrue(TEXT("Applying requests do not automatically report readiness"),
		ShooterController->PresentationRequests == 1 && PartnerController->PresentationRequests == 1
		&& ShooterController->FadeInRequests == 0 && PartnerController->FadeInRequests == 0);
	ShooterController->NotifySuitPresentationReady(TransitionId);
	TestTrue(TEXT("One applied participant cannot start fade in"), Shooter->GetSuitTransitionPhase() == ESuitTransitionPhase::Applying);
	PartnerController->NotifySuitPresentationReady(TransitionId);
	TestTrue(TEXT("Fade in request reaches both controllers"),
		ShooterController->FadeInRequests == 1 && PartnerController->FadeInRequests == 1);
	ShooterController->NotifySuitFadeInFinished(TransitionId);
	TestTrue(TEXT("One restored screen cannot release both blocks"), Shooter->IsSuitTransitionBlocked() && Partner->IsSuitTransitionBlocked());
	PartnerController->NotifySuitFadeInFinished(TransitionId);
	TestTrue(TEXT("Normal completion cleans up both local transitions exactly once"),
		ShooterController->CleanupRequests == 1 && PartnerController->CleanupRequests == 1
		&& ShooterController->LastCleanupId == TransitionId && PartnerController->LastCleanupId == TransitionId);
	TestFalse(TEXT("Finished transition releases Shooter block"), Shooter->IsSuitTransitionBlocked());
	TestFalse(TEXT("Finished transition releases Partner block"), Partner->IsSuitTransitionBlocked());
	TestTrue(TEXT("Acquisition replaces the PreSuit ABP with the Suit ABP"),
		Shooter->GetFirstPersonMesh()->GetAnimClass() == SuitConfiguration.FirstPersonAnimClass.Get());
	TestTrue(TEXT("Acquisition publishes the Suit presentation"), Shooter->GetPresentation() == EShooterPresentation::Suit);
	TestTrue(TEXT("Successful acquisition unlocks both PlayerStates"),
		ShooterPS->GetAcquiredSuit() && PartnerPS->GetAcquiredSuit());
	TestTrue(TEXT("Compatibility save fields record the applied BP meshes"),
		ShooterPS->GetSuitFirstPersonMesh() == SuitConfiguration.FirstPersonMesh
		&& ShooterPS->GetSuitThirdPersonMesh() == SuitConfiguration.ThirdPersonMesh);

	TestEqual(
		TEXT("Shooter first-person mesh changes"),
		Shooter->GetFirstPersonMesh()->GetSkeletalMeshAsset(),
		FirstPersonSuitMesh);
	TestEqual(
		TEXT("Shooter third-person mesh changes"),
		Shooter->GetMesh()->GetSkeletalMeshAsset(),
		ThirdPersonSuitMesh);
	TestEqual(
		TEXT("Shooter shadow mesh follows the Suit mesh"),
		Shooter->GetShadowMesh()->GetSkeletalMeshAsset(),
		ThirdPersonSuitMesh);
	TestEqual(TEXT("Shooter equips the pre-spawned Rifle"), Shooter->GetCurrentWeapon(), StoredShooterRifle);
	TestEqual(
		TEXT("Shooter stores the Suit Rifle in the Primary slot"),
		Shooter->GetInventoryComponent()->GetWeaponInSlot(EWeaponSlot::Primary),
		StoredShooterRifle);
	TestTrue(
		TEXT("Partner equips the pre-spawned ranged weapon"),
		Partner->GetCurrentWeapon() == StoredPartnerWeapon);
	TestTrue(TEXT("Partner equipped weapon can attack"), StoredPartnerWeapon && StoredPartnerWeapon->CanAttack());
	TestEqual(TEXT("Partner equips the pre-spawned laser"), Partner->GetLaserWeapon(), StoredPartnerLaser);
	TestTrue(TEXT("Consumed Suit is hidden immediately"), Suit->IsHidden());
	TestFalse(TEXT("Consumed Suit collision is disabled immediately"), Suit->GetActorEnableCollision());
	TestFalse(TEXT("Consumed Suit rejects another interaction"), Suit->Interact(Shooter));

	if (StoredPartnerWeapon && StoredShooterRifle)
	{
		TestEqual(TEXT("Equipped Partner weapon belongs to Partner"), StoredPartnerWeapon->GetOwner(), static_cast<AActor*>(Partner));
		TestTrue(TEXT("Partner can be destroyed"), Partner->Destroy());
		TestNull(TEXT("Partner teardown clears CurrentWeapon"), Partner->GetCurrentWeapon());
		TestNull(TEXT("Partner teardown clears weapon ownership"), StoredPartnerWeapon->GetOwner());
		TestTrue(TEXT("Partner teardown destroys its equipped weapon"), StoredPartnerWeapon->IsActorBeingDestroyed());
		TestFalse(TEXT("Partner teardown preserves Shooter Rifle"), StoredShooterRifle->IsActorBeingDestroyed());
		TestEqual(TEXT("Shooter keeps its equipped Rifle"), Shooter->GetCurrentWeapon(), StoredShooterRifle);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FShooterPresentationConfigurationTest,
	"Outlier.Animation.Shooter.PresentationConfiguration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FShooterPresentationConfigurationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this))
	{
		return false;
	}

	// Shooter BP의 기본 3P 설정은 비어 있을 수 있다. 테스트 전제는 기존 Suit 에셋으로 명시한다.
	FShooterPresentationConfiguration TestConfiguration;
	FString Error;
	if (!LoadSuitPresentationConfiguration(*this, TestConfiguration))
	{
		return false;
	}

	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass
		? TestWorld.World->SpawnActor<AShooterCharacter>(ShooterClass) : nullptr;
	if (!TestNotNull(TEXT("Shooter Blueprint spawns"), Shooter))
	{
		return false;
	}

	Shooter->GetFirstPersonMesh()->SetSkeletalMesh(TestConfiguration.FirstPersonMesh, true);
	Shooter->GetFirstPersonMesh()->SetAnimInstanceClass(TestConfiguration.FirstPersonAnimClass.Get());
	Shooter->GetMesh()->SetSkeletalMesh(TestConfiguration.ThirdPersonMesh, true);
	Shooter->GetMesh()->SetAnimInstanceClass(TestConfiguration.ThirdPersonAnimClass.Get());

	// 저장 에셋은 변경하지 않고 이 Pawn에서만 미설정 상태와 완전한 구성을 비교한다.
	Shooter->PreSuitPresentation = FShooterPresentationConfiguration();
	Shooter->SuitPresentation = FShooterPresentationConfiguration();
	Shooter->bInitialPresentationCaptured = false;
	if (!Shooter->HasActorBegunPlay())
	{
		Shooter->DispatchBeginPlay();
	}
	else
	{
		// 월드가 이미 시작된 경우에도 fixture 적용 후의 구성을 fallback 기준으로 캡처한다.
		Shooter->CaptureInitialPresentation();
	}
	const FShooterPresentationConfiguration Baseline = Shooter->InitialPresentation;
	if (!TestTrue(TEXT("Captured test Mesh/ABP pairs are valid"), Baseline.Validate(Error)))
	{
		AddError(Error);
		return false;
	}

	USkeletalMeshComponent* Mesh1P = Shooter->GetFirstPersonMesh();
	USkeletalMeshComponent* Mesh3P = Shooter->GetMesh();
	USkeletalMeshComponent* Shadow = Shooter->GetShadowMesh();
	UAnimInstance* Initial1PInstance = Mesh1P->GetAnimInstance();
	UAnimInstance* Initial3PInstance = Mesh3P->GetAnimInstance();
	TestTrue(TEXT("Unset PreSuit falls back to the captured initial configuration"),
		Shooter->ApplyPresentationConfiguration(false));
	TestTrue(TEXT("Fallback preserves 1P AnimInstance"), Mesh1P->GetAnimInstance() == Initial1PInstance);
	TestTrue(TEXT("Fallback preserves 3P AnimInstance"), Mesh3P->GetAnimInstance() == Initial3PInstance);

	FShooterPresentationConfiguration Invalid = Baseline;
	Invalid.ThirdPersonAnimClass = nullptr;
	TestFalse(TEXT("Partial configuration is rejected"), Invalid.Validate(Error));
	Shooter->SuitPresentation = Invalid;
	TestFalse(TEXT("Rejected configuration cannot change either component"),
		Shooter->ApplyPresentationConfiguration(true));
	TestTrue(TEXT("Rejected configuration preserves 1P instance"), Mesh1P->GetAnimInstance() == Initial1PInstance);
	TestTrue(TEXT("Rejected configuration preserves 3P instance"), Mesh3P->GetAnimInstance() == Initial3PInstance);
	TestTrue(TEXT("Rejected configuration preserves 1P mesh"), Mesh1P->GetSkeletalMeshAsset() == Baseline.FirstPersonMesh);
	TestTrue(TEXT("Rejected configuration preserves 3P mesh"), Mesh3P->GetSkeletalMeshAsset() == Baseline.ThirdPersonMesh);

	Invalid = Baseline;
	Invalid.FirstPersonAnimClass = UAnimInstance::StaticClass();
	TestFalse(TEXT("Wrong 1P AnimInstance parent is rejected"), Invalid.Validate(Error));
	Invalid = Baseline;
	Invalid.ThirdPersonAnimClass = Baseline.FirstPersonAnimClass;
	TestFalse(TEXT("Wrong 3P AnimInstance parent is rejected"), Invalid.Validate(Error));

	USkeleton* ForeignSkeleton = NewObject<USkeleton>(GetTransientPackage());
	USkeletalMesh* ForeignMesh = NewObject<USkeletalMesh>(GetTransientPackage());
	ForeignMesh->SetSkeleton(ForeignSkeleton);
	{
		FReferenceSkeletonModifier Modifier(ForeignMesh->GetRefSkeleton(), ForeignSkeleton);
		Modifier.Add(FMeshBoneInfo(TEXT("PresentationTestUnrelatedRoot"), TEXT("PresentationTestUnrelatedRoot"), INDEX_NONE),
			FTransform::Identity);
	}
	Invalid = Baseline;
	Invalid.FirstPersonMesh = ForeignMesh;
	TestFalse(TEXT("Incompatible Skeleton is rejected"), Invalid.Validate(Error));

	// 두 Mesh만 transient 복제하여 실제 교체/재초기화를 검사한다. 원본 BP/에셋은 보존한다.
	Shooter->SuitPresentation = Baseline;
	Shooter->SuitPresentation.FirstPersonMesh = DuplicateObject<USkeletalMesh>(Baseline.FirstPersonMesh, GetTransientPackage());
	Shooter->SuitPresentation.ThirdPersonMesh = DuplicateObject<USkeletalMesh>(Baseline.ThirdPersonMesh, GetTransientPackage());
	if (!TestTrue(TEXT("Complete Suit configuration is applied"), Shooter->ApplyPresentationConfiguration(true)))
	{
		return false;
	}
	TestTrue(TEXT("Suit 1P Mesh is selected"), Mesh1P->GetSkeletalMeshAsset() == Shooter->SuitPresentation.FirstPersonMesh);
	TestTrue(TEXT("Suit 3P Mesh is selected"), Mesh3P->GetSkeletalMeshAsset() == Shooter->SuitPresentation.ThirdPersonMesh);
	TestTrue(TEXT("Suit 1P ABP is selected"), Mesh1P->GetAnimClass() == Baseline.FirstPersonAnimClass.Get());
	TestTrue(TEXT("Suit 3P ABP is selected"), Mesh3P->GetAnimClass() == Baseline.ThirdPersonAnimClass.Get());
	TestTrue(TEXT("Shadow uses the new 3P Mesh"), Shadow->GetSkeletalMeshAsset() == Mesh3P->GetSkeletalMeshAsset());
	TestTrue(TEXT("Shadow follows the 3P pose"), Shadow->LeaderPoseComponent.Get() == Mesh3P);
	UAnimInstance* Suit1PInstance = Mesh1P->GetAnimInstance();
	UAnimInstance* Suit3PInstance = Mesh3P->GetAnimInstance();
	TestNotNull(TEXT("New 1P AnimInstance is initialized"), Suit1PInstance);
	TestNotNull(TEXT("New 3P AnimInstance is initialized"), Suit3PInstance);
	TestTrue(TEXT("Mesh change replaces the 1P instance"), Suit1PInstance != Initial1PInstance);
	TestTrue(TEXT("Mesh change replaces the 3P instance"), Suit3PInstance != Initial3PInstance);
	TestTrue(TEXT("Repeated Suit application succeeds"), Shooter->ApplyPresentationConfiguration(true));
	TestTrue(TEXT("Repeated application preserves 1P instance"), Mesh1P->GetAnimInstance() == Suit1PInstance);
	TestTrue(TEXT("Repeated application preserves 3P instance"), Mesh3P->GetAnimInstance() == Suit3PInstance);
	TestTrue(TEXT("PreSuit fallback restores the original configuration"), Shooter->ApplyPresentationConfiguration(false));
	TestTrue(TEXT("Original 1P Mesh is restored"), Mesh1P->GetSkeletalMeshAsset() == Baseline.FirstPersonMesh);
	TestTrue(TEXT("Original 3P Mesh is restored"), Mesh3P->GetSkeletalMeshAsset() == Baseline.ThirdPersonMesh);
	TestTrue(TEXT("Shadow follows the restored Mesh"), Shadow->GetSkeletalMeshAsset() == Baseline.ThirdPersonMesh);
	TestFalse(TEXT("Presentation does not write legacy replicated Suit Mesh state"),
		Shooter->AppliedSuitFirstPersonMesh || Shooter->AppliedSuitThirdPersonMesh);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierShooterPresentationAssetsTest,
	"Outlier.Animation.Shooter.PresentationAssets",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierShooterPresentationAssetsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!TestNotNull(TEXT("Shooter BP exists for asset integration"), ShooterClass))
	{
		return false;
	}
	const AShooterCharacter* Defaults = ShooterClass->GetDefaultObject<AShooterCharacter>();
	const FShooterPresentationConfiguration Configurations[] = { Defaults->PreSuitPresentation, Defaults->SuitPresentation };
	const FShooterMontageConfiguration MontageConfigurations[] = { Defaults->PreSuitMontages, Defaults->SuitMontages };
	const TCHAR* StateNames[] = { TEXT("PreSuit"), TEXT("Suit") };
	bool bConfigurationsValid = true;
	bool bAssetsValid = true;

	// 1. 저장된 BP 설정을 그대로 검사한다. 미설정 fallback이나 테스트용 Suit 에셋으로 누락을 덮지 않는다.
	for (int32 StateIndex = 0; StateIndex < 2; ++StateIndex)
	{
		FString Error;
		const bool bValid = Configurations[StateIndex].Validate(Error);
		bConfigurationsValid &= bValid;
		if (!bValid)
		{
			AddError(FString::Printf(TEXT("BP_ShooterCharacter.%sPresentation: %s"), StateNames[StateIndex], *Error));
		}
	}
	if (bConfigurationsValid)
	{
		bAssetsValid &= TestTrue(TEXT("PreSuit and Suit use different 1P Skeletons"),
			Configurations[0].FirstPersonMesh->GetSkeleton() != Configurations[1].FirstPersonMesh->GetSkeleton());
		bAssetsValid &= TestTrue(TEXT("PreSuit and Suit use different 3P Skeletons"),
			Configurations[0].ThirdPersonMesh->GetSkeleton() != Configurations[1].ThirdPersonMesh->GetSkeleton());
	}

	// 2. 현재 프로젝트의 Shooter 무기와 Interaction이 실제 지급하는 Rifle을 검사한다. Partner 무기는 제외한다.
	const TCHAR* WeaponPaths[] = {
		TEXT("/Game/Blueprints/Weapon/BP_Rifle.BP_Rifle_C"),
		TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"),
		TEXT("/Game/Blueprints/Weapon/BP_Hammer.BP_Hammer_C")
	};
	TArray<UClass*> WeaponClasses;
	for (const TCHAR* Path : WeaponPaths)
	{
		UClass* WeaponClass = LoadClass<AWeaponBase>(nullptr, Path);
		bAssetsValid &= TestNotNull(*FString::Printf(TEXT("Shooter weapon BP exists: %s"), Path), WeaponClass);
		if (WeaponClass)
		{
			WeaponClasses.AddUnique(WeaponClass);
		}
	}
	UClass* InteractionClass = LoadClass<ASuitInteraction>(nullptr,
		TEXT("/Game/Blueprints/Interaction/BP_SuitInteraction.BP_SuitInteraction_C"));
	if (TestNotNull(TEXT("Suit Interaction BP exists"), InteractionClass))
	{
		UClass* AwardedRifleClass = ReadObjectProperty<UClass>(InteractionClass->GetDefaultObject(), TEXT("ShooterRifleClass"));
		if (TestTrue(TEXT("Suit Interaction specifies a concrete Shooter Rifle class"),
			AwardedRifleClass && AwardedRifleClass->IsChildOf(AWeaponBase::StaticClass())
			&& !AwardedRifleClass->HasAnyClassFlags(CLASS_Abstract)))
		{
			WeaponClasses.AddUnique(AwardedRifleClass);
			bAssetsValid &= TestTrue(TEXT("Suit Interaction awards a Rifle"),
				AwardedRifleClass->GetDefaultObject<AWeaponBase>()->GetWeaponType() == EWeaponType::Rifle);
		}
		else
		{
			bAssetsValid = false;
		}
	}
	else
	{
		bAssetsValid = false;
	}
	for (UClass* WeaponClass : WeaponClasses)
	{
		const AWeaponBase* WeaponDefaults = WeaponClass->GetDefaultObject<AWeaponBase>();
		for (const FName Property : { FName(TEXT("PreSuitProceduralValues")), FName(TEXT("SuitProceduralValues")) })
		{
			// Rifle은 슈트 획득 후에만 사용하므로 PreSuit 전용 설정은 요구하지 않는다.
			if (WeaponDefaults->GetWeaponType() == EWeaponType::Rifle && Property == TEXT("PreSuitProceduralValues"))
			{
				continue;
			}
			// 같은 DA 공유는 허용하지만 공통 fallback에만 의존하는 설정은 최종 통합 완료로 보지 않는다.
			bAssetsValid &= TestNotNull(*FString::Printf(TEXT("%s.%s is explicitly assigned"),
				*WeaponClass->GetName(), *Property.ToString()), ReadObjectProperty<UProceduralAnimValues>(WeaponDefaults, Property));
		}
	}

	// 3. 각 상태의 몽타주/Section과 캐릭터 소켓을 검사한다. 다른 상태의 에셋을 대신 선택하지 않는다.
	for (int32 StateIndex = 0; StateIndex < 2; ++StateIndex)
	{
		const FShooterPresentationConfiguration& Configuration = Configurations[StateIndex];
		const FShooterMontageConfiguration& Montages = MontageConfigurations[StateIndex];
		const EShooterMontageAction Actions[] = { EShooterMontageAction::Fire, EShooterMontageAction::Reload,
			EShooterMontageAction::Slide, EShooterMontageAction::MeleeAttack };
		const TCHAR* ActionNames[] = { TEXT("Fire"), TEXT("Reload"), TEXT("Slide"), TEXT("MeleeAttack") };
		for (int32 ActionIndex = 0; ActionIndex < UE_ARRAY_COUNT(Actions); ++ActionIndex)
		{
			const EShooterMontageAction Action = Actions[ActionIndex];
			TArray<FName> Sections;
			if (Action == EShooterMontageAction::Fire || Action == EShooterMontageAction::Reload)
			{
				Sections = { Defaults->PistolMontageSectionName };
				if (StateIndex == 1)
				{
					Sections.Add(Defaults->RifleMontageSectionName);
				}
			}
			for (const bool bFirstPerson : { true, false })
			{
				const FString Label = FString::Printf(TEXT("%s.%s%s"), StateNames[StateIndex],
					bFirstPerson ? TEXT("FirstPerson") : TEXT("ThirdPerson"), ActionNames[ActionIndex]);
				bAssetsValid &= ValidatePresentationAssetMontage(*this, Label, Montages.GetActionMontage(Action, bFirstPerson),
					bFirstPerson ? Configuration.FirstPersonMesh.Get() : Configuration.ThirdPersonMesh.Get(), true, Sections);
			}
		}
		TArray<FName> SwitchSections;
		for (const EWeaponType Type : { EWeaponType::Rifle, EWeaponType::Pistol, EWeaponType::Melee })
		{
			if (StateIndex == 0 && Type == EWeaponType::Rifle)
			{
				continue;
			}
			for (const FName Phase : { FName(TEXT("Lower")), FName(TEXT("Lowered")), FName(TEXT("Raise")) })
			{
				SwitchSections.Add(Defaults->GetThirdPersonSwitchSectionName(Type, Phase));
			}
			const FName FPSocket = Defaults->GetFirstPersonWeaponSocketByType(Type);
			const FName TPSocket = Defaults->GetThirdPersonWeaponSocketByType(Type);
			bAssetsValid &= TestTrue(*FString::Printf(TEXT("%s 1P attachment socket exists: %s"), StateNames[StateIndex], *FPSocket.ToString()),
				HasPresentationAssetSocket(Configuration.FirstPersonMesh, FPSocket));
			bAssetsValid &= TestTrue(*FString::Printf(TEXT("%s 3P attachment socket exists: %s"), StateNames[StateIndex], *TPSocket.ToString()),
				HasPresentationAssetSocket(Configuration.ThirdPersonMesh, TPSocket));
		}
		bAssetsValid &= ValidatePresentationAssetMontage(*this, FString(StateNames[StateIndex]) + TEXT(".ThirdPersonSwitch"),
			Montages.ThirdPersonSwitch, Configuration.ThirdPersonMesh, true, SwitchSections);
		if (Montages.ThirdPersonSwitch)
		{
			bAssetsValid &= TestTrue(*FString::Printf(TEXT("%s.ThirdPersonSwitch uses UpperBody Slot"), StateNames[StateIndex]),
				Montages.ThirdPersonSwitch->IsValidSlot(TEXT("UpperBody")));
		}
	}
	if (!bConfigurationsValid || !bAssetsValid)
	{
		// 부족한 항목은 모두 보고하되, 유효하지 않은 에셋으로 실제 AnimInstance/무기를 만들지는 않는다.
		return false;
	}

	// 4. 저장된 설정으로만 실제 교체한다. 같은 Weapon Actor를 유지하며 양쪽 상태와 PreSuit 복원을 비교한다.
	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this)) { return false; }
	AShooterCharacter* Shooter = TestWorld.World->SpawnActor<AShooterCharacter>(ShooterClass);
	if (!TestNotNull(TEXT("Asset integration Shooter spawns"), Shooter)) { return false; }
	if (!Shooter->HasActorBegunPlay())
	{
		Shooter->DispatchBeginPlay();
	}
	for (UClass* WeaponClass : WeaponClasses)
	{
		AWeaponBase* Weapon = TestWorld.World->SpawnActor<AWeaponBase>(WeaponClass);
		if (!TestNotNull(TEXT("Asset integration weapon spawns"), Weapon)) { return false; }
		const bool bSuitOnlyWeapon = Weapon->GetWeaponType() == EWeaponType::Rifle;
		if (bSuitOnlyWeapon && !TestTrue(TEXT("Rifle equips only with Suit presentation"), Shooter->SetSuitPresentation(true)))
		{
			return false;
		}
		Shooter->CurrentWeapon = Weapon;
		Weapon->OnEquipped(Shooter);
		for (const int32 StateIndex : { 0, 1, 0 })
		{
			if (bSuitOnlyWeapon && StateIndex == 0)
			{
				continue;
			}
			const FString Label = FString::Printf(TEXT("%s %s"), StateNames[StateIndex], *WeaponClass->GetName());
			if (!TestTrue(*(Label + TEXT(" presentation applies")), Shooter->SetSuitPresentation(StateIndex == 1))) { return false; }
			USkeletalMeshComponent* FP = Shooter->GetFirstPersonMesh();
			USkeletalMeshComponent* TP = Shooter->GetMesh();
			USkeletalMeshComponent* Shadow = Shooter->GetShadowMesh();
			const FShooterPresentationConfiguration& Expected = Configurations[StateIndex];
			TestTrue(*(Label + TEXT(" applies 1P Mesh/ABP")), FP->GetSkeletalMeshAsset() == Expected.FirstPersonMesh
				&& FP->GetAnimClass() == Expected.FirstPersonAnimClass.Get());
			TestTrue(*(Label + TEXT(" applies 3P Mesh/ABP")), TP->GetSkeletalMeshAsset() == Expected.ThirdPersonMesh
				&& TP->GetAnimClass() == Expected.ThirdPersonAnimClass.Get());
			TestTrue(*(Label + TEXT(" initializes 1P AnimInstance")), FP->GetAnimInstance() && FP->GetAnimInstance()->IsA(Expected.FirstPersonAnimClass.Get()));
			TestTrue(*(Label + TEXT(" initializes 3P AnimInstance")), TP->GetAnimInstance() && TP->GetAnimInstance()->IsA(Expected.ThirdPersonAnimClass.Get()));
			TestTrue(*(Label + TEXT(" Shadow follows 3P")), Shadow && Shadow->GetSkeletalMeshAsset() == Expected.ThirdPersonMesh
				&& Shadow->LeaderPoseComponent.Get() == TP);
			USkeletalMeshComponent* WeaponFP = Weapon->GetFirstPersonWeaponMesh();
			USkeletalMeshComponent* WeaponTP = Weapon->GetThirdPersonWeaponMesh();
			TestTrue(*(Label + TEXT(" attaches 1P weapon")), WeaponFP && WeaponFP->GetAttachParent() == FP
				&& WeaponFP->GetAttachSocketName() == Shooter->GetFirstPersonWeaponSocketByType(Weapon->GetWeaponType()));
			TestTrue(*(Label + TEXT(" attaches 3P weapon")), WeaponTP && WeaponTP->GetAttachParent() == TP
				&& WeaponTP->GetAttachSocketName() == Shooter->GetThirdPersonWeaponSocketByType(Weapon->GetWeaponType()));
			USkeletalMeshComponent* WeaponShadow = Weapon->GetShadowWeaponMesh();
			TestTrue(*(Label + TEXT(" attaches Shadow weapon")), WeaponShadow && WeaponShadow->GetAttachParent() == Shadow
				&& WeaponShadow->GetAttachSocketName() == Shooter->GetThirdPersonWeaponSocketByType(Weapon->GetWeaponType()));
			const UProceduralAnimValues* ExpectedDA = ReadObjectProperty<UProceduralAnimValues>(Weapon,
				StateIndex == 1 ? TEXT("SuitProceduralValues") : TEXT("PreSuitProceduralValues"));
			TestTrue(*(Label + TEXT(" selects its explicit Procedural DA")), Weapon->GetFirstPersonProceduralValues() == ExpectedDA);
			for (const EShooterMontageAction Action : { EShooterMontageAction::Fire, EShooterMontageAction::Reload,
				EShooterMontageAction::Slide, EShooterMontageAction::MeleeAttack })
			{
				for (const bool bFirstPerson : { true, false })
				{
					UAnimMontage* ExpectedMontage = MontageConfigurations[StateIndex].GetActionMontage(Action, bFirstPerson);
					if (ExpectedMontage)
					{
						TestTrue(*FString::Printf(TEXT("%s selects %s action montage %d"), *Label,
							bFirstPerson ? TEXT("1P") : TEXT("3P"), static_cast<int32>(Action)),
							Shooter->GetActionMontage(Action, bFirstPerson) == ExpectedMontage);
					}
				}
			}
			if (MontageConfigurations[StateIndex].ThirdPersonSwitch)
			{
				TestTrue(*(Label + TEXT(" selects its 3P Switch montage")),
					Shooter->GetThirdPersonSwitchMontage() == MontageConfigurations[StateIndex].ThirdPersonSwitch);
			}
			UAnimInstance* FPInstance = FP->GetAnimInstance();
			UAnimInstance* TPInstance = TP->GetAnimInstance();
			TestTrue(*(Label + TEXT(" reapplies idempotently")), Shooter->SetSuitPresentation(StateIndex == 1));
			TestTrue(*(Label + TEXT(" retains both AnimInstances on reapply")),
				FP->GetAnimInstance() == FPInstance && TP->GetAnimInstance() == TPInstance);
		}
		Weapon->OnUnequipped();
		Shooter->CurrentWeapon = nullptr;
		Weapon->Destroy();
	}
	// ABP의 실제 Slot/Procedural 연결, Notify 실행과 첫 프레임 포즈는 에디터/멀티플레이 시각 검증으로 확인한다.
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FShooterPresentationReplicationTest,
	"Outlier.Animation.Shooter.PresentationReplication",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FShooterPresentationReplicationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this))
	{
		return false;
	}
	FShooterPresentationConfiguration PreSuitConfiguration;
	if (!LoadSuitPresentationConfiguration(*this, PreSuitConfiguration))
	{
		return false;
	}
	FShooterPresentationConfiguration SuitConfiguration = PreSuitConfiguration;
	SuitConfiguration.FirstPersonMesh = DuplicateObject<USkeletalMesh>(PreSuitConfiguration.FirstPersonMesh, GetTransientPackage());
	SuitConfiguration.ThirdPersonMesh = DuplicateObject<USkeletalMesh>(PreSuitConfiguration.ThirdPersonMesh, GetTransientPackage());
	SuitConfiguration.FirstPersonAnimClass = LoadClass<UAnimInstance>(nullptr,
		TEXT("/Game/Characters/1P/Suit/1_Meshes/Animations/ABP_FP_ArmsProcedural.ABP_FP_ArmsProcedural_C"));
	FString Error;
	if (!TestTrue(TEXT("Different Suit ABP forms a complete configuration"), SuitConfiguration.Validate(Error)))
	{
		AddError(Error);
		return false;
	}
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!TestNotNull(TEXT("Shooter Blueprint is available"), ShooterClass))
	{
		return false;
	}

	// 실제 네트워크 전송 대신 RepNotify와 초기화 순서를 명시적으로 재현한다.
	const auto SpawnShooter = [&](bool bReplica, const FShooterPresentationState* ReceivedState)
	{
		AShooterCharacter* Character = TestWorld.World->SpawnActorDeferred<AShooterCharacter>(ShooterClass,
			FTransform::Identity, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Character)
		{
			return Character;
		}
		Character->PreSuitPresentation = PreSuitConfiguration;
		Character->SuitPresentation = SuitConfiguration;
		Character->GetFirstPersonMesh()->SetSkeletalMesh(PreSuitConfiguration.FirstPersonMesh, true);
		Character->GetFirstPersonMesh()->SetAnimInstanceClass(PreSuitConfiguration.FirstPersonAnimClass.Get());
		Character->GetMesh()->SetSkeletalMesh(PreSuitConfiguration.ThirdPersonMesh, true);
		Character->GetMesh()->SetAnimInstanceClass(PreSuitConfiguration.ThirdPersonAnimClass.Get());
		if (bReplica)
		{
			Character->SetRole(ROLE_SimulatedProxy);
		}
		if (ReceivedState)
		{
			Character->PresentationState = *ReceivedState;
			Character->OnRep_PresentationState();
			TestTrue(TEXT("Pre-BeginPlay RepNotify does not overwrite the initial Mesh"),
				Character->GetFirstPersonMesh()->GetSkeletalMeshAsset() == PreSuitConfiguration.FirstPersonMesh);
		}
		Character->FinishSpawning(FTransform::Identity);
		if (!Character->HasActorBegunPlay())
		{
			Character->DispatchBeginPlay();
		}
		return Character;
	};

	AShooterCharacter* ServerShooter = SpawnShooter(false, nullptr);
	if (!TestNotNull(TEXT("Authority Shooter spawns"), ServerShooter))
	{
		return false;
	}
	// 설정된 BP 구성은 오래된 저장 Mesh가 비호환이어도 그 참조를 사용하지 않는다.
	USkeletalMesh* OldSavedMesh = NewObject<USkeletalMesh>(GetTransientPackage());
	TestTrue(TEXT("Explicit Suit configuration takes priority over old saved meshes"),
		ServerShooter->SetSuitPresentation(true, OldSavedMesh, OldSavedMesh));
	TestTrue(TEXT("Authority uses the complete Suit Mesh/ABP"),
		ServerShooter->GetFirstPersonMesh()->GetSkeletalMeshAsset() == SuitConfiguration.FirstPersonMesh
		&& ServerShooter->GetFirstPersonMesh()->GetAnimClass() == SuitConfiguration.FirstPersonAnimClass.Get());
	TestFalse(TEXT("Explicit configuration needs no replicated legacy assets"), ServerShooter->PresentationState.bUseLegacyMeshes);
	TestNull(TEXT("Explicit configuration clears legacy 1P payload"), ServerShooter->PresentationState.LegacyFirstPersonMesh.Get());
	UAnimInstance* SuitInstance = ServerShooter->GetFirstPersonMesh()->GetAnimInstance();
	TestTrue(TEXT("Repeated authoritative state succeeds"), ServerShooter->SetSuitPresentation(true));
	TestTrue(TEXT("Repeated state preserves the AnimInstance"), ServerShooter->GetFirstPersonMesh()->GetAnimInstance() == SuitInstance);
	ServerShooter->SuitPresentation.ThirdPersonAnimClass = nullptr;
	TestFalse(TEXT("Invalid authoritative configuration is rejected"), ServerShooter->SetSuitPresentation(true));
	TestTrue(TEXT("Rejected authority update preserves the state and instance"),
		ServerShooter->GetPresentation() == EShooterPresentation::Suit
		&& ServerShooter->GetFirstPersonMesh()->GetAnimInstance() == SuitInstance);
	ServerShooter->SuitPresentation = SuitConfiguration;

	AShooterCharacter* LateStateReplica = SpawnShooter(true, nullptr);
	if (!TestNotNull(TEXT("Replica without an initial selection spawns"), LateStateReplica))
	{
		return false;
	}
	LateStateReplica->PresentationState = ServerShooter->PresentationState;
	LateStateReplica->OnRep_PresentationState();
	TestTrue(TEXT("A state arriving after BeginPlay applies the complete Suit"),
		LateStateReplica->GetFirstPersonMesh()->GetSkeletalMeshAsset() == SuitConfiguration.FirstPersonMesh
		&& LateStateReplica->GetFirstPersonMesh()->GetAnimClass() == SuitConfiguration.FirstPersonAnimClass.Get());

	AShooterCharacter* Replica = SpawnShooter(true, &ServerShooter->PresentationState);
	if (!TestNotNull(TEXT("Replica Shooter spawns"), Replica))
	{
		return false;
	}
	TestTrue(TEXT("BeginPlay preserves an already received Suit selection"),
		Replica->GetFirstPersonMesh()->GetSkeletalMeshAsset() == SuitConfiguration.FirstPersonMesh
		&& Replica->GetFirstPersonMesh()->GetAnimClass() == SuitConfiguration.FirstPersonAnimClass.Get());
	TestTrue(TEXT("Initial fallback was captured before applying the received state"),
		Replica->InitialPresentation.FirstPersonMesh == PreSuitConfiguration.FirstPersonMesh);
	UAnimInstance* ReplicaInstance = Replica->GetFirstPersonMesh()->GetAnimInstance();
	TestFalse(TEXT("Non-authority cannot change the presentation selection"), Replica->SetSuitPresentation(false));
	TestTrue(TEXT("Rejected client write preserves its instance"), Replica->GetFirstPersonMesh()->GetAnimInstance() == ReplicaInstance);
	Replica->OnRep_PresentationState();
	TestTrue(TEXT("Repeated RepNotify is idempotent"), Replica->GetFirstPersonMesh()->GetAnimInstance() == ReplicaInstance);

	AOutlierPlayerState* LatePlayerState = TestWorld.World->SpawnActor<AOutlierPlayerState>();
	if (!TestNotNull(TEXT("Late PlayerState spawns"), LatePlayerState))
	{
		return false;
	}
	Replica->SetPlayerState(LatePlayerState);
	Replica->OnRep_PlayerState();
	TestTrue(TEXT("An older PlayerState flag cannot overwrite the replicated Suit"),
		Replica->GetFirstPersonMesh()->GetAnimClass() == SuitConfiguration.FirstPersonAnimClass.Get());

	ASuitInteractionTestRifle* LateWeapon = TestWorld.World->SpawnActor<ASuitInteractionTestRifle>();
	if (!TestNotNull(TEXT("Late weapon spawns"), LateWeapon))
	{
		return false;
	}
	LateWeapon->OnEquipped(Replica);
	LateWeapon->GetFirstPersonWeaponMesh()->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
	Replica->CurrentWeapon = LateWeapon;
	Replica->OnRep_CurrentWeapon();
	TestTrue(TEXT("Late CurrentWeapon is attached to the new first-person mesh"),
		LateWeapon->GetFirstPersonWeaponMesh()->GetAttachParent() == Replica->GetFirstPersonMesh());
	TestTrue(TEXT("Late weapon keeps third-person and Shadow attachments"),
		LateWeapon->GetThirdPersonWeaponMesh()->GetAttachParent() == Replica->GetMesh()
		&& LateWeapon->GetShadowWeaponMesh()->GetAttachParent() == Replica->GetShadowMesh());

	// 호환 경로의 한쪽 참조가 미해결이면 전체 적용을 보류한다.
	Replica->SuitPresentation = FShooterPresentationConfiguration();
	Replica->PresentationState.bUseLegacyMeshes = true;
	Replica->PresentationState.LegacyFirstPersonMesh = SuitConfiguration.FirstPersonMesh;
	Replica->PresentationState.LegacyThirdPersonMesh = nullptr;
	Replica->OnRep_PresentationState();
	TestTrue(TEXT("Incomplete legacy payload preserves the current instance"),
		Replica->GetFirstPersonMesh()->GetAnimInstance() == ReplicaInstance);
	Replica->PresentationState.LegacyThirdPersonMesh = SuitConfiguration.ThirdPersonMesh;
	Replica->OnRep_PresentationState();
	TestTrue(TEXT("Complete legacy payload uses the compatible initial ABP"),
		Replica->GetFirstPersonMesh()->GetAnimClass() == PreSuitConfiguration.FirstPersonAnimClass.Get());
	TestTrue(TEXT("Shadow follows the final third-person mesh"),
		Replica->GetShadowMesh()->GetSkeletalMeshAsset() == Replica->GetMesh()->GetSkeletalMeshAsset()
		&& Replica->GetShadowMesh()->LeaderPoseComponent.Get() == Replica->GetMesh());

	// 저장 상태와 Pawn 링크의 순서를 바꿔도 서버는 획득 여부로 같은 외형을 복원한다.
	AOutlierPlayerState* SavedPlayerState = TestWorld.World->SpawnActor<AOutlierPlayerState>();
	if (!TestNotNull(TEXT("Restore PlayerState spawns"), SavedPlayerState))
	{
		return false;
	}
	FOutlierReconnectGameplayState SavedState;
	FOutlierSuitSnapshot LegacySnapshot;
	LegacySnapshot.bAcquired = true;
	LegacySnapshot.FirstPersonMesh = OldSavedMesh;
	LegacySnapshot.ThirdPersonMesh = OldSavedMesh;
	SavedState.bHasAcquiredSuit = LegacySnapshot.bAcquired;
	SavedState.SuitFirstPersonMesh = LegacySnapshot.FirstPersonMesh;
	SavedState.SuitThirdPersonMesh = LegacySnapshot.ThirdPersonMesh;
	SavedPlayerState->RestoreReconnectGameplayState(SavedState);
	ServerShooter->SetSuitPresentation(false);
	ServerShooter->SetPlayerState(SavedPlayerState);
	SavedPlayerState->SetShooterCharacter(ServerShooter);
	TestTrue(TEXT("Acquired reconnect state restores the complete Suit after Pawn linking"),
		ServerShooter->GetFirstPersonMesh()->GetSkeletalMeshAsset() == SuitConfiguration.FirstPersonMesh
		&& ServerShooter->GetFirstPersonMesh()->GetAnimClass() == SuitConfiguration.FirstPersonAnimClass.Get());
	SavedState.bHasAcquiredSuit = false;
	SavedPlayerState->RestoreReconnectGameplayState(SavedState);
	TestTrue(TEXT("Unacquired reconnect state restores the complete PreSuit"),
		ServerShooter->GetFirstPersonMesh()->GetSkeletalMeshAsset() == PreSuitConfiguration.FirstPersonMesh
		&& ServerShooter->GetFirstPersonMesh()->GetAnimClass() == PreSuitConfiguration.FirstPersonAnimClass.Get());
	TestNull(TEXT("Restore does not grant a new weapon"), ServerShooter->GetCurrentWeapon());
	TestFalse(TEXT("Restore does not change the saved acquisition flag"), SavedPlayerState->GetAcquiredSuit());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierShooterPresentationAnimationTest,
	"Outlier.Animation.Shooter.PresentationAnimation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierProceduralEquipReferenceOrderTest,
	"Outlier.Animation.FP.FirstPickup.ReferenceOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierProceduralEquipReferenceOrderTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this)) { return false; }
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!TestNotNull(TEXT("Shooter BP exists"), ShooterClass)) { return false; }
	AShooterCharacter* Shooter = TestWorld.World->SpawnActor<AShooterCharacter>(ShooterClass);
	APlayerController* Controller = TestWorld.World->SpawnActor<AFirstPersonPlayerController>();
	FActorSpawnParameters StateSpawn;
	StateSpawn.Owner = Controller;
	AOutlierPlayerState* PlayerState = TestWorld.World->SpawnActor<AOutlierPlayerState>(StateSpawn);
	ASuitInteractionTestRifle* Previous = TestWorld.World->SpawnActor<ASuitInteractionTestRifle>();
	ASuitInteractionTestRifle* Granted = TestWorld.World->SpawnActor<ASuitInteractionTestRifle>();
	ASuitInteractionTestRifle* Other = TestWorld.World->SpawnActor<ASuitInteractionTestRifle>();
	if (!TestNotNull(TEXT("Shooter"), Shooter) || !TestNotNull(TEXT("Controller"), Controller)
		|| !TestNotNull(TEXT("PlayerState"), PlayerState)
		|| !TestNotNull(TEXT("Previous weapon"), Previous) || !TestNotNull(TEXT("Granted weapon"), Granted)
		|| !TestNotNull(TEXT("Other weapon"), Other)) { return false; }
	Controller->SetPlayerState(PlayerState);
	Controller->Possess(Shooter);
	Controller->SetAsLocalPlayerController();
	if (!TestTrue(TEXT("Fixture is locally controlled"), Shooter->IsLocallyControlled())) { return false; }
	Shooter->FirstPersonSwitchRaiseDuration = 0.22f;
	const auto TickSwitch = [Shooter]() { Shooter->UpdateLocalProceduralWeaponSwitch(1.0f / 60.0f); };
	const auto CompleteRaise = [this, Shooter, &TickSwitch]()
	{
		TestTrue(TEXT("Raise phase starts"),
			Shooter->FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::Raising);
		TickSwitch();
		TestTrue(TEXT("Lower alpha immediately starts decreasing"), Shooter->FirstPersonSwitchLowerAlpha < 1.0f);
		for (int32 Frame = 0; Frame < 14; ++Frame) { TickSwitch(); }
		TestEqual(TEXT("Raise completes at authored duration"), Shooter->FirstPersonSwitchLowerAlpha, 0.0f);
		TestFalse(TEXT("Completed Raise clears unmapped fallback"), Shooter->bProceduralEquipExpectedWeaponUnmapped);
	};

	// Reproduce an RPC with an unmapped new actor before CurrentWeapon replicates.
	Shooter->CurrentWeapon = Previous;
	Shooter->ClientBeginProceduralEquipRaise_Implementation(nullptr, Previous);
	TickSwitch();
	TestEqual(TEXT("Old weapon stays fully lowered"), Shooter->FirstPersonSwitchLowerAlpha, 1.0f);
	TestTrue(TEXT("Old weapon does not start Raise"),
		Shooter->FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon);
	Shooter->CurrentWeapon = nullptr;
	TickSwitch();
	TestTrue(TEXT("Transient null CurrentWeapon keeps waiting"),
		Shooter->FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon);
	Shooter->CurrentWeapon = Granted;
	TickSwitch();
	CompleteRaise();

	// CurrentWeapon may also arrive before the Raise RPC.
	Shooter->CurrentWeapon = Granted;
	Shooter->ClientBeginProceduralEquipRaise_Implementation(nullptr, Previous);
	TickSwitch();
	CompleteRaise();

	Shooter->CurrentWeapon = nullptr;
	Shooter->ClientBeginProceduralEquipRaise_Implementation(nullptr, nullptr);
	TickSwitch();
	TestTrue(TEXT("Unarmed acquisition waits for a real weapon"),
		Shooter->FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon);
	Shooter->CurrentWeapon = Granted;
	TickSwitch();
	CompleteRaise();

	Shooter->CurrentWeapon = Other;
	Shooter->ClientBeginProceduralEquipRaise_Implementation(Granted, Previous);
	TickSwitch();
	TestTrue(TEXT("Mapped target still requires exact actor equality"),
		Shooter->FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon);
	Shooter->CurrentWeapon = Granted;
	TickSwitch();
	CompleteRaise();

	Shooter->CurrentWeapon = Previous;
	Shooter->BeginProceduralEquipRaise(Granted);
	TickSwitch();
	TestTrue(TEXT("Listen/local acquisition waits for the exact target"),
		Shooter->FirstPersonSwitchVisualPhase == EFirstPersonWeaponSwitchVisualPhase::WaitingForWeapon);
	Shooter->CurrentWeapon = Granted;
	TickSwitch();
	CompleteRaise();

	Shooter->ClientBeginProceduralEquipRaise_Implementation(nullptr, Granted);
	Shooter->StartLocalProceduralWeaponSwitch(1);
	TestFalse(TEXT("Ordinary slot switch clears acquisition fallback"), Shooter->bProceduralEquipExpectedWeaponUnmapped);
	Shooter->ClientBeginProceduralEquipRaise_Implementation(nullptr, Granted);
	Shooter->UpdateLocalProceduralWeaponSwitch(3.6f);
	CompleteRaise();
	return true;
}

bool FOutlierShooterPresentationAnimationTest::RunTest(const FString& Parameters)
{
	FScopedSuitInteractionTestWorld TestWorld;
	FShooterPresentationConfiguration Configuration;
	if (!TestWorld.Initialize(*this) || !LoadSuitPresentationConfiguration(*this, Configuration))
	{
		return false;
	}
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!TestNotNull(TEXT("Shooter BP exists"), ShooterClass))
	{
		return false;
	}
	AShooterCharacter* Shooter = TestWorld.World->SpawnActorDeferred<AShooterCharacter>(ShooterClass,
		FTransform::Identity, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!TestNotNull(TEXT("Animation test Shooter spawns"), Shooter))
	{
		return false;
	}
	// 같은 Mesh/ABP를 사용해 인스턴스 재생성 없이 상태만 바뀌는 경계도 검증한다.
	Shooter->PreSuitPresentation = Configuration;
	Shooter->SuitPresentation = Configuration;
	Shooter->FinishSpawning(FTransform::Identity);
	if (!Shooter->HasActorBegunPlay())
	{
		Shooter->DispatchBeginPlay();
	}
	TestTrue(TEXT("PreSuit applies"), Shooter->SetSuitPresentation(false));
	// 재생 에셋 없이 섹션 선택을 검증한다. ADS 판정은 복제된 현재 Aim 값이 아니라 발사 RPC의 스냅샷을 사용한다.
	UAnimMontage* FireWithADS = NewObject<UAnimMontage>(Shooter);
	UAnimMontage* LegacyFire = NewObject<UAnimMontage>(Shooter);
	for (EWeaponType Type : { EWeaponType::Rifle, EWeaponType::Pistol })
	{
		const FName HipSection = Shooter->ResolveMontageSectionNameForWeapon(Type);
		const FName ADSSection = Type == EWeaponType::Rifle
			? Shooter->ThirdPersonRifleADSFireSectionName : Shooter->ThirdPersonPistolADSFireSectionName;
		FireWithADS->CompositeSections.AddDefaulted_GetRef().SectionName = HipSection;
		FireWithADS->CompositeSections.AddDefaulted_GetRef().SectionName = ADSSection;
		LegacyFire->CompositeSections.AddDefaulted_GetRef().SectionName = HipSection;
		TestEqual(TEXT("Hip fire retains weapon section"),
			Shooter->ResolveThirdPersonFireSectionName(FireWithADS, Type, false), HipSection);
		TestEqual(TEXT("ADS fire selects dedicated section"),
			Shooter->ResolveThirdPersonFireSectionName(FireWithADS, Type, true), ADSSection);
		TestEqual(TEXT("Missing ADS section falls back to hip fire"),
			Shooter->ResolveThirdPersonFireSectionName(LegacyFire, Type, true), HipSection);
		TestEqual(TEXT("Missing montage preserves legacy section selection"),
			Shooter->ResolveThirdPersonFireSectionName(nullptr, Type, true), HipSection);
	}
	const FName SavedADSSection = Shooter->ThirdPersonPistolADSFireSectionName;
	Shooter->ThirdPersonPistolADSFireSectionName = NAME_None;
	TestEqual(TEXT("Unset ADS section falls back to hip fire"),
		Shooter->ResolveThirdPersonFireSectionName(FireWithADS, EWeaponType::Pistol, true), Shooter->PistolMontageSectionName);
	Shooter->ThirdPersonPistolADSFireSectionName = TEXT("CustomPistolADS");
	FireWithADS->CompositeSections.AddDefaulted_GetRef().SectionName = Shooter->ThirdPersonPistolADSFireSectionName;
	TestEqual(TEXT("Configured ADS section is respected"),
		Shooter->ResolveThirdPersonFireSectionName(FireWithADS, EWeaponType::Pistol, true), Shooter->ThirdPersonPistolADSFireSectionName);
	Shooter->ThirdPersonPistolADSFireSectionName = SavedADSSection;
	TestEqual(TEXT("Non-firearm keeps default section even when aiming"),
		Shooter->ResolveThirdPersonFireSectionName(FireWithADS, EWeaponType::Melee, true), Shooter->DefaultMontageSectionName);
	ASuitInteractionTestRifle* Weapon = TestWorld.World->SpawnActor<ASuitInteractionTestRifle>();
	if (!TestNotNull(TEXT("Procedural test weapon spawns"), Weapon))
	{
		return false;
	}
	UProceduralAnimValues* Common = NewObject<UProceduralAnimValues>(Weapon);
	UProceduralAnimValues* PreSuit = NewObject<UProceduralAnimValues>(Weapon);
	UProceduralAnimValues* Suit = NewObject<UProceduralAnimValues>(Weapon);
	PreSuit->WeaponValues.FirstPersonRecoilMultiplier = 2.0f;
	PreSuit->WeaponValues.ThirdPersonRecoilMultiplier = 3.0f;
	PreSuit->WeaponValues.ThirdPersonSprintMultiplier = 4.0f;
	PreSuit->WeaponValues.ThirdPersonWallOffsetMultiplier = 5.0f;
	Suit->WeaponValues.FirstPersonRecoilMultiplier = 6.0f;
	Suit->WeaponValues.ThirdPersonRecoilMultiplier = 7.0f;
	Suit->WeaponValues.ThirdPersonSprintMultiplier = 8.0f;
	Suit->WeaponValues.ThirdPersonWallOffsetMultiplier = 9.0f;
	Weapon->ConfigureProceduralValues(Common, PreSuit, Suit);
	TestTrue(TEXT("Ownerless weapon uses common DA"), Weapon->GetFirstPersonProceduralValues() == Common);
	Shooter->CurrentWeapon = Weapon;
	Weapon->OnEquipped(Shooter);
	TestTrue(TEXT("PreSuit selects own DA"), Weapon->GetFirstPersonProceduralValues() == PreSuit);
	TestEqual(TEXT("PreSuit FP recoil"), Weapon->GetFirstPersonProceduralRecoilMultiplier(), 2.0f);
	TestEqual(TEXT("PreSuit TP recoil"), Weapon->GetThirdPersonProceduralRecoilMultiplier(), 3.0f);
	TestEqual(TEXT("PreSuit TP sprint"), Weapon->GetThirdPersonProceduralSprintMultiplier(), 4.0f);
	TestEqual(TEXT("PreSuit TP wall"), Weapon->GetThirdPersonProceduralWallOffsetMultiplier(), 5.0f);

	UShooterFirstPersonAnimInstance* FP = Cast<UShooterFirstPersonAnimInstance>(Shooter->GetFirstPersonMesh()->GetAnimInstance());
	UShooterAnimInstance* TP = Cast<UShooterAnimInstance>(Shooter->GetMesh()->GetAnimInstance());
	if (!TestNotNull(TEXT("FP instance exists"), FP) || !TestNotNull(TEXT("TP instance exists"), TP))
	{
		return false;
	}
	FP->RefreshPresentationState();
	// Reuse the DA/runtime contract without routing melee through firearm IK.
	UShooterFirstPersonAnimInstance* DetailFP = NewObject<UShooterFirstPersonAnimInstance>(Shooter->GetFirstPersonMesh());
	UProceduralAnimValues* DetailValues = NewObject<UProceduralAnimValues>(Weapon);
	DetailValues->WeaponValues.HipPoseLoc = FVector(1.0f, 2.0f, 3.0f);
	DetailValues->WeaponValues.SwayLocAmplitude = FVector(1.0f);
	DetailValues->WeaponValues.SwayRotAmplitude = FRotator(2.0f, 2.0f, 2.0f);
	DetailValues->WeaponValues.JumpLandLoc = FVector(0.0f, 0.0f, -2.0f);
	Weapon->ConfigureProceduralValues(DetailValues, DetailValues, DetailValues);
	Weapon->SetTestWeaponType(EWeaponType::Melee);
	DetailFP->CachedShooterCharacter = Shooter;
	DetailFP->RefreshPresentationState();
	DetailFP->bEnableProceduralWallOffset = false;
	const FVector SavedVelocity = Shooter->GetCharacterMovement()->Velocity;
	Shooter->GetCharacterMovement()->Velocity = FVector(150.0f, 0.0f, 0.0f);
	const auto SettleDetail = [&]()
	{
		for (int32 Frame = 0; Frame < 180; ++Frame)
		{
			DetailFP->NativeUpdateAnimation(1.0f / 60.0f);
		}
	};
	SettleDetail();
	TestTrue(TEXT("Melee walk alpha is enabled"), DetailFP->ViewModelProceduralRuntime.ForwardWalkAlpha > 0.9f);
	TestFalse(TEXT("Melee DA produces walk bob"), DetailFP->ViewModelProceduralRuntime.ForwardWalkAnimLoc.IsNearlyZero());
	DetailFP->PrevAimRot.Yaw -= 6.0f;
	DetailFP->UpdateFirstPersonProceduralValues(1.0f / 60.0f);
	DetailFP->ViewModelJumpLandAlpha = 1.0f;
	DetailFP->UpdateFirstPersonProceduralRuntime(1.0f / 60.0f);
	TestFalse(TEXT("Melee DA produces look sway"), DetailFP->ViewModelProceduralRuntime.SwayLoc.IsNearlyZero());
	TestTrue(TEXT("Melee jump offset is enabled"), DetailFP->ViewModelProceduralRuntime.JumpLandAlpha > 0.9f);
	TestEqual(TEXT("Melee keeps DA hip location"), DetailFP->ViewModelProceduralRuntime.HipPoseLoc, DetailValues->WeaponValues.HipPoseLoc);
	TestEqual(TEXT("Melee procedural sprint stays disabled"), DetailFP->ViewModelProceduralRuntime.SprintAlpha, 0.0f);
	TestEqual(TEXT("Melee final hand IK stays disabled"), DetailFP->ViewModelProceduralRuntime.LeftHandFinalIKAlpha, 0.0f);
	DetailFP->bIsSprinting = true;
	DetailFP->UpdateFirstPersonProceduralRuntime(1.0f / 60.0f);
	TestTrue(TEXT("Sprint animation receives no melee walk bob"), DetailFP->ViewModelProceduralRuntime.ForwardWalkAnimLoc.IsNearlyZero());
	for (ECombatState State : { ECombatState::Attack, ECombatState::Recovery })
	{
		Shooter->CombatState = State;
		SettleDetail();
		TestTrue(TEXT("Melee action suppresses detail"), DetailFP->ViewModelNonSprintProceduralAlpha < 0.01f);
		TestTrue(TEXT("Melee action suppresses walk bob"), DetailFP->ViewModelProceduralRuntime.ForwardWalkAnimLoc.IsNearlyZero());
		TestEqual(TEXT("Melee action retains hip location"), DetailFP->ViewModelProceduralRuntime.HipPoseLoc, DetailValues->WeaponValues.HipPoseLoc);
	}
	Shooter->CombatState = ECombatState::Idle;
	SettleDetail();
	TestTrue(TEXT("Melee detail returns after recovery"), DetailFP->ViewModelProceduralRuntime.ForwardWalkAlpha > 0.9f);
	Shooter->GetCharacterMovement()->Velocity = FVector::ZeroVector;
	SettleDetail();
	TestTrue(TEXT("Stationary melee has no walk tilt"), DetailFP->ViewModelProceduralRuntime.ForwardWalkLoc.IsNearlyZero());
	Weapon->SetTestWeaponType(EWeaponType::Rifle);
	DetailFP->RefreshPresentationState();
	Shooter->GetCharacterMovement()->Velocity = FVector(150.0f, 0.0f, 0.0f);
	SettleDetail();
	TestTrue(TEXT("Firearm walk detail remains enabled"), DetailFP->ViewModelProceduralRuntime.ForwardWalkAlpha > 0.9f);
	TestTrue(TEXT("Melee sway resets before firearm use"), DetailFP->ViewModelProceduralRuntime.SwayLoc.IsNearlyZero());
	// Equip is a gameplay lock; Lower/Raise must keep the ordinary firearm grip.
	DetailFP->ViewModelLeftHandIKAlpha = 1.0f;
	DetailFP->bIsEquipping = true;
	DetailFP->UpdateFirstPersonProceduralRuntime(1.0f / 60.0f);
	TestEqual(TEXT("Equip retains the ordinary grip IK"), DetailFP->ViewModelProceduralRuntime.LeftHandIKAlpha, 1.0f);
	TestEqual(TEXT("Equip retains the final grip IK"), DetailFP->ViewModelProceduralRuntime.LeftHandFinalIKAlpha, 1.0f);
	TestEqual(TEXT("Equip does not free the left hand"), DetailFP->ViewModelProceduralRuntime.LeftHandFreeAlpha, 0.0f);
	DetailFP->ViewModelReloadPoseAlpha = 1.0f;
	DetailFP->ViewModelReloadIKBlendAlpha = 1.0f;
	DetailFP->UpdateFirstPersonProceduralRuntime(1.0f / 60.0f);
	TestEqual(TEXT("Reload still releases ordinary grip IK"), DetailFP->ViewModelProceduralRuntime.LeftHandIKAlpha, 0.0f);
	TestEqual(TEXT("Reload retains its action IK"), DetailFP->ViewModelProceduralRuntime.LeftHandReloadIKAlpha,
		DetailValues->WeaponValues.LeftHandReloadIKAlpha);
	TestEqual(TEXT("Reload keeps final grip IK disabled"), DetailFP->ViewModelProceduralRuntime.LeftHandFinalIKAlpha, 0.0f);
	DetailFP->ViewModelReloadPoseAlpha = 0.0f;
	DetailFP->ViewModelReloadIKBlendAlpha = 0.0f;
	DetailFP->bIsEquipping = false;
	Shooter->GetCharacterMovement()->Velocity = SavedVelocity;
	Weapon->ConfigureProceduralValues(Common, PreSuit, Suit);
	FP->RefreshPresentationState();
	FP->ViewModelRecoilLoc = FVector(10.0f);
	FP->ReloadAimAlpha = 1.0f;
	FP->LastLeftHandActionGripOffsetLoc = FVector(20.0f);
	FP->bWeaponSwitchPoseActive = true;
	TP->ThirdPersonRecoilLocTarget = FVector(30.0f);
	TestTrue(TEXT("Suit applies with same weapon and ABP"), Shooter->SetSuitPresentation(true));
	TestTrue(TEXT("FP instance is retained"), Shooter->GetFirstPersonMesh()->GetAnimInstance() == FP);
	TestTrue(TEXT("Same weapon now selects Suit DA"), Weapon->GetFirstPersonProceduralValues() == Suit);
	TestTrue(TEXT("FP immediately reads Suit DA"), FP->CurrentProceduralValues == Suit);
	TestTrue(TEXT("FP recoil resets"), FP->ViewModelRecoilLoc.IsNearlyZero());
	TestEqual(TEXT("Old reload aim blend resets"), FP->ReloadAimAlpha, 0.0f);
	TestTrue(TEXT("Old IK return cache resets"), FP->LastLeftHandActionGripOffsetLoc.IsNearlyZero());
	TestFalse(TEXT("Old weapon pose blend resets"), FP->bWeaponSwitchPoseActive);
	TestTrue(TEXT("TP recoil resets"), TP->ThirdPersonRecoilLocTarget.IsNearlyZero());
	TestEqual(TEXT("Suit FP recoil"), Weapon->GetFirstPersonProceduralRecoilMultiplier(), 6.0f);
	TestEqual(TEXT("Suit TP recoil"), Weapon->GetThirdPersonProceduralRecoilMultiplier(), 7.0f);
	TestEqual(TEXT("Suit TP sprint"), Weapon->GetThirdPersonProceduralSprintMultiplier(), 8.0f);
	TestEqual(TEXT("Suit TP wall"), Weapon->GetThirdPersonProceduralWallOffsetMultiplier(), 9.0f);
	FP->ViewModelRecoilLoc = FVector(11.0f);
	TestTrue(TEXT("Same state reapplies"), Shooter->SetSuitPresentation(true));
	TestEqual(TEXT("Idempotent apply retains live recoil"), FP->ViewModelRecoilLoc, FVector(11.0f));
	TestEqual(TEXT("Shared PreSuit asset is not modified"), PreSuit->WeaponValues.FirstPersonRecoilMultiplier, 2.0f);
	Shooter->PreSuitPresentation.ThirdPersonAnimClass = nullptr;
	AddExpectedError(TEXT("rejected authoritative PreSuit presentation"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("Invalid presentation update is rejected"), Shooter->SetSuitPresentation(false));
	TestTrue(TEXT("Rejected update retains applied Suit DA"), Weapon->GetFirstPersonProceduralValues() == Suit);
	TestEqual(TEXT("Rejected update retains animation cache"), FP->ViewModelRecoilLoc, FVector(11.0f));
	Shooter->PreSuitPresentation = Configuration;

	Weapon->ConfigureProceduralValues(Common, PreSuit, nullptr);
	TestTrue(TEXT("Missing Suit uses common, not PreSuit"), Weapon->GetFirstPersonProceduralValues() == Common);
	Weapon->ConfigureProceduralValues(nullptr, PreSuit, nullptr);
	TestNull(TEXT("Missing Suit/common does not use PreSuit"), Weapon->GetFirstPersonProceduralValues());
	TestEqual(TEXT("Missing DA preserves default multiplier"), Weapon->GetThirdPersonProceduralSprintMultiplier(), 1.0f);
	Weapon->ConfigureProceduralValues(Common, nullptr, Suit);
	TestTrue(TEXT("PreSuit restore applies"), Shooter->SetSuitPresentation(false));
	TestTrue(TEXT("Missing PreSuit uses common, not Suit"), Weapon->GetFirstPersonProceduralValues() == Common);
	Weapon->ConfigureProceduralValues(Common, Suit, Suit);
	FP->ViewModelRecoilLoc = FVector(12.0f);
	TestTrue(TEXT("Shared DA state change applies"), Shooter->SetSuitPresentation(true));
	TestTrue(TEXT("State change resets even with shared DA"), FP->ViewModelRecoilLoc.IsNearlyZero());
	Weapon->SetProceduralTestOwner(nullptr);
	TestTrue(TEXT("Owner loss restores common selection"), Weapon->GetFirstPersonProceduralValues() == Common);
	ACharacter* OtherOwner = TestWorld.World->SpawnActor<ACharacter>();
	if (!TestNotNull(TEXT("Non-Shooter owner spawns"), OtherOwner))
	{
		return false;
	}
	Weapon->SetProceduralTestOwner(OtherOwner);
	TestTrue(TEXT("Other roles keep common DA"), Weapon->GetFirstPersonProceduralValues() == Common);
	Weapon->SetProceduralTestOwner(Shooter);
	TestTrue(TEXT("Late Owner RepNotify selects applied Suit"), Weapon->GetFirstPersonProceduralValues() == Suit);

	const auto MakeMontage = [](USkeleton* Skeleton)
	{
		UAnimMontage* Montage = NewObject<UAnimMontage>(GetTransientPackage());
		Montage->SetSkeleton(Skeleton);
		return Montage;
	};
	UAnimMontage* PreFP = MakeMontage(Configuration.FirstPersonMesh->GetSkeleton());
	UAnimMontage* SuitFP = MakeMontage(Configuration.FirstPersonMesh->GetSkeleton());
	UAnimMontage* PreTP = MakeMontage(Configuration.ThirdPersonMesh->GetSkeleton());
	UAnimMontage* SuitTP = MakeMontage(Configuration.ThirdPersonMesh->GetSkeleton());
	const auto ConfigureMontages = [](FShooterMontageConfiguration& Target, UAnimMontage* First, UAnimMontage* Third)
	{
		Target.FirstPersonFire = Target.FirstPersonReload = First;
		Target.FirstPersonSlide = Target.FirstPersonMeleeAttack = First;
		Target.ThirdPersonFire = Target.ThirdPersonReload = Third;
		Target.ThirdPersonSlide = Target.ThirdPersonMeleeAttack = Target.ThirdPersonSwitch = Third;
	};
	ConfigureMontages(Shooter->PreSuitMontages, PreFP, PreTP);
	ConfigureMontages(Shooter->SuitMontages, SuitFP, SuitTP);
	for (EShooterMontageAction Action : { EShooterMontageAction::Fire, EShooterMontageAction::Reload,
		EShooterMontageAction::Slide, EShooterMontageAction::MeleeAttack })
	{
		TestTrue(TEXT("Suit FP action montage selected"), Shooter->GetActionMontage(Action, true) == SuitFP);
		TestTrue(TEXT("Suit TP action montage selected"), Shooter->GetActionMontage(Action, false) == SuitTP);
	}
	TestTrue(TEXT("Suit switch montage selected"), Shooter->GetThirdPersonSwitchMontage() == SuitTP);
	Shooter->SetSuitPresentation(false);
	TestTrue(TEXT("PreSuit FP selected"), Shooter->GetFirstPersonReloadMontage() == PreFP);
	TestTrue(TEXT("PreSuit TP selected"), Shooter->GetThirdPersonMeleeAttackMontage() == PreTP);
	TestTrue(TEXT("PreSuit switch selected"), Shooter->GetThirdPersonSwitchMontage() == PreTP);
	Shooter->PreSuitMontages.FirstPersonFire = nullptr;
	Shooter->FirstPersonFireMontage = PreFP;
	TestTrue(TEXT("Compatible legacy montage fallback works"), Shooter->GetActionMontage(EShooterMontageAction::Fire, true) == PreFP);
	UAnimMontage* Invalid = MakeMontage(NewObject<USkeleton>(GetTransientPackage()));
	Shooter->PreSuitMontages.FirstPersonFire = Invalid;
	AddExpectedError(TEXT("rejected incompatible 1P montage"), EAutomationExpectedErrorFlags::Contains, 2);
	TestNull(TEXT("Invalid explicit montage does not silently fallback"), Shooter->GetActionMontage(EShooterMontageAction::Fire, true));
	Shooter->PreSuitMontages.FirstPersonFire = nullptr;
	Shooter->FirstPersonFireMontage = Invalid;
	TestNull(TEXT("Invalid legacy montage is not played"), Shooter->GetActionMontage(EShooterMontageAction::Fire, true));

	// 실제 연결했던 인스턴스/몽타주를 보존하고, 상태 교체 시 종료 콜백을 먼저 제거한다.
	UShooterCombatComponent* Combat = Shooter->CombatComponent;
	Combat->BindReloadMontageEndedDelegates();
	TestTrue(TEXT("Reload captures selected PreSuit montage"), Combat->ActiveFirstPersonReloadMontage.Get() == PreFP);
	TestTrue(TEXT("Reload captures actual FP instance"), Combat->BoundFirstPersonReloadInstance.Get() == FP);
	Combat->bIsReloading = true;
	Shooter->BeginActionLock(EShooterActionLock::Reload);
	Shooter->SetSuitPresentation(true);
	TestFalse(TEXT("Old reload is cancelled"), Combat->IsReloading());
	TestFalse(TEXT("Old reload instance binding is cleared"), Combat->BoundFirstPersonReloadInstance.IsValid());
	Combat->HandleReloadMontageEnded(PreFP, false);
	TestFalse(TEXT("Old montage completion cannot restore reload"), Combat->IsReloading());

	// Switch 미설정/비호환이어도 1P Raise와 장착 잠금 종료는 유지한다. 두 presentation을 모두 검사한다.
	Shooter->FirstPersonSwitchRaiseDuration = 0.25f;
	Shooter->ThirdPersonSwitchMontage = nullptr;
	for (const bool bSuit : { false, true })
	{
		TestTrue(TEXT("Switch regression presentation applies"), Shooter->SetSuitPresentation(bSuit));
		FShooterMontageConfiguration& Montages = bSuit ? Shooter->SuitMontages : Shooter->PreSuitMontages;
		for (const bool bIncompatibleSwitch : { false, true })
		{
			Montages.ThirdPersonSwitch = bIncompatibleSwitch ? Invalid : nullptr;
			if (bIncompatibleSwitch)
			{
				AddExpectedError(TEXT("rejected incompatible 3P montage"), EAutomationExpectedErrorFlags::Contains, 1);
			}
			Shooter->EndActionLock(EShooterActionLock::Equip);
			Shooter->PlayEquipPresentation();
			TestEqual(TEXT("Initial equip uses Procedural Raise duration without Switch"),
				Shooter->GetWorldTimerManager().GetTimerRemaining(Shooter->ActionLockTimerHandle), 0.25f);
			TestFalse(TEXT("Initial equip never plays a 1P Equip montage"),
				Shooter->GetFirstPersonMesh()->GetAnimInstance()->Montage_IsPlaying(nullptr));
			Shooter->EndActionLock(EShooterActionLock::Equip);
			Shooter->BeginActionLock(EShooterActionLock::Equip);
			Shooter->PlayProceduralSwitchThirdPersonEquip(EWeaponType::Pistol);
			TestEqual(TEXT("Weapon replacement uses Procedural Raise duration without Switch"),
				Shooter->GetWorldTimerManager().GetTimerRemaining(Shooter->ActionLockTimerHandle), 0.25f);
			TestFalse(TEXT("Missing Switch never plays another 3P action montage"),
				Shooter->GetMesh()->GetAnimInstance()->Montage_IsPlaying(nullptr));
			TestWorld.AdvanceTime(0.3f);
			TestEqual(TEXT("Missing Switch cannot leave equip locked"), Shooter->GetActionLock(), EShooterActionLock::None);
		}
	}

	// 선택 플래그 없이도 슬롯 교체는 항상 Lower 완료를 기다린다. 이전/중복 응답은 교체를 반복하지 않는다.
	Shooter->SuitMontages.ThirdPersonSwitch = nullptr;
	ASuitInteractionTestRifle* SlotRifle = TestWorld.World->SpawnActor<ASuitInteractionTestRifle>();
	ASuitInteractionTestRifle* SlotPistol = TestWorld.World->SpawnActor<ASuitInteractionTestRifle>();
	if (!TestNotNull(TEXT("Slot regression Rifle spawns"), SlotRifle)
		|| !TestNotNull(TEXT("Slot regression Pistol spawns"), SlotPistol)) { return false; }
	SlotPistol->SetTestWeaponType(EWeaponType::Pistol);
	UShooterInventoryComponent* Inventory = Shooter->GetInventoryComponent();
	if (!TestNotNull(TEXT("Slot regression inventory exists"), Inventory)) { return false; }
	Inventory->HandleEquipWeapon(SlotRifle);
	TestEqual(TEXT("New Rifle equips immediately and raises"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(SlotRifle));
	TestFalse(TEXT("Procedural equip displays the weapon without Attach Notify"), SlotRifle->GetFirstPersonWeaponMesh()->bHiddenInGame);
	TestWorld.AdvanceTime(0.3f);
	Inventory->HandleEquipWeapon(SlotPistol);
	TestEqual(TEXT("New Pistol equips immediately and raises"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(SlotPistol));
	TestWorld.AdvanceTime(0.3f);
	Inventory->SelectWeaponSlot(EWeaponSlot::Primary);
	const int32 SwitchId = Shooter->ActiveProceduralSwitchId;
	TestEqual(TEXT("Slot selection keeps Pistol until Lower finishes"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(SlotPistol));
	TestEqual(TEXT("Slot selection acquires Equip lock"), Shooter->GetActionLock(), EShooterActionLock::Equip);
	Shooter->ServerConfirmProceduralWeaponLowered_Implementation(SwitchId - 1);
	TestEqual(TEXT("Stale Lower reply cannot replace the weapon"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(SlotPistol));
	Shooter->ServerConfirmProceduralWeaponLowered_Implementation(SwitchId);
	TestEqual(TEXT("Early matching Lower reply cannot shorten server Lower"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(SlotPistol));
	// 소유자의 확인은 서버 Lower 시간보다 먼저 도착할 수 있다. 실제 Lower가 끝난 뒤
	// 교체와 중복 응답 처리를 검사하여 시간 검증을 우회하지 않는다.
	// TimerManager는 첫 Tick에 예약을 활성화하므로 한 프레임의 활성화 지연도 포함한다.
	TestWorld.AdvanceTime(Shooter->GetFirstPersonSwitchLowerDuration() + 0.05f);
	TestEqual(TEXT("Server Lower completion equips Rifle"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(SlotRifle));
	Shooter->ServerConfirmProceduralWeaponLowered_Implementation(SwitchId);
	TestEqual(TEXT("Duplicate Lower reply leaves Rifle unchanged"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(SlotRifle));
	TestWorld.AdvanceTime(0.3f);
	TestEqual(TEXT("Mandatory Switch releases Equip lock after Raise"), Shooter->GetActionLock(), EShooterActionLock::None);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierSuitTeleportPlacementTest,
	"Outlier.Interaction.Suit.TeleportPlacement", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierSuitTeleportPlacementTest::RunTest(const FString& Parameters)
{
	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this)) { return false; }
	UWorld* World = TestWorld.World;
	const FVector Origin(0.0f, 0.0f, 1000.0f);
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	if (!TestNotNull(TEXT("Placement Shooter class"), ShooterClass)
		|| !TestNotNull(TEXT("Placement Partner class"), PartnerClass)) { return false; }
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = World->SpawnActor<AShooterCharacter>(ShooterClass, Origin, FRotator::ZeroRotator, SpawnParameters);
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(PartnerClass, Origin + FVector(1000.0f, 0.0f, 0.0f), FRotator::ZeroRotator, SpawnParameters);
	ASuitInteractionTestActor* Suit = World->SpawnActor<ASuitInteractionTestActor>();
	if (!TestNotNull(TEXT("Placement Shooter"), Shooter)
		|| !TestNotNull(TEXT("Placement Partner"), Partner) || !TestNotNull(TEXT("Placement Suit"), Suit)) { return false; }
	Shooter->SuitTransitionPartner = Partner;
	Shooter->SuitTransitionInteraction = Suit;
	Suit->SetPartnerTeleportOffset(FVector(0.0f, 200.0f, 0.0f));

	// 최종 좌표는 비어 있지만 중간에 얇은 벽이 있는 배치를 만든다. 반대편으로 관통하면 실패해야 한다.
	auto AddWall = [World, Origin](const FVector& Offset, const FVector& Extent)
	{
		AActor* Wall = World->SpawnActor<AActor>();
		UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
		Wall->SetRootComponent(Box);
		Box->SetBoxExtent(Extent);
		Box->SetCollisionProfileName(TEXT("BlockAll"));
		Box->SetMobility(EComponentMobility::Movable);
		Box->RegisterComponent();
		Wall->SetActorLocation(Origin + Offset);
		World->GetPhysicsScene()->ProcessDeferredCreatePhysicsState();
		return Wall;
	};
	auto ResolvePlacement = [Shooter, Partner, Suit, &TestWorld]()
	{
		FPlayerRelocationRequest Request;
		Request.MovingCharacter = Partner;
		Request.Anchor = Shooter;
		Request.Reference = Shooter->GetActorTransform();
		Request.Mode = EPlayerRelocationMode::Flight;
		Request.bPreferOffset = true;
		Request.bRequireAnchorSweep = true;
		// 슈트 연출은 10초보다 길게 설정할 수도 있다. 공통 탐색이 양자도약 제한을 강제하지 않는지 검증한다.
		Request.TimeoutSeconds = 20.0;
		const FStructProperty* OffsetProperty = FindFProperty<FStructProperty>(Suit->GetClass(), TEXT("PartnerTeleportOffset"));
		if (!OffsetProperty) return false;
		Request.PreferredLocalOffset = *OffsetProperty->ContainerPtrToValuePtr<FVector>(Suit);
		Request.InitialRadius = FMath::Max(200.0f, float(Request.PreferredLocalOffset.Size2D()));
		Request.ExpandedRadius = FMath::Max(300.0f, Request.InitialRadius + 100.0f);
		Request.GridSpacing = FMath::Max(50.0f, Request.ExpandedRadius / 6.0f);
		TStrongObjectPtr<UPlayerRelocationQuery> Query(NewObject<UPlayerRelocationQuery>());
		if (!Query->Start(Request, [](const FPlayerRelocationResult&) {})) return false;
		TestWorld.CompleteQueries();
		return Query->GetResult().Status == EPlayerRelocationStatus::Success && Query->Revalidate()
			&& Partner->TeleportTo(Query->GetResult().Location, Partner->GetActorRotation(), false, true);
	};
	auto ExpectPlacement = [this, Partner, Origin, &ResolvePlacement](const TCHAR* Label, float RelativeHeight = 0.0f)
	{
		TestTrue(Label, ResolvePlacement());
		TestTrue(FString(Label) + TEXT(" selects a safe nearby flight candidate"),
			FVector::Dist2D(Partner->GetActorLocation(), Origin) <= 300.1f
			&& FMath::IsNearlyEqual(Partner->GetActorLocation().Z, Origin.Z + RelativeHeight, 0.1f));
	};
	ExpectPlacement(TEXT("Open space uses preferred right side"));
	TestTrue(TEXT("Unblocked preferred offset retains the original presentation"),
		Partner->GetActorLocation().Equals(Origin + FVector(0, 200, 0), 0.1f));
	AActor* RightWall = AddWall(FVector(0.0f, 100.0f, 0.0f), FVector(75.0f, 3.0f, 500.0f));
	const UCapsuleComponent* Capsule = Partner->GetCapsuleComponent();
	FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(SuitTeleportPlacementTest), false, Partner);
	QueryParams.AddIgnoredActor(Shooter);
	const FCollisionResponseParams ResponseParams(Capsule->GetCollisionResponseToChannels());
	TestFalse(TEXT("Thin wall leaves preferred destination itself empty"), World->OverlapBlockingTestByChannel(
		Origin + FVector(0.0f, 200.0f, 0.0f), FQuat::Identity, Capsule->GetCollisionObjectType(),
		Capsule->GetCollisionShape(), QueryParams, ResponseParams));
	ExpectPlacement(TEXT("Thin right wall selects another reachable candidate"));
	AActor* LeftWall = AddWall(FVector(0.0f, -100.0f, 0.0f), FVector(75.0f, 3.0f, 500.0f));
	ExpectPlacement(TEXT("Both sides blocked still find reachable nearby space"));
	AActor* BackWall = AddWall(FVector(-100.0f, 0.0f, 0.0f), FVector(3.0f, 75.0f, 500.0f));
	ExpectPlacement(TEXT("Three sides blocked still find reachable nearby space"));
	AActor* FrontWall = AddWall(FVector(100.0f, 0.0f, 0.0f), FVector(3.0f, 75.0f, 500.0f));
	// 네 방향의 기존 선호점이 막혀도 안쪽 후보는 유효할 수 있다. 겹치지 않는 두 캡슐이 들어갈 수 없게 좁힌다.
	RightWall->SetActorLocation(Origin + FVector(0, 60, 0));
	LeftWall->SetActorLocation(Origin + FVector(0, -60, 0));
	BackWall->SetActorLocation(Origin + FVector(-60, 0, 0));
	FrontWall->SetActorLocation(Origin + FVector(60, 0, 0));
	const FVector BeforeRejectedMove = Partner->GetActorLocation();
	TestFalse(TEXT("Four walls reject every candidate"), ResolvePlacement());
	TestEqual(TEXT("Rejected placement preserves Partner position"), Partner->GetActorLocation(), BeforeRejectedMove);
	for (AActor* Wall : { RightWall, LeftWall, BackWall, FrontWall }) { Wall->Destroy(); }

	// 중심선만 통과해도 캡슐 가장자리가 걸리는 기둥은 거부한다. 실제 이동 충돌 폭을 검사한다.
	AActor* EdgeObstacle = AddWall(FVector(Capsule->GetScaledCapsuleRadius() * 0.75f, 100.0f, 0.0f), FVector(2.0f, 3.0f, 500.0f));
	FHitResult Hit;
	TestFalse(TEXT("Edge obstacle does not block center ray"), World->LineTraceSingleByChannel(
		Hit, Origin, Origin + FVector(0.0f, 200.0f, 0.0f), Capsule->GetCollisionObjectType(), QueryParams, ResponseParams));
	ExpectPlacement(TEXT("Capsule edge obstacle selects another swept candidate"));
	EdgeObstacle->Destroy();

	AActor* InitialOverlap = AddWall(FVector::ZeroVector, FVector(3.0f, 3.0f, 500.0f));
	const FVector BeforeInitialOverlap = Partner->GetActorLocation();
	TestFalse(TEXT("Initial world penetration rejects placement"), ResolvePlacement());
	TestEqual(TEXT("Initial penetration preserves Partner"), Partner->GetActorLocation(), BeforeInitialOverlap);
	InitialOverlap->Destroy();

	// 호출 기준은 Shooter다. 멀리 있던 Partner와 Shooter 사이의 벽은 합류를 막지 않는다.
	AActor* DistantWall = AddWall(FVector(500.0f, 0.0f, 0.0f), FVector(3.0f, 500.0f, 500.0f));
	Partner->TeleportTo(Origin + FVector(1000.0f, 0.0f, 0.0f), FRotator::ZeroRotator, false, true);
	ExpectPlacement(TEXT("Wall at old Partner location does not block summon"));
	DistantWall->Destroy();
	Shooter->SetActorRotation(FRotator(0.0f, 90.0f, 0.0f));
	ExpectPlacement(TEXT("Shooter yaw rotates preferred offset"));
	TestTrue(TEXT("Unblocked preferred offset follows saved Shooter yaw"),
		Partner->GetActorLocation().Equals(Origin + FVector(-200, 0, 0), 0.1f));
	RightWall = AddWall(FVector(-100.0f, 0.0f, 0.0f), FVector(3.0f, 75.0f, 500.0f));
	ExpectPlacement(TEXT("Rotated preferred wall still allows another reachable candidate"));
	RightWall->Destroy();
	// CharacterMovement가 유지하는 실제 바닥 간격에서 합류를 검증한다. 높이 오프셋도 대체 위치에 유지한다.
	Shooter->SetActorRotation(FRotator::ZeroRotator);
	const float HalfHeight = Capsule->GetScaledCapsuleHalfHeight();
	const float FloorDistance = (UCharacterMovementComponent::MIN_FLOOR_DIST + UCharacterMovementComponent::MAX_FLOOR_DIST) * 0.5f;
	AActor* Floor = AddWall(FVector(0.0f, 0.0f, -HalfHeight - FloorDistance - 10.0f), FVector(1000.0f, 1000.0f, 10.0f));
	ExpectPlacement(TEXT("Normal grounded floor clearance permits summon"));
	Suit->SetPartnerTeleportOffset(FVector(0.0f, 250.0f, 40.0f));
	RightWall = AddWall(FVector(0.0f, 125.0f, 0.0f), FVector(75.0f, 3.0f, 500.0f));
	ExpectPlacement(TEXT("Fallback preserves configured flight height"), 40.0f);
	RightWall->Destroy();
	Floor->Destroy();
	Suit->SetPartnerTeleportOffset(FVector::ZeroVector);
	TestTrue(TEXT("Zero preferred offset finds a separate safe nearby candidate"), ResolvePlacement());
	TestTrue(TEXT("Zero preferred offset does not overlap Shooter"),
		FVector::Dist2D(Partner->GetActorLocation(), Shooter->GetActorLocation())
			>= Capsule->GetScaledCapsuleRadius() + Shooter->GetCapsuleComponent()->GetScaledCapsuleRadius());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierSuitTransitionTest,
	"Outlier.Interaction.Suit.Transition",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierSuitTransitionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this)) { return false; }
	FShooterPresentationConfiguration Configuration;
	if (!LoadSuitPresentationConfiguration(*this, Configuration)) { return false; }
	UWorld* World = TestWorld.World;
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActorDeferred<AShooterCharacter>(
		ShooterClass, FTransform::Identity, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn) : nullptr;
	if (!TestNotNull(TEXT("Shooter spawns"), Shooter)) { return false; }
	Shooter->PreSuitPresentation = Configuration;
	Shooter->SuitPresentation = Configuration;
	Shooter->FinishSpawning(FTransform::Identity);
	APartnerCharacter* Partner = PartnerClass ? World->SpawnActor<APartnerCharacter>(PartnerClass) : nullptr;
	ASuitTransitionTestPlayerController* ShooterController = World->SpawnActor<ASuitTransitionTestPlayerController>();
	ASuitTransitionTestPlayerController* PartnerController = World->SpawnActor<ASuitTransitionTestPlayerController>();
	ASuitTransitionTestPlayerController* OtherController = World->SpawnActor<ASuitTransitionTestPlayerController>();
	AOutlierPlayerState* ShooterPS = World->SpawnActor<AOutlierPlayerState>();
	AOutlierPlayerState* PartnerPS = World->SpawnActor<AOutlierPlayerState>();
	if (!Partner || !ShooterController || !PartnerController || !OtherController || !ShooterPS || !PartnerPS)
	{
		AddError(TEXT("Transition participants did not spawn"));
		return false;
	}
	if (!Shooter->HasActorBegunPlay()) { Shooter->DispatchBeginPlay(); }
	if (!Partner->HasActorBegunPlay()) { Partner->DispatchBeginPlay(); }
	ShooterController->Possess(Shooter);
	PartnerController->Possess(Partner);
	Shooter->SetPlayerState(ShooterPS);
	Partner->SetPlayerState(PartnerPS);
	ShooterPS->SetPlayerRole(EOutlierPlayerRole::Shooter);
	PartnerPS->SetPlayerRole(EOutlierPlayerRole::Partner);
	ShooterPS->SetPairId(0);
	PartnerPS->SetPairId(0);
	ShooterPS->SetShooterCharacter(Shooter);
	ShooterPS->SetPartnerCharacter(Partner);
	PartnerPS->SetShooterCharacter(Shooter);
	PartnerPS->SetPartnerCharacter(Partner);
	ASuitInteractionTestActor* Suit = World->SpawnActorDeferred<ASuitInteractionTestActor>(
		ASuitInteractionTestActor::StaticClass(), FTransform::Identity, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!TestNotNull(TEXT("Suit spawns"), Suit)) { return false; }
	Suit->Configure(NewObject<UStaticMesh>(GetTransientPackage()), Configuration.FirstPersonMesh, Configuration.ThirdPersonMesh);
	Suit->FinishSpawning(FTransform::Identity);
	if (!Suit->HasActorBegunPlay()) { Suit->DispatchBeginPlay(); }
	// 실제 예약 경로가 읽는 월드 볼륨을 설정한다. 각 예약은 이 값을 서버 스냅샷으로 고정한다.
	AOutlierPostProcessVolume* TimingVolume = World->SpawnActor<AOutlierPostProcessVolume>();
	if (!TestNotNull(TEXT("Suit timing volume spawns"), TimingVolume)) { return false; }
	TimingVolume->bUnbound = true;
	FOutlierScreenTransitionTiming& Timing = TimingVolume->ScreenTransitionTiming;
	Timing.FadeOutDuration = 0.2f;
	Timing.BlackHoldDuration = 0.0f;
	Timing.FadeInDuration = 0.0f;
	Shooter->SuitTransitionResponseTimeout = 0.5f;
	AWeaponBase* StoredRifle = ReadObjectProperty<AWeaponBase>(Suit, TEXT("StoredShooterRifle"));
	AWeaponBase* StoredPartnerWeapon = ReadObjectProperty<AWeaponBase>(Suit, TEXT("StoredPartnerPistol"));
	if (!StoredRifle || !StoredPartnerWeapon) { AddError(TEXT("Stored weapons did not spawn")); return false; }

	Shooter->SetRole(ROLE_SimulatedProxy);
	TestFalse(TEXT("Non-authority request cannot reserve"), Suit->Interact(Shooter));
	TestFalse(TEXT("Non-authority request grants nothing"), ShooterPS->GetAcquiredSuit());
	Shooter->SetRole(ROLE_Authority);
	Timing.FadeOutDuration = -1.0f;
	TestFalse(TEXT("Negative timing rejects reservation"), Suit->Interact(Shooter));
	Timing.FadeOutDuration = 0.2f;
	Shooter->SuitTransitionResponseTimeout = Timing.FadeOutDuration;
	TestFalse(TEXT("Timeout equal to longest phase duration rejects reservation"), Suit->Interact(Shooter));
	Shooter->SuitTransitionResponseTimeout = 0.5f;
	ShooterController->bTestLocalController = false;
	ShooterController->ClientSetSuitTransitionPhase_Implementation(Shooter, FGuid::NewGuid(), ESuitTransitionPhase::FadingOut, Timing, FVector::ZeroVector);
	TestTrue(TEXT("A non-local controller does not start local presentation"),
		ShooterController->FadeOutRequests == 0 && !ShooterController->LocalSuitTransitionId.IsValid());
	ShooterController->bTestLocalController = true;
	TestTrue(TEXT("Valid request reserves"), Suit->Interact(Shooter));
	FGuid Id = Shooter->GetSuitTransitionId();
	TestTrue(TEXT("Only participating controllers receive fade out requests"),
		ShooterController->FadeOutRequests == 1 && PartnerController->FadeOutRequests == 1 && OtherController->FadeOutRequests == 0);
	TestTrue(TEXT("Controllers cache the current ID without manufacturing ready responses"),
		ShooterController->LocalSuitTransitionId == Id && PartnerController->LocalSuitTransitionId == Id
		&& !Shooter->bSuitTransitionShooterReady && !Shooter->bSuitTransitionPartnerReady);
	TestEqual(TEXT("Fade out request uses the server duration"), ShooterController->LastFadeDuration, Timing.FadeOutDuration);
	TestEqual(TEXT("Partner receives the same server duration"), PartnerController->LastFadeDuration, Timing.FadeOutDuration);
	TestTrue(TEXT("Reserved participants remain valid while transition owns their blocks"),
		Shooter->ValidateSuitTransitionParticipants(false));
	TestFalse(TEXT("Reserved participants cannot be treated as a new reservation"),
		Shooter->ValidateSuitTransitionParticipants(true));
	Shooter->SuitTransitionPartnerController = OtherController;
	TestFalse(TEXT("Different controller ownership invalidates participants"),
		Shooter->ValidateSuitTransitionParticipants(false));
	Shooter->SuitTransitionPartnerController = PartnerController;
	TestTrue(TEXT("Restored controller ownership validates participants"),
		Shooter->ValidateSuitTransitionParticipants(false));
	TestFalse(TEXT("Duplicate interaction rejects"), Suit->Interact(Shooter));
	TestTrue(TEXT("Both participants blocked"), Shooter->IsSuitTransitionBlocked() && Partner->IsSuitTransitionBlocked());
	TestFalse(TEXT("Shooter cannot interact"), Shooter->CanInteract());
	TestFalse(TEXT("Partner cannot accept input"), Partner->CanAcceptInput());
	TestFalse(TEXT("Equip requests are blocked"), Shooter->CanStartAction(EShooterActionLock::Equip));
	TestFalse(TEXT("Reload requests are blocked"), Shooter->CanReloadInCurrentState());
	TestFalse(TEXT("Suit abilities are blocked"), Shooter->IsSuitUsable());
	Shooter->ReleaseSuitTransitionBlock(FGuid::NewGuid());
	TestTrue(TEXT("Foreign handle cannot unlock"), Shooter->IsSuitTransitionBlocked());
	Shooter->AcknowledgeSuitTransition(OtherController, Id, ESuitTransitionPhase::FadingOut);
	Shooter->AcknowledgeSuitTransition(ShooterController, FGuid::NewGuid(), ESuitTransitionPhase::FadingOut);
	Shooter->AcknowledgeSuitTransition(ShooterController, Id, ESuitTransitionPhase::Applying);
	TestFalse(TEXT("Invalid ready responses ignored"), Shooter->bSuitTransitionShooterReady);
	OtherController->ServerNotifySuitTransitionPhaseFinished_Implementation(Shooter, Id, ESuitTransitionPhase::FadingOut);
	ShooterController->NotifySuitFadeOutFinished(FGuid::NewGuid());
	ShooterController->NotifySuitPresentationReady(Id);
	ShooterController->NotifySuitFadeInFinished(Id);
	TestFalse(TEXT("Controller transport rejects foreign sender, old ID and wrong local phase"), Shooter->bSuitTransitionShooterReady);
	ShooterController->SetRole(ROLE_SimulatedProxy);
	ShooterController->ServerNotifySuitTransitionPhaseFinished_Implementation(Shooter, Id, ESuitTransitionPhase::FadingOut);
	TestFalse(TEXT("Non-authority completion cannot change server readiness"), Shooter->bSuitTransitionShooterReady);
	ShooterController->SetRole(ROLE_Authority);
	ShooterController->NotifySuitFadeOutFinished(Id);
	ShooterController->NotifySuitFadeOutFinished(Id);
	ShooterController->ClientSetSuitTransitionPhase_Implementation(Shooter, Id, ESuitTransitionPhase::FadingOut, Timing, FVector::ZeroVector);
	TestTrue(TEXT("Duplicate phase request neither restarts fade nor resets its sent response"),
		ShooterController->FadeOutRequests == 1 && ShooterController->bLocalSuitTransitionReadySent);
	TestFalse(TEXT("Duplicate Shooter ready is not Partner ready"), Shooter->bSuitTransitionPartnerReady);
	PartnerController->NotifySuitFadeOutFinished(Id);
	TestFalse(TEXT("Readiness cannot bypass minimum server duration"), ShooterPS->GetAcquiredSuit());
	TestTrue(TEXT("Still fading out"), Shooter->GetSuitTransitionPhase() == ESuitTransitionPhase::FadingOut);
	Shooter->BeginActionLock(EShooterActionLock::Equip);
	ShooterController->bNotifyDuringCleanup = true;
	Shooter->CancelSuitTransition();
	ShooterController->bNotifyDuringCleanup = false;
	TestTrue(TEXT("Cancel invalidates both local IDs before cleanup callbacks"),
		!ShooterController->LocalSuitTransitionId.IsValid() && !PartnerController->LocalSuitTransitionId.IsValid());
	TestTrue(TEXT("Cancel cleans up only the participating controllers"),
		ShooterController->CleanupRequests == 1 && PartnerController->CleanupRequests == 1 && OtherController->CleanupRequests == 0);
	TestTrue(TEXT("Cleanup preserves a separately assigned action lock"), Shooter->GetActionLock() == EShooterActionLock::Equip);
	Shooter->EndActionLock(EShooterActionLock::Equip);
	TestFalse(TEXT("Cancel releases both blocks"), Shooter->IsSuitTransitionBlocked() || Partner->IsSuitTransitionBlocked());
	TestTrue(TEXT("Cancel preserves stored weapons"), StoredRifle->IsHidden() && StoredPartnerWeapon->IsHidden());
	TestFalse(TEXT("Cancel does not acquire"), ShooterPS->GetAcquiredSuit());
	TestTrue(TEXT("Cancel releases reservation"), Suit->CanReserveFor(Shooter));

	const int32 PartnerFadeOutRequestsBeforeCancel = PartnerController->FadeOutRequests;
	ShooterController->bCancelDuringFadeOut = true;
	TestTrue(TEXT("Immediate local cancellation starts from a valid reservation"), Suit->Interact(Shooter));
	ShooterController->bCancelDuringFadeOut = false;
	TestTrue(TEXT("A reentrant local cancellation cannot send a stale phase to the other controller"),
		!Shooter->GetSuitTransitionId().IsValid()
		&& PartnerController->FadeOutRequests == PartnerFadeOutRequestsBeforeCancel
		&& !ShooterController->LocalSuitTransitionId.IsValid() && !PartnerController->LocalSuitTransitionId.IsValid());
	TestTrue(TEXT("Immediate local cancellation preserves acquisition and retry policy"),
		!ShooterPS->GetAcquiredSuit() && Suit->CanReserveFor(Shooter));

	TestTrue(TEXT("Unconnected transition can start"), Suit->Interact(Shooter));
	const FGuid UnconnectedId = Shooter->GetSuitTransitionId();
	ShooterController->NotifySuitFadeOutFinished(Id);
	ShooterController->ClientSetSuitTransitionPhase_Implementation(Shooter, Id, ESuitTransitionPhase::Idle, Timing, FVector::ZeroVector);
	TestTrue(TEXT("Old callback and old cleanup cannot affect a new transition"),
		ShooterController->LocalSuitTransitionId == UnconnectedId && !Shooter->bSuitTransitionShooterReady);
	// 대괄호가 포함된 로그 접두사는 정규식이 아닌 일반 문자열로 비교한다.
	AddExpectedErrorPlain(TEXT("[SuitTransition] Timeout"), EAutomationExpectedErrorFlags::Contains, 2);
	const uint64 FrameCounterBeforeAdvance = GFrameCounter;
	TestWorld.AdvanceTime(0.6f);
	TestTrue(TEXT("Test clock restores the engine frame counter"), GFrameCounter == FrameCounterBeforeAdvance);
	TestTrue(TEXT("Unconnected timeout returns Idle"), Shooter->GetSuitTransitionPhase() == ESuitTransitionPhase::Idle);
	TestFalse(TEXT("Timeout grants nothing"), ShooterPS->GetAcquiredSuit());
	TestNull(TEXT("Timeout does not equip Rifle"), Shooter->GetCurrentWeapon());
	TestTrue(TEXT("Timeout makes reservation retryable"), Suit->CanReserveFor(Shooter));
	TestTrue(TEXT("Unconnected timeout cleans up both local transitions"),
		!ShooterController->LocalSuitTransitionId.IsValid() && !PartnerController->LocalSuitTransitionId.IsValid()
		&& ShooterController->LastCleanupId == UnconnectedId && PartnerController->LastCleanupId == UnconnectedId);

	TestTrue(TEXT("Pair departure starts from reserved state"), Suit->Interact(Shooter));
	PartnerPS->SetPairId(1);
	TestFalse(TEXT("Pair departure cancels immediately"), Shooter->GetSuitTransitionId().IsValid());
	PartnerPS->SetPairId(0);
	TestTrue(TEXT("Controller departure starts from reserved state"), Suit->Interact(Shooter));
	PartnerController->UnPossess();
	TestFalse(TEXT("Controller departure cancels immediately"), Shooter->GetSuitTransitionId().IsValid());
	TestFalse(TEXT("Pawn departure clears the local transition"), PartnerController->LocalSuitTransitionId.IsValid());
	PartnerController->Possess(Partner);
	Partner->SetPlayerState(PartnerPS);

	TestTrue(TEXT("Reboot case reserves"), Suit->Interact(Shooter));
	UAbilitySystemComponent* PartnerASC = Partner->GetAbilitySystemComponent();
	PartnerASC->AddLooseGameplayTag(OutlierGameplayTags::State::Rebooting());
	TestFalse(TEXT("Reboot cancels transition"), Shooter->GetSuitTransitionId().IsValid());
	TestFalse(TEXT("Transition cleanup does not release Reboot"), Partner->CanAcceptInput());
	PartnerASC->RemoveLooseGameplayTag(OutlierGameplayTags::State::Rebooting());

	// 이후 구간은 시간 경계 대신 commit/취소를 검사하므로 다음 예약부터 최소 대기를 없앤다.
	Timing.FadeOutDuration = 0.0f;
	TestTrue(TEXT("Configuration change case reserves"), Suit->Interact(Shooter));
	Id = Shooter->GetSuitTransitionId();
	Shooter->SuitPresentation.ThirdPersonAnimClass = nullptr;
	Shooter->AcknowledgeSuitTransition(ShooterController, Id, ESuitTransitionPhase::FadingOut);
	Shooter->AcknowledgeSuitTransition(PartnerController, Id, ESuitTransitionPhase::FadingOut);
	TestWorld.CompleteQueries();
	TestFalse(TEXT("Changed configuration cancels before grants"), Shooter->GetSuitTransitionId().IsValid());
	TestFalse(TEXT("Changed configuration does not acquire"), ShooterPS->GetAcquiredSuit());
	TestNull(TEXT("Changed configuration does not equip"), Shooter->GetCurrentWeapon());
	Shooter->SuitPresentation = Configuration;
	TestTrue(TEXT("Rejected commit releases reservation"), Suit->CanReserveFor(Shooter));

	ASuitInteractionTestActor* RemovedSuit = World->SpawnActorDeferred<ASuitInteractionTestActor>(
		ASuitInteractionTestActor::StaticClass(), FTransform::Identity, nullptr, nullptr,
		ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!TestNotNull(TEXT("Removable Interaction spawns"), RemovedSuit)) { return false; }
	RemovedSuit->Configure(NewObject<UStaticMesh>(GetTransientPackage()), Configuration.FirstPersonMesh, Configuration.ThirdPersonMesh);
	RemovedSuit->FinishSpawning(FTransform::Identity);
	if (!RemovedSuit->HasActorBegunPlay()) { RemovedSuit->DispatchBeginPlay(); }
	TestTrue(TEXT("Interaction EndPlay case reserves"), RemovedSuit->Interact(Shooter));
	RemovedSuit->Destroy();
	TestFalse(TEXT("Pre-commit Interaction EndPlay cancels"), Shooter->GetSuitTransitionId().IsValid());
	TestFalse(TEXT("Pre-commit EndPlay releases both blocks"), Shooter->IsSuitTransitionBlocked() || Partner->IsSuitTransitionBlocked());
	TestFalse(TEXT("Pre-commit EndPlay grants nothing"), ShooterPS->GetAcquiredSuit());

	// 암전 전에는 위치를 바꾸지 않는다. 암전 후 목적지가 막히면 지급/소비 없이 예약을 해제한다.
	const FVector PartnerBeforeBlockedMove = Partner->GetActorLocation();
	AActor* Obstacle = World->SpawnActor<AActor>();
	UBoxComponent* BlockingBox = NewObject<UBoxComponent>(Obstacle);
	Obstacle->SetRootComponent(BlockingBox);
	BlockingBox->SetBoxExtent(FVector(1000.0f));
	BlockingBox->SetCollisionProfileName(TEXT("BlockAll"));
	BlockingBox->RegisterComponent();
	Obstacle->SetActorLocation(Shooter->GetActorLocation() + FVector(0.0f, 200.0f, 0.0f));
	TestTrue(TEXT("Blocked destination can reserve before blackout"), Suit->Interact(Shooter));
	Id = Shooter->GetSuitTransitionId();
	TestEqual(TEXT("Reservation does not move Partner"), Partner->GetActorLocation(), PartnerBeforeBlockedMove);
	ShooterController->NotifySuitFadeOutFinished(Id);
	PartnerController->NotifySuitFadeOutFinished(Id);
	TestFalse(TEXT("Pending blocked placement has not granted a suit"), ShooterPS->GetAcquiredSuit());
	TestWorld.CompleteQueries();
	TestFalse(TEXT("Blocked destination cancels the transition"), Shooter->GetSuitTransitionId().IsValid());
	TestFalse(TEXT("Blocked destination grants neither player a suit"), ShooterPS->GetAcquiredSuit() || PartnerPS->GetAcquiredSuit());
	TestEqual(TEXT("Blocked destination preserves Partner position"), Partner->GetActorLocation(), PartnerBeforeBlockedMove);
	TestTrue(TEXT("Blocked destination releases reservation for retry"), Suit->CanReserveFor(Shooter));
	TestFalse(TEXT("Blocked destination releases both movement blocks"), Shooter->IsSuitTransitionBlocked() || Partner->IsSuitTransitionBlocked());
	Obstacle->Destroy();

	// 선호 위치가 겹쳐도 주변 후보를 탐색한다. 응답을 기다리는 동안 지급/소비는 일어나지 않는다.
	Suit->SetPartnerTeleportOffset(FVector::ZeroVector);
	TestTrue(TEXT("Zero offset pending cancellation case reserves"), Suit->Interact(Shooter));
	Id = Shooter->GetSuitTransitionId();
	ShooterController->NotifySuitFadeOutFinished(Id);
	PartnerController->NotifySuitFadeOutFinished(Id);
	TestNotNull(TEXT("Both fade responses start a pending relocation query"), Shooter->SuitTransitionPartnerQuery.Get());
	TestFalse(TEXT("Pending relocation does not acquire"), ShooterPS->GetAcquiredSuit() || PartnerPS->GetAcquiredSuit());
	TestTrue(TEXT("Pending relocation keeps stored weapons hidden"), StoredRifle->IsHidden() && StoredPartnerWeapon->IsHidden());
	const auto* PendingQuery = Shooter->SuitTransitionPartnerQuery.Get();
	ShooterController->NotifySuitFadeOutFinished(Id);
	PartnerController->NotifySuitFadeOutFinished(Id);
	TestTrue(TEXT("Duplicate ACK does not restart the pending query"), Shooter->SuitTransitionPartnerQuery.Get() == PendingQuery);
	Shooter->CancelSuitTransition();
	TestWorld.CompleteQueries();
	TestFalse(TEXT("Cancelled pending result grants nothing"), ShooterPS->GetAcquiredSuit());
	TestTrue(TEXT("Cancelled pending query preserves reservation retry"), Suit->CanReserveFor(Shooter));
	Suit->SetPartnerTeleportOffset(FVector(0.0f, 200.0f, 0.0f));

	// 모든 무효화는 EQS 응답 전 경계에서 발생시킨다. 이전 결과가 새 예약을 끝내거나 지급하지 않아야 한다.
	for (int32 PendingCase = 0; PendingCase < 6; ++PendingCase)
	{
		const TCHAR* Label = PendingCase == 0 ? TEXT("Pair") : PendingCase == 1 ? TEXT("Pawn")
			: PendingCase == 2 ? TEXT("Reboot") : PendingCase == 3 ? TEXT("Generation")
			: PendingCase == 4 ? TEXT("Timeout") : TEXT("PresentationChanged");
		if (!TestTrue(FString(Label) + TEXT(" pending transition reserves"), Suit->Interact(Shooter))) return false;
		const FGuid PendingId = Shooter->GetSuitTransitionId();
		ShooterController->NotifySuitFadeOutFinished(PendingId);
		PartnerController->NotifySuitFadeOutFinished(PendingId);
		if (!TestNotNull(FString(Label) + TEXT(" has a pending EQS request"), Shooter->SuitTransitionPartnerQuery.Get())) return false;
		const FVector BeforeInvalidation = Partner->GetActorLocation();
		switch (PendingCase)
		{
		case 0: PartnerPS->SetPairId(1); break;
		case 1: PartnerController->UnPossess(); break;
		case 2: PartnerASC->AddLooseGameplayTag(OutlierGameplayTags::State::Rebooting()); break;
		case 3:
			// 저장된 세대가 현재 Arena와 달라지는 문맥을 재현한다. 실제 레벨 unload는 별도 통합 검증 대상이다.
			++Shooter->SuitTransitionGameplayGeneration;
			break;
		case 4:
		{
			// EQS를 먼저 완료하는 World Tick 대신 응답 제한 타이머만 만료시킨다.
			TGuardValue<uint64> RestoreFrame(GFrameCounter, GFrameCounter);
			GFrameCounter = FMath::Max(GFrameCounter, TestWorld.LastSimulatedFrame);
			for (int32 Index = 0; Index < 40; ++Index)
			{
				++GFrameCounter;
				World->GetTimerManager().Tick(1.0f / 60.0f);
			}
			TestWorld.LastSimulatedFrame = GFrameCounter;
			break;
		}
		case 5: Shooter->SuitPresentation.ThirdPersonAnimClass = nullptr; break;
		}
		TestWorld.CompleteQueries();
		TestFalse(FString(Label) + TEXT(" stale result grants neither suit"), ShooterPS->GetAcquiredSuit() || PartnerPS->GetAcquiredSuit());
		TestTrue(FString(Label) + TEXT(" stale result preserves Partner position"), Partner->GetActorLocation().Equals(BeforeInvalidation));
		TestFalse(FString(Label) + TEXT(" invalidation releases both blocks"), Shooter->IsSuitTransitionBlocked() || Partner->IsSuitTransitionBlocked());
		if (PendingCase == 0) PartnerPS->SetPairId(0);
		if (PendingCase == 1)
		{
			PartnerController->Possess(Partner);
			Partner->SetPlayerState(PartnerPS);
		}
		if (PendingCase == 2) PartnerASC->RemoveLooseGameplayTag(OutlierGameplayTags::State::Rebooting());
		if (PendingCase == 5) Shooter->SuitPresentation = Configuration;
		if (!TestTrue(FString(Label) + TEXT(" permits a fresh reservation"), Suit->Interact(Shooter))) return false;
		const FGuid FreshId = Shooter->GetSuitTransitionId();
		FPlayerRelocationResult LateSuccess;
		LateSuccess.Status = EPlayerRelocationStatus::Success;
		LateSuccess.Location = BeforeInvalidation + FVector(200, 0, 0);
		Shooter->CompleteSuitTransitionPartnerQuery(PendingId, LateSuccess);
		TestTrue(FString(Label) + TEXT(" late callback cannot cancel the fresh transition"), Shooter->GetSuitTransitionId() == FreshId);
		TestTrue(FString(Label) + TEXT(" late callback cannot move Partner"), Partner->GetActorLocation().Equals(BeforeInvalidation));
		TestNull(FString(Label) + TEXT(" late callback cannot equip Rifle"), Shooter->GetCurrentWeapon());
		Shooter->CancelSuitTransition();
	}

	// 실제 위치 갱신 콜백에서 취소를 재진입시킨다. 이동 성공 뒤라도 지급 전이면 원래 위치로 복구해야 한다.
	bool bCanceledDuringTeleport = false;
	const FDelegateHandle CancelOnMove = Partner->GetRootComponent()->TransformUpdated.AddLambda(
		[Shooter, Partner, PartnerBeforeBlockedMove, &bCanceledDuringTeleport](USceneComponent*, EUpdateTransformFlags, ETeleportType)
		{
			if (!bCanceledDuringTeleport && Shooter->GetSuitTransitionPhase() == ESuitTransitionPhase::FadingOut
				&& !Partner->GetActorLocation().Equals(PartnerBeforeBlockedMove))
			{
				bCanceledDuringTeleport = true;
				Shooter->CancelSuitTransition();
			}
		});
	TestTrue(TEXT("Reentrant teleport cancellation case reserves"), Suit->Interact(Shooter));
	Id = Shooter->GetSuitTransitionId();
	ShooterController->NotifySuitFadeOutFinished(Id);
	PartnerController->NotifySuitFadeOutFinished(Id);
	TestWorld.CompleteQueries();
	Partner->GetRootComponent()->TransformUpdated.Remove(CancelOnMove);
	TestTrue(TEXT("Actual teleport invokes the cancellation callback"), bCanceledDuringTeleport);
	TestFalse(TEXT("Reentrant cancellation cannot grant a suit"), ShooterPS->GetAcquiredSuit() || PartnerPS->GetAcquiredSuit());
	TestTrue(TEXT("Pre-commit cancellation restores the original position"), Partner->GetActorLocation().Equals(PartnerBeforeBlockedMove));
	TestTrue(TEXT("Pre-commit cancellation leaves the suit available"), Suit->CanReserveFor(Shooter));
	TestFalse(TEXT("Reentrant cancellation releases both blocks"), Shooter->IsSuitTransitionBlocked() || Partner->IsSuitTransitionBlocked());

	UShooterInventoryComponent* Inventory = Shooter->GetInventoryComponent();
	ASuitInteractionTestRifle* OldRifle = World->SpawnActor<ASuitInteractionTestRifle>();
	ASuitInteractionTestRifle* Pistol = World->SpawnActor<ASuitInteractionTestRifle>();
	ASuitInteractionTestRifle* Melee = World->SpawnActor<ASuitInteractionTestRifle>();
	if (!OldRifle || !Pistol || !Melee) { AddError(TEXT("Existing loadout did not spawn")); return false; }
	Pistol->SetTestWeaponType(EWeaponType::Pistol);
	Melee->SetTestWeaponType(EWeaponType::Melee);
	// 앞선 취소 사례가 남긴 로컬 장착 연출과 완료 대기를 정리한 뒤 기존 로드아웃을 준비한다.
	Shooter->CancelLocalProceduralWeaponSwitch();
	// Cancel은 Raising으로 복귀하므로 시각적 Raise 완료까지 진행해 입력 차단을 해제한다.
	Shooter->UpdateLocalProceduralWeaponSwitch(FMath::Max(Shooter->FirstPersonSwitchRaiseDuration, 0.05f) + 0.01f);
	Shooter->FinishEquipAction(Shooter->GetEquipActionGeneration());
	for (AWeaponBase* Weapon : { OldRifle, Pistol, Melee })
	{
		Inventory->HandleEquipWeapon(Weapon);
		Shooter->CancelLocalProceduralWeaponSwitch();
		// Cancel은 Raising으로 복귀하므로 시각적 Raise 완료까지 진행해 입력 차단을 해제한다.
		Shooter->UpdateLocalProceduralWeaponSwitch(FMath::Max(Shooter->FirstPersonSwitchRaiseDuration, 0.05f) + 0.01f);
		// Equip 완료는 action lock뿐 아니라 소유자의 서버 완료 대기도 함께 해제한다.
		Shooter->FinishEquipAction(Shooter->GetEquipActionGeneration());
	}
	TestTrue(TEXT("Existing loadout occupies all slots"),
		Inventory->GetWeaponInSlot(EWeaponSlot::Primary) == OldRifle
		&& Inventory->GetWeaponInSlot(EWeaponSlot::Secondary) == Pistol
		&& Inventory->GetWeaponInSlot(EWeaponSlot::Melee) == Melee);

	// 최소 시간 경계는 위에서 검사했다. 이 구간은 명시적 완료 응답으로 commit 이후 수명을 검사한다.
	Shooter->SetActorRotation(FRotator(0.0f, 90.0f, 0.0f));
	const FVector ExpectedPartnerDestination = Shooter->GetActorLocation() + FVector(-200.0f, 0.0f, 0.0f);
	Partner->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	TestTrue(TEXT("Commit case reserves"), Suit->Interact(Shooter));
	Id = Shooter->GetSuitTransitionId();
	ShooterController->NotifySuitFadeOutFinished(Id);
	TestEqual(TEXT("One covered screen cannot move Partner"), Partner->GetActorLocation(), PartnerBeforeBlockedMove);
	PartnerController->NotifySuitFadeOutFinished(Id);
	TestFalse(TEXT("Both covered screens still wait for EQS before commit"), ShooterPS->GetAcquiredSuit());
	TestWorld.CompleteQueries();
	TestTrue(TEXT("Partner arrives to the right in Shooter yaw space"), Partner->GetActorLocation().Equals(ExpectedPartnerDestination, 1.0f));
	TestEqual(TEXT("Teleport retains the movement stop until reveal"), EMovementMode(Partner->GetCharacterMovement()->MovementMode), MOVE_None);
	TestTrue(TEXT("Both screens receive the committed destination"),
		ShooterController->LocalSuitPartnerDestination.Equals(Partner->GetActorLocation())
		&& PartnerController->LocalSuitPartnerDestination.Equals(Partner->GetActorLocation()));
	TestTrue(TEXT("Owning Partner screen observes arrival"), PartnerController->IsSuitPartnerArrivalReady());
	const FVector CommittedPartnerLocation = Partner->GetActorLocation();
	Partner->SetActorLocation(CommittedPartnerLocation + FVector(100.0f, 0.0f, 0.0f));
	TestFalse(TEXT("Shooter screen waits for Partner movement replication"), ShooterController->IsSuitPartnerArrivalReady());
	TestFalse(TEXT("Partner screen waits for its own movement correction"), PartnerController->IsSuitPartnerArrivalReady());
	ShooterController->NotifySuitFadeOutFinished(FGuid::NewGuid());
	TestTrue(TEXT("Old completion cannot replace the destination"), ShooterController->LocalSuitPartnerDestination.Equals(CommittedPartnerLocation));
	Partner->SetActorLocation(CommittedPartnerLocation);
	ShooterController->ClientSetSuitTransitionPhase_Implementation(
		Shooter, FGuid::NewGuid(), ESuitTransitionPhase::Applying, Timing, FVector(9000.0f));
	TestTrue(TEXT("Foreign phase request cannot replace the arrival target"),
		ShooterController->LocalSuitPartnerDestination.Equals(CommittedPartnerLocation));
	// 원격 관찰자는 위치가 도착했어도 시각 보간이 끝나기 전에는 화면을 복구하지 않는다.
	PartnerController->bTestLocalController = false;
	Partner->GetCharacterMovement()->bNetworkSmoothingComplete = false;
	TestFalse(TEXT("Observer waits for visual smoothing"), ShooterController->IsSuitPartnerArrivalReady());
	Partner->GetCharacterMovement()->bNetworkSmoothingComplete = true;
	TestTrue(TEXT("Observer accepts the completed arrival"), ShooterController->IsSuitPartnerArrivalReady());
	PartnerController->bTestLocalController = true;
	TestTrue(TEXT("Commit acquires both PlayerStates"), ShooterPS->GetAcquiredSuit() && PartnerPS->GetAcquiredSuit());
	TestTrue(TEXT("Commit grants exact stored Rifle"), Shooter->GetCurrentWeapon() == StoredRifle);
	TestTrue(TEXT("Commit grants exact stored Partner weapon"), Partner->GetCurrentWeapon() == StoredPartnerWeapon);
	TestTrue(TEXT("Commit removes old Rifle instead of dropping it"), OldRifle->IsActorBeingDestroyed());
	TestTrue(TEXT("Commit preserves Pistol and Melee slots"),
		Inventory->GetWeaponInSlot(EWeaponSlot::Secondary) == Pistol
		&& Inventory->GetWeaponInSlot(EWeaponSlot::Melee) == Melee
		&& !Pistol->IsActorBeingDestroyed() && !Melee->IsActorBeingDestroyed());
	TestTrue(TEXT("Commit retains transition block while applying"), Shooter->IsSuitTransitionBlocked());
	Shooter->AcknowledgeSuitTransition(PartnerController, Id, ESuitTransitionPhase::FadingOut);
	TestTrue(TEXT("Old phase cannot regrant"), Shooter->GetCurrentWeapon() == StoredRifle);
	Suit->Destroy();
	TestTrue(TEXT("Consumed Interaction teardown does not own transition lifetime"), Shooter->GetSuitTransitionId() == Id);
	TestWorld.AdvanceTime(0.6f);
	TestFalse(TEXT("Post-commit timeout releases both blocks"), Shooter->IsSuitTransitionBlocked() || Partner->IsSuitTransitionBlocked());
	TestEqual(TEXT("Post-commit timeout restores Partner flight"), EMovementMode(Partner->GetCharacterMovement()->MovementMode), MOVE_Flying);
	TestTrue(TEXT("Post-commit timeout keeps acquired state"), ShooterPS->GetAcquiredSuit() && PartnerPS->GetAcquiredSuit());
	TestTrue(TEXT("Post-commit timeout preserves grants"), Shooter->GetCurrentWeapon() == StoredRifle && Partner->GetCurrentWeapon() == StoredPartnerWeapon);
	TestTrue(TEXT("Post-commit timeout keeps Suit presentation"), Shooter->GetAppliedPresentation() == EShooterPresentation::Suit);
	TestTrue(TEXT("Post-commit timeout releases both local transitions without undoing presentation"),
		!ShooterController->LocalSuitTransitionId.IsValid() && !PartnerController->LocalSuitTransitionId.IsValid()
		&& ShooterController->LastCleanupId == Id && PartnerController->LastCleanupId == Id);
	ShooterController->NotifySuitPresentationReady(Id);
	Shooter->AcknowledgeSuitTransition(ShooterController, Id, ESuitTransitionPhase::Applying);
	TestFalse(TEXT("Late response cannot restart"), Shooter->GetSuitTransitionId().IsValid());

	// 종료된 서버 전환과 분리해 로컬 수명주기 경계만 검사한다. 이 요청은 완료 응답을 만들지 않는다.
	const FGuid LocalCleanupId = FGuid::NewGuid();
	FOutlierScreenTransitionTiming LocalTiming = Timing;
	LocalTiming.FadeOutDuration = 0.2f;
	ShooterController->ClientSetSuitTransitionPhase_Implementation(Shooter, LocalCleanupId, ESuitTransitionPhase::FadingOut, LocalTiming, FVector::ZeroVector);
	ShooterController->SetPawn(Shooter);
	TestTrue(TEXT("Setting the same Pawn preserves the active local transition"), ShooterController->LocalSuitTransitionId == LocalCleanupId);
	ShooterController->SetPawn(nullptr);
	TestTrue(TEXT("Pawn replacement clears the cached transition even without a server phase notification"),
		!ShooterController->LocalSuitTransitionId.IsValid() && ShooterController->LastCleanupId == LocalCleanupId);
	ShooterController->SetPawn(Shooter);
	ShooterController->ClientSetSuitTransitionPhase_Implementation(Shooter, LocalCleanupId, ESuitTransitionPhase::FadingOut, LocalTiming, FVector::ZeroVector);
	ShooterController->ClientPrepareForArenaExit_Implementation();
	TestTrue(TEXT("Arena exit clears the local transition before leaving play"),
		!ShooterController->LocalSuitTransitionId.IsValid() && ShooterController->LastCleanupId == LocalCleanupId);
	ShooterController->ClientSetSuitTransitionPhase_Implementation(Shooter, LocalCleanupId, ESuitTransitionPhase::FadingOut, LocalTiming, FVector::ZeroVector);
	const int32 CleanupRequestsBeforeEndPlay = ShooterController->CleanupRequests;
	ShooterController->EndPlay(EEndPlayReason::LevelTransition);
	ShooterController->NotifySuitFadeOutFinished(LocalCleanupId);
	TestTrue(TEXT("Controller EndPlay clears local callbacks exactly once"),
		!ShooterController->LocalSuitTransitionId.IsValid()
		&& ShooterController->CleanupRequests == CleanupRequestsBeforeEndPlay + 1);
	TestFalse(TEXT("EndPlay callback cannot restart the completed server transition"), Shooter->GetSuitTransitionId().IsValid());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierSlideSuitRecoveryTest,
	"Outlier.Interaction.Suit.SlideRecovery", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierSlideSuitRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	FShooterPresentationConfiguration Configuration;
	if (!TestNotNull(TEXT("Slide recovery Shooter class"), ShooterClass)
		|| !TestNotNull(TEXT("Slide recovery Partner class"), PartnerClass)
		|| !LoadSuitPresentationConfiguration(*this, Configuration)) return false;

	enum class EOutcome { Complete, CancelBeforeCommit, TimeoutAfterCommit, PreservePartnerStop };
	for (const float SlideAge : {0.0f, 0.45f, 0.9f})
	for (const EOutcome Outcome : {EOutcome::Complete, EOutcome::CancelBeforeCommit,
		EOutcome::TimeoutAfterCommit, EOutcome::PreservePartnerStop})
	{
		AddInfo(FString::Printf(TEXT("[SlideSuitRecovery] Begin SlideAge=%.2f Outcome=%d"), SlideAge, int32(Outcome)));
		FScopedSuitInteractionTestWorld TestWorld;
		if (!TestWorld.Initialize(*this)) return false;
		UWorld* World = TestWorld.World;
		AActor* Floor = World->SpawnActor<AActor>();
		if (!TestNotNull(TEXT("Slide recovery floor"), Floor)) return false;
		UBoxComponent* Box = NewObject<UBoxComponent>(Floor);
		Floor->SetRootComponent(Box);
		Box->SetBoxExtent(FVector(10000.0, 10000.0, 50.0));
		Box->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Box->SetCollisionResponseToAllChannels(ECR_Block);
		Box->SetCollisionObjectType(ECC_WorldStatic);
		Box->SetMobility(EComponentMobility::Static);
		Box->SetWorldLocation(FVector(0.0, 0.0, -50.0));
		Box->RegisterComponent();

		AShooterCharacter* Shooter = World->SpawnActorDeferred<AShooterCharacter>(ShooterClass,
			FTransform(FVector(0.0, 0.0, 200.0)), nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!TestNotNull(TEXT("Slide recovery Shooter"), Shooter)) return false;
		// PreSuit는 BP의 실제 설정을 보존한다. 동일 Mesh/ABP를 양쪽에 넣어 Skeleton 전환을 생략하지 않는다.
		Shooter->SuitPresentation = Configuration;
		FString ConfigurationError;
		if (!TestTrue(TEXT("Actual PreSuit configuration is valid"), Shooter->PreSuitPresentation.Validate(ConfigurationError)))
		{
			AddError(ConfigurationError);
			return false;
		}
		Shooter->FinishSpawning(FTransform(FVector(0.0, 0.0, 200.0)));
		FActorSpawnParameters Spawn;
		Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(PartnerClass,
			FVector(0.0, 500.0, 200.0), FRotator::ZeroRotator, Spawn);
		auto* ShooterController = World->SpawnActor<ASuitTransitionTestPlayerController>();
		auto* PartnerController = World->SpawnActor<ASuitTransitionTestPlayerController>();
		auto* ShooterPS = World->SpawnActor<AOutlierPlayerState>();
		auto* PartnerPS = World->SpawnActor<AOutlierPlayerState>();
		if (!Partner || !ShooterController || !PartnerController || !ShooterPS || !PartnerPS)
		{
			AddError(TEXT("Slide recovery participants did not spawn"));
			return false;
		}
		if (!Shooter->HasActorBegunPlay()) Shooter->DispatchBeginPlay();
		if (!Partner->HasActorBegunPlay()) Partner->DispatchBeginPlay();
		ShooterController->Possess(Shooter);
		PartnerController->Possess(Partner);
		Shooter->SetPlayerState(ShooterPS);
		Partner->SetPlayerState(PartnerPS);
		ShooterPS->SetPlayerRole(EOutlierPlayerRole::Shooter);
		PartnerPS->SetPlayerRole(EOutlierPlayerRole::Partner);
		ShooterPS->SetPairId(0);
		PartnerPS->SetPairId(0);
		for (AOutlierPlayerState* PS : {ShooterPS, PartnerPS})
		{
			PS->SetShooterCharacter(Shooter);
			PS->SetPartnerCharacter(Partner);
		}
		auto* Suit = World->SpawnActorDeferred<ASuitInteractionTestActor>(ASuitInteractionTestActor::StaticClass(),
			FTransform::Identity, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!TestNotNull(TEXT("Slide recovery Suit"), Suit)) return false;
		Suit->Configure(NewObject<UStaticMesh>(GetTransientPackage()), Configuration.FirstPersonMesh, Configuration.ThirdPersonMesh);
		Suit->FinishSpawning(FTransform::Identity);
		if (!Suit->HasActorBegunPlay()) Suit->DispatchBeginPlay();
		auto* TimingVolume = World->SpawnActor<AOutlierPostProcessVolume>();
		if (!TestNotNull(TEXT("Slide recovery timing"), TimingVolume)) return false;
		TimingVolume->bUnbound = true;
		TimingVolume->ScreenTransitionTiming.FadeOutDuration = 0.0f;
		TimingVolume->ScreenTransitionTiming.BlackHoldDuration = 0.0f;
		TimingVolume->ScreenTransitionTiming.FadeInDuration = 0.0f;
		Shooter->SuitTransitionResponseTimeout = 0.5f;

		auto* Movement = Cast<UShooterCharacterMovementComponent>(Shooter->GetCharacterMovement());
		auto* Input = Shooter->FindComponentByClass<UShooterMovementComponent>();
		auto* PartnerMovement = Partner->GetCharacterMovement();
		if (!TestNotNull(TEXT("Slide recovery CMC"), Movement)
			|| !TestNotNull(TEXT("Slide recovery input"), Input)
			|| !TestNotNull(TEXT("Partner movement"), PartnerMovement)) return false;
		if (Outcome == EOutcome::PreservePartnerStop) PartnerMovement->DisableMovement();
		const EMovementMode PartnerMode = PartnerMovement->MovementMode;
		Movement->SetMovementMode(MOVE_Walking);
		Shooter->SetActorLocation(FVector(0.0, 0.0, Shooter->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2.15));
		Movement->bForceNextFloorCheck = true;
		Movement->PerformMovement(1.0f / 60.0f);
		if (!TestTrue(TEXT("Slide recovery begins on a real floor"), Movement->CurrentFloor.IsWalkableFloor())) return false;
		Shooter->SlideDuration = 1.0f;
		Shooter->MinSlideSpeed = 200.0f;
		UCurveFloat* Curve = NewObject<UCurveFloat>(Shooter);
		Curve->FloatCurve.AddKey(0.0f, 1.0f);
		Curve->FloatCurve.AddKey(1.0f, 0.6f);
		Shooter->SlideSpeedCurve = Curve;
		const float Friction = Movement->GroundFriction;
		const float Braking = Movement->BrakingDecelerationWalking;
		const float BrakingFactor = Movement->BrakingFrictionFactor;
		const float Acceleration = Movement->MaxAcceleration;
		const float CrouchSpeed = Movement->MaxWalkSpeedCrouched;
		Movement->Velocity = FVector(400.0, 0.0, 0.0);
		// BeginPlay의 기본 무기 장착을 완료해야 새 이동 입력이 장착 대기에서 차단되지 않는다.
		Shooter->CancelLocalProceduralWeaponSwitch();
		// Cancel은 Raising으로 복귀하므로 시각적 Raise 완료까지 진행해 입력 차단을 해제한다.
		Shooter->UpdateLocalProceduralWeaponSwitch(FMath::Max(Shooter->FirstPersonSwitchRaiseDuration, 0.05f) + 0.01f);
		Shooter->FinishEquipAction(Shooter->GetEquipActionGeneration());
		// Possess가 이전 입력을 폐기했으므로 실제 Controller의 새 Press 통지도 재현한다.
		Movement->NotifyFreshSprintPress();
		Input->HandleSprintPressed();
		Input->HandleCrouchPressed();
		Movement->ApplyMovementInput();
		for (float Remaining = SlideAge; Remaining > KINDA_SMALL_NUMBER; Remaining -= 1.0f / 60.0f)
		{
			Movement->PerformMovement(FMath::Min(Remaining, 1.0f / 60.0f));
		}
		if (!TestTrue(TEXT("Interaction begins during actual Slide simulation"), Movement->IsSlideSimulating() && Input->IsSliding())) return false;
		const FShooterSlideSnapshot OldSlide = Movement->CaptureSlideSnapshot();
		if (!TestTrue(TEXT("Slide interaction reserves the Suit"), Suit->Interact(Shooter))) return false;
		const FGuid Id = Shooter->GetSuitTransitionId();
		TestTrue(TEXT("Reservation blocks both participants"), Shooter->IsSuitTransitionBlocked() && Partner->IsSuitTransitionBlocked());
		TestEqual(TEXT("Reservation disables Shooter movement"), EMovementMode(Movement->MovementMode), MOVE_None);
		TestFalse(TEXT("Reservation ends Slide before storing the recovery mode"), Movement->IsSlideSimulating());
		Shooter->ReleaseSuitTransitionBlock(FGuid::NewGuid());
		TestTrue(TEXT("Foreign release cannot unlock this transition"), Shooter->IsSuitTransitionBlocked());

		const bool bCommit = Outcome == EOutcome::Complete || Outcome == EOutcome::TimeoutAfterCommit;
		if (!bCommit)
		{
			Shooter->CancelSuitTransition();
			TestTrue(TEXT("Pre-commit cancel makes the interaction retryable"), Suit->CanReserveFor(Shooter));
		}
		else
		{
			ShooterController->NotifySuitFadeOutFinished(Id);
			PartnerController->NotifySuitFadeOutFinished(Id);
			TestWorld.CompleteQueries();
			if (!TestEqual(TEXT("Committed Slide transition waits in Applying"), Shooter->GetSuitTransitionPhase(), ESuitTransitionPhase::Applying)) return false;
			if (Outcome == EOutcome::TimeoutAfterCommit)
			{
				AddExpectedErrorPlain(TEXT("[SuitTransition] Timeout"), EAutomationExpectedErrorFlags::Contains, 1);
				TestWorld.AdvanceTime(0.6f);
			}
			else
			{
				ShooterController->NotifySuitPresentationReady(Id);
				PartnerController->NotifySuitPresentationReady(Id);
				ShooterController->NotifySuitFadeInFinished(Id);
				PartnerController->NotifySuitFadeInFinished(Id);
			}
		}

		// 해제 bool만 보지 않는다. 전환 전체가 끝낸 물리/의도와 오래된 보정의 차단을 함께 검사한다.
		TestFalse(TEXT("Completed path releases both blocks"), Shooter->IsSuitTransitionBlocked() || Partner->IsSuitTransitionBlocked());
		TestEqual(TEXT("Transition returns Idle"), Shooter->GetSuitTransitionPhase(), ESuitTransitionPhase::Idle);
		TestEqual(TEXT("Shooter recovers Walking without a test-side mode reset"), EMovementMode(Movement->MovementMode), MOVE_Walking);
		TestEqual(TEXT("Partner preserves its original movement mode or independent stop"), EMovementMode(PartnerMovement->MovementMode), PartnerMode);
		TestEqual(TEXT("Acquisition follows commit policy"), ShooterPS->GetAcquiredSuit() && PartnerPS->GetAcquiredSuit(), bCommit);
		TestEqual(TEXT("Presentation follows commit policy"), Shooter->GetAppliedPresentation(), bCommit ? EShooterPresentation::Suit : EShooterPresentation::PreSuit);
		TestFalse(TEXT("Transition leaves no Slide simulation or display"), Movement->IsSlideSimulating() || Input->IsSliding());
		TestFalse(TEXT("Transition leaves no Sprint/crouch/Aim intent"), Input->WantsToSprint() || Input->WantsToCrouch() || Shooter->WantsToAim());
		TestEqual(TEXT("Transition restores friction"), Movement->GroundFriction, Friction);
		TestEqual(TEXT("Transition restores braking"), Movement->BrakingDecelerationWalking, Braking);
		TestEqual(TEXT("Transition restores braking factor"), Movement->BrakingFrictionFactor, BrakingFactor);
		TestEqual(TEXT("Transition restores acceleration"), Movement->MaxAcceleration, Acceleration);
		TestEqual(TEXT("Transition restores crouched speed"), Movement->MaxWalkSpeedCrouched, CrouchSpeed);
		TestTrue(TEXT("Transition advances the movement lifecycle"), Movement->GetMovementInputEpoch() > OldSlide.AppliedInput.Epoch);
		const FVector Position = Shooter->GetActorLocation();
		// 실제 응답 수신/위치 보정은 runtime 모듈의 Slide.Prediction이 검증한다.
		// 여기서는 전체 Suit 전환이 갱신한 epoch가 이전 Slide 상태 복원을 거절하는지 확인한다.
		Movement->RestoreSlideSnapshot(OldSlide);
		TestFalse(TEXT("Old Slide snapshot cannot revive simulation after recovery"), Movement->IsSlideSimulating());
		ShooterController->NotifySuitPresentationReady(Id);
		TestFalse(TEXT("Late transition completion cannot reacquire the block"), Shooter->IsSuitTransitionBlocked());

		// 실제 입력→기존 이동 Tick으로 검증한다. 강제 Velocity나 MOVE_Walking 설정으로 복구를 대신하지 않는다.
		const FVector PartnerPosition = Partner->GetActorLocation();
		TestWorld.AdvanceTime(0.25f, [Shooter, Partner]()
		{
			Shooter->DoMove(0.0f, 1.0f);
			Partner->DoMove(0.0f, 1.0f);
		});
		TestTrue(TEXT("New movement input produces actual displacement after recovery"), FVector::Dist2D(Position, Shooter->GetActorLocation()) > 1.0f);
		const float PartnerDistance = FVector::Dist2D(PartnerPosition, Partner->GetActorLocation());
		if (Outcome == EOutcome::PreservePartnerStop)
		{
			TestTrue(TEXT("Independent Partner stop still rejects physical movement"), PartnerDistance < 0.1f);
		}
		else
		{
			TestTrue(TEXT("Partner input also produces actual displacement after recovery"), PartnerDistance > 1.0f);
		}
		TestFalse(TEXT("New movement cannot revive the old Slide"), Movement->IsSlideSimulating() || Shooter->GetMovementState() == EMovementState::Slide);
		TestFalse(TEXT("Recovery clears the Slide action lock"), Shooter->GetActionLock() == EShooterActionLock::Slide);
		AddInfo(FString::Printf(TEXT("[SlideSuitRecovery] SlideAge=%.2f Outcome=%d DistanceCm=%.3f PartnerDistanceCm=%.3f ShooterMode=%d PartnerMode=%d"),
			SlideAge, int32(Outcome), FVector::Dist2D(Position, Shooter->GetActorLocation()), PartnerDistance,
			int32(Movement->MovementMode), int32(PartnerMovement->MovementMode)));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierTransitionRecoveryTest,
	"Outlier.Elevator.Transition.StateRecovery",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierTransitionRecoveryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FScopedSuitInteractionTestWorld TestWorld;
	if (!TestWorld.Initialize(*this)) return false;
	FShooterPresentationConfiguration Configuration;
	if (!LoadSuitPresentationConfiguration(*this, Configuration)) return false;
	UWorld* World = TestWorld.World;
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* ControllerClass = LoadClass<AShooterPlayerController>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterPlayerController.BP_ShooterPlayerController_C"));
	if (!TestNotNull(TEXT("Shooter BP exists"), ShooterClass)
		|| !TestNotNull(TEXT("Shooter Controller BP exists"), ControllerClass)) return false;
	AShooterCharacter* Shooter = World->SpawnActor<AShooterCharacter>(ShooterClass);
	AShooterPlayerController* Controller = World->SpawnActor<AShooterPlayerController>(ControllerClass);
	ASuitInteractionTestRifle* Rifle = World->SpawnActor<ASuitInteractionTestRifle>();
	AOutlierPlayerState* PlayerState = World->SpawnActor<AOutlierPlayerState>();
	if (!TestNotNull(TEXT("Shooter spawns"), Shooter) || !TestNotNull(TEXT("Controller spawns"), Controller)
		|| !TestNotNull(TEXT("Rifle spawns"), Rifle) || !TestNotNull(TEXT("PlayerState spawns"), PlayerState)) return false;
	Shooter->PreSuitPresentation = Configuration;
	Shooter->SuitPresentation = Configuration;
	if (!Shooter->HasActorBegunPlay()) Shooter->DispatchBeginPlay();
	Shooter->SetSuitPresentation(true);
	Shooter->SetPlayerState(PlayerState);
	PlayerState->SetAcquiredSuit(true);

	// 화면/입력 초기화 없이 실제 LocalPlayer UI 경로를 연결한다. 게임 플레이 Pair 등록은 제외한다.
	ULocalPlayer* LocalPlayer = NewObject<ULocalPlayer>(GEngine);
	LocalPlayer->PlayerAdded(nullptr, 0);
	ON_SCOPE_EXIT { LocalPlayer->PlayerRemoved(); };
	Controller->Player = LocalPlayer;
	LocalPlayer->PlayerController = Controller;
	Controller->SetAsLocalPlayerController();
	Controller->SetPawn(Shooter);
	Shooter->Controller = Controller;
	// Pawn/PS 연결 뒤 실제 장착 경로로 슬롯, CurrentWeapon과 복제 무기 타입을 함께 설정한다.
	// 포인터만 대입하면 캐릭터는 Unarmed 상태를 유지해 재장전 자격을 얻지 못한다.
	if (!TestTrue(TEXT("Recovery fixture equips its suit rifle"), Shooter->GetInventoryComponent()->EquipSuitRifle(Rifle)))
	{
		return false;
	}
	Shooter->CancelLocalProceduralWeaponSwitch();
	// Cancel은 Raising으로 복귀하므로 시각적 Raise 완료까지 진행해 입력 차단을 해제한다.
	Shooter->UpdateLocalProceduralWeaponSwitch(FMath::Max(Shooter->FirstPersonSwitchRaiseDuration, 0.05f) + 0.01f);
	Shooter->FinishEquipAction(Shooter->GetEquipActionGeneration());
	ULocalPlayerUISubSystem* UI = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>();
	if (!TestNotNull(TEXT("Local UI subsystem exists"), UI)
		|| !TestTrue(TEXT("Shooter is locally controlled"), Shooter->IsLocallyControlled())) return false;
	UMainUIBase* MainUI = NewObject<UMainUIBase>(World);
	UAbilityIconUI* CooldownIcon = NewObject<UAbilityIconUI>(World);
	// Designer 없이도 쿨다운 표시 경로가 실행되도록 필수 Image/Brush/Material을 구성한다.
	CooldownIcon->AbilityIcon = NewObject<UImage>(CooldownIcon);
	CooldownIcon->M_AbilityIconMaster = UMaterial::GetDefaultMaterial(MD_Surface);
	CooldownIcon->SetIconTexture(NewObject<UTexture2D>(CooldownIcon));
	const FGameplayTag Reflection = OutlierGameplayTags::Ability::Shooter::BulletReflection();
	CooldownIcon->SetAbility(Reflection);
	CooldownIcon->AbilityUnLock();
	MainUI->AddAbilityIconEntry(CooldownIcon, Reflection);
	UI->RegisterMainUI(MainUI);
	ON_SCOPE_EXIT { UI->UnregisterMainUI(MainUI); };
	UShooterCombatComponent* Combat = Shooter->CombatComponent;
	if (!TestNotNull(TEXT("Shooter combat exists"), Combat)
		|| !TestNotNull(TEXT("Authoritative reload montage is configured"), Shooter->GetActionMontage(EShooterMontageAction::Reload, false))) return false;
	FIntProperty* AmmoProperty = FindFProperty<FIntProperty>(ARangedWeaponBase::StaticClass(), TEXT("CurrentAmmo"));
	if (!TestNotNull(TEXT("Ammo property exists"), AmmoProperty)) return false;
	const auto SetAmmo = [AmmoProperty](ARangedWeaponBase* Weapon, int32 Ammo)
	{
		AmmoProperty->SetPropertyValue_InContainer(Weapon, Ammo);
	};

	// 마지막 발 직후 재장전 중에 이동이 시작되는 실제 취소 -> 잠금 -> 해제 경로를 검증한다.
	TestEqual(TEXT("Fixture rifle selects Primary weapon mode"), Shooter->GetWeaponMode(), EWeaponMode::Primary);
	TestFalse(TEXT("Fixture has no unfinished equip input block"), Shooter->IsWeaponEquipInputBlocked());
	SetAmmo(Rifle, 0);
	Combat->HandleAutoReloadRequested();
	if (!TestTrue(TEXT("Empty rifle starts an actual reload"), Combat->IsReloading() && Rifle->IsReloading())) return false;
	const FGuid TransitionId = FGuid::NewGuid();
	TestTrue(TEXT("Transition acquires the block"), Shooter->AcquireSuitTransitionBlock(TransitionId));
	TestFalse(TEXT("Transition cancels character reload"), Combat->IsReloading());
	TestFalse(TEXT("Transition cancels weapon reload"), Rifle->IsReloading());
	TestEqual(TEXT("Transition clears the reload action lock"), Shooter->GetActionLock(), EShooterActionLock::None);
	Shooter->ReleaseSuitTransitionBlock(FGuid::NewGuid());
	TestTrue(TEXT("Stale release cannot unlock"), Shooter->IsSuitTransitionBlocked());
	TestFalse(TEXT("Stale release cannot restart reload"), Combat->IsReloading());

	// 종료 알림을 놓친 오래된 HUD를 만들고, 잠금 해제만으로 현재 상태가 복원되는지 확인한다.
	UI->OnRep_AmmoCountChanged(999, 999);
	CooldownIcon->SetCoolTime(99.0f);
	TestTrue(TEXT("Fixture contains a stale cooldown"), CooldownIcon->IsCooldowning());
	Shooter->ReleaseSuitTransitionBlock(TransitionId);
	// 전환 취소는 로컬 무기 Raise를 시작한다. 실제 연출이 끝나야 입력 차단이 풀리고,
	// 그 완료 경계가 예약한 다음 프레임에 서버가 빈 탄창 재장전을 복구한다.
	const float RecoveryTime = FMath::Max(Shooter->FirstPersonSwitchRaiseDuration, 0.05f) + 2.0f / 60.0f;
	TestWorld.AdvanceTime(RecoveryTime);
	TestFalse(TEXT("Arrival unlocks the Shooter"), Shooter->IsSuitTransitionBlocked());
	TestTrue(TEXT("Arrival restarts character reload"), Combat->IsReloading());
	TestTrue(TEXT("Arrival restarts weapon reload"), Rifle->IsReloading());
	TestEqual(TEXT("Restart owns the reload action lock"), Shooter->GetActionLock(), EShooterActionLock::Reload);
	UAmmoUI* AmmoUI = NewObject<UAmmoUI>(World);
	UI->SyncRegisteredModule(AmmoUI);
	TestEqual(TEXT("Arrival replaces stale ammo cache"), AmmoUI->CurrentAmmo, 0);
	TestEqual(TEXT("Arrival restores actual magazine capacity"), AmmoUI->MaxAmmo, Rifle->GetMagazineSize());
	TestFalse(TEXT("Arrival clears expired ability cooldown"), CooldownIcon->IsCooldowning());
	TestFalse(TEXT("Arrival does not resume firing intent"), Combat->WantsToFire());
	TestFalse(TEXT("Arrival does not resume aiming intent"), Combat->WantsToAim());
	Combat->HandleReloadCommitNotify();
	Combat->FinishReloadInternal();
	TestEqual(TEXT("Resumed reload refills the magazine"), Rifle->GetCurrentAmmo(), Rifle->GetMagazineSize());
	TestEqual(TEXT("Completed reload releases the action lock"), Shooter->GetActionLock(), EShooterActionLock::None);

	SetAmmo(Rifle, 5);
	Combat->HandleAutoReloadRequested();
	if (!TestTrue(TEXT("Partial magazine reload starts"), Combat->IsReloading())) return false;
	const FGuid ManualId = FGuid::NewGuid();
	Shooter->AcquireSuitTransitionBlock(ManualId);
	Shooter->ReleaseSuitTransitionBlock(ManualId);
	// 같은 복구 기회까지 진행해도 부분 탄창의 수동 재장전은 다시 시작되지 않아야 한다.
	TestWorld.AdvanceTime(RecoveryTime);
	TestFalse(TEXT("Partial magazine reload is not automatically resumed"), Combat->IsReloading());
	TestEqual(TEXT("Cancelled partial reload preserves ammo"), Rifle->GetCurrentAmmo(), 5);

	// Partner는 몽타주 Notify 대신 타이머로 완료하므로, 해제 뒤 타이머 실행까지 진행한다.
	UClass* PartnerClass = LoadClass<APartnerCharacter>(nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	APartnerCharacter* Partner = PartnerClass ? World->SpawnActor<APartnerCharacter>(PartnerClass) : nullptr;
	ASuitInteractionTestRifle* PartnerRifle = World->SpawnActor<ASuitInteractionTestRifle>();
	if (!TestNotNull(TEXT("Partner spawns"), Partner) || !TestNotNull(TEXT("Partner rifle spawns"), PartnerRifle)) return false;
	if (!Partner->HasActorBegunPlay()) Partner->DispatchBeginPlay();
	FObjectProperty* WeaponProperty = FindFProperty<FObjectProperty>(AFirstPersonCharacter::StaticClass(), TEXT("CurrentWeapon"));
	if (!TestNotNull(TEXT("Partner weapon property exists"), WeaponProperty)) return false;
	WeaponProperty->SetObjectPropertyValue_InContainer(Partner, PartnerRifle);
	SetAmmo(PartnerRifle, 0);
	UPartnerCombatComponent* PartnerCombat = Partner->FindComponentByClass<UPartnerCombatComponent>();
	if (!TestNotNull(TEXT("Partner combat exists"), PartnerCombat)) return false;
	PartnerCombat->StartAutoReload();
	TestTrue(TEXT("Partner empty reload starts"), PartnerRifle->IsReloading());
	const FGuid PartnerId = FGuid::NewGuid();
	Partner->AcquireSuitTransitionBlock(PartnerId);
	TestFalse(TEXT("Transition cancels Partner reload"), PartnerRifle->IsReloading());
	Partner->ReleaseSuitTransitionBlock(PartnerId);
	TestTrue(TEXT("Arrival restarts Partner reload"), PartnerRifle->IsReloading());
	TestWorld.AdvanceTime(2.0f);
	TestFalse(TEXT("Partner timer completes the resumed reload"), PartnerRifle->IsReloading());
	TestEqual(TEXT("Partner timer refills the magazine"), PartnerRifle->GetCurrentAmmo(), PartnerRifle->GetMagazineSize());
	SetAmmo(PartnerRifle, 0);
	const FGuid RebootId = FGuid::NewGuid();
	Partner->AcquireSuitTransitionBlock(RebootId);
	Partner->GetAbilitySystemComponent()->AddLooseGameplayTag(OutlierGameplayTags::State::Rebooting());
	Partner->ReleaseSuitTransitionBlock(RebootId);
	TestFalse(TEXT("Reboot prevents automatic reload on unlock"), PartnerRifle->IsReloading());
	Partner->GetAbilitySystemComponent()->RemoveLooseGameplayTag(OutlierGameplayTags::State::Rebooting());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierWeaponOverchargeFireContinuityTest,
	"Outlier.Weapon.Overcharge.FireContinuity",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierWeaponOverchargeFireContinuityTest::RunTest(const FString& Parameters)
{
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* RifleClass = LoadClass<ARangedWeaponBase>(nullptr,
		TEXT("/Game/Blueprints/Weapon/BP_Rifle.BP_Rifle_C"));
	if (!TestNotNull(TEXT("Actual Shooter Blueprint loads"), ShooterClass)
		|| !TestNotNull(TEXT("Actual Rifle Blueprint loads"), RifleClass)) return false;

	// 입력 순서와 재장전 취소를 별도 월드에서 검증하여 앞 사례의 타이머/몽타주가 섞이지 않게 한다.
	enum class EStart { FireFirst, OverchargeFirst, LastRoundReload, ReleasedDuringReload,
		ReleasedBeforeRetry, LockedBeforeRetry, SwappedBeforeRetry };
	for (const EStart Start : { EStart::FireFirst, EStart::OverchargeFirst,
		EStart::LastRoundReload, EStart::ReleasedDuringReload, EStart::ReleasedBeforeRetry,
		EStart::LockedBeforeRetry, EStart::SwappedBeforeRetry })
	{
		AddInfo(FString::Printf(TEXT("[OverchargeFireTest] Scenario=%d"), static_cast<int32>(Start)));
		FScopedSuitInteractionTestWorld TestWorld;
		if (!TestWorld.Initialize(*this)) return false;
		UWorld* World = TestWorld.World;
		AShooterCharacter* Shooter = World->SpawnActor<AShooterCharacter>(ShooterClass);
		ARangedWeaponBase* Rifle = World->SpawnActor<ARangedWeaponBase>(RifleClass);
		ASuitTransitionTestPlayerController* Controller = World->SpawnActor<ASuitTransitionTestPlayerController>();
		AOutlierPlayerState* PlayerState = World->SpawnActor<AOutlierPlayerState>();
		ASuitFireContinuityTarget* Target = World->SpawnActor<ASuitFireContinuityTarget>(
			FVector(1500.0f, 0.0f, 0.0f), FRotator::ZeroRotator);
		if (!TestNotNull(TEXT("Shooter spawns"), Shooter) || !TestNotNull(TEXT("Rifle spawns"), Rifle)
			|| !TestNotNull(TEXT("Controller spawns"), Controller) || !TestNotNull(TEXT("PlayerState spawns"), PlayerState)
			|| !TestNotNull(TEXT("Hitscan damage receiver spawns"), Target)) return false;
		Shooter->SetPlayerState(PlayerState);
		Controller->SetPlayerState(PlayerState);
		PlayerState->SetAcquiredSuit(true);
		if (!Shooter->HasActorBegunPlay()) Shooter->DispatchBeginPlay();
		if (!Rifle->HasActorBegunPlay()) Rifle->DispatchBeginPlay();
		Controller->Possess(Shooter);
		Controller->SetControlRotation(FRotator::ZeroRotator);
		// 사격 수명주기 검사 동안 지면 없는 임시 월드에서 낙하하지 않도록 이동만 멈춘다.
		Shooter->GetCharacterMovement()->DisableMovement();
		// Rifle은 Suit에서만 장착된다. 소유 기록만 설정해도 PreSuit 표현은 바뀌지 않는다.
		if (!TestTrue(TEXT("Overcharge fixture applies Suit presentation"), Shooter->SetSuitPresentation(true)))
		{
			return false;
		}
		Shooter->AFirstPersonCharacter::EquipWeapon(Rifle);
		if (!TestEqual(TEXT("Overcharge fixture equips the actual rifle"), Shooter->GetCurrentWeapon(), static_cast<AWeaponBase*>(Rifle)))
		{
			return false;
		}
		UShooterCombatComponent* Combat = Shooter->FindComponentByClass<UShooterCombatComponent>();
		UOutlierAbilitySystemComponent* ASC = Shooter->GetOutlierAbilitySystemComponent();
		if (!TestNotNull(TEXT("Combat component exists"), Combat)
			|| !TestNotNull(TEXT("Pawn-owned ASC exists"), ASC)) return false;
		Combat->RefreshWeaponMode();
		// Presentation 변경 뒤 남은 소유자 Raise를 실제 진행시켜야 새 발사가 허용된다.
		const FFloatProperty* RaiseDurationProperty = FindFProperty<FFloatProperty>(ShooterClass, TEXT("FirstPersonSwitchRaiseDuration"));
		if (!TestNotNull(TEXT("Owner Raise duration property exists"), RaiseDurationProperty))
		{
			return false;
		}
		const float RaiseDuration = RaiseDurationProperty->GetPropertyValue_InContainer(Shooter);
		Shooter->UpdateLocalProceduralWeaponSwitch(FMath::Max(RaiseDuration, 0.05f) + 0.01f);
		Combat->TryStopAttack();
		if (!TestFalse(TEXT("Overcharge fixture completes owner Raise before firing"), Shooter->IsWeaponEquipInputBlocked())
			|| !TestTrue(TEXT("Overcharge fixture permits a fresh shot"), Combat->CanFireInCurrentState()))
		{
			return false;
		}
		const FFloatProperty* IntervalProperty = FindFProperty<FFloatProperty>(RifleClass, TEXT("AttackInterval"));
		const FBoolProperty* AutomaticProperty = FindFProperty<FBoolProperty>(RifleClass, TEXT("bIsAutomatic"));
		FBoolProperty* InfiniteAmmoProperty = FindFProperty<FBoolProperty>(RifleClass, TEXT("bInfiniteAmmo"));
		if (!TestNotNull(TEXT("Attack interval property exists"), IntervalProperty)
			|| !TestNotNull(TEXT("Automatic property exists"), AutomaticProperty)
			|| !TestNotNull(TEXT("Infinite ammo property exists"), InfiniteAmmoProperty)) return false;
		const float Interval = IntervalProperty->GetPropertyValue_InContainer(Rifle);
		if (!TestTrue(TEXT("Actual BP_Rifle uses automatic fire"), AutomaticProperty->GetPropertyValue_InContainer(Rifle))
			|| !TestTrue(TEXT("Actual BP_Rifle has a positive interval"), Interval > KINDA_SMALL_NUMBER)) return false;
		AddInfo(FString::Printf(TEXT("[OverchargeFireTest] Rifle=%s Interval=%.4f Magazine=%d ConfiguredInfiniteAmmo=%d"),
			*RifleClass->GetPathName(), Interval, Rifle->GetMagazineSize(),
			InfiniteAmmoProperty->GetPropertyValue_InContainer(Rifle)));
		// DataTable의 무한 탄약 여부와 무관하게 종료 뒤 실제 발사를 탄약 감소로도 확인한다.
		InfiniteAmmoProperty->SetPropertyValue_InContainer(Rifle, false);
		const bool bReloadStart = Start != EStart::FireFirst && Start != EStart::OverchargeFirst;
		const bool bExpectContinuousFire = Start == EStart::FireFirst || Start == EStart::OverchargeFirst
			|| Start == EStart::LastRoundReload;
		Rifle->RestoreCheckpointAmmo(bReloadStart ? 1 : Rifle->GetMagazineSize());
		const FGameplayTag OverchargeTag = OutlierGameplayTags::State::WeaponOvercharged();
		// 후보가 없는 오토에임도 일반 조준으로 발사해야 한다. 실제 업그레이드 태그로 분기를 연다.
		ASC->AddLooseGameplayTag(OutlierGameplayTags::Upgrade::Shooter::WeaponOvercharge::AutoAim());
		if (Start != EStart::OverchargeFirst)
		{
			// 로컬 Press는 TryStartAttack이 Combat과 이동 입력 순번에 함께 기록한다.
			// Combat만 미리 Held로 바꾸면 이동 입력 기록이 생략되어 첫 Tick에 Hold를 잃는다.
			Combat->TryStartAttack();
			if (!TestEqual(TEXT("Initial press resolves an actual server shot"), Target->ShotTimes.Num(), 1)) return false;
			if (bReloadStart && !TestTrue(TEXT("Last round enters actual automatic reload"),
				Combat->IsReloading() && Rifle->IsReloading())) return false;
		}
		if (Start == EStart::ReleasedDuringReload)
		{
			Combat->ApplyFireInput(false);
			Combat->TryStopAttack();
		}

		// 실제 능력과 같은 순서: 상태 효과가 태그를 부여한 뒤 재장전 취소/탄창 충전을 요청한다.
		const int32 BeforeTransition = Target->ShotTimes.Num();
		ASC->AddLooseGameplayTag(OverchargeTag);
		if (!TestTrue(TEXT("Overcharge starts on the actual primary rifle"), Shooter->BeginWeaponOvercharge())) return false;
		TestTrue(TEXT("Actual auto-aim upgrade is active during overcharge"), Shooter->IsAutoAimEnabled());
		TestFalse(TEXT("Overcharge cancels character reload"), Combat->IsReloading());
		TestFalse(TEXT("Overcharge cancels weapon reload"), Rifle->IsReloading());
		TestEqual(TEXT("Overcharge refills the magazine"), Rifle->GetCurrentAmmo(), Rifle->GetMagazineSize());
		TestEqual(TEXT("Transition cannot bypass the preceding shot cooldown"), Target->ShotTimes.Num(), BeforeTransition);
		TestTrue(TEXT("Repeated begin remains safe"), Shooter->BeginWeaponOvercharge());
		TestEqual(TEXT("Repeated begin cannot inject an extra shot"), Target->ShotTimes.Num(), BeforeTransition);
		if (Start == EStart::OverchargeFirst)
		{
			Combat->TryStartAttack();
		}
		else if (Start == EStart::ReleasedBeforeRetry)
		{
			Combat->ApplyFireInput(false);
			Combat->TryStopAttack();
		}
		else if (Start == EStart::LockedBeforeRetry)
		{
			Shooter->BeginActionLock(EShooterActionLock::Equip);
		}
		else if (Start == EStart::SwappedBeforeRetry)
		{
			Shooter->AFirstPersonCharacter::EquipWeapon(nullptr);
			Combat->RefreshWeaponMode();
		}
		TestWorld.AdvanceTime(Interval * 3.5f);
		if (!bExpectContinuousFire)
		{
			TestEqual(TEXT("Released, locked or swapped state cannot resume pending fire"), Target->ShotTimes.Num(), BeforeTransition);
		}
		else
		{
			TestTrue(TEXT("Held input keeps producing actual hits during overcharge"), Target->ShotTimes.Num() > BeforeTransition + 1);
			TestTrue(TEXT("Held attack remains active without switching weapons"), Rifle->IsAttacking());
		}
		const int32 BeforeEnd = Target->ShotTimes.Num();
		ASC->RemoveLooseGameplayTag(OverchargeTag);
		Shooter->FinishWeaponOvercharge(0.0f);
		TestWorld.AdvanceTime(Interval * 3.5f);
		if (!bExpectContinuousFire)
		{
			TestEqual(TEXT("Overcharge expiry cannot bypass the continuation guards"), Target->ShotTimes.Num(), BeforeEnd);
			TestEqual(TEXT("Blocked continuation preserves refilled ammo after expiry"), Rifle->GetCurrentAmmo(), Rifle->GetMagazineSize());
		}
		else
		{
			TestTrue(TEXT("Held fire continues after overcharge expiry"), Target->ShotTimes.Num() > BeforeEnd);
			TestTrue(TEXT("Post-overcharge shots consume actual ammo"), Rifle->GetCurrentAmmo() < Rifle->GetMagazineSize());
		}
		// 발사 시각을 관찰해 중복 Begin이 연사 타이머 두 개를 만든 경우도 검출한다.
		const float RateMultiplier = FMath::Max(ASC->GetShooterSuitConfig().WeaponOvercharge.FireRateMultiplier, 1.0f);
		const float MinimumShotGap = Interval / RateMultiplier - 1.0f / 60.0f - KINDA_SMALL_NUMBER;
		for (int32 ShotIndex = 1; ShotIndex < Target->ShotTimes.Num(); ++ShotIndex)
		{
			TestTrue(TEXT("Transitions preserve cadence without duplicate automatic timers"),
				Target->ShotTimes[ShotIndex] - Target->ShotTimes[ShotIndex - 1] >= MinimumShotGap);
		}
		Combat->ApplyFireInput(false);
		Combat->TryStopAttack();
		if (Start == EStart::LockedBeforeRetry) Shooter->EndActionLock(EShooterActionLock::Equip);
		const int32 BeforeReleaseWait = Target->ShotTimes.Num();
		TestWorld.AdvanceTime(Interval * 2.5f);
		TestEqual(TEXT("Release cancels every pending continuation"), Target->ShotTimes.Num(), BeforeReleaseWait);
		if (Start == EStart::SwappedBeforeRetry)
		{
			// 보고된 교체 복구도 실제 같은 Rifle을 다시 장착하여 검증한다.
			Shooter->AFirstPersonCharacter::EquipWeapon(Rifle);
			Combat->RefreshWeaponMode();
			Combat->TryStartAttack();
			TestEqual(TEXT("The same BP_Rifle fires normally after re-equipping"), Target->ShotTimes.Num(), BeforeReleaseWait + 1);
			Combat->TryStopAttack();
		}
	}
	return true;
}

#endif
