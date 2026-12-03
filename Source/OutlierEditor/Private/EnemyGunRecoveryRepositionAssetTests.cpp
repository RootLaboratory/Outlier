#if WITH_DEV_AUTOMATION_TESTS

#include "Conditions/StateTreeCommonConditions.h"
#include "Enemy/EnemyStateTreeMovementTasks.h"
#include "Misc/AutomationTest.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeState.h"

namespace
{
UStateTreeState* FindState(const TArray<TObjectPtr<UStateTreeState>>& States, FName Name, const FGuid* ID = nullptr)
{
	for (UStateTreeState* State : States)
	{
		if (State->Name == Name || (ID && State->ID == *ID))
		{
			return State;
		}
		if (UStateTreeState* Match = FindState(State->Children, Name, ID))
		{
			return Match;
		}
	}
	return nullptr;
}

FStateTreeEditorNode* FindHoldTask(UStateTreeState& State)
{
	if (State.SingleTask.Instance.GetPtr<FEnemyStationaryFireTaskInstanceData>())
	{
		return &State.SingleTask;
	}
	return State.Tasks.FindByPredicate([](const FStateTreeEditorNode& Node)
	{
		return Node.Instance.GetPtr<FEnemyStationaryFireTaskInstanceData>() != nullptr;
	});
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FEnemyGunRecoveryRepositionAssetTest,
	"Outlier.Enemy.Combat.RecoveryReposition.SavedStateBindings",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FEnemyGunRecoveryRepositionAssetTest::RunTest(const FString& Parameters)
{
	UStateTree* Tree = LoadObject<UStateTree>(nullptr,
		TEXT("/Game/Blueprints/AI/VECDrone/StateTree/ST_VECDroneDirectCombat_Gun.ST_VECDroneDirectCombat_Gun"));
	UStateTreeEditorData* Data = Tree ? Cast<UStateTreeEditorData>(Tree->EditorData) : nullptr;
	if (!TestNotNull(TEXT("Canonical Gun authoring data"), Data))
	{
		return false;
	}
	UStateTreeState* Orbit = FindState(Data->SubTrees, TEXT("OrbitFire"));
	UStateTreeState* Move = Orbit ? FindState(Orbit->Children, TEXT("MoveOrbit")) : nullptr;
	UStateTreeState* Select = Orbit ? FindState(Orbit->Children, TEXT("SelectOrbit")) : nullptr;
	if (!TestNotNull(TEXT("Orbit movement"), Move) || !TestNotNull(TEXT("Orbit selection"), Select))
	{
		return false;
	}
	const FStateTreeTransition* Arrived = Move->Transitions.FindByPredicate([](const FStateTreeTransition& Transition)
	{
		return Transition.Trigger == EStateTreeTransitionTrigger::OnStateSucceeded;
	});
	UStateTreeState* Hold = Arrived ? FindState(Orbit->Children, NAME_None, &Arrived->State.ID) : nullptr;
	FStateTreeEditorNode* HoldTask = Hold ? FindHoldTask(*Hold) : nullptr;
	if (!TestNotNull(TEXT("Stationary hold reached from orbit arrival"), HoldTask))
	{
		return false;
	}
	const auto& HoldData = HoldTask->Instance.Get<FEnemyStationaryFireTaskInstanceData>();
	const FName RepositionName(TEXT("MoveRecoveryReposition"));
	UStateTreeState* Reposition = FindState(Orbit->Children, RepositionName);

	if (!TestNotNull(TEXT("Saved orbit recovery move"), Reposition))
	{
		return false;
	}
	TestTrue(TEXT("Orbit arrival hold enables recovery movement"), HoldData.bRepositionAfterBurst);
	const FStateTreeTransition* Transition = Hold->Transitions.FindByPredicate([Reposition](const FStateTreeTransition& Entry)
	{
		return Entry.Trigger == EStateTreeTransitionTrigger::OnTick && Entry.State.ID == Reposition->ID;
	});
	if (!TestNotNull(TEXT("Hold has a recovery transition"), Transition))
	{
		return false;
	}
	bool bBound = false;
	// Hold의 현재 요청을 true와 비교하는 전이 조건에 바인딩했는지 확인한다.
	for (const auto& Condition : Transition->Conditions)
	{
		const auto* Gate = Condition.Instance.GetPtr<FStateTreeCompareBoolConditionInstanceData>();
		if (!Gate || !Gate->bRight)
		{
			continue;
		}
		for (const auto& Binding : Data->EditorBindings.GetBindings())
		{
			const auto& From = Binding.GetSourcePath();
			const auto& To = Binding.GetTargetPath();
			bBound |= From.GetStructID() == HoldTask->ID && From.ToString() == TEXT("bRecoveryRepositionRequested")
				&& To.GetStructID() == Condition.ID && To.ToString() == TEXT("bLeft");
		}
	}
	TestTrue(TEXT("Recovery transition reads the current hold request"), bBound);
	const auto* Fly = Reposition->Tasks.Num() == 1
		? Reposition->Tasks[0].Instance.GetPtr<FEnemyFlyToLocationTaskInstanceData>() : nullptr;
	TestTrue(TEXT("Recovery move uses bounded flight and leaves aiming to combat"),
		Fly && Fly->bRecoveryReposition && !Fly->bRotateTowardDestination && Fly->MoveTimeout > 0.0f);
	TestTrue(TEXT("Recovery move returns to ordinary orbit selection"), Reposition->Transitions.ContainsByPredicate(
		[Select](const FStateTreeTransition& Entry)
		{
			return Entry.Trigger == EStateTreeTransitionTrigger::OnStateCompleted && Entry.State.ID == Select->ID;
		}));
	TestTrue(TEXT("Runtime graph is compiled"), Tree->IsReadyToRun());
	return !HasAnyErrors();
}

#endif
