#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "EnvironmentQuery/EnvQueryManager.h"
#include "Components/CapsuleComponent.h"
#include "Physics/Experimental/PhysScene_Chaos.h"

#include "Components/BoxComponent.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Damage/OutlierDamageReceiver.h"
#include "Drone/Partner/HackableComponent.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Drone/Partner/PartnerEMPComponent.h"
#include "Drone/Partner/PartnerHackComponent.h"
#include "Drone/Partner/PartnerSurvivalDataRow.h"
#include "Drone/Partner/PartnerSupportComponent.h"
#include "Drone/Partner/PartnerVitalityComponent.h"
#include "Engine/DataTable.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Enemy/AutoTurret.h"
#include "Enemy/EnemyBase.h"
#include "Enemy/EnemyTargetRules.h"
#include "Explosion/ExplosionComponent.h"
#include "Explosion/ExplosiveProp.h"
#include "Explosion/ExplosionTypes.h"
#include "GAS/Data/OutlierVitalityDataRow.h"
#include "GAS/Data/OutlierShooterSuitAbilityDataRow.h"
#include "GAS/Attributes/OutlierShieldAttributeSet.h"
#include "GAS/Attributes/OutlierVitalAttributeSet.h"
#include "GAS/Effects/OutlierGameplayEffects.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GameplayEffectComponents/AssetTagsGameplayEffectComponent.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "OutlierPlayerState.h"
#include "Shooter/ShooterCharacter.h"
#include "Shooter/ShooterHealthComponent.h"
#include "Weapon/RangedWeaponBase.h"
#include "Weapon/WeaponCoreRow.h"
#include "UObject/UnrealType.h"

namespace
{
	bool PrepareShooterSuitTest(AShooterCharacter* Shooter, const FGameplayTag& AbilityTag)
	{
		UOutlierAbilitySystemComponent* AbilitySystem = Shooter->GetOutlierAbilitySystemComponent();
		if (!AbilitySystem || !AbilitySystem->IsShooterSuitConfigured())
		{
			return false;
		}
		AOutlierPlayerState* PlayerState = Shooter->GetWorld()->SpawnActor<AOutlierPlayerState>();
		if (!PlayerState)
		{
			return false;
		}
		// 실제 발동 게이트를 통과할 슈트 획득/Grant 근거를 준비한다.
		// 에디터의 bNoGrantMode나 Blueprint의 초기 업그레이드 설정에는 의존하지 않는다.
		Shooter->SetPlayerState(PlayerState);
		PlayerState->SetAcquiredSuit(true);
		AbilitySystem->AddLooseGameplayTag(AbilityTag);
		return Shooter->IsSuitUsable();
	}

	bool PrepareStealthTestShooter(AShooterCharacter* Shooter)
	{
		if (!PrepareShooterSuitTest(Shooter, OutlierGameplayTags::Ability::Shooter::Stealth()))
		{
			return false;
		}
		UOutlierAbilitySystemComponent* AbilitySystem = Shooter->GetOutlierAbilitySystemComponent();

		// 수명/쿨타임 검사는 디스크 DT를 조정해도 같은 조건으로 재현한다.
		FOutlierShooterSuitConfig Config = AbilitySystem->GetShooterSuitConfig();
		Config.Stealth.DurationSeconds = 5.0f;
		Config.Stealth.CooldownSeconds = 20.0f;
		Config.Stealth.MovementSpeedBonusPercent = 30.0f;
		Config.Stealth.ExitSpeedBuffDurationSeconds = 2.0f;
		return AbilitySystem->UpdateShooterSuitConfig(Config) && Shooter->IsSuitUsable();
	}

	FDataTableRowHandle MakeDataTableRowHandle(UDataTable* DataTable, FName RowName)
	{
		FDataTableRowHandle Handle;
		Handle.DataTable = DataTable;
		Handle.RowName = RowName;
		return Handle;
	}

	float ApplyDamageRequest(
		AActor* TargetActor,
		float DamageAmount,
		FOutlierDamageRequest DamageRequest,
		AController* EventInstigator,
		AActor* DamageCauser)
	{
		DamageRequest.DamageAmount = DamageAmount;
		DamageRequest.EventInstigator = EventInstigator;
		DamageRequest.DamageCauser = DamageCauser;
		return OutlierDamage::Apply(TargetActor, DamageRequest);
	}

	bool ReadBoolProperty(const UObject* Object, FName PropertyName)
	{
		const FBoolProperty* Property = Object
			? FindFProperty<FBoolProperty>(Object->GetClass(), PropertyName)
			: nullptr;
		return Property && Property->GetPropertyValue_InContainer(Object);
	}

	FActiveGameplayEffectHandle ApplyTaggedInfiniteEffect(
		UAbilitySystemComponent* AbilitySystem,
		const FGameplayTag& AssetTag)
	{
		UGameplayEffect* Effect = NewObject<UGameplayEffect>();
		Effect->DurationPolicy = EGameplayEffectDurationType::Infinite;

		FInheritedTagContainer AssetTags;
		AssetTags.AddTag(AssetTag);
		Effect->FindOrAddComponent<UAssetTagsGameplayEffectComponent>()
			.SetAndApplyAssetTagChanges(AssetTags);

		return AbilitySystem->ApplyGameplayEffectToSelf(
			Effect,
			1.0f,
			AbilitySystem->MakeEffectContext());
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasEnemyPossessPendingStateTest,
	"Outlier.GAS.Enemy.PossessPendingState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasEnemyPossessPendingStateTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Enemy possession pending world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Enemy possession pending world creates an authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	AEnemyBase* Enemy = World->SpawnActor<AEnemyBase>(AEnemyBase::StaticClass());
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(APartnerCharacter::StaticClass());
	if (!TestNotNull(TEXT("Enemy spawns for possession pending GAS state"), Enemy)
		|| !TestNotNull(TEXT("Partner spawns for possession pending GAS state"), Partner))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	if (!Enemy->HasActorBegunPlay())
	{
		Enemy->DispatchBeginPlay();
	}
	// This fixture only needs the Partner as the possession instigator. Initializing
	// its ASC directly avoids running the production BeginPlay DataTable contract.
	Partner->GetOutlierAbilitySystemComponent()->InitializeForPawn(Partner);

	UOutlierAbilitySystemComponent* EnemyASC = Enemy->GetOutlierAbilitySystemComponent();
	TestNotNull(TEXT("Enemy owns an ASC for possession pending"), EnemyASC);
	const FGameplayTag PossessPendingTag = OutlierGameplayTags::State::PossessPending();
	TestFalse(TEXT("Enemy starts without PossessPending"), Enemy->IsPossessionInProgress());
	TestEqual(TEXT("Enemy starts with no PossessPending GAS tag"), EnemyASC->GetGameplayTagCount(PossessPendingTag), 0);
	TestFalse(
		TEXT("PossessPending is no longer written into HackTags"),
		Enemy->GetHackableComponent()->HasHackTag(PossessPendingTag));

	FHackQueryContext QueryContext;
	QueryContext.InstigatorActor = Partner;
	Enemy->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	Enemy->GetCharacterMovement()->Velocity = FVector(300.0f, 150.0f, 200.0f);
	Enemy->AddMovementInput(FVector::UpVector, 1.0f, true);
	Enemy->HandleHackStarted(QueryContext);
	TestTrue(TEXT("Hack start stops flight velocity immediately"), Enemy->GetVelocity().IsNearlyZero());
	TestTrue(TEXT("Hack start clears pending flight input"), Enemy->GetPendingMovementInputVector().IsNearlyZero());
	TestEqual(TEXT("Hack start preserves flying movement mode"),
		static_cast<EMovementMode>(Enemy->GetCharacterMovement()->MovementMode), MOVE_Flying);
	TestTrue(TEXT("Hack start applies PossessPending through ASC"), Enemy->IsPossessionInProgress());
	TestEqual(TEXT("PossessPending GE grants exactly one tag"), EnemyASC->GetGameplayTagCount(PossessPendingTag), 1);
	TestFalse(
		TEXT("HackTags remain free of the GAS-owned PossessPending tag"),
		Enemy->GetHackableComponent()->HasHackTag(PossessPendingTag));

	Enemy->HandleHackStarted(QueryContext);
	TestEqual(TEXT("Repeated hack start does not stack PossessPending"), EnemyASC->GetGameplayTagCount(PossessPendingTag), 1);

	FHackResultContext FailedContext;
	FailedContext.InstigatorActor = Partner;
	FailedContext.TargetActor = Enemy;
	FailedContext.Result = EHackResult::Fail;
	Enemy->HandleHackCompleted(FailedContext);
	TestFalse(TEXT("Failed hack removes PossessPending"), Enemy->IsPossessionInProgress());
	TestEqual(TEXT("Failed hack removes the exact PossessPending effect"), EnemyASC->GetGameplayTagCount(PossessPendingTag), 0);

	Enemy->Destroy(true);
	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasExplosivePropVitalityTest,
	"Outlier.GAS.ExplosiveProp.Vitality",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasExplosivePropVitalityTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UDataTable* PropTable = NewObject<UDataTable>();
	PropTable->RowStruct = FExplosivePropRow::StaticStruct();
	FExplosivePropRow PropRow;
	PropRow.MaxHP = 30.0f;
	PropRow.HitFlashDuration = 0.05f;
	PropTable->AddRow(TEXT("Default"), PropRow);

	UDataTable* ExplosionTable = NewObject<UDataTable>();
	ExplosionTable->RowStruct = FExplosionProfileRow::StaticStruct();
	FExplosionProfileRow ExplosionRow;
	ExplosionRow.ExplosionId = TEXT("TestExplosion");
	ExplosionRow.MaxDamage = 0.0f;
	ExplosionRow.OuterRadiusCm = 1.0f;
	ExplosionTable->AddRow(TEXT("Default"), ExplosionRow);

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient ExplosiveProp vitality world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("ExplosiveProp vitality world creates an authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.bDeferConstruction = true;
	AExplosiveProp* Prop = World->SpawnActor<AExplosiveProp>(
		AExplosiveProp::StaticClass(),
		FTransform::Identity,
		SpawnParameters);
	if (!TestNotNull(TEXT("Deferred ExplosiveProp spawns for vitality"), Prop))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	FDataTableRowHandle PropHandle = MakeDataTableRowHandle(PropTable, TEXT("Default"));
	FStructProperty* PropRowProperty = FindFProperty<FStructProperty>(
		Prop->GetClass(),
		TEXT("ExplosivePropRow"));
	if (TestNotNull(TEXT("ExplosivePropRow property is reflected"), PropRowProperty)
		&& TestTrue(TEXT("ExplosivePropRow uses FDataTableRowHandle"), PropRowProperty->Struct == FDataTableRowHandle::StaticStruct()))
	{
		*PropRowProperty->ContainerPtrToValuePtr<FDataTableRowHandle>(Prop) = PropHandle;
	}

	if (UExplosionComponent* ExplosionComponent = Prop->FindComponentByClass<UExplosionComponent>())
	{
		ExplosionComponent->SetExplosionProfileRow(MakeDataTableRowHandle(ExplosionTable, TEXT("Default")));
	}

	Prop->FinishSpawning(FTransform::Identity);
	if (!Prop->HasActorBegunPlay())
	{
		Prop->DispatchBeginPlay();
	}

	UOutlierAbilitySystemComponent* PropASC =
		Cast<UOutlierAbilitySystemComponent>(Prop->GetAbilitySystemComponent());
	TestNotNull(TEXT("ExplosiveProp owns an ASC"), PropASC);
	TestEqual(TEXT("ExplosiveProp MaxHP initializes as GAS MaxHealth"), Prop->GetCurrentHP(), 30.0f);

	FOutlierDamageRequest DamageRequest;
	DamageRequest.DamageAmount = 12.0f;
	DamageRequest.DamageTag = OutlierGameplayTags::Damage::Weapon();
	DamageRequest.DamageCauser = Prop;
	TestEqual(TEXT("ExplosiveProp accepts weapon damage through receiver"), OutlierDamage::Apply(Prop, DamageRequest), 12.0f);
	TestEqual(TEXT("ExplosiveProp damage reduces GAS Health"), Prop->GetCurrentHP(), 18.0f);

	DamageRequest.DamageAmount = 18.0f;
	TestEqual(TEXT("Lethal ExplosiveProp damage is accepted through GAS"), OutlierDamage::Apply(Prop, DamageRequest), 18.0f);
	TestEqual(TEXT("Lethal ExplosiveProp damage clamps GAS Health to zero"), Prop->GetCurrentHP(), 0.0f);
	TestTrue(TEXT("Lethal ExplosiveProp damage requests explosion"), Prop->IsExploded());

	Prop->ResetToInitialState();
	TestFalse(TEXT("Reset clears exploded state"), Prop->IsExploded());
	TestEqual(TEXT("Reset restores GAS Health from the row"), Prop->GetCurrentHP(), 30.0f);

	// 바닥 피봇에서 메시를 위로 올린 배치와 승강기 이동 후 배치 모두 실제 폭발 피해로 확인한다.
	UStaticMeshComponent* PropMesh = Prop->FindComponentByClass<UStaticMeshComponent>();
	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (TestNotNull(TEXT("Explosive mesh component exists"), PropMesh)
		&& TestNotNull(TEXT("Reference cube mesh exists"), Cube))
	{
		PropMesh->SetStaticMesh(Cube);
		PropMesh->SetRelativeLocation(FVector(0, 0, 50));
		ExplosionRow.MaxDamage = 10.0f;
		ExplosionRow.OuterRadiusCm = 25.0f;
		ExplosionTable->AddRow(TEXT("MeshCenter"), ExplosionRow);
		UExplosionComponent* Explosion = Prop->FindComponentByClass<UExplosionComponent>();
		if (TestNotNull(TEXT("Explosion component exists"), Explosion))
		{
			Explosion->SetExplosionProfileRow(MakeDataTableRowHandle(ExplosionTable, TEXT("MeshCenter")));
			AExplosiveProp* Target = World->SpawnActor<AExplosiveProp>(
				AExplosiveProp::StaticClass(), FTransform::Identity, SpawnParameters);
			if (TestNotNull(TEXT("Explosion damage target spawns"), Target) && PropRowProperty)
			{
				*PropRowProperty->ContainerPtrToValuePtr<FDataTableRowHandle>(Target) = PropHandle;
				Target->FinishSpawning(FTransform::Identity);
				if (!Target->HasActorBegunPlay()) Target->DispatchBeginPlay();
				for (const FVector& Pivot : {FVector(500, 200, 100), FVector(1500, -800, 350)})
				{
					Prop->ResetToInitialState();
					Target->ResetToInitialState();
					Prop->SetActorTransform(FTransform(FRotator(20, 60, 0), Pivot, FVector(1.2, 0.8, 1.6)));
					const FVector MeshCenter = PropMesh->GetComponentTransform().TransformPosition(Cube->GetBoundingBox().GetCenter());
					TestTrue(TEXT("Mesh center lies outside a pivot-centered explosion"),
						FVector::Distance(Pivot, MeshCenter) > ExplosionRow.OuterRadiusCm);
					Target->SetActorLocation(MeshCenter);
					DamageRequest.DamageAmount = 30.0f;
					OutlierDamage::Apply(Prop, DamageRequest);
					TestTrue(TEXT("Offset mesh still detonates"), Prop->IsExploded());
					TestEqual(TEXT("Explosion applies maximum damage at world mesh center"), Target->GetCurrentHP(), 20.0f);
					TestTrue(TEXT("Explosion does not move the placement pivot"), Prop->GetActorLocation().Equals(Pivot));
				}
				Target->Destroy(true);
			}
		}
	}

	Prop->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasPartnerRebootLifecycleTest,
	"Outlier.GAS.Partner.RebootLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasPartnerRebootLifecycleTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UDataTable* VitalityTable = NewObject<UDataTable>();
	VitalityTable->RowStruct = FOutlierVitalityDataRow::StaticStruct();
	FOutlierVitalityDataRow VitalityRow;
	VitalityRow.MaxHealth = 120.0f;
	VitalityTable->AddRow(TEXT("Partner"), VitalityRow);

	UDataTable* SurvivalTable = NewObject<UDataTable>();
	SurvivalTable->RowStruct = FPartnerSurvivalDataRow::StaticStruct();
	FPartnerSurvivalDataRow SurvivalRow;
	SurvivalRow.RebootTime = 0.05f;
	SurvivalTable->AddRow(TEXT("Default"), SurvivalRow);

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Partner reboot world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.bDeferConstruction = true;
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(),
		FTransform::Identity,
		SpawnParameters);
	if (!TestNotNull(TEXT("Deferred native Partner spawns for reboot lifecycle"), Partner))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Partner->GetOutlierAbilitySystemComponent();
	AbilitySystem->AddAttributeSetSubobject(
		const_cast<UOutlierVitalAttributeSet*>(Partner->GetVitalAttributeSet()));
	AbilitySystem->InitializeForPawn(Partner);
	UPartnerVitalityComponent* VitalityComponent = Partner->GetPartnerVitalityComponent();
	if (!TestTrue(
		TEXT("Partner vitality initializes for reboot lifecycle"),
		VitalityComponent->InitializeFromDataTables(
			MakeDataTableRowHandle(VitalityTable, TEXT("Partner")),
			MakeDataTableRowHandle(SurvivalTable, TEXT("Default")))))
	{
		return false;
	}
	const FActiveGameplayEffectHandle DebuffHandle = ApplyTaggedInfiniteEffect(
		AbilitySystem,
		OutlierGameplayTags::Effect::Debuff());
	const FActiveGameplayEffectHandle BuffHandle = ApplyTaggedInfiniteEffect(
		AbilitySystem,
		OutlierGameplayTags::Effect::Buff());
	const FActiveGameplayEffectHandle CooldownHandle = ApplyTaggedInfiniteEffect(
		AbilitySystem,
		FGameplayTag::RequestGameplayTag(TEXT("Cooldown.Partner.EMP")));

	TestTrue(
		TEXT("Lethal damage is committed before reboot begins"),
		AbilitySystem->ApplyDamageToSelf(
			120.0f,
			nullptr,
			Partner,
			OutlierGameplayTags::Damage::Weapon()));
	TestTrue(TEXT("Lethal transition enters exactly one reboot"), VitalityComponent->IsRebooting());
	TestEqual(
		TEXT("Reboot grants one rebooting tag"),
		AbilitySystem->GetGameplayTagCount(OutlierGameplayTags::State::Rebooting()),
		1);
	TestEqual(
		TEXT("Reboot grants one damage immunity tag"),
		AbilitySystem->GetGameplayTagCount(OutlierGameplayTags::State::DamageImmune()),
		1);
	TestNull(TEXT("Reboot removes active debuffs"), AbilitySystem->GetActiveGameplayEffect(DebuffHandle));
	TestNotNull(TEXT("Reboot preserves active buffs"), AbilitySystem->GetActiveGameplayEffect(BuffHandle));
	TestNotNull(TEXT("Reboot preserves cooldown effects"), AbilitySystem->GetActiveGameplayEffect(CooldownHandle));

	FGameplayTagContainer RebootTags;
	RebootTags.AddTag(OutlierGameplayTags::State::Rebooting());
	const TArray<TPair<float, float>> RebootTimes =
		AbilitySystem->GetActiveEffectsTimeRemainingAndDuration(
			FGameplayEffectQuery::MakeQuery_MatchAllOwningTags(RebootTags));
	TestEqual(TEXT("Exactly one reboot duration effect is active"), RebootTimes.Num(), 1);
	if (RebootTimes.Num() == 1)
	{
		TestEqual(TEXT("Reboot duration comes from the transient survival row"), RebootTimes[0].Value, 0.05f);
	}

	TestFalse(
		TEXT("Reboot immunity rejects additional damage"),
		AbilitySystem->ApplyDamageToSelf(
			10.0f,
			nullptr,
			Partner,
			OutlierGameplayTags::Damage::Weapon()));
	TestEqual(TEXT("Rejected damage leaves depleted Health unchanged"), Partner->GetVitalAttributeSet()->GetHealth(), 0.0f);

	VitalityComponent->SetEnemyPossessionProtection(true);
	VitalityComponent->SetEnemyPossessionProtection(true);
	TestEqual(
		TEXT("Reboot and idempotent possession protection overlap as two immunity stacks"),
		AbilitySystem->GetGameplayTagCount(OutlierGameplayTags::State::DamageImmune()),
		2);
	TestTrue(TEXT("Explicit early reboot removal succeeds"), VitalityComponent->RemoveRebootEffect());
	TestFalse(TEXT("Exact reboot removal completes reboot"), VitalityComponent->IsRebooting());
	TestEqual(TEXT("Early completion restores full Health"), Partner->GetVitalAttributeSet()->GetHealth(), 120.0f);
	TestEqual(
		TEXT("Early reboot removal preserves possession protection"),
		AbilitySystem->GetGameplayTagCount(OutlierGameplayTags::State::DamageImmune()),
		1);
	VitalityComponent->SetEnemyPossessionProtection(false);
	TestEqual(
		TEXT("Disabling possession protection removes only its exact immunity effect"),
		AbilitySystem->GetGameplayTagCount(OutlierGameplayTags::State::DamageImmune()),
		0);

	TestTrue(
		TEXT("Damage can apply immediately after reboot completion"),
		AbilitySystem->ApplyDamageToSelf(
			10.0f,
			nullptr,
			Partner,
			OutlierGameplayTags::Damage::Weapon()));
	TestEqual(TEXT("Immediate subsequent damage changes Health"), Partner->GetVitalAttributeSet()->GetHealth(), 110.0f);

	TestTrue(
		TEXT("A later lethal transition can enter a new reboot"),
		AbilitySystem->ApplyDamageToSelf(
			110.0f,
			nullptr,
			Partner,
			OutlierGameplayTags::Damage::Weapon()));
	for (int32 TickIndex = 0; TickIndex < 4; ++TickIndex)
	{
		World->Tick(LEVELTICK_All, 0.05f);
		++GFrameCounter;
	}
	TestFalse(TEXT("Natural duration expiry completes reboot"), VitalityComponent->IsRebooting());
	TestEqual(TEXT("Natural duration expiry restores full Health"), Partner->GetVitalAttributeSet()->GetHealth(), 120.0f);

	TestTrue(
		TEXT("A third lethal transition enters reboot before teardown"),
		AbilitySystem->ApplyDamageToSelf(
			120.0f,
			nullptr,
			Partner,
			OutlierGameplayTags::Damage::Weapon()));
	VitalityComponent->BeginOwnerTeardown();
	TestFalse(TEXT("Teardown removes the exact reboot effect"), VitalityComponent->IsRebooting());
	TestFalse(TEXT("Teardown leaves no reboot effect for a second removal"), VitalityComponent->RemoveRebootEffect());
	TestEqual(TEXT("Reboot removal during teardown never heals the terminating Pawn"), Partner->GetVitalAttributeSet()->GetHealth(), 0.0f);

	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasPartnerAssetContractTest,
	"Outlier.GAS.Partner.AssetContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasPartnerAssetContractTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UClass* PartnerClass = LoadClass<APartnerCharacter>(
		nullptr,
		TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	if (!TestNotNull(TEXT("Partner Blueprint class loads from disk"), PartnerClass))
	{
		return false;
	}

	const APartnerCharacter* PartnerCDO = PartnerClass->GetDefaultObject<APartnerCharacter>();
	if (!TestNotNull(TEXT("Partner Blueprint CDO exists"), PartnerCDO))
	{
		return false;
	}

	auto GetRowHandle = [this, PartnerClass, PartnerCDO](const FName PropertyName)
		-> const FDataTableRowHandle*
	{
		const FStructProperty* Property = FindFProperty<FStructProperty>(PartnerClass, PropertyName);
		if (!TestNotNull(*FString::Printf(TEXT("%s property is reflected"), *PropertyName.ToString()), Property))
		{
			return nullptr;
		}
		if (!TestTrue(
			*FString::Printf(TEXT("%s uses FDataTableRowHandle"), *PropertyName.ToString()),
			Property->Struct == FDataTableRowHandle::StaticStruct()))
		{
			return nullptr;
		}

		return Property->ContainerPtrToValuePtr<FDataTableRowHandle>(PartnerCDO);
	};

	const FDataTableRowHandle* VitalityHandle = GetRowHandle(TEXT("VitalityDataRow"));
	const FDataTableRowHandle* SurvivalHandle = GetRowHandle(TEXT("PartnerSurvivalDataRow"));
	if (!VitalityHandle || !SurvivalHandle)
	{
		return false;
	}

	UDataTable* VitalityTable = LoadObject<UDataTable>(
		nullptr,
		TEXT("/Game/Datas/Character/Stat/Common/DT_Vitality.DT_Vitality"));
	UDataTable* SurvivalTable = LoadObject<UDataTable>(
		nullptr,
		TEXT("/Game/Datas/Character/Stat/Partner/DT_PartnerSurvivalDataRow.DT_PartnerSurvivalDataRow"));
	if (!TestNotNull(TEXT("Vitality DataTable asset loads"), VitalityTable)
		|| !TestNotNull(TEXT("Partner survival DataTable asset loads"), SurvivalTable))
	{
		return false;
	}

	TestTrue(TEXT("Vitality table uses the shared row struct"), VitalityTable->GetRowStruct() == FOutlierVitalityDataRow::StaticStruct());
	TestTrue(TEXT("Survival table uses the narrowed row struct"), SurvivalTable->GetRowStruct() == FPartnerSurvivalDataRow::StaticStruct());
	const TArray<FName> VitalityRowNames = VitalityTable->GetRowNames();
	const TArray<FName> SurvivalRowNames = SurvivalTable->GetRowNames();
	TestEqual(TEXT("Vitality table contains exactly one row"), VitalityRowNames.Num(), 1);
	TestEqual(TEXT("Survival table contains exactly one row"), SurvivalRowNames.Num(), 1);
	if (VitalityRowNames.Num() == 1)
	{
		TestEqual(TEXT("Vitality table singleton is Partner"), VitalityRowNames[0], FName(TEXT("Partner")));
	}
	if (SurvivalRowNames.Num() == 1)
	{
		TestEqual(TEXT("Survival table singleton is Default"), SurvivalRowNames[0], FName(TEXT("Default")));
	}
	TestTrue(TEXT("Partner CDO references the vitality table"), VitalityHandle->DataTable.Get() == VitalityTable);
	TestEqual(TEXT("Partner CDO selects the Partner vitality row"), VitalityHandle->RowName, FName(TEXT("Partner")));
	TestTrue(TEXT("Partner CDO references the survival table"), SurvivalHandle->DataTable.Get() == SurvivalTable);
	TestEqual(TEXT("Partner CDO selects the Default survival row"), SurvivalHandle->RowName, FName(TEXT("Default")));

	const FOutlierVitalityDataRow* VitalityRow = VitalityTable->FindRow<FOutlierVitalityDataRow>(
		TEXT("Partner"),
		TEXT("Outlier.GAS.Partner.AssetContract"));
	const FPartnerSurvivalDataRow* SurvivalRow = SurvivalTable->FindRow<FPartnerSurvivalDataRow>(
		TEXT("Default"),
		TEXT("Outlier.GAS.Partner.AssetContract"));
	if (!TestNotNull(TEXT("Partner vitality row exists"), VitalityRow)
		|| !TestNotNull(TEXT("Default survival row exists"), SurvivalRow))
	{
		return false;
	}

	TestEqual(TEXT("Partner MaxHealth is sourced from CSV"), VitalityRow->MaxHealth, 100.0f);
	TestTrue(TEXT("Default RebootTime is positive"), SurvivalRow->RebootTime > 0.0f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasPartnerDamageBoundaryTest,
	"Outlier.GAS.Partner.DamageBoundary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasPartnerDamageBoundaryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UDataTable* VitalityTable = NewObject<UDataTable>();
	VitalityTable->RowStruct = FOutlierVitalityDataRow::StaticStruct();
	FOutlierVitalityDataRow VitalityRow;
	VitalityRow.MaxHealth = 100.0f;
	VitalityTable->AddRow(TEXT("Partner"), VitalityRow);

	UDataTable* SurvivalTable = NewObject<UDataTable>();
	SurvivalTable->RowStruct = FPartnerSurvivalDataRow::StaticStruct();
	FPartnerSurvivalDataRow SurvivalRow;
	SurvivalRow.RebootTime = 1.0f;
	SurvivalTable->AddRow(TEXT("Default"), SurvivalRow);

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Partner damage boundary world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Partner damage world creates an authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.bDeferConstruction = true;
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(),
		FTransform::Identity,
		SpawnParameters);
	if (!TestNotNull(TEXT("Deferred native Partner spawns for damage boundary"), Partner))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Partner->GetOutlierAbilitySystemComponent();
	AbilitySystem->AddAttributeSetSubobject(
		const_cast<UOutlierVitalAttributeSet*>(Partner->GetVitalAttributeSet()));
	AbilitySystem->InitializeForPawn(Partner);
	UPartnerVitalityComponent* VitalityComponent = Partner->GetPartnerVitalityComponent();
	if (!TestTrue(
		TEXT("Partner vitality initializes for damage boundary"),
		VitalityComponent->InitializeFromDataTables(
			MakeDataTableRowHandle(VitalityTable, TEXT("Partner")),
			MakeDataTableRowHandle(SurvivalTable, TEXT("Default")))))
	{
		return false;
	}

	// Deferred native Partners do not run the Blueprint's ability data initialization.
	FOutlierPartnerAbilityConfig AbilityConfig;
	AbilityConfig.EMPCooldown = 30.0f;
	AbilityConfig.ShieldCooldown = 20.0f;
	AbilityConfig.HackCooldown = 3.0f;
	AbilityConfig.ScanCooldown = 10.0f;
	AbilityConfig.ScanDuration = 3.0f;
	AbilityConfig.ScanRange = 1000.0f;
	AbilityConfig.HackEffectiveRange = 500.0f;
	AbilityConfig.ShieldAmount = 100.0f;
	AbilityConfig.MarkDuration = 3.0f;
	AbilityConfig.StunDuration = 3.0f;
	TestTrue(TEXT("Deferred Partner abilities configure before interaction setup"),
		AbilitySystem->ConfigurePartnerAbilities(AbilityConfig));

	// 해킹 검색도 실제 능력 발동 경로를 사용하므로 조종자와 슈트 획득 근거를 준비한다.
	APlayerController* Controller = World->SpawnActor<APlayerController>();
	AOutlierPlayerState* PartnerState = World->SpawnActor<AOutlierPlayerState>();
	if (!TestNotNull(TEXT("Partner damage boundary controller spawns"), Controller)
		|| !TestNotNull(TEXT("Partner damage boundary PlayerState spawns"), PartnerState))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	Controller->Possess(Partner);
	Partner->SetPlayerState(PartnerState);
	PartnerState->SetAcquiredSuit(true);

	FOutlierDamageRequest TaggedDamageEvent;
	TaggedDamageEvent.DamageTag = OutlierGameplayTags::Damage::Weapon();
	const float AppliedDamage = ApplyDamageRequest(
		Partner,
		25.0f,
		TaggedDamageEvent,
		nullptr,
		Partner);
	TestEqual(TEXT("Partner damage request reports applied GAS damage"), AppliedDamage, 25.0f);
	TestEqual(TEXT("Partner damage request reduces GAS Health"), Partner->GetVitalAttributeSet()->GetHealth(), 75.0f);
	TestFalse(TEXT("Non-lethal Partner damage does not enter Reboot"), VitalityComponent->IsRebooting());

	UPartnerHackComponent* HackComponent = Partner->FindComponentByClass<UPartnerHackComponent>();
	UPartnerEMPComponent* EMPComponent = Partner->FindComponentByClass<UPartnerEMPComponent>();
	UPartnerSupportComponent* SupportComponent = Partner->FindComponentByClass<UPartnerSupportComponent>();
	if (!TestNotNull(TEXT("Partner owns a Hack component"), HackComponent)
		|| !TestNotNull(TEXT("Partner owns an EMP component"), EMPComponent)
		|| !TestNotNull(TEXT("Partner owns a Support component"), SupportComponent))
	{
		return false;
	}
	HackComponent->RefreshCharacterRefsFromPlayerState();
	EMPComponent->RefreshCharacterRefsFromPlayerState();
	SupportComponent->RefreshCharacterRefsFromPlayerState();
	HackComponent->TryHack();
	EMPComponent->TryEMP();
	SupportComponent->TryScan_Server();
	TestTrue(TEXT("Hack interaction starts before Reboot"), HackComponent->IsHackInteractionActive());
	TestTrue(TEXT("EMP interaction starts before Reboot"), EMPComponent->IsEMPInteractionActive());
	TestTrue(TEXT("Scan starts before Reboot"), ReadBoolProperty(Partner, TEXT("bScanning")));

	const float LethalDamage = ApplyDamageRequest(
		Partner,
		75.0f,
		TaggedDamageEvent,
		nullptr,
		Partner);
	TestEqual(TEXT("Lethal Partner damage request reports applied GAS damage"), LethalDamage, 75.0f);
	TestEqual(TEXT("Lethal Partner damage request clamps Health to zero"), Partner->GetVitalAttributeSet()->GetHealth(), 0.0f);
	TestTrue(TEXT("Lethal Partner damage request enters Reboot"), VitalityComponent->IsRebooting());
	TestFalse(TEXT("Reboot tag blocks new Partner input"), Partner->CanAcceptInput());
	TestFalse(TEXT("Reboot cancels an active Hack interaction"), HackComponent->IsHackInteractionActive());
	TestFalse(TEXT("Reboot cancels an active EMP interaction"), EMPComponent->IsEMPInteractionActive());
	TestFalse(TEXT("Reboot cancels an active Scan"), ReadBoolProperty(Partner, TEXT("bScanning")));

	HackComponent->TryHack();
	EMPComponent->TryEMP();
	SupportComponent->TryScan_Server();
	TestFalse(TEXT("Reboot rejects a new Hack interaction"), HackComponent->IsHackInteractionActive());
	TestFalse(TEXT("Reboot rejects a new EMP interaction"), EMPComponent->IsEMPInteractionActive());
	TestFalse(TEXT("Reboot rejects a new Scan"), ReadBoolProperty(Partner, TEXT("bScanning")));
	HackComponent->CancelForReboot();
	EMPComponent->CancelForReboot();
	SupportComponent->CancelForReboot();
	TestFalse(TEXT("Reboot cleanup remains allowed for Hack"), HackComponent->IsHackInteractionActive());
	TestFalse(TEXT("Reboot cleanup remains allowed for EMP"), EMPComponent->IsEMPInteractionActive());
	TestFalse(TEXT("Reboot cleanup remains allowed for Scan"), ReadBoolProperty(Partner, TEXT("bScanning")));

	FGameplayTagContainer OwnedTags = Partner->GetOwnedGameplayTagsForQuery();
	TestTrue(
		TEXT("Partner query tags include ASC Reboot tag"),
		OwnedTags.HasTagExact(OutlierGameplayTags::State::Rebooting()));

	const float RejectedDamage = ApplyDamageRequest(
		Partner,
		10.0f,
		TaggedDamageEvent,
		nullptr,
		Partner);
	TestEqual(TEXT("Partner damage request reports zero when GAS immunity rejects damage"), RejectedDamage, 0.0f);
	TestEqual(TEXT("Rejected Partner damage leaves Health unchanged"), Partner->GetVitalAttributeSet()->GetHealth(), 0.0f);

	TestTrue(TEXT("Explicit Reboot removal completes Partner recovery"), VitalityComponent->RemoveRebootEffect());
	TestTrue(TEXT("Recovered Partner accepts input again"), Partner->CanAcceptInput());
	TestEqual(TEXT("Recovered Partner restores Health to MaxHealth"), Partner->GetVitalAttributeSet()->GetHealth(), 100.0f);

	Partner->SetEnemyPossessionProtection(true);
	TestEqual(
		TEXT("Possession protection grants one damage immunity tag"),
		AbilitySystem->GetGameplayTagCount(OutlierGameplayTags::State::DamageImmune()),
		1);
	const float ProtectedDamage = ApplyDamageRequest(
		Partner,
		10.0f,
		TaggedDamageEvent,
		nullptr,
		Partner);
	TestEqual(TEXT("Possession protection makes damage request report zero"), ProtectedDamage, 0.0f);
	TestEqual(TEXT("Possession protection leaves Health unchanged"), Partner->GetVitalAttributeSet()->GetHealth(), 100.0f);
	Partner->SetEnemyPossessionProtection(false);
	TestEqual(
		TEXT("Possession protection removal clears its damage immunity tag"),
		AbilitySystem->GetGameplayTagCount(OutlierGameplayTags::State::DamageImmune()),
		0);

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	FActorSpawnParameters ShooterSpawnParameters;
	ShooterSpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = ShooterClass
		? World->SpawnActor<AShooterCharacter>(ShooterClass, FTransform::Identity, ShooterSpawnParameters)
		: nullptr;
	AOutlierPlayerState* ShooterState = World->SpawnActor<AOutlierPlayerState>();
	if (!TestNotNull(TEXT("Partner pre-suit damage fixture spawns its Shooter"), Shooter)
		|| !TestNotNull(TEXT("Partner pre-suit damage fixture spawns Shooter state"), ShooterState))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	if (!Shooter->HasActorBegunPlay()) Shooter->DispatchBeginPlay();
	Shooter->SetPlayerState(ShooterState);
	ShooterState->SetShooterCharacter(Shooter);
	PartnerState->SetShooterCharacter(Shooter);
	Partner->SetShooterCharacter(Shooter);
	Shooter->SetPartnerCharacter(Partner);
	UOutlierAbilitySystemComponent* ShooterASC = Shooter->GetOutlierAbilitySystemComponent();
	ShooterASC->InitializeForPawn(Shooter);

	FOutlierDamageRequest RangedDamage;
	RangedDamage.DamageTag = OutlierGameplayTags::Damage::Ranged();
	TestEqual(TEXT("Acquired-suit ranged damage still follows ordinary damage"),
		ApplyDamageRequest(Partner, 100.0f, RangedDamage, nullptr, Partner), 100.0f);
	TestTrue(TEXT("Acquired-suit lethal shot keeps Partner Reboot"), VitalityComponent->IsRebooting());
	TestFalse(TEXT("Acquired-suit Partner shot does not kill its Shooter"), Shooter->IsDead());
	TestTrue(TEXT("Acquired-suit shot Reboot can complete normally"), VitalityComponent->RemoveRebootEffect());

	PartnerState->SetAcquiredSuit(false);
	ShooterState->SetAcquiredSuit(true);
	TestEqual(TEXT("Partner uses its paired Shooter acquired-suit state"),
		ApplyDamageRequest(Partner, 1.0f, RangedDamage, nullptr, Partner), 1.0f);
	TestFalse(TEXT("Paired acquired suit prevents pre-suit death policy"), Shooter->IsDead());
	ShooterState->SetAcquiredSuit(false);
	TestEqual(TEXT("Zero pre-suit shot is rejected"),
		ApplyDamageRequest(Partner, 0.0f, RangedDamage, nullptr, Partner), 0.0f);
	Partner->SetCanBeDamaged(false);
	TestEqual(TEXT("Actor damage gate rejects pre-suit shot"),
		ApplyDamageRequest(Partner, 1.0f, RangedDamage, nullptr, Partner), 0.0f);
	Partner->SetCanBeDamaged(true);
	const FActiveGameplayEffectHandle PreSuitImmunity = AbilitySystem->ApplyDamageImmuneStateToSelf();
	TestTrue(TEXT("Pre-suit damage immunity applies"), PreSuitImmunity.IsValid());
	TestEqual(TEXT("GAS immunity rejects pre-suit shot"),
		ApplyDamageRequest(Partner, 1.0f, RangedDamage, nullptr, Partner), 0.0f);
	TestFalse(TEXT("Rejected shots do not enter the paired death path"), Shooter->IsDead());
	TestFalse(TEXT("Rejected shots do not start Reboot"), VitalityComponent->IsRebooting());
	AbilitySystem->RemoveActiveGameplayEffect(PreSuitImmunity);

	for (const FGameplayTag& DamageTag : { OutlierGameplayTags::Damage::Melee(),
		OutlierGameplayTags::Damage::Explosion(), OutlierGameplayTags::Damage::Environment() })
	{
		FOutlierDamageRequest OtherDamage;
		OtherDamage.DamageTag = DamageTag;
		TestEqual(TEXT("Non-ranged pre-suit damage remains ordinary damage"),
			ApplyDamageRequest(Partner, 1.0f, OtherDamage, nullptr, Partner), 1.0f);
		TestFalse(TEXT("Non-ranged pre-suit damage does not kill its Shooter"), Shooter->IsDead());
	}
	TestTrue(TEXT("Pre-suit fixture restores health before first shot"), AbilitySystem->RestoreHealthToMax());
	TestEqual(TEXT("One non-lethal pre-suit shot is accepted"),
		ApplyDamageRequest(Partner, 1.0f, RangedDamage, nullptr, Partner), 1.0f);
	TestEqual(TEXT("Non-lethal pre-suit shot reduces Partner health"),
		Partner->GetVitalAttributeSet()->GetHealth(), 99.0f);
	TestFalse(TEXT("Non-lethal pre-suit shot does not kill its Shooter"), Shooter->IsDead());
	TestFalse(TEXT("Pre-suit shot does not start Reboot"), VitalityComponent->IsRebooting());
	TestEqual(TEXT("Repeated pre-suit shots accumulate ordinary damage"),
		ApplyDamageRequest(Partner, 49.0f, RangedDamage, nullptr, Partner), 49.0f);
	TestEqual(TEXT("Second pre-suit shot leaves remaining HP"), Partner->GetVitalAttributeSet()->GetHealth(), 50.0f);
	TestFalse(TEXT("Second non-lethal shot still keeps its Shooter alive"), Shooter->IsDead());
	TestEqual(TEXT("Final pre-suit shot exhausts remaining HP"),
		ApplyDamageRequest(Partner, 50.0f, RangedDamage, nullptr, Partner), 50.0f);
	TestEqual(TEXT("Pre-suit lethal shot leaves zero HP"), Partner->GetVitalAttributeSet()->GetHealth(), 0.0f);
	TestTrue(TEXT("Only depleted pre-suit HP enters paired death"), Shooter->IsDead());
	TestFalse(TEXT("Pre-suit HP depletion does not start Reboot"), VitalityComponent->IsRebooting());
	TestEqual(TEXT("Repeated pre-suit shot is rejected after paired death"),
		ApplyDamageRequest(Partner, 1.0f, RangedDamage, nullptr, Partner), 0.0f);
	TestEqual(TEXT("Repeated pre-suit shot does not apply more Partner damage"),
		Partner->GetVitalAttributeSet()->GetHealth(), 0.0f);
	TestEqual(TEXT("Repeated pre-suit shot does not duplicate the Shooter Dead effect"),
		ShooterASC->GetGameplayTagCount(OutlierGameplayTags::State::Dead()), 1);

	// 같은 피해 경계에서 치명 사격의 동기 콜백도 Reboot를 만들지 않는지 확인한다.
	FGameplayTagContainer DeadTags;
	DeadTags.AddTag(OutlierGameplayTags::State::Dead());
	ShooterASC->RemoveActiveEffectsWithGrantedTags(DeadTags);
	TestFalse(TEXT("Lethal-shot fixture clears the preceding Shooter death"), Shooter->IsDead());
	TestTrue(TEXT("Lethal-shot fixture restores Partner HP"), AbilitySystem->RestoreHealthToMax());
	TestEqual(TEXT("Lethal pre-suit shot is accepted"),
		ApplyDamageRequest(Partner, 200.0f, RangedDamage, nullptr, Partner), 200.0f);
	TestEqual(TEXT("Lethal pre-suit shot exhausts Partner health"), Partner->GetVitalAttributeSet()->GetHealth(), 0.0f);
	TestFalse(TEXT("Lethal pre-suit shot bypasses the synchronous Reboot callback"), VitalityComponent->IsRebooting());
	TestTrue(TEXT("Lethal pre-suit shot enters the same paired death path"), Shooter->IsDead());
	ShooterASC->RemoveActiveEffectsWithGrantedTags(DeadTags);
	TestTrue(TEXT("Lethal pre-suit shot fixture restores Partner health"), AbilitySystem->RestoreHealthToMax());
	FOutlierDamageRequest MeleeDamage;
	MeleeDamage.DamageTag = OutlierGameplayTags::Damage::Melee();
	TestEqual(TEXT("Later non-ranged lethal damage still applies"),
		ApplyDamageRequest(Partner, 100.0f, MeleeDamage, nullptr, Partner), 100.0f);
	TestFalse(TEXT("Pre-suit melee HP depletion also suppresses Reboot"), VitalityComponent->IsRebooting());
	TestTrue(TEXT("Pre-suit melee HP depletion enters paired GameOver"), Shooter->IsDead());

	Controller->UnPossess();
	Controller->Destroy(true);
	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasPartnerDataTableValidationTest,
	"Outlier.GAS.Partner.DataTableValidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasPartnerDataTableValidationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UDataTable* VitalityTable = NewObject<UDataTable>();
	VitalityTable->RowStruct = FOutlierVitalityDataRow::StaticStruct();
	FOutlierVitalityDataRow VitalityRow;
	VitalityRow.MaxHealth = 160.0f;
	VitalityTable->AddRow(TEXT("Partner"), VitalityRow);

	UDataTable* SurvivalTable = NewObject<UDataTable>();
	SurvivalTable->RowStruct = FPartnerSurvivalDataRow::StaticStruct();
	FPartnerSurvivalDataRow SurvivalRow;
	SurvivalRow.RebootTime = 4.0f;
	SurvivalTable->AddRow(TEXT("Default"), SurvivalRow);

	const FDataTableRowHandle ValidVitalityHandle = MakeDataTableRowHandle(VitalityTable, TEXT("Partner"));
	const FDataTableRowHandle ValidSurvivalHandle = MakeDataTableRowHandle(SurvivalTable, TEXT("Default"));
	float MaxHealth = 0.0f;
	float RebootTime = 0.0f;
	FString Error;
	TestTrue(
		TEXT("Valid transient Partner rows resolve"),
		UPartnerVitalityComponent::ValidateDataTableRows(
			ValidVitalityHandle,
			ValidSurvivalHandle,
			MaxHealth,
			RebootTime,
			Error));
	TestEqual(TEXT("Validated MaxHealth comes from the selected row"), MaxHealth, 160.0f);
	TestEqual(TEXT("Validated RebootTime comes from the selected row"), RebootTime, 4.0f);

	auto TestInvalidRows = [this](
		const TCHAR* What,
		const FDataTableRowHandle& VitalityHandle,
		const FDataTableRowHandle& SurvivalHandle)
	{
		float InvalidMaxHealth = 0.0f;
		float InvalidRebootTime = 0.0f;
		FString ValidationError;
		TestFalse(
			What,
			UPartnerVitalityComponent::ValidateDataTableRows(
				VitalityHandle,
				SurvivalHandle,
				InvalidMaxHealth,
				InvalidRebootTime,
				ValidationError));
		TestFalse(TEXT("Invalid configuration reports a precise error"), ValidationError.IsEmpty());
	};

	TestInvalidRows(
		TEXT("Missing vitality table is rejected"),
		FDataTableRowHandle{},
		ValidSurvivalHandle);
	TestInvalidRows(
		TEXT("Missing vitality row is rejected"),
		MakeDataTableRowHandle(VitalityTable, TEXT("Missing")),
		ValidSurvivalHandle);
	TestInvalidRows(
		TEXT("Wrong vitality row type is rejected"),
		MakeDataTableRowHandle(SurvivalTable, TEXT("Default")),
		ValidSurvivalHandle);

	VitalityRow.MaxHealth = 0.0f;
	VitalityTable->AddRow(TEXT("Invalid"), VitalityRow);
	TestInvalidRows(
		TEXT("Non-positive MaxHealth is rejected"),
		MakeDataTableRowHandle(VitalityTable, TEXT("Invalid")),
		ValidSurvivalHandle);

	TestInvalidRows(
		TEXT("Missing survival table is rejected"),
		ValidVitalityHandle,
		FDataTableRowHandle{});
	TestInvalidRows(
		TEXT("Missing survival row is rejected"),
		ValidVitalityHandle,
		MakeDataTableRowHandle(SurvivalTable, TEXT("Missing")));
	TestInvalidRows(
		TEXT("Wrong survival row type is rejected"),
		ValidVitalityHandle,
		MakeDataTableRowHandle(VitalityTable, TEXT("Partner")));

	SurvivalRow.RebootTime = 0.0f;
	SurvivalTable->AddRow(TEXT("Invalid"), SurvivalRow);
	TestInvalidRows(
		TEXT("Non-positive RebootTime is rejected"),
		ValidVitalityHandle,
		MakeDataTableRowHandle(SurvivalTable, TEXT("Invalid")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasPartnerDataTableInitializationTest,
	"Outlier.GAS.Partner.DataTableInitialization",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasPartnerDataTableInitializationTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UDataTable* VitalityTable = NewObject<UDataTable>();
	VitalityTable->RowStruct = FOutlierVitalityDataRow::StaticStruct();
	FOutlierVitalityDataRow VitalityRow;
	VitalityRow.MaxHealth = 160.0f;
	VitalityTable->AddRow(TEXT("Partner"), VitalityRow);

	UDataTable* SurvivalTable = NewObject<UDataTable>();
	SurvivalTable->RowStruct = FPartnerSurvivalDataRow::StaticStruct();
	FPartnerSurvivalDataRow SurvivalRow;
	SurvivalRow.RebootTime = 4.0f;
	SurvivalTable->AddRow(TEXT("Default"), SurvivalRow);

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Partner initialization world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.bDeferConstruction = true;
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(),
		FTransform::Identity,
		SpawnParameters);
	if (!TestNotNull(TEXT("Deferred native Partner spawns without BP defaults"), Partner))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	Partner->GetOutlierAbilitySystemComponent()->AddAttributeSetSubobject(
		const_cast<UOutlierVitalAttributeSet*>(Partner->GetVitalAttributeSet()));
	Partner->GetOutlierAbilitySystemComponent()->InitializeForPawn(Partner);
	UPartnerVitalityComponent* VitalityComponent = Partner->GetPartnerVitalityComponent();
	TestNotNull(TEXT("Partner owns a native vitality component"), VitalityComponent);
	TestTrue(
		TEXT("Authority initializes Partner vitality from transient rows"),
		VitalityComponent->InitializeFromDataTables(
			MakeDataTableRowHandle(VitalityTable, TEXT("Partner")),
			MakeDataTableRowHandle(SurvivalTable, TEXT("Default"))));
	TestTrue(TEXT("Component records successful initialization"), VitalityComponent->IsInitialized());
	TestEqual(TEXT("GAS MaxHealth comes from the vitality row"), Partner->GetVitalAttributeSet()->GetMaxHealth(), 160.0f);
	TestEqual(TEXT("GAS Health starts at configured MaxHealth"), Partner->GetVitalAttributeSet()->GetHealth(), 160.0f);
	TestEqual(TEXT("Configured RebootTime comes from the survival row"), VitalityComponent->GetConfiguredRebootTime(), 4.0f);

	Partner->GetOutlierAbilitySystemComponent()->SetNumericAttributeBase(
		UOutlierVitalAttributeSet::GetHealthAttribute(),
		90.0f);
	TestTrue(
		TEXT("Repeated successful initialization is an idempotent success"),
		VitalityComponent->InitializeFromDataTables(
			MakeDataTableRowHandle(VitalityTable, TEXT("Partner")),
			MakeDataTableRowHandle(SurvivalTable, TEXT("Default"))));
	TestEqual(TEXT("Repeated initialization does not reset current Health"), Partner->GetVitalAttributeSet()->GetHealth(), 90.0f);

	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierEnemyTargetRulesTest,
	"Outlier.GAS.Enemy.TargetRules",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierEnemyTargetRulesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	TestTrue(TEXT("Null target is unavailable"), OutlierEnemyTargetRules::IsUnavailable(nullptr));

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Enemy target rules world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Enemy target rules world creates an authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	AActor* PlainActor = World->SpawnActor<AActor>();
	TestNotNull(TEXT("Plain Actor spawns for target rules"), PlainActor);
	TestFalse(
		TEXT("Valid non-provider target remains available"),
		OutlierEnemyTargetRules::IsUnavailable(PlainActor));

	UDataTable* VitalityTable = NewObject<UDataTable>();
	VitalityTable->RowStruct = FOutlierVitalityDataRow::StaticStruct();
	FOutlierVitalityDataRow VitalityRow;
	VitalityRow.MaxHealth = 100.0f;
	VitalityTable->AddRow(TEXT("Partner"), VitalityRow);

	UDataTable* SurvivalTable = NewObject<UDataTable>();
	SurvivalTable->RowStruct = FPartnerSurvivalDataRow::StaticStruct();
	FPartnerSurvivalDataRow SurvivalRow;
	SurvivalRow.RebootTime = 1.0f;
	SurvivalTable->AddRow(TEXT("Default"), SurvivalRow);

	FActorSpawnParameters SpawnParameters;
	SpawnParameters.bDeferConstruction = true;
	APartnerCharacter* Partner = World->SpawnActor<APartnerCharacter>(
		APartnerCharacter::StaticClass(),
		FTransform::Identity,
		SpawnParameters);
	if (!TestNotNull(TEXT("Deferred native Partner spawns for target rules"), Partner))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Partner->GetOutlierAbilitySystemComponent();
	AbilitySystem->AddAttributeSetSubobject(
		const_cast<UOutlierVitalAttributeSet*>(Partner->GetVitalAttributeSet()));
	AbilitySystem->InitializeForPawn(Partner);
	UPartnerVitalityComponent* VitalityComponent = Partner->GetPartnerVitalityComponent();
	if (!TestTrue(
		TEXT("Partner vitality initializes for target rules"),
		VitalityComponent->InitializeFromDataTables(
			MakeDataTableRowHandle(VitalityTable, TEXT("Partner")),
			MakeDataTableRowHandle(SurvivalTable, TEXT("Default")))))
	{
		return false;
	}

	TestFalse(
		TEXT("Initial Partner target remains available"),
		OutlierEnemyTargetRules::IsUnavailable(Partner));

	const FActiveGameplayEffectHandle StealthHandle = AbilitySystem->ApplyTimedGameplayEffectToSelf(
		UOutlierShooterStealthGameplayEffect::StaticClass(), 1.0f, Partner);
	TestTrue(TEXT("Stealth state applies for target rules"), StealthHandle.IsValid());
	TestTrue(
		TEXT("Exact Stealthed tag makes Partner unavailable"),
		OutlierEnemyTargetRules::IsUnavailable(Partner));
	TestTrue(TEXT("Exact Stealthed effect removal succeeds"), AbilitySystem->RemoveActiveEffectFromSelf(StealthHandle));
	TestFalse(
		TEXT("Removing exact Stealthed tag makes Partner available"),
		OutlierEnemyTargetRules::IsUnavailable(Partner));

	const FActiveGameplayEffectHandle RebootHandle = AbilitySystem->ApplyRebootStateToSelf(1.0f);
	TestTrue(TEXT("Reboot state applies for target rules"), RebootHandle.IsValid());
	TestTrue(
		TEXT("Exact Rebooting tag makes Partner unavailable"),
		OutlierEnemyTargetRules::IsUnavailable(Partner));
	TestTrue(TEXT("Exact Rebooting effect removal succeeds"), AbilitySystem->RemoveActiveEffectFromSelf(RebootHandle));
	TestFalse(
		TEXT("Removing exact Rebooting tag makes Partner available"),
		OutlierEnemyTargetRules::IsUnavailable(Partner));

	PlainActor->Destroy(true);
	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasWeaponReuseCooldownTest,
	"Outlier.GAS.Weapon.ReuseCooldown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasWeaponReuseCooldownTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient weapon cooldown world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* WeaponClass = LoadClass<ARangedWeaponBase>(
		nullptr,
		TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"));
	UClass* PartnerWeaponClass = LoadClass<ARangedWeaponBase>(
		nullptr,
		TEXT("/Game/Blueprints/Partner/Weapon/BP_PartnerGun.BP_PartnerGun_C"));
	AShooterCharacter* Shooter = ShooterClass
		? World->SpawnActor<AShooterCharacter>(ShooterClass)
		: nullptr;
	ARangedWeaponBase* FirstWeapon = WeaponClass
		? World->SpawnActor<ARangedWeaponBase>(WeaponClass)
		: nullptr;
	ARangedWeaponBase* SecondWeapon = WeaponClass
		? World->SpawnActor<ARangedWeaponBase>(WeaponClass)
		: nullptr;
	ARangedWeaponBase* PartnerWeapon = PartnerWeaponClass
		? World->SpawnActor<ARangedWeaponBase>(PartnerWeaponClass)
		: nullptr;
	if (!TestNotNull(TEXT("Shooter is spawned"), Shooter)
		|| !TestNotNull(TEXT("First weapon is spawned"), FirstWeapon)
		|| !TestNotNull(TEXT("Second weapon is spawned"), SecondWeapon)
		|| !TestNotNull(TEXT("Partner ranged weapon Blueprint is loadable"), PartnerWeapon))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	if (!Shooter->HasActorBegunPlay())
	{
		Shooter->DispatchBeginPlay();
	}
	if (!FirstWeapon->HasActorBegunPlay())
	{
		FirstWeapon->DispatchBeginPlay();
	}
	if (!SecondWeapon->HasActorBegunPlay())
	{
		SecondWeapon->DispatchBeginPlay();
	}
	if (!PartnerWeapon->HasActorBegunPlay())
	{
		PartnerWeapon->DispatchBeginPlay();
	}
	FirstWeapon->OnEquipped(Shooter);
	SecondWeapon->OnEquipped(Shooter);
	for (const ARangedWeaponBase* Weapon : { FirstWeapon, PartnerWeapon })
	{
		const FWeaponCoreRow* Row = Weapon->WeaponCoreRow.GetRow<FWeaponCoreRow>(TEXT("WeaponCooldownContract"));
		if (TestNotNull(TEXT("The saved weapon resolves its core row"), Row))
		{
			TestTrue(TEXT("The saved weapon initializes as hitscan"), Weapon->GetFireType() == EWeaponFireType::HitScan);
			if (Weapon == FirstWeapon)
			{
				TestTrue(TEXT("The Shooter pistol has a positive stun duration"), Row->StunDurationSeconds > 0.0f);
			}
			TestEqual(TEXT("The weapon reads stun duration from core"), Weapon->StunDurationSeconds, Row->StunDurationSeconds);
			TestEqual(TEXT("The weapon reads reuse cooldown from core"), Weapon->GetReuseCooldown(), Row->ReuseCooldownSeconds);
		}
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Shooter->GetOutlierAbilitySystemComponent();
	TestNotNull(TEXT("Shooter ASC exists"), AbilitySystem);

	const FGameplayTag ReuseCooldownTag = OutlierGameplayTags::Cooldown::Weapon::Reuse();
	const FActiveGameplayEffectHandle CooldownHandle = AbilitySystem->CommitTimedCooldown(
		UOutlierWeaponReuseCooldownGameplayEffect::StaticClass(),
		ReuseCooldownTag,
		0.05f,
		FirstWeapon);
	TestTrue(TEXT("Weapon reuse cooldown applies through a GameplayEffect"), CooldownHandle.IsValid());
	TestTrue(TEXT("The source weapon is on cooldown"), FirstWeapon->IsOnReuseCooldown());
	TestFalse(TEXT("A different weapon is not blocked by the source weapon cooldown"), SecondWeapon->IsOnReuseCooldown());
	TestTrue(
		TEXT("Remaining time comes from the active GameplayEffect"),
		FMath::IsNearlyEqual(FirstWeapon->GetReuseCooldownRemaining(), 0.05f, 0.02f));
	TestTrue(TEXT("The shared cooldown tag is present on the owner ASC"), AbilitySystem->HasMatchingGameplayTag(ReuseCooldownTag));
	const FActiveGameplayEffectHandle SecondCooldownHandle = AbilitySystem->CommitTimedCooldown(
		UOutlierWeaponReuseCooldownGameplayEffect::StaticClass(),
		ReuseCooldownTag,
		5.0f,
		SecondWeapon);
	TestTrue(TEXT("A second weapon can own an independent cooldown"), SecondCooldownHandle.IsValid());
	TestTrue(TEXT("The second weapon now reports its own cooldown"), SecondWeapon->IsOnReuseCooldown());
	Shooter->EquipWeapon(SecondWeapon);
	for (int32 TickIndex = 0; TickIndex < 4; ++TickIndex)
	{
		World->Tick(LEVELTICK_All, 0.05f);
		++GFrameCounter;
	}
	TestFalse(TEXT("The first weapon cooldown elapses while another weapon is equipped"), FirstWeapon->IsOnReuseCooldown());
	TestTrue(TEXT("The equipped second weapon cooldown remains independent"), SecondWeapon->IsOnReuseCooldown());
	TestTrue(TEXT("The shared tag remains while another weapon effect exists"), AbilitySystem->HasMatchingGameplayTag(ReuseCooldownTag));
	TestTrue(TEXT("Removing the second cooldown succeeds"), AbilitySystem->RemoveActiveEffectFromSelf(SecondCooldownHandle));
	TestFalse(TEXT("The shared tag clears after the final weapon cooldown"), AbilitySystem->HasMatchingGameplayTag(ReuseCooldownTag));

	SecondWeapon->ReuseCooldown = 0.1f;
	SecondWeapon->AttackInterval = 1.0f;
	SecondWeapon->LastAttackMuzzleShotCount = 2;
	SecondWeapon->StartAttackCooldown();
	TestFalse(TEXT("A reuse weapon does not start an RPM cooldown"), SecondWeapon->bAttackOnCooldown);
	TestEqual(TEXT("Automatic fire uses reuse time without an RPM or muzzle-count multiplier"),
		SecondWeapon->GetAutomaticFireInterval(), 0.1f);
	SecondWeapon->StartReuseCooldown();
	TestFalse(TEXT("A reuse weapon cannot fire during its GAS cooldown"), SecondWeapon->CanAttack());
	for (int32 TickIndex = 0; TickIndex < 4; ++TickIndex)
	{
		World->Tick(LEVELTICK_All, 0.05f);
		++GFrameCounter;
	}
	TestTrue(TEXT("The weapon can fire after reuse expires, before the longer RPM interval"), SecondWeapon->CanAttack());

	SecondWeapon->ReuseCooldown = 0.0f;
	SecondWeapon->StartAttackCooldown();
	TestTrue(TEXT("A weapon without reuse still starts its RPM cooldown"), SecondWeapon->bAttackOnCooldown);
	TestEqual(TEXT("Automatic fire without reuse still uses RPM and muzzle count"),
		SecondWeapon->GetAutomaticFireInterval(), 2.0f);
	SecondWeapon->StopAttack();

	FirstWeapon->Destroy(true);
	SecondWeapon->Destroy(true);
	Shooter->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasFoundationTopologyTest,
	"Outlier.GAS.Foundation.Topology",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasFoundationTopologyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const AShooterCharacter* Shooter = GetDefault<AShooterCharacter>();
	const APartnerCharacter* Partner = GetDefault<APartnerCharacter>();
	const AEnemyBase* Enemy = GetDefault<AEnemyBase>();
	const AAutoTurret* Turret = GetDefault<AAutoTurret>();

#if WITH_EDITOR
	TestFalse(
		TEXT("Native ASC cannot be added again through Blueprint Add Component"),
		UOutlierAbilitySystemComponent::StaticClass()->HasMetaData(TEXT("BlueprintSpawnableComponent")));
#endif

	TestNotNull(TEXT("Shooter has one inherited ASC"), Shooter->GetOutlierAbilitySystemComponent());
	TestNotNull(TEXT("Shooter has the common Vital set"), Shooter->GetVitalAttributeSet());
	TestNotNull(TEXT("Shooter has the optional Shield set"), Shooter->GetShieldAttributeSet());
	TestEqual(
		TEXT("Shooter ASC uses fixed Mixed replication"),
		Shooter->GetOutlierAbilitySystemComponent()->GetConfiguredReplicationMode(),
		EGameplayEffectReplicationMode::Mixed);

	TestNotNull(TEXT("Partner has one inherited ASC"), Partner->GetOutlierAbilitySystemComponent());
	TestNotNull(TEXT("Partner has the common Vital set"), Partner->GetVitalAttributeSet());
	TestEqual(
		TEXT("Partner ASC uses fixed Mixed replication"),
		Partner->GetOutlierAbilitySystemComponent()->GetConfiguredReplicationMode(),
		EGameplayEffectReplicationMode::Mixed);

	TestNotNull(TEXT("Enemy has one inherited ASC"), Enemy->GetOutlierAbilitySystemComponent());
	TestNotNull(TEXT("Enemy has the common Vital set"), Enemy->GetVitalAttributeSet());
	TestEqual(
		TEXT("Possession-capable Enemy ASC uses fixed Mixed replication"),
		Enemy->GetOutlierAbilitySystemComponent()->GetConfiguredReplicationMode(),
		EGameplayEffectReplicationMode::Mixed);

	TestEqual(
		TEXT("Never-possessable AutoTurret ASC uses fixed Minimal replication"),
		Turret->GetOutlierAbilitySystemComponent()->GetConfiguredReplicationMode(),
		EGameplayEffectReplicationMode::Minimal);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasFoundationAttributeDefaultsTest,
	"Outlier.GAS.Foundation.AttributeDefaults",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasFoundationAttributeDefaultsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FOutlierVitalityDataRow VitalityRow;
	const UOutlierVitalAttributeSet* Vital = GetDefault<UOutlierVitalAttributeSet>();
	const UOutlierShieldAttributeSet* Shield = GetDefault<UOutlierShieldAttributeSet>();

	TestEqual(TEXT("Vitality row default MaxHealth"), VitalityRow.MaxHealth, 100.0f);
	TestEqual(TEXT("Vital Health starts at the foundation default"), Vital->GetHealth(), 100.0f);
	TestEqual(TEXT("Vital MaxHealth starts at the foundation default"), Vital->GetMaxHealth(), 100.0f);
	TestEqual(TEXT("IncomingDamage is a zeroed meta attribute"), Vital->GetIncomingDamage(), 0.0f);
	TestEqual(TEXT("Shield starts at the foundation default"), Shield->GetShield(), 100.0f);
	TestEqual(TEXT("MaxShield starts at the foundation default"), Shield->GetMaxShield(), 100.0f);
	TestEqual(TEXT("PartnerShield starts empty"), Shield->GetPartnerShield(), 0.0f);
	TestEqual(TEXT("MaxPartnerShield starts empty"), Shield->GetMaxPartnerShield(), 0.0f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasFoundationVitalityPrimitiveTest,
	"Outlier.GAS.Foundation.VitalityPrimitives",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasFoundationVitalityPrimitiveTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	TestTrue(TEXT("Health data tag is registered"), OutlierGameplayTags::Data::Health().IsValid());
	TestTrue(TEXT("MaxHealth data tag is registered"), OutlierGameplayTags::Data::MaxHealth().IsValid());
	TestTrue(TEXT("Rebooting state tag is registered"), OutlierGameplayTags::State::Rebooting().IsValid());
	TestTrue(TEXT("DamageImmune state tag is registered"), OutlierGameplayTags::State::DamageImmune().IsValid());
	TestTrue(TEXT("BulletReflecting state tag is registered"), OutlierGameplayTags::State::BulletReflecting().IsValid());
	TestTrue(TEXT("WeaponOvercharged state tag is registered"), OutlierGameplayTags::State::WeaponOvercharged().IsValid());
	TestTrue(TEXT("Buff effect tag is registered"), OutlierGameplayTags::Effect::Buff().IsValid());
	TestTrue(TEXT("Debuff effect tag is registered"), OutlierGameplayTags::Effect::Debuff().IsValid());

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient vitality primitive world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass
		? World->SpawnActor<AShooterCharacter>(ShooterClass)
		: nullptr;
	if (!TestNotNull(TEXT("Shooter spawns for vitality primitive test"), Shooter))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	if (!Shooter->HasActorBegunPlay())
	{
		Shooter->DispatchBeginPlay();
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Shooter->GetOutlierAbilitySystemComponent();
	AbilitySystem->InitializeForPawn(Shooter);

	AbilitySystem->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 1.0f);
	TArray<FOutlierVitalityPresentationUpdate> PresentationUpdates;
	const FDelegateHandle PresentationHandle = AbilitySystem->OnVitalityPresentationChanged.AddLambda(
		[&PresentationUpdates](const FOutlierVitalityPresentationUpdate& Update) { PresentationUpdates.Add(Update); });
	int32 DamageSignals = 0;
	const FDelegateHandle DamageHandle = AbilitySystem->OnDamageApplied.AddLambda([&DamageSignals]() { ++DamageSignals; });
	TestTrue(TEXT("Initialize vitality GameplayEffect applies"), AbilitySystem->InitializeVitalityToSelf(175.0f));
	TestEqual(TEXT("Initializing vitality is not a damage signal"), DamageSignals, 0);
	TestEqual(TEXT("Vitality initialization publishes one final health update"), PresentationUpdates.Num(), 1);
	if (!PresentationUpdates.IsEmpty())
	{
		TestEqual(TEXT("Initialization uses immediate presentation"), PresentationUpdates.Last().Policy, EOutlierVitalityUpdatePolicy::Immediate);
		TestEqual(TEXT("Initialization publishes final health"), PresentationUpdates.Last().Current, 175.0f);
	}

	TestEqual(TEXT("Initialize sets MaxHealth"), Shooter->GetVitalAttributeSet()->GetMaxHealth(), 175.0f);
	TestEqual(TEXT("Initialize sets Health"), Shooter->GetVitalAttributeSet()->GetHealth(), 175.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 0.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(), 0.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(), 0.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 0.0f);

	TestTrue(
		TEXT("Damage can reduce initialized health"),
		AbilitySystem->ApplyDamageToSelf(40.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	TestEqual(TEXT("Damage changed Health before restore"), Shooter->GetVitalAttributeSet()->GetHealth(), 135.0f);
	TestEqual(TEXT("Health damage emits one damage signal"), DamageSignals, 1);
	if (TestTrue(TEXT("Damage produces presentation data"), !PresentationUpdates.IsEmpty()))
		TestEqual(TEXT("Ordinary damage remains animated"), PresentationUpdates.Last().Policy, EOutlierVitalityUpdatePolicy::Animated);


	TestTrue(TEXT("Restore Health to Max GameplayEffect applies"), AbilitySystem->RestoreHealthToMax());
	TestEqual(TEXT("Restore sets Health back to MaxHealth"), Shooter->GetVitalAttributeSet()->GetHealth(), 175.0f);
	TestEqual(TEXT("Restoring health is not a damage signal"), DamageSignals, 1);
	if (TestTrue(TEXT("Restoration produces presentation data"), !PresentationUpdates.IsEmpty()))
		TestEqual(TEXT("Restoration uses immediate presentation"), PresentationUpdates.Last().Policy, EOutlierVitalityUpdatePolicy::Immediate);

	AOutlierPlayerState* AcquiredSuitState = World->SpawnActor<AOutlierPlayerState>();
	Shooter->SetPlayerState(AcquiredSuitState);
	AcquiredSuitState->SetAcquiredSuit(true);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 100.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(), 100.0f);
	PresentationUpdates.Reset();
	AbilitySystem->ApplyShieldDeltaToSelf(-10.0f, EOutlierVitalityUpdatePolicy::Immediate);
	TestEqual(TEXT("Non-damage shield consumption emits no signal"), DamageSignals, 1);
	AbilitySystem->ApplyDamageToSelf(5.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon());
	TestEqual(TEXT("Damage absorbed by the base shield emits a signal"), DamageSignals, 2);
	TestEqual(TEXT("Consumption and damage keep separate updates within one frame"), PresentationUpdates.Num(), 2);
	if (PresentationUpdates.Num() == 2)
	{
		TestEqual(TEXT("Consumption is immediate"), PresentationUpdates[0].Policy, EOutlierVitalityUpdatePolicy::Immediate);
		TestEqual(TEXT("Consumption carries its final shield"), PresentationUpdates[0].Current, 90.0f);
		TestEqual(TEXT("Following real hit remains animated"), PresentationUpdates[1].Policy, EOutlierVitalityUpdatePolicy::Animated);
		TestEqual(TEXT("Hit carries its final shield"), PresentationUpdates[1].Current, 85.0f);
	}
	AbilitySystem->OnVitalityPresentationChanged.Remove(PresentationHandle);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 0.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(), 20.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 20.0f);
	AbilitySystem->ApplyDamageToSelf(5.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon());
	TestEqual(TEXT("Damage absorbed by the Partner shield emits a signal"), DamageSignals, 3);
	TestEqual(TEXT("The Partner shield absorbed the full hit"), Shooter->GetVitalAttributeSet()->GetHealth(), 175.0f);
	AbilitySystem->ApplyPartnerShieldDeltaToSelf(-15.0f, -20.0f, EOutlierVitalityUpdatePolicy::Immediate);
	TestEqual(TEXT("Clearing the Partner shield emits no damage signal"), DamageSignals, 3);


	const FActiveGameplayEffectHandle RebootHandle = AbilitySystem->ApplyRebootStateToSelf(2.5f);
	TestTrue(TEXT("Reboot state GameplayEffect applies"), RebootHandle.IsValid());
	TestTrue(
		TEXT("Reboot grants rebooting tag"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Rebooting()));
	TestTrue(
		TEXT("Reboot grants damage immunity tag"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	float RebootStartTime = 0.0f;
	float RebootDuration = 0.0f;
	AbilitySystem->GetGameplayEffectStartTimeAndDuration(
		RebootHandle,
		RebootStartTime,
		RebootDuration);
	TestEqual(TEXT("Reboot duration comes from the outgoing spec"), RebootDuration, 2.5f);
	TestTrue(TEXT("Reboot effect can be removed by handle"), AbilitySystem->RemoveActiveEffectFromSelf(RebootHandle));

	const FActiveGameplayEffectHandle ImmuneHandle = AbilitySystem->ApplyDamageImmuneStateToSelf();
	TestTrue(TEXT("Damage-immune GameplayEffect applies"), ImmuneHandle.IsValid());
	TestTrue(
		TEXT("DamageImmune tag blocks incoming damage"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(
		TEXT("Damage is rejected while damage immunity is active"),
		AbilitySystem->ApplyDamageToSelf(10.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	TestEqual(TEXT("Rejected damage leaves Health unchanged"), Shooter->GetVitalAttributeSet()->GetHealth(), 175.0f);
	TestEqual(TEXT("Immunity emits no damage signal"), DamageSignals, 3);
	TestTrue(TEXT("Damage-immune effect can be removed by handle"), AbilitySystem->RemoveActiveEffectFromSelf(ImmuneHandle));
	AbilitySystem->OnDamageApplied.Remove(DamageHandle);

	Shooter->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasFoundationAttributeMaxClampTest,
	"Outlier.GAS.Foundation.AttributeMaxClamp",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasFoundationAttributeMaxClampTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient GAS test world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass
		? World->SpawnActor<AShooterCharacter>(ShooterClass)
		: nullptr;
	if (!TestNotNull(TEXT("Shooter spawns in the transient GAS test world"), Shooter))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	Shooter->GetOutlierAbilitySystemComponent()->InitializeForPawn(Shooter);
	UOutlierVitalAttributeSet* Vital = const_cast<UOutlierVitalAttributeSet*>(Shooter->GetVitalAttributeSet());
	UOutlierShieldAttributeSet* Shield = const_cast<UOutlierShieldAttributeSet*>(Shooter->GetShieldAttributeSet());

	Vital->SetMaxHealth(40.0f);
	TestEqual(TEXT("Reducing MaxHealth clamps Health"), Vital->GetHealth(), 40.0f);
	Vital->SetMaxHealth(100.0f);
	Vital->SetHealth(100.0f);

	Shield->SetMaxShield(25.0f);
	TestEqual(TEXT("Reducing MaxShield clamps Shield"), Shield->GetShield(), 25.0f);
	Shield->SetMaxShield(100.0f);
	Shield->SetShield(100.0f);

	Shield->SetMaxPartnerShield(50.0f);
	Shield->SetPartnerShield(50.0f);
	Shield->SetMaxPartnerShield(10.0f);
	TestEqual(
		TEXT("Reducing MaxPartnerShield clamps PartnerShield"),
		Shield->GetPartnerShield(),
		10.0f);
	Shield->SetPartnerShield(0.0f);
	Shield->SetMaxPartnerShield(0.0f);

	Shooter->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasEnemyAttributeAuthorityBoundaryTest,
	"Outlier.GAS.Enemy.AttributeAuthorityBoundary",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasEnemyAttributeAuthorityBoundaryTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const AEnemyBase* Enemy = GetDefault<AEnemyBase>();
	TestEqual(
		TEXT("Enemy health query reads the GAS Vital attribute"),
		Enemy->GetCurrentHealth(),
		Enemy->GetVitalAttributeSet()->GetHealth());
	TestEqual(
		TEXT("Enemy CDO keeps the shared Vital foundation default"),
		Enemy->GetVitalAttributeSet()->GetHealth(),
		100.0f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasEnemyDamageFlowTest,
	"Outlier.GAS.Enemy.DamageFlow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasEnemyDamageFlowTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Enemy damage world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Enemy damage world creates an authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	UClass* EnemyClass = LoadClass<AEnemyBase>(
		nullptr,
		TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
	AEnemyBase* Enemy = EnemyClass ? World->SpawnActor<AEnemyBase>(EnemyClass) : nullptr;
	if (!TestNotNull(TEXT("Enemy spawns for GAS damage flow"), Enemy))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	if (!Enemy->HasActorBegunPlay())
	{
		Enemy->DispatchBeginPlay();
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Enemy->GetOutlierAbilitySystemComponent();
	AbilitySystem->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);

	USphereComponent* CoreHitbox = nullptr;
	TInlineComponentArray<USphereComponent*> SphereComponents(Enemy);
	for (USphereComponent* SphereComponent : SphereComponents)
	{
		if (SphereComponent && SphereComponent->GetFName() == TEXT("CoreHitboxComponent"))
		{
			CoreHitbox = SphereComponent;
			break;
		}
	}
	TestNotNull(TEXT("Enemy exposes its core weak-point component"), CoreHitbox);
	FOutlierDamageRequest WeaponDamageEvent;
	WeaponDamageEvent.DamageTag = OutlierGameplayTags::Damage::Weapon();
	WeaponDamageEvent.HitResult.Component = CoreHitbox;
	WeaponDamageEvent.StunDurationSeconds = 2.5f;
	TestEqual(
		TEXT("Enemy-team weapon damage cannot damage another Enemy-team actor"),
		ApplyDamageRequest(Enemy, 10.0f, WeaponDamageEvent, nullptr, Enemy),
		0.0f);
	TestFalse(
		TEXT("Rejected Enemy friendly fire cannot apply its carried weapon stun"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Stunned()));
	FOutlierDamageRequest FriendlyExplosionDamageEvent;
	FriendlyExplosionDamageEvent.DamageTag = OutlierGameplayTags::Damage::Explosion();
	TestEqual(
		TEXT("Enemy-team explosion damage cannot damage another Enemy-team actor"),
		ApplyDamageRequest(Enemy, 10.0f, FriendlyExplosionDamageEvent, nullptr, Enemy),
		0.0f);
	TestEqual(TEXT("Rejected Enemy friendly fire preserves GAS Health"), Enemy->GetCurrentHealth(), 100.0f);
	// 자폭 드론의 폭발은 진영 필터만 건너뛰고 실제 피해 수신/GAS 경로로 전달한다.
	FriendlyExplosionDamageEvent.bAllowFriendlyFire = true;
	TestEqual(TEXT("Explicit friendly explosion damage reaches the receiver"),
		ApplyDamageRequest(Enemy, 10.0f, FriendlyExplosionDamageEvent, nullptr, Enemy), 10.0f);
	TestEqual(TEXT("Allowed friendly explosion reduces actual GAS Health"), Enemy->GetCurrentHealth(), 90.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);
	Enemy->SetCanBeDamaged(false);
	TestEqual(TEXT("Friendly explosion permission preserves receiver damage immunity"),
		ApplyDamageRequest(Enemy, 10.0f, FriendlyExplosionDamageEvent, nullptr, Enemy), 0.0f);
	Enemy->SetCanBeDamaged(true);
	FriendlyExplosionDamageEvent.bAllowFriendlyFire = false;
	TestEqual(TEXT("Friendly explosion permission does not leak to later requests"),
		ApplyDamageRequest(Enemy, 10.0f, FriendlyExplosionDamageEvent, nullptr, Enemy), 0.0f);
	TestEqual(TEXT("Ordinary friendly weapon damage remains blocked"),
		ApplyDamageRequest(Enemy, 10.0f, WeaponDamageEvent, nullptr, Enemy), 0.0f);
	WeaponDamageEvent.StunDurationSeconds = 0.0f;

	// 보정 여부를 피해 요청에 전달하지 않는다. 몸통은 일반 피해, 코어는 아래 검사처럼 약점 피해다.
	FOutlierDamageRequest BodyDamageEvent = WeaponDamageEvent;
	BodyDamageEvent.HitResult.Component = nullptr;
	TestEqual(TEXT("Body hit applies ordinary damage"),
		ApplyDamageRequest(Enemy, 10.0f, BodyDamageEvent, nullptr, nullptr), 10.0f);
	TestEqual(TEXT("Body hit commits ordinary damage to GAS Health"), Enemy->GetCurrentHealth(), 90.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);

	const float AppliedWeakPointDamage = ApplyDamageRequest(
		Enemy,
		10.0f,
		WeaponDamageEvent,
		nullptr,
		nullptr);
	const float ExpectedWeakPointDamage = 10.0f * Enemy->GetWeakPointDamageMultiplier(CoreHitbox);
	TestTrue(TEXT("Core hit is configured as a weak point"), ExpectedWeakPointDamage > 10.0f);
	TestEqual(TEXT("Core weak-point multiplier is applied"), AppliedWeakPointDamage, ExpectedWeakPointDamage);
	TestEqual(
		TEXT("Weak-point damage is committed through GAS Health"),
		Enemy->GetCurrentHealth(),
		100.0f - ExpectedWeakPointDamage);

	FOutlierDamageRequest StunWeaponDamageEvent;
	StunWeaponDamageEvent.DamageTag = OutlierGameplayTags::Damage::Weapon();
	StunWeaponDamageEvent.StunDurationSeconds = 0.05f;
	TestEqual(
		TEXT("Weapon damage carrying StunTime is accepted"),
		ApplyDamageRequest(Enemy, 1.0f, StunWeaponDamageEvent, nullptr, nullptr),
		1.0f);
	TestTrue(
		TEXT("Accepted weapon StunTime grants the authoritative stunned tag"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Stunned()));
	TestTrue(
		TEXT("Accepted weapon stun starts its persistent presentation cue"),
		AbilitySystem->IsGameplayCueActive(OutlierGameplayTags::Cue::Status::Stun()));
	TestEqual(
		TEXT("The Enemy enters its existing Stun combat state from the ASC tag"),
		Enemy->GetCombatState(),
		EEnemyCombatState::Stun);
	for (int32 TickIndex = 0; TickIndex < 4; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(ELevelTick::LEVELTICK_All, 0.05f);
	}
	TestFalse(
		TEXT("The stunned tag expires after the configured weapon duration"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Stunned()));
	TestFalse(
		TEXT("The presentation cue expires with the weapon stun"),
		AbilitySystem->IsGameplayCueActive(OutlierGameplayTags::Cue::Status::Stun()));
	TestNotEqual(
		TEXT("The Enemy restores its previous state after the weapon stun expires"),
		Enemy->GetCombatState(),
		EEnemyCombatState::Stun);

	const FActiveGameplayEffectHandle FirstStun = AbilitySystem->ApplyStunStateToSelf(1.0f, Enemy);
	const FActiveGameplayEffectHandle SecondStun = AbilitySystem->ApplyStunStateToSelf(2.0f, AbilitySystem);
	TestTrue(TEXT("Both overlapping stun applications are accepted"), FirstStun.IsValid() && SecondStun.IsValid());
	AbilitySystem->InitializeForPawn(Enemy);
	TestEqual(TEXT("Repeated initialization keeps one shared stun cue"),
		AbilitySystem->GetTagCount(OutlierGameplayTags::Cue::Status::Stun()), 1);
	TestTrue(TEXT("The first overlapping stun can be removed"), AbilitySystem->RemoveActiveEffectFromSelf(FirstStun));
	TestTrue(
		TEXT("Removing one stun preserves presentation while another stun is active"),
		AbilitySystem->IsGameplayCueActive(OutlierGameplayTags::Cue::Status::Stun()));
	TestEqual(TEXT("An overlapping stun keeps the Enemy stunned"), Enemy->GetCombatState(), EEnemyCombatState::Stun);
	TestTrue(TEXT("The last overlapping stun can be removed"), AbilitySystem->RemoveActiveEffectFromSelf(SecondStun));
	TestFalse(
		TEXT("Removing the final stun stops presentation immediately"),
		AbilitySystem->IsGameplayCueActive(OutlierGameplayTags::Cue::Status::Stun()));
	TestFalse(
		TEXT("Removing the final stun also removes the authoritative state"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Stunned()));

	FOutlierDamageRequest ExplosionDamageEvent;
	ExplosionDamageEvent.DamageTag = OutlierGameplayTags::Damage::Explosion();
	ApplyDamageRequest(Enemy, Enemy->GetCurrentHealth(), ExplosionDamageEvent, nullptr, nullptr);
	TestEqual(TEXT("Lethal Enemy damage clamps GAS Health to zero"), AbilitySystem->GetNumericAttribute(
		UOutlierVitalAttributeSet::GetHealthAttribute()), 0.0f);
	TestTrue(
		TEXT("Lethal Enemy damage grants the authoritative dead tag"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead()));
	const float DeathLifeSpan = Enemy->GetLifeSpan();
	TestTrue(TEXT("Enemy death destroys immediately or schedules its death presentation cleanup"),
		Enemy->IsActorBeingDestroyed() || DeathLifeSpan > 0.0f);
	if (!Enemy->IsActorBeingDestroyed() && DeathLifeSpan > 0.0f)
	{
		// WorldSettings가 큰 프레임 시간을 제한하므로 작은 프레임으로 수명을 진행한다.
		for (int32 Frame = 0; Frame < FMath::CeilToInt(DeathLifeSpan / 0.05f) + 2
			&& !Enemy->IsActorBeingDestroyed(); ++Frame)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 0.05f);
		}
		TestTrue(TEXT("Enemy death presentation ends in destruction"), Enemy->IsActorBeingDestroyed());
	}

	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasShooterDamageFlowTest,
	"Outlier.GAS.Shooter.DamageFlow",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasShooterDamageFlowTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FName WorldName = MakeUniqueObjectName(
		nullptr,
		UWorld::StaticClass(),
		NAME_None,
		EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Shooter damage world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}

	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass
		? World->SpawnActor<AShooterCharacter>(ShooterClass)
		: nullptr;
	if (!TestNotNull(TEXT("Shooter spawns for GAS damage flow"), Shooter))
	{
		World->DestroyWorld(true);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	if (!Shooter->HasActorBegunPlay())
	{
		Shooter->DispatchBeginPlay();
	}

	UOutlierAbilitySystemComponent* AbilitySystem = Shooter->GetOutlierAbilitySystemComponent();
	AbilitySystem->InitializeForPawn(Shooter);
	AbilitySystem->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);
	AbilitySystem->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 5.0f);
	TestEqual(TEXT("Shooter starts without base shield before suit"), Shooter->GetCurShield(), 0.0f);
	TestEqual(TEXT("Shooter starts without Partner shield before suit"), Shooter->GetCurPartnerShield(), 0.0f);

	AOutlierPlayerState* SuitState = World->SpawnActor<AOutlierPlayerState>();
	Shooter->SetPlayerState(SuitState);
	SuitState->SetShooterCharacter(Shooter);
	SuitState->SetAcquiredSuit(false);
	UShooterHealthComponent* Recovery = Shooter->FindComponentByClass<UShooterHealthComponent>();
	Recovery->DelayShieldRecovery(0.0f);
	static_cast<UActorComponent*>(Recovery)->TickComponent(2.0f, LEVELTICK_All, nullptr);
	TestEqual(TEXT("Natural recovery does not create pre-suit shield"), Shooter->GetCurShield(), 0.0f);
	FActorSpawnParameters EnemySpawn;
	EnemySpawn.bDeferConstruction = true;
	AEnemyBase* Enemy = World->SpawnActor<AEnemyBase>(AEnemyBase::StaticClass(), FTransform::Identity, EnemySpawn);
	FOutlierDamageRequest EnemyDamage;
	EnemyDamage.DamageTag = OutlierGameplayTags::Damage::Ranged();
	EnemyDamage.DamageCauser = Enemy;
	EnemyDamage.DamageAmount = 30.0f;
	TestTrue(TEXT("Pre-suit regression uses an Enemy damage source"), OutlierDamage::IsFromEnemy(EnemyDamage));
	TestEqual(TEXT("Pre-suit Enemy hit keeps its raw damage"), OutlierDamage::Apply(Shooter, EnemyDamage), 30.0f);
	TestEqual(TEXT("Pre-suit Enemy hit directly reduces HP"), Shooter->GetCurHealth(), 70.0f);
	TestEqual(TEXT("HP-only hit records no shield absorption"), Shooter->GetVitalAttributeSet()->GetLastShieldDamage(), 0.0f);
	TestFalse(TEXT("Pre-suit non-lethal Enemy hit does not kill"), Shooter->IsDead());
	TestEqual(TEXT("Pre-suit hit keeps Partner shield at zero"), Shooter->GetCurPartnerShield(), 0.0f);
	TestEqual(TEXT("Pre-suit hit keeps base shield at zero"), Shooter->GetCurShield(), 0.0f);
	TestTrue(TEXT("Direct GAS damage uses the same ordinary damage flow"),
		AbilitySystem->ApplyDamageToSelf(10.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Explosion()));
	TestEqual(TEXT("Pre-suit damage accumulates on HP"), Shooter->GetCurHealth(), 60.0f);
	TestEqual(TEXT("Direct GAS hit leaves Partner shield at zero"), Shooter->GetCurPartnerShield(), 0.0f);
	TestEqual(TEXT("Direct GAS hit leaves base shield at zero"), Shooter->GetCurShield(), 0.0f);
	const FActiveGameplayEffectHandle Immunity = AbilitySystem->ApplyDamageImmuneStateToSelf();
	TestEqual(TEXT("Pre-suit immunity rejects Enemy damage"), OutlierDamage::Apply(Shooter, EnemyDamage), 0.0f);
	TestEqual(TEXT("Rejected pre-suit damage preserves HP"), Shooter->GetCurHealth(), 60.0f);
	AbilitySystem->RemoveActiveEffectFromSelf(Immunity);
	SuitState->SetAcquiredSuit(true);
	TestEqual(TEXT("Acquiring suit fills the current maximum shield"), Shooter->GetCurShield(), Shooter->GetMaxShield());
	TestEqual(TEXT("Acquiring suit does not change HP"), Shooter->GetCurHealth(), 60.0f);
	AbilitySystem->ApplyShieldDeltaToSelf(-2.0f);
	SuitState->SetAcquiredSuit(true);
	TestEqual(TEXT("Repeated acquired state does not refill damaged shield"), Shooter->GetCurShield(), 3.0f);
	AOutlierPlayerState* PartnerSuitState = World->SpawnActor<AOutlierPlayerState>();
	PartnerSuitState->SetShooterCharacter(Shooter);
	PartnerSuitState->SetAcquiredSuit(true);
	TestEqual(TEXT("Partner suit flag does not refill Shooter shield twice"), Shooter->GetCurShield(), 3.0f);
	TestTrue(TEXT("Post-suit shield recovery GameplayEffect applies"), AbilitySystem->ApplyShieldRecoveryToSelf(20.0f));
	TestEqual(TEXT("Shield recovery cannot exceed MaxShield"), Shooter->GetCurShield(), 5.0f);
	TestTrue(TEXT("Partner shield grant applies through a GameplayEffect"),
		AbilitySystem->ApplyPartnerShieldDeltaToSelf(20.0f, 20.0f));
	TestTrue(TEXT("Partner shield decay GameplayEffect applies"),
		AbilitySystem->ApplyPartnerShieldDeltaToSelf(-25.0f, 0.0f));
	TestEqual(TEXT("Partner shield cannot decay below zero"), Shooter->GetCurPartnerShield(), 0.0f);
	TestTrue(TEXT("Partner shield can be restored after the underflow clamp"),
		AbilitySystem->ApplyPartnerShieldDeltaToSelf(20.0f, 0.0f));
	TestTrue(TEXT("Damage-flow fixture restores HP for post-suit damage"), AbilitySystem->RestoreHealthToMax());
	TestTrue(TEXT("Partner-only shield hit applies"),
		AbilitySystem->ApplyDamageToSelf(20.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	TestEqual(TEXT("Depleted Partner shield still records its absorption"), Shooter->GetVitalAttributeSet()->GetLastShieldDamage(), 20.0f);
	TestEqual(TEXT("Partner-only shield hit does not damage HP"), Shooter->GetVitalAttributeSet()->GetLastHealthDamage(), 0.0f);
	TestTrue(TEXT("Final base shield hit applies"),
		AbilitySystem->ApplyDamageToSelf(5.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	TestEqual(TEXT("Base shield reaches zero"), Shooter->GetCurShield(), 0.0f);
	TestEqual(TEXT("Depleted base shield still records its absorption"), Shooter->GetVitalAttributeSet()->GetLastShieldDamage(), 5.0f);
	AbilitySystem->ApplyShieldRecoveryToSelf(5.0f);
	AbilitySystem->ApplyPartnerShieldDeltaToSelf(20.0f, 0.0f);

	TestTrue(
		TEXT("Damage GameplayEffect applies on authority"),
		AbilitySystem->ApplyDamageToSelf(30.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	TestEqual(TEXT("Partner shield absorbs first"), Shooter->GetCurPartnerShield(), 0.0f);
	TestEqual(TEXT("Personal shield absorbs second"), Shooter->GetCurShield(), 0.0f);
	TestEqual(TEXT("Remaining damage reaches health"), Shooter->GetCurHealth(), 95.0f);
	TestEqual(TEXT("Mixed hit records both shield pools"), Shooter->GetVitalAttributeSet()->GetLastShieldDamage(), 25.0f);

	TestTrue(
		TEXT("Lethal damage GameplayEffect applies"),
		AbilitySystem->ApplyDamageToSelf(95.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Explosion()));
	TestEqual(TEXT("Lethal damage clamps health to zero"), Shooter->GetCurHealth(), 0.0f);
	TestEqual(TEXT("Following HP-only hit clears previous shield absorption"), Shooter->GetVitalAttributeSet()->GetLastShieldDamage(), 0.0f);
	TestTrue(
		TEXT("Health depletion grants the authoritative dead tag"),
		AbilitySystem->HasMatchingGameplayTag(OutlierGameplayTags::State::Dead()));

	FGameplayTagContainer DeadTags;
	DeadTags.AddTag(OutlierGameplayTags::State::Dead());
	AbilitySystem->RemoveActiveEffectsWithGrantedTags(DeadTags);
	AbilitySystem->RestoreHealthToMax();
	SuitState->SetAcquiredSuit(false);
	EnemyDamage.DamageAmount = 100.0f;
	TestEqual(TEXT("Lethal pre-suit Enemy hit uses raw damage"), OutlierDamage::Apply(Shooter, EnemyDamage), 100.0f);
	TestEqual(TEXT("Pre-suit HP depletion reaches zero"), Shooter->GetCurHealth(), 0.0f);
	TestTrue(TEXT("Pre-suit HP depletion grants death"), Shooter->IsDead());
	TestEqual(TEXT("Lethal pre-suit hit leaves base shield at zero"), Shooter->GetCurShield(), 0.0f);
	TestEqual(TEXT("Lethal pre-suit hit leaves Partner shield at zero"), Shooter->GetCurPartnerShield(), 0.0f);

	AbilitySystem->RemoveActiveEffectsWithGrantedTags(DeadTags);
	AbilitySystem->RestoreHealthToMax();
	TestTrue(TEXT("Explicit environmental instant kill still applies before suit"),
		AbilitySystem->ApplyDamageToSelf(1.0f, nullptr, Shooter, OutlierDamage::InstantKillTag()));
	TestEqual(TEXT("Environmental instant kill depletes HP"), Shooter->GetCurHealth(), 0.0f);
	TestEqual(TEXT("Environmental instant kill depletes base shield"), Shooter->GetCurShield(), 0.0f);
	TestEqual(TEXT("Environmental instant kill depletes Partner shield"), Shooter->GetCurPartnerShield(), 0.0f);
	Enemy->Destroy(true);

	Shooter->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasShooterSuitDataContractTest,
	"Outlier.GAS.ShooterSuit.DataContract",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasShooterSuitDataContractTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	UDataTable* Table = NewObject<UDataTable>();
	Table->RowStruct = FOutlierShooterSuitAbilityDataRow::StaticStruct();

	FOutlierShooterSuitAbilityDataRow Common;
	Common.MaxPartnerDistance = 500.0f;
	Table->AddRow(TEXT("Common"), Common);
	FOutlierShooterSuitAbilityDataRow QuantumLeap;
	QuantumLeap.DurationSeconds = 1.0f;
	QuantumLeap.CastTimeSeconds = 1.0f;
	QuantumLeap.CooldownSeconds = 8.0f;
	QuantumLeap.PartnerOffset = 50.0f;
	Table->AddRow(TEXT("QuantumLeap"), QuantumLeap);
	FOutlierShooterSuitAbilityDataRow BulletReflection;
	BulletReflection.DurationSeconds = 4.0f;
	BulletReflection.CooldownSeconds = 20.0f;
	BulletReflection.ReflectionRadius = 2000.0f;
	BulletReflection.ReflectDamageMult = 1.0f;
	Table->AddRow(TEXT("BulletReflection"), BulletReflection);
	FOutlierShooterSuitAbilityDataRow Stealth;
	Stealth.DurationSeconds = 5.0f;
	Stealth.CooldownSeconds = 20.0f;
	Table->AddRow(TEXT("Stealth"), Stealth);
	FOutlierShooterSuitAbilityDataRow WeaponOvercharge;
	WeaponOvercharge.DurationSeconds = 8.0f;
	WeaponOvercharge.CooldownSeconds = 25.0f;
	WeaponOvercharge.ShieldDrainPerSecond = 12.5f;
	WeaponOvercharge.FireRateMultiplier = 1.25f;
	WeaponOvercharge.SpreadMultiplier = 0.5f;
	WeaponOvercharge.ShieldRecoveryDelay = 3.0f;
	Table->AddRow(TEXT("WeaponOvercharge"), WeaponOvercharge);

	FOutlierShooterSuitConfig Config;
	FString Error;
	TestTrue(TEXT("Exact Shooter suit table resolves"), OutlierShooterSuitData::TryResolveConfiguration(Table, Config, Error));
	TestEqual(TEXT("Stealth duration comes from the table"), Config.Stealth.DurationSeconds, 5.0f);
	TestEqual(TEXT("Stealth cooldown comes from the table"), Config.Stealth.CooldownSeconds, 20.0f);
	TestEqual(TEXT("Common boundary comes from the table"), Config.MaxPartnerDistance, 500.0f);
	TestEqual(TEXT("Quantum Leap post-success immunity duration comes from the table"), Config.QuantumLeap.DurationSeconds, 1.0f);
	FOutlierShooterSuitConfig InvalidQuantumConfig = Config;
	InvalidQuantumConfig.QuantumLeap.DurationSeconds = -1.0f;
	TestFalse(TEXT("Negative Quantum Leap immunity duration fails validation"), InvalidQuantumConfig.IsValid(Error));

	Table->RemoveRow(TEXT("WeaponOvercharge"));
	TestFalse(TEXT("Missing required row fails validation"), OutlierShooterSuitData::TryResolveConfiguration(Table, Config, Error));
	Table->AddRow(TEXT("WeaponOvercharge"), WeaponOvercharge);
	Stealth.DurationSeconds = 0.0f;
	Table->AddRow(TEXT("Stealth"), Stealth);
	TestTrue(TEXT("Zero duration remains valid after upgrade clamping"), OutlierShooterSuitData::TryResolveConfiguration(Table, Config, Error));
	Stealth.DurationSeconds = -1.0f;
	Table->AddRow(TEXT("Stealth"), Stealth);
	TestFalse(TEXT("Negative gameplay value fails validation"), OutlierShooterSuitData::TryResolveConfiguration(Table, Config, Error));

	UDataTable* DiskTable = LoadObject<UDataTable>(
		nullptr,
		TEXT("/Game/Datas/Character/Ability/Shooter/DT_AbilityShooter.DT_AbilityShooter"));
	if (!TestNotNull(TEXT("Shooter suit DataTable asset exists on disk"), DiskTable))
	{
		return false;
	}
	TestTrue(TEXT("Disk Shooter suit table satisfies the exact schema"), OutlierShooterSuitData::TryResolveConfiguration(DiskTable, Config, Error));
	// 디스크의 밸런스 값은 기획 데이터가 정본이다. 과거 숫자를 고정하지 않고
	// 행에서 읽은 각 설정이 resolver를 거쳐 같은 능력의 필드로 전달되는지 검사한다.
	const auto* DiskQuantum = DiskTable->FindRow<FOutlierShooterSuitAbilityDataRow>(TEXT("QuantumLeap"), TEXT("DataContract"));
	const auto* DiskReflection = DiskTable->FindRow<FOutlierShooterSuitAbilityDataRow>(TEXT("BulletReflection"), TEXT("DataContract"));
	const auto* DiskStealth = DiskTable->FindRow<FOutlierShooterSuitAbilityDataRow>(TEXT("Stealth"), TEXT("DataContract"));
	const auto* DiskOvercharge = DiskTable->FindRow<FOutlierShooterSuitAbilityDataRow>(TEXT("WeaponOvercharge"), TEXT("DataContract"));
	if (!TestNotNull(TEXT("Disk Quantum Leap row"), DiskQuantum)
		|| !TestNotNull(TEXT("Disk Reflection row"), DiskReflection)
		|| !TestNotNull(TEXT("Disk Stealth row"), DiskStealth)
		|| !TestNotNull(TEXT("Disk Overcharge row"), DiskOvercharge))
	{
		return false;
	}
	TestEqual(TEXT("Disk Quantum Leap cooldown resolves"), Config.QuantumLeap.CooldownSeconds, DiskQuantum->CooldownSeconds);
	TestEqual(TEXT("Disk Quantum Leap cast time resolves"), Config.QuantumLeap.CastTimeSeconds, DiskQuantum->CastTimeSeconds);
	TestEqual(TEXT("Disk Quantum Leap Partner offset resolves"), Config.QuantumLeap.PartnerOffset, DiskQuantum->PartnerOffset);
	TestEqual(TEXT("Disk Reflection radius resolves"), Config.BulletReflection.ReflectionRadius, DiskReflection->ReflectionRadius);
	TestEqual(TEXT("Disk Reflection multiplier resolves"), Config.BulletReflection.ReflectDamageMult, DiskReflection->ReflectDamageMult);
	TestEqual(TEXT("Disk Stealth duration resolves"), Config.Stealth.DurationSeconds, DiskStealth->DurationSeconds);
	TestEqual(TEXT("Disk Stealth cooldown resolves"), Config.Stealth.CooldownSeconds, DiskStealth->CooldownSeconds);
	TestEqual(TEXT("Disk Overcharge duration resolves"), Config.WeaponOvercharge.DurationSeconds, DiskOvercharge->DurationSeconds);
	TestEqual(TEXT("Disk Overcharge shield drain resolves"), Config.WeaponOvercharge.ShieldDrainPerSecond, DiskOvercharge->ShieldDrainPerSecond);
	TestTrue(TEXT("Disk active abilities have positive durations"), DiskReflection->DurationSeconds > 0.0f
		&& DiskStealth->DurationSeconds > 0.0f && DiskOvercharge->DurationSeconds > 0.0f);
	TestTrue(TEXT("Disk Quantum Leap cast and reflection radius are usable"), DiskQuantum->CastTimeSeconds > 0.0f
		&& DiskReflection->ReflectionRadius > 0.0f && DiskReflection->ReflectDamageMult > 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasShooterStealthLifecycleTest,
	"Outlier.GAS.ShooterSuit.StealthLifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasShooterStealthLifecycleTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(
		nullptr, UWorld::StaticClass(), NAME_None, EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Shooter stealth world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	FURL TestURL;
	TestURL.AddOption(TEXT("game=/Script/Engine.GameModeBase"));
	TestTrue(TEXT("Shooter stealth world creates an authority game mode"), World->SetGameMode(TestURL));
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(
		nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActor<AShooterCharacter>(ShooterClass) : nullptr;
	APartnerCharacter* Partner = PartnerClass ? World->SpawnActor<APartnerCharacter>(PartnerClass) : nullptr;
	if (!TestNotNull(TEXT("Shooter spawns for stealth lifecycle"), Shooter)
		|| !TestNotNull(TEXT("Partner spawns for stealth lifecycle"), Partner))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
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
	Shooter->SetPartnerCharacter(Partner);
	Partner->SetShooterCharacter(Shooter);
	UOutlierAbilitySystemComponent* ShooterASC = Shooter->GetOutlierAbilitySystemComponent();
	UOutlierAbilitySystemComponent* PartnerASC = Partner->GetOutlierAbilitySystemComponent();
	ShooterASC->InitializeForPawn(Shooter);
	PartnerASC->InitializeForPawn(Partner);
	TestTrue(TEXT("Shooter suit abilities are configured from the Blueprint DataTable"), ShooterASC->IsShooterSuitConfigured());
	if (!TestTrue(TEXT("Stealth fixture has an acquired suit, explicit grant and fixed tuning"), PrepareStealthTestShooter(Shooter)))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	TestTrue(
		TEXT("Stealth activates through the authoritative Shooter ASC"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	TestTrue(TEXT("Shooter receives exact Stealthed state"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	TestTrue(TEXT("Partner receives exact Stealthed state"), PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	TestFalse(TEXT("Cooldown does not run while Stealth is active"), ShooterASC->IsShooterStealthCooldownActive());
	TestFalse(
		TEXT("Active Stealth blocks Quantum Leap through the shared suit exclusion"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(), 20.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 20.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 10.0f);
	TestTrue(TEXT("Non-damage Partner shield decay does not break Stealth"), Shooter->IsStealthed());
	FOutlierDamageRequest NonLethalDamageEvent;
	NonLethalDamageEvent.DamageTag = OutlierGameplayTags::Damage::Weapon();
	TestEqual(
		TEXT("Incoming damage is applied before normal Stealth breaks"),
		ApplyDamageRequest(Shooter, 5.0f, NonLethalDamageEvent, nullptr, Shooter),
		5.0f);
	TestFalse(TEXT("Actual Shooter damage removes paired normal Stealth"), Shooter->IsStealthed());
	TestFalse(TEXT("Shooter damage also removes Partner Stealth"), PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	FGameplayTagContainer DamageCooldownTags;
	DamageCooldownTags.AddTag(OutlierGameplayTags::Cooldown::Shooter::Stealth());
	ShooterASC->RemoveActiveEffectsWithGrantedTags(DamageCooldownTags);
	TestTrue(TEXT("Stealth reactivates for non-damage lifecycle coverage"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	Shooter->NotifyStealthDetected();
	TestTrue(TEXT("Detector notification does not break Stealth"), Shooter->IsStealthed());
	Shooter->SetSuitDisabledByPartnerBoundary(true);
	TestTrue(TEXT("Crossing the Partner boundary does not break an active Stealth"), Shooter->IsStealthed());
	Shooter->SetSuitDisabledByPartnerBoundary(false);
	Partner->StopActionsForReboot();
	TestTrue(TEXT("Partner Reboot cleanup does not break Shooter Stealth"), Shooter->IsStealthed());

	TestTrue(
		TEXT("Pressing Stealth again intentionally cancels the active Stealth"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	TestFalse(TEXT("Shooter Stealthed state is removed together"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	TestFalse(TEXT("Partner Stealthed state is removed together"), PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	TestTrue(TEXT("Full configured cooldown starts only after Stealth ends"), ShooterASC->IsShooterStealthCooldownActive());
	TestTrue(TEXT("Stealth cooldown is approximately 20 seconds"), ShooterASC->GetShooterStealthCooldownRemaining() > 19.0f);
	TestFalse(
		TEXT("Cooldown blocks Stealth reactivation"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));

	FGameplayTagContainer StealthCooldownTags;
	StealthCooldownTags.AddTag(OutlierGameplayTags::Cooldown::Shooter::Stealth());
	TestEqual(
		TEXT("Test fixture removes the first exact Stealth cooldown"),
		ShooterASC->RemoveActiveEffectsWithGrantedTags(StealthCooldownTags),
		1);
	TestTrue(
		TEXT("Stealth reactivates after its cooldown is removed"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	for (int32 TickIndex = 0; TickIndex < 260; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 0.02f);
	}
	TestFalse(TEXT("Natural expiry removes Shooter Stealth"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	TestFalse(TEXT("Natural expiry removes Partner Stealth together"), PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	TestTrue(TEXT("Natural expiry starts the full configured cooldown"), ShooterASC->IsShooterStealthCooldownActive());

	TestEqual(
		TEXT("Test fixture removes natural-expiry cooldown"),
		ShooterASC->RemoveActiveEffectsWithGrantedTags(StealthCooldownTags),
		1);
	TestTrue(
		TEXT("Stealth activates for Partner attack break coverage"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	Partner->NotifyOffensiveActionExecuted();
	TestFalse(TEXT("Partner attack removes paired Stealth"), Shooter->IsStealthed());
	TestTrue(TEXT("Partner attack starts full cooldown"), ShooterASC->IsShooterStealthCooldownActive());
	ShooterASC->RemoveActiveEffectsWithGrantedTags(StealthCooldownTags);
	TestTrue(TEXT("Stealth activates for Partner incoming damage coverage"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	TestEqual(TEXT("Actual Partner damage passes through the damage boundary"),
		ApplyDamageRequest(Partner, 1.0f, NonLethalDamageEvent, nullptr, Shooter), 1.0f);
	TestFalse(TEXT("Partner damage removes Shooter normal Stealth"), Shooter->IsStealthed());
	TestFalse(TEXT("Partner damage removes its own normal Stealth"), PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));

	TestEqual(
		TEXT("Test fixture removes Partner attack cooldown"),
		ShooterASC->RemoveActiveEffectsWithGrantedTags(StealthCooldownTags),
		1);
	ShooterASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 0.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(), 0.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(), 0.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 0.0f);
	TestTrue(
		TEXT("Stealth activates for lethal damage ordering coverage"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	FOutlierDamageRequest LethalDamageEvent;
	LethalDamageEvent.DamageTag = OutlierGameplayTags::Damage::Weapon();
	TestEqual(
		TEXT("Lethal damage applies through the Shooter damage boundary while Stealth is active"),
		ApplyDamageRequest(Shooter, 100.0f, LethalDamageEvent, nullptr, Shooter),
		100.0f);
	TestFalse(TEXT("Death cleanup removes Stealth without committing a gameplay cooldown"), ShooterASC->IsShooterStealthCooldownActive());
	TestFalse(TEXT("Death cleanup removes the active Stealth state"), Shooter->IsStealthed());
	TestTrue(TEXT("Lethal damage applies Dead after Stealth cleanup"), Shooter->IsDead());

	Shooter->Destroy(true);
	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasShooterStealthUpgradeTest,
	"Outlier.GAS.ShooterSuit.StealthUpgrades",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasShooterStealthUpgradeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(
		nullptr, UWorld::StaticClass(), NAME_None, EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient stealth upgrade world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	FURL TestURL;
	TestURL.AddOption(TEXT("game=/Script/Engine.GameModeBase"));
	TestTrue(TEXT("Stealth upgrade world creates an authority game mode"), World->SetGameMode(TestURL));
	World->InitializeActorsForPlay(FURL());
	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(
		nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActor<AShooterCharacter>(ShooterClass) : nullptr;
	APartnerCharacter* Partner = PartnerClass ? World->SpawnActor<APartnerCharacter>(PartnerClass) : nullptr;
	if (!TestNotNull(TEXT("Shooter spawns for stealth upgrades"), Shooter)
		|| !TestNotNull(TEXT("Partner spawns for stealth upgrades"), Partner))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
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
	Shooter->SetPartnerCharacter(Partner);
	Partner->SetShooterCharacter(Shooter);
	UOutlierAbilitySystemComponent* ShooterASC = Shooter->GetOutlierAbilitySystemComponent();
	UOutlierAbilitySystemComponent* PartnerASC = Partner->GetOutlierAbilitySystemComponent();
	ShooterASC->InitializeForPawn(Shooter);
	PartnerASC->InitializeForPawn(Partner);
	if (!TestTrue(TEXT("Stealth upgrade fixture has an acquired suit, explicit grant and fixed tuning"), PrepareStealthTestShooter(Shooter)))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	const FGameplayTag StealthTag = OutlierGameplayTags::Ability::Shooter::Stealth();
	FGameplayTagContainer CooldownTags;
	CooldownTags.AddTag(OutlierGameplayTags::Cooldown::Shooter::Stealth());
	const auto ClearCooldown = [&]() { ShooterASC->RemoveActiveEffectsWithGrantedTags(CooldownTags); };
	const auto TickSeconds = [&](float Seconds)
	{
		for (float Elapsed = 0.0f; Elapsed < Seconds; Elapsed += 0.02f)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 0.02f);
		}
	};
	const auto RemainingStealth = [&]()
	{
		FGameplayTagContainer Tags;
		Tags.AddTag(OutlierGameplayTags::State::Stealthed());
		const TArray<float> Times = ShooterASC->GetActiveEffectsTimeRemaining(
			FGameplayEffectQuery::MakeQuery_MatchAnyOwningTags(Tags));
		return Times.IsEmpty() ? 0.0f : Times[0];
	};
	ShooterASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);
	PartnerASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	PartnerASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 100.0f);
	UClass* WeaponClass = LoadClass<ARangedWeaponBase>(
		nullptr, TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"));
	UClass* EnemyClass = LoadClass<AEnemyBase>(
		nullptr, TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
	ARangedWeaponBase* Weapon = WeaponClass ? World->SpawnActor<ARangedWeaponBase>(WeaponClass) : nullptr;
	const auto KillThroughDamageBoundary = [&](FOutlierDamageRequest Request, bool bTurret = false)
	{
		FActorSpawnParameters SpawnParameters;
		SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		UClass* VictimClass = bTurret ? AAutoTurret::StaticClass() : EnemyClass;
		AEnemyBase* Enemy = VictimClass
			? World->SpawnActor<AEnemyBase>(VictimClass, FVector(1000.0f, 0.0f, 0.0f), FRotator::ZeroRotator, SpawnParameters)
			: nullptr;
		if (!TestNotNull(TEXT("Enemy spawns for stealth kill attribution"), Enemy))
		{
			return;
		}
		// Native turret fixture exercises damage/death without map Wave/Save registration.
		// Its zero-health native stat must not run the Blueprint BeginPlay initialization.
		if (!bTurret && !Enemy->HasActorBegunPlay())
		{
			Enemy->DispatchBeginPlay();
		}
		UOutlierAbilitySystemComponent* EnemyASC = Enemy->GetOutlierAbilitySystemComponent();
		EnemyASC->InitializeForPawn(Enemy);
		EnemyASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 10.0f);
		EnemyASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 10.0f);
		if (AAutoTurret* Turret = Cast<AAutoTurret>(Enemy))
		{
			Turret->BindGasVitalityObservers();
			TestTrue(TEXT("Turret starts deployment before lethal damage"), Turret->BeginTurretDeploymentInternal());
			Turret->CompleteTurretDeployment();
		}
		TestTrue(TEXT("Lethal request is accepted by the actual Enemy damage receiver"),
			ApplyDamageRequest(Enemy, 1000.0f, Request, nullptr, Weapon) > 0.0f);
		TestTrue(TEXT("Damage receiver enters the Enemy death path"), Enemy->IsDead());
		TestEqual(TEXT("Duplicate lethal damage cannot count the same death twice"),
			ApplyDamageRequest(Enemy, 1000.0f, Request, nullptr, Weapon), 0.0f);
		Enemy->Destroy(true);
	};
	TestNotNull(TEXT("Weapon spawns for direct owner attribution"), Weapon);
	if (Weapon)
	{
		Weapon->SetOwner(Shooter);
	}

	const FGameplayTag CooldownReductionTag = OutlierGameplayTags::Upgrade::Shooter::Stealth::AssassinsStrike();
	const FGameplayTag AssassinationTag = OutlierGameplayTags::Upgrade::Shooter::Stealth::ConcealmentProtocol();
	const FGameplayTag FiveKillTag = OutlierGameplayTags::Upgrade::Shooter::Stealth::ShadowChain();
	FOutlierDamageRequest OrdinaryKill;
	OrdinaryKill.DamageTag = OutlierGameplayTags::Damage::Ranged();
	KillThroughDamageBoundary(OrdinaryKill);
	TestFalse(TEXT("No upgrade means no kill stealth"), Shooter->IsStealthed());
	TestFalse(TEXT("Shadow Chain presentation is locked before acquisition"), ShooterASC->GetShadowChainPresentationState().bUnlocked);
	ShooterASC->AddLooseGameplayTag(FiveKillTag);
	TestTrue(TEXT("Acquisition publishes unlocked presentation"), ShooterASC->GetShadowChainPresentationState().bUnlocked);
	int32 PresentationNotifications = 0;
	const FDelegateHandle PresentationHandle = ShooterASC->OnShadowChainPresentationChanged.AddLambda([&]()
	{
		++PresentationNotifications;
		TestTrue(TEXT("A published kill state never exposes an unconsumed threshold"),
			ShooterASC->GetShadowChainPresentationState().CurrentStacks < ShooterASC->GetShadowChainPresentationState().RequiredKills);
	});
	// Exercise first-ever Stealth activation without a manual ability/session beforehand.
	for (int32 Index = 0; Index < 10; ++Index)
	{
		const int32 BeforeNotifications = PresentationNotifications;
		KillThroughDamageBoundary(OrdinaryKill, Index >= 4);
		TestEqual(TEXT("Each valid kill publishes one coherent presentation"), PresentationNotifications - BeforeNotifications, 1);
		TestEqual(TEXT("Presentation mirrors consumed remainder"), ShooterASC->GetShadowChainPresentationState().CurrentStacks, (Index + 1) % 5);
		if (Index == 4 || Index == 9)
		{
			TestTrue(TEXT("Non-stealth turret kills trigger on five and ten"),
				ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterAutomaticStealth()));
			TestTrue(TEXT("Automatic duration is 1.5 seconds"), FMath::IsNearlyEqual(RemainingStealth(), 1.5f, 0.05f));
			TestTrue(TEXT("Partner receives paired stealth"), PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
			TestTrue(TEXT("Shadow Chain alone grants passive stealth"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterPassiveStealth()));
			TestTrue(TEXT("Passive UI has the successfully applied effect"), ShooterASC->GetShadowChainPresentationState().bPassiveActive);
			TestTrue(TEXT("Passive UI duration agrees with the actual effect"), FMath::IsNearlyEqual(ShooterASC->GetShadowChainStealthRemaining(), RemainingStealth(), 0.05f));
			TestFalse(TEXT("Automatic stealth adds no cooldown"), ShooterASC->IsShooterStealthCooldownActive());
			Partner->NotifyOffensiveActionExecuted();
			TestTrue(TEXT("Threshold passive stealth survives Partner offense"), Shooter->IsStealthed());
			ShooterASC->EndActiveShooterStealth(false);
			TestFalse(TEXT("Passive cleanup clears time presentation"), ShooterASC->GetShadowChainPresentationState().bPassiveActive);
		}
		TestFalse(TEXT("Only each fifth kill grants stealth; Partner offense breaks it"), Shooter->IsStealthed());
	}
	ShooterASC->RemoveLooseGameplayTag(FiveKillTag);
	TestFalse(TEXT("Upgrade removal hides presentation"), ShooterASC->GetShadowChainPresentationState().bUnlocked);
	ShooterASC->AddLooseGameplayTag(CooldownReductionTag);
	TestTrue(TEXT("Manual stealth starts for cooldown-only node"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	FOutlierDamageRequest CooldownKill = OrdinaryKill;
	CooldownKill.StealthSession = ShooterASC->BeginShooterStealthAttack();
	KillThroughDamageBoundary(CooldownKill);
	TestFalse(TEXT("Assassins Strike alone grants no stealth"), Shooter->IsStealthed());
	TestTrue(TEXT("Assassins Strike reduces cooldown by five"), FMath::IsNearlyEqual(ShooterASC->GetShooterStealthCooldownRemaining(), 15.0f, 0.05f));
	for (int32 Index = 0; Index < 4; ++Index) KillThroughDamageBoundary(CooldownKill);
	TestFalse(TEXT("Cooldown reductions clamp at zero"), ShooterASC->IsShooterStealthCooldownActive());
	TestTrue(TEXT("Manual stealth starts after cooldown reaches zero"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	ShooterASC->BeginShooterStealthAttack();
	TestTrue(TEXT("Cooldown has no reserved future reduction"), FMath::IsNearlyEqual(ShooterASC->GetShooterStealthCooldownRemaining(), 20.0f, 0.05f));
	ClearCooldown();
	ShooterASC->RemoveLooseGameplayTag(CooldownReductionTag);
	ShooterASC->AddLooseGameplayTag(AssassinationTag);
	ShooterASC->AddLooseGameplayTag(OutlierGameplayTags::Upgrade::Shooter::Stealth::ShadowStep());
	TestTrue(TEXT("Manual stealth starts"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	const TSharedPtr<FOutlierStealthSession> FirstSession = ShooterASC->BeginShooterStealthAttack();
	TestTrue(TEXT("Attack captures stealth before breaking it"), FirstSession.IsValid() && !Shooter->IsStealthed());
	FOutlierDamageRequest DirectKill = OrdinaryKill;
	DirectKill.StealthSession = FirstSession;
	KillThroughDamageBoundary(DirectKill);
	TestTrue(TEXT("Assassination grants 1.5 seconds after attack break"),
		Shooter->IsStealthed() && FMath::IsNearlyEqual(RemainingStealth(), 1.5f, 0.05f));
	TestTrue(TEXT("Assassination does not reduce the manual cooldown"),
		FMath::IsNearlyEqual(ShooterASC->GetShooterStealthCooldownRemaining(), 20.0f, 0.05f));
	TickSeconds(0.5f);
	KillThroughDamageBoundary(DirectKill);
	TestTrue(TEXT("Another victim of the same stealth-started attack refreshes stealth"), FMath::IsNearlyEqual(RemainingStealth(), 1.5f, 0.05f));
	ShooterASC->BeginShooterStealthAttack();
	TestTrue(TEXT("Shadow Step persists after stealth exit"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterStealthSpeedBoost()));
	TickSeconds(2.1f);
	TestFalse(TEXT("Shadow Step exit speed expires"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterStealthSpeedBoost()));
	ClearCooldown();
	ShooterASC->ResetShooterStealthUpgradeState();
	ShooterASC->NotifyShooterStealthKill(FirstSession);
	TestFalse(TEXT("Stale session cannot grant assassination stealth"), Shooter->IsStealthed());
	// Excluded sources must grant neither assassination stealth nor ordinary kill credit.
	ShooterASC->AddLooseGameplayTag(FiveKillTag);
	for (int32 Index = 0; Index < 3; ++Index)
	{
		TestTrue(TEXT("Manual stealth starts for excluded damage"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
		FOutlierDamageRequest Excluded = OrdinaryKill;
		Excluded.StealthSession = ShooterASC->BeginShooterStealthAttack();
		Excluded.bReflectedDamage = Index == 0;
		if (Index == 1) Excluded.DamageTag = OutlierGameplayTags::Damage::Explosion();
		if (Weapon) Weapon->SetOwner(Index == 2 ? static_cast<AActor*>(Partner) : Shooter);
		KillThroughDamageBoundary(Excluded);
		TestFalse(TEXT("Reflection, explosion and Partner attacks give no kill stealth"), Shooter->IsStealthed());
		ClearCooldown();
	}
	if (Weapon) Weapon->SetOwner(Shooter);
	for (int32 Index = 0; Index < 4; ++Index)
	{
		KillThroughDamageBoundary(OrdinaryKill);
		TestFalse(TEXT("Excluded or duplicate deaths added no count; four ordinary kills grant no stealth"), Shooter->IsStealthed());
	}
	TestTrue(TEXT("Manual stealth starts for simultaneous rewards"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	ShooterASC->AddLooseGameplayTag(CooldownReductionTag);
	DirectKill.DamageTag = OutlierGameplayTags::Damage::Melee();
	DirectKill.StealthSession = ShooterASC->BeginShooterStealthAttack();
	KillThroughDamageBoundary(DirectKill, true);
	TestTrue(TEXT("Fifth-kill turret assassination applies a single 1.5-second reward"), FMath::IsNearlyEqual(RemainingStealth(), 1.5f, 0.05f));
	TestTrue(TEXT("Simultaneous rewards also reduce cooldown by five"), FMath::IsNearlyEqual(ShooterASC->GetShooterStealthCooldownRemaining(), 15.0f, 0.05f));
	TestTrue(TEXT("Simultaneous threshold prefers passive stealth"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterPassiveStealth()));
	ShooterASC->EndActiveShooterStealth(false);
	ShooterASC->RemoveLooseGameplayTag(AssassinationTag);
	ShooterASC->RemoveLooseGameplayTag(CooldownReductionTag);
	for (int32 Index = 0; Index < 5; ++Index)
	{
		KillThroughDamageBoundary(OrdinaryKill);
		if (Index < 4) TestFalse(TEXT("Simultaneous reward consumed the five-kill counter"), Shooter->IsStealthed());
	}
	TestTrue(TEXT("Ordinary kills trigger during the manual cooldown"), Shooter->IsStealthed());
	TestTrue(TEXT("Five-kill stealth does not reset or reduce cooldown"), FMath::IsNearlyEqual(ShooterASC->GetShooterStealthCooldownRemaining(), 15.0f, 0.05f));
	ShooterASC->EndActiveShooterStealth(false);
	ClearCooldown();
	ShooterASC->AddLooseGameplayTag(AssassinationTag);
	ShooterASC->ResetShooterStealthUpgradeState();
	TestTrue(TEXT("Manual stealth starts to isolate assassination from passive threshold"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	DirectKill.StealthSession = ShooterASC->BeginShooterStealthAttack();
	KillThroughDamageBoundary(DirectKill);
	TestFalse(TEXT("Owning Shadow Chain does not turn every assassination into passive stealth"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterPassiveStealth()));
	ShooterASC->NotifyShooterStealthDamage();
	TestFalse(TEXT("Assassination automatic stealth still breaks on damage"), Shooter->IsStealthed());
	ClearCooldown();
	ShooterASC->ResetShooterStealthUpgradeState();
	TestTrue(TEXT("Manual stealth starts for passive conversion"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	for (int32 Index = 0; Index < 5; ++Index) KillThroughDamageBoundary(OrdinaryKill);
	TestTrue(TEXT("Shadow Chain converts to passive stealth"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterPassiveStealth()));
	TestTrue(TEXT("Manual-to-passive conversion starts full cooldown"), FMath::IsNearlyEqual(ShooterASC->GetShooterStealthCooldownRemaining(), 20.0f, 0.05f));
	const TSharedPtr<FOutlierStealthSession> PassiveSession = ShooterASC->BeginShooterStealthAttack();
	Partner->NotifyOffensiveActionExecuted();
	TestTrue(TEXT("Passive stealth survives paired offense"), Shooter->IsStealthed());
	TestFalse(TEXT("Manual input cannot cancel passive stealth"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	FOutlierDamageRequest Damage;
	Damage.DamageTag = OutlierGameplayTags::Damage::Weapon();
	TestEqual(TEXT("Passive Partner receives damage"), ApplyDamageRequest(Partner, 1.0f, Damage, nullptr, Shooter), 1.0f);
	TestTrue(TEXT("Passive stealth survives damage and remains paired"), Shooter->IsStealthed() && PartnerASC->HasMatchingGameplayTag(OutlierGameplayTags::State::Stealthed()));
	ClearCooldown();
	TickSeconds(1.0f);
	const uint32 PassiveSerialBeforeRefresh = ShooterASC->GetShadowChainPresentationState().ActivationSerial;
	for (int32 Index = 0; Index < 5; ++Index) KillThroughDamageBoundary(OrdinaryKill);
	TestTrue(TEXT("Passive refresh replaces remaining duration with 1.5 seconds"), FMath::IsNearlyEqual(RemainingStealth(), 1.5f, 0.05f));
	TestTrue(TEXT("Refresh is observable without a passive-tag edge"), ShooterASC->GetShadowChainPresentationState().ActivationSerial > PassiveSerialBeforeRefresh);
	TestTrue(TEXT("Passive refresh preserves the continuous session"), ShooterASC->BeginShooterStealthAttack() == PassiveSession);
	DirectKill.StealthSession = PassiveSession;
	KillThroughDamageBoundary(DirectKill);
	TestTrue(TEXT("Assassination refresh cannot downgrade active passive stealth"), ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::ShooterPassiveStealth()));
	TickSeconds(1.0f);
	TestTrue(TEXT("Refreshed stealth outlives original expiry"), Shooter->IsStealthed());
	TickSeconds(0.6f);
	TestFalse(TEXT("Refreshed stealth expires after replacement duration"), Shooter->IsStealthed());
	TestFalse(TEXT("Natural expiry returns UI to stacks"), ShooterASC->GetShadowChainPresentationState().bPassiveActive);
	TestTrue(TEXT("Manual stealth starts after passive expiry"), ShooterASC->TryActivateShooterSuitAbility(StealthTag));
	ShooterASC->BeginShooterStealthAttack();
	TestTrue(TEXT("No old cooldown reduction is reserved"), FMath::IsNearlyEqual(ShooterASC->GetShooterStealthCooldownRemaining(), 20.0f, 0.05f));
	ClearCooldown();
	ShooterASC->ResetShooterStealthUpgradeState();
	FOutlierShooterSuitConfig TunedConfig = ShooterASC->GetShooterSuitConfig();
	TunedConfig.Stealth.ShadowChainRequiredKills = 3;
	TestTrue(TEXT("Configurable three-kill threshold is accepted"), ShooterASC->UpdateShooterSuitConfig(TunedConfig));
	TestEqual(TEXT("UI receives server-configured threshold"), ShooterASC->GetShadowChainPresentationState().RequiredKills, 3);
	for (int32 Index = 0; Index < 3; ++Index)
	{
		KillThroughDamageBoundary(OrdinaryKill, true);
		TestEqual(TEXT("Three-kill tuning controls passive trigger"), Shooter->IsStealthed(), Index == 2);
	}
	ShooterASC->EndActiveShooterStealth(false);
	FString InvalidConfigError;
	TunedConfig.Stealth.ShadowChainRequiredKills = 0;
	TestFalse(TEXT("Zero required kills is invalid"), TunedConfig.IsValid(InvalidConfigError));
	ShooterASC->OnShadowChainPresentationChanged.Remove(PresentationHandle);
	ShooterASC->AddLooseGameplayTag(OutlierGameplayTags::State::Dead());
	TestFalse(TEXT("Death invalidates Shadow Chain presentation"), ShooterASC->GetShadowChainPresentationState().bInitialized);
	ShooterASC->RemoveLooseGameplayTag(OutlierGameplayTags::State::Dead());
	TestTrue(TEXT("Restored live Pawn provides a current snapshot"), ShooterASC->GetShadowChainPresentationState().bInitialized);
	ShooterASC->ClearForPawn(Shooter);
	TestFalse(TEXT("Cleared ASC cannot display a stale Shadow Chain snapshot"), ShooterASC->GetShadowChainPresentationState().bInitialized);
	ShooterASC->InitializeForPawn(Shooter);
	TestTrue(TEXT("Reinitialized ASC publishes an immediately readable snapshot"), ShooterASC->GetShadowChainPresentationState().bInitialized);

	if (Weapon)
	{
		Weapon->Destroy(true);
	}
	Shooter->Destroy(true);
	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasShooterBulletReflectionTest,
	"Outlier.GAS.ShooterSuit.BulletReflection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasShooterBulletReflectionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(
		nullptr, UWorld::StaticClass(), NAME_None, EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Bullet Reflection world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Bullet Reflection world creates an authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(
		nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	UClass* EnemyClass = LoadClass<AEnemyBase>(
		nullptr, TEXT("/Game/Blueprints/Enemy/VECDrone/BP_VECDrone_Gun.BP_VECDrone_Gun_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActor<AShooterCharacter>(ShooterClass) : nullptr;
	APartnerCharacter* Partner = PartnerClass ? World->SpawnActor<APartnerCharacter>(PartnerClass) : nullptr;
	AEnemyBase* Enemy = EnemyClass ? World->SpawnActor<AEnemyBase>(EnemyClass) : nullptr;
	if (!TestNotNull(TEXT("Shooter spawns for Bullet Reflection"), Shooter)
		|| !TestNotNull(TEXT("Partner spawns for Bullet Reflection"), Partner)
		|| !TestNotNull(TEXT("Enemy spawns for Bullet Reflection"), Enemy))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	if (!Shooter->HasActorBegunPlay()) Shooter->DispatchBeginPlay();
	if (!Partner->HasActorBegunPlay()) Partner->DispatchBeginPlay();
	if (!Enemy->HasActorBegunPlay()) Enemy->DispatchBeginPlay();
	Shooter->SetPartnerCharacter(Partner);
	Partner->SetShooterCharacter(Shooter);
	Shooter->SetActorLocation(FVector::ZeroVector);
	Partner->SetActorLocation(FVector(200.0f, 200.0f, 0.0f));
	Enemy->SetActorLocation(FVector(500.0f, 0.0f, 0.0f));

	UOutlierAbilitySystemComponent* ShooterASC = Shooter->GetOutlierAbilitySystemComponent();
	UOutlierAbilitySystemComponent* PartnerASC = Partner->GetOutlierAbilitySystemComponent();
	UOutlierAbilitySystemComponent* EnemyASC = Enemy->GetOutlierAbilitySystemComponent();
	ShooterASC->InitializeForPawn(Shooter);
	PartnerASC->InitializeForPawn(Partner);
	EnemyASC->InitializeForPawn(Enemy);
	ShooterASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 0.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(), 0.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(), 0.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 0.0f);
	PartnerASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	PartnerASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);
	EnemyASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetMaxHealthAttribute(), 100.0f);
	EnemyASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 100.0f);

	TestNull(TEXT("Bullet Reflection fixture starts without an equipped weapon"), Shooter->GetCurrentWeapon());
	TestTrue(TEXT("Bullet Reflection fixture acquires the suit and ability grant"),
		PrepareShooterSuitTest(Shooter, OutlierGameplayTags::Ability::Shooter::BulletReflection()));
	FOutlierShooterSuitConfig ReflectionConfig = ShooterASC->GetShooterSuitConfig();
	// 이 테스트의 만료 경계는 authored balance와 독립적인 4초 fixture다.
	ReflectionConfig.BulletReflection.DurationSeconds = 4.0f;
	ReflectionConfig.BulletReflection.CooldownSeconds = 20.0f;
	TestTrue(TEXT("Bullet Reflection fixture configures its cooldown"), ShooterASC->UpdateShooterSuitConfig(ReflectionConfig));
	TestTrue(
		TEXT("Bullet Reflection activates independently of the equipped weapon"),
		ShooterASC->TryActivateShooterSuitAbility(
			OutlierGameplayTags::Ability::Shooter::BulletReflection()));
	TestTrue(TEXT("Bullet Reflection grants its exact replicated state"), Shooter->IsBulletReflecting());
	TestFalse(
		TEXT("Active Bullet Reflection blocks Stealth through suit mutual exclusion"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	TestFalse(
		TEXT("Bullet Reflection cooldown does not run while active"),
		ShooterASC->IsShooterBulletReflectionCooldownActive());

	FOutlierDamageRequest WeaponDamageEvent;
	WeaponDamageEvent.DamageTag = OutlierGameplayTags::Damage::Weapon();
	WeaponDamageEvent.DamageOrigin = Enemy->GetActorLocation();
	WeaponDamageEvent.HitResult.ImpactPoint = Shooter->GetActorLocation();
	TestEqual(
		TEXT("Eligible enemy weapon damage is fully rejected by Shooter"),
		ApplyDamageRequest(Shooter, 25.0f, WeaponDamageEvent, nullptr, Enemy),
		0.0f);
	TestEqual(TEXT("Reflected weapon damage preserves Shooter Health"), Shooter->GetCurHealth(), 100.0f);
	TestEqual(TEXT("Reflected weapon damage applies the same amount to the source"), Enemy->GetCurrentHealth(), 75.0f);

	FOutlierDamageRequest ExplosionDamageEvent;
	ExplosionDamageEvent.DamageTag = OutlierGameplayTags::Damage::Explosion();
	ExplosionDamageEvent.DamageOrigin = Enemy->GetActorLocation();
	ExplosionDamageEvent.HitResult.ImpactPoint = Shooter->GetActorLocation();
	TestEqual(
		TEXT("Eligible enemy explosion damage is also reflected"),
		ApplyDamageRequest(Shooter, 10.0f, ExplosionDamageEvent, nullptr, Enemy),
		0.0f);
	TestEqual(TEXT("Reflected explosion applies the same amount to the source"), Enemy->GetCurrentHealth(), 65.0f);

	FOutlierShooterSuitConfig UpgradedConfig = ShooterASC->GetShooterSuitConfig();
	UpgradedConfig.BulletReflection.ReflectDamageMult = 1.4f;
	TestTrue(TEXT("First reflection upgrade updates the damage multiplier"),
		ShooterASC->UpdateShooterSuitConfig(UpgradedConfig));
	ApplyDamageRequest(Shooter, 5.0f, WeaponDamageEvent, nullptr, Enemy);
	TestEqual(TEXT("140% reflection returns 7 damage for a 5 damage hit"), Enemy->GetCurrentHealth(), 58.0f);
	// 이후 기존 피해 판정 검증은 동일한 체력 기준을 사용한다.
	EnemyASC->SetNumericAttributeBase(UOutlierVitalAttributeSet::GetHealthAttribute(), 65.0f);
	UpgradedConfig.BulletReflection.ReflectDamageMult = 2.0f;
	TestTrue(
		TEXT("Bullet Reflection damage multiplier updates in the ASC config cache"),
		ShooterASC->UpdateShooterSuitConfig(UpgradedConfig));

	FOutlierDamageRequest FriendlyDamageEvent = WeaponDamageEvent;
	FriendlyDamageEvent.DamageOrigin = Partner->GetActorLocation();
	TestEqual(
		TEXT("Friendly weapon damage is reflected without a team restriction"),
		ApplyDamageRequest(Shooter, 5.0f, FriendlyDamageEvent, nullptr, Partner),
		0.0f);
	TestEqual(TEXT("Reflected friendly damage preserves Shooter Health"), Shooter->GetCurHealth(), 100.0f);
	TestEqual(
		TEXT("Reflected damage uses the multiplier cached by the ASC"),
		Partner->GetVitalAttributeSet()->GetHealth(),
		90.0f);

	FOutlierDamageRequest ReflectedDamageEvent = WeaponDamageEvent;
	ReflectedDamageEvent.bReflectedDamage = true;
	TestEqual(
		TEXT("Already-reflected damage cannot recurse through Bullet Reflection"),
		ApplyDamageRequest(Shooter, 5.0f, ReflectedDamageEvent, nullptr, Enemy),
		5.0f);
	TestEqual(TEXT("Non-recursive reflected damage follows the normal damage path"), Shooter->GetCurHealth(), 95.0f);

	FOutlierDamageRequest OutOfRangeDamageEvent = WeaponDamageEvent;
	OutOfRangeDamageEvent.DamageOrigin = FVector(2500.0f, 0.0f, 0.0f);
	TestEqual(
		TEXT("Enemy damage outside the configured 20 meter radius is not reflected"),
		ApplyDamageRequest(Shooter, 5.0f, OutOfRangeDamageEvent, nullptr, Enemy),
		5.0f);
	TestEqual(TEXT("Out-of-range damage reaches Shooter Health"), Shooter->GetCurHealth(), 90.0f);

	TestTrue(TEXT("Gameplay end removes Bullet Reflection"), Shooter->EndActiveBulletReflection(true));
	TestFalse(TEXT("Bullet Reflection state is removed on end"), Shooter->IsBulletReflecting());
	TestTrue(
		TEXT("Full configured cooldown starts after Bullet Reflection ends"),
		ShooterASC->IsShooterBulletReflectionCooldownActive());
	TestTrue(
		TEXT("Bullet Reflection cooldown is approximately 20 seconds"),
		ShooterASC->GetShooterBulletReflectionCooldownRemaining() > 19.0f);

	FGameplayTagContainer ReflectionCooldownTags;
	ReflectionCooldownTags.AddTag(OutlierGameplayTags::Cooldown::Shooter::BulletReflection());
	TestEqual(
		TEXT("Fixture removes the first exact Bullet Reflection cooldown"),
		ShooterASC->RemoveActiveEffectsWithGrantedTags(ReflectionCooldownTags),
		1);
	TestTrue(
		TEXT("Bullet Reflection reactivates after cooldown removal"),
		ShooterASC->TryActivateShooterSuitAbility(
			OutlierGameplayTags::Ability::Shooter::BulletReflection()));
	for (int32 TickIndex = 0; TickIndex < 210; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 0.02f);
	}
	TestFalse(TEXT("Natural four-second expiry removes Bullet Reflection"), Shooter->IsBulletReflecting());
	TestTrue(
		TEXT("Natural expiry starts the full configured cooldown"),
		ShooterASC->IsShooterBulletReflectionCooldownActive());

	Shooter->Destroy(true);
	Partner->Destroy(true);
	Enemy->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasShooterWeaponOverchargeTest,
	"Outlier.GAS.ShooterSuit.WeaponOvercharge",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasShooterWeaponOverchargeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(
		nullptr, UWorld::StaticClass(), NAME_None, EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Weapon Overcharge world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	World->SetGameInstance(NewObject<UGameInstance>(GEngine));
	TestTrue(TEXT("Weapon Overcharge world creates an authority game mode"), World->SetGameMode(FURL()));
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(
		nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	UClass* RifleClass = LoadClass<ARangedWeaponBase>(
		nullptr, TEXT("/Game/Blueprints/Weapon/BP_Rifle.BP_Rifle_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActor<AShooterCharacter>(ShooterClass) : nullptr;
	APartnerCharacter* Partner = PartnerClass ? World->SpawnActor<APartnerCharacter>(PartnerClass) : nullptr;
	ARangedWeaponBase* Rifle = RifleClass ? World->SpawnActor<ARangedWeaponBase>(RifleClass) : nullptr;
	if (!TestNotNull(TEXT("Shooter spawns for Weapon Overcharge"), Shooter)
		|| !TestNotNull(TEXT("Partner spawns for Weapon Overcharge"), Partner)
		|| !TestNotNull(TEXT("Primary rifle spawns for Weapon Overcharge"), Rifle))
	{
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	if (!Shooter->HasActorBegunPlay()) Shooter->DispatchBeginPlay();
	if (!Partner->HasActorBegunPlay()) Partner->DispatchBeginPlay();
	if (!Rifle->HasActorBegunPlay()) Rifle->DispatchBeginPlay();
	Shooter->SetPartnerCharacter(Partner);
	Partner->SetShooterCharacter(Shooter);

	UOutlierAbilitySystemComponent* ShooterASC = Shooter->GetOutlierAbilitySystemComponent();
	UOutlierAbilitySystemComponent* PartnerASC = Partner->GetOutlierAbilitySystemComponent();
	ShooterASC->InitializeForPawn(Shooter);
	PartnerASC->InitializeForPawn(Partner);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxShieldAttribute(), 100.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(), 40.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetMaxPartnerShieldAttribute(), 5.0f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 5.0f);
	TestTrue(TEXT("Weapon Overcharge fixture acquires the suit and ability grant"),
		PrepareShooterSuitTest(Shooter, OutlierGameplayTags::Ability::Shooter::WeaponOvercharge()));
	TestTrue(TEXT("Weapon Overcharge fixture applies Suit presentation"), Shooter->SetSuitPresentation(true));
	FOutlierShooterSuitConfig OverchargeConfig = ShooterASC->GetShooterSuitConfig();
	OverchargeConfig.WeaponOvercharge.CooldownSeconds = 25.0f;
	TestTrue(TEXT("Weapon Overcharge fixture configures its cooldown"), ShooterASC->UpdateShooterSuitConfig(OverchargeConfig));

	TestFalse(
		TEXT("Weapon Overcharge rejects activation without a primary rifle"),
		ShooterASC->TryActivateShooterSuitAbility(
			OutlierGameplayTags::Ability::Shooter::WeaponOvercharge()));
	Shooter->EquipWeapon(Rifle);
	TestEqual(TEXT("Rifle is equipped as the primary weapon"), Shooter->GetWeaponMode(), EWeaponMode::Primary);
	const FActiveGameplayEffectHandle PartnerRebootHandle = PartnerASC->ApplyRebootStateToSelf(1.0f);
	TestTrue(TEXT("Partner Reboot fixture effect is applied"), PartnerRebootHandle.IsValid());
	TestTrue(
		TEXT("Partner Reboot disables the Shooter suit even inside the distance boundary"),
		Shooter->IsShooterSuitUseDisabled());
	const TArray<FGameplayTag> SuitAbilitiesBlockedByPartnerReboot = {
		OutlierGameplayTags::Ability::Shooter::QuantumLeap(),
		OutlierGameplayTags::Ability::Shooter::BulletReflection(),
		OutlierGameplayTags::Ability::Shooter::WeaponOvercharge(),
		OutlierGameplayTags::Ability::Shooter::Stealth()
	};
	for (const FGameplayTag& AbilityTag : SuitAbilitiesBlockedByPartnerReboot)
	{
		TestFalse(
			*FString::Printf(TEXT("Partner Reboot blocks %s"), *AbilityTag.ToString()),
			ShooterASC->TryActivateShooterSuitAbility(AbilityTag));
	}
	TestTrue(
		TEXT("Partner Reboot fixture effect is removed"),
		PartnerASC->RemoveActiveEffectFromSelf(PartnerRebootHandle));
	TestFalse(
		TEXT("Removing Partner Reboot restores Shooter suit availability inside the boundary"),
		Shooter->IsShooterSuitUseDisabled());
	Rifle->ConsumeAmmo();
	Rifle->BeginReload();
	TestTrue(TEXT("Fixture begins a rifle reload"), Rifle->IsReloading());
	const float BaseSpread = Rifle->GetCurrentSpread();
	TestTrue(
		TEXT("Weapon Overcharge activates with a primary rifle and valid Partner"),
		ShooterASC->TryActivateShooterSuitAbility(
			OutlierGameplayTags::Ability::Shooter::WeaponOvercharge()));
	TestTrue(TEXT("Weapon Overcharge grants its exact state"), Shooter->IsWeaponOvercharged());
	TestFalse(TEXT("Activation cancels the in-progress reload"), Rifle->IsReloading());
	TestEqual(TEXT("Activation immediately fills the magazine"), Rifle->GetCurrentAmmo(), Rifle->GetMagazineSize());
	TestEqual(TEXT("Activation preserves the existing base Shield"), Shooter->GetCurShield(), 40.0f);
	TestEqual(TEXT("Activation preserves Partner Shield"), Shooter->GetCurPartnerShield(), 5.0f);
	TestFalse(TEXT("Reload input is ignored while overcharged"), Rifle->CanReload());
	Rifle->ConsumeAmmo();
	TestEqual(TEXT("Shots do not consume magazine ammo while overcharged"), Rifle->GetCurrentAmmo(), Rifle->GetMagazineSize());
	TestTrue(
		TEXT("Active overcharge applies the configured spread multiplier"),
		FMath::IsNearlyEqual(Rifle->GetCurrentSpread(), BaseSpread * 0.5f, 0.01f));
	TestFalse(
		TEXT("Active Weapon Overcharge blocks other suit abilities"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	TestFalse(
		TEXT("Weapon Overcharge cooldown does not run while active"),
		ShooterASC->IsShooterWeaponOverchargeCooldownActive());

	for (int32 TickIndex = 0; TickIndex < 24; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 0.05f);
	}
	TestEqual(TEXT("Shield drain consumes Partner Shield first"), Shooter->GetCurPartnerShield(), 0.0f);
	TestTrue(
		TEXT("Shield drain continues from the pre-activation base Shield after Partner Shield"),
		Shooter->GetCurShield() < 32.0f && Shooter->GetCurShield() > 28.0f);

	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(), 0.25f);
	ShooterASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetPartnerShieldAttribute(), 0.25f);
	++GFrameCounter;
	World->Tick(LEVELTICK_All, 0.05f);
	TestEqual(TEXT("Weapon Overcharge still depletes Partner Shield"), Shooter->GetCurPartnerShield(), 0.0f);
	TestEqual(TEXT("Weapon Overcharge still depletes base Shield"), Shooter->GetCurShield(), 0.0f);
	TestTrue(TEXT("Shield depletion does not end Weapon Overcharge early"), Shooter->IsWeaponOvercharged());
	TestFalse(
		TEXT("Weapon Overcharge cooldown does not start on Shield depletion"),
		ShooterASC->IsShooterWeaponOverchargeCooldownActive());

	for (int32 TickIndex = 0; TickIndex < 100; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 0.05f);
	}
	TestTrue(TEXT("Weapon Overcharge remains active until its configured duration"), Shooter->IsWeaponOvercharged());
	TestEqual(TEXT("Natural Shield recovery remains blocked while overcharged"), Shooter->GetCurShield(), 0.0f);

	for (int32 TickIndex = 0; TickIndex < 40; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 0.05f);
	}
	TestFalse(TEXT("Natural eight-second expiry removes Weapon Overcharge"), Shooter->IsWeaponOvercharged());
	TestTrue(
		TEXT("Natural expiry starts the full configured cooldown"),
		ShooterASC->IsShooterWeaponOverchargeCooldownActive());
	TestTrue(
		TEXT("Weapon Overcharge cooldown is approximately 25 seconds"),
		ShooterASC->GetShooterWeaponOverchargeCooldownRemaining() > 24.0f);

	Rifle->Destroy(true);
	Shooter->Destroy(true);
	Partner->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOutlierGasShooterQuantumLeapTest,
	"Outlier.GAS.ShooterSuit.QuantumLeap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierGasShooterQuantumLeapTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FName WorldName = MakeUniqueObjectName(
		nullptr, UWorld::StaticClass(), NAME_None, EUniqueObjectNameOptions::GloballyUnique);
	FWorldContext& WorldContext = GEngine->CreateNewWorldContext(EWorldType::Game);
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
	if (!TestNotNull(TEXT("Transient Quantum Leap world is created"), World))
	{
		GEngine->DestroyWorldContext(World);
		return false;
	}
	World->AddToRoot();
	WorldContext.SetCurrentWorld(World);
	UGameInstance* QuantumLeapInstance = NewObject<UGameInstance>(GEngine);
	World->SetGameInstance(QuantumLeapInstance);
	// 프로젝트 기본 GameMode 에셋 유무와 무관하게 능력 검증용 월드를 만든다.
	QuantumLeapInstance->Init();
	World->CreateAISystem();
	FURL TestURL;
	TestURL.AddOption(TEXT("game=/Script/Engine.GameModeBase"));
	TestTrue(TEXT("Quantum Leap world creates an authority game mode"), World->SetGameMode(TestURL));
	World->InitializeActorsForPlay(FURL());

	UClass* ShooterClass = LoadClass<AShooterCharacter>(
		nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PartnerClass = LoadClass<APartnerCharacter>(
		nullptr, TEXT("/Game/Blueprints/Partner/BP_PartnerCharacter.BP_PartnerCharacter_C"));
	AShooterCharacter* Shooter = ShooterClass ? World->SpawnActor<AShooterCharacter>(ShooterClass) : nullptr;
	APartnerCharacter* Partner = PartnerClass ? World->SpawnActor<APartnerCharacter>(PartnerClass) : nullptr;
	if (!TestNotNull(TEXT("Shooter spawns for Quantum Leap"), Shooter)
		|| !TestNotNull(TEXT("Partner spawns for Quantum Leap"), Partner))
	{
		World->DestroyWorld(true);
		QuantumLeapInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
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
	Shooter->SetPartnerCharacter(Partner);
	Partner->SetShooterCharacter(Shooter);
	Partner->SetActorEnableCollision(false);
	Shooter->SetActorLocationAndRotation(FVector::ZeroVector, FRotator(0.0f, 45.0f, 0.0f));
	Partner->SetActorLocationAndRotation(FVector(300.0f, 0.0f, 0.0f), FRotator::ZeroRotator);
	// 충전/무적 시간은 실제 World Tick으로 진행하되, 무조종 Pawn의 낙하는 분리한다.
	Shooter->GetCharacterMovement()->SetComponentTickEnabled(false);
	Partner->GetCharacterMovement()->SetComponentTickEnabled(false);
	AActor* Floor = World->SpawnActor<AActor>();
	UBoxComponent* FloorBox = NewObject<UBoxComponent>(Floor);
	Floor->SetRootComponent(FloorBox);
	FloorBox->SetBoxExtent(FVector(3000.0f, 3000.0f, 10.0f));
	FloorBox->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	FloorBox->SetCollisionObjectType(ECC_WorldStatic);
	FloorBox->SetCollisionResponseToAllChannels(ECR_Block);
	FloorBox->RegisterComponent();
	FloorBox->SetWorldLocation(FVector(0, 0, -Shooter->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() - 12));
	const auto CompleteQueries = [World]()
	{
		// 안전한 목적지를 받은 뒤에만 시전/무적이 시작된다. 여기서는 시전 시간을 진행하지 않는다.
		for (int32 Index = 0; Index < 100; ++Index)
			UEnvQueryManager::GetCurrent(World)->Tick(0.01f);
	};

	UOutlierAbilitySystemComponent* ShooterASC = Shooter->GetOutlierAbilitySystemComponent();
	UOutlierAbilitySystemComponent* PartnerASC = Partner->GetOutlierAbilitySystemComponent();
	ShooterASC->InitializeForPawn(Shooter);
	PartnerASC->InitializeForPawn(Partner);
	TestEqual(TEXT("Four implemented Shooter suit abilities are granted exactly once"), ShooterASC->GetGrantedShooterSuitAbilityCount(), 4);

	// 실제 발동 조건인 슈트 획득과 Grant 태그를 준비한다. BP의 초기 업그레이드에는 의존하지 않는다.
	AOutlierPlayerState* PlayerState = World->SpawnActor<AOutlierPlayerState>();
	if (!TestNotNull(TEXT("Quantum Leap fixture creates a PlayerState"), PlayerState)
		|| !TestTrue(TEXT("Quantum Leap fixture has configured suit abilities"), ShooterASC->IsShooterSuitConfigured()))
	{
		World->DestroyWorld(true);
		QuantumLeapInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}
	Shooter->SetPlayerState(PlayerState);
	PlayerState->SetAcquiredSuit(true);
	ShooterASC->AddLooseGameplayTag(OutlierGameplayTags::Ability::Shooter::QuantumLeap());
	ShooterASC->AddLooseGameplayTag(OutlierGameplayTags::Ability::Shooter::Stealth());

	// 거리와 시간 경계는 고정해 DT 밸런스 수정이 기능 검증 결과를 바꾸지 않게 한다.
	FOutlierShooterSuitConfig TestConfig = ShooterASC->GetShooterSuitConfig();
	TestConfig.MaxPartnerDistance = 500.0f;
	TestConfig.QuantumLeap.DurationSeconds = 1.0f;
	TestConfig.QuantumLeap.CastTimeSeconds = 1.0f;
	TestConfig.QuantumLeap.CooldownSeconds = 8.0f;
	TestConfig.QuantumLeap.PartnerOffset = 50.0f;
	if (!TestTrue(TEXT("Quantum Leap fixture applies fixed tuning"), ShooterASC->UpdateShooterSuitConfig(TestConfig))
		|| !TestTrue(TEXT("Quantum Leap fixture has a usable acquired suit"), Shooter->IsSuitUsable()))
	{
		World->DestroyWorld(true);
		QuantumLeapInstance->Shutdown();
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
		return false;
	}

	AActor* Blocker = World->SpawnActor<AActor>();
	UBoxComponent* BlockingBox = Blocker ? NewObject<UBoxComponent>(Blocker) : nullptr;
	if (TestNotNull(TEXT("Blocked-destination fixture is created"), Blocker)
		&& TestNotNull(TEXT("Blocked-destination collision is created"), BlockingBox))
	{
		Blocker->SetRootComponent(BlockingBox);
		BlockingBox->SetBoxExtent(FVector(360.0f, 360.0f, 600.0f));
		BlockingBox->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		BlockingBox->SetCollisionResponseToAllChannels(ECR_Block);
		BlockingBox->RegisterComponent();
		Blocker->SetActorLocation(Partner->GetActorLocation());
	}
	World->GetPhysicsScene()->ProcessDeferredCreatePhysicsState();
	World->GetPhysicsScene()->Flush();
	TestTrue(
		TEXT("A valid Quantum Leap input reaches the authoritative attempt even when all destinations are blocked"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	TestFalse(
		TEXT("Blocked Quantum Leap ends without leaving damage immunity active"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(TEXT("Blocked Quantum Leap does not start a recharge cooldown"), ShooterASC->IsShooterQuantumLeapCooldownActive());
	TestEqual(TEXT("Blocked Quantum Leap preserves its available charge"),
		ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 1);
	TestTrue(TEXT("Blocked Quantum Leap starts a separate retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());
	const float FailureDelay = ShooterASC->GetTimedCooldownRemaining(
		OutlierGameplayTags::Cooldown::Shooter::QuantumLeapRetry(), Shooter);
	TestTrue(TEXT("Quantum Leap failure delay is 0.5 seconds"), FailureDelay > 0.49f && FailureDelay <= 0.5f);
	TestFalse(TEXT("Retry delay blocks another attempt"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	const auto TickWorld = [World](int32 Count)
	{
		for (int32 Index = 0; Index < Count; ++Index)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 0.02f);
		}
	};
	TickWorld(30);
	TestFalse(TEXT("Retry delay expires without repeated input extending it"), ShooterASC->IsShooterQuantumLeapRetryActive());

	FGameplayTagContainer QuantumCooldownTags;
	QuantumCooldownTags.AddTag(OutlierGameplayTags::Cooldown::Shooter::QuantumLeap());
	if (Blocker)
	{
		Blocker->SetActorEnableCollision(false);
		Blocker->Destroy();
	}

	const FVector SnapshotAnchor = Partner->GetActorLocation();
	const FRotator PreservedRotation = Shooter->GetActorRotation();
	TestTrue(
		TEXT("Quantum Leap starts when the Partner is in range and a destination is clear"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	TestTrue(
		TEXT("Quantum Leap grants exact damage immunity during its cast"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(
		TEXT("An active Quantum Leap blocks Stealth through the shared suit exclusion"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::Stealth()));
	TestFalse(
		TEXT("Damage is rejected while Quantum Leap is casting"),
		ShooterASC->ApplyDamageToSelf(10.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	Partner->SetActorLocation(FVector(400.0f, 0.0f, 0.0f));
	for (int32 TickIndex = 0; TickIndex < 55; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 0.02f);
	}
	TestTrue(
		TEXT("Quantum Leap uses the Partner position captured when the cast started"),
		FVector::Dist2D(Shooter->GetActorLocation(), SnapshotAnchor) <= 200.1f
			&& Shooter->GetActorLocation().X < SnapshotAnchor.X);
	TestTrue(TEXT("Quantum Leap preserves Shooter facing"), Shooter->GetActorRotation().Equals(PreservedRotation, 0.01f));
	TestFalse(
		TEXT("Quantum Leap removes its exact damage immunity after relocation"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestTrue(TEXT("Successful Quantum Leap starts its full cooldown"), ShooterASC->IsShooterQuantumLeapCooldownActive());
	TestEqual(TEXT("Only successful relocation consumes the single charge"),
		ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 0);
	TestTrue(
		TEXT("Successful Quantum Leap cooldown is approximately 8 seconds"),
		ShooterASC->GetShooterQuantumLeapCooldownRemaining() > 7.0f);
	TestFalse(
		TEXT("Quantum Leap cooldown blocks reactivation"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));

	TestEqual(
		TEXT("Test fixture removes the successful Quantum Leap cooldown"),
		ShooterASC->RemoveActiveEffectsWithGrantedTags(QuantumCooldownTags),
		1);
	TestEqual(TEXT("Administrative cooldown removal restores readiness without a recovery event"),
		ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 1);

	// 짧은 실제 도약 두 번으로 '충전 중 잔여 1회 사용'까지 발동 경계를 검증한다.
	const FGameplayTag DoubleChargeTag = OutlierGameplayTags::Upgrade::Shooter::QuantumLeap::DoubleCharge();
	FOutlierShooterSuitConfig ChargeConfig = TestConfig;
	ChargeConfig.QuantumLeap.CastTimeSeconds = 0.1f;
	ChargeConfig.QuantumLeap.CooldownSeconds = 0.8f;
	TestTrue(TEXT("Sequential recharge fixture applies short fixed timings"), ShooterASC->UpdateShooterSuitConfig(ChargeConfig));
	ShooterASC->AddLooseGameplayTag(DoubleChargeTag);
	TestEqual(TEXT("Double Charge increases maximum to two"), ShooterASC->GetShooterQuantumLeapChargeState().MaxCharges, 2);
	TestEqual(TEXT("Acquiring Double Charge while ready immediately supplies two charges"),
		ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 2);
	TestTrue(TEXT("First charged leap activates"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	TestEqual(TEXT("Cast start does not consume a charge before relocation succeeds"),
		ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 2);
	TickWorld(10);
	TestEqual(TEXT("First successful charged leap leaves one use"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 1);
	const float FirstRechargeStart = ShooterASC->GetShooterQuantumLeapChargeState().RechargeStartServerTime;
	const uint32 RecoveryBeforeUse = ShooterASC->GetShooterQuantumLeapChargeState().RecoverySerial;
	TestTrue(TEXT("Remaining charge activates while a recharge is running"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	TickWorld(10);
	TestEqual(TEXT("Second success exhausts the two charges"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 0);
	TestEqual(TEXT("Second success preserves the original recharge start"),
		ShooterASC->GetShooterQuantumLeapChargeState().RechargeStartServerTime, FirstRechargeStart);
	TestEqual(TEXT("Spending a charge does not signal charge recovery"),
		ShooterASC->GetShooterQuantumLeapChargeState().RecoverySerial, RecoveryBeforeUse);
	TestFalse(TEXT("Zero charges reject a further leap"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	TestFalse(TEXT("Charge exhaustion rejects input without adding a retry penalty"), ShooterASC->IsShooterQuantumLeapRetryActive());

	// 현재 주기는 0.8초를 유지하고, 변경된 쿨타임은 다음 1회 충전부터 사용한다.
	ChargeConfig.QuantumLeap.CooldownSeconds = 0.4f;
	TestTrue(TEXT("Cooldown tuning updates during recharge"), ShooterASC->UpdateShooterSuitConfig(ChargeConfig));
	TestEqual(TEXT("Reprojection does not grant another charge"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 0);
	TestEqual(TEXT("Cooldown changes do not replace the active cycle duration"),
		ShooterASC->GetShooterQuantumLeapChargeState().RechargeDuration, 0.8f);
	TickWorld(35);
	TestEqual(TEXT("One completed cycle restores exactly one charge"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 1);
	TestEqual(TEXT("A completed cycle advances the recovery event serial once"),
		ShooterASC->GetShooterQuantumLeapChargeState().RecoverySerial, RecoveryBeforeUse + 1);
	TestEqual(TEXT("Next sequential cycle uses the changed cooldown duration"),
		ShooterASC->GetShooterQuantumLeapChargeState().RechargeDuration, 0.4f);
	TestTrue(TEXT("A missing second charge keeps recharge active"), ShooterASC->IsShooterQuantumLeapCooldownActive());
	TickWorld(25);
	TestEqual(TEXT("Second cycle restores full charges"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 2);
	TestEqual(TEXT("Two cycles produce two recovery events"),
		ShooterASC->GetShooterQuantumLeapChargeState().RecoverySerial, RecoveryBeforeUse + 2);
	TestFalse(TEXT("Recharge stops at full capacity"), ShooterASC->IsShooterQuantumLeapCooldownActive());
	TestEqual(TEXT("Full capacity clears the HUD recharge duration"), ShooterASC->GetShooterQuantumLeapChargeState().RechargeDuration, 0.0f);

	// 기본 1회가 충전 중일 때 업그레이드하면 1회만 지급하고 기존 주기는 보존한다.
	ShooterASC->RemoveLooseGameplayTag(DoubleChargeTag);
	ShooterASC->ResetShooterQuantumLeapTransientState();
	TestEqual(TEXT("Removing Double Charge returns maximum capacity to one"), ShooterASC->GetShooterQuantumLeapChargeState().MaxCharges, 1);
	TestTrue(TEXT("Single-charge fixture starts a successful-use recharge"), ShooterASC->CommitShooterQuantumLeapCooldown());
	TickWorld(5);
	const float RechargeStartBeforeUpgrade = ShooterASC->GetShooterQuantumLeapChargeState().RechargeStartServerTime;
	const uint32 RecoveryBeforeUpgrade = ShooterASC->GetShooterQuantumLeapChargeState().RecoverySerial;
	ShooterASC->AddLooseGameplayTag(DoubleChargeTag);
	TestEqual(TEXT("Acquiring Double Charge during recharge supplies one immediate use"),
		ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 1);
	TestEqual(TEXT("Capacity increase preserves the existing recharge start"),
		ShooterASC->GetShooterQuantumLeapChargeState().RechargeStartServerTime, RechargeStartBeforeUpgrade);
	TestEqual(TEXT("Capacity reward is not a timed recovery event"),
		ShooterASC->GetShooterQuantumLeapChargeState().RecoverySerial, RecoveryBeforeUpgrade);
	TestTrue(TEXT("Upgrade reprojection succeeds during recharge"), ShooterASC->UpdateShooterSuitConfig(ChargeConfig));
	TestEqual(TEXT("Repeated projection does not repeat the capacity reward"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 1);
	TestTrue(TEXT("Failure retry can coexist with recharge and a remaining charge"), ShooterASC->CommitShooterQuantumLeapRetryDelay());
	TestEqual(TEXT("Failure retry preserves the available charge"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 1);
	TestEqual(TEXT("Failure retry preserves the active cycle start"),
		ShooterASC->GetShooterQuantumLeapChargeState().RechargeStartServerTime, RechargeStartBeforeUpgrade);
	TickWorld(17);
	TestTrue(TEXT("Retry remains active when the prior recharge completes"), ShooterASC->IsShooterQuantumLeapRetryActive());
	TestEqual(TEXT("Recharge still restores capacity during a failure retry"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 2);
	TestEqual(TEXT("Recovery during retry still produces a HUD recovery event"),
		ShooterASC->GetShooterQuantumLeapChargeState().RecoverySerial, RecoveryBeforeUpgrade + 1);

	// 0초 설정은 충전을 즉시 반환하고 재충전 효과/콜백을 남기지 않는다.
	ShooterASC->ResetShooterQuantumLeapTransientState();
	ChargeConfig.QuantumLeap.CooldownSeconds = 0.0f;
	TestTrue(TEXT("Zero recharge duration remains valid"), ShooterASC->UpdateShooterSuitConfig(ChargeConfig));
	TestTrue(TEXT("Zero-duration recharge still accepts a successful use"), ShooterASC->CommitShooterQuantumLeapCooldown());
	TestEqual(TEXT("Zero-duration recharge returns immediately to full capacity"), ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges, 2);
	TestFalse(TEXT("Zero-duration recharge leaves no running cooldown"), ShooterASC->IsShooterQuantumLeapCooldownActive());
	ShooterASC->RemoveLooseGameplayTag(DoubleChargeTag);
	ShooterASC->ResetShooterQuantumLeapTransientState();
	TestTrue(TEXT("Original timings are restored for immunity and failure coverage"), ShooterASC->UpdateShooterSuitConfig(TestConfig));

	// 시전 시간을 짧게 해 이전 무적이 남은 동안 두 번째 도약을 성공시킨다.
	FOutlierShooterSuitConfig UpgradedConfig = ShooterASC->GetShooterSuitConfig();
	UpgradedConfig.QuantumLeap.DurationSeconds = 1.0f;
	UpgradedConfig.QuantumLeap.CastTimeSeconds = 0.1f;
	TestTrue(TEXT("Quantum Leap test config updates without granting another ability"), ShooterASC->UpdateShooterSuitConfig(UpgradedConfig));
	ShooterASC->AddLooseGameplayTag(OutlierGameplayTags::Upgrade::Shooter::QuantumLeap::InvincibleAfterLeap());
	TestTrue(TEXT("Upgraded Quantum Leap starts"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	TickWorld(10);
	TestFalse(TEXT("Post-success immunity outlives the cast state"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::QuantumLeaping()));
	TestTrue(TEXT("Upgraded Quantum Leap retains immunity after success"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(TEXT("Post-success immunity rejects damage"),
		ShooterASC->ApplyDamageToSelf(10.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	TickWorld(25);
	ShooterASC->RemoveActiveEffectsWithGrantedTags(QuantumCooldownTags);
	TestTrue(TEXT("A second leap can refresh the previous success immunity"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	TickWorld(30);
	TestTrue(TEXT("Refreshed immunity survives the first leap's original expiry"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TickWorld(30);
	TestFalse(TEXT("Refresh resets to one second instead of adding remaining duration"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestTrue(TEXT("Damage is accepted after post-success immunity expires"),
		ShooterASC->ApplyDamageToSelf(1.0f, nullptr, Shooter, OutlierGameplayTags::Damage::Weapon()));
	ShooterASC->RemoveActiveEffectsWithGrantedTags(QuantumCooldownTags);

	const FActiveGameplayEffectHandle OtherImmunity = ShooterASC->ApplyDamageImmuneStateToSelf();
	ShooterASC->RefreshShooterQuantumLeapImmunity();
	ShooterASC->RefreshShooterQuantumLeapImmunity();
	TickWorld(55);
	TestNotNull(TEXT("Expiry and refresh preserve unrelated immunity"), ShooterASC->GetActiveGameplayEffect(OtherImmunity));
	ShooterASC->RemoveActiveEffectFromSelf(OtherImmunity);
	TestFalse(TEXT("An unrelated immunity cannot hide a leaked leap effect after expiry"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	const FActiveGameplayEffectHandle CleanupOtherImmunity = ShooterASC->ApplyDamageImmuneStateToSelf();
	ShooterASC->RefreshShooterQuantumLeapImmunity();
	TestTrue(TEXT("Retry delay can coexist with a recharge cooldown"), ShooterASC->CommitShooterQuantumLeapCooldown());
	const float RechargeBeforeFailure = ShooterASC->GetShooterQuantumLeapCooldownRemaining();
	TestTrue(TEXT("Independent failure delay commits without replacing recharge"), ShooterASC->CommitShooterQuantumLeapRetryDelay());
	TestEqual(TEXT("Failure leaves the existing recharge time unchanged"),
		ShooterASC->GetShooterQuantumLeapCooldownRemaining(), RechargeBeforeFailure);
	ShooterASC->ResetShooterQuantumLeapTransientState();
	TestFalse(TEXT("Lifecycle cleanup removes the tracked retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());
	TestNotNull(TEXT("Lifecycle cleanup preserves unrelated immunity"), ShooterASC->GetActiveGameplayEffect(CleanupOtherImmunity));
	ShooterASC->RemoveActiveEffectFromSelf(CleanupOtherImmunity);
	TestFalse(TEXT("Lifecycle cleanup leaves no leap immunity behind"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(TEXT("Lifecycle cleanup removes the tracked recharge cooldown"), ShooterASC->IsShooterQuantumLeapCooldownActive());
	TestEqual(TEXT("Lifecycle cleanup resets charges to current capacity"),
		ShooterASC->GetShooterQuantumLeapChargeState().CurrentCharges,
		ShooterASC->GetShooterQuantumLeapChargeState().MaxCharges);

	TestTrue(TEXT("Upgraded leap starts for failed-cast coverage"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	Partner->SetActorLocation(FVector(2000.0f, 0.0f, 0.0f));
	TickWorld(10);
	TestFalse(TEXT("Failed upgraded leap does not grant post-success immunity"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestTrue(TEXT("Leaving range during a cast starts the retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());
	TestFalse(TEXT("Failed cast leaves the ability ready after retry instead of consuming its cooldown"),
		ShooterASC->IsShooterQuantumLeapCooldownActive());
	TickWorld(30);
	Shooter->SetActorLocation(FVector::ZeroVector);
	Partner->SetActorLocation(FVector(1000.0f, 0.0f, 0.0f));
	TestFalse(
		TEXT("Out-of-range Quantum Leap is rejected before an attempt starts"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	TestFalse(
		TEXT("An invalid out-of-range input does not start a failure cooldown"),
		ShooterASC->IsShooterQuantumLeapCooldownActive());
	TestFalse(TEXT("An invalid input does not start a retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());

	Partner->SetActorLocation(FVector(300.0f, 0.0f, 0.0f));
	TestTrue(TEXT("Quantum Leap starts for Partner reboot coverage"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	const FActiveGameplayEffectHandle RebootHandle = PartnerASC->ApplyRebootStateToSelf(0.25f);
	TestTrue(TEXT("Partner reboot starts"), RebootHandle.IsValid());
	TickWorld(10);
	TestTrue(TEXT("Partner reboot during a cast starts a retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());
	TestFalse(TEXT("Partner reboot grants no post-success immunity"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(TEXT("Partner reboot does not consume the success cooldown"), ShooterASC->IsShooterQuantumLeapCooldownActive());
	TickWorld(30);

	TestTrue(
		TEXT("Quantum Leap starts for Partner teardown cleanup coverage"),
		ShooterASC->TryActivateShooterSuitAbility(OutlierGameplayTags::Ability::Shooter::QuantumLeap()));
	CompleteQueries();
	TestTrue(
		TEXT("Teardown coverage starts with cast damage immunity"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	Partner->Destroy(true);
	TestFalse(
		TEXT("Partner teardown removes Quantum Leap cast damage immunity"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(
		TEXT("Partner teardown does not start a Quantum Leap cooldown"),
		ShooterASC->IsShooterQuantumLeapCooldownActive());
	TestFalse(TEXT("Partner teardown does not start a retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());
	for (int32 TickIndex = 0; TickIndex < 55; ++TickIndex)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 0.02f);
	}
	TestTrue(
		TEXT("Partner teardown leaves Shooter at the pre-cast location"),
		Shooter->GetActorLocation().Equals(FVector::ZeroVector, 1.0f));
	TestFalse(
		TEXT("Partner teardown remains cooldown-free after the former cast delay"),
		ShooterASC->IsShooterQuantumLeapCooldownActive());

	ShooterASC->RefreshShooterQuantumLeapImmunity();
	ShooterASC->CommitShooterQuantumLeapRetryDelay();
	TestTrue(TEXT("Pawn cleanup starts with an active post-success immunity effect"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestTrue(TEXT("Pawn cleanup starts with an active retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());
	ShooterASC->ClearForPawn(Shooter);
	TestFalse(TEXT("Pawn teardown clears post-success immunity"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(TEXT("Pawn teardown clears the retry effect"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::Cooldown::Shooter::QuantumLeapRetry()));
	ShooterASC->InitializeForPawn(Shooter);
	ShooterASC->RefreshShooterQuantumLeapImmunity();
	ShooterASC->CommitShooterQuantumLeapRetryDelay();
	TestTrue(TEXT("Death cleanup starts with an active post-success immunity effect"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestTrue(TEXT("Death cleanup starts with an active retry delay"), ShooterASC->IsShooterQuantumLeapRetryActive());
	TestTrue(TEXT("Death state applies during post-success immunity"), ShooterASC->ApplyDeadStateToSelf());
	TestFalse(TEXT("Death removes post-success immunity"),
		ShooterASC->HasMatchingGameplayTag(OutlierGameplayTags::State::DamageImmune()));
	TestFalse(TEXT("Death removes retry delay without starting another"), ShooterASC->IsShooterQuantumLeapRetryActive());

	Shooter->Destroy(true);
	GEngine->ShutdownWorldNetDriver(World);
	World->DestroyWorld(true);
	QuantumLeapInstance->Shutdown();
	World->SetPhysicsScene(nullptr);
	GEngine->DestroyWorldContext(World);
	World->RemoveFromRoot();
	return true;
}

#endif
