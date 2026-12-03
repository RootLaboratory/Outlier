// Fill out your copyright notice in the Description page of Project Settings.


#include "Drone/Partner/PartnerDistanceComponent.h"
#include "Audio/OutlierAudioFeedback.h"
#include "Event/OutlierEventSubsystem.h"
#include "LocalPlayerUISubSystem.h"
#include "OutlierPlayerState.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Engine/LocalPlayer.h"
#include "GameFramework/PlayerController.h"
#include "Shooter/ShooterCharacter.h"
#include "Engine/World.h"
#include "TimerManager.h"

UPartnerDistanceComponent::UPartnerDistanceComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = false;
	DisconnectEventTag = FGameplayTag::RequestGameplayTag(TEXT("Event.CONNECT_lost.TIME"), false);
}

void UPartnerDistanceComponent::BeginPlay()
{
	Super::BeginPlay();

	RefreshActivationFromPlayerState();
}

void UPartnerDistanceComponent::RefreshActivationFromPlayerState()
{
	RefreshCharacterRefsFromPlayerState();
	const AOutlierPlayerState* PS = PartnerCharacter
		? PartnerCharacter->GetPlayerState<AOutlierPlayerState>() : nullptr;
	const bool bShouldTick = HasBegunPlay() && IsValid(PartnerCharacter) && IsValid(ShooterCharacter)
		&& PS && PS->IsPairSuitAcquired()
		&& (PartnerCharacter->HasAuthority() || GetLocalViewerPawn());
	SetComponentTickEnabled(bShouldTick);

	if (bShouldTick)
	{
		CacheUISubsystem();
	}
	else
	{
		CachedSubsystem = nullptr;
		if (UWorld* World = GetWorld())
		{
			World->GetTimerManager().ClearTimer(ConnectionAudioCooldownTimer);
			World->GetTimerManager().ClearTimer(DisconnectionAudioCooldownTimer);
		}
		// Losing the suit or pair must not leave the Shooter disabled by a stale boundary.
		if (PartnerCharacter && PartnerCharacter->HasAuthority())
		{
			PartnerCharacter->SetBoundaryOutside(false);
		}
	}
}

void UPartnerDistanceComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ConnectionAudioCooldownTimer);
		World->GetTimerManager().ClearTimer(DisconnectionAudioCooldownTimer);
	}
	Super::EndPlay(EndPlayReason);
}

void UPartnerDistanceComponent::TickComponent(
	float DeltaTime,
	ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction
)
{
	
	if (!PartnerCharacter)
	{
		return;
	}

	if (!ShooterCharacter)
	{
		RefreshCharacterRefsFromPlayerState();
		if (!ShooterCharacter)
		{
			return;
		}
	}

	// 서버 판정 또는 로컬 HUD(Partner/Shooter) 표시가 필요한 머신에서만 돈다.
	if (!PartnerCharacter->HasAuthority() && !GetLocalViewerPawn())
	{
		return;
	}

	if (!CachedSubsystem)
	{
		CacheUISubsystem();
	}

	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	RefreshDistance();
}

void UPartnerDistanceComponent::RefreshDistance()
{
	if (!IsComponentTickEnabled() || !PartnerCharacter || !ShooterCharacter)
	{
		return;
	}
	if (!CachedSubsystem)
	{
		CacheUISubsystem();
	}

	const float Distance = CalculateDistance();
	const float BoundaryRadius = PartnerCharacter->SuitDisableBoundaryRadius; 
	const float DistanceRatio = BoundaryRadius > 0.0f ? Distance / BoundaryRadius : (Distance > 0.0f ? 1.0f : 0.0f);

	if (CachedSubsystem)
	{
		CachedSubsystem->PartnerDistanceUpdate(DistanceRatio);
		// 연결 끊김 UI 거리 텍스트: cm → m, 소수점 없이 반올림.
		CachedSubsystem->PartnerConnectionDistanceUpdate(FMath::RoundToInt(Distance / 100.0f));
	}

	if (PartnerCharacter->HasAuthority())
	{
		UpdateBoundaryState();
	}
}

void UPartnerDistanceComponent::UpdateBoundaryState()
{
	if (!IsComponentTickEnabled() || !IsValid(PartnerCharacter) || !IsValid(ShooterCharacter)
		|| !PartnerCharacter->HasAuthority())
	{
		return;
	}
	const AOutlierPlayerState* PS = PartnerCharacter->GetPlayerState<AOutlierPlayerState>();
	if (!IsValid(PS) || !PS->IsPairSuitAcquired())
	{
		RefreshActivationFromPlayerState();
		return;
	}

	const float Distance = CalculateDistance();
	const bool bOutside = Distance > PartnerCharacter->SuitDisableBoundaryRadius;
	const bool bStateChanged = (PartnerCharacter->GetBoundaryOutside() == EPartnerBoundaryState::Outside) != bOutside;
	PartnerCharacter->SetBoundaryOutside(bOutside);
	if (bStateChanged)
	{
		PlayBoundaryTransitionAudio(bOutside);
		if (bOutside && !bDisconnectEventSubmitted && DisconnectEventTag.IsValid())
		{
			// Cut off repeat disconnects here; failed delivery remains retryable on the next transition.
			// The subsystem still guards the game-flow record across component respawns.
			bDisconnectEventSubmitted = UOutlierEventSubsystem::EventCallOnce(this, DisconnectEventTag);
		}
	}
}

void UPartnerDistanceComponent::PlayBoundaryTransitionAudio(bool bOutside)
{
	UWorld* World = GetWorld();
	if (!World || !PartnerCharacter || !PartnerCharacter->HasAuthority())
	{
		return;
	}

	FTimerManager& Timers = World->GetTimerManager();
	FTimerHandle& CooldownTimer = bOutside ? DisconnectionAudioCooldownTimer : ConnectionAudioCooldownTimer;
	if (Timers.IsTimerActive(CooldownTimer))
	{
		return;
	}

	// Follow the same PlayerState link used to apply the Shooter's suit boundary state.
	AOutlierPlayerState* PS = PartnerCharacter->GetPlayerState<AOutlierPlayerState>();
	AShooterCharacter* Shooter = PS ? PS->GetShooterCharacter() : nullptr;
	if (!IsValid(Shooter))
	{
		return;
	}

	OutlierAudioFeedback::Owner(Shooter, bOutside
		? TEXT("Audio.Context.Player.01.State.Connection.Lost")
		: TEXT("Audio.Context.Player.01.State.Connection.On"));
	OutlierAudioFeedback::Owner(PartnerCharacter, bOutside
		? TEXT("Audio.Context.Player.02.State.Connection.Lost")
		: TEXT("Audio.Context.Player.02.State.Connection.On"));

	const float Cooldown = bOutside ? DisconnectionAudioCooldown : ConnectionAudioCooldown;
	if (Cooldown > 0.0f)
	{
		// Expiration only rearms this transition; it must not play a deferred sound.
		Timers.SetTimer(CooldownTimer, FTimerDelegate::CreateWeakLambda(this, [] {}), Cooldown, false);
	}
}

float UPartnerDistanceComponent::CalculateDistance() const
{
	if (!PartnerCharacter || !ShooterCharacter)
	{
		return 0.0f;
	}

	return FVector::Dist(
		PartnerCharacter->GetActorLocation(),
		ShooterCharacter->GetActorLocation()
	);
}

APawn* UPartnerDistanceComponent::GetLocalViewerPawn() const
{
	if (PartnerCharacter && PartnerCharacter->IsLocallyControlled())
	{
		return PartnerCharacter.Get();
	}
	if (ShooterCharacter && ShooterCharacter->IsLocallyControlled())
	{
		return ShooterCharacter.Get();
	}
	return nullptr;
}

void UPartnerDistanceComponent::CacheUISubsystem()
{
	// Partner/Shooter 중 이 머신에서 조종 중인 쪽의 LocalPlayer UI로 보낸다.
	const APawn* LocalPawn = GetLocalViewerPawn();
	if (!LocalPawn)
	{
		CachedSubsystem = nullptr;
		return;
	}

	const APlayerController* PC = Cast<APlayerController>(LocalPawn->GetController());
	if (!PC)
	{
		CachedSubsystem = nullptr;
		return;
	}

	const ULocalPlayer* LocalPlayer = PC->GetLocalPlayer();
	CachedSubsystem = LocalPlayer ? LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>() : nullptr;
}
