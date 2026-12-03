#include "Network/OutlierArenaSubsystem.h"
#include "Logging/OutlierLog.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "Enemy/Death/OutlierDeathDebrisActor.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/LevelStreamingAlwaysLoaded.h"
#include "Engine/LevelStreamingDynamic.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/UpdateLevelVisibilityLevelInfo.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/PlatformTime.h"
#include "OutlierArenaSettings.h"
#include "OutlierGameMode.h"
#include "Engine/NetConnection.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "LocalPlayerPostProcessSubsystem.h"
#include "PostProcess/MaterialPostProcessSubsystem.h"
#include "Cinematic/OutlierCinematicSubsystem.h"
#include "Network/OutlierGameOverStreaming.h"
#include "WorldPartition/DataLayer/DataLayerManager.h"
#include "WorldPartition/HLOD/HLODRuntimeSubsystem.h"
#include "WorldPartition/WorldPartition.h"
#include "WorldPartition/WorldPartitionRuntimeCell.h"
#include "WorldPartition/WorldPartitionStreamingSource.h"

#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

namespace
{
	void ResetPostProcessForGameplayReload(UWorld* World)
	{
		if (!World)
		{
			return;
		}
		if (UMaterialPostProcessSubsystem* MaterialPP = World->GetSubsystem<UMaterialPostProcessSubsystem>())
		{
			MaterialPP->ResetAllPostProcess();
		}
		if (UGameInstance* GameInstance = World->GetGameInstance())
		{
			for (ULocalPlayer* LocalPlayer : GameInstance->GetLocalPlayers())
			{
				// 스트리밍 리로드는 LocalPlayer/World를 유지한다. 구 인트로의 상태와 숨긴 메시를 명시적으로 정리한다.
				// 카메라 복구는 현재 로딩·사망 암전 사유를 보존하므로 새 Pawn이 준비되기 전에 화면을 열지 않는다.
				if (UOutlierCinematicSubsystem* Cinematic = LocalPlayer->GetSubsystem<UOutlierCinematicSubsystem>())
				{
					Cinematic->ClearLevelCinematics();
				}
				if (ULocalPlayerPostProcessSubsystem* PP = LocalPlayer->GetSubsystem<ULocalPlayerPostProcessSubsystem>())
				{
					// 사망 암전은 새 Pawn을 확인할 때 해제한다.
					PP->ResetAllPostProcess(true);
				}
			}
		}
	}

	const TCHAR* GetArenaReloadRole(const UWorld* World)
	{
		if (!World)
		{
			return TEXT("NoWorld");
		}
		switch (World->GetNetMode())
		{
		case NM_ListenServer: return TEXT("ListenServer");
		case NM_DedicatedServer: return TEXT("DedicatedServer");
		case NM_Client: return TEXT("Client");
		default: return TEXT("Standalone");
		}
	}

	int32 CountGameplayActors(const ULevel* Level)
	{
		int32 Count = 0;
		if (Level)
		{
			for (const AActor* Actor : Level->Actors)
			{
				Count += Actor && !Actor->IsA<AWorldSettings>() ? 1 : 0;
			}
		}
		return Count;
	}

	bool IsGameplayLevelUnloaded(const ULevelStreaming* Level)
	{
		return Level && !Level->IsLevelLoaded() && !Level->IsLevelVisible()
			&& !Level->GetLoadedLevel();
	}

	bool IsGameplayLevelShown(const ULevelStreaming* Level)
	{
		return Level && Level->IsLevelLoaded() && Level->IsLevelVisible()
			&& Level->GetLoadedLevel();
	}
}

void UOutlierArenaSubsystem::PostInitialize()
{
	Super::PostInitialize();
	UWorld* World = GetWorld();
	if (!World || !World->IsGameWorld() || IsRunningDedicatedServer() || World->GetNetMode() == NM_DedicatedServer) return;
	GetDefault<UOutlierArenaSettings>()->BuildBgmPreloadMappings(BgmPreloadMappings);
	if (UGameInstance* GameInstance = World->GetGameInstance())
	{
		CachedAudioSubsystem = GameInstance->GetSubsystem<UOutlierAudioSubsystem>();
	}
	// InitWorld의 서브시스템 준비 단계에서 기존 로드 요청을 관찰한다. BeginPlay/표시까지 기다리지 않는다.
	PreloadInitiallyRequestedLevelMusic();
}

void UOutlierArenaSubsystem::PreloadInitiallyRequestedLevelMusic()
{
	UWorld* World = GetWorld();
	if (!World || !CachedAudioSubsystem.IsValid() || BgmPreloadMappings.IsEmpty()) return;
	for (ULevelStreaming* Level : World->GetStreamingLevels())
	{
		if (Level && Level->ShouldBeLoaded()) SetLevelMusicPreload(Level, Level->GetWorldAsset(), true);
	}
}

void UOutlierArenaSubsystem::Deinitialize()
{
	EndInitialListenStreamingPriority();
	bDeathDebrisReleased = true;
	ClearDeathDebris();
	ReservedGameplayGeneration = 0;
	ClearLevelMusicPreloads();
	CachedAudioSubsystem.Reset();
	BgmPreloadMappings.Reset();
	if (ArenaPollTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ArenaPollTickerHandle);
		ArenaPollTickerHandle.Reset();
	}
	PendingGameplayReload.Reset();
	GameplayStreamingLevels.Reset();
	ReleasingLevels.Reset();
	Super::Deinitialize();
}

uint64 UOutlierArenaSubsystem::RequestLevelMusicPreload(const TSoftObjectPtr<UWorld>& Map)
{
	UOutlierAudioSubsystem* Audio = CachedAudioSubsystem.Get();
	if (!Audio || Map.IsNull()) return 0;
	const FString Package = UWorld::RemovePIEPrefix(Map.ToSoftObjectPath().GetLongPackageName());
	const TArray<FGameplayTag>* Contexts = BgmPreloadMappings.Find(Package);
	return Contexts ? Audio->RequestMusicPreload(GetWorld(), *Contexts) : 0;
}

void UOutlierArenaSubsystem::SetLevelMusicPreload(ULevelStreaming* Level,
	const TSoftObjectPtr<UWorld>& Map, bool bLoaded)
{
	if (!Level) return;
	if (!bLoaded)
	{
		ReleaseLevelMusicPreload(Level);
		return;
	}
	if (const uint64* Existing = LevelMusicPreloadRequests.Find(Level))
	{
		if (UOutlierAudioSubsystem* Audio = CachedAudioSubsystem.Get())
		{
			if (Audio->GetMusicPreloadState(*Existing) != EOutlierMusicPreloadState::Released) return;
		}
		LevelMusicPreloadRequests.Remove(Level);
	}
	const uint64 RequestId = RequestLevelMusicPreload(Map);
	if (RequestId != 0) LevelMusicPreloadRequests.Add(Level, RequestId);
}

void UOutlierArenaSubsystem::ReleaseLevelMusicPreload(ULevelStreaming* Level)
{
	uint64 RequestId = 0;
	if (!LevelMusicPreloadRequests.RemoveAndCopyValue(Level, RequestId)) return;
	if (UOutlierAudioSubsystem* Audio = CachedAudioSubsystem.Get()) Audio->ReleaseMusicPreload(RequestId);
}

void UOutlierArenaSubsystem::ClearLevelMusicPreloads()
{
	if (UOutlierAudioSubsystem* Audio = CachedAudioSubsystem.Get())
	{
		for (const auto& Pair : LevelMusicPreloadRequests) Audio->ReleaseMusicPreload(Pair.Value);
	}
	LevelMusicPreloadRequests.Reset();
}

void UOutlierArenaSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	if (AOutlierGameMode::IsDirectPairTestWorld(&InWorld))
	{
		// 테스트 맵 자체가 이미 로드되어 있다. 전역 Arena 맵/서브레벨을 추가로 로드하지 않는다.
		Arena.ArenaWorld = &InWorld;
		Arena.InstanceTransform = FTransform::Identity;
		RefreshArenaReadyState();
		return;
	}
	ArenaLevel = Settings->ArenaLevel;
	InitialLoadStartTime = FPlatformTime::Seconds();
	if (ArenaLevel.IsNull())
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Configure ArenaLevel in Outlier Arena settings"));
		MarkListenArenaLoadFailed();
		return;
	}

	if (Settings->ShouldUseExternalArenaHandoff(InWorld.GetNetMode()) && !IsPersistentArenaWorld())
	{
		// Dedicated Lobby는 연결만 넘긴다. 실제 Arena 월드는 별도 워커 프로세스가 소유한다.
		return;
	}

	if (IsPersistentArenaWorld())
	{
		// 전용 워커는 Arena 월드에 등록된 Blueprint 스트리밍 레벨을 그대로 사용한다.
		Arena.ArenaWorld = &InWorld;
		Arena.InstanceTransform = FTransform::Identity;
		if (ResolvePersistentGameplayLevels())
		{
			RequestGameplayLevelsLoaded(true);
			bInitialGameplayLevelsRequested = true;
			EnsureArenaPollTicker();
		}
		return;
	}

	if (InWorld.GetNetMode() == NM_ListenServer)
	{
		// Listen의 실제 Persistent Level은 Title이다. Arena에 등록된 서브레벨은
		// Title에 자동 등록되지 않으므로 Arena 맵의 Levels 목록을 읽어 형제로 로드한다.
		PreloadArena();
	}
}

bool UOutlierArenaSubsystem::IsGameplayLevelsConfigured() const
{
	if (!bGameplayLevelsResolved || GameplaySublevels.IsEmpty())
	{
		return false;
	}
	TSet<FString> Packages;
	for (const TSoftObjectPtr<UWorld>& Map : GameplaySublevels)
	{
		const FString Package = Map.ToSoftObjectPath().GetLongPackageName();
		if (Package.IsEmpty() || Package == ArenaLevel.ToSoftObjectPath().GetLongPackageName()
			|| Packages.Contains(Package))
		{
			return false;
		}
		Packages.Add(Package);
	}
	return true;
}

bool UOutlierArenaSubsystem::ResolveGameplaySublevels(const UWorld* ArenaWorld)
{
	GameplaySublevels.Reset();
	bGameplayLevelsResolved = false;
	if (!ArenaWorld)
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Arena map is unavailable for sublevel discovery"));
		return false;
	}
	for (const ULevelStreaming* StreamingLevel : ArenaWorld->GetStreamingLevels())
	{
		if (!StreamingLevel || StreamingLevel->IsA<ULevelStreamingAlwaysLoaded>())
		{
			continue;
		}
		if (!StreamingLevel->IsA<ULevelStreamingDynamic>())
		{
			UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Unsupported gameplay streaming type for %s"),
				*StreamingLevel->GetWorldAssetPackageName());
			GameplaySublevels.Reset();
			return false;
		}
		const FString Package = UWorld::RemovePIEPrefix(StreamingLevel->GetWorldAssetPackageName());
		if (Package.IsEmpty())
		{
			UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Arena contains a streaming level without a map"));
			GameplaySublevels.Reset();
			return false;
		}
		const FSoftObjectPath MapPath(Package + TEXT(".") + FPackageName::GetShortName(Package));
		GameplaySublevels.Add(TSoftObjectPtr<UWorld>(MapPath));
	}
	bGameplayLevelsResolved = true;
	if (!IsGameplayLevelsConfigured())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaLevels] Arena map must contain at least one valid, unique Blueprint-streamed gameplay sublevel"));
		GameplaySublevels.Reset();
		bGameplayLevelsResolved = false;
		return false;
	}
	return true;
}

bool UOutlierArenaSubsystem::ResolvePersistentGameplayLevels()
{
	UWorld* World = GetWorld();
	if (!World || !IsPersistentArenaWorld() || !ResolveGameplaySublevels(World))
	{
		return false;
	}
	GameplayStreamingLevels.Reset();
	for (ULevelStreaming* StreamingLevel : World->GetStreamingLevels())
	{
		if (!StreamingLevel || StreamingLevel->IsA<ULevelStreamingAlwaysLoaded>())
		{
			continue;
		}
		GameplayStreamingLevels.Add(StreamingLevel);
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaLoad][%s] Registered gameplay sublevel Map=%s Instance=%s"),
			GetArenaReloadRole(World),
			*UWorld::RemovePIEPrefix(StreamingLevel->GetWorldAssetPackageName()),
			*StreamingLevel->GetWorldAssetPackageName());
	}
	return GameplayStreamingLevels.Num() == GameplaySublevels.Num();
}

ULevelStreamingDynamic* UOutlierArenaSubsystem::LoadLevelInstance(
	const TSoftObjectPtr<UWorld>& Map, const FString& InstanceName, bool bMakeVisible, bool bStartLoaded)
{
	UWorld* World = GetWorld();
	if (!World || Map.IsNull())
	{
		return nullptr;
	}
	// 인스턴스 이름이 붙기 전 원본 맵으로 조회하고, 실제 레벨 요청보다 먼저 음원 로드를 시작한다.
	const uint64 MusicRequest = bStartLoaded ? RequestLevelMusicPreload(Map) : 0;
	bool bSuccess = false;
	ULevelStreamingDynamic::FLoadLevelInstanceParams Params(
		World, Map.ToSoftObjectPath().GetLongPackageName(), Arena.InstanceTransform);
	Params.OptionalLevelNameOverride = &InstanceName;
	Params.bInitiallyVisible = bMakeVisible;
	ULevelStreamingDynamic* Level = ULevelStreamingDynamic::LoadLevelInstance(Params, bSuccess);
	if (!bSuccess || !Level)
	{
		if (UOutlierAudioSubsystem* Audio = CachedAudioSubsystem.Get()) Audio->ReleaseMusicPreload(MusicRequest);
		UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Failed to create %s from %s"),
			*InstanceName, *Map.ToSoftObjectPath().ToString());
		return nullptr;
	}
	if (MusicRequest != 0) LevelMusicPreloadRequests.Add(Level, MusicRequest);
	Level->SetShouldBeLoaded(bStartLoaded);
	Level->SetShouldBeVisible(bMakeVisible);
	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaLoad][%s] Requested instance=%s Map=%s Visible=%d Load=%d"),
		GetArenaReloadRole(World), *Level->GetWorldAssetPackageName(),
		*Map.ToSoftObjectPath().GetLongPackageName(), bMakeVisible ? 1 : 0, bStartLoaded ? 1 : 0);
	return Level;
}

void UOutlierArenaSubsystem::PreloadArena()
{
	if (AOutlierGameMode::IsDirectPairTestWorld(GetWorld()))
	{
		return;
	}
	if (!GetWorld() || ArenaLevel.IsNull() || Arena.StreamingLevel || bPreloadAfterRelease)
	{
		return;
	}
	Arena = FOutlierArenaInstance();
	GameplaySublevels.Reset();
	ListenStageByLevel.Reset();
	bListenStageRequested[3] = false;
	bListenStageRequested[4] = false;
	bListenInitialContentAnnounced = false;
	bListenBackgroundFailureAnnounced = false;
	bGameplayLevelsResolved = false;
	Arena.InstanceTransform = FTransform::Identity;
	InitialLoadStartTime = FPlatformTime::Seconds();
	if (GetWorld()->GetNetMode() == NM_ListenServer && !bListenArenaInitialReady && !bListenArenaLoadFailed)
	{
		BeginInitialListenStreamingPriority();
	}
	Arena.StreamingLevel = LoadLevelInstance(
		ArenaLevel, TEXT("OutlierArena"), !ListenGuestPreloadMatchId.IsValid());
	bArenaShownBroadcast = false;
	bInitialGameplayLevelsRequested = false;
	bInitialLoadStallLogged = false;
	if (!Arena.StreamingLevel)
	{
		MarkListenArenaLoadFailed();
	}
	EnsureArenaPollTicker();
}

bool UOutlierArenaSubsystem::CreateListenGameplayLevels(bool bMakeVisible)
{
	if (!GetWorld() || !Arena.StreamingLevel || GameplayStreamingLevels.Num() != 0)
	{
		return false;
	}
	// 로드된 Arena와 같은 맵 에셋의 Levels 목록을 사용한다. 동적 인스턴스의
	// 서브레벨은 Title 월드에 자동 등록되지 않아 별도 인스턴스로 생성한다.
	const UWorld* ArenaMap = GetArenaWorld();
	if (!ArenaMap || ArenaMap->GetStreamingLevels().IsEmpty())
	{
		if (!bMakeVisible)
		{
			// 숨김 로드에서 목록을 얻지 못하면 입장 시 기존 경로가 목록을 다시 확인한다.
			bInitialGameplayLevelsRequested = true;
			return true;
		}
		ArenaMap = ArenaLevel.LoadSynchronous();
	}
	if (!ResolveGameplaySublevels(ArenaMap))
	{
		bInitialGameplayLevelsRequested = true;
		return false;
	}

	const bool bStageHost = GetWorld()->GetNetMode() == NM_ListenServer && !bListenArenaInitialReady;
	if (bStageHost || bListenGuestUsesStageBootstrap)
	{
		ResolveListenStages(*GetDefault<UOutlierArenaSettings>());
	}
	for (int32 Index = 0; Index < GameplaySublevels.Num(); ++Index)
	{
		const FString Name = FString::Printf(TEXT("OutlierGameplay%02d"), Index + 1);
		// 등록 순서를 보존해야 호스트와 게스트가 같은 네트워크 인스턴스 이름을 쓴다.
		const bool bDeferred = UsesListenStageBootstrap() && ListenStageByLevel[Index] > 2;
		ULevelStreamingDynamic* Level = LoadLevelInstance(
			GameplaySublevels[Index], Name, bMakeVisible && !bDeferred, !bDeferred);
		if (!Level)
		{
			for (ULevelStreaming* Created : GameplayStreamingLevels)
			{
				ReleaseLevelMusicPreload(Created);
				Created->SetShouldBeVisible(false);
				Created->SetShouldBeLoaded(false);
				Created->SetIsRequestingUnloadAndRemoval(true);
				ReleasingLevels.Add(Created);
			}
			GameplayStreamingLevels.Reset();
			ListenStageByLevel.Reset();
			bInitialGameplayLevelsRequested = true; // 틱마다 같은 이름의 인스턴스를 중복 생성하지 않는다.
			return false;
		}
		GameplayStreamingLevels.Add(Level);
	}
	bInitialGameplayLevelsRequested = true;
	return true;
}

void UOutlierArenaSubsystem::ResolveListenStages(const UOutlierArenaSettings& Settings)
{
	ListenStageByLevel.Reset();
	if (Settings.ListenStageMaps.Num() != 4 || GameplaySublevels.Num() != 8)
	{
		return;
	}
	TSet<int32> ConfiguredStages;
	TMap<FString, uint8> StageByPackage;
	for (const FOutlierListenStageMaps& Maps : Settings.ListenStageMaps)
	{
		if (Maps.Stage < 1 || Maps.Stage > 4 || ConfiguredStages.Contains(Maps.Stage))
		{
			return;
		}
		ConfiguredStages.Add(Maps.Stage);
		for (FSoftObjectPath Map : {Maps.Environment.ToSoftObjectPath(), Maps.Gameplay.ToSoftObjectPath()})
		{
			Map.FixupCoreRedirects();
			const FString Package = Map.GetLongPackageName();
			if (Package.IsEmpty() || StageByPackage.Contains(Package))
			{
				return;
			}
			StageByPackage.Add(Package, static_cast<uint8>(Maps.Stage));
		}
	}

	// 에셋 설정이 실제 스트리밍 목록 전체와 맞을 때만 첫 입장 조건을 줄인다.
	TArray<uint8> ResolvedStages;
	for (const TSoftObjectPtr<UWorld>& Map : GameplaySublevels)
	{
		const uint8* Stage = StageByPackage.Find(Map.ToSoftObjectPath().GetLongPackageName());
		if (!Stage)
		{
			return;
		}
		ResolvedStages.Add(*Stage);
	}
	ListenStageByLevel = MoveTemp(ResolvedStages);
}

void UOutlierArenaSubsystem::BeginInitialListenStreamingPriority()
{
	AWorldSettings* WorldSettings = GetWorld()->GetWorldSettings(false, false);
	if (WorldSettings && !WorldSettings->bHighPriorityLoadingLocal)
	{
		// 타이틀 월드의 첫 로딩 동안 엔진이 비동기 로드와 액터 등록에 추가 시간을 쓸 수 있게 한다.
		// 다른 코드에서 이미 활성화한 우선순위는 이 서브시스템이 해제하지 않는다.
		WorldSettings->bHighPriorityLoadingLocal = true;
		bOwnsInitialListenStreamingPriority = true;
	}
}

void UOutlierArenaSubsystem::EndInitialListenStreamingPriority()
{
	if (!bOwnsInitialListenStreamingPriority)
	{
		return;
	}
	if (UWorld* World = GetWorld())
	{
		if (AWorldSettings* WorldSettings = World->GetWorldSettings(false, false))
		{
			WorldSettings->bHighPriorityLoadingLocal = false;
		}
	}
	bOwnsInitialListenStreamingPriority = false;
}

void UOutlierArenaSubsystem::EnsureArenaLoaded(const FGuid& MatchId, bool bUseStageBootstrap)
{
	bDeathDebrisReleased = false;
	if (AOutlierGameMode::IsDirectPairTestWorld(GetWorld()))
	{
		RefreshArenaReadyState();
		return;
	}
	UWorld* World = GetWorld();
	if (!World || World->GetNetMode() != NM_Client || ArenaLevel.IsNull())
	{
		return;
	}
	if (IsPersistentArenaWorld())
	{
		if (GameplayStreamingLevels.IsEmpty() && ResolvePersistentGameplayLevels())
		{
			RequestGameplayLevelsLoaded(true);
			bInitialGameplayLevelsRequested = true;
		}
		EnsureArenaPollTicker();
		return;
	}
	if (MatchId.IsValid())
	{
		bListenGuestUsesStageBootstrap = bUseStageBootstrap;
	}
	if (ListenGuestPreloadMatchId.IsValid())
	{
		if (ListenGuestPreloadMatchId != MatchId || HasInitialStreamingFailure(!bListenGuestUsesStageBootstrap))
		{
			DiscardListenGuestArenaPreload();
		}
		else
		{
			// 게임플레이 컨트롤러의 입장 요청이 같은 매치의 숨김 인스턴스를 표시한다.
			OUTLIER_LOG(Network, LogTemp, Display, TEXT("[ArenaLoad][Client] Reuse hidden preload MatchId=%s"),
				*MatchId.ToString());
			ListenGuestPreloadMatchId.Invalidate();
			bListenGuestPreloadAdmitted = true;
			InitialLoadStartTime = FPlatformTime::Seconds();
			bInitialGameplayLevelsRequested = !GameplayStreamingLevels.IsEmpty();
			ShowListenGuestPreloadedLevels(bListenGuestUsesStageBootstrap);
		}
	}
	if (!ReleasingLevels.IsEmpty() && !Arena.StreamingLevel)
	{
		bPreloadAfterRelease = true;
		EnsureArenaPollTicker();
		return;
	}
	if (!Arena.StreamingLevel)
	{
		PreloadArena();
	}
	else
	{
		SetLevelMusicPreload(Arena.StreamingLevel, ArenaLevel, true);
		Arena.StreamingLevel->SetShouldBeLoaded(true);
		Arena.StreamingLevel->SetShouldBeVisible(true);
		EnsureArenaPollTicker();
	}
}

void UOutlierArenaSubsystem::ShowListenGuestPreloadedLevels(bool bUseStageBootstrap)
{
	if (!bUseStageBootstrap || !UsesListenStageBootstrap())
	{
		// 이어하기는 숨김 선로딩에서 보류한 Stage까지 요청해야 전체 준비 ACK를 보낼 수 있다.
		ListenStageByLevel.Reset();
		RequestGameplayLevelsLoaded(true);
		return;
	}
	for (int32 Index = 0; Index < GameplayStreamingLevels.Num(); ++Index)
	{
		if (ListenStageByLevel[Index] <= 2)
		{
			GameplayStreamingLevels[Index]->SetShouldBeVisible(true);
		}
	}
}

void UOutlierArenaSubsystem::SetListenGuestArenaPreload(const FGuid& MatchId, bool bStart)
{
	UWorld* World = GetWorld();
	if (!MatchId.IsValid() || !World || World->GetNetMode() != NM_Client || ArenaLevel.IsNull()
		|| IsPersistentArenaWorld() || AOutlierGameMode::IsDirectPairTestWorld(World))
	{
		return;
	}
	if (!bStart)
	{
		if (ListenGuestPreloadMatchId == MatchId)
		{
			DiscardListenGuestArenaPreload();
		}
		return;
	}
	if (ListenGuestPreloadMatchId == MatchId || bPreloadAfterRelease
		|| (Arena.StreamingLevel && !ListenGuestPreloadMatchId.IsValid()))
	{
		return;
	}
	if (ListenGuestPreloadMatchId.IsValid())
	{
		DiscardListenGuestArenaPreload();
	}
	ListenGuestPreloadMatchId = MatchId;
	// 숨김 선로딩은 초기 Stage부터 시작하고, 입장 RPC가 이어하기의 전체 준비 여부를 확정한다.
	bListenGuestUsesStageBootstrap = true;
	OUTLIER_LOG(Network, LogTemp, Display, TEXT("[ArenaLoad][Client] Begin hidden preload MatchId=%s"),
		*MatchId.ToString());
	if (ReleasingLevels.IsEmpty())
	{
		PreloadArena();
	}
	EnsureArenaPollTicker();
}

void UOutlierArenaSubsystem::DiscardListenGuestArenaPreload()
{
	ListenGuestPreloadMatchId.Invalidate();
	bListenGuestPreloadAdmitted = false;
	QueueArenaInstancesForRemoval();
}

FOutlierArenaInstance* UOutlierArenaSubsystem::AcquireArena(bool bRequireFullContent)
{
	RefreshArenaReadyState();
	if (Arena.bInUse || !(bRequireFullContent ? Arena.bReady : IsArenaStartContentReady()))
	{
		UE_LOG(LogTemp, Warning, TEXT("[ArenaLevels] AcquireArena rejected: content not ready or busy"));
		return nullptr;
	}
	Arena.bInUse = true;
	bDeathDebrisReleased = false;
	return &Arena;
}

EOutlierListenArenaAdmission UOutlierArenaSubsystem::GetListenArenaAdmission(bool bRequireFullContent) const
{
	if (Arena.bInUse || bPreloadAfterRelease || PendingGameplayReload.IsSet())
	{
		return EOutlierListenArenaAdmission::Busy;
	}
	if (Arena.bReady || (!bRequireFullContent && IsArenaStartContentReady()))
	{
		return EOutlierListenArenaAdmission::Ready;
	}
	if (bListenArenaLoadFailed || (bRequireFullContent && bListenInitialContentAnnounced && HasInitialStreamingFailure()))
	{
		return EOutlierListenArenaAdmission::Failed;
	}
	return bListenArenaInitialReady && !UsesListenStageBootstrap()
		? EOutlierListenArenaAdmission::Busy : EOutlierListenArenaAdmission::Loading;
}

void UOutlierArenaSubsystem::ReleaseArena()
{
	PriorityListenStage = 0;
	bDeathDebrisReleased = true;
	EndInitialListenStreamingPriority();
	ClearDeathDebris();
	ClearLevelMusicPreloads();
	ReservedGameplayGeneration = 0;
	Arena.bInUse = false;
	Arena.PairId = INDEX_NONE;
	PendingGameplayReload.Reset();
	OnArenaReleased.Broadcast();
	if (!Arena.StreamingLevel)
	{
		return; // Worker leaves its real Persistent map when the process exits.
	}
	Arena.bReady = false;
	bArenaShownBroadcast = false;
	bPreloadAfterRelease = true;
	QueueArenaInstancesForRemoval();
}

void UOutlierArenaSubsystem::QueueArenaInstancesForRemoval()
{
	for (ULevelStreaming* Level : GameplayStreamingLevels)
	{
		if (Level)
		{
			ReleaseLevelMusicPreload(Level);
			Level->SetShouldBeVisible(false);
			Level->SetShouldBeLoaded(false);
			Level->SetIsRequestingUnloadAndRemoval(true);
			ReleasingLevels.Add(Level);
		}
	}
	GameplayStreamingLevels.Reset();
	if (Arena.StreamingLevel)
	{
		ReleaseLevelMusicPreload(Arena.StreamingLevel);
		Arena.StreamingLevel->SetShouldBeVisible(false);
		Arena.StreamingLevel->SetShouldBeLoaded(false);
		Arena.StreamingLevel->SetIsRequestingUnloadAndRemoval(true);
		ReleasingLevels.Add(Arena.StreamingLevel);
		Arena.StreamingLevel = nullptr;
	}
	EnsureArenaPollTicker();
}

void UOutlierArenaSubsystem::RequestGameplayLevelsLoaded(bool bLoaded)
{
	for (int32 Index = 0; Index < GameplayStreamingLevels.Num(); ++Index)
	{
		ULevelStreaming* Level = GameplayStreamingLevels[Index];
		if (!Level)
		{
			continue;
		}
		// 동적 인스턴스의 패키지명 대신 최초 발견한 원본 맵을 사용한다. 수명 키는 레벨 객체다.
		if (GameplaySublevels.IsValidIndex(Index)) SetLevelMusicPreload(Level, GameplaySublevels[Index], bLoaded);
		if (bLoaded)
		{
			Level->SetShouldBeLoaded(true);
			Level->SetShouldBeVisible(true);
		}
		else
		{
			Level->SetShouldBeVisible(false);
			Level->SetShouldBeLoaded(false);
		}
	}
}

bool UOutlierArenaSubsystem::AreGameplayLevelsUnloaded() const
{
	if (!IsGameplayLevelsConfigured()
		|| GameplayStreamingLevels.Num() != GameplaySublevels.Num())
	{
		return false;
	}
	for (const ULevelStreaming* Level : GameplayStreamingLevels)
	{
		if (!IsGameplayLevelUnloaded(Level))
		{
			return false;
		}
	}
	return true;
}

bool UOutlierArenaSubsystem::AreGameplayLevelsShown() const
{
	if (AOutlierGameMode::IsDirectPairTestWorld(GetWorld()))
	{
		return GetWorld()->PersistentLevel != nullptr;
	}
	if (!IsGameplayLevelsConfigured()
		|| GameplayStreamingLevels.Num() != GameplaySublevels.Num())
	{
		return false;
	}
	for (const ULevelStreaming* Level : GameplayStreamingLevels)
	{
		if (!IsGameplayLevelShown(Level))
		{
			return false;
		}
	}
	return true;
}

bool UOutlierArenaSubsystem::IsGameplayLevelsReady() const
{
	return !PendingGameplayReload.IsSet() && AreGameplayLevelsShown();
}

bool UOutlierArenaSubsystem::IsGameplayReloadBootstrapReady() const
{
	// 새 연결도 스트리밍 목록만 확보되면 unload/GC 절차에 참여할 수 있다.
	// 서브레벨 표시까지 요구하면 서버의 load 승인과 클라이언트 unload ACK가 서로를 기다린다.
	return GetArenaLoadedLevel() && IsGameplayLevelsConfigured()
		&& GameplayStreamingLevels.Num() == GameplaySublevels.Num();
}

bool UOutlierArenaSubsystem::IsArenaContentReady() const
{
	return Arena.bReady && IsGameplayLevelsReady();
}

bool UOutlierArenaSubsystem::IsListenStageReady(uint8 Stage) const
{
	if (ListenStageByLevel.Num() != GameplayStreamingLevels.Num())
	{
		return false;
	}
	bool bFoundStage = false;
	for (int32 Index = 0; Index < ListenStageByLevel.Num(); ++Index)
	{
		if (ListenStageByLevel[Index] == Stage)
		{
			bFoundStage = true;
			if (!IsGameplayLevelShown(GameplayStreamingLevels[Index]))
			{
				return false;
			}
		}
	}
	return bFoundStage;
}

bool UOutlierArenaSubsystem::IsArenaStartContentReady() const
{
	if (!UsesListenStageBootstrap())
	{
		return IsArenaContentReady();
	}
	return !bPreloadAfterRelease && !PendingGameplayReload.IsSet()
		&& IsGameplayLevelShown(Arena.StreamingLevel)
		&& IsListenStageReady(1) && IsListenStageReady(2);
}

bool UOutlierArenaSubsystem::IsArenaDestinationStageReady(const AActor* Destination) const
{
	if (!UsesListenStageBootstrap())
	{
		return true;
	}
	if (!IsValid(Destination) || !IsArenaStartContentReady())
	{
		return false;
	}
	for (int32 Index = 0; Index < GameplayStreamingLevels.Num(); ++Index)
	{
		const ULevelStreaming* Level = GameplayStreamingLevels[Index];
		if (Level && Level->GetLoadedLevel() == Destination->GetLevel())
		{
			return IsListenStageReady(ListenStageByLevel[Index]);
		}
	}
	return true;
}

void UOutlierArenaSubsystem::PrioritizeListenStage(uint8 Stage)
{
	if (Stage == 3 || Stage == 4)
	{
		PriorityListenStage = Stage;
	}
}

void UOutlierArenaSubsystem::RequestListenStage(uint8 Stage)
{
	bListenStageRequested[Stage] = true;
	for (int32 Index = 0; Index < ListenStageByLevel.Num(); ++Index)
	{
		if (ListenStageByLevel[Index] == Stage)
		{
			ULevelStreaming* Level = GameplayStreamingLevels[Index];
			SetLevelMusicPreload(Level, GameplaySublevels[Index], true);
			Level->SetShouldBeLoaded(true);
			Level->SetShouldBeVisible(true);
		}
	}
	OUTLIER_LOG(Network, LogTemp, Display, TEXT("[ArenaLoad][%s] BackgroundStageRequested Stage=%u"),
		GetArenaReloadRole(GetWorld()), Stage);
}

void UOutlierArenaSubsystem::RequestNextListenStage()
{
	if (!bListenInitialContentAnnounced || bPreloadAfterRelease || PendingGameplayReload.IsSet()
		|| ListenStageByLevel.Num() != GameplayStreamingLevels.Num())
	{
		return;
	}
	if (PriorityListenStage != 0 && !bListenStageRequested[PriorityListenStage])
	{
		RequestListenStage(PriorityListenStage);
		return;
	}
	const bool bFailed = HasInitialStreamingFailure();
	if (bFailed && !bListenBackgroundFailureAnnounced)
	{
		bListenBackgroundFailureAnnounced = true;
		// 전체 준비로 대기하던 이어하기도 실패한 레벨을 확인할 수 있게 다시 평가한다.
		OnListenBackgroundLoadFailed.Broadcast();
	}
	// 먼저 요청한 Stage의 표시가 끝난 뒤 다음 Stage를 요청한다.
	constexpr uint8 BackgroundStages[] = {3, 4};
	for (uint8 Stage : BackgroundStages)
	{
		if (bListenStageRequested[Stage] && !IsListenStageReady(Stage) && !bFailed)
		{
			return;
		}
	}
	for (uint8 Stage : BackgroundStages)
	{
		if (!bListenStageRequested[Stage])
		{
			RequestListenStage(Stage);
			return;
		}
	}
}

FGameOverStreamingStatus UOutlierArenaSubsystem::GetGameOverStreamingStatus(
	const TArray<FWorldPartitionStreamingSource>& Sources) const
{
	FGameOverStreamingStatus Status;
	const UWorld* World = GetWorld();
	const ULevel* LoadedArenaLevel = GetArenaLoadedLevel();
	if (!World || !LoadedArenaLevel)
	{
		Status.PendingContent.Add(TEXT("Arena persistent level"));
	}
	if (!IsArenaContentReady() || PendingGameplayReload.IsSet())
	{
		Status.PendingContent.Add(TEXT("Arena gameplay levels or reload"));
		Status.bFailed = GetGameplayReloadPhase() == EOutlierGameplayReloadPhase::Failed;
	}

	auto AddRequiredLevel = [&Status](const ULevelStreaming* Level)
	{
		if (!Level)
		{
			return;
		}
		const FName Package = Level->GetWorldAssetPackageFName();
		if (Status.RequiredContent.Contains(Package))
		{
			return;
		}
		Status.RequiredContent.Add(Package);
		if (!IsGameplayLevelShown(Level) || Level->GetLevelStreamingState() != ELevelStreamingState::LoadedVisible
			|| Level->IsStreamingStatePending())
		{
			Status.PendingContent.Add(Package.ToString());
			Status.bFailed |= Level->GetLevelStreamingState() == ELevelStreamingState::FailedToLoad;
		}
	};
	AddRequiredLevel(Arena.StreamingLevel);
	if (LoadedArenaLevel)
	{
		Status.RequiredContent.Add(LoadedArenaLevel->GetOutermost()->GetFName());
	}
	for (const ULevelStreaming* Level : GameplayStreamingLevels)
	{
		AddRequiredLevel(Level);
	}
	if (!World)
	{
		return Status;
	}
	for (const ULevelStreaming* Level : World->GetStreamingLevels())
	{
		// WP 셀은 요청 플래그 대신 아래에서 사망 시점에 고정한 소스 범위로 확인한다.
		if (Level && !Level->GetWorldPartitionCell() && Level->ShouldBeLoaded() && Level->ShouldBeVisible())
		{
			AddRequiredLevel(Level);
		}
	}

	const UWorldPartition* Partition = LoadedArenaLevel ? LoadedArenaLevel->GetWorldPartition() : nullptr;
	if (!Partition)
	{
		return Status;
	}
	const UDataLayerManager* DataLayers = Partition->GetDataLayerManager();
	if (!Partition->IsInitialized() || !DataLayers || Sources.IsEmpty())
	{
		Status.PendingContent.Add(TEXT("World Partition or gameplay streaming source"));
		return Status;
	}

	const TArray<FName> ActiveDataLayers = DataLayers->GetEffectiveActiveDataLayerNames().Array();
	const FTransform WorldToPartition = Partition->GetInstanceTransform().Inverse();
	TArray<FWorldPartitionStreamingQuerySource> Queries;
	FWorldPartitionStreamingQuerySource& AlwaysLoaded = Queries.AddDefaulted_GetRef();
	AlwaysLoaded.bSpatialQuery = false;
	AlwaysLoaded.DataLayers = ActiveDataLayers;
	for (const FWorldPartitionStreamingSource& Source : Sources)
	{
		if (Source.TargetState != EStreamingSourceTargetState::Activated)
		{
			continue;
		}
		FWorldPartitionStreamingQuerySource& Query = Queries.AddDefaulted_GetRef();
		Query.Location = WorldToPartition.TransformPosition(Source.Location);
		Query.Rotation = WorldToPartition.TransformRotation(Source.Rotation.Quaternion()).Rotator();
		Query.TargetBehavior = Source.TargetBehavior;
		Query.TargetGrids = Source.TargetGrids;
		Query.Shapes = Source.Shapes;
		Query.DataLayers = ActiveDataLayers;
	}
	const bool bCellsReady = Partition->IsStreamingCompleted(EWorldPartitionRuntimeCellState::Activated, Queries, true);
	TArray<const IWorldPartitionCell*> Cells;
	Partition->GetIntersectingCells(Queries, Cells);
	for (const IWorldPartitionCell* Cell : Cells)
	{
		const UWorldPartitionRuntimeCell* RuntimeCell = Cast<const UWorldPartitionRuntimeCell>(Cell);
		if (!RuntimeCell || (RuntimeCell->GetIsHLOD() && !UWorldPartitionHLODRuntimeSubsystem::IsHLODEnabled()))
		{
			continue;
		}
		Status.RequiredContent.Add(RuntimeCell->GetFName());
		if (!bCellsReady && RuntimeCell->GetCurrentState() != EWorldPartitionRuntimeCellState::Activated)
		{
			Status.PendingContent.Add(RuntimeCell->GetDebugName());
		}
	}
	if (!bCellsReady)
	{
		Status.PendingContent.Add(TEXT("World Partition activation"));
		for (const ULevelStreaming* Level : World->GetStreamingLevels())
		{
			const UWorldPartitionRuntimeCell* Cell = Level
				? Cast<const UWorldPartitionRuntimeCell>(Level->GetWorldPartitionCell()) : nullptr;
			if (Cell && Status.RequiredContent.Contains(Cell->GetFName())
				&& Level->GetLevelStreamingState() == ELevelStreamingState::FailedToLoad)
			{
				Status.bFailed = true;
			}
		}
	}
	return Status;
}

bool UOutlierArenaSubsystem::IsArenaReady() const
{
	return Arena.bReady;
}

void UOutlierArenaSubsystem::RefreshArenaReadyState()
{
	if (bPreloadAfterRelease || PendingGameplayReload.IsSet())
	{
		return;
	}
	const bool bStaticReady = IsPersistentArenaWorld()
		? GetWorld() && GetWorld()->PersistentLevel
		: Arena.StreamingLevel && Arena.StreamingLevel->IsLevelLoaded()
			&& Arena.StreamingLevel->IsLevelVisible() && Arena.StreamingLevel->GetLoadedLevel();
	Arena.bReady = bStaticReady && AreGameplayLevelsShown();
	if (UsesListenStageBootstrap() && !bListenInitialContentAnnounced && IsArenaStartContentReady())
	{
		bListenInitialContentAnnounced = true;
		bListenGuestPreloadAdmitted = false;
		if (GetWorld()->GetNetMode() == NM_ListenServer)
		{
			bListenArenaInitialReady = true;
			EndInitialListenStreamingPriority();
		}
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaLoad][%s] InitialStagesReady Stages=1,2 ElapsedMs=%.1f"),
			GetArenaReloadRole(GetWorld()), (FPlatformTime::Seconds() - InitialLoadStartTime) * 1000.0);
		OnListenInitialContentReady.Broadcast();
	}
	if (Arena.bReady && !bArenaShownBroadcast)
	{
		bArenaShownBroadcast = true;
		bListenGuestPreloadAdmitted = false;
		if (GetWorld()->GetNetMode() == NM_ListenServer)
		{
			bListenArenaInitialReady = true;
		}
		EndInitialListenStreamingPriority();
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaLoad][%s] Initial content ready Persistent=%s PersistentActors=%d GameplayLevels=%d ElapsedMs=%.1f"),
			GetArenaReloadRole(GetWorld()), *GetNameSafe(GetArenaLoadedLevel()),
			CountGameplayActors(GetArenaLoadedLevel()), GameplayStreamingLevels.Num(),
			InitialLoadStartTime > 0.0 ? (FPlatformTime::Seconds() - InitialLoadStartTime) * 1000.0 : 0.0);
		// LogGameplayLevelState(0, TEXT("InitialReady"));
		OnArenaShown.Broadcast();
	}
}

void UOutlierArenaSubsystem::MarkListenArenaLoadFailed()
{
	if (!GetWorld() || GetWorld()->GetNetMode() != NM_ListenServer
		|| bListenArenaInitialReady || bListenArenaLoadFailed)
	{
		return;
	}

	bListenArenaLoadFailed = true;
	EndInitialListenStreamingPriority();
	UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Listen initial load failed: %s"), *BuildGameplayReloadDiagnostic());
	OnListenArenaLoadFailed.Broadcast();
}

uint32 UOutlierArenaSubsystem::ReserveGameplayGeneration()
{
	if (AOutlierGameMode::IsDirectPairTestWorld(GetWorld()))
	{
		// Persistent 테스트 Actor는 재생성 대상이 아니다. 체크포인트 리로드는 PIE 재시작으로 시험한다.
		UE_LOG(LogTemp, Warning, TEXT("[DirectPairTest] Gameplay reload is unavailable; restart PIE to reset the test map"));
		return 0;
	}
	if (!GetWorld() || GetWorld()->GetNetMode() == NM_Client || PendingGameplayReload.IsSet()
		|| ReservedGameplayGeneration != 0 || !AreGameplayLevelsShown() || !GetArenaLoadedLevel())
	{
		return 0;
	}
	// 예약은 현재 실행을 바꾸지 않는다. 취소한 토큰도 지연 요청과 구분하기 위해 재발급하지 않는다.
	if (++LastReservedGameplayGeneration == 0)
	{
		++LastReservedGameplayGeneration;
	}
	ReservedGameplayGeneration = LastReservedGameplayGeneration;
	return ReservedGameplayGeneration;
}

void UOutlierArenaSubsystem::CancelGameplayGeneration(uint32 Generation)
{
	if (Generation != 0 && ReservedGameplayGeneration == Generation)
	{
		ReservedGameplayGeneration = 0;
	}
}

bool UOutlierArenaSubsystem::SynchronizeClientGameplayGeneration(uint32 Generation)
{
	if (!GetWorld() || GetWorld()->GetNetMode() != NM_Client) return false;
	if (Generation == GameplayGeneration) return true;
	// 정상 재접속은 구세대 레벨이 없는 새 클라이언트다. 서버 로딩 RPC의 세대만 수락하며,
	// 이미 참여 중인 리로드를 건너뛰거나 지연 요청으로 세대를 되돌리지 않는다.
	if (PendingGameplayReload.IsSet() || !IsGameplayGenerationNewer(Generation, GameplayGeneration)) return false;
	GameplayGeneration = Generation;
	LastReservedGameplayGeneration = Generation;
	ClearDeathDebris();
	return true;
}

bool UOutlierArenaSubsystem::IsDeathDebrisGenerationCurrent(uint32 Generation) const
{
	return !bDeathDebrisReleased && GetWorld() && Generation == GameplayGeneration;
}

FTimerHandle UOutlierArenaSubsystem::ScheduleDeathDebris(
	uint32 Generation, float Delay, FTimerDelegate Callback)
{
	FTimerHandle Handle;
	if (!IsDeathDebrisGenerationCurrent(Generation) || GetWorld()->GetNetMode() == NM_DedicatedServer
		|| !Callback.IsBound() || Delay <= 0.0f) return Handle;

	const uint64 RequestId = ++NextDeathDebrisRequestId;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this,
		[this, Generation, RequestId, Callback = MoveTemp(Callback)]() mutable
		{
			// 취소 직전에 복사된 콜백도 등록/세대를 함께 검사한다. 같은 월드가 남아 있어도 재생하지 않는다.
			if (PendingDeathDebris.Remove(RequestId) == 0 || !IsDeathDebrisGenerationCurrent(Generation)) return;
			Callback.ExecuteIfBound();
		}), Delay, false);
	PendingDeathDebris.Add(RequestId, Handle);
	return Handle;
}

bool UOutlierArenaSubsystem::RegisterDeathDebrisActor(AOutlierDeathDebrisActor* Debris, uint32 Generation)
{
	if (!IsValid(Debris) || Debris->GetWorld() != GetWorld()
		|| !IsDeathDebrisGenerationCurrent(Generation) || GetWorld()->GetNetMode() == NM_DedicatedServer) return false;
	DeathDebrisActors.Add(Debris);
	return true;
}

void UOutlierArenaSubsystem::UnregisterDeathDebrisActor(AOutlierDeathDebrisActor* Debris)
{
	DeathDebrisActors.Remove(Debris);
}

void UOutlierArenaSubsystem::ClearDeathDebris()
{
	// 먼저 소유 목록을 비운다. Destroy/타이머 정리의 재진입에서도 같은 연출을 두 번 처리하지 않는다.
	TMap<uint64, FTimerHandle> Timers = MoveTemp(PendingDeathDebris);
	TSet<TWeakObjectPtr<AOutlierDeathDebrisActor>> Actors = MoveTemp(DeathDebrisActors);
	if (!Timers.IsEmpty() || !Actors.IsEmpty())
	{
		OUTLIER_LOG(Network, LogTemp, Display, TEXT("[DeathDebris] Clear Generation=%u Timers=%d Actors=%d"),
			GameplayGeneration, Timers.Num(), Actors.Num());
	}
	if (UWorld* World = GetWorld())
	{
		for (auto& Entry : Timers) World->GetTimerManager().ClearTimer(Entry.Value);
	}
	for (const TWeakObjectPtr<AOutlierDeathDebrisActor>& Entry : Actors)
	{
		if (AOutlierDeathDebrisActor* Debris = Entry.Get()) Debris->Destroy();
	}
}

bool UOutlierArenaSubsystem::CommitGameplayGeneration(uint32 Generation)
{
	if (!GetWorld() || GetWorld()->GetNetMode() == NM_Client || Generation == 0
		|| Generation != ReservedGameplayGeneration || PendingGameplayReload.IsSet()
		|| !AreGameplayLevelsShown() || !GetArenaLoadedLevel())
	{
		return false;
	}

	// 여기부터 이전 실행으로 돌아가지 않는다. 새 Actor 생성 전에 구세대 수명을 함께 닫는다.
	GameplayGeneration = Generation;
	ReservedGameplayGeneration = 0;
	ClearDeathDebris();
	PendingGameplayReload.Emplace();
	FPendingGameplayReload& Pending = PendingGameplayReload.GetValue();
	Pending.Generation = Generation;
	Pending.Phase = EOutlierGameplayReloadPhase::WaitingForUnload;
	Pending.PhaseStartTime = FPlatformTime::Seconds();
	Pending.ReloadStartTime = Pending.PhaseStartTime;
	CaptureGameplayReloadActors(Pending);
	Arena.bReady = false;
	OnArenaGameplayReloadStarted.Broadcast(Generation);
	return PendingGameplayReload.IsSet() && PendingGameplayReload->Generation == Generation
		&& PendingGameplayReload->Phase == EOutlierGameplayReloadPhase::WaitingForUnload;
}

void UOutlierArenaSubsystem::CaptureGameplayReloadActors(FPendingGameplayReload& Pending)
{
	Pending.StableArenaLevel = GetArenaLoadedLevel();
	// Pending.OldActorCounts.SetNumZeroed(GameplayStreamingLevels.Num());
	// Pending.OldActorsByLevel.SetNum(GameplayStreamingLevels.Num());
	// Pending.UnloadedLevelLogged.Init(0, GameplayStreamingLevels.Num());
	// Pending.ShownLevelLogged.Init(0, GameplayStreamingLevels.Num());
	for (int32 Index = 0; Index < GameplayStreamingLevels.Num(); ++Index)
	{
		const ULevel* Loaded = GameplayStreamingLevels[Index]
			? GameplayStreamingLevels[Index]->GetLoadedLevel() : nullptr;
		if (!Loaded)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[ArenaReload][%s] Gen=%u Capture missing loaded level Index=%d Map=%s"),
				GetArenaReloadRole(GetWorld()), Pending.Generation, Index,
				*GameplaySublevels[Index].ToSoftObjectPath().GetLongPackageName());
			continue;
		}
		for (AActor* Actor : Loaded->Actors)
		{
			if (Actor && !Actor->IsA<AWorldSettings>())
			{
				Pending.OldActors.Add(Actor);
				// Pending.OldActorsByLevel[Index].Add(Actor);
				// ++Pending.OldActorCounts[Index];
			}
		}
	}
	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaReload][%s] Gen=%u Begin Levels=%d OldActors=%d Persistent=%s PersistentActors=%d"),
		GetArenaReloadRole(GetWorld()), Pending.Generation, GameplayStreamingLevels.Num(),
		Pending.OldActors.Num(), *GetNameSafe(Pending.StableArenaLevel.Get()),
		CountGameplayActors(Pending.StableArenaLevel.Get()));
	// LogGameplayLevelState(Pending.Generation, TEXT("BeforeUnload"));
}

/*
void UOutlierArenaSubsystem::LogGameplayLevelState(uint32 Generation, const TCHAR* Event) const
{
	const FPendingGameplayReload* Pending = PendingGameplayReload.IsSet()
		? &PendingGameplayReload.GetValue() : nullptr;
	const double ElapsedMs = Pending
		? (FPlatformTime::Seconds() - Pending->ReloadStartTime) * 1000.0 : 0.0;
	for (int32 Index = 0; Index < GameplaySublevels.Num(); ++Index)
	{
		const ULevelStreaming* Level = GameplayStreamingLevels.IsValidIndex(Index)
			? GameplayStreamingLevels[Index].Get() : nullptr;
		UE_LOG(LogTemp, Display,
			TEXT("[ArenaReload][%s] Gen=%u Event=%s Index=%d Map=%s Instance=%s Loaded=%d Visible=%d Actors=%d OldActors=%d ElapsedMs=%.1f"),
			GetArenaReloadRole(GetWorld()), Generation, Event, Index,
			*GameplaySublevels[Index].ToSoftObjectPath().GetLongPackageName(),
			Level ? *Level->GetWorldAssetPackageName() : TEXT("null"),
			Level && Level->IsLevelLoaded() ? 1 : 0,
			Level && Level->IsLevelVisible() ? 1 : 0,
			CountGameplayActors(Level ? Level->GetLoadedLevel() : nullptr),
			Pending && Pending->OldActorCounts.IsValidIndex(Index)
				? Pending->OldActorCounts[Index] : 0, ElapsedMs);
	}
}
*/

bool UOutlierArenaSubsystem::ReloadGameplayLevels(uint32 Generation, bool bWaitForClientAcks)
{
	// 전용 워커는 실제 Arena Persistent 아래의 등록된 스트리밍 레벨을 전환한다.
	// Listen은 Title에 동적으로 만든 Arena 지형과 게임플레이 레벨 중 뒤의 목록만 전환한다.
	// 게임플레이 서브레벨이 하나 이상 등록된 맵만 리로드할 수 있다.
	if (!GetWorld() || GetWorld()->GetNetMode() == NM_Client || Generation == 0
		|| Generation != GameplayGeneration || !PendingGameplayReload.IsSet()
		|| PendingGameplayReload->Generation != Generation || PendingGameplayReload->bUnloadRequested
		|| PendingGameplayReload->Phase != EOutlierGameplayReloadPhase::WaitingForUnload
		|| !AreGameplayLevelsShown() || !GetArenaLoadedLevel())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReload][%s] Reject server reload Gen=%u CurrentGen=%u Phase=%s LevelsReady=%d Persistent=%s"),
			GetArenaReloadRole(GetWorld()), Generation, GameplayGeneration,
			*UEnum::GetValueAsString(GetGameplayReloadPhase()),
			AreGameplayLevelsShown() ? 1 : 0, *GetNameSafe(GetArenaLoadedLevel()));
		return false;
	}
	FPendingGameplayReload& Pending = PendingGameplayReload.GetValue();
	Pending.bUnloadRequested = true;
	Pending.bCanLoad = !bWaitForClientAcks;
	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaReload][%s] Gen=%u UnloadRequested WaitClientAcks=%d"),
		GetArenaReloadRole(GetWorld()), Generation, bWaitForClientAcks ? 1 : 0);
	Arena.bReady = false;
	ResetPostProcessForGameplayReload(GetWorld());
	RequestGameplayLevelsLoaded(false);
	EnsureArenaPollTicker();
	return true;
}

bool UOutlierArenaSubsystem::BeginClientGameplayReload(uint32 Generation)
{
	if (!GetWorld() || GetWorld()->GetNetMode() != NM_Client
		|| !IsGameplayGenerationNewer(Generation, GameplayGeneration)
		|| PendingGameplayReload.IsSet() || !IsGameplayReloadBootstrapReady())
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReload][Client] Reject client reload Gen=%u CurrentGen=%u Phase=%s Levels=%d/%d Persistent=%s"),
			Generation, GameplayGeneration,
			*UEnum::GetValueAsString(GetGameplayReloadPhase()),
			GameplayStreamingLevels.Num(), GameplaySublevels.Num(),
			*GetNameSafe(GetArenaLoadedLevel()));
		return false;
	}
	GameplayGeneration = Generation;
	LastReservedGameplayGeneration = Generation;
	ClearDeathDebris();
	PendingGameplayReload.Emplace();
	FPendingGameplayReload& Pending = PendingGameplayReload.GetValue();
	Pending.Generation = Generation;
	Pending.bUnloadRequested = true;
	Pending.Phase = EOutlierGameplayReloadPhase::WaitingForUnload;
	Pending.PhaseStartTime = FPlatformTime::Seconds();
	Pending.ReloadStartTime = Pending.PhaseStartTime;
	CaptureGameplayReloadActors(Pending);
	OUTLIER_LOG(Network, LogTemp, Display, TEXT("[ArenaReload][Client] Gen=%u UnloadRequested"), Generation);
	Arena.bReady = false;
	ResetPostProcessForGameplayReload(GetWorld());
	OnArenaGameplayReloadStarted.Broadcast(Generation);
	if (!PendingGameplayReload.IsSet() || PendingGameplayReload->Generation != Generation
		|| PendingGameplayReload->Phase == EOutlierGameplayReloadPhase::Failed)
	{
		return false;
	}
	RequestGameplayLevelsLoaded(false);
	EnsureArenaPollTicker();
	return true;
}

void UOutlierArenaSubsystem::AllowGameplayLevelLoad(uint32 Generation)
{
	if (PendingGameplayReload.IsSet() && PendingGameplayReload->Generation == Generation)
	{
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaReload][%s] Gen=%u LoadAuthorized Phase=%s LocalUnloaded=%d ElapsedMs=%.1f"),
			GetArenaReloadRole(GetWorld()), Generation,
			*UEnum::GetValueAsString(PendingGameplayReload->Phase),
			PendingGameplayReload->bUnloaded ? 1 : 0,
			(FPlatformTime::Seconds() - PendingGameplayReload->ReloadStartTime) * 1000.0);
		PendingGameplayReload->bCanLoad = true;
		EnsureArenaPollTicker();
	}
	else
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][%s] Reject load authorization Gen=%u PendingGen=%u Phase=%s"),
			GetArenaReloadRole(GetWorld()), Generation,
			PendingGameplayReload.IsSet() ? PendingGameplayReload->Generation : 0,
			*UEnum::GetValueAsString(GetGameplayReloadPhase()));
	}
}

bool UOutlierArenaSubsystem::IsGameplayReloadUnloaded(uint32 Generation) const
{
	return PendingGameplayReload.IsSet() && PendingGameplayReload->Generation == Generation
		&& PendingGameplayReload->bUnloaded;
}

void UOutlierArenaSubsystem::SuspendGameplayVisibilityForConnection(
	APlayerController* PlayerController) const
{
	UNetConnection* Connection = PlayerController ? PlayerController->GetNetConnection() : nullptr;
	if (!Connection)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][%s] No connection while suspending gameplay visibility PC=%s"),
			GetArenaReloadRole(GetWorld()), *GetNameSafe(PlayerController));
		return;
	}
	// Close the old actor channels before the client begins unloading. This matters
	// for placed replicated actors: a late SerializeNewActor against the unloaded
	// level can permanently close its channel for this connection.
	for (const ULevelStreaming* GameplayLevel : GameplayStreamingLevels)
	{
		if (!GameplayLevel)
		{
			UE_LOG(LogTemp, Error,
				TEXT("[ArenaReload][%s] Gen=%u Null gameplay streaming level while hiding client visibility"),
				GetArenaReloadRole(GetWorld()), GameplayGeneration);
			continue;
		}
		const FString Expected = UWorld::RemovePIEPrefix(
			GameplayLevel->GetWorldAssetPackageName());
		FName VisiblePackage = NAME_None;
		for (const FName& VisibleName : Connection->ClientVisibleLevelNames)
		{
			if (UWorld::RemovePIEPrefix(VisibleName.ToString()) == Expected)
			{
				VisiblePackage = VisibleName;
				break;
			}
		}
		if (VisiblePackage.IsNone())
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[ArenaReload][%s] Client level not visible before reload PC=%s Gen=%u Instance=%s"),
				GetArenaReloadRole(GetWorld()), *GetNameSafe(PlayerController),
				GameplayGeneration, *Expected);
			continue;
		}
		FUpdateLevelVisibilityLevelInfo Visibility;
		Visibility.PackageName = VisiblePackage;
		Visibility.bIsVisible = false;
		Visibility.bSkipCloseOnError = true;
		Connection->UpdateLevelVisibility(Visibility);
		OUTLIER_LOG(Network, LogTemp, Display,
			TEXT("[ArenaReload][%s] SuspendedClientLevel PC=%s Gen=%u Package=%s"),
			GetArenaReloadRole(GetWorld()), *GetNameSafe(PlayerController),
			GameplayGeneration, *VisiblePackage.ToString());
	}
}

EOutlierGameplayReloadPhase UOutlierArenaSubsystem::GetGameplayReloadPhase() const
{
	return PendingGameplayReload.IsSet()
		? PendingGameplayReload->Phase : EOutlierGameplayReloadPhase::Ready;
}

bool UOutlierArenaSubsystem::IsGameplayReloadStalled(uint32 Generation) const
{
	return PendingGameplayReload.IsSet() && PendingGameplayReload->Generation == Generation
		&& PendingGameplayReload->bIsStalled;
}

bool UOutlierArenaSubsystem::IsGameplayGenerationNewer(uint32 Candidate, uint32 Reference)
{
	return Candidate != 0 && static_cast<int32>(Candidate - Reference) > 0;
}

bool UOutlierArenaSubsystem::HasGameplayReloadTimedOut(double ElapsedSeconds, double TimeoutSeconds)
{
	return TimeoutSeconds > 0.0 && ElapsedSeconds >= TimeoutSeconds;
}

bool UOutlierArenaSubsystem::CanCompleteGameplayReload(
	const TArray<TWeakObjectPtr<AActor>>& OldActors,
	bool bUnloaded,
	bool bCanLoad,
	bool bLevelsShown)
{
	if (!bUnloaded || !bCanLoad || !bLevelsShown)
	{
		return false;
	}
	for (const TWeakObjectPtr<AActor>& Actor : OldActors)
	{
		if (Actor.IsValid(true))
		{
			return false;
		}
	}
	return true;
}

void UOutlierArenaSubsystem::SetGameplayReloadPhase(EOutlierGameplayReloadPhase Phase)
{
	if (!PendingGameplayReload.IsSet() || PendingGameplayReload->Phase == Phase)
	{
		return;
	}
	FPendingGameplayReload& Pending = PendingGameplayReload.GetValue();
	const bool bWasStalled = Pending.bIsStalled;
	const EOutlierGameplayReloadPhase PreviousPhase = Pending.Phase;
	const double Now = FPlatformTime::Seconds();
	OUTLIER_LOG(Network, LogTemp, Display,
		TEXT("[ArenaReload][%s] Gen=%u Phase=%s->%s PhaseMs=%.1f TotalMs=%.1f"),
		GetArenaReloadRole(GetWorld()), Pending.Generation,
		*UEnum::GetValueAsString(PreviousPhase), *UEnum::GetValueAsString(Phase),
		(Now - Pending.PhaseStartTime) * 1000.0,
		(Now - Pending.ReloadStartTime) * 1000.0);
	Pending.Phase = Phase;
	Pending.PhaseStartTime = Now;
	Pending.bIsStalled = false;
	if (bWasStalled)
	{
		OnArenaGameplayReloadResumed.Broadcast(Pending.Generation);
	}
}

FString UOutlierArenaSubsystem::BuildGameplayReloadDiagnostic() const
{
	if (!PendingGameplayReload.IsSet())
	{
		FString Levels;
		for (const ULevelStreaming* Level : GameplayStreamingLevels)
		{
			Levels += FString::Printf(TEXT(" [%s L=%d V=%d]"),
				Level ? *Level->GetWorldAssetPackageName() : TEXT("null"),
				Level && Level->IsLevelLoaded() ? 1 : 0,
				Level && Level->IsLevelVisible() ? 1 : 0);
		}
		return FString::Printf(TEXT("No pending reload; gameplay levels=%d ready=%d%s"),
			GameplayStreamingLevels.Num(), AreGameplayLevelsShown() ? 1 : 0, *Levels);
	}
	const FPendingGameplayReload& Pending = PendingGameplayReload.GetValue();
	FString Levels;
	for (const ULevelStreaming* Level : GameplayStreamingLevels)
	{
		Levels += FString::Printf(TEXT(" [%s L=%d V=%d]"),
			Level ? *Level->GetWorldAssetPackageName() : TEXT("null"),
			Level && Level->IsLevelLoaded() ? 1 : 0,
			Level && Level->IsLevelVisible() ? 1 : 0);
	}
	return FString::Printf(
		TEXT("Generation=%u Phase=%s Elapsed=%.2f Unloaded=%d CanLoad=%d GCRequested=%d OldActors=%d%s"),
		Pending.Generation, *UEnum::GetValueAsString(Pending.Phase),
		FPlatformTime::Seconds() - Pending.PhaseStartTime,
		Pending.bUnloaded ? 1 : 0, Pending.bCanLoad ? 1 : 0,
		Pending.bGCRequested ? 1 : 0, Pending.OldActors.Num(), *Levels);
}

/*
void UOutlierArenaSubsystem::DumpGameplayReloadState() const
{
	UE_LOG(LogTemp, Display, TEXT("[ArenaLevels] %s"), *BuildGameplayReloadDiagnostic());
	LogGameplayLevelState(PendingGameplayReload.IsSet()
		? PendingGameplayReload->Generation : GameplayGeneration, TEXT("ManualDump"));
	if (PendingGameplayReload.IsSet())
	{
		int32 TotalSurvivors = 0;
		for (int32 Index = 0; Index < PendingGameplayReload->OldActorsByLevel.Num(); ++Index)
		{
			int32 LevelSurvivors = 0;
			for (const TWeakObjectPtr<AActor>& OldActor : PendingGameplayReload->OldActorsByLevel[Index])
			{
				if (!OldActor.IsValid(true))
				{
					continue;
				}
				if (LevelSurvivors++ < 50)
				{
					UE_LOG(LogTemp, Warning,
						TEXT("[ArenaReload][%s] Gen=%u Map=%s OldActorStillValid=%s"),
						GetArenaReloadRole(GetWorld()), PendingGameplayReload->Generation,
						*GameplaySublevels[Index].ToSoftObjectPath().GetLongPackageName(),
						*GetPathNameSafe(OldActor.Get(true)));
				}
			}
			TotalSurvivors += LevelSurvivors;
			UE_LOG(LogTemp, Display,
				TEXT("[ArenaReload][%s] Gen=%u Map=%s OldActorSurvivors=%d%s"),
				GetArenaReloadRole(GetWorld()), PendingGameplayReload->Generation,
				*GameplaySublevels[Index].ToSoftObjectPath().GetLongPackageName(),
				LevelSurvivors,
				LevelSurvivors > 50 ? TEXT(" (first 50 shown)") : TEXT(""));
		}
		UE_LOG(LogTemp, Display,
			TEXT("[ArenaReload][%s] Gen=%u OldActorSurvivorsTotal=%d"),
			GetArenaReloadRole(GetWorld()), PendingGameplayReload->Generation,
			TotalSurvivors);
	}
}

void UOutlierArenaSubsystem::DumpGameplayActorState() const
{
	const auto DumpLevel = [this](const ULevel* Level, const FString& Label)
	{
		UE_LOG(LogTemp, Display,
			TEXT("[ArenaActors][%s] Level=%s Loaded=%d Actors=%d"),
			GetArenaReloadRole(GetWorld()), *Label, Level ? 1 : 0,
			CountGameplayActors(Level));
		if (!Level)
		{
			return;
		}
		int32 Listed = 0;
		for (const AActor* Actor : Level->Actors)
		{
			if (!Actor || Actor->IsA<AWorldSettings>())
			{
				continue;
			}
			if (Listed++ < 50)
			{
				UE_LOG(LogTemp, Display,
					TEXT("[ArenaActors][%s] Level=%s Actor=%s Class=%s Valid=%d"),
					GetArenaReloadRole(GetWorld()), *Label, *GetPathNameSafe(Actor),
					*GetNameSafe(Actor->GetClass()), IsValid(Actor) ? 1 : 0);
			}
		}
		if (Listed > 50)
		{
			UE_LOG(LogTemp, Display,
				TEXT("[ArenaActors][%s] Level=%s OmittedActors=%d"),
				GetArenaReloadRole(GetWorld()), *Label, Listed - 50);
		}
	};
	DumpLevel(GetArenaLoadedLevel(), TEXT("PersistentArena"));
	for (int32 Index = 0; Index < GameplaySublevels.Num(); ++Index)
	{
		const ULevelStreaming* Streaming = GameplayStreamingLevels.IsValidIndex(Index)
			? GameplayStreamingLevels[Index].Get() : nullptr;
		DumpLevel(Streaming ? Streaming->GetLoadedLevel() : nullptr,
			GameplaySublevels[Index].ToSoftObjectPath().GetLongPackageName());
	}
}
*/

void UOutlierArenaSubsystem::FailGameplayReload(
	uint32 Generation, EOutlierGameplayReloadFailure Failure)
{
	if (!PendingGameplayReload.IsSet())
	{
		// 서버 streaming이 끝나도 페어 ready 대기는 남을 수 있다. 그 실행의 실패만 허용한다.
		const AOutlierGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr;
		if (Generation != GameplayGeneration || !Mode || !Mode->IsGameplayReloadInProgress(Generation))
		{
			return;
		}
		PendingGameplayReload.Emplace();
		PendingGameplayReload->Generation = Generation;
	}
	// 완료된 실행이나 취소한 예약의 지연 실패는 현재 전환을 종료하지 않는다.
	if (!PendingGameplayReload.IsSet() || PendingGameplayReload->Generation != Generation
		|| PendingGameplayReload->Phase == EOutlierGameplayReloadPhase::Failed)
	{
		return;
	}
	PendingGameplayReload->Phase = EOutlierGameplayReloadPhase::Failed;
	PendingGameplayReload->Failure = Failure;
	PendingGameplayReload->bIsStalled = false;
	UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Reload failed: %s"),
		*BuildGameplayReloadDiagnostic());
	OnArenaGameplayReloadFailed.Broadcast(Generation, Failure);
}

bool UOutlierArenaSubsystem::RetryStalledGameplayReload(uint32 Generation)
{
	if (!IsGameplayReloadStalled(Generation))
	{
		return false;
	}
	PendingGameplayReload->bIsStalled = false;
	PendingGameplayReload->PhaseStartTime = FPlatformTime::Seconds();
	// 같은 단계의 원하는 스트리밍 상태만 다시 요청한다. 이전 Actor/세대 캡처는 반복하지 않는다.
	if (PendingGameplayReload->Phase == EOutlierGameplayReloadPhase::WaitingForUnload)
	{
		RequestGameplayLevelsLoaded(false);
	}
	else if (PendingGameplayReload->Phase == EOutlierGameplayReloadPhase::WaitingForStreaming)
	{
		RequestGameplayLevelsLoaded(true);
	}
	else if (PendingGameplayReload->Phase == EOutlierGameplayReloadPhase::WaitingForGCPurge && GEngine)
	{
		GEngine->ForceGarbageCollection(true);
	}
	EnsureArenaPollTicker();
	OnArenaGameplayReloadResumed.Broadcast(Generation);
	return true;
}

void UOutlierArenaSubsystem::EnsureArenaPollTicker()
{
	if (!ArenaPollTickerHandle.IsValid())
	{
		ArenaPollTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateUObject(this, &UOutlierArenaSubsystem::TickArenaLevels), 0.05f);
	}
}

bool UOutlierArenaSubsystem::HasInitialStreamingFailure(bool bRequireFullContent) const
{
	if (!Arena.StreamingLevel
		|| Arena.StreamingLevel->GetLevelStreamingState() == ELevelStreamingState::FailedToLoad)
	{
		return true;
	}
	for (int32 Index = 0; Index < GameplayStreamingLevels.Num(); ++Index)
	{
		if (!bRequireFullContent && UsesListenStageBootstrap() && ListenStageByLevel[Index] > 2)
		{
			continue;
		}
		const ULevelStreaming* Level = GameplayStreamingLevels[Index];
		if (Level && Level->GetLevelStreamingState() == ELevelStreamingState::FailedToLoad)
		{
			return true;
		}
	}
	return false;
}

bool UOutlierArenaSubsystem::TickArenaLevels(float DeltaTime)
{
	(void)DeltaTime;
	if (!GetWorld())
	{
		ArenaPollTickerHandle.Reset();
		return false;
	}

	if (!ReleasingLevels.IsEmpty())
	{
		for (const TWeakObjectPtr<ULevelStreaming>& LevelPtr : ReleasingLevels)
		{
			if (ULevelStreaming* Level = LevelPtr.Get();
				Level && (Level->IsLevelLoaded() || Level->GetLoadedLevel()
					|| GetWorld()->GetStreamingLevels().Contains(Level)))
			{
				return true;
			}
		}
		ReleasingLevels.Reset();
	}
	if (bPreloadAfterRelease || (ListenGuestPreloadMatchId.IsValid() && !Arena.StreamingLevel))
	{
		bPreloadAfterRelease = false;
		PreloadArena();
	}

	const bool bGuestPreloading = ListenGuestPreloadMatchId.IsValid();
	const bool bCanRequestGameplayLevels = Arena.StreamingLevel && (bGuestPreloading
		? Arena.StreamingLevel->IsLevelLoaded() : Arena.StreamingLevel->IsLevelVisible());
	bool bGameplayRequestFailed = false;
	if (!IsPersistentArenaWorld() && bCanRequestGameplayLevels && !bInitialGameplayLevelsRequested)
	{
		bGameplayRequestFailed = !CreateListenGameplayLevels(!bGuestPreloading);
		if (bGameplayRequestFailed)
		{
			MarkListenArenaLoadFailed();
		}
	}
	if ((bGuestPreloading || bListenGuestPreloadAdmitted)
		&& (bGameplayRequestFailed || HasInitialStreamingFailure(!bListenGuestUsesStageBootstrap)))
	{
		// 같은 네트워크 인스턴스 이름을 다시 쓰기 전에 기존 스트리밍 객체를 제거한다.
		bPreloadAfterRelease = bListenGuestPreloadAdmitted;
		DiscardListenGuestArenaPreload();
		return true;
	}
	if (bGuestPreloading)
	{
		return true;
	}
	if (!Arena.StreamingLevel && !IsPersistentArenaWorld() && GetWorld()->GetNetMode() == NM_Client)
	{
		ArenaPollTickerHandle.Reset();
		return false;
	}

	// 대기 시간은 진단용으로만 남기고, 스트리밍이 실패 상태를 반환해야 입장 요청을 종료한다.
	if (GetWorld()->GetNetMode() == NM_ListenServer && !bListenArenaInitialReady && !bListenArenaLoadFailed)
	{
		if (HasInitialStreamingFailure(false))
		{
			MarkListenArenaLoadFailed();
		}
	}
	if (PendingGameplayReload.IsSet() && PendingGameplayReload->bUnloadRequested
		&& PendingGameplayReload->Phase != EOutlierGameplayReloadPhase::Failed)
	{
		FPendingGameplayReload& Pending = PendingGameplayReload.GetValue();
		/* if (Pending.Phase == EOutlierGameplayReloadPhase::WaitingForUnload)
		{
			for (int32 Index = 0; Index < GameplayStreamingLevels.Num(); ++Index)
			{
				if (!Pending.UnloadedLevelLogged[Index]
					&& IsGameplayLevelUnloaded(GameplayStreamingLevels[Index]))
				{
					Pending.UnloadedLevelLogged[Index] = 1;
					UE_LOG(LogTemp, Display,
						TEXT("[ArenaReload][%s] Gen=%u LevelUnloaded Index=%d Map=%s OldActors=%d ElapsedMs=%.1f"),
						GetArenaReloadRole(GetWorld()), Pending.Generation, Index,
						*GameplaySublevels[Index].ToSoftObjectPath().GetLongPackageName(),
						Pending.OldActorCounts[Index],
						(FPlatformTime::Seconds() - Pending.ReloadStartTime) * 1000.0);
				}
			}
		}
		else if (Pending.Phase == EOutlierGameplayReloadPhase::WaitingForStreaming)
		{
			for (int32 Index = 0; Index < GameplayStreamingLevels.Num(); ++Index)
			{
				if (!Pending.ShownLevelLogged[Index]
					&& IsGameplayLevelShown(GameplayStreamingLevels[Index]))
				{
					Pending.ShownLevelLogged[Index] = 1;
					UE_LOG(LogTemp, Display,
						TEXT("[ArenaReload][%s] Gen=%u LevelShown Index=%d Map=%s NewActors=%d LoadMs=%.1f TotalMs=%.1f"),
						GetArenaReloadRole(GetWorld()), Pending.Generation, Index,
						*GameplaySublevels[Index].ToSoftObjectPath().GetLongPackageName(),
						CountGameplayActors(GameplayStreamingLevels[Index]->GetLoadedLevel()),
						(FPlatformTime::Seconds() - Pending.LoadRequestTime) * 1000.0,
						(FPlatformTime::Seconds() - Pending.ReloadStartTime) * 1000.0);
				}
			}
		} */
		if (Pending.Phase == EOutlierGameplayReloadPhase::WaitingForUnload
			&& AreGameplayLevelsUnloaded())
		{
			// LogGameplayLevelState(Pending.Generation, TEXT("AllLevelsUnloaded"));
			SetGameplayReloadPhase(EOutlierGameplayReloadPhase::WaitingForGCPurge);
			Pending.bGCRequested = true;
			if (GEngine)
			{
				GEngine->ForceGarbageCollection(true);
			}
		}
		else if (Pending.Phase == EOutlierGameplayReloadPhase::WaitingForGCPurge)
		{
			Pending.OldActors.RemoveAll([](const TWeakObjectPtr<AActor>& Actor)
			{
				return !Actor.IsValid(true);
			});
			if (Pending.OldActors.IsEmpty())
			{
				OUTLIER_LOG(Network, LogTemp, Display,
					TEXT("[ArenaReload][%s] Gen=%u OldActorGCComplete ElapsedMs=%.1f"),
					GetArenaReloadRole(GetWorld()), Pending.Generation,
					(FPlatformTime::Seconds() - Pending.ReloadStartTime) * 1000.0);
				Pending.bUnloaded = true;
				SetGameplayReloadPhase(EOutlierGameplayReloadPhase::WaitingForClientAcks);
				const uint32 UnloadedGeneration = Pending.Generation;
				OnArenaGameplayUnloaded.Broadcast(UnloadedGeneration);
				// 외부 콜백이 종료/실패시킨 실행에 GCReady를 뒤이어 발행하지 않는다.
				if (PendingGameplayReload.IsSet()
					&& PendingGameplayReload->Generation == UnloadedGeneration
					&& PendingGameplayReload->Phase == EOutlierGameplayReloadPhase::WaitingForClientAcks)
				{
					OnArenaGameplayGCReady.Broadcast(UnloadedGeneration);
				}
			}
		}
		else if (Pending.Phase == EOutlierGameplayReloadPhase::WaitingForClientAcks
			&& Pending.bCanLoad)
		{
			Pending.LoadRequestTime = FPlatformTime::Seconds();
			OUTLIER_LOG(Network, LogTemp, Display,
				TEXT("[ArenaReload][%s] Gen=%u LevelLoadRequested ElapsedMs=%.1f"),
				GetArenaReloadRole(GetWorld()), Pending.Generation,
				(Pending.LoadRequestTime - Pending.ReloadStartTime) * 1000.0);
			RequestGameplayLevelsLoaded(true);
			SetGameplayReloadPhase(EOutlierGameplayReloadPhase::WaitingForStreaming);
		}
		else if (Pending.Phase == EOutlierGameplayReloadPhase::WaitingForStreaming
			&& AreGameplayLevelsShown())
		{
			// Phase 순서가 어긋나도 옛 배치 Actor와 Client ACK가 남은 채 Ready를 발행하지 않는다.
			if (!CanCompleteGameplayReload(Pending.OldActors, Pending.bUnloaded,
				Pending.bCanLoad, true))
			{
				UE_LOG(LogTemp, Error,
					TEXT("[ArenaReload][%s] Gen=%u RejectReady Unloaded=%d CanLoad=%d OldActors=%d"),
					GetArenaReloadRole(GetWorld()), Pending.Generation,
					Pending.bUnloaded ? 1 : 0, Pending.bCanLoad ? 1 : 0,
					Pending.OldActors.Num());
				FailGameplayReload(Pending.Generation, EOutlierGameplayReloadFailure::InvalidRuntime);
				return true;
			}
			const ULevel* CurrentArenaLevel = GetArenaLoadedLevel();
			if (CurrentArenaLevel != Pending.StableArenaLevel.Get())
			{
				UE_LOG(LogTemp, Error,
					TEXT("[ArenaReload][%s] Gen=%u PersistentArenaChanged Old=%s New=%s"),
					GetArenaReloadRole(GetWorld()), Pending.Generation,
					*GetNameSafe(Pending.StableArenaLevel.Get()), *GetNameSafe(CurrentArenaLevel));
			}
			// LogGameplayLevelState(Pending.Generation, TEXT("AllLevelsShown"));
			OUTLIER_LOG(Network, LogTemp, Display,
				TEXT("[ArenaReload][%s] Gen=%u Complete TotalMs=%.1f PersistentActors=%d"),
				GetArenaReloadRole(GetWorld()), Pending.Generation,
				(FPlatformTime::Seconds() - Pending.ReloadStartTime) * 1000.0,
				CountGameplayActors(CurrentArenaLevel));
			const uint32 CompletedGeneration = Pending.Generation;
			PendingGameplayReload.Reset();
			Arena.bReady = true;
			OnArenaGameplayReady.Broadcast(CompletedGeneration);
		}

		if (PendingGameplayReload.IsSet()
			&& PendingGameplayReload->Phase != EOutlierGameplayReloadPhase::Failed)
		{
			const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
			const double StallSeconds = Settings
				? FMath::Max(static_cast<double>(Settings->ArenaGameplayReloadStallSeconds), 1.0)
				: 15.0;
			FPendingGameplayReload& Current = PendingGameplayReload.GetValue();
			if (!Current.bIsStalled && HasGameplayReloadTimedOut(
				FPlatformTime::Seconds() - Current.PhaseStartTime, StallSeconds))
			{
				Current.bIsStalled = true;
					const FString Diagnostic = BuildGameplayReloadDiagnostic();
					UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Reload stalled: %s"), *Diagnostic);
					// DumpGameplayReloadState();
					OnArenaGameplayReloadStalled.Broadcast(
					Current.Generation, Current.Phase, Diagnostic);
			}
		}
	}

	// 최초 준비 알림을 보낸 틱에는 아직 후속 Stage를 요청하지 않는다.
	if (UsesListenStageBootstrap())
	{
		RequestNextListenStage();
	}
	RefreshArenaReadyState();
	if (!Arena.bReady && !PendingGameplayReload.IsSet() && !bPreloadAfterRelease
		&& !bInitialLoadStallLogged && FPlatformTime::Seconds() - InitialLoadStartTime >= 30.0)
	{
		bInitialLoadStallLogged = true;
		UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] Initial load stalled: %s"),
			*BuildGameplayReloadDiagnostic());
		// LogGameplayLevelState(0, TEXT("InitialLoadStalled"));
	}
	return true;
}

ULevel* UOutlierArenaSubsystem::GetArenaLoadedLevel() const
{
	if (IsPersistentArenaWorld())
	{
		return GetWorld() ? GetWorld()->PersistentLevel : nullptr;
	}
	return Arena.StreamingLevel ? Arena.StreamingLevel->GetLoadedLevel() : nullptr;
}

bool UOutlierArenaSubsystem::IsPersistentArenaWorld() const
{
	if (AOutlierGameMode::IsDirectPairTestWorld(GetWorld()))
	{
		return true;
	}
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	return Settings && Settings->IsArenaWorld(GetWorld());
}

const UWorld* UOutlierArenaSubsystem::GetArenaWorld() const
{
	if (IsPersistentArenaWorld())
	{
		return GetWorld();
	}
	const ULevel* Level = Arena.StreamingLevel ? Arena.StreamingLevel->GetLoadedLevel() : nullptr;
	return Level ? Level->GetTypedOuter<UWorld>() : nullptr;
}

bool UOutlierArenaSubsystem::IsActorOwnedByArena(const AActor* Actor) const
{
	if (!Actor || !Actor->GetLevel())
	{
		return false;
	}
	if (Actor->GetLevel() == GetArenaLoadedLevel())
	{
		return true;
	}
	for (const ULevelStreaming* Level : GameplayStreamingLevels)
	{
		if (Level && Actor->GetLevel() == Level->GetLoadedLevel())
		{
			return true;
		}
	}
	return false;
}

#if WITH_EDITOR
bool UOutlierArenaSubsystem::IsGameplaySublevelPackage(
	const UWorld* ArenaMap, const FString& LevelPackageName)
{
	if (!ArenaMap || LevelPackageName.IsEmpty())
	{
		return false;
	}

	const FString ActorPackage = UWorld::RemovePIEPrefix(LevelPackageName);
	for (const ULevelStreaming* StreamingLevel : ArenaMap->GetStreamingLevels())
	{
		if (StreamingLevel && StreamingLevel->IsA<ULevelStreamingDynamic>()
			&& !StreamingLevel->IsA<ULevelStreamingAlwaysLoaded>()
			&& ActorPackage == UWorld::RemovePIEPrefix(
				StreamingLevel->GetWorldAssetPackageName()))
		{
			return true;
		}
	}
	return false;
}

bool UOutlierArenaSubsystem::ValidateGameplayActorPlacement(
	const AActor* Actor, FDataValidationContext& Context)
{
	if (!Actor || Actor->IsTemplate())
	{
		return true;
	}
	const UWorld* World = Actor->GetWorld();
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	if (!World || !Settings
		|| !Settings->MatchesArenaPackageName(World->GetOutermost()->GetName()))
	{
		// 일반 테스트 맵과 BP 기본 객체에는 Arena 배치 계약을 적용하지 않는다.
		return true;
	}

	const ULevel* ActorLevel = Actor->GetLevel();
	const FString ActorLevelPackage = ActorLevel && ActorLevel->GetOutermost()
		? ActorLevel->GetOutermost()->GetName() : FString();
	if (IsGameplaySublevelPackage(World, ActorLevelPackage))
	{
		return true;
	}

	Context.AddError(FText::FromString(FString::Printf(
		TEXT("%s is in %s, which is not a reloadable Gameplay sublevel of %s. Move the placed actor to a Blueprint-streamed Gameplay level."),
		*GetNameSafe(Actor), *ActorLevelPackage, *World->GetOutermost()->GetName())));
	return false;
}
#endif
