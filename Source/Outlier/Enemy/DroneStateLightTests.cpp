#if WITH_DEV_AUTOMATION_TESTS

#include "Enemy/VECDrone.h"
#include "Enemy/SelfDestructDrone.h"
#include "Components/SpotLightComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Enemy/VECDroneMovementComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Engine/Engine.h"
#include "EngineGlobals.h"
#include "Engine/World.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GAS/Cues/OutlierStunCueNotify.h"
#include "GameplayTags/OutlierGameplayTags.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "TimerManager.h"
#include "UObject/StrongObjectPtr.h"
#include <limits>

struct FDroneStateLightTestAccess
{
	static void DirtyMovement(AVECDrone& Drone)
	{
		auto* Flight = Drone.VECMovementComponent.Get();
		Flight->bMovementFeelInitialized = true;
		Flight->LastLocation = FVector(0, 0, -1000000);
		Flight->SmoothedVelocity = FVector(10000, 20000, -1000000);
		Flight->CurrentMeshPitch = 30.0f;
		Flight->CurrentMeshRoll = -20.0f;
		Flight->bMeshRotationInitialized = true;
		Flight->bVisualTiltInitialized = true;
		Flight->BaseMeshRelativeRotation = FRotator::ZeroRotator;
		Flight->ApplyMeshTilt();
		Drone.GetMesh()->SetRelativeLocation(FVector(-6453, -2255, -1000156));
		Drone.GetCharacterMovement()->bNetworkSmoothingComplete = false;
		Drone.GetCharacterMovement()->Velocity = FVector(1000, 500, -200);
	}
	static bool MovementHistoryIsReset(AVECDrone& Drone)
	{
		const auto* Flight = Drone.VECMovementComponent.Get();
		return !Flight->bMovementFeelInitialized && !Flight->bMeshRotationInitialized
			&& Flight->CurrentMeshPitch == 0 && Flight->CurrentMeshRoll == 0;
	}
	static void SampleStunShake(UVECDroneMovementComponent& Flight, double SecondsAfterStart)
	{
		Flight.UpdateStunShake(Flight.StunShakeStartedAt + SecondsAfterStart);
		Flight.ApplyMeshTilt();
	}
	static void BeginStunMovementPresentation(UVECDroneMovementComponent& Flight)
	{
		Flight.BeginPlay();
	}
	static void SampleStunRecovery(UVECDroneMovementComponent& Flight, double SecondsAfterStop)
	{
		Flight.UpdateStunShake(Flight.StunShakeStoppedAt + SecondsAfterStop);
		Flight.ApplyMeshTilt();
	}
	static double GetStunPeriod(const UVECDroneMovementComponent& Flight) { return Flight.StunShakePeriod; }
	static FVector2D GetStunTilt(const UVECDroneMovementComponent& Flight) { return Flight.StunShakeTilt; }
	static void ReceiveLocation(AVECDrone& Drone)
	{
		Drone.SetRole(ROLE_SimulatedProxy);
		Drone.GetReplicatedMovement_Mutable().Location = Drone.GetActorLocation();
		Drone.PostNetReceiveLocationAndRotation();
	}
	static void Configure(AVECDrone& Drone, const FDroneStateLightSettings& Settings)
	{
		Drone.NonCombatLightSettings = Settings;
		Drone.AlertLightSettings = Settings;
		Drone.CombatLightSettings = Settings;
		Drone.PossessedLightSettings = Settings;
	}
	static const FDroneStateLightSettings& SourceSettings(const AVECDrone& Drone) { return Drone.PossessedLightSettings; }
	static void Initialize(AVECDrone& Drone)
	{
		Drone.InitializeStateSpotLight();
		Drone.RefreshAbilitySystemActorInfo();
		Drone.GetOutlierAbilitySystemComponent()->InitializeVitalityToSelf(100.0f);
		Drone.BindGasVitalityObservers();
		Drone.bStateLightReady = true;
		Drone.RefreshStateSpotLight();
	}
	static USpotLightComponent& Light(AVECDrone& Drone) { return *Drone.StateSpotLight; }
	static void Refresh(AVECDrone& Drone) { Drone.RefreshStateSpotLight(); }
	static void ReceiveState(AVECDrone& Drone, EEnemyCombatState State)
	{
		// 클라이언트가 Actor 상태를 받은 뒤 실행하는 실제 경로를 사용한다.
		Drone.PreNetReceive();
		Drone.CombatState = State;
		Drone.PostNetReceive();
	}
	static void ReceivePossession(AVECDrone& Drone, bool bPossessed)
	{
		Drone.PreNetReceive();
		Drone.bIsPossessed = bPossessed;
		Drone.PostNetReceive();
	}
	static void EnablePossessedPulse(AVECDrone& Drone)
	{
		Drone.PossessedLightSettings.bPulseEnabled = true;
		Drone.PossessedLightSettings.MinIntensity = 0.0f;
		Drone.ResetStateSpotLight();
		Drone.RefreshStateSpotLight();
	}
	static void ReceiveHackEnd(AVECDrone& Drone, EEnemyHackEffectEndReason Reason)
	{
		// 종료 복제가 Health/소유권 복제보다 먼저 도착하는 경계에서도 원래 AI 색을 켜지 않는다.
		Drone.BeginHackEffect();
		Drone.PreNetReceive();
		Drone.EndHackEffect(Reason);
		Drone.PostNetReceive();
	}
	static bool HasPossessionCache(const AVECDrone& Drone) { return Drone.bAppliedStateLightPossessed; }
	static bool IsPulsing(AVECDrone& Drone)
	{
		return Drone.GetWorldTimerManager().IsTimerActive(Drone.StateLightPulseTimerHandle);
	}
	static double StartTime(const AVECDrone& Drone) { return Drone.StateLightPulseStartTime; }
	static void SampleAt(AVECDrone& Drone, double Elapsed)
	{
		Drone.StateLightPulseStartTime = Drone.GetWorld()->GetTimeSeconds() - Elapsed;
		Drone.UpdateStateLightPulse();
	}
	static void Apply(AVECDrone& Drone, const FDroneStateLightSettings& Settings)
	{
		Drone.ApplyStateLightSettings(Settings);
	}
	static void SetLease(AVECDrone& Drone, int32 Generation, int32 Lease, EEnemyPoolState State)
	{
		Drone.PreNetReceive();
		Drone.PoolGameplayGeneration = Generation;
		Drone.PoolLeaseSerial = Lease;
		Drone.PoolState = State;
		Drone.PostNetReceive();
	}
	static void SetEnabled(AVECDrone& Drone, bool bEnabled)
	{
		Drone.bUseStateSpotLight = bEnabled;
		Drone.RefreshStateSpotLight();
	}
	static void EndPresentation(AVECDrone& Drone)
	{
		Drone.EndPlay(EEndPlayReason::RemovedFromWorld);
	}
};

namespace
{
UClass* LoadDroneStunCueClass()
{
	return LoadClass<AOutlierStunCueNotify>(nullptr, TEXT("/Game/GameplayCues/GC_Stun.GC_Stun_C"));
}

struct FDroneStateLightWorld
{
	UWorld* World = nullptr;

	FDroneStateLightWorld()
	{
		if (!GEngine)
		{
			return;
		}
		World = UWorld::CreateWorld(EWorldType::Game, false,
			MakeUniqueObjectName(nullptr, UWorld::StaticClass(), TEXT("DroneStateLightTest")), GetTransientPackage());
		if (!World)
		{
			return;
		}
		World->AddToRoot();
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
	}
	~FDroneStateLightWorld()
	{
		if (!World)
		{
			return;
		}
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	}
	AVECDrone* Spawn(UClass* DroneClass = AVECDrone::StaticClass(), const FDroneStateLightSettings* Settings = nullptr)
	{
		FActorSpawnParameters SpawnParameters;
		SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AVECDrone* Drone = World
			? World->SpawnActor<AVECDrone>(DroneClass, FVector::ZeroVector, FRotator::ZeroRotator, SpawnParameters) : nullptr;
		if (Drone)
		{
			// BP 생성 이후의 설정을 준비한 뒤 실제 조명 초기화/상태 선택 경로로 검증한다.
			if (Settings) FDroneStateLightTestAccess::Configure(*Drone, *Settings);
			// 네이티브 드론은 조명을 생성하지 않는다. BP의 기존 컴포넌트에 해당하는 조명을 준비한다.
			USpotLightComponent* ExistingLight = NewObject<USpotLightComponent>(Drone, TEXT("SpotLight"));
			Drone->AddInstanceComponent(ExistingLight);
			ExistingLight->SetupAttachment(Drone->GetRootComponent());
			ExistingLight->SetRelativeLocation(FVector(10.0f, 20.0f, -30.0f));
			ExistingLight->RegisterComponent();
			FDroneStateLightTestAccess::Initialize(*Drone);
		}
		return Drone;
	}
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDroneStunShakeTest,
	"Outlier.Enemy.StunShake.CueTimingAndCleanup", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDroneStunShakeTest::RunTest(const FString& Parameters)
{
	FDroneStateLightWorld Fixture;
	AVECDrone* Drone = Fixture.Spawn();
	if (!TestNotNull(TEXT("Drone"), Drone))
	{
		return false;
	}
	USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr,
		TEXT("/Game/Characters/Enemy/VECDrone/Meshes/SKM_Drone_Rifle.SKM_Drone_Rifle"));
	UClass* CueClass = LoadDroneStunCueClass();
	if (!TestNotNull(TEXT("Production drone mesh"), Mesh) || !TestNotNull(TEXT("Production stun cue"), CueClass))
	{
		return false;
	}
	Drone->GetMesh()->SetSkeletalMeshAsset(Mesh);
	UVECDroneMovementComponent& Flight = *Drone->GetVECMovementComponent();
	// 네이티브 테스트 드론은 전투 데이터 없이 생성한다. 실제 메시 연출 초기화만 실행한다.
	FDroneStateLightTestAccess::BeginStunMovementPresentation(Flight);
	AOutlierStunCueNotify* Cue = Fixture.World->SpawnActor<AOutlierStunCueNotify>(CueClass);
	if (!TestNotNull(TEXT("Stun cue instance"), Cue))
	{
		return false;
	}
	FGameplayCueParameters CueParameters;
	CueParameters.MatchedTagName = OutlierGameplayTags::Cue::Status::Stun();
	Cue->HandleGameplayCue(Drone, EGameplayCueEvent::WhileActive, CueParameters);
	USkeletalMeshComponent* Overlay = Cue->FindComponentByClass<USkeletalMeshComponent>();
	UMaterialInstanceDynamic* OverlayMaterial = Overlay ? Cast<UMaterialInstanceDynamic>(Overlay->GetMaterial(0)) : nullptr;
	if (!TestNotNull(TEXT("Production stun overlay"), OverlayMaterial))
	{
		return false;
	}

	const FVector2D FirstTilt = FDroneStateLightTestAccess::GetStunTilt(Flight);
	const FName AmountParameter(TEXT("StunAmount"));
	const float FirstAmount = OverlayMaterial->K2_GetScalarParameterValue(AmountParameter);
	const double Period = FDroneStateLightTestAccess::GetStunPeriod(Flight);
	TestFalse(TEXT("First pulse immediately tilts the third-person root"), Drone->GetThirdPersonTiltRoot()->GetRelativeRotation().IsNearlyZero());
	TestTrue(TEXT("First pulse lights the overlay"), FirstAmount > 0.0f);
	TestTrue(TEXT("Cue supplies a positive period"), Period > 0.0);

	FDroneStateLightTestAccess::SampleStunShake(Flight, Period * 0.5);
	const FVector2D MidTilt = FDroneStateLightTestAccess::GetStunTilt(Flight);
	const float MidAmount = OverlayMaterial->K2_GetScalarParameterValue(AmountParameter);
	TestTrue(TEXT("Tilt and overlay decay together"), MidTilt.Size() < FirstTilt.Size() && MidAmount < FirstAmount);
	Cue->HandleGameplayCue(Drone, EGameplayCueEvent::WhileActive, CueParameters);
	TestTrue(TEXT("Repeated activation preserves the current phase"), FDroneStateLightTestAccess::GetStunTilt(Flight).Equals(MidTilt));

	// 화면 밖에서 여러 주기를 건너뛴 경우 마지막 펄스의 위치만 평가한다.
	FDroneStateLightTestAccess::SampleStunShake(Flight, Period * 3.5);
	TestTrue(TEXT("Skipped cycles keep tilt and overlay in phase"),
		FDroneStateLightTestAccess::GetStunTilt(Flight).Equals(MidTilt)
		&& FMath::IsNearlyEqual(OverlayMaterial->K2_GetScalarParameterValue(AmountParameter), MidAmount));
	FDroneStateLightTestAccess::SampleStunShake(Flight, Period * 4.001);
	TestTrue(TEXT("Next pulse restores tilt and overlay together"),
		FDroneStateLightTestAccess::GetStunTilt(Flight).Size() > MidTilt.Size()
		&& OverlayMaterial->K2_GetScalarParameterValue(AmountParameter) > MidAmount);

	Flight.ApplyExternalImpactTilt(FVector::RightVector, 1.0f, 15.0f, 8.0f);
	const FVector2D ReleaseTilt = FDroneStateLightTestAccess::GetStunTilt(Flight);
	Cue->HandleGameplayCue(Drone, EGameplayCueEvent::Removed, CueParameters);
	FDroneStateLightTestAccess::SampleStunRecovery(Flight, Period * 0.5);
	TestTrue(TEXT("Removal lets the remaining stun tilt decay"), FDroneStateLightTestAccess::GetStunTilt(Flight).Size() < ReleaseTilt.Size());
	FDroneStateLightTestAccess::SampleStunRecovery(Flight, Period * 3.0);
	TestTrue(TEXT("Removal stops new pulses"), FDroneStateLightTestAccess::GetStunTilt(Flight).IsZero());
	TestTrue(TEXT("Removing stun preserves the explosion roll"),
		FMath::IsNearlyEqual(Drone->GetThirdPersonTiltRoot()->GetRelativeRotation().Roll, 15.0));

	AOutlierStunCueNotify* NextCue = Fixture.World->SpawnActor<AOutlierStunCueNotify>(CueClass);
	if (!TestNotNull(TEXT("Fresh stun cue instance"), NextCue))
	{
		return false;
	}
	NextCue->HandleGameplayCue(Drone, EGameplayCueEvent::WhileActive, CueParameters);
	FDroneStateLightTestAccess::SetLease(*Drone, 1, 1, EEnemyPoolState::SpawnPresentation);
	TestTrue(TEXT("Pool lease change clears stun phase and tilt"),
		FDroneStateLightTestAccess::GetStunPeriod(Flight) == 0.0 && FDroneStateLightTestAccess::GetStunTilt(Flight).IsZero());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDronePoolPresentationResetTest,
	"Outlier.Enemy.PoolPresentation.ResetMovement", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDronePoolPresentationResetTest::RunTest(const FString& Parameters)
{
	FDroneStateLightWorld Fixture;
	for (UClass* Class : { AVECDrone::StaticClass(), ASelfDestructDrone::StaticClass() })
	{
		AVECDrone* Drone = Fixture.Spawn(Class);
		if (!TestNotNull(TEXT("Drone"), Drone)) return false;
		FDroneStateLightTestAccess::DirtyMovement(*Drone);
		FDroneStateLightTestAccess::SetLease(*Drone, 1, 1, EEnemyPoolState::SpawnPresentation);
		TestTrue(TEXT("New lease restores mesh translation"), Drone->GetMesh()->GetRelativeLocation().Equals(Drone->GetBaseTranslationOffset()));
		TestTrue(TEXT("New lease completes old network smoothing"), Drone->GetCharacterMovement()->bNetworkSmoothingComplete);
		TestTrue(TEXT("Presentation clears old physical velocity"), Drone->GetVelocity().IsNearlyZero());
		TestTrue(TEXT("New lease clears teleport and tilt history"), FDroneStateLightTestAccess::MovementHistoryIsReset(*Drone));
		TestTrue(TEXT("Displayed tilt is neutral immediately"), Drone->GetThirdPersonTiltRoot()->GetRelativeRotation().IsNearlyZero());
		// 늦게 도착한 이동 통지가 이전 지하 대기 위치의 메시 보정을 되살리지 않아야 한다.
		FDroneStateLightTestAccess::DirtyMovement(*Drone);
		FDroneStateLightTestAccess::ReceiveLocation(*Drone);
		TestTrue(TEXT("Late movement notification restores mesh"), Drone->GetMesh()->GetRelativeLocation().Equals(Drone->GetBaseTranslationOffset()));
		TestTrue(TEXT("Late movement notification clears tilt history"), FDroneStateLightTestAccess::MovementHistoryIsReset(*Drone));
		FDroneStateLightTestAccess::DirtyMovement(*Drone);
		FDroneStateLightTestAccess::SetLease(*Drone, 1, 2, EEnemyPoolState::CombatActive);
		TestTrue(TEXT("Skipped presentation replication still resets new lease"), FDroneStateLightTestAccess::MovementHistoryIsReset(*Drone));
		FDroneStateLightTestAccess::DirtyMovement(*Drone);
		FDroneStateLightTestAccess::ReceiveLocation(*Drone);
		TestTrue(TEXT("First active movement packet consumes pending lease reset"), FDroneStateLightTestAccess::MovementHistoryIsReset(*Drone));
		FDroneStateLightTestAccess::DirtyMovement(*Drone);
		AActor* ReplicatedActor = Drone;
		ReplicatedActor->PreNetReceive();
		ReplicatedActor->PostNetReceive();
		TestFalse(TEXT("Same active lease retains normal movement history"), FDroneStateLightTestAccess::MovementHistoryIsReset(*Drone));
		FDroneStateLightTestAccess::ReceiveLocation(*Drone);
		TestFalse(TEXT("Subsequent active movement packets keep normal interpolation"), FDroneStateLightTestAccess::MovementHistoryIsReset(*Drone));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDroneStateLightTransitionTest,
	"Outlier.Enemy.StateLight.TransitionsAndPulse", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDroneStateLightTransitionTest::RunTest(const FString& Parameters)
{
	FDroneStateLightWorld Fixture;
	AVECDrone* Drone = Fixture.Spawn();
	if (!TestNotNull(TEXT("Drone"), Drone))
	{
		return false;
	}
	USpotLightComponent& Light = FDroneStateLightTestAccess::Light(*Drone);
	TestEqual(TEXT("Existing BP light is reused"), Light.GetFName(), FName(TEXT("SpotLight")));
	TestTrue(TEXT("Existing attachment is preserved"), Light.GetAttachParent() == Drone->GetRootComponent());
	TestTrue(TEXT("Existing location is preserved"), Light.GetRelativeLocation().Equals(FVector(10.0f, 20.0f, -30.0f)));
	TInlineComponentArray<USpotLightComponent*> SpotLights;
	Drone->GetComponents(SpotLights);
	TestEqual(TEXT("No extra state light is created"), SpotLights.Num(), 1);
	TestTrue(TEXT("NonCombat light is visible"), Light.IsVisible());
	TestTrue(TEXT("NonCombat is white"), Light.GetLightColor().Equals(FLinearColor::White));
	TestEqual(TEXT("NonCombat uses fixed intensity"), Light.Intensity, 1000.0f);
	TestFalse(TEXT("Fixed light has no pulse timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));

	// EnterAlert/Commit은 서버 로컬 통지, ReceiveState는 복제 수신 이후의 적용 경로를 검증한다.
	Drone->EnterAlert(FVector::ZeroVector);
	TestTrue(TEXT("Server local Alert starts a timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	TestTrue(TEXT("Alert is orange"), Light.GetLightColor().Equals(FLinearColor(1.0f, 0.25f, 0.0f), 0.01f));
	TestEqual(TEXT("Alert starts at minimum"), Light.Intensity, 0.0f);
	const double StartTime = FDroneStateLightTestAccess::StartTime(*Drone);
	FDroneStateLightTestAccess::ReceiveState(*Drone, EEnemyCombatState::Alert);
	TestEqual(TEXT("Repeated receive preserves phase"), FDroneStateLightTestAccess::StartTime(*Drone), StartTime);
	for (int32 Frame = 0; Frame < 6; ++Frame)
	{
		// TimerManager는 엔진 프레임당 한 번만 실행되므로 수동 World Tick마다 프레임도 진행한다.
		++GFrameCounter;
		Fixture.World->Tick(LEVELTICK_All, 0.05f);
	}
	TestTrue(TEXT("Timer advances brightness without manual updates"), Light.Intensity > 0.0f);
	TestEqual(TEXT("Timer callbacks preserve start time"), FDroneStateLightTestAccess::StartTime(*Drone), StartTime);
	FDroneStateLightTestAccess::SampleAt(*Drone, 0.25);
	TestTrue(TEXT("Quarter period is midpoint"), FMath::IsNearlyEqual(Light.Intensity, 500.0f, 0.1f));
	FDroneStateLightTestAccess::SampleAt(*Drone, 0.5);
	TestTrue(TEXT("Half period is maximum"), FMath::IsNearlyEqual(Light.Intensity, 1000.0f, 0.1f));
	FDroneStateLightTestAccess::SampleAt(*Drone, 1.0);
	TestTrue(TEXT("Full period returns to minimum"), FMath::IsNearlyZero(Light.Intensity, 0.1f));
	TestTrue(TEXT("Server clears Alert"), Drone->CommitAlertToNonCombat());
	TestFalse(TEXT("Leaving Alert clears timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	TestEqual(TEXT("Server restores fixed brightness"), Light.Intensity, 1000.0f);
	FDroneStateLightTestAccess::ReceiveState(*Drone, EEnemyCombatState::Combat);
	TestTrue(TEXT("Received Combat is red"), Light.GetLightColor().Equals(FLinearColor::Red));
	TestFalse(TEXT("Combat has no timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDroneStateLightLifetimeTest,
	"Outlier.Enemy.StateLight.StunDeathAndLease", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDroneStateLightLifetimeTest::RunTest(const FString& Parameters)
{
	// Keep GAS cue dispatch synchronous within this short-lived test world.
	const TStrongObjectPtr<UClass> CueClass(LoadDroneStunCueClass());
	if (!TestNotNull(TEXT("Production stun cue"), CueClass.Get())) return false;
	FDroneStateLightWorld Fixture;
	AVECDrone* Drone = Fixture.Spawn();
	if (!TestNotNull(TEXT("Drone"), Drone))
	{
		return false;
	}
	USpotLightComponent& Light = FDroneStateLightTestAccess::Light(*Drone);
	Drone->EnterAlert(FVector::ZeroVector);
	UOutlierAbilitySystemComponent* ASC = Drone->GetOutlierAbilitySystemComponent();
	ASC->AddLooseGameplayTag(OutlierGameplayTags::State::Stunned());
	TestFalse(TEXT("Stun hides light"), Light.IsVisible());
	TestFalse(TEXT("Stun clears timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	ASC->RemoveLooseGameplayTag(OutlierGameplayTags::State::Stunned());
	TestTrue(TEXT("Stun removal restores Alert"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	FDroneStateLightTestAccess::SetLease(*Drone, 1, 1, EEnemyPoolState::CombatActive);
	FDroneStateLightTestAccess::SampleAt(*Drone, 0.5);
	FDroneStateLightTestAccess::SetLease(*Drone, 1, 2, EEnemyPoolState::CombatActive);
	TestEqual(TEXT("Same-state new lease restarts at minimum"), Light.Intensity, 0.0f);
	FDroneStateLightTestAccess::SetLease(*Drone, 1, 2, EEnemyPoolState::Idle);
	TestFalse(TEXT("Idle hides light"), Light.IsVisible());
	TestFalse(TEXT("Idle clears timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	FDroneStateLightTestAccess::SetLease(*Drone, 2, 3, EEnemyPoolState::CombatActive);
	TestTrue(TEXT("New generation restores light"), Light.IsVisible());
	FDroneStateLightTestAccess::SetEnabled(*Drone, false);
	TestFalse(TEXT("Disabled feature hides light"), Light.IsVisible());
	TestFalse(TEXT("Disabled feature clears timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	FDroneStateLightTestAccess::SetEnabled(*Drone, true);
	// CombatState가 그대로여도 GAS 사망 통지만으로 고정 조명이 꺼져야 한다.
	FDroneStateLightTestAccess::ReceiveState(*Drone, EEnemyCombatState::Combat);
	ASC->AddLooseGameplayTag(OutlierGameplayTags::State::Dead());
	TestFalse(TEXT("Dead tag hides a fixed light"), Light.IsVisible());
	ASC->RemoveLooseGameplayTag(OutlierGameplayTags::State::Dead());
	FDroneStateLightTestAccess::ReceiveState(*Drone, EEnemyCombatState::Alert);
	FDroneStateLightTestAccess::EndPresentation(*Drone);
	FDroneStateLightTestAccess::Refresh(*Drone);
	TestFalse(TEXT("EndPlay cannot re-enable light"), Light.IsVisible());
	TestFalse(TEXT("EndPlay clears timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDroneStateLightPossessionTest,
	"Outlier.Enemy.StateLight.Possession", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDroneStateLightPossessionTest::RunTest(const FString& Parameters)
{
	const TStrongObjectPtr<UClass> CueClass(LoadDroneStunCueClass());
	if (!TestNotNull(TEXT("Production stun cue"), CueClass.Get())) return false;
	FDroneStateLightWorld Fixture;
	AVECDrone* Drone = Fixture.Spawn();
	if (!TestNotNull(TEXT("Drone"), Drone))
	{
		return false;
	}
	USpotLightComponent& Light = FDroneStateLightTestAccess::Light(*Drone);
	const FLinearColor Cyan(0.0f, 1.0f, 1.0f);
	for (EEnemyCombatState State : {EEnemyCombatState::NonCombat, EEnemyCombatState::Alert, EEnemyCombatState::Combat})
	{
		FDroneStateLightTestAccess::ReceiveState(*Drone, State);
		Drone->SetEnemyPossessed(true);
		TestTrue(TEXT("Server possession immediately applies cyan in every combat state"), Light.GetLightColor().Equals(Cyan));
		TestEqual(TEXT("Default possession brightness is fixed"), Light.Intensity, 1000.0f);
		TestFalse(TEXT("Possession stops the previous Alert pulse"), FDroneStateLightTestAccess::IsPulsing(*Drone));
		Drone->SetEnemyPossessed(false);
		TestFalse(TEXT("Unpossessed presentation clears possession cache"), FDroneStateLightTestAccess::HasPossessionCache(*Drone));
	}

	// 원격 갱신은 소유 Controller 없이 복제된 빙의 플래그만으로 같은 표현을 선택한다.
	FDroneStateLightTestAccess::ReceivePossession(*Drone, true);
	FDroneStateLightTestAccess::EnablePossessedPulse(*Drone);
	FDroneStateLightTestAccess::SampleAt(*Drone, 0.5);
	const double StartTime = FDroneStateLightTestAccess::StartTime(*Drone);
	for (EEnemyCombatState State : {EEnemyCombatState::NonCombat, EEnemyCombatState::Alert, EEnemyCombatState::Combat})
	{
		FDroneStateLightTestAccess::ReceiveState(*Drone, State);
		TestTrue(TEXT("Possession overrides replicated combat colors"), Light.GetLightColor().Equals(Cyan));
		TestEqual(TEXT("Combat changes preserve the possessed pulse phase"), FDroneStateLightTestAccess::StartTime(*Drone), StartTime);
	}
	UOutlierAbilitySystemComponent* ASC = Drone->GetOutlierAbilitySystemComponent();
	ASC->AddLooseGameplayTag(OutlierGameplayTags::State::Stunned());
	TestFalse(TEXT("Stun overrides possession"), Light.IsVisible());
	TestFalse(TEXT("Stun clears possessed pulse"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	ASC->RemoveLooseGameplayTag(OutlierGameplayTags::State::Stunned());
	TestTrue(TEXT("Stun removal restores cyan"), Light.GetLightColor().Equals(Cyan));
	TestTrue(TEXT("Stun removal restores configured possessed pulse"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	FDroneStateLightTestAccess::SetLease(*Drone, 1, 1, EEnemyPoolState::CombatActive);
	FDroneStateLightTestAccess::SampleAt(*Drone, 0.5);
	FDroneStateLightTestAccess::SetLease(*Drone, 1, 2, EEnemyPoolState::CombatActive);
	TestEqual(TEXT("New lease restarts possessed pulse at minimum"), Light.Intensity, 0.0f);
	FDroneStateLightTestAccess::SetLease(*Drone, 1, 2, EEnemyPoolState::Idle);
	TestFalse(TEXT("Pool return hides possessed light"), Light.IsVisible());
	TestFalse(TEXT("Pool return clears possession cache"), FDroneStateLightTestAccess::HasPossessionCache(*Drone));
	FDroneStateLightTestAccess::SetLease(*Drone, 2, 3, EEnemyPoolState::CombatActive);
	TestTrue(TEXT("New generation restores current possession"), Light.GetLightColor().Equals(Cyan));
	FDroneStateLightTestAccess::ReceiveHackEnd(*Drone, EEnemyHackEffectEndReason::ManualRelease);
	TestFalse(TEXT("Manual-release death suppresses light before Health replication"), Light.IsVisible());
	TestFalse(TEXT("Terminal release clears pulse"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	FDroneStateLightTestAccess::ReceivePossession(*Drone, false);
	TestFalse(TEXT("Unpossession cannot flash the original combat color"), Light.IsVisible());
	AVECDrone* ExpiringDrone = Fixture.Spawn();
	AVECDrone* CancelledDrone = Fixture.Spawn();
	if (!TestNotNull(TEXT("Expiring drone"), ExpiringDrone) || !TestNotNull(TEXT("Cancelled drone"), CancelledDrone))
	{
		return false;
	}
	FDroneStateLightTestAccess::ReceiveHackEnd(*ExpiringDrone, EEnemyHackEffectEndReason::Expired);
	TestFalse(TEXT("Natural expiry also suppresses the original combat light"), FDroneStateLightTestAccess::Light(*ExpiringDrone).IsVisible());
	FDroneStateLightTestAccess::ReceiveHackEnd(*CancelledDrone, EEnemyHackEffectEndReason::Cleanup);
	TestTrue(TEXT("Cancellation before possession retains ordinary light"), FDroneStateLightTestAccess::Light(*CancelledDrone).IsVisible());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDroneStateLightSettingsTest,
	"Outlier.Enemy.StateLight.InvalidSettings", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDroneStateLightSettingsTest::RunTest(const FString& Parameters)
{
	FDroneStateLightWorld Fixture;
	AVECDrone* Drone = Fixture.Spawn();
	if (!TestNotNull(TEXT("Drone"), Drone))
	{
		return false;
	}
	USpotLightComponent& Light = FDroneStateLightTestAccess::Light(*Drone);
	FDroneStateLightSettings Settings;
	Settings.bPulseEnabled = true;
	Settings.MinIntensity = 900.0f;
	Settings.MaxIntensity = 100.0f;
	// 대괄호를 정규식 문자 집합으로 해석하지 않도록 로그 문자열 자체를 비교한다.
	AddExpectedErrorPlain(TEXT("[DroneStateLight] Invalid settings corrected"), EAutomationExpectedErrorFlags::Contains, 6);
	FDroneStateLightTestAccess::Apply(*Drone, Settings);
	TestEqual(TEXT("Reversed range starts at lower bound"), Light.Intensity, 100.0f);
	TestEqual(TEXT("Settings source is unchanged"), Settings.MinIntensity, 900.0f);
	Settings.MinIntensity = -10.0f;
	Settings.MaxIntensity = 200.0f;
	FDroneStateLightTestAccess::Apply(*Drone, Settings);
	TestEqual(TEXT("Negative minimum clamps to zero"), Light.Intensity, 0.0f);
	Settings.MinIntensity = std::numeric_limits<float>::quiet_NaN();
	Settings.MaxIntensity = std::numeric_limits<float>::infinity();
	FDroneStateLightTestAccess::Apply(*Drone, Settings);
	TestEqual(TEXT("Nonfinite brightness clamps to zero"), Light.Intensity, 0.0f);
	TestFalse(TEXT("Equal bounds need no timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	Settings.MinIntensity = 0.0f;
	Settings.MaxIntensity = 200.0f;
	Settings.PulsePeriod = 0.0f;
	FDroneStateLightTestAccess::Apply(*Drone, Settings);
	TestEqual(TEXT("Invalid period uses fixed maximum"), Light.Intensity, 200.0f);
	TestFalse(TEXT("Invalid period creates no timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	Settings.PulsePeriod = std::numeric_limits<float>::quiet_NaN();
	FDroneStateLightTestAccess::Apply(*Drone, Settings);
	TestEqual(TEXT("Nonfinite period uses fixed maximum"), Light.Intensity, 200.0f);
	TestFalse(TEXT("Nonfinite period creates no timer"), FDroneStateLightTestAccess::IsPulsing(*Drone));
	Settings.bPulseEnabled = false;
	Settings.MaxIntensity = -1.0f;
	FDroneStateLightTestAccess::Apply(*Drone, Settings);
	TestEqual(TEXT("Negative fixed maximum clamps to zero"), Light.Intensity, 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDroneStateLightConfiguredLifecycleTest,
	"Outlier.Enemy.StateLight.ConfiguredLifecycle", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDroneStateLightConfiguredLifecycleTest::RunTest(const FString& Parameters)
{
	FDroneStateLightWorld Fixture;
	if (!TestNotNull(TEXT("World"), Fixture.World)) return false;
	AActor* PriorOwner = Fixture.World->SpawnActor<AActor>();
	AActor* PriorActor = Fixture.World->SpawnActor<AActor>();
	if (!TestNotNull(TEXT("Previous owner"), PriorOwner)
		|| !TestNotNull(TEXT("Previously replicated actor"), PriorActor)) return false;
	PriorActor->SetOwner(PriorOwner);
	int32 Variant = 0;
	for (UClass* Class : { AVECDrone::StaticClass(), ASelfDestructDrone::StaticClass() })
	{
		FDroneStateLightSettings Settings;
		Settings.LightColor = Variant++ == 0 ? FLinearColor::Green : FLinearColor::Blue;
		Settings.bPulseEnabled = true;
		Settings.MinIntensity = 120.0f * Variant;
		Settings.MaxIntensity = 600.0f * Variant;
		Settings.PulsePeriod = 2.0f * Variant;
		AVECDrone* Drone = Fixture.Spawn(Class, &Settings);
		if (!TestNotNull(TEXT("Configured drone"), Drone)) return false;
		USpotLightComponent& Light = FDroneStateLightTestAccess::Light(*Drone);
		TestTrue(TEXT("Initialization applies configured color"), Light.GetLightColor().Equals(Settings.LightColor));
		TestEqual(TEXT("Initialization uses configured minimum"), Light.Intensity, Settings.MinIntensity);
		Drone->EnterAlert(FVector::ZeroVector);
		FDroneStateLightTestAccess::SampleAt(*Drone, Settings.PulsePeriod / 2.0f);
		TestTrue(TEXT("Configured period reaches maximum at half cycle"), FMath::IsNearlyEqual(Light.Intensity, Settings.MaxIntensity));
		// Actor replication shares its receive snapshot between actors.
		const AActor* const DroneOwner = Drone->GetOwner();
		PriorActor->PreNetReceive();
		PriorActor->PostNetReceive();
		FDroneStateLightTestAccess::ReceiveState(*Drone, EEnemyCombatState::Combat);
		TestTrue(TEXT("Combat update preserves the drone's owner"), Drone->GetOwner() == DroneOwner);
		TestTrue(TEXT("Combat keeps configured color"), Light.GetLightColor().Equals(Settings.LightColor));
		FDroneStateLightTestAccess::ReceivePossession(*Drone, true);
		TestTrue(TEXT("Possession uses configured pulse"), FDroneStateLightTestAccess::IsPulsing(*Drone));
		TestEqual(TEXT("Possession starts from configured minimum"), Light.Intensity, Settings.MinIntensity);
		FDroneStateLightTestAccess::ReceiveState(*Drone, EEnemyCombatState::Stun);
		TestFalse(TEXT("Stun hides configured light"), Light.IsVisible());
		FDroneStateLightTestAccess::ReceiveState(*Drone, EEnemyCombatState::Combat);
		TestTrue(TEXT("Stun recovery restores configured color"), Light.GetLightColor().Equals(Settings.LightColor));
		FDroneStateLightTestAccess::SetLease(*Drone, 1, 1, EEnemyPoolState::Idle);
		TestFalse(TEXT("Pool return hides configured light"), Light.IsVisible());
		FDroneStateLightTestAccess::SetLease(*Drone, 2, 2, EEnemyPoolState::CombatActive);
		TestEqual(TEXT("New lease restores configured minimum"), Light.Intensity, Settings.MinIntensity);
		TestTrue(TEXT("New lease restores configured color"), Light.GetLightColor().Equals(Settings.LightColor));
		const FDroneStateLightSettings& Source = FDroneStateLightTestAccess::SourceSettings(*Drone);
		TestTrue(TEXT("Lifecycle preserves source color"), Source.LightColor.Equals(Settings.LightColor));
		TestEqual(TEXT("Lifecycle preserves source minimum"), Source.MinIntensity, Settings.MinIntensity);
		TestEqual(TEXT("Lifecycle preserves source maximum"), Source.MaxIntensity, Settings.MaxIntensity);
		TestEqual(TEXT("Lifecycle preserves source period"), Source.PulsePeriod, Settings.PulsePeriod);
		TestEqual(TEXT("Lifecycle preserves source pulse flag"), Source.bPulseEnabled, Settings.bPulseEnabled);
	}
	return true;
}

#endif
