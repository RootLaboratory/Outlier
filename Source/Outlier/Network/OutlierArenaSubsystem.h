#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Engine/EngineTypes.h"
#include "GameplayTagContainer.h"
#include "Subsystems/WorldSubsystem.h"
#include "TimerManager.h"
#include "OutlierArenaInstance.h"
#include "OutlierArenaSubsystem.generated.h"

class ULevel;
class ULevelStreaming;
struct FGameOverStreamingStatus;
struct FWorldPartitionStreamingSource;
class ULevelStreamingDynamic;
class AActor;
class FDataValidationContext;
class UOutlierAudioSubsystem;
class UOutlierArenaSettings;
class AOutlierDeathDebrisActor;

UENUM(BlueprintType)
enum class EOutlierGameplayReloadPhase : uint8
{
	Ready,
	WaitingForUnload,
	WaitingForGCPurge,
	WaitingForClientAcks,
	WaitingForStreaming,
	Failed
};

UENUM(BlueprintType)
enum class EOutlierGameplayReloadFailure : uint8
{
	None,
	InvalidRuntime,
	GameplayLevelsUnavailable,
	LevelStateChangeRejected,
	RequiredClientDisconnected,
	WorkerStallTimeout
};

DECLARE_MULTICAST_DELEGATE(FOnArenaShown);
DECLARE_MULTICAST_DELEGATE(FOnListenArenaLoadFailed);
DECLARE_MULTICAST_DELEGATE(FOnArenaReleased);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnArenaGameplayGenerationEvent, uint32 /*Generation*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(
	FOnArenaGameplayReloadStalled,
	uint32 /*Generation*/,
	EOutlierGameplayReloadPhase /*Phase*/,
	FString /*Diagnostic*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(
	FOnArenaGameplayReloadFailed,
	uint32 /*Generation*/,
	EOutlierGameplayReloadFailure /*Failure*/);

enum class EOutlierListenArenaAdmission : uint8
{
	Loading,
	Ready,
	Busy,
	Failed
};

UCLASS()
class OUTLIER_API UOutlierArenaSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void PostInitialize() override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	FOutlierArenaInstance* AcquireArena(bool bRequireFullContent = true);
	EOutlierListenArenaAdmission GetListenArenaAdmission(bool bRequireFullContent = false) const;
	void ReleaseArena();
	void EnsureArenaLoaded(const FGuid& MatchId = FGuid(), bool bUseStageBootstrap = false);
	void SetListenGuestArenaPreload(const FGuid& MatchId, bool bStart);
	uint32 ReserveGameplayGeneration();
	void CancelGameplayGeneration(uint32 Generation);
	bool CommitGameplayGeneration(uint32 Generation);
	bool ReloadGameplayLevels(uint32 Generation, bool bWaitForClientAcks);
	bool BeginClientGameplayReload(uint32 Generation);
	bool SynchronizeClientGameplayGeneration(uint32 Generation);
	// 원본 Enemy의 풀 반환/파괴와 독립적이되, 확정된 Gameplay 세대 안에서만 유지한다.
	bool IsDeathDebrisGenerationCurrent(uint32 Generation) const;
	FTimerHandle ScheduleDeathDebris(uint32 Generation, float Delay, FTimerDelegate Callback);
	bool RegisterDeathDebrisActor(AOutlierDeathDebrisActor* Debris, uint32 Generation);
	void UnregisterDeathDebrisActor(AOutlierDeathDebrisActor* Debris);
	void AllowGameplayLevelLoad(uint32 Generation);
	bool RetryStalledGameplayReload(uint32 Generation);
	void FailGameplayReload(uint32 Generation, EOutlierGameplayReloadFailure Failure);
	// void DumpGameplayReloadState() const;
	// void DumpGameplayActorState() const;

	bool IsGameplayLevelsConfigured() const;
	bool IsGameplayLevelsReady() const;
	bool IsGameplayReloadBootstrapReady() const;
	bool IsGameplayReloadUnloaded(uint32 Generation) const;
	void SuspendGameplayVisibilityForConnection(APlayerController* PlayerController) const;
	ULevel* GetArenaLoadedLevel() const;
	bool IsPersistentArenaWorld() const;
	bool IsActorOwnedByArena(const AActor* Actor) const;
#if WITH_EDITOR
	// 에디터에 배치된 전투 Actor가 리로드 대상 Gameplay 서브레벨에 있는지 검사한다.
	static bool ValidateGameplayActorPlacement(
		const AActor* Actor, FDataValidationContext& Context);
	static bool IsGameplaySublevelPackage(
		const UWorld* ArenaMap, const FString& LevelPackageName);
#endif
	const UWorld* GetArenaWorld() const;
	bool IsArenaReady() const;
	bool IsArenaContentReady() const;
	bool IsArenaStartContentReady() const;
	bool UsesListenStageBootstrap() const { return !ListenStageByLevel.IsEmpty(); }
	bool IsArenaDestinationStageReady(const AActor* Destination) const;
	void PrioritizeListenStage(uint8 Stage);
	FGameOverStreamingStatus GetGameOverStreamingStatus(
		const TArray<FWorldPartitionStreamingSource>& Sources) const;
	uint32 GetGameplayGeneration() const { return GameplayGeneration; }
	EOutlierGameplayReloadPhase GetGameplayReloadPhase() const;
	bool IsGameplayReloadStalled(uint32 Generation) const;
	static bool IsGameplayGenerationNewer(uint32 Candidate, uint32 Reference);
	static bool HasGameplayReloadTimedOut(double ElapsedSeconds, double TimeoutSeconds);
	static bool CanCompleteGameplayReload(
		const TArray<TWeakObjectPtr<AActor>>& OldActors,
		bool bUnloaded,
		bool bCanLoad,
		bool bLevelsShown);

	FOnArenaShown OnArenaShown;
	FOnArenaShown OnListenInitialContentReady;
	FOnListenArenaLoadFailed OnListenBackgroundLoadFailed;
	FOnListenArenaLoadFailed OnListenArenaLoadFailed;
	FOnArenaReleased OnArenaReleased;
	FOnArenaGameplayGenerationEvent OnArenaGameplayReloadStarted;
	FOnArenaGameplayGenerationEvent OnArenaGameplayUnloaded;
	// 기존 전투 시스템의 GC 경계 이벤트. 설정된 서브레벨과 이전 Actor가 모두 정리된 뒤 발생한다.
	FOnArenaGameplayGenerationEvent OnArenaGameplayGCReady;
	FOnArenaGameplayGenerationEvent OnArenaGameplayReady;
	FOnArenaGameplayGenerationEvent OnArenaGameplayReloadResumed;
	FOnArenaGameplayReloadStalled OnArenaGameplayReloadStalled;
	FOnArenaGameplayReloadFailed OnArenaGameplayReloadFailed;

private:
	void ClearDeathDebris();
	TMap<uint64, FTimerHandle> PendingDeathDebris;
	TSet<TWeakObjectPtr<AOutlierDeathDebrisActor>> DeathDebrisActors;
	uint64 NextDeathDebrisRequestId = 0;
	bool bDeathDebrisReleased = false;
	friend class FOutlierDeathDebrisLifecycleTest;
	friend class FEnemyPoolRuntimeTest;
	friend class FOutlierArenaMusicPreloadTest;
	uint64 RequestLevelMusicPreload(const TSoftObjectPtr<UWorld>& Map);
	void SetLevelMusicPreload(ULevelStreaming* Level, const TSoftObjectPtr<UWorld>& Map, bool bLoaded);
	void ReleaseLevelMusicPreload(ULevelStreaming* Level);
	void ClearLevelMusicPreloads();
	void PreloadInitiallyRequestedLevelMusic();
	TWeakObjectPtr<UOutlierAudioSubsystem> CachedAudioSubsystem;
	TMap<FString, TArray<FGameplayTag>> BgmPreloadMappings;
	TMap<TWeakObjectPtr<ULevelStreaming>, uint64> LevelMusicPreloadRequests;

	struct FPendingGameplayReload
	{
		uint32 Generation = 0;
		EOutlierGameplayReloadPhase Phase = EOutlierGameplayReloadPhase::Ready;
		EOutlierGameplayReloadFailure Failure = EOutlierGameplayReloadFailure::None;
		TArray<TWeakObjectPtr<AActor>> OldActors;
		// TArray<TArray<TWeakObjectPtr<AActor>>> OldActorsByLevel;
		// TArray<int32> OldActorCounts;
		// TArray<uint8> UnloadedLevelLogged;
		// TArray<uint8> ShownLevelLogged;
		TWeakObjectPtr<ULevel> StableArenaLevel;
		// 확정 후 스냅샷/페어 준비가 끝나야 실제 unload를 진행한다.
		bool bUnloadRequested = false;
		bool bCanLoad = false;
		bool bUnloaded = false;
		bool bGCRequested = false;
		bool bIsStalled = false;
		double PhaseStartTime = 0.0;
		double ReloadStartTime = 0.0;
		double LoadRequestTime = 0.0;
	};

	void PreloadArena();
	bool ResolveGameplaySublevels(const UWorld* ArenaWorld);
	bool ResolvePersistentGameplayLevels();
	bool CreateListenGameplayLevels(bool bMakeVisible);
	bool HasInitialStreamingFailure(bool bRequireFullContent = true) const;
	void ResolveListenStages(const UOutlierArenaSettings& Settings);
	void ShowListenGuestPreloadedLevels(bool bUseStageBootstrap);
	bool IsListenStageReady(uint8 Stage) const;
	void RequestListenStage(uint8 Stage);
	void RequestNextListenStage();
	void DiscardListenGuestArenaPreload();
	void QueueArenaInstancesForRemoval();
	void BeginInitialListenStreamingPriority();
	void EndInitialListenStreamingPriority();
	ULevelStreamingDynamic* LoadLevelInstance(const TSoftObjectPtr<UWorld>& Map, const FString& InstanceName,
		bool bMakeVisible = true, bool bStartLoaded = true);
	void RequestGameplayLevelsLoaded(bool bLoaded);
	bool AreGameplayLevelsUnloaded() const;
	bool AreGameplayLevelsShown() const;
	bool TickArenaLevels(float DeltaTime);
	void SetGameplayReloadPhase(EOutlierGameplayReloadPhase Phase);
	FString BuildGameplayReloadDiagnostic() const;
	void CaptureGameplayReloadActors(FPendingGameplayReload& Pending);
	// void LogGameplayLevelState(uint32 Generation, const TCHAR* Event) const;
	void EnsureArenaPollTicker();
	void RefreshArenaReadyState();
	void MarkListenArenaLoadFailed();

	UPROPERTY(Transient)
	FOutlierArenaInstance Arena;

	UPROPERTY(Transient)
	TArray<TObjectPtr<ULevelStreaming>> GameplayStreamingLevels;

	TArray<TWeakObjectPtr<ULevelStreaming>> ReleasingLevels;
	TOptional<FPendingGameplayReload> PendingGameplayReload;
	FTSTicker::FDelegateHandle ArenaPollTickerHandle;
	TArray<TSoftObjectPtr<UWorld>> GameplaySublevels;
	TArray<uint8> ListenStageByLevel;
	bool bListenStageRequested[5] = {};
	uint8 PriorityListenStage = 0;
	TSoftObjectPtr<UWorld> ArenaLevel;
	uint32 GameplayGeneration = 0;
	uint32 LastReservedGameplayGeneration = 0;
	uint32 ReservedGameplayGeneration = 0;
	friend class FOutlierArenaGenerationTransitionTest;
	friend class FOutlierInitialListenStreamingTest;
	friend class FOutlierListenArenaAdmissionTest;
	friend class FOutlierPresetGuideLifecycleTest;
	friend class FLevel1SuitUpgradeDoorTest;
	friend class FStatAllocatorCompletionTest;
	friend class FEnemyAdaptationRuntimeRegistrationTest;
	friend class FEnemyAdaptationGenerationDamageTest;
	friend class FOutlierArenaRecoveryWatchdogTest;
	friend class FOutlierClientReloadRecoveryTest;
	friend class FPresetUpgradeReadinessTest;
	bool bGameplayLevelsResolved = false;
	bool bInitialGameplayLevelsRequested = false;
	bool bPreloadAfterRelease = false;
	bool bArenaShownBroadcast = false;
	bool bInitialLoadStallLogged = false;
	bool bListenArenaInitialReady = false;
	bool bListenArenaLoadFailed = false;
	bool bOwnsInitialListenStreamingPriority = false;
	double InitialLoadStartTime = 0.0;
	FGuid ListenGuestPreloadMatchId;
	bool bListenGuestPreloadAdmitted = false;
	bool bListenGuestUsesStageBootstrap = false;
	bool bListenInitialContentAnnounced = false;
	bool bListenBackgroundFailureAnnounced = false;
};
