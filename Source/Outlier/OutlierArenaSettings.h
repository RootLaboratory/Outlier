// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "GameplayTagContainer.h"
#include "Network/ArenaTransitionPlacement.h"
#include "OutlierArenaSettings.generated.h"

class UWorld;
class UDataTable;
class UEnemyAdaptationDefinition;
class UEnemyPoolDefinition;
class URoomCombatDefinition;

USTRUCT()
struct FOutlierListenStageMaps
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, meta = (ClampMin = "1", ClampMax = "4"))
	int32 Stage = 1;

	UPROPERTY(EditAnywhere)
	TSoftObjectPtr<UWorld> Environment;

	UPROPERTY(EditAnywhere)
	TSoftObjectPtr<UWorld> Gameplay;
};

/**
 * 
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Outlier Arena"))
class OUTLIER_API UOutlierArenaSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly)
	TSoftObjectPtr<UWorld> ArenaLevel;

	// Arena 맵의 스트리밍 목록에 등록된 Env·Gameplay 맵을 Stage별로 지정한다.
	UPROPERTY(Config, EditAnywhere, Category = "Arena|Levels")
	TArray<FOutlierListenStageMaps> ListenStageMaps;

	/** 레벨 로드 요청과 함께 준비할 BGM 목록. 전환에 필요한 Start/Loop/End도 각각 지정한다. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Arena|Audio", meta = (Categories = "Audio.Context.Bgm"))
	TMap<TSoftObjectPtr<UWorld>, FGameplayTagContainer> BgmPreloadContexts;

	/** 원본 패키지 기준으로 초기 캐시를 만든다. 같은 맵의 설정은 합치고 빈 항목은 제외한다. */
	void BuildBgmPreloadMappings(TMap<FString, TArray<FGameplayTag>>& OutMappings) const;

	// 적 풀 구성. 실제 풀 Actor의 생성/정리 정책은 전투 시스템이 관리한다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Arena|Enemy Pool")
	TSoftObjectPtr<UEnemyPoolDefinition> EnemyPoolDefinition;

	// 공유 내성 Stack의 단계, 피해 배율과 파괴 경직 기본값을 중앙에서 설정한다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Arena|Enemy Adaptation")
	TSoftObjectPtr<UEnemyAdaptationDefinition> EnemyAdaptationDefinition;

	// RoomVolume마다 Asset을 지정하지 않고 모든 RoomTag의 전투 구성을 한 곳에서 조회한다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Arena|Room Combat")
	TSoftObjectPtr<URoomCombatDefinition> RoomCombatDefinition;

	// 각 Reload Phase가 이 시간 동안 진행되지 않으면 강제 완료하지 않고 Stalled로 보고한다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Arena|Levels", meta = (ClampMin = "1.0"))
	float ArenaGameplayReloadStallSeconds = 15.0f;

	// Listen/Dedicated 모두 최초 리로드 시작부터 적용하는 전체 제한이다. 재시도로 연장하지 않는다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Arena|Levels", meta = (ClampMin = "1.0"))
	float ArenaGameplayReloadFailureSeconds = 60.0f;

	/** 프리셋·체크포인트 전환에서 조작권을 돌려주기 전에 확인할 배치 액터 목록. */
	UPROPERTY(Config, EditAnywhere, Category = "Arena|Respawn")
	TArray<FArenaTransitionPlacementBinding> TransitionPlacementBindings;

	// 프리셋 스테이지별 업그레이드 노드 지급량(FPresetNodeProvideRow). RowName은
	// OutlierPresetStageIds.h의 상수와 같아야 한다.
	//
	// 원래 GameMode의 EditDefaultsOnly 프로퍼티였는데, AOutlierGameMode 파생 BP가 3개라
	// (BP_OutlierGM / BP_LobbyGM / BP_BTestGM) 어느 BP가 뜨느냐에 따라 값이 있기도 없기도 했다.
	// 특히 Listen은 Title 맵을 열고 아레나를 스트리밍으로 얹는 구조라 GameMode가 BP_LobbyGM이고,
	// Arena Persistent의 World Settings에 꽂아둔 값은 dedi 워커에서만 쓰인다.
	// 실행 형태에 따라 조용히 0이 되는 걸 막으려고 프로젝트 설정으로 올렸다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Arena|Respawn")
	TSoftObjectPtr<UDataTable> PresetNodeProvideTable;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network")
	bool bUseStaticArenaHandoff = true;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network")
	FString StaticArenaAddress = TEXT("127.0.0.1:7780");

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process")
	bool bUseProcessManager = true;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process")
	bool bUseArenaControlChannel = true;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process")
	FString ArenaWorkerHost = TEXT("127.0.0.1");

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (
		DisplayName = "Arena Count", ClampMin = "1", ClampMax = "256",
		ToolTip = "Dedicated Lobby 시작 시 실행할 Arena Worker 수입니다. 변경 사항을 적용하려면 Dedicated Lobby를 재시작하세요."))
	int32 StaticArenaSlots = 4;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (ClampMin = "1", ClampMax = "65535"))
	int32 ArenaBasePort = 7780;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (ClampMin = "1", ClampMax = "65535"))
	int32 ArenaControlPort = 7790;

	// 비어 있으면 현재 Lobby 실행 파일을 사용한다. Editor에서는 프로젝트 경로를 인자로 함께 전달한다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process")
	FString ArenaWorkerExecutablePath;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (ClampMin = "1.0"))
	float ArenaWorkerReadyTimeoutSeconds = 60.0f;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (ClampMin = "0.1"))
	float ArenaWorkerRestartDelaySeconds = 2.0f;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (ClampMin = "0", ClampMax = "10"))
	int32 MaxArenaWorkerRestartAttempts = 3;

	// Worker가 Lobby로 Heartbeat를 보내는 주기.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (ClampMin = "0.5"))
	float ArenaWorkerHeartbeatIntervalSeconds = 2.0f;

	// 이 시간 동안 Lobby 응답이 없으면 Worker는 고아로 판단하고 스스로 종료한다.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network|Process", meta = (ClampMin = "1.0"))
	float ArenaWorkerHeartbeatTimeoutSeconds = 15.0f;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network")
	FString LobbyAddress = TEXT("127.0.0.1:7777");

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network")
	bool bReturnToLobbyOnMatchEnd = true;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network", meta = (ClampMin = "0.1"))
	float ArenaWorkerExitTimeoutSeconds = 5.0f;

	// 경기 중 Worker 접속이 끊긴 플레이어가 같은 Match/Player/Role로 돌아올 수 있는 유예 시간.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network", meta = (ClampMin = "1.0"))
	float ArenaWorkerReconnectGraceSeconds = 30.0f;

	// Arena Client가 저장된 Handoff URL로 다시 접속을 시도하는 간격.
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network", meta = (ClampMin = "0.1"))
	float ArenaWorkerReconnectRetrySeconds = 2.0f;

	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Network", meta = (ClampMin = "0.0"))
	float ArenaMatchStartDelaySeconds = 1.0f;

	FString GetArenaPackageName() const;
	FString ResolveArenaWorkerHost() const;
	FString ResolveLobbyAddress(bool bUseConnectAddress = false) const;
	bool MatchesArenaPackageName(const FString& WorldPackageName) const;
	bool IsArenaWorld(const UWorld* World) const;
	bool ShouldUseExternalArenaHandoff(ENetMode NetMode) const;
};
