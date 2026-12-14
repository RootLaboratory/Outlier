#if WITH_DEV_AUTOMATION_TESTS

#include "AIController.h"
#include "Components/BoxComponent.h"
#include "Enemy/AutoTurret.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "HAL/PlatformMisc.h"
#include "Misc/CommandLine.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "NiagaraComponent.h"
#include "UObject/UnrealType.h"
#include "Weapon/LaserWeapon.h"
#include "Weapon/WallShotProbe.h"

namespace
{
	const FVector NearLocation(0.0, 0.0, 1000.0);
	const FVector FarLocation(500000.0, 0.0, 1000.0);

	const FLaserWeaponPresentation& ReadPresentation(ALaserWeapon& Weapon, FName PropertyName)
	{
		const FStructProperty* Property = FindFProperty<FStructProperty>(ALaserWeapon::StaticClass(), PropertyName);
		check(Property);
		return *Property->ContainerPtrToValuePtr<FLaserWeaponPresentation>(&Weapon);
	}

	UNiagaraComponent* ReadEffect(ALaserWeapon& Weapon, FName PropertyName)
	{
		const FObjectPropertyBase* Property = FindFProperty<FObjectPropertyBase>(ALaserWeapon::StaticClass(), PropertyName);
		check(Property);
		return Cast<UNiagaraComponent>(Property->GetObjectPropertyValue_InContainer(&Weapon));
	}

	enum class EProbeStage : uint8
	{
		AwaitClients,
		AwaitChargeVisible,
		AwaitCancellation,
		AwaitFullCharge,
		AwaitFirstExpiry,
		AwaitIrrelevance,
		AwaitHiddenExpiry,
		AwaitRelevance
	};

	struct FLaserChargeNetworkProbe
	{
		FString Output;
		FString Role;
		TWeakObjectPtr<ALaserWeapon> Weapon;
		TWeakObjectPtr<AAutoTurret> Turret;
		TWeakObjectPtr<AActor> ImpactWall;
		TWeakObjectPtr<UNiagaraComponent> Beam;
		TWeakObjectPtr<UNiagaraComponent> Impact;
		EProbeStage Stage = EProbeStage::AwaitClients;
		uint32 Charge = 0;
		uint32 CancelledCharge = 0;
		uint32 FiredRevision = 0;
		int32 Shots = 0;
		bool bMarkedReady = false;
		bool bMarkedCharge = false;
		bool bCancelled = false;
		bool bPassedInitialShot = false;
		bool bLostRelevance = false;
		bool bFinished = false;

		void Finish(bool bPass, const TCHAR* Reason)
		{
			bFinished = true;
			UE_LOG(LogTemp, Display, TEXT("[LaserChargeNet] %s Role=%s %s"),
				bPass ? TEXT("PASS") : TEXT("FAIL"), *Role, Reason);
			if (Role != TEXT("Server") && bPass)
			{
				Mark(TEXT("Done"));
			}
			FPlatformMisc::RequestExitWithStatus(false, bPass ? 0 : 1);
		}

		void Mark(const TCHAR* Event) const
		{
			FFileHelper::SaveStringToFile(TEXT("observed"), *(Output / (Role + Event)));
		}

		bool BothObserved(const TCHAR* Event) const
		{
			return FPaths::FileExists(Output / (TEXT("Client1") + FString(Event)))
				&& FPaths::FileExists(Output / (TEXT("Client2") + FString(Event)));
		}

		bool SpawnFixture(UWorld& World)
		{
			UClass* TurretClass = LoadClass<AAutoTurret>(nullptr,
				TEXT("/Game/Blueprints/Enemy/Turret/BP_LaserTurret.BP_LaserTurret_C"));
			UClass* WeaponClass = LoadClass<ALaserWeapon>(nullptr,
				TEXT("/Game/Blueprints/Enemy/Turret/Weapon/BP_TurretLaser.BP_TurretLaser_C"));
			if (!TurretClass || !WeaponClass)
			{
				return false;
			}

			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Params.bDeferConstruction = true;
			AAutoTurret* Owner = World.SpawnActor<AAutoTurret>(TurretClass, NearLocation, FRotator::ZeroRotator, Params);
			if (!Owner)
			{
				return false;
			}
			Owner->AutoPossessAI = EAutoPossessAI::Disabled;
			Owner->ConfigureWaveRegistrationForTesting(FGameplayTag(), 0, 0, TEXT("LaserChargeNetworkProbe"));
			Owner->FinishSpawning(FTransform(NearLocation));
			Owner->SetActorHiddenInGame(false);
			Owner->bAlwaysRelevant = false;
			Owner->GetOutlierAbilitySystemComponent()->InitializeForPawn(Owner);
			Owner->GetOutlierAbilitySystemComponent()->InitializeVitalityToSelf(100.0f);
			AAIController* Controller = World.SpawnActor<AAIController>();
			if (!Controller)
			{
				return false;
			}
			Controller->Possess(Owner);
			Owner->GetCharacterMovement()->DisableMovement();

			Params.bDeferConstruction = false;
			ALaserWeapon* Laser = World.SpawnActor<ALaserWeapon>(WeaponClass, NearLocation, FRotator::ZeroRotator, Params);
			if (!Laser)
			{
				return false;
			}
			Laser->OnEquipped(Owner);
			Laser->bAlwaysRelevant = false;
			Laser->SetActorHiddenInGame(false);
			Laser->ShowEquippedPresentation();
			Weapon = Laser;
			Turret = Owner;

			FTransform Muzzle;
			if (Laser->GetFireMode() != EWeaponFireMode::Charge || Laser->GetFireType() != EWeaponFireType::HitScan
				|| !FWallShotProbeAccess::Resolve(Laser, Muzzle))
			{
				return false;
			}

			AActor* Wall = World.SpawnActor<AActor>();
			if (!Wall)
			{
				return false;
			}
			UBoxComponent* Box = NewObject<UBoxComponent>(Wall);
			Wall->SetRootComponent(Box);
			Box->SetBoxExtent(FVector(10.0, 100.0, 100.0));
			Box->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
			Box->SetCollisionObjectType(ECC_PhysicsBody);
			Box->SetCollisionResponseToAllChannels(ECR_Block);
			Box->RegisterComponent();
			ImpactWall = Wall;
			return true;
		}

		bool PlaceImpactWallAtCurrentMuzzle()
		{
			FTransform Muzzle;
			if (!ImpactWall.IsValid() || !FWallShotProbeAccess::Resolve(Weapon.Get(), Muzzle))
			{
				return false;
			}
			// 초기 배치 뒤에도 애니메이션으로 소켓 방향이 바뀌므로, 판정 직전의 실제 발사축 위에 벽을 둔다.
			const FVector Start = Muzzle.GetLocation();
			const FVector Axis = Muzzle.GetUnitAxis(EAxis::X);
			ImpactWall->SetActorLocationAndRotation(Start + Axis * 400.0, Muzzle.Rotator(),
				false, nullptr, ETeleportType::TeleportPhysics);
			FCollisionQueryParams Query;
			Query.AddIgnoredActor(Turret.Get());
			Query.AddIgnoredActor(Weapon.Get());
			FHitResult Hit;
			ImpactWall->GetWorld()->LineTraceSingleByChannel(Hit, Start, Start + Axis * 500.0, ECC_PhysicsBody, Query);
			UE_LOG(LogTemp, Display, TEXT("[LaserChargeNet] FixtureProbe Start=%s Axis=%s Collider=%s TraceHit=%s"),
				*Start.ToCompactString(), *Axis.ToCompactString(), *GetNameSafe(ImpactWall.Get()), *GetNameSafe(Hit.GetActor()));
			return Hit.GetActor() == ImpactWall.Get();
		}

		void MoveFixture(const FVector& Position)
		{
			Turret->SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);
			Weapon->SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics);
			Turret->ForceNetUpdate();
			Weapon->ForceNetUpdate();
		}

		void ServerTick(UWorld& World)
		{
			if (!Weapon.IsValid())
			{
				if (World.GetNetDriver() && World.GetNetDriver()->ClientConnections.Num() >= 2 && !SpawnFixture(World))
				{
					Finish(false, TEXT("Saved turret and Charge weapon fixture did not initialize"));
				}
				return;
			}

			ALaserWeapon& Laser = *Weapon.Get();
			const auto& State = ReadPresentation(Laser, TEXT("LaserPresentation"));
			if (ReadEffect(Laser, TEXT("ChargeComponent")) || ReadEffect(Laser, TEXT("BeamComponent"))
				|| ReadEffect(Laser, TEXT("ImpactComponent")))
			{
				Finish(false, TEXT("Dedicated Server created local Niagara components"));
				return;
			}
			switch (Stage)
			{
			case EProbeStage::AwaitClients:
				if (BothObserved(TEXT("Ready")))
				{
					CancelledCharge = Laser.BeginCharge(30.0f, 1.0f);
					if (!CancelledCharge || Laser.FireAttackCharge(CancelledCharge) || Shots != 0)
					{
						Finish(false, TEXT("Early shot was accepted or initial charge could not start"));
						return;
					}
					Stage = EProbeStage::AwaitChargeVisible;
				}
				break;
			case EProbeStage::AwaitChargeVisible:
				if (BothObserved(TEXT("Charge")))
				{
					if (!Laser.CancelAttackCharge(CancelledCharge) || Shots != 0
						|| State.Phase != ELaserWeaponPresentationPhase::Idle)
					{
						Finish(false, TEXT("Cancellation did not clear charge or emitted a shot"));
						return;
					}
					Stage = EProbeStage::AwaitCancellation;
				}
				break;
			case EProbeStage::AwaitCancellation:
				if (BothObserved(TEXT("Cancelled")))
				{
					Charge = Laser.BeginCharge(0.5f, 1.5f);
					if (!Charge || Laser.CancelAttackCharge(CancelledCharge) || Laser.FireAttackCharge(CancelledCharge))
					{
						Finish(false, TEXT("Previous charge affected a new request"));
						return;
					}
					Stage = EProbeStage::AwaitFullCharge;
				}
				break;
			case EProbeStage::AwaitFullCharge:
				if (Laser.IsAttackChargeReady(Charge))
				{
					if (!PlaceImpactWallAtCurrentMuzzle() || !Laser.FireAttackCharge(Charge) || Laser.FireAttackCharge(Charge) || Shots != 1
						|| State.Phase != ELaserWeaponPresentationPhase::Firing || !State.bHasImpact)
					{
						Finish(false, TEXT("Full charge did not resolve exactly one server hit"));
						return;
					}
					LogShot(State);
					Stage = EProbeStage::AwaitFirstExpiry;
				}
				break;
			case EProbeStage::AwaitFirstExpiry:
				if (State.Phase == ELaserWeaponPresentationPhase::Idle && BothObserved(TEXT("Expired")))
				{
					MoveFixture(FarLocation);
					Stage = EProbeStage::AwaitIrrelevance;
				}
				break;
			case EProbeStage::AwaitIrrelevance:
				if (BothObserved(TEXT("Irrelevant")))
				{
					Charge = Laser.BeginCharge(0.0f, 0.3f);
					if (!Charge || !Laser.FireAttackCharge(Charge) || Shots != 2)
					{
						Finish(false, TEXT("Irrelevant weapon did not resolve its second server shot"));
						return;
					}
					Stage = EProbeStage::AwaitHiddenExpiry;
				}
				break;
			case EProbeStage::AwaitHiddenExpiry:
				if (State.Phase == ELaserWeaponPresentationPhase::Idle)
				{
					MoveFixture(NearLocation);
					Stage = EProbeStage::AwaitRelevance;
				}
				break;
			case EProbeStage::AwaitRelevance:
				if (BothObserved(TEXT("Done")))
				{
					Finish(true, TEXT("Mode=Dedicated ShotCount=2 VisibleHits=1 EarlyAndDuplicateRejected=1 Cancelled=1 ServerNiagara=0"));
				}
				break;
			}
		}

		void ClientTick(UWorld& World)
		{
			if (!Weapon.IsValid())
			{
				if (bPassedInitialShot && !bLostRelevance)
				{
					bLostRelevance = true;
					Mark(TEXT("Irrelevant"));
				}
				for (TActorIterator<ALaserWeapon> It(&World); It; ++It)
				{
					if (Cast<AAutoTurret>(It->GetWeaponOwner()) && It->IsEquipped())
					{
						Weapon = *It;
						break;
					}
				}
				if (!Weapon.IsValid())
				{
					return;
				}
			}

			ALaserWeapon& Laser = *Weapon.Get();
			if (!Laser.IsEquipped() || !Laser.GetWeaponOwner() || Laser.HasAuthority())
			{
				return;
			}
			const auto& State = ReadPresentation(Laser, TEXT("LocalPresentation"));
			UNiagaraComponent* ChargeFX = ReadEffect(Laser, TEXT("ChargeComponent"));
			UNiagaraComponent* BeamFX = ReadEffect(Laser, TEXT("BeamComponent"));
			UNiagaraComponent* ImpactFX = ReadEffect(Laser, TEXT("ImpactComponent"));
			if (bLostRelevance && State.Revision > FiredRevision)
			{
				Finish(State.Phase == ELaserWeaponPresentationPhase::Idle && !ChargeFX && !BeamFX && !ImpactFX,
					TEXT("Mode=Remote Charge=1 Trail=1 Impact=1 CancelCleared=1 RelevanceRestored"));
				return;
			}
			if (State.Phase == ELaserWeaponPresentationPhase::Idle && !ChargeFX && !BeamFX && !ImpactFX)
			{
				if (FiredRevision && !bPassedInitialShot)
				{
					bPassedInitialShot = true;
					Mark(TEXT("Expired"));
				}
				else if (State.Revision && !bCancelled)
				{
					bCancelled = true;
					Mark(TEXT("Cancelled"));
				}
				else if (State.Revision == 0 && !bMarkedReady)
				{
					bMarkedReady = true;
					Mark(TEXT("Ready"));
				}
			}
			else if (State.Phase == ELaserWeaponPresentationPhase::Telegraph && ChargeFX && !bMarkedCharge
				&& ChargeFX->GetAttachSocketName() == State.MuzzleSocket && !BeamFX && !ImpactFX)
			{
				bMarkedCharge = true;
				Mark(TEXT("Charge"));
			}
			else if (State.Phase == ELaserWeaponPresentationPhase::Firing && !ChargeFX && BeamFX && ImpactFX)
			{
				if (!FiredRevision)
				{
					FiredRevision = State.Revision;
					Beam = BeamFX;
					Impact = ImpactFX;
					LogShot(State);
					// 같은 발사의 복제 알림을 다시 처리해도 이미 생성된 연출을 교체하지 않는다.
					Laser.ProcessEvent(Laser.FindFunctionChecked(TEXT("OnRep_LaserPresentation")), nullptr);
				}
				if (State.Revision != FiredRevision || Beam.Get() != ReadEffect(Laser, TEXT("BeamComponent"))
					|| Impact.Get() != ReadEffect(Laser, TEXT("ImpactComponent")))
				{
					Finish(false, TEXT("One shot created duplicate Trail or Impact components"));
				}
			}
		}

		void LogShot(const FLaserWeaponPresentation& State) const
		{
			UE_LOG(LogTemp, Display, TEXT("[LaserChargeNet] Shot Role=%s Revision=%u Socket=%s Start=%s End=%s Normal=%s"),
				*Role, State.Revision, *State.MuzzleSocket.ToString(), *State.ShotStart.ToCompactString(),
				*State.EndPoint.ToCompactString(), *State.ImpactNormal.ToCompactString());
		}

		void Tick(UWorld* World, ELevelTick, float)
		{
			if (bFinished || !World || World->WorldType != EWorldType::Game)
			{
				return;
			}
			const float Timeout = Stage == EProbeStage::AwaitClients ? 180.0f : 210.0f;
			if (World->GetTimeSeconds() > Timeout)
			{
				UE_LOG(LogTemp, Error, TEXT("[LaserChargeNet] Timeout Stage=%d Weapon=%d Cancelled=%d Shot=%u Expired=%d Irrelevant=%d"),
					int32(Stage), Weapon.IsValid(), bCancelled, FiredRevision, bPassedInitialShot, bLostRelevance);
				Finish(false, TEXT("Expected observation did not arrive"));
				return;
			}
			if (World->GetNetMode() == NM_DedicatedServer && Role == TEXT("Server"))
			{
				ServerTick(*World);
			}
			else if (World->GetNetMode() == NM_Client && Role != TEXT("Server"))
			{
				ClientTick(*World);
			}
		}

		void OnShot(const FWallShotObservation& Observation)
		{
			if (Observation.Weapon == Weapon.Get() && !Observation.bPresentation)
			{
				++Shots;
			}
		}
	};

	FLaserChargeNetworkProbe Probe;
	FDelayedAutoRegisterHelper RegisterLaserChargeProbe(EDelayedRegisterRunPhase::EndOfEngineInit, []
	{
		if (FParse::Value(FCommandLine::Get(), TEXT("OutlierLaserChargeOutput="), Probe.Output)
			&& FParse::Value(FCommandLine::Get(), TEXT("OutlierLaserChargeRole="), Probe.Role))
		{
			FWorldDelegates::OnWorldPostActorTick.AddRaw(&Probe, &FLaserChargeNetworkProbe::Tick);
			WallShotProbe::Observed().AddRaw(&Probe, &FLaserChargeNetworkProbe::OnShot);
		}
	});
}

#endif
