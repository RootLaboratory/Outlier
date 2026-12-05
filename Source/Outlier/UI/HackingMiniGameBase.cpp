#include "UI/HackingMiniGameBase.h"

void UHackingMiniGameBase::InitializeMiniGame(AActor* InTargetActor, UHackableComponent* InHackableComponent, float InSuccessRangeMultiplier)
{
	if (bMiniGameActive) return;
	TargetActor = InTargetActor;
	HackableComponent = InHackableComponent;
	SuccessRangeMultiplier = FMath::IsFinite(InSuccessRangeMultiplier)
		? FMath::Max(InSuccessRangeMultiplier, 1.0f) : 1.0f;
}

void UHackingMiniGameBase::StartMiniGame()
{
	if (bMiniGameActive)
	{
		return;
	}

	bMiniGameActive = true;
	OnMiniGameStarted();
}

void UHackingMiniGameBase::FinishMiniGame(EHackResult Result)
{
	if (!bMiniGameActive)
	{
		return;
	}

	bMiniGameActive = false;
	OnMiniGameFinishedEvent(Result);
	OnMiniGameFinished.Broadcast(Result);//Partner->결과 알리기.
}

bool UHackingMiniGameBase::HandlePrimaryClick()
{
	return false;
}

void UHackingMiniGameBase::OnMiniGameStarted()
{
}

void UHackingMiniGameBase::OnMiniGameUpdated(float DeltaTime)
{
}

void UHackingMiniGameBase::OnMiniGameFinishedEvent(EHackResult Result)
{
}

void UHackingMiniGameBase::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	if (InDeltaTime <= 0.0f) return;
	Super::NativeTick(MyGeometry, InDeltaTime);

	if (!bMiniGameActive)
	{
		return;
	}

	OnMiniGameUpdated(InDeltaTime);
}
