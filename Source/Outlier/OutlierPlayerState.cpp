// Fill out your copyright notice in the Description page of Project Settings.


#include "OutlierPlayerState.h"
#include "Logging/OutlierLog.h"
#include "UI/PingLayerWidget.h"
#include "LocalPlayerUISubSystem.h"
#include "Engine/LocalPlayer.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "Net/UnrealNetwork.h"
#include "Network/OutlierArenaSubsystem.h"
#include "PostProcess/OutlierStencilSubsystem.h"
#include "Save/OutlierSaveSubSystem.h"
#include "Shooter/ShooterCharacter.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "GAS/Attributes/OutlierShieldAttributeSet.h"
#include "GAS/OutlierAbilitySystemComponent.h"

namespace
{
	// 팀원 외곽선 대상은 쌍 연결이나 역할이 바뀔 때만 다시 찾는다.
	void MarkStencilTeammatesDirty(const AActor* Context)
	{
		UWorld* World = Context ? Context->GetWorld() : nullptr;
		if (UOutlierStencilSubsystem* Stencils = World ? World->GetSubsystem<UOutlierStencilSubsystem>() : nullptr)
		{
			Stencils->MarkTeammatesDirty();
		}
	}
}

void AOutlierPlayerState::OnRep_CheckpointData()
{

}

void AOutlierPlayerState::OnRep_ShooterCharacter()
{
	RefreshCharacterLinks();
}

void AOutlierPlayerState::OnRep_PartnerCharacter()
{
	RefreshCharacterLinks();
}

void AOutlierPlayerState::OnRep_SuitDisabledByPartnerBoundary()
{
	if (ShooterCharacter)
	{
		ShooterCharacter->SetSuitDisabledByPartnerBoundary(bSuitDisabledByPartnerBoundary);
	}

	if (PartnerCharacter)
	{
		PartnerCharacter->NotifyBoundaryUI(bSuitDisabledByPartnerBoundary);
	}
}

void AOutlierPlayerState::SetShooterCharacter(AShooterCharacter* NewShooter)
{
	if (!HasAuthority())
	{
		return;
	}

	ShooterCharacter = NewShooter;
	RefreshCharacterLinks();
}

void AOutlierPlayerState::SetPartnerCharacter(APartnerCharacter* NewPartner)
{
	if (!HasAuthority())
	{
		return;
	}

	PartnerCharacter = NewPartner;
	RefreshCharacterLinks();
}

bool AOutlierPlayerState::SetDebugPairInvulnerable(bool bEnabled)
{
	if (!HasAuthority() || !GetWorld() || !GetWorld()->IsGameWorld()
		|| !IsShooterPlayer() || PairId == INDEX_NONE)
	{
		return false;
	}
	bDebugPairInvulnerable = bEnabled;
	return true;
}

bool AOutlierPlayerState::IsDebugPairInvulnerable() const
{
	return HasAuthority() && GetWorld() && GetWorld()->IsGameWorld()
		&& IsShooterPlayer() && PairId != INDEX_NONE && bDebugPairInvulnerable;
}

#if WITH_EDITOR
bool AOutlierPlayerState::SetEditorPairInvulnerable(bool bEnabled)
{
	return GetWorld() && GetWorld()->WorldType == EWorldType::PIE
		&& SetDebugPairInvulnerable(bEnabled);
}

bool AOutlierPlayerState::IsEditorPairInvulnerable() const
{
	return GetWorld() && GetWorld()->WorldType == EWorldType::PIE && IsDebugPairInvulnerable();
}
#endif

AOutlierPlayerState* AOutlierPlayerState::FindPairPeerPlayerState() const
{
	// 본체 링크는 양쪽 PS에 모두 복제되므로 클라이언트에서도 상대 본체를 거쳐 닿는다.
	const APawn* PeerBody = IsShooterPlayer() ? static_cast<const APawn*>(GetPartnerCharacter())
		: IsPartnerPlayer() ? static_cast<const APawn*>(GetShooterCharacter()) : nullptr;
	if (PeerBody)
	{
		if (AOutlierPlayerState* Peer = PeerBody->GetPlayerState<AOutlierPlayerState>(); Peer && Peer != this)
		{
			return Peer;
		}
	}
	const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr;
	if (!GameState || PairId == INDEX_NONE)
	{
		return nullptr;
	}
	for (APlayerState* Candidate : GameState->PlayerArray)
	{
		AOutlierPlayerState* Peer = Cast<AOutlierPlayerState>(Candidate);
		if (Peer && Peer != this && Peer->GetPairId() == PairId && !Peer->IsOnlyASpectator())
		{
			return Peer;
		}
	}
	return nullptr;
}

void AOutlierPlayerState::SetPing(const FVector& Location, double StartServerTime)
{
	if (!HasAuthority())
	{
		return;
	}
	PingState.Location = Location;
	PingState.StartServerTime = StartServerTime;
	PingState.bActive = true;
	++PingState.Sequence;
	ForceNetUpdate();
	// 리슨 서버 호스트는 OnRep이 불리지 않으므로 직접 전달한다.
	NotifyPingToLocalHud();
}

void AOutlierPlayerState::OnRep_PingState()
{
	NotifyPingToLocalHud();
}

void AOutlierPlayerState::NotifyPingToLocalHud() const
{
	if (PlayerRole == EOutlierPlayerRole::None || !GetWorld())
	{
		return;
	}
	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		const APlayerController* Controller = It->Get();
		const AOutlierPlayerState* LocalState = Controller && Controller->IsLocalController()
			? Controller->GetPlayerState<AOutlierPlayerState>() : nullptr;
		// 다른 Pair의 핑은 보이지 않는다.
		if (!LocalState || (LocalState != this && LocalState->GetPairId() != PairId))
		{
			continue;
		}
		UPingLayerWidget* PingLayer = UPingLayerWidget::FindForPlayer(Controller);
		if (!PingLayer)
		{
			continue;
		}
		if (PingState.bActive)
		{
			PingLayer->ShowPing(PlayerRole, PingState, LocalState == this);
		}
		else
		{
			PingLayer->HidePing(PlayerRole);
		}
	}
}

void AOutlierPlayerState::ClearPing()
{
	if (!HasAuthority() || !PingState.bActive)
	{
		return;
	}
	// Sequence는 유지해야 다음 핑이 이전 핑과 구분된다.
	PingState.bActive = false;
	ForceNetUpdate();
	NotifyPingToLocalHud();
}

void AOutlierPlayerState::SetSuitDisabledByPartnerBoundary(bool bDisabled)
{
	if (!HasAuthority() || bSuitDisabledByPartnerBoundary == bDisabled)
	{
		return;
	}

	bSuitDisabledByPartnerBoundary = bDisabled;

	if (ShooterCharacter)
	{
		ShooterCharacter->SetSuitDisabledByPartnerBoundary(bDisabled);
	}

	if (PartnerCharacter)
	{
		PartnerCharacter->NotifyBoundaryUI(bDisabled);
	}
}

float AOutlierPlayerState::GetPartnerDistance() const
{
	if (!ShooterCharacter || !PartnerCharacter)
	{
		return 0.0f;
	}

	return FVector::Dist(
		ShooterCharacter->GetActorLocation(),
		PartnerCharacter->GetActorLocation()
	);
}

void AOutlierPlayerState::SetPlayerRole(EOutlierPlayerRole NewRole)
{
	if (!HasAuthority() || PlayerRole == NewRole)
	{
		return;
	}

	PlayerRole = NewRole;
	bDebugPairInvulnerable = false;
	ResetStatAllocatorUIState();
	HandlePlayerRoleChanged();
}

void AOutlierPlayerState::SetPairId(int32 NewPairId)
{
	if (!HasAuthority() || PairId == NewPairId)
	{
		return;
	}

	PairId = NewPairId;
	bDebugPairInvulnerable = false;
	// 전환 등 Pair 수명에 묶인 작업이 이전 Pair의 완료 응답을 기다리지 않도록 알린다.
	OnPlayerCharactersChanged.Broadcast(this);
	ResetStatAllocatorUIState();
	SetNodeCountInternal(NewPairId == INDEX_NONE ? 0 : FMath::Max(0, InitialNodeCount));
	SetStatAllocatorExitPending(false);
	ForceNetUpdate();
}

bool AOutlierPlayerState::AddNode(int32 Amount)
{
	if (!HasAuthority() || PairId == INDEX_NONE || Amount <= 0)
	{
		return false;
	}

	if (NodeCount > TNumericLimits<int32>::Max() - Amount)
	{
	/*	UE_LOG(LogTemp, Warning,
			TEXT("[PlayerState][Node] Failed to add node: count overflow Player=%s Current=%d Amount=%d"),
			*GetPlayerName(),
			NodeCount,
			Amount);*/
		return false;
	}

	SetNodeCountInternal(NodeCount + Amount);
	return true;
}

bool AOutlierPlayerState::ShareNode(int32 Amount)
{
	if (!HasAuthority() || PairId == INDEX_NONE || Amount <= 0)
	{
		return false;
	}

	const UWorld* World = GetWorld();
	const AGameStateBase* GameState = World ? World->GetGameState() : nullptr;
	if (!GameState)
	{
		return false;
	}

	const EOutlierPlayerRole PairedRole = IsShooterPlayer()
		? EOutlierPlayerRole::Partner
		: IsPartnerPlayer()
			? EOutlierPlayerRole::Shooter
			: EOutlierPlayerRole::None;
	if (PairedRole == EOutlierPlayerRole::None)
	{
		return false;
	}

	AOutlierPlayerState* PairedPlayerState = nullptr;

	for (APlayerState* Candidate : GameState->PlayerArray)
	{
		AOutlierPlayerState* CandidatePlayerState = Cast<AOutlierPlayerState>(Candidate);
		if (CandidatePlayerState
			&& CandidatePlayerState != this
			&& CandidatePlayerState->GetPairId() == PairId
			&& CandidatePlayerState->GetPlayerRole() == PairedRole)
		{
			PairedPlayerState = CandidatePlayerState;
			break;
		}
	}

	if (!PairedPlayerState)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[PlayerState][Node] Failed to share node: paired PlayerState not found Player=%s PairId=%d"),
			*GetPlayerName(),
			PairId);
		return false;
	}

	const int32 PairedAmount = Amount / 2;
	const int32 OwnAmount = PairedAmount + Amount % 2;
	const int32 MaxNodeCount = TNumericLimits<int32>::Max();

	if (NodeCount > MaxNodeCount - OwnAmount
		|| PairedPlayerState->NodeCount > MaxNodeCount - PairedAmount)
	{
	/*	UE_LOG(LogTemp, Warning,
			TEXT("[PlayerState][Node] Failed to share node: count overflow Player=%s Current=%d OwnAmount=%d PairedPlayer=%s PairedCurrent=%d PairedAmount=%d"),
			*GetPlayerName(),
			NodeCount,
			OwnAmount,
			*PairedPlayerState->GetPlayerName(),
			PairedPlayerState->NodeCount,
			PairedAmount);*/

		return false;
	}

	SetNodeCountInternal(NodeCount + OwnAmount);
	PairedPlayerState->SetNodeCountInternal(PairedPlayerState->NodeCount + PairedAmount);

	/*UE_LOG(LogTemp, Log,
		TEXT("[PlayerState][Node] Shared node PairId=%d Player=%s Added=%d Total=%d PairedPlayer=%s Added=%d Total=%d"),
		PairId,
		*GetPlayerName(),
		OwnAmount,
		NodeCount,
		*PairedPlayerState->GetPlayerName(),
		PairedAmount,
		PairedPlayerState->NodeCount);*/

	return true;
}

bool AOutlierPlayerState::ConsumeNode(int32 Amount)
{
	if (!HasAuthority()
		|| PairId == INDEX_NONE
		|| Amount <= 0
		|| NodeCount < Amount)
	{
		return false;
	}

	SetNodeCountInternal(NodeCount - Amount);
	return true;
}

void AOutlierPlayerState::SetStatAllocatorExitPending(bool bPending)
{
	if (!HasAuthority())
	{
		ServerSetStatAllocatorExitPending(bPending);
		return;
	}

	// 세션이 열린 뒤에는 Listen 호스트도 번호가 있는 요청 경로만 사용한다.
	if (StatAllocatorPartner.IsValid())
	{
		SendStatAllocatorSession();
		return;
	}
	ApplyStatAllocatorExitPending(bPending);
}

void AOutlierPlayerState::ApplyStatAllocatorExitPending(bool bPending)
{
	if (bStatAllocatorExitPending == bPending)
	{
		return;
	}

	bStatAllocatorExitPending = bPending;
	HandleStatAllocatorExitPendingChanged();
	ForceNetUpdate();
}

void AOutlierPlayerState::BeginStatAllocatorSession(AOutlierPlayerState* Partner)
{
	const UOutlierArenaSubsystem* Arena = GetWorld() ? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!HasAuthority() || !Arena || !IsValid(Partner) || Partner == this
		|| !Partner->HasAuthority() || Partner->GetWorld() != GetWorld()
		|| PairId == INDEX_NONE || Partner->PairId != PairId
		|| !((IsShooterPlayer() && Partner->IsPartnerPlayer())
			|| (IsPartnerPlayer() && Partner->IsShooterPlayer())))
	{
		return;
	}

	// 같은 장치의 중복 열기는 기존 준비 상태를 유지한다.
	if (StatAllocatorPartner.Get() == Partner && Partner->StatAllocatorPartner.Get() == this
		&& StatAllocatorSessionGeneration == Arena->GetGameplayGeneration()
		&& !bStatAllocatorExitFinalized && !Partner->bStatAllocatorExitFinalized)
	{
		return;
	}

	// 같은 전투 세대에서 다시 열어도 이전 화면의 늦은 요청과 구별한다.
	uint32 NewSessionId = FMath::Max(StatAllocatorSessionId, Partner->StatAllocatorSessionId) + 1;
	if (NewSessionId == 0)
	{
		NewSessionId = 1;
	}
	for (AOutlierPlayerState* PlayerState : {this, Partner})
	{
		PlayerState->StatAllocatorSessionId = NewSessionId;
		PlayerState->StatAllocatorSessionGeneration = Arena->GetGameplayGeneration();
		PlayerState->StatAllocatorPartner = PlayerState == this ? Partner : this;
		PlayerState->bStatAllocatorExitFinalized = false;
		PlayerState->ApplyStatAllocatorExitPending(false);
	}
}

void AOutlierPlayerState::SynchronizeStatAllocatorSession(uint32 SyncRequestId)
{
	if (!HasAuthority())
	{
		ServerSynchronizeStatAllocatorSession(SyncRequestId);
		return;
	}
	SendStatAllocatorSession(SyncRequestId);
}

void AOutlierPlayerState::RequestStatAllocatorExitPending(uint32 SessionId, uint32 Generation, bool bPending)
{
	if (!HasAuthority())
	{
		ServerRequestStatAllocatorExitPending(SessionId, Generation, bPending);
		return;
	}

	const UOutlierArenaSubsystem* Arena = GetWorld() ? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	AOutlierPlayerState* Partner = StatAllocatorPartner.Get();
	if (!Arena || SessionId == 0 || SessionId != StatAllocatorSessionId
		|| Generation != StatAllocatorSessionGeneration || Generation != Arena->GetGameplayGeneration()
		|| !Partner || PairId == INDEX_NONE || Partner->PairId != PairId
		|| Partner->StatAllocatorPartner.Get() != this || Partner->StatAllocatorSessionId != SessionId
		|| Partner->StatAllocatorSessionGeneration != Generation || bStatAllocatorExitFinalized)
	{
		SendStatAllocatorSession();
		return;
	}

	ApplyStatAllocatorExitPending(bPending);
	if (bStatAllocatorExitPending && Partner->bStatAllocatorExitPending)
	{
		// 두 상태를 먼저 확정한 뒤 통보한다. 이 이후 도착한 취소는 화면을 되살리지 못한다.
		bStatAllocatorExitFinalized = true;
		Partner->bStatAllocatorExitFinalized = true;
		Partner->SendStatAllocatorSession();
	}
	SendStatAllocatorSession();
}

void AOutlierPlayerState::SendStatAllocatorSession(uint32 SyncRequestId)
{
	ClientStatAllocatorSessionChanged(StatAllocatorSessionId, StatAllocatorSessionGeneration,
		bStatAllocatorExitPending, bStatAllocatorExitFinalized, SyncRequestId);
}

void AOutlierPlayerState::ClientStatAllocatorSessionChanged_Implementation(
	uint32 SessionId, uint32 Generation, bool bPending, bool bFinalized, uint32 SyncRequestId)
{
	OnStatAllocatorSessionChanged.Broadcast(SessionId, Generation, bPending, bFinalized, SyncRequestId);
}

void AOutlierPlayerState::ServerSynchronizeStatAllocatorSession_Implementation(uint32 SyncRequestId)
{
	SynchronizeStatAllocatorSession(SyncRequestId);
}

void AOutlierPlayerState::ServerRequestStatAllocatorExitPending_Implementation(
	uint32 SessionId, uint32 Generation, bool bPending)
{
	RequestStatAllocatorExitPending(SessionId, Generation, bPending);
}

void AOutlierPlayerState::ReportStatAllocatorUIOpened(uint32 GameplayGeneration)
{
	if (!HasAuthority())
	{
		ServerReportStatAllocatorUIState(GameplayGeneration, true);
		return;
	}

	RecordStatAllocatorUIState(GameplayGeneration, true);
}

void AOutlierPlayerState::ReportStatAllocatorUIClosed(uint32 GameplayGeneration)
{
	if (!HasAuthority())
	{
		ServerReportStatAllocatorUIState(GameplayGeneration, false);
		return;
	}

	RecordStatAllocatorUIState(GameplayGeneration, false);
}

bool AOutlierPlayerState::IsStatAllocatorUICompletedForGeneration(uint32 GameplayGeneration) const
{
	const UOutlierArenaSubsystem* Arena = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr;
	return HasAuthority() && Arena
		&& GameplayGeneration == Arena->GetGameplayGeneration()
		&& StatAllocatorUIGeneration == GameplayGeneration
		&& GetAcquiredSuit()
		&& bStatAllocatorUICompleted;
}

void AOutlierPlayerState::RecordStatAllocatorUIState(uint32 GameplayGeneration, bool bOpened)
{
	const UOutlierArenaSubsystem* Arena = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr;
	if (!HasAuthority() || !Arena
		|| GameplayGeneration != Arena->GetGameplayGeneration()
		|| PairId == INDEX_NONE
		|| (PlayerRole != EOutlierPlayerRole::Shooter && PlayerRole != EOutlierPlayerRole::Partner)
		|| !GetAcquiredSuit())
	{
		return;
	}

	if (StatAllocatorUIGeneration != GameplayGeneration)
	{
		// 리로드 후 같은 PlayerState가 남아도 이전 UI 확인은 새 전투 진행에 쓰지 않는다.
		bStatAllocatorUIOpened = false;
		bStatAllocatorUICompleted = false;
		StatAllocatorUIGeneration = GameplayGeneration;
	}

	if (bStatAllocatorUICompleted)
	{
		return;
	}

	if (bOpened)
	{
		bStatAllocatorUIOpened = true;
		return;
	}

	if (!bStatAllocatorUIOpened)
	{
		return;
	}

	// 닫기 요청은 두 사람의 UI 동기화용이다. 문 조건은 실제 Layer 제거 후의 Closed 신호로만 확정한다.
	bStatAllocatorUICompleted = true;
	OnStatAllocatorUICompleted.Broadcast(this, GameplayGeneration);
}

void AOutlierPlayerState::ResetStatAllocatorUIState()
{
	StatAllocatorPartner.Reset();
	bStatAllocatorExitFinalized = false;
	StatAllocatorUIGeneration = 0;
	bStatAllocatorUIOpened = false;
	bStatAllocatorUICompleted = false;
}

void AOutlierPlayerState::SetPendingLobbyMatchId(int32 NewPendingLobbyMatchId)
{
	if (!HasAuthority() || PendingLobbyMatchId == NewPendingLobbyMatchId)
	{
		return;
	}

	/*UE_LOG(LogTemp, Warning, TEXT("[PlayerState] SetPendingLobbyMatchId: %d -> %d (%s)"),
		PendingLobbyMatchId, NewPendingLobbyMatchId, *GetPlayerName());*/

	PendingLobbyMatchId = NewPendingLobbyMatchId;
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::SetPendingLobbyRole(EOutlierPlayerRole NewPendingLobbyRole)
{
	if (!HasAuthority()) return;
	const bool bChanged = PendingLobbyRole != NewPendingLobbyRole || PendingLobbyPreviewRole != NewPendingLobbyRole;
	if (!bChanged)
	{
		return;
	}

	PendingLobbyRole = NewPendingLobbyRole;
	PendingLobbyPreviewRole = NewPendingLobbyRole;
	ForceNetUpdate();
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::SetPendingLobbyPreviewRole(EOutlierPlayerRole NewRole)
{
	if (!HasAuthority() || PendingLobbyRole != EOutlierPlayerRole::None || PendingLobbyPreviewRole == NewRole
		|| (NewRole != EOutlierPlayerRole::None && NewRole != EOutlierPlayerRole::Shooter
			&& NewRole != EOutlierPlayerRole::Partner)) return;
	PendingLobbyPreviewRole = NewRole;
	ForceNetUpdate();
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::SetPendingLobbySlotIndex(int32 NewPendingLobbySlotIndex)
{
	if (!HasAuthority() || PendingLobbySlotIndex == NewPendingLobbySlotIndex)
	{
		return;
	}

	PendingLobbySlotIndex = NewPendingLobbySlotIndex;
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::SetPendingLobbyArenaStatus(EOutlierLobbyArenaStatus NewStatus)
{
	if (!HasAuthority() || PendingLobbyArenaStatus == NewStatus)
	{
		return;
	}

	PendingLobbyArenaStatus = NewStatus;
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::ClearPendingLobbyState()
{
	if (!HasAuthority())
	{
		return;
	}

	const bool bChanged =
		PendingLobbyMatchId != INDEX_NONE ||
		PendingLobbyRole != EOutlierPlayerRole::None ||
		PendingLobbyPreviewRole != EOutlierPlayerRole::None ||
		PendingLobbySlotIndex != INDEX_NONE ||
		PendingLobbyArenaStatus != EOutlierLobbyArenaStatus::None;

	PendingLobbyMatchId = INDEX_NONE;
	PendingLobbyRole = EOutlierPlayerRole::None;
	PendingLobbyPreviewRole = EOutlierPlayerRole::None;
	PendingLobbySlotIndex = INDEX_NONE;
	PendingLobbyArenaStatus = EOutlierLobbyArenaStatus::None;

	if (bChanged)
	{
		HandlePendingLobbyStateChanged();
	}
}

void AOutlierPlayerState::RefreshCharacterLinks()
{
	if (ShooterCharacter)
	{
		ShooterCharacter->SetPartnerCharacter(PartnerCharacter);
		ShooterCharacter->SetSuitDisabledByPartnerBoundary(bSuitDisabledByPartnerBoundary);
		// Pawn 연결이 획득/복원보다 늦어도 자신의 PlayerState에서 최종 외형을 다시 읽는다.
		if (HasAuthority())
		{
			ShooterCharacter->RefreshPresentationFromPlayerState();
		}
	}

	if (PartnerCharacter)
	{
		PartnerCharacter->SetShooterCharacter(ShooterCharacter);
	}

	OnPlayerCharactersChanged.Broadcast(this);
	MarkStencilTeammatesDirty(this);

	// 캐릭터 포인터가 슈트 플래그보다 늦게 도착하면 OnRep_AcquiredSuit 때는 넘길 곳이 없다.
	// 링크가 붙는 이 시점에 현재 상태를 한 번 더 투영한다.
	RefreshPairSuitUI();
}

void AOutlierPlayerState::OnRep_PlayerRole()
{
	HandlePlayerRoleChanged();
}

void AOutlierPlayerState::OnRep_PendingLobbyMatchId()
{
	OUTLIER_LOG(Core, LogTemp, Log, TEXT("[PlayerState] OnRep_PendingLobbyMatchId: %d on CLIENT (%s)"),
		PendingLobbyMatchId, *GetPlayerName());
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::OnRep_PendingLobbyRole()
{
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::OnRep_PendingLobbyPreviewRole()
{
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::OnRep_PendingLobbySlotIndex()
{
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::OnRep_PendingLobbyArenaStatus()
{
	HandlePendingLobbyStateChanged();
}

void AOutlierPlayerState::OnRep_NodeCount()
{
	OnNodeCountChanged.Broadcast(NodeCount);
}

void AOutlierPlayerState::OnRep_StatAllocatorExitPending()
{
	HandleStatAllocatorExitPendingChanged();
}

void AOutlierPlayerState::OnRep_ActivatedUpgradeNodes()
{
	HandleActivatedUpgradeNodesChanged();
}

void AOutlierPlayerState::OnRep_UpgradeRestoreRevision()
{
	// 복원 번호 자체는 효과를 바꾸지 않는다. UI 통보만 PostRepNotifies까지 모은다.
	bUpgradePresentationDirty = true;
}

void AOutlierPlayerState::OnRep_PendingPresetSelection()
{
	HandlePendingPresetSelectionChanged();
}

void AOutlierPlayerState::ServerSetStatAllocatorExitPending_Implementation(bool bPending)
{
	SetStatAllocatorExitPending(bPending);
}

void AOutlierPlayerState::ServerReportStatAllocatorUIState_Implementation(
	uint32 GameplayGeneration, bool bOpened)
{
	RecordStatAllocatorUIState(GameplayGeneration, bOpened);
}

void AOutlierPlayerState::HandlePlayerRoleChanged()
{
	MarkStencilTeammatesDirty(this);
	OnPlayerRoleChanged.Broadcast(this);
}

void AOutlierPlayerState::HandlePendingLobbyStateChanged()
{
	OnPendingLobbyStateChanged.Broadcast(this);
}

void AOutlierPlayerState::HandleStatAllocatorExitPendingChanged()
{
	OnStatAllocatorExitPendingChanged.Broadcast(this);
}

void AOutlierPlayerState::HandleActivatedUpgradeNodesChanged()
{
	OnActivatedUpgradeNodesChanged.Broadcast();
	if (HasAuthority())
	{
		OnUpgradePresentationChanged.Broadcast();
	}
	else
	{
		bUpgradePresentationDirty = true;
	}
}

void AOutlierPlayerState::PostRepNotifies()
{
	Super::PostRepNotifies();
	if (bUpgradePresentationDirty)
	{
		// 활성 목록/복원 번호의 RepNotify 호출 순서에 UI 연출이 의존하지 않게 한다.
		bUpgradePresentationDirty = false;
		OnUpgradePresentationChanged.Broadcast();
	}
}

uint32 AOutlierPlayerState::GetUpgradeRestoreRevision(EOutlierUpgradeRole UpgradeRole) const
{
	return UpgradeRole == EOutlierUpgradeRole::Shooter ? ShooterUpgradeRestoreRevision
		: UpgradeRole == EOutlierUpgradeRole::Partner ? PartnerUpgradeRestoreRevision : 0;
}

void AOutlierPlayerState::HandlePendingPresetSelectionChanged()
{
	OnPendingPresetSelectionChanged.Broadcast(this);
}

void AOutlierPlayerState::SetPendingPresetSelection(FName NewStageId)
{
	if (!HasAuthority() || PendingPresetSelection == NewStageId)
	{
		return;
	}

	PendingPresetSelection = NewStageId;
	HandlePendingPresetSelectionChanged();
	ForceNetUpdate();
}

void AOutlierPlayerState::FlushActivatedUpgradeNodes(int32 NewNodeCount)
{
	if (!HasAuthority())
	{
		return;
	}

	const int32 ClearedShooterNodes = ShooterActivatedUpgradeNodeIds.Num();
	const int32 ClearedPartnerNodes = PartnerActivatedUpgradeNodeIds.Num();
	const int32 PreviousNodeCount = NodeCount;

	ShooterActivatedUpgradeNodeIds.Reset();
	PartnerActivatedUpgradeNodeIds.Reset();
	++ShooterUpgradeRestoreRevision;
	++PartnerUpgradeRestoreRevision;

	HandleActivatedUpgradeNodesChanged();
	SetNodeCountInternal(NewNodeCount);
	ForceNetUpdate();

	// NodeCount가 "안 바뀐 것처럼" 보이는 경우가 두 가지다: 요청값이 0으로 내려온 경우와
	// 이미 같은 값이라 SetNodeCountInternal이 조용히 조기 반환한 경우. 둘을 구분해서 남긴다.
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[PresetNode] Flush PS=%s Pair=%d NodeCount %d -> %d (requested=%d%s) ClearedNodes=%d/%d"),
		*GetPlayerName(),
		PairId,
		PreviousNodeCount,
		NodeCount,
		NewNodeCount,
		PreviousNodeCount == NodeCount ? TEXT(", unchanged") : TEXT(""),
		ClearedShooterNodes,
		ClearedPartnerNodes);
}

void AOutlierPlayerState::SetNodeCountInternal(int32 NewNodeCount)
{
	NewNodeCount = FMath::Max(0, NewNodeCount);
	if (NodeCount == NewNodeCount)
	{
		return;
	}

	NodeCount = NewNodeCount;
	OnNodeCountChanged.Broadcast(NodeCount);
	ForceNetUpdate();
}

void AOutlierPlayerState::RestoreCheckpointProgress(
	int32 SavedNodeCount,
	EOutlierUpgradeRole UpgradeRole,
	const TArray<FName>& SavedActivatedNodeIds)
{
	if (!HasAuthority())
	{
		return;
	}

	TArray<FName>* ActivatedNodeIds = nullptr;
	switch (UpgradeRole)
	{
	case EOutlierUpgradeRole::Shooter:
		ActivatedNodeIds = &ShooterActivatedUpgradeNodeIds;
		break;
	case EOutlierUpgradeRole::Partner:
		ActivatedNodeIds = &PartnerActivatedUpgradeNodeIds;
		break;
	default:
		return;
	}

	// AttributeSet 수치를 저장해 덮는 대신 업그레이드 목록을 되돌리고 기존 변경 통보로 효과를 재적용한다.
	*ActivatedNodeIds = SavedActivatedNodeIds;
	if (UpgradeRole == EOutlierUpgradeRole::Shooter)
	{
		++ShooterUpgradeRestoreRevision;
	}
	else
	{
		++PartnerUpgradeRestoreRevision;
	}
	// 목록이 같아도 진행 중인 구매 연출을 끝내고 저장된 모습으로 맞춘다.
	HandleActivatedUpgradeNodesChanged();

	const int32 PreviousNodeCount = NodeCount;
	SetNodeCountInternal(SavedNodeCount);
	if (PreviousNodeCount == NodeCount)
	{
		// 노드 수가 같아도 활성 목록과 복원 번호는 즉시 복제해야 한다.
		ForceNetUpdate();
	}
}

void AOutlierPlayerState::SetAcquiredSuit(bool Acquire)
{
	if (!HasAuthority())
	{
		return;
	}

	if (bHasAcquiredSuit == Acquire)
	{
		// 같은 값으로 복원해도 초기화된 Subsystem의 현재 상태를 다시 맞춘다.
		if (UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr)
		{
			SaveSubsystem->SyncCurrentSuitState(this);
		}
		return;
	}

	bHasAcquiredSuit = Acquire;
	if (!Acquire)
	{
		ResetStatAllocatorUIState();
	}

	// 리슨 호스트는 자기 값 변경에 OnRep 이 오지 않으므로 여기서 직접 투영한다.
	OnRep_AcquiredSuit();
	// 슈터 자신의 획득 전환에서만 변경한다. Partner 플래그 갱신으로 재충전하지 않는다.
	if (AShooterCharacter* Shooter = GetShooterCharacter(); Shooter && Shooter->GetPlayerState() == this)
	{
		if (UOutlierAbilitySystemComponent* ASC = Shooter->GetOutlierAbilitySystemComponent())
		{
			ASC->BeginVitalityPresentation(EOutlierVitalityUpdatePolicy::Immediate);
			ASC->SetNumericAttributeBase(UOutlierShieldAttributeSet::GetShieldAttribute(),
				Acquire ? Shooter->GetMaxShield() : 0.0f);
			if (!Acquire)
			{
				ASC->ApplyPartnerShieldDeltaToSelf(-Shooter->GetCurPartnerShield(), -Shooter->GetMaxPartnerShield(),
					EOutlierVitalityUpdatePolicy::Immediate);
			}
			ASC->EndVitalityPresentation();
		}
	}
	ForceNetUpdate();
}

void AOutlierPlayerState::OnRep_AcquiredSuit()
{
	if (APartnerCharacter* Partner = GetPartnerCharacter())
	{
		Partner->RefreshDistanceMonitoring();
	}

	// 로컬 Controller는 Pawn 연결 여부와 무관하게 자기 PS의 슈트 상태를 읽는다.
	OnAcquiredSuitChanged.Broadcast(this);

	// 획득 권위는 PlayerState에 두고, 서버만 Pawn의 외형 선택으로 투영한다.
	// 클라이언트는 Pawn의 PresentationState를 사용해 두 Actor의 복제 도착 순서에 의존하지 않는다.
	if (HasAuthority())
	{
		// 획득/체크포인트 복원/재접속 모두 서버 PS의 확정 값을 현재 매치 상태에 투영한다.
		if (UOutlierSaveSubSystem* SaveSubsystem = GetGameInstance()
			? GetGameInstance()->GetSubsystem<UOutlierSaveSubSystem>() : nullptr)
		{
			SaveSubsystem->SyncCurrentSuitState(this);
		}
		if (AShooterCharacter* Shooter = GetShooterCharacter())
		{
			Shooter->RefreshPresentationFromPlayerState();
		}
	}
	RefreshPairSuitUI();
}

void AOutlierPlayerState::RefreshPairSuitUI()
{
	// 페어의 양쪽 캐릭터에 그대로 넘긴다. "로컬인가"는 각 캐릭터가 스스로 판단하므로
	// 여기서 로컬 플레이어를 찾아낼 필요가 없다 (리슨에서 호스트를 잘못 집던 원인).
	if (AShooterCharacter* Shooter = GetShooterCharacter())
	{
		Shooter->RefreshShooterSuitUI();
	}

	if (APartnerCharacter* Partner = GetPartnerCharacter())
	{
		Partner->RefreshPartnerSuitUI();
	}
}

bool AOutlierPlayerState::IsPairSuitAcquired() const
{
	if (bHasAcquiredSuit)
	{
		return true;
	}

	// Partner PlayerState 에는 플래그가 서지 않는다. 짝의 Shooter 를 거쳐 그쪽 PS 를 본다.
	// ShooterCharacter 는 양쪽 PlayerState 에 모두 복제되므로 Partner 클라에서도 닿는다.
	if (const AShooterCharacter* Shooter = GetShooterCharacter())
	{
		if (const AOutlierPlayerState* ShooterPS = Shooter->GetPlayerState<AOutlierPlayerState>())
		{
			return ShooterPS->GetAcquiredSuit();
		}
	}

	return false;
}

void AOutlierPlayerState::SetSuitMeshes(USkeletalMesh* FirstPersonMesh, USkeletalMesh* ThirdPersonMesh)
{
	if (!HasAuthority())
	{
		return;
	}

	SuitFirstPersonMesh = FirstPersonMesh;
	SuitThirdPersonMesh = ThirdPersonMesh;
}

bool AOutlierPlayerState::GetAcquiredSuit() const
{
	return bHasAcquiredSuit;
}

void AOutlierPlayerState::SetLoadoutSnapshot(const FOutlierLoadoutSnapshot& NewSnapshot)
{
	if (!HasAuthority())
	{
		return;
	}

	LoadoutSnapshot = NewSnapshot;
}

void AOutlierPlayerState::CopyReconnectGameplayStateFrom(const AOutlierPlayerState& Source)
{
	// 끊긴 Controller와 함께 사라지는 PlayerState에서 판 진행 데이터만 옮긴다.
	// PlayerId, Role, Pair 링크는 새 접속 요청과 RefreshPairLinks가 다시 확정하므로 복사하지 않는다.
	RestoreReconnectGameplayState(Source.CaptureReconnectGameplayState());
}

FOutlierReconnectGameplayState AOutlierPlayerState::CaptureReconnectGameplayState() const
{
	FOutlierReconnectGameplayState State;
	State.CheckpointData = CheckpointData;
	State.NodeCount = NodeCount;
	State.bStatAllocatorExitPending = bStatAllocatorExitPending;
	State.ShooterActivatedUpgradeNodeIds = ShooterActivatedUpgradeNodeIds;
	State.PartnerActivatedUpgradeNodeIds = PartnerActivatedUpgradeNodeIds;
	State.PendingPresetSelection = PendingPresetSelection;
	State.bHasAcquiredSuit = bHasAcquiredSuit;
	State.SuitFirstPersonMesh = SuitFirstPersonMesh;
	State.SuitThirdPersonMesh = SuitThirdPersonMesh;
	State.LoadoutSnapshot = LoadoutSnapshot;
	return State;
}

void AOutlierPlayerState::RestoreReconnectGameplayState(
	const FOutlierReconnectGameplayState& State)
{
	if (!HasAuthority())
	{
		return;
	}
	CheckpointData = State.CheckpointData;
	NodeCount = State.NodeCount;
	bStatAllocatorExitPending = State.bStatAllocatorExitPending;
	ShooterActivatedUpgradeNodeIds = State.ShooterActivatedUpgradeNodeIds;
	PartnerActivatedUpgradeNodeIds = State.PartnerActivatedUpgradeNodeIds;
	++ShooterUpgradeRestoreRevision;
	++PartnerUpgradeRestoreRevision;
	PendingPresetSelection = State.PendingPresetSelection;
	bHasAcquiredSuit = State.bHasAcquiredSuit;
	SuitFirstPersonMesh = State.SuitFirstPersonMesh;
	SuitThirdPersonMesh = State.SuitThirdPersonMesh;
	LoadoutSnapshot = State.LoadoutSnapshot;

	// 서버는 자기 값 변경에 OnRep 이 오지 않는다. 슈트 UI 갱신이 업그레이드 상태를 읽기 전에 먼저 통보한다.
	HandleActivatedUpgradeNodesChanged();
	OnRep_AcquiredSuit();
	ForceNetUpdate();
}

void AOutlierPlayerState::SetTemporaryPlayerId(const FGuid& NewPlayerId)
{
	if (!HasAuthority()
		|| !NewPlayerId.IsValid()
		|| (TemporaryPlayerId.IsValid() && TemporaryPlayerId != NewPlayerId))
	{
		return;
	}

	TemporaryPlayerId = NewPlayerId;
	ForceNetUpdate();
}

void AOutlierPlayerState::SetCheckpointData(const FOutlierCheckpointData& NewData)
{
	if (!HasAuthority())
	{
		return;
	}

	CheckpointData = NewData;
}

bool AOutlierPlayerState::AddActivatedUpgradeNode(EOutlierUpgradeRole UpgradeRole, FName RowName)
{
	if (!HasAuthority() || RowName.IsNone())
	{
		return false;
	}

	TArray<FName>* ActivatedNodeIds = nullptr;
	switch (UpgradeRole)
	{
	case EOutlierUpgradeRole::Shooter:
		ActivatedNodeIds = &ShooterActivatedUpgradeNodeIds;
		break;

	case EOutlierUpgradeRole::Partner:
		ActivatedNodeIds = &PartnerActivatedUpgradeNodeIds;
		break;

	default:
		return false;
	}

	if (ActivatedNodeIds->Contains(RowName))
	{
		return false;
	}

	ActivatedNodeIds->Add(RowName);
	HandleActivatedUpgradeNodesChanged();
	ForceNetUpdate();
	return true;
}

const TArray<FName>& AOutlierPlayerState::GetActivatedUpgradeNodeIds(EOutlierUpgradeRole UpgradeRole) const
{
	static const TArray<FName> EmptyActivatedNodeIds;

	switch (UpgradeRole)
	{
	case EOutlierUpgradeRole::Shooter:
		return ShooterActivatedUpgradeNodeIds;

	case EOutlierUpgradeRole::Partner:
		return PartnerActivatedUpgradeNodeIds;

	default:
		return EmptyActivatedNodeIds;
	}
}

void AOutlierPlayerState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AOutlierPlayerState, PlayerRole);
	DOREPLIFETIME(AOutlierPlayerState, PairId);
	DOREPLIFETIME_CONDITION(AOutlierPlayerState, NodeCount, COND_OwnerOnly); //공유될 필요는 없어서 소유자만 복제
	DOREPLIFETIME(AOutlierPlayerState, bStatAllocatorExitPending);
	DOREPLIFETIME(AOutlierPlayerState, PendingLobbyMatchId);
	DOREPLIFETIME(AOutlierPlayerState, PendingLobbyRole);
	DOREPLIFETIME(AOutlierPlayerState, PendingLobbyPreviewRole);
	DOREPLIFETIME(AOutlierPlayerState, PendingLobbySlotIndex);
	DOREPLIFETIME(AOutlierPlayerState, PendingLobbyArenaStatus);
	DOREPLIFETIME(AOutlierPlayerState, CheckpointData);
	DOREPLIFETIME(AOutlierPlayerState, ShooterCharacter);
	DOREPLIFETIME(AOutlierPlayerState, PartnerCharacter);
	DOREPLIFETIME(AOutlierPlayerState, bSuitDisabledByPartnerBoundary);
	DOREPLIFETIME(AOutlierPlayerState, PingState);
	DOREPLIFETIME_CONDITION(AOutlierPlayerState, ShooterActivatedUpgradeNodeIds, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AOutlierPlayerState, PartnerActivatedUpgradeNodeIds, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AOutlierPlayerState, ShooterUpgradeRestoreRevision, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AOutlierPlayerState, PartnerUpgradeRestoreRevision, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AOutlierPlayerState, TemporaryPlayerId, COND_OwnerOnly);
	DOREPLIFETIME(AOutlierPlayerState, PendingPresetSelection);
	// 클라가 읽어야 한다 — MainWidget 활성화 여부가 이 값에 걸린다.
	DOREPLIFETIME(AOutlierPlayerState, bHasAcquiredSuit);
}


AShooterCharacter* AOutlierPlayerState::GetShooterCharacter() const
{
	return ShooterCharacter;
}

APartnerCharacter* AOutlierPlayerState::GetPartnerCharacter() const
{
	return PartnerCharacter;
}
