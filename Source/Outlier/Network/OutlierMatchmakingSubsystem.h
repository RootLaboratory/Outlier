// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TimerManager.h"
#include "OutlierMatchRequest.h"
#include "OutlierArenaProcessTypes.h"
#include "OutlierMatchmakingSubsystem.generated.h"

class AController;
class UOutlierArenaSubsystem;

UENUM(BlueprintType)
enum class EOutlierMatchmakingMode : uint8
{
	PairThenRolePick,
	RoleQueue
};

/**
 *
 */
UCLASS()
class OUTLIER_API UOutlierMatchmakingSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	void SetMatchmakingMode(EOutlierMatchmakingMode NewMode);

	void EnqueueForPairThenRolePick(AController* Controller);
	void EnqueueByRole(AController* Controller, EOutlierPlayerRole DesiredRole);
	void CreateParty(AController* Controller);
	void JoinParty(AController* Controller, const FString& PartyCode);
	void LeaveParty(AController* Controller);
	bool SelectRoleInPendingMatch(AController* Controller, EOutlierPlayerRole DesiredRole);
	bool PreviewRoleInPendingMatch(AController* Controller, EOutlierPlayerRole DesiredRole);
	bool TryStartPendingMatch(AController* Controller);
	bool TryContinuePendingMatch(AController* Controller,
		const FGuid& SaveId, const FGuid& ResumeKey);

	void Cancel(AController* Controller);
	void ReleaseMatch(int32 PairId);

	bool BuildMatchAssignment(
		AController* FirstController,
		AController* SecondController,
		EOutlierPlayerRole FirstRole,
		EOutlierPlayerRole SecondRole,
		FOutlierMatchAssignment& OutAssignment,
		const FGuid& MatchId = FGuid()) const;

	bool TryGetMatchAssignment(
		const FGuid& MatchId,
		FOutlierMatchAssignment& OutAssignment) const;

private:
	friend class FOutlierMatchAssignmentLifecycleTest;
	friend class FOutlierPartyContractTest;
	friend class FOutlierPartyLifecycleContractTest;
	friend class FOutlierPartyJoinIntegrationTest;
	friend class FOutlierListenArenaAdmissionTest;

	void TryCreateMatch();
	void TryCreatePairThenRolePickMatch();
	void TryCreateRoleQueueMatch();
	bool CreatePendingRolePickMatch(
		const FOutlierMatchRequest& First,
		const FOutlierMatchRequest& Second,
		EOutlierPendingMatchSource Source);
	void NotifyListenGuestArenaPreload(const FOutlierPendingRolePickMatch& Match, bool bStart) const;
	FString GenerateUniquePartyCode() const;
	void NotifyPartyResult(
		AController* Controller,
		EOutlierPartyRequestResult Result,
		const FString& PartyCode = FString()) const;
	void HandleArenaSlotReady();
	void BindListenArena(UOutlierArenaSubsystem* ArenaSubsystem);
	void HandleListenArenaShown();
	void DispatchWaitingListenMatches();
	void HandleListenArenaLoadFailed();
	void SetListenArenaStatus(FOutlierPendingRolePickMatch& Match, EOutlierLobbyArenaStatus Status);
	void TryDispatchReadyPendingMatches();
	bool TryCreatePendingRolePickMatch(int32 MatchIndex);

	bool CreateMatch(
		AController* FirstController,
		AController* SecondController,
		EOutlierPlayerRole FirstRole,
		EOutlierPlayerRole SecondRole,
		AController* PartyLeader = nullptr,
		const FGuid& MatchId = FGuid()
	);

	UPROPERTY()
	TArray<FOutlierMatchRequest> WaitingPlayers;

	UPROPERTY()
	TArray<FOutlierPendingRolePickMatch> PendingRolePickMatches;

	UPROPERTY()
	TArray<FOutlierMatchRequest> WaitingShooters;

	UPROPERTY()
	TArray<FOutlierMatchRequest> WaitingPartners;

	UPROPERTY()
	TMap<FString, FOutlierPendingParty> PendingPartiesByCode;

	int32 ActiveArenaPairId = INDEX_NONE;

	UPROPERTY()
	TMap<FGuid, FOutlierMatchAssignment> ActiveMatchAssignments;

	UPROPERTY()
	TMap<int32, FGuid> ActivePairMatchIds;

	EOutlierMatchmakingMode MatchmakingMode = EOutlierMatchmakingMode::PairThenRolePick;
	TMap<TWeakObjectPtr<AController>, double> LastPartyJoinAttemptTimes;
	TMap<TWeakObjectPtr<AController>, FOutlierMatchSaveContext> PendingSaveSelections;
	TWeakObjectPtr<UOutlierArenaSubsystem> ListenArena;
	FTimerHandle ListenAdmissionTimerHandle;

	int32 NextPendingMatchId = 1;
	int32 NextPairId = 1;
};
