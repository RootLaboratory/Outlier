// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerState.h"
#include "Save/OutlierCheckpointData.h"
#include "Save/OutlierLoadoutSnapshot.h"
#include "Upgrade/OutlierUpgradeTypes.h"
#include "OutlierPlayerState.generated.h"

class AShooterCharacter;
class USkeletalMesh;
class APartnerCharacter;
class AOutlierPlayerState;

UENUM(BlueprintType)
enum class EOutlierPlayerRole : uint8
{
	None,
	Shooter,
	Partner
};

UENUM()
enum class EOutlierLobbyArenaStatus : uint8
{
	None,
	Preparing,
	LoadFailed
};

DECLARE_MULTICAST_DELEGATE_OneParam(FOnPlayerRoleChanged, AOutlierPlayerState*);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnPendingLobbyStateChanged, AOutlierPlayerState*);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnPlayerCharactersChanged, AOutlierPlayerState*);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnAcquiredSuitChanged, AOutlierPlayerState*);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnNodeCountChanged, int32);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnStatAllocatorExitPendingChanged, AOutlierPlayerState*);
DECLARE_MULTICAST_DELEGATE_FiveParams(FOnStatAllocatorSessionChanged,
	uint32 /*SessionId*/, uint32 /*Generation*/, bool /*Pending*/, bool /*Finalized*/, uint32 /*SyncRequestId*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnStatAllocatorUICompleted, AOutlierPlayerState*, uint32 /*GameplayGeneration*/);
DECLARE_MULTICAST_DELEGATE(FOnActivatedUpgradeNodesChanged);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnPendingPresetSelectionChanged, AOutlierPlayerState*);

USTRUCT()
struct FOutlierReconnectGameplayState
{
	GENERATED_BODY()

	UPROPERTY()
	FOutlierCheckpointData CheckpointData;
	UPROPERTY()
	int32 NodeCount = 0;
	UPROPERTY()
	bool bStatAllocatorExitPending = false;
	UPROPERTY()
	TArray<FName> ShooterActivatedUpgradeNodeIds;
	UPROPERTY()
	TArray<FName> PartnerActivatedUpgradeNodeIds;
	UPROPERTY()
	FName PendingPresetSelection = NAME_None;
	UPROPERTY()
	bool bHasAcquiredSuit = false;
	UPROPERTY()
	TObjectPtr<USkeletalMesh> SuitFirstPersonMesh;
	UPROPERTY()
	TObjectPtr<USkeletalMesh> SuitThirdPersonMesh;
	UPROPERTY()
	FOutlierLoadoutSnapshot LoadoutSnapshot;
};


// 마우스 휠 클릭 핑. PlayerState당 한 슬롯이라 새 핑이 오면 이전 핑을 덮어쓴다.
// 만료는 각 클라이언트가 서버 시작 시각과 위젯의 PingDuration으로 판단한다.
USTRUCT()
struct FOutlierPingState
{
	GENERATED_BODY()

	UPROPERTY()
	FVector_NetQuantize Location = FVector::ZeroVector;

	UPROPERTY()
	double StartServerTime = 0.0;

	// 새 핑마다 증가한다. 같은 위치를 다시 찍어도 표시 쪽이 새 핑으로 알아보고 잔여 시간을 초기화한다.
	UPROPERTY()
	uint32 Sequence = 0;

	UPROPERTY()
	bool bActive = false;
};

/**
 * 
 */

UCLASS()
class OUTLIER_API AOutlierPlayerState : public APlayerState
{
	GENERATED_BODY()

public:
	friend struct FUpgradeConnectionLineTestAccess;
	void SetTemporaryPlayerId(const FGuid& NewPlayerId);

	UFUNCTION(BlueprintPure, Category = "Lobby")
	const FGuid& GetTemporaryPlayerId() const { return TemporaryPlayerId; }

	bool HasValidTemporaryPlayerId() const { return TemporaryPlayerId.IsValid(); }

	void SetCheckpointData(const FOutlierCheckpointData& NewData);
	const FOutlierCheckpointData& GetCheckpointData() const { return CheckpointData; }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void PostRepNotifies() override;

	AShooterCharacter* GetShooterCharacter() const;
	APartnerCharacter* GetPartnerCharacter() const;

	void SetShooterCharacter(AShooterCharacter* NewShooter);
	void SetPartnerCharacter(APartnerCharacter* NewPartner);

	// 임시 F1 디버그와 Tester가 공유하는 서버 상태. Pawn 교체 후에도 유지하며 저장하지 않는다.
	bool SetDebugPairInvulnerable(bool bEnabled);
	bool IsDebugPairInvulnerable() const;
#if WITH_EDITOR
	bool SetEditorPairInvulnerable(bool bEnabled);
	bool IsEditorPairInvulnerable() const;
#endif

	void SetSuitDisabledByPartnerBoundary(bool bDisabled);
	bool IsSuitDisabledByPartnerBoundary() const { return bSuitDisabledByPartnerBoundary; }

	float GetPartnerDistance() const;

	// 같은 Pair의 상대 PlayerState. 상대 본체의 PS를 먼저 보고, 빙의 등으로 끊겨 있으면 같은 PairId로 찾는다.
	AOutlierPlayerState* FindPairPeerPlayerState() const;

	// 서버 전용. 이전 핑을 덮어쓰고 Sequence를 올린다.
	void SetPing(const FVector& Location, double StartServerTime);
	void ClearPing();
	const FOutlierPingState& GetPingState() const { return PingState; }

	UFUNCTION(BlueprintCallable, Category = "Pair")
	void SetPlayerRole(EOutlierPlayerRole NewRole);

	UFUNCTION(BlueprintPure, Category = "Pair")
	EOutlierPlayerRole GetPlayerRole() const { return PlayerRole; }
	bool IsShooterPlayer() const { return PlayerRole == EOutlierPlayerRole::Shooter; }
	bool IsPartnerPlayer() const { return PlayerRole == EOutlierPlayerRole::Partner; }

	FOnPlayerCharactersChanged OnPlayerCharactersChanged;
	FOnAcquiredSuitChanged OnAcquiredSuitChanged;

	UFUNCTION(BlueprintCallable, Category = "Pair")
	void SetPairId(int32 NewPairId);

	UFUNCTION(BlueprintPure, Category = "Pair")
	int32 GetPairId() const { return PairId; }

	UFUNCTION(BlueprintCallable, Category = "Node")
	bool AddNode(int32 Amount);

	UFUNCTION(BlueprintPure, Category = "Node")
	int32 GetNodeCount() const { return NodeCount; }

	UFUNCTION(BlueprintCallable, Category = "Node")
	bool ShareNode(int32 Amount);

	UFUNCTION(BlueprintCallable, Category = "Node")
	bool ConsumeNode(int32 Amount);

	UFUNCTION(BlueprintCallable, Category = "Stat Allocator")
	void SetStatAllocatorExitPending(bool bPending);

	UFUNCTION(BlueprintPure, Category = "Stat Allocator")
	bool IsStatAllocatorExitPending() const { return bStatAllocatorExitPending; }

	// 장치가 양쪽 화면을 열기 직전에 서버에서 한 번 시작한다.
	void BeginStatAllocatorSession(AOutlierPlayerState* Partner);
	uint32 GetStatAllocatorSessionId() const { return StatAllocatorSessionId; }
	bool IsStatAllocatorExitFinalized() const { return bStatAllocatorExitFinalized; }
	void RequestStatAllocatorExitPending(uint32 SessionId, uint32 Generation, bool bPending);
	void SynchronizeStatAllocatorSession(uint32 SyncRequestId);
	FOnStatAllocatorSessionChanged OnStatAllocatorSessionChanged;

	void ReportStatAllocatorUIOpened(uint32 GameplayGeneration);
	void ReportStatAllocatorUIClosed(uint32 GameplayGeneration);
	// 서버의 이번 Gameplay Generation 완료 상태. Gate가 늦게 로드되어도 조회할 수 있다.
	bool IsStatAllocatorUICompletedForGeneration(uint32 GameplayGeneration) const;
	bool IsStatAllocatorUIOpenForGeneration(uint32 GameplayGeneration) const
	{
		// 장치 세션은 완료 기록과 수명이 다르다. 같은 세대에 다시 연 강화창도 포함한다.
		return HasAuthority() && ((StatAllocatorSessionGeneration == GameplayGeneration
			&& StatAllocatorPartner.IsValid() && !bStatAllocatorExitFinalized)
			|| (StatAllocatorUIGeneration == GameplayGeneration && bStatAllocatorUIOpened && !bStatAllocatorUICompleted));
	}
	FOnStatAllocatorUICompleted OnStatAllocatorUICompleted;

	UFUNCTION(BlueprintCallable, Category = "Lobby")
	void SetPendingLobbyMatchId(int32 NewPendingLobbyMatchId);

	UFUNCTION(BlueprintPure, Category = "Lobby")
	int32 GetPendingLobbyMatchId() const { return PendingLobbyMatchId; }

	UFUNCTION(BlueprintCallable, Category = "Lobby")
	void SetPendingLobbyRole(EOutlierPlayerRole NewPendingLobbyRole);

	UFUNCTION(BlueprintPure, Category = "Lobby")
	EOutlierPlayerRole GetPendingLobbyRole() const { return PendingLobbyRole; }

	void SetPendingLobbyPreviewRole(EOutlierPlayerRole NewRole);
	UFUNCTION(BlueprintPure, Category = "Lobby")
	EOutlierPlayerRole GetPendingLobbyPreviewRole() const { return PendingLobbyPreviewRole; }

	UFUNCTION(BlueprintCallable, Category = "Lobby")
	void SetPendingLobbySlotIndex(int32 NewPendingLobbySlotIndex);

	UFUNCTION(BlueprintPure, Category = "Lobby")
	int32 GetPendingLobbySlotIndex() const { return PendingLobbySlotIndex; }

	void SetPendingLobbyArenaStatus(EOutlierLobbyArenaStatus NewStatus);
	EOutlierLobbyArenaStatus GetPendingLobbyArenaStatus() const { return PendingLobbyArenaStatus; }

	UFUNCTION(BlueprintCallable, Category = "Lobby")
	void ClearPendingLobbyState();

	UFUNCTION(BlueprintCallable, Category = "Upgrade")
	bool AddActivatedUpgradeNode(EOutlierUpgradeRole UpgradeRole, FName RowName);

	const TArray<FName>& GetActivatedUpgradeNodeIds(EOutlierUpgradeRole UpgradeRole) const;
	uint32 GetUpgradeRestoreRevision(EOutlierUpgradeRole UpgradeRole) const;

	// 활성화된 업그레이드 노드 전부(Shooter/Partner 둘 다)를 비우고 NodeCount를 NewNodeCount로 덮어쓴다.
	// 프리셋 스테이지 확정 시 GameMode가 페어 양쪽 PlayerState에 호출한다.
	void FlushActivatedUpgradeNodes(int32 NewNodeCount);

	// 체크포인트는 증감이 아니라 저장 시점의 값으로 돌아가야 하므로 역할 배열을 통째로 교체한다.
	void RestoreCheckpointProgress(
		int32 SavedNodeCount,
		EOutlierUpgradeRole UpgradeRole,
		const TArray<FName>& SavedActivatedNodeIds);

	UFUNCTION(BlueprintCallable, Category = "Preset")
	void SetPendingPresetSelection(FName NewStageId);

	UFUNCTION(BlueprintPure, Category = "Preset")
	FName GetPendingPresetSelection() const { return PendingPresetSelection; }

protected:

	bool bDebugPairInvulnerable = false;

	UPROPERTY(ReplicatedUsing = OnRep_PlayerRole)
	EOutlierPlayerRole PlayerRole = EOutlierPlayerRole::None;

	UPROPERTY(Replicated)
	int32 PairId = INDEX_NONE;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Node", meta = (ClampMin = "0"))
	int32 InitialNodeCount = 0;

	UPROPERTY(ReplicatedUsing = OnRep_NodeCount, VisibleInstanceOnly, BlueprintReadOnly, Category = "Node")
	int32 NodeCount = 0;

	UPROPERTY(ReplicatedUsing = OnRep_StatAllocatorExitPending, VisibleInstanceOnly, BlueprintReadOnly, Category = "Stat Allocator")
	bool bStatAllocatorExitPending = false;

	UPROPERTY(ReplicatedUsing = OnRep_PendingLobbyMatchId)
	int32 PendingLobbyMatchId = INDEX_NONE;

	UPROPERTY(ReplicatedUsing = OnRep_PendingLobbyRole)
	EOutlierPlayerRole PendingLobbyRole = EOutlierPlayerRole::None;

	// Guest position is shared before confirmation; PendingLobbyRole remains the reserved role.
	UPROPERTY(ReplicatedUsing = OnRep_PendingLobbyPreviewRole)
	EOutlierPlayerRole PendingLobbyPreviewRole = EOutlierPlayerRole::None;

	UPROPERTY(ReplicatedUsing = OnRep_PendingLobbySlotIndex)
	int32 PendingLobbySlotIndex = INDEX_NONE;

	UPROPERTY(ReplicatedUsing = OnRep_PendingLobbyArenaStatus)
	EOutlierLobbyArenaStatus PendingLobbyArenaStatus = EOutlierLobbyArenaStatus::None;

	UPROPERTY(ReplicatedUsing = OnRep_CheckpointData)
	FOutlierCheckpointData CheckpointData;

	UPROPERTY(ReplicatedUsing = OnRep_ShooterCharacter)
	TObjectPtr<AShooterCharacter> ShooterCharacter;

	UPROPERTY(ReplicatedUsing = OnRep_PartnerCharacter)
	TObjectPtr<APartnerCharacter> PartnerCharacter;

	UPROPERTY(ReplicatedUsing = OnRep_SuitDisabledByPartnerBoundary)
	uint8 bSuitDisabledByPartnerBoundary : 1 = false;

	// 페어 양쪽 화면에 모두 보여야 하므로 전체 복제한다. 도착하면 로컬 Character HUD의 PingLayer에 전달한다.
	UPROPERTY(ReplicatedUsing = OnRep_PingState)
	FOutlierPingState PingState;

	UFUNCTION()
	void OnRep_PingState();

	// 같은 Pair의 로컬 플레이어 HUD에 캐싱된 PingLayer로 현재 핑을 보내거나 숨긴다.
	void NotifyPingToLocalHud() const;

	UPROPERTY(ReplicatedUsing = OnRep_ActivatedUpgradeNodes, VisibleInstanceOnly, BlueprintReadOnly, Category = "Upgrade")
	TArray<FName> ShooterActivatedUpgradeNodeIds;

	UPROPERTY(ReplicatedUsing = OnRep_ActivatedUpgradeNodes, VisibleInstanceOnly, BlueprintReadOnly, Category = "Upgrade")
	TArray<FName> PartnerActivatedUpgradeNodeIds;

	// 목록과 복원 번호를 함께 읽어야 저장 복원을 새 구매로 재생하지 않는다.
	UPROPERTY(ReplicatedUsing = OnRep_UpgradeRestoreRevision)
	uint32 ShooterUpgradeRestoreRevision = 0;

	UPROPERTY(ReplicatedUsing = OnRep_UpgradeRestoreRevision)
	uint32 PartnerUpgradeRestoreRevision = 0;

	// 사망 후 프리셋 선택 대기 중인 값. 페어 양쪽에 리플리케이트돼 있어야 이후 "상대가 뭘 기다리는지" UI도 붙일 수 있다.
	UPROPERTY(ReplicatedUsing = OnRep_PendingPresetSelection)
	FName PendingPresetSelection = NAME_None;

	UPROPERTY(Replicated, VisibleInstanceOnly, BlueprintReadOnly, Category = "Lobby")
	FGuid TemporaryPlayerId;

	UPROPERTY(ReplicatedUsing = OnRep_AcquiredSuit, VisibleInstanceOnly, BlueprintReadOnly, Category = "Suit")
	uint8 bHasAcquiredSuit : 1 = false;

	// 이전 저장/재접속 형식의 호환 Mesh 참조다. 새 외형은 획득 여부로 Shooter BP에서 선택한다.
	// BP 구성이 명시되면 이 참조를 섞지 않는다. 클라이언트는 Pawn의 PresentationState로 반영한다.
	UPROPERTY()
	TObjectPtr<USkeletalMesh> SuitFirstPersonMesh;

	UPROPERTY()
	TObjectPtr<USkeletalMesh> SuitThirdPersonMesh;

	// 서버 전용 기록이다. 캡처(무기 획득)도 복원(리로드 후 재장착)도 서버에서만 일어나므로
	// 복제하지 않는다 (bHasAcquiredSuit 과 같은 이유). HUD가 읽어야 할 일이 생기면
	// 그때 COND_OwnerOnly 로 올린다.
	UPROPERTY()
	FOutlierLoadoutSnapshot LoadoutSnapshot;

protected:
	UFUNCTION()
	void OnRep_CheckpointData();

	UFUNCTION()
	void OnRep_ShooterCharacter();

	UFUNCTION()
	void OnRep_PartnerCharacter();

	UFUNCTION()
	void OnRep_SuitDisabledByPartnerBoundary();

	UFUNCTION()
	void OnRep_AcquiredSuit();

	void RefreshCharacterLinks();

	// 슈트 획득 상태를 페어 양쪽 캐릭터의 UI 로 투영한다.
	// 로컬 판정은 각 캐릭터가 하므로 여기서는 로컬 플레이어를 찾지 않는다.
	void RefreshPairSuitUI();

	UFUNCTION()
	void OnRep_PlayerRole();

	UFUNCTION()
	void OnRep_PendingLobbyMatchId();

	UFUNCTION()
	void OnRep_PendingLobbyRole();

	UFUNCTION()
	void OnRep_PendingLobbyPreviewRole();

	UFUNCTION()
	void OnRep_PendingLobbySlotIndex();

	UFUNCTION()
	void OnRep_PendingLobbyArenaStatus();

	UFUNCTION()
	void OnRep_NodeCount();

	UFUNCTION()
	void OnRep_StatAllocatorExitPending();

	UFUNCTION()
	void OnRep_ActivatedUpgradeNodes();

	UFUNCTION()
	void OnRep_UpgradeRestoreRevision();

	UFUNCTION()
	void OnRep_PendingPresetSelection();

	UFUNCTION(Server, Reliable)
	void ServerSetStatAllocatorExitPending(bool bPending);

	UFUNCTION(Server, Reliable)
	void ServerReportStatAllocatorUIState(uint32 GameplayGeneration, bool bOpened);

	UFUNCTION(Server, Reliable)
	void ServerRequestStatAllocatorExitPending(uint32 SessionId, uint32 Generation, bool bPending);

	UFUNCTION(Server, Reliable)
	void ServerSynchronizeStatAllocatorSession(uint32 SyncRequestId);

	UFUNCTION(Client, Reliable)
	void ClientStatAllocatorSessionChanged(uint32 SessionId, uint32 Generation,
		bool bPending, bool bFinalized, uint32 SyncRequestId);

	void ApplyStatAllocatorExitPending(bool bPending);
	void SendStatAllocatorSession(uint32 SyncRequestId = 0);
	TWeakObjectPtr<AOutlierPlayerState> StatAllocatorPartner;
	uint32 StatAllocatorSessionId = 0;
	uint32 StatAllocatorSessionGeneration = 0;
	bool bStatAllocatorExitFinalized = false;

	void HandlePlayerRoleChanged();
	void HandlePendingLobbyStateChanged();
	void HandleStatAllocatorExitPendingChanged();
	void HandleActivatedUpgradeNodesChanged();
	bool bUpgradePresentationDirty = false;
	void HandlePendingPresetSelectionChanged();
	void SetNodeCountInternal(int32 NewNodeCount);
	void RecordStatAllocatorUIState(uint32 GameplayGeneration, bool bOpened);
	void ResetStatAllocatorUIState();

	// ExitPending과 별개인 서버 전용 Opened -> Closed 확인 상태. 세대가 바뀌면 다음 신호에서 초기화한다.
	uint32 StatAllocatorUIGeneration = 0;
	bool bStatAllocatorUIOpened = false;
	bool bStatAllocatorUICompleted = false;

public:
	FOnPlayerRoleChanged OnPlayerRoleChanged;
	FOnPendingLobbyStateChanged OnPendingLobbyStateChanged;
	FOnNodeCountChanged OnNodeCountChanged;
	FOnStatAllocatorExitPendingChanged OnStatAllocatorExitPendingChanged;
	FOnActivatedUpgradeNodesChanged OnActivatedUpgradeNodesChanged;
	// 클라이언트에서는 같은 복제 갱신의 모든 RepNotify가 끝난 뒤 UI에 통보한다.
	FOnActivatedUpgradeNodesChanged OnUpgradePresentationChanged;

	void SetAcquiredSuit(bool Acquire);
	bool GetAcquiredSuit() const;

	// 페어 기준 슈트 획득 여부. 플래그는 Shooter PlayerState 에만 서므로,
	// Partner PlayerState 에서 물어도 짝의 Shooter 쪽을 찾아 돌려준다.
	// Partner 능력이 슈트에 의존하는데 Partner 는 자기 PS 만 들고 있어서 필요하다.
	bool IsPairSuitAcquired() const;

	void SetSuitMeshes(USkeletalMesh* FirstPersonMesh, USkeletalMesh* ThirdPersonMesh);
	USkeletalMesh* GetSuitFirstPersonMesh() const { return SuitFirstPersonMesh; }
	USkeletalMesh* GetSuitThirdPersonMesh() const { return SuitThirdPersonMesh; }

	void SetLoadoutSnapshot(const FOutlierLoadoutSnapshot& NewSnapshot);
	const FOutlierLoadoutSnapshot& GetLoadoutSnapshot() const { return LoadoutSnapshot; }
	// 재접속 시 새 PlayerState에 판 진행 데이터만 복원한다. 신원과 Pair 링크는 포함하지 않는다.
	void CopyReconnectGameplayStateFrom(const AOutlierPlayerState& Source);
	FOutlierReconnectGameplayState CaptureReconnectGameplayState() const;
	void RestoreReconnectGameplayState(const FOutlierReconnectGameplayState& State);
	FOnPendingPresetSelectionChanged OnPendingPresetSelectionChanged;
};
