#if !UE_BUILD_SHIPPING

#include "Network/OutlierArenaCapacityBots.h"

#include "AbilitySystemInterface.h"
#include "Async/Async.h"
#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Enemy/EnemyBase.h"
#include "GAS/Attributes/OutlierVitalAttributeSet.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "IPAddress.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/DelayedAutoRegister.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ProfilingDebugging/TraceAuxiliary.h"
#include "Shooter/ShooterCharacter.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Weapon/RangedWeaponBase.h"
#include "Weapon/WallShotProbe.h"

namespace
{
class FArenaCapacityProbe
{
public:
	void Install()
	{
		const TCHAR* CommandLine = FCommandLine::Get();
		Output = FPlatformMisc::GetEnvironmentVariable(TEXT("OUTLIER_ARENA_CAPACITY_DIR"));
		FParse::Value(CommandLine, TEXT("OutlierArenaCapacityOutput="), Output);
		FParse::Value(CommandLine, TEXT("ArenaSlot="), Slot);
		FParse::Value(CommandLine, TEXT("OutlierArenaCapacityClient="), ClientLabel);
		if (Output.IsEmpty() || (Slot == INDEX_NONE && ClientLabel.IsEmpty()))
		{
			return;
		}

		const int32 RealPairs = FCString::Atoi(*FPlatformMisc::GetEnvironmentVariable(TEXT("OUTLIER_ARENA_CAPACITY_REAL_PAIRS")));
		bProxy = Slot >= RealPairs && Slot != INDEX_NONE;
		const FString SlotName = FString::FromInt(Slot);
		TArray<FString> TraceSlots;
		FPlatformMisc::GetEnvironmentVariable(TEXT("OUTLIER_ARENA_CAPACITY_TRACE_SLOTS"))
			.ParseIntoArray(TraceSlots, TEXT(","), true);
		bProfile = Slot != INDEX_NONE && TraceSlots.Contains(SlotName);
#if CSV_PROFILER
		bClientProfile = Slot == INDEX_NONE && FParse::Param(CommandLine, TEXT("OutlierArenaCapacityClientProfile"));
		ClientProfileBeginPath = Output / TEXT("BeginClientMeasure.txt");
		ClientProfileStartedPath = Output / (TEXT("ProfileStarted-") + ClientLabel + TEXT(".txt"));
#endif
		const FString StreamName = Slot != INDEX_NONE ? TEXT("Worker-") + SlotName : TEXT("Client-") + ClientLabel;
		CsvPath = Output / FString::Printf(TEXT("%s-%u.csv"), *StreamName, FPlatformProcess::GetCurrentProcessId());
		EventPath = Output / FString::Printf(TEXT("GameplayEvents-%s-%u.csv"), *StreamName, FPlatformProcess::GetCurrentProcessId());
		BeginPath = Output / TEXT("BeginLoad.txt");
		EndPath = Output / TEXT("EndMeasure.txt");
		ReadyPath = Output / (TEXT("Ready-") + (Slot != INDEX_NONE ? SlotName : ClientLabel) + TEXT(".txt"));
		FinishedPath = Output / (TEXT("Finished-") + (Slot != INDEX_NONE ? SlotName : ClientLabel) + TEXT(".txt"));
		BootPath = Output / (TEXT("Boot-") + SlotName + TEXT(".txt"));
		AdmittedPath = Output / (TEXT("Admitted-") + ClientLabel + TEXT(".txt"));
		FWorldDelegates::OnWorldTickStart.AddRaw(this, &FArenaCapacityProbe::BeginTick);
		FWorldDelegates::OnWorldTickEnd.AddRaw(this, &FArenaCapacityProbe::EndTick);
		WallShotProbe::Observed().AddRaw(this, &FArenaCapacityProbe::ObserveShot);
		FCoreDelegates::OnPreExit.AddRaw(this, &FArenaCapacityProbe::DrainCsvOnExit);
	}

private:
	static constexpr const TCHAR* InputColumns =
		TEXT("ShotInputs,ReloadInputs,MeleeInputs,PartnerSkillInputs,PossessionInputs,PossessionObserved,MoveInputs,WaveStarts,RestartRequests");

	static FString InputValues(const ArenaCapacityBots::FCounts& State)
	{
		return FString::Printf(TEXT("%d,%d,%d,%d,%d,%d,%d,%d,%d"), State.ShotInputs, State.ReloadInputs,
			State.MeleeInputs, State.PartnerSkillInputs, State.PossessionInputs, State.PossessionObserved,
			State.MoveInputs, State.WaveStarts, State.RestartRequests);
	}

	static bool IsArena(const UWorld* World)
	{
		return World && World->IsGameWorld() && World->GetMapName().Contains(TEXT("D_L_Arena_Persistent"));
	}

	void BeginTick(UWorld* World, ELevelTick, float)
	{
		if (!IsArena(World) || Slot == INDEX_NONE || World->GetNetMode() != NM_DedicatedServer)
		{
			return;
		}
		const double Now = FPlatformTime::Seconds();
		IntervalMs = ActiveWorld.Get() == World ? (Now - TickStart) * 1000.0 : 0.0;
		TickStart = Now;
		ActiveWorld = World;
		if (!bBooted && World->GetNetDriver())
		{
			World->GetNetDriver()->SetNetServerMaxTickRate(30);
			const TCHAR* Configuration = UE_BUILD_TEST ? TEXT("Test") :
				UE_BUILD_DEVELOPMENT ? TEXT("Development") : TEXT("Unsupported");
			bBooted = WriteMarker(BootPath, Configuration);
		}
	}

	void EndTick(UWorld* World, ELevelTick, float)
	{
		if (bFinished || !IsArena(World))
		{
			return;
		}
		const bool bServer = Slot != INDEX_NONE;
		if (World->GetNetMode() != (bServer ? NM_DedicatedServer : NM_Client))
		{
			return;
		}
		const double Now = FPlatformTime::Seconds();
		const double WorldMs = (Now - TickStart) * 1000.0;
		TRACE_CPUPROFILER_EVENT_SCOPE(OutlierArenaCapacity_EndTick);
		if (bFinishing)
		{
			Finish();
			return;
		}
		ActiveWorld = World;
		const bool bPeriodic = Now >= NextSample;
		if (bPeriodic)
		{
			NextSample = Now + 0.2;
			bLoad = bLoad || IFileManager::Get().FileExists(*BeginPath);
			if (IFileManager::Get().FileExists(*EndPath))
			{
				bFinishing = true;
				Finish();
				return;
			}
#if CSV_PROFILER
			else if (bClientProfile && bLoad && bReady && !bCsvCapture &&
				IFileManager::Get().FileExists(*ClientProfileBeginPath))
			{
				const FString ProfileName = TEXT("Render-") + ClientLabel + TEXT(".csv");
				FCsvProfiler::Get()->BeginCapture(-1, Output, ProfileName);
				bCsvCapture = true;
				WriteMarker(ClientProfileStartedPath, FDateTime::UtcNow().ToIso8601());
			}
#endif
		}
		if (bLoad)
		{
			ArenaCapacityBots::Tick(*World, Now, bProxy);
			if (bPeriodic)
			{
				ObserveHealth(*World);
			}
		}
		if (bCsvWriteFailed)
		{
			return;
		}
		if (bServer)
		{
			RecordWorker(*World, WorldMs, bPeriodic);
		}
		else if (bPeriodic)
		{
			RecordClient(*World);
		}
		if (Now >= NextFlush)
		{
			NextFlush = Now + 1.0;
			QueueCsvWrite();
		}
	}

	void RecordWorker(UWorld& World, double WorldMs, bool bPeriodic)
	{
		if (!bLoad || IntervalMs <= 0.0 || ActiveWorld.Get() != &World || !World.GetNetDriver())
		{
			return;
		}
		if (bPeriodic)
		{
			Counts = ArenaCapacityBots::Snapshot(World);
			// The room sets the baseline when pending spawns and deployments finish. Enemies can die before then.
			if (!bReady && Counts.ActiveRooms > 0 && Counts.AliveEnemies > 0 &&
				Counts.RealPlayers + Counts.ProxyPawns == 2 &&
				(!ArenaCapacityBots::UsesMixedEnemyWave(World) || Counts.WaveBaselineEnemies != INDEX_NONE))
			{
				bReady = WriteMarker(ReadyPath);
				if (bReady && bProfile)
				{
					const FString TracePath = Output / FString::Printf(TEXT("Worker-%d.utrace"), Slot);
					bTracing = FTraceAuxiliary::Start(FTraceAuxiliary::EConnectionType::File, *TracePath, TEXT("cpu,frame,bookmark"));
#if CSV_PROFILER
					FCsvProfiler::Get()->BeginCapture(-1, Output, FString::Printf(TEXT("Worker-%d-Profile.csv"), Slot));
					bCsvCapture = true;
#endif
				}
			}
		}
		if (!bReady)
		{
			return;
		}
		if (Rows.IsEmpty() && !bQueuedHeader)
		{
			Rows = FString::Printf(TEXT("Utc,Pid,TickIntervalMs,WorldTickMs,WaveActive,Shots,Damage,Kills,NetServerMaxTickRate,ProxyPawns,RealPlayers,AliveEnemies,%s\n"), InputColumns);
		}
		Rows += FString::Printf(TEXT("%s,%u,%.6f,%.6f,%d,%d,%d,%d,%d,%d,%d,%d,%s\n"),
			*FDateTime::UtcNow().ToIso8601(), FPlatformProcess::GetCurrentProcessId(), IntervalMs, WorldMs,
			Counts.ActiveRooms > 0 && Counts.AliveEnemies > 0, Shots, Damage, Kills,
			World.GetNetDriver()->GetNetServerMaxTickRate(), Counts.ProxyPawns, Counts.RealPlayers, Counts.AliveEnemies, *InputValues(Counts));
		ResetEvents();
	}

	void RecordClient(UWorld& World)
	{
		APlayerController* PC = World.GetFirstPlayerController();
		const UNetDriver* Driver = World.GetNetDriver();
		UNetConnection* Conn = Driver ? Driver->ServerConnection : nullptr;
		if (!PC || !PC->PlayerState || !Conn || Conn->GetConnectionState() != USOCK_Open)
		{
			return;
		}
		// Admission requires a gameplay Pawn. An established connection can survive Pawn replacement.
		if (!bAdmitted && !Cast<AShooterCharacter>(PC->GetPawn()) && !Cast<APartnerCharacter>(PC->GetPawn()))
		{
			return;
		}
		if (!bAdmitted)
		{
			bAdmitted = WriteMarker(AdmittedPath, Conn->LowLevelGetRemoteAddress(true));
		}
		if (!bLoad)
		{
			return;
		}
		bReady = bReady || WriteMarker(ReadyPath, Conn->LowLevelGetRemoteAddress(true));
		if (Rows.IsEmpty() && !bQueuedHeader)
		{
			Rows = FString::Printf(TEXT("Utc,Pid,RttMs,InBytesPerSecond,OutBytesPerSecond,Shots,Damage,Kills,PktLag,PktIncomingLagMin,PktIncomingLagMax,PktLoss,%s\n"), InputColumns);
		}
		FString PacketSettings = TEXT(",,,");
#if DO_ENABLE_NET_TEST
		const FPacketSimulationSettings& Simulation = Driver->PacketSimulationSettings;
		PacketSettings = FString::Printf(TEXT("%d,%d,%d,%d"), Simulation.PktLag, Simulation.PktIncomingLagMin,
			Simulation.PktIncomingLagMax, Simulation.PktLoss);
#endif
		Rows += FString::Printf(TEXT("%s,%u,%.3f,%d,%d,%d,%d,%d,%s,%s\n"),
			*FDateTime::UtcNow().ToIso8601(), FPlatformProcess::GetCurrentProcessId(), PC->PlayerState->GetPingInMilliseconds(),
			Conn->InBytesPerSecond, Conn->OutBytesPerSecond, Shots, Damage, Kills, *PacketSettings,
			*InputValues(ArenaCapacityBots::Snapshot(World)));
		ResetEvents();
	}

	void ObserveHealth(UWorld& World)
	{
		for (auto It = ObservedHealth.CreateIterator(); It; ++It)
		{
			if (!It->IsValid())
			{
				It.RemoveCurrent();
			}
		}
		for (TActorIterator<APawn> It(&World); It; ++It)
		{
			APawn* Pawn = *It;
			if (!Cast<AEnemyBase>(Pawn) && !Cast<AShooterCharacter>(Pawn) && !Cast<APartnerCharacter>(Pawn))
			{
				continue;
			}
			const IAbilitySystemInterface* Actor = Cast<IAbilitySystemInterface>(Pawn);
			UAbilitySystemComponent* ASC = Actor ? Actor->GetAbilitySystemComponent() : nullptr;
			if (!ASC || ObservedHealth.Contains(ASC) || !ASC->HasAttributeSetForAttribute(UOutlierVitalAttributeSet::GetHealthAttribute()))
			{
				continue;
			}
			ObservedHealth.Add(ASC);
			if (Slot != INDEX_NONE)
			{
				if (UOutlierAbilitySystemComponent* OutlierASC = Cast<UOutlierAbilitySystemComponent>(ASC))
				{
					OutlierASC->OnDamageApplied.AddLambda([this, Owner = TWeakObjectPtr<APawn>(Pawn)]
					{
						if (bReady && Owner.IsValid() && Owner->GetWorld() == ActiveWorld.Get())
						{
							++Damage;
						}
					});
				}
			}
			ASC->GetGameplayAttributeValueChangeDelegate(UOutlierVitalAttributeSet::GetHealthAttribute())
				.AddLambda([this, Owner = TWeakObjectPtr<APawn>(Pawn)](const FOnAttributeChangeData& Data)
				{
					if (bReady && Owner.IsValid() && Owner->GetWorld() == ActiveWorld.Get() && Data.NewValue < Data.OldValue)
					{
						Damage += Slot == INDEX_NONE;
						Kills += Cast<AEnemyBase>(Owner.Get()) && Data.OldValue > 0.f && Data.NewValue <= 0.f;
					}
				});
		}
	}

	void ObserveShot(const FWallShotObservation& Event)
	{
		const AActor* Owner = Event.Weapon ? Event.Weapon->GetOwner() : nullptr;
		if (bReady && !bFinishing && !bFinished && !bCsvWriteFailed && Owner && Owner->GetWorld() == ActiveWorld.Get() && Event.bPresentation == (Slot == INDEX_NONE) &&
			(Cast<AShooterCharacter>(Owner) || Cast<APartnerCharacter>(Owner)))
		{
			++Shots;
			RecordShotPresentation(Event, Cast<AShooterCharacter>(Owner) ? 1 : 2);
		}
	}

	void RecordShotPresentation(const FWallShotObservation& Event, int32 Role)
	{
		UWorld* World = ActiveWorld.Get();
		UNetDriver* Driver = World ? World->GetNetDriver() : nullptr;
		if (!Driver)
		{
			return;
		}
		const bool bServer = Slot != INDEX_NONE;
		const TSharedPtr<const FInternetAddr> Address = bServer ? Driver->GetLocalAddr()
			: Driver->ServerConnection ? Driver->ServerConnection->GetRemoteAddr() : nullptr;
		if (!Address.IsValid())
		{
			return;
		}
		const FString Utc = FDateTime::UtcNow().ToIso8601();
		for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
		{
			APlayerController* PC = It->Get();
			UNetConnection* Conn = PC ? PC->GetNetConnection() : nullptr;
			if (!PC || !PC->PlayerState || PC->PlayerState->GetPlayerId() < 0)
			{
				continue;
			}
			if (bServer)
			{
				const AActor* Target = PC->GetViewTarget();
				if (!Conn || Conn->GetConnectionState() != USOCK_Open || !Target ||
					!Event.Weapon->IsNetRelevantFor(PC, Target, Target->GetActorLocation()))
				{
					continue;
				}
			}
			else if (!PC->IsLocalController())
			{
				continue;
			}
			if (EventRows.IsEmpty() && !bQueuedEventHeader)
			{
				EventRows = TEXT("Utc,EventId,Type,Side,ConnectionId\n");
			}
			EventRows += FString::Printf(TEXT("%s,%d-%u-%u-%.6f,ShotPresentation,%s,%d-%d\n"),
				*Utc, Role, Event.ShotId, Event.EquipmentRevision, Event.ServerTime, bServer ? TEXT("server") : TEXT("client"),
				Address->GetPort(), PC->PlayerState->GetPlayerId());
		}
	}

	void ResetEvents()
	{
		Shots = 0;
		Damage = 0;
		Kills = 0;
	}

	static bool WriteMarker(const FString& Path, const FString& Detail = FString())
	{
		return FFileHelper::SaveStringToFile(FString::Printf(TEXT("%u\n%s\n"), FPlatformProcess::GetCurrentProcessId(), *Detail),
			*Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	static bool AppendCsv(const FString& Path, const FString& Data)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(OutlierArenaCapacity_CsvAppend);
		if (Data.IsEmpty() || FFileHelper::SaveStringToFile(Data, *Path,
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append))
		{
			return true;
		}
		UE_LOG(LogTemp, Error, TEXT("[ArenaCapacity] CSV append failed: %s"), *Path);
		return false;
	}

	void QueueCsvWrite()
	{
		if (CsvWrite.IsValid())
		{
			if (!CsvWrite.IsReady())
			{
				return;
			}
			bCsvWriteFailed = !CsvWrite.Consume();
		}
		if (bCsvWriteFailed || (Rows.IsEmpty() && EventRows.IsEmpty()))
		{
			return;
		}

		// A single in-flight batch keeps both files ordered. The game thread owns the next batch.
		bQueuedHeader |= !Rows.IsEmpty();
		bQueuedEventHeader |= !EventRows.IsEmpty();
		CsvWrite = Async(EAsyncExecution::ThreadPool,
			[Csv = CsvPath, Events = EventPath, Data = MoveTemp(Rows), EventData = MoveTemp(EventRows)]()
			{
				const bool bRowsSaved = AppendCsv(Csv, Data);
				const bool bEventsSaved = AppendCsv(Events, EventData);
				return bRowsSaved && bEventsSaved;
			});
	}

	void Finish()
	{
#if CSV_PROFILER
		if (bCsvCapture && !ProfileResult.IsValid())
		{
			ProfileResult = FCsvProfiler::Get()->EndCapture();
		}
#endif
		QueueCsvWrite();
		if (CsvWrite.IsValid())
		{
			return;
		}
#if CSV_PROFILER
		if (bCsvCapture && !ProfileResult.IsReady())
		{
			return;
		}
		bCsvCapture = false;
#endif
		if (bTracing)
		{
			FTraceAuxiliary::Stop();
			bTracing = false;
		}
		bFinished = true;
		if (!bCsvWriteFailed)
		{
			WriteMarker(FinishedPath);
		}
	}

	void DrainCsvOnExit()
	{
		if (CsvWrite.IsValid())
		{
			CsvWrite.Wait();
		}
		QueueCsvWrite();
		if (CsvWrite.IsValid())
		{
			CsvWrite.Wait();
		}
	}

	FString Output, ClientLabel, CsvPath, BeginPath, EndPath, BootPath, AdmittedPath, ReadyPath, FinishedPath, Rows;
	FString EventPath, EventRows;
#if CSV_PROFILER
	FString ClientProfileBeginPath, ClientProfileStartedPath;
	TSharedFuture<FString> ProfileResult;
	bool bClientProfile = false;
#endif
	TFuture<bool> CsvWrite;
	TWeakObjectPtr<UWorld> ActiveWorld;
	TSet<TWeakObjectPtr<UAbilitySystemComponent>> ObservedHealth;
	ArenaCapacityBots::FCounts Counts;
	double TickStart = 0.0, IntervalMs = 0.0, NextSample = 0.0, NextFlush = 0.0;
	int32 Slot = INDEX_NONE, Shots = 0, Damage = 0, Kills = 0;
	bool bProxy = false, bAdmitted = false, bLoad = false, bBooted = false, bReady = false, bFinished = false;
	bool bProfile = false, bTracing = false, bCsvCapture = false, bFinishing = false;
	bool bQueuedHeader = false, bQueuedEventHeader = false, bCsvWriteFailed = false;
};

FArenaCapacityProbe ArenaCapacityProbe;
FDelayedAutoRegisterHelper ArenaCapacityRegistration(EDelayedRegisterRunPhase::EndOfEngineInit, []
{
	ArenaCapacityProbe.Install();
});
}

#endif
