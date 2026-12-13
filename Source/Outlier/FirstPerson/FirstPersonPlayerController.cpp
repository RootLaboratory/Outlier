// Fill out your copyright notice in the Description page of Project Settings.


#include "FirstPersonPlayerController.h"
#include "Misc/Parse.h"
#include "Misc/CommandLine.h"
#include "Logging/OutlierLog.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Cinematic/OutlierCinematicSubsystem.h"
#include "InputKeyEventArgs.h"
#include "GAS/OutlierAbilitySystemComponent.h"
#include "Room/RoomCombatSubsystem.h"
#include "Audio/OutlierAudioFeedback.h"
#include "Level/Elevator/ElevatorShaftController.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "Audio/OutlierUIAudioSettings.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputDeveloperSettings.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerState.h"
#include "InputMappingContext.h"
#include "Settings/LocalPlayerSettingsSubsystem.h"
#include "InputAction.h"
#include "FirstPersonCharacter.h"
#include "FirstPersonPlayerCameraManager.h"
#include "Input/ControllerInputConfig.h"
#include "Kismet/GameplayStatics.h"
#include "LocalPlayerUISubSystem.h"
#include "OutlierGameInstance.h"
#include "OutlierPlayerState.h"
#include "OutlierGameMode.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Outlier.h"
#include "MainUIBase.h"
#include "UI/UILayerGameplayTags.h"
#include "Shooter/ShooterCharacter.h"
#include "Tutorial/Actors/Tuto_EventTriggerVolume.h"
#include "Tutorial/Actors/Tuto_PassageTransitionVolume.h"
#include "Tutorial/Trigger/Tuto_EventTriggerInterface.h"
#include "Tutorial/WorldGuide/OutlierWorldGuideManager.h"
#include "Engine/DataTable.h"
#include "Event/OutlierEventDataAsset.h"
#include "Event/OutlierEventSettings.h"
#include "Event/OutlierEventTypes.h"
#include "Weapon/WeaponBase.h"
#include "Components/SkeletalMeshComponent.h"
#include "TimerManager.h"
#include "Network/OutlierArenaSubsystem.h"
#include "OutlierArenaSettings.h"
#include "UI/LocalPlayerUILayerSubsystem.h"
#include "LocalPlayerPostProcessSubsystem.h"
#include "PostProcess/OutlierStencilSubsystem.h"
#include "UI/InGamePauseWidget.h"
#include "UI/InGameSettingWidget.h"
#include "UI/GameOverWidget.h"
#include "UI/ActorBasedWidgetSubsystem.h"
#include "UI/GameOverPendingWidget.h"
#include "UI/UILayerKeyHintWidget.h"
#include "UI/DeveloperConvenienceWidget.h"
#include "DamageFeedbackLayer.h"
#include "Upgrade/OutlierUpgradeComponent.h"
#include "Upgrade/OutlierUpgradeSetData.h"
#include "Misc/StringOutputDevice.h"
#include "GameFramework/UpdateLevelVisibilityLevelInfo.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "HAL/PlatformTime.h"
#include "Net/UnrealNetwork.h"

void AFirstPersonPlayerController::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(AFirstPersonPlayerController, DeveloperConvenienceState, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AFirstPersonPlayerController, PairMarkerSnapshot, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AFirstPersonPlayerController, PairMarkerTarget, COND_OwnerOnly);
}

void AFirstPersonPlayerController::SetDeveloperConvenienceStateFromServer(
	const FDeveloperConvenienceSnapshot& Snapshot)
{
	if (!HasAuthority() || DeveloperConvenienceState == Snapshot) return;
	DeveloperConvenienceState = Snapshot;
	ForceNetUpdate();
	// Listen/Standalone은 OnRep가 자동 실행되지 않으므로 원격 클라이언트와 같은 알림 경로를 쓴다.
	if (IsLocalController()) OnRep_DeveloperConvenienceState();
}

void AFirstPersonPlayerController::OnRep_DeveloperConvenienceState()
{
	RefreshDeveloperConveniencePresentation();
	OnDeveloperConvenienceStateChanged.Broadcast(DeveloperConvenienceState);
}

bool AFirstPersonPlayerController::HasDeveloperConvenienceWidgetClass(bool bOperator) const
{
	const UClass* Class = bOperator ? DeveloperConvenienceWidgetClass.Get() : DeveloperConvenienceWaitingWidgetClass.Get();
	return Class && Class->IsChildOf(UDeveloperConvenienceWidget::StaticClass())
		&& !Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists);
}

FGuid AFirstPersonPlayerController::RequestDeveloperConvenienceSession(
	bool bOpen, const FDeveloperConvenienceSnapshot& ExpectedState)
{
	FDeveloperConvenienceSessionRequest Request;
	Request.RequestId = FGuid::NewGuid();
	Request.MatchId = ExpectedState.MatchId;
	Request.SessionId = ExpectedState.SessionId;
	Request.GameplayGeneration = ExpectedState.GameplayGeneration;
	Request.Revision = ExpectedState.Revision;
	Request.bOpen = bOpen;
	if (IsLocalController()) ServerRequestDeveloperConvenienceSession(Request);
	return Request.RequestId;
}

void AFirstPersonPlayerController::ServerRequestDeveloperConvenienceSession_Implementation(
	FDeveloperConvenienceSessionRequest Request)
{
	FDeveloperConvenienceSessionResult Result;
	Result.RequestId = Request.RequestId;
	Result.MatchId = Request.MatchId;
	Result.SessionId = Request.SessionId;
	Result.bOpen = Request.bOpen;
	if (auto* Mode = GetWorld()->GetAuthGameMode<AOutlierGameMode>())
		Result.Result = Mode->RequestDeveloperConvenienceSession(this, Request);
	else Result.Result = EDeveloperConvenienceRequestResult::InvalidPair;
	ClientDeveloperConvenienceSessionResult(Result);
}

void AFirstPersonPlayerController::ClientDeveloperConvenienceSessionResult_Implementation(
	FDeveloperConvenienceSessionResult Result)
{
	OnDeveloperConvenienceSessionResult.Broadcast(Result);
}

void AFirstPersonPlayerController::ServerDeveloperConvenienceUIUnavailable_Implementation(FGuid SessionId)
{
	if (auto* Mode = GetWorld()->GetAuthGameMode<AOutlierGameMode>())
		Mode->OnDeveloperConvenienceUIUnavailable(this, SessionId);
}

bool AFirstPersonPlayerController::HandleDeveloperConvenienceKey(const FKey& Key, bool bShiftDown, bool bRepeat)
{
	if (!IsLocalController())
	{
		return false;
	}
	const bool bToggle = Key == EKeys::O && bShiftDown;
	const bool bActive = DeveloperConvenienceState.SessionId.IsValid();
	if (!bToggle && !(bActive && Key == EKeys::Escape))
	{
		return false;
	}
	if (bRepeat)
	{
		return true;
	}
	if (bActive)
	{
		if (DeveloperConvenienceState.bIsOperator)
		{
			if (Key == EKeys::Escape)
			{
				if (auto* Widget = DeveloperConvenienceWidget.Get();
					Widget && Widget->GetDeveloperConveniencePage() == EDeveloperConveniencePage::LevelSelection)
				{
					Widget->SetDeveloperConveniencePage(EDeveloperConveniencePage::MainMenu);
					return true;
				}
			}
			if (auto* Widget = DeveloperConvenienceWidget.Get())
			{
				Widget->RequestAnimatedClose();
			}
		}
		return true;
	}
	const auto* LayerSubsystem = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<ULocalPlayerUILayerSubsystem>() : nullptr;
	const auto* Cinematic = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr;
	if (!GetPawn() || IsHudHiddenForDeath() || IsEndingPresentationActive()
		|| !LayerSubsystem || LayerSubsystem->IsLayerActive(UILayerTags::GameMenu())
		|| LayerSubsystem->IsLayerActive(UILayerTags::Modal()) || LayerSubsystem->IsLayerActive(UILayerTags::System())
		|| IsFirstPersonInputMode(FirstPersonInputModeTags::UI())
		|| (Cinematic && Cinematic->GetState() != EOutlierCinematicState::Idle))
	{
		return true;
	}
	RequestDeveloperConvenienceSession(true, DeveloperConvenienceState);
	return true;
}

void AFirstPersonPlayerController::ClientShowDeveloperConvenienceHit_Implementation(
	APawn* DamagedPawn, FVector_NetQuantize DamageOrigin)
{
	// 이전 빙의 Pawn에서 늦게 도착한 피격은 새 몸체의 방향 표시로 사용하지 않는다.
	if (!IsLocalController() || !IsValid(DamagedPawn) || GetPawn() != DamagedPawn || !GetLocalPlayer()
		|| IsHudHiddenForDeath() || IsEndingPresentationActive())
	{
		return;
	}
	auto* LayerSubsystem = GetLocalPlayer()->GetSubsystem<ULocalPlayerUILayerSubsystem>();
	if (!LayerSubsystem || !ShooterUIInstance || !ShooterUIInstance->DamageFeedbackLayer)
	{
		return;
	}
	if (DeveloperHitWidget && !DeveloperHitWidget->GetParent())
	{
		ClearDeveloperHitPresentation();
	}
	if (!DeveloperHitWidget)
	{
		// 빙의 중에는 MainUI가 Collapsed다. 같은 피격 WBP 클래스를 독립 레이어에서 재사용한다.
		auto* CreatedWidget = CreateWidget<UDamageFeedbackLayer>(this, ShooterUIInstance->DamageFeedbackLayer->GetClass());
		if (!CreatedWidget || GetPawn() != DamagedPawn || IsHudHiddenForDeath() || IsEndingPresentationActive())
		{
			return;
		}
		DeveloperHitWidget = CreatedWidget;
		OnPossessedPawnChanged.AddUniqueDynamic(this, &AFirstPersonPlayerController::HandleDeveloperHitPawnChanged);
		// 입력을 받지 않는 HUD이므로 InputModeTag는 적용되지 않는다.
		const FUILayerHandle CreatedLayer = LayerSubsystem->PushWidget(UILayerTags::Gameplay(), CreatedWidget,
			FirstPersonInputModeTags::UI(), this, EUILayerFocusTarget::None, false, false);
		// WBP 생성/부착 콜백 중 Pawn이 교체되면 방금 반환된 이전 레이어만 정리한다.
		if (GetPawn() != DamagedPawn || DeveloperHitWidget != CreatedWidget)
		{
			LayerSubsystem->PopLayer(CreatedLayer);
			return;
		}
		DeveloperHitLayer = CreatedLayer;
		if (!DeveloperHitLayer.IsValid())
		{
			ClearDeveloperHitPresentation();
			return;
		}
	}
	DeveloperHitWidget->ShowDamageFeedback(DamagedPawn, FVector(DamageOrigin), 0.0f);
}

void AFirstPersonPlayerController::HandleDeveloperHitPawnChanged(APawn* PreviousPawn, APawn* NewPawn)
{
	(void)PreviousPawn;
	(void)NewPawn;
	ClearDeveloperHitPresentation();
}

void AFirstPersonPlayerController::ClearDeveloperHitPresentation()
{
	OnPossessedPawnChanged.RemoveDynamic(this, &AFirstPersonPlayerController::HandleDeveloperHitPawnChanged);
	if (DeveloperHitWidget)
	{
		DeveloperHitWidget->ClearDamageFeedback();
	}
	const FUILayerHandle PreviousLayer = DeveloperHitLayer;
	DeveloperHitWidget = nullptr;
	DeveloperHitLayer.Reset();
	if (auto* LayerSubsystem = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<ULocalPlayerUILayerSubsystem>() : nullptr;
		LayerSubsystem && PreviousLayer.IsValid())
	{
		LayerSubsystem->PopLayer(PreviousLayer);
	}
}

void AFirstPersonPlayerController::RefreshDeveloperConveniencePresentation()
{
	if (!IsLocalController() || !GetLocalPlayer()) return;
	if (!DeveloperConvenienceState.SessionId.IsValid())
	{
		ClearDeveloperConveniencePresentation();
		return;
	}
	if (PresentedDeveloperConvenienceSession == DeveloperConvenienceState.SessionId)
	{
		if (DeveloperConvenienceWidget) DeveloperConvenienceWidget->InitializeDeveloperConvenience(DeveloperConvenienceState);
		return;
	}
	ClearDeveloperConveniencePresentation();
	auto* LayerSubsystem = GetLocalPlayer()->GetSubsystem<ULocalPlayerUILayerSubsystem>();
	const FGuid SessionId = DeveloperConvenienceState.SessionId;
	const bool bOperator = DeveloperConvenienceState.bIsOperator;
	if (!LayerSubsystem || !HasDeveloperConvenienceWidgetClass(bOperator))
	{
		ServerDeveloperConvenienceUIUnavailable(SessionId);
		return;
	}
	const TSubclassOf<UUserWidget> Class = bOperator ? DeveloperConvenienceWidgetClass : DeveloperConvenienceWaitingWidgetClass;
	auto* CreatedWidget = Cast<UDeveloperConvenienceWidget>(CreateWidget<UUserWidget>(this, Class));
	// Listen에서는 WBP 초기화 중에도 종료 요청이 즉시 처리된다. 끝난 세션의 위젯을 다시 채택하지 않는다.
	if (DeveloperConvenienceState.SessionId != SessionId) return;
	if (!CreatedWidget)
	{
		ServerDeveloperConvenienceUIUnavailable(SessionId);
		return;
	}
	DeveloperConvenienceWidget = CreatedWidget;
	PresentedDeveloperConvenienceSession = SessionId;
	DeveloperConvenienceWidget->InitializeDeveloperConvenience(DeveloperConvenienceState);
	// 모드 재구성 전에 발사/이동 캐시를 비운다. 다른 연출이 건 입력 차단 카운터는 건드리지 않는다.
	FlushPressedKeys();
	SetIgnoreMoveInput(true);
	SetIgnoreLookInput(true);
	bDeveloperConvenienceInputBlocked = true;
	const FUILayerHandle CreatedLayer = LayerSubsystem->PushWidget(UILayerTags::GameMenu(), CreatedWidget,
		FirstPersonInputModeTags::UI(), this, EUILayerFocusTarget::Widget, bOperator, true);
	// Construct/포커스 콜백이 세션을 닫으면 Clear 시점에는 아직 새 핸들이 없다.
	// 반환된 이전 레이어만 제거해, 콜백에서 열린 다음 세션은 보존한다.
	if (DeveloperConvenienceState.SessionId != SessionId
		|| PresentedDeveloperConvenienceSession != SessionId || DeveloperConvenienceWidget != CreatedWidget)
	{
		CreatedWidget->ReleaseDeveloperConvenienceContext();
		if (CreatedLayer.IsValid()) LayerSubsystem->PopLayer(CreatedLayer);
		return;
	}
	DeveloperConvenienceLayer = CreatedLayer;
	if (!DeveloperConvenienceLayer.IsValid())
	{
		ClearDeveloperConveniencePresentation();
		ServerDeveloperConvenienceUIUnavailable(SessionId);
	}
}

void AFirstPersonPlayerController::ClearDeveloperConveniencePresentation()
{
	// 정상 종료의 NativeDestruct는 생성 실패로 보고하지 않는다. 편의성의 핸들만 제거한다.
	if (DeveloperConvenienceWidget) DeveloperConvenienceWidget->ReleaseDeveloperConvenienceContext();
	const FUILayerHandle PreviousLayer = DeveloperConvenienceLayer;
	DeveloperConvenienceLayer.Reset();
	DeveloperConvenienceWidget = nullptr;
	PresentedDeveloperConvenienceSession.Invalidate();
	if (bDeveloperConvenienceInputBlocked)
	{
		bDeveloperConvenienceInputBlocked = false;
		FlushPressedKeys();
		SetIgnoreMoveInput(false);
		SetIgnoreLookInput(false);
	}
	// Pop의 포커스 콜백이 다음 세션을 열 수 있으므로, 현재 참조를 먼저 비운다.
	if (auto* LayerSubsystem = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<ULocalPlayerUILayerSubsystem>() : nullptr;
		LayerSubsystem && PreviousLayer.IsValid()) LayerSubsystem->PopLayer(PreviousLayer);
}

FGuid AFirstPersonPlayerController::RequestDeveloperConvenienceOption(
	EDeveloperConvenienceOption Option, bool bEnabled, const FDeveloperConvenienceSnapshot& ExpectedState)
{
	FDeveloperConvenienceOptionRequest Request;
	Request.RequestId = FGuid::NewGuid();
	Request.MatchId = ExpectedState.MatchId;
	Request.SessionId = ExpectedState.SessionId;
	Request.GameplayGeneration = ExpectedState.GameplayGeneration;
	Request.Option = Option;
	Request.bEnabled = bEnabled;
	ServerRequestDeveloperConvenienceOption(Request);
	return Request.RequestId;
}

void AFirstPersonPlayerController::ServerRequestDeveloperConvenienceOption_Implementation(
	FDeveloperConvenienceOptionRequest Request)
{
	FDeveloperConvenienceOptionResult Result;
	Result.RequestId = Request.RequestId;
	Result.MatchId = Request.MatchId;
	Result.SessionId = Request.SessionId;
	Result.Option = Request.Option;
	Result.bRequestedValue = Request.bEnabled;
	if (AOutlierGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		Result.Result = Mode->RequestDeveloperConvenienceOption(this, Request);
	}
	else Result.Result = EDeveloperConvenienceRequestResult::InvalidPair;
	ClientDeveloperConvenienceOptionResult(Result);
}

void AFirstPersonPlayerController::ClientDeveloperConvenienceOptionResult_Implementation(
	FDeveloperConvenienceOptionResult Result)
{
	// 상태는 복제 Snapshot만 갱신한다. 이전 세션의 늦은 결과로 현재 토글을 되돌리지 않는다.
	OnDeveloperConvenienceOptionResult.Broadcast(Result);
}

FGuid AFirstPersonPlayerController::RequestDeveloperConvenienceTeamRecovery(
	const FDeveloperConvenienceSnapshot& ExpectedState)
{
	FDeveloperConvenienceRecoveryRequest Request;
	Request.RequestId = FGuid::NewGuid();
	Request.MatchId = ExpectedState.MatchId;
	Request.SessionId = ExpectedState.SessionId;
	Request.GameplayGeneration = ExpectedState.GameplayGeneration;
	ServerRequestDeveloperConvenienceTeamRecovery(Request);
	return Request.RequestId;
}

void AFirstPersonPlayerController::ServerRequestDeveloperConvenienceTeamRecovery_Implementation(
	FDeveloperConvenienceRecoveryRequest Request)
{
	FDeveloperConvenienceRecoveryResult Result;
	Result.RequestId = Request.RequestId;
	Result.MatchId = Request.MatchId;
	Result.SessionId = Request.SessionId;
	Result.GameplayGeneration = Request.GameplayGeneration;
	if (auto* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		Result.Result = Mode->RequestDeveloperConvenienceTeamRecovery(this, Request);
	}
	else
	{
		Result.Result = EDeveloperConvenienceRequestResult::InvalidPair;
	}
	ClientDeveloperConvenienceRecoveryResult(Result);
}

void AFirstPersonPlayerController::ClientDeveloperConvenienceRecoveryResult_Implementation(
	FDeveloperConvenienceRecoveryResult Result)
{
	// 결과 알림은 원래 문맥 그대로 전달한다. 회복으로 메뉴나 공유 옵션을 변경하지 않는다.
	OnDeveloperConvenienceRecoveryResult.Broadcast(Result);
}

bool AFirstPersonPlayerController::NotifyTutorialVolumeEntered(ATuto_EventTriggerVolume* Volume)
{
	if (!IsLocalController() || !IsValid(Volume) || Volume->GetWorld() != GetWorld()) return false;
	if (HasAuthority()) ServerNotifyTutorialVolumeEntered_Implementation(Volume);
	else ServerNotifyTutorialVolumeEntered(Volume);
	return true;
}

void AFirstPersonPlayerController::ServerNotifyTutorialVolumeEntered_Implementation(ATuto_EventTriggerVolume* Volume)
{
	const bool bAccepted = IsValid(Volume) && Volume->GetWorld() == GetWorld() && Volume->ConfirmClientEntry(this);
	if (IsLocalController())
	{
		if (IsValid(Volume)) Volume->ReceiveEntryResult(this, bAccepted);
	}
	else ClientTutorialVolumeEntryResult(Volume, bAccepted);
}

void AFirstPersonPlayerController::ClientTutorialVolumeEntryResult_Implementation(ATuto_EventTriggerVolume* Volume, bool bAccepted)
{
	if (IsLocalController() && IsValid(Volume) && Volume->GetWorld() == GetWorld())
		Volume->ReceiveEntryResult(this, bAccepted);
}

bool AFirstPersonPlayerController::RequestTutorialEvent(FGameplayTag EventTag, const FString& Source)
{
#if !UE_BUILD_SHIPPING
	if (!IsLocalController() || !EventTag.IsValid())
	{
		UE_LOG(LogOutlier, Warning, TEXT("[EventTrigger] %s could not request '%s' from %s."),
			*Source, *EventTag.ToString(), *GetName());
		return false;
	}
	if (HasAuthority()) ServerRequestTutorialEvent_Implementation(EventTag);
	else ServerRequestTutorialEvent(EventTag);
	OUTLIER_LOG(Core, LogOutlier, Log, TEXT("[EventTrigger] %s sent '%s' from %s."), *Source, *EventTag.ToString(), *GetName());
	return true;
#else
	return false;
#endif
}

void AFirstPersonPlayerController::ServerRequestTutorialEvent_Implementation(FGameplayTag EventTag)
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority() || !EventTag.IsValid()) return;
	const UOutlierEventSettings* Settings = GetDefault<UOutlierEventSettings>();
	bool bKnownEvent = false;
	for (UOutlierEventDataAsset* Asset : {Settings->ShooterDataAsset.LoadSynchronous(), Settings->PartnerDataAsset.LoadSynchronous()})
	{
		UDataTable* Table = Asset ? Asset->EventTable.LoadSynchronous() : nullptr;
		if (!Table || Table->GetRowStruct() != FOutlierEventDataRow::StaticStruct()) continue;
		const auto* Row = Table->FindRow<FOutlierEventDataRow>(EventTag.GetTagName(), TEXT("TutorialEventPreview"), false);
		bKnownEvent |= Row && Row->EventTag == EventTag;
	}
	const bool bAccepted = bKnownEvent && ITuto_EventTriggerInterface::DispatchEventTag(GetWorld(), EventTag,
		GetPlayerState<AOutlierPlayerState>(), ETuto_EventOperation::Trigger, ETuto_EventRegion::Both, TEXT("EventTool/Console"));
	OUTLIER_LOG(Core, LogOutlier, Log, TEXT("[EventTrigger] Preview '%s' server accepted=%s"), *EventTag.ToString(), bAccepted ? TEXT("O") : TEXT("X"));
#endif
}

void AFirstPersonPlayerController::ServerDebugWorldGuide_Implementation(FName Command, FGameplayTag WidgetID, FGameplayTag NextWidgetID)
{
#if !UE_BUILD_SHIPPING
	if (!HasAuthority() || !GetWorld()) return;
	AOutlierWorldGuideManager* Manager = AOutlierWorldGuideManager::Find(GetWorld());
	if (!Manager)
	{
		UE_LOG(LogOutlier, Warning, TEXT("[WorldGuideDebug][%s] No unique WorldGuideManager on the server."), *GetWorld()->GetName());
		return;
	}
	bool bAccepted = false;
	if (Command == TEXT("show"))
	{
		FOutlierWorldGuideContext Context;
		Context.WidgetID = WidgetID;
		bAccepted = Manager->EnqueueGuide(Context);
	}
	else if (Command == TEXT("complete") || Command == TEXT("overlap") || Command == TEXT("cancel"))
	{
		if (!WidgetID.IsValid()) WidgetID = Manager->ActiveContext.WidgetID;
		if (Command == TEXT("complete")) bAccepted = Manager->CompleteWidget(WidgetID, NextWidgetID);
		else if (Command == TEXT("overlap")) bAccepted = Manager->NotifyWidgetOverlap(WidgetID);
		else bAccepted = Manager->CancelWidget(WidgetID);
	}
	else if (Command == TEXT("clear") || Command == TEXT("reset"))
	{
		Manager->ClearGuides(Command == TEXT("reset"));
		bAccepted = true;
	}
	else return;
	OUTLIER_LOG(Core, LogOutlier, Log, TEXT("[WorldGuideDebug][%s] Command=%s ID=%s Next=%s accepted=%d Active=%s Pending=%d"),
		*GetWorld()->GetName(), *Command.ToString(), *WidgetID.ToString(), *NextWidgetID.ToString(), bAccepted,
		*Manager->ActiveContext.WidgetID.ToString(), Manager->GetPendingCount());
#endif
}

namespace
{
	bool ShouldBypassSuitPresentationForTesting(const UWorld* World)
	{
#if WITH_EDITOR
		static TAutoConsoleVariable<int32> CVarSuitPresentationBypass(
			TEXT("Outlier.SuitTransition.BypassPresentation"), 0,
			TEXT("PIE only: skip the suit screen blackout and readiness check, acknowledging each phase immediately. Set 1 to skip the presentation during gameplay testing."));
		return World && World->WorldType == EWorldType::PIE
			&& CVarSuitPresentationBypass.GetValueOnGameThread() != 0;
#else
		return false;
#endif
	}

	// 실제 화면(LocalPlayer)이 있는 Controller에만 있다. 없으면 Suit 연출도 완료 응답도 만들지 않는다.
	ULocalPlayerPostProcessSubsystem* FindLocalPostProcessSubsystem(const APlayerController* Controller)
	{
		const ULocalPlayer* LocalPlayer = Controller ? Controller->GetLocalPlayer() : nullptr;
		return LocalPlayer ? LocalPlayer->GetSubsystem<ULocalPlayerPostProcessSubsystem>() : nullptr;
	}

	// 소유자에게 장착되어 보이고, 두 시점 메시가 모두 소유자 쪽에 붙어 있는지 확인한다.
	bool IsWeaponPresentedOn(const AWeaponBase* Weapon, const AActor* Owner)
	{
		const USkeletalMeshComponent* FirstPersonMesh = IsValid(Weapon) ? Weapon->GetFirstPersonWeaponMesh() : nullptr;
		const USkeletalMeshComponent* ThirdPersonMesh = IsValid(Weapon) ? Weapon->GetThirdPersonWeaponMesh() : nullptr;
		return FirstPersonMesh && ThirdPersonMesh && IsValid(Owner)
			&& Weapon->IsEquipped() && !Weapon->IsHidden()
			&& !FirstPersonMesh->bHiddenInGame && !ThirdPersonMesh->bHiddenInGame
			&& FirstPersonMesh->GetAttachmentRootActor() == Owner
			&& ThirdPersonMesh->GetAttachmentRootActor() == Owner;
	}

	constexpr float SuitPresentationPollInterval = 0.05f;
	// 이만큼(약 2초) 준비가 안 되면 어떤 조건이 막혔는지 한 번 남긴다. 그대로 두면 서버 timeout까지 화면이 덮여 있다.
	constexpr int32 SuitPresentationStallLogPolls = 40;
	// 취소/Pawn 교체로 남은 암전을 걷어내는 시간. 0 ↔ 1 전체 기준이라 남은 만큼만 걸린다.
	constexpr float ElevatorCleanupRevealDuration = 0.25f;

	void ResolvePairCharactersForController(
		AFirstPersonPlayerController* Controller,
		AShooterCharacter*& OutShooterCharacter,
		APartnerCharacter*& OutPartnerCharacter)
	{
		OutShooterCharacter = nullptr;
		OutPartnerCharacter = nullptr;

		AOutlierPlayerState* RequestingPlayerState = Controller
			? Controller->GetPlayerState<AOutlierPlayerState>()
			: nullptr;
		if (!Controller || !RequestingPlayerState)
		{
			return;
		}

		OutShooterCharacter = RequestingPlayerState->GetShooterCharacter();
		OutPartnerCharacter = RequestingPlayerState->GetPartnerCharacter();

		if (!OutShooterCharacter)
		{
			OutShooterCharacter = Cast<AShooterCharacter>(Controller->GetPawn());
		}

		if (!OutPartnerCharacter)
		{
			OutPartnerCharacter = Cast<APartnerCharacter>(Controller->GetPawn());
		}

		if (OutShooterCharacter && OutPartnerCharacter)
		{
			return;
		}

		const int32 PairId = RequestingPlayerState->GetPairId();
		const AGameStateBase* GameState = Controller->GetWorld()
			? Controller->GetWorld()->GetGameState()
			: nullptr;
		if (!GameState || PairId == INDEX_NONE)
		{
			return;
		}

		for (APlayerState* RawPlayerState : GameState->PlayerArray)
		{
			const AOutlierPlayerState* CandidatePlayerState =
				Cast<AOutlierPlayerState>(RawPlayerState);
			if (!CandidatePlayerState || CandidatePlayerState->GetPairId() != PairId)
			{
				continue;
			}

			if (!OutShooterCharacter)
			{
				OutShooterCharacter = CandidatePlayerState->GetShooterCharacter();
			}

			if (!OutPartnerCharacter)
			{
				OutPartnerCharacter = CandidatePlayerState->GetPartnerCharacter();
			}

			if (OutShooterCharacter && OutPartnerCharacter)
			{
				return;
			}
		}
	}

	void PushUILayerToController(
		AFirstPersonPlayerController* Controller,
		const FUILayerPushRequest& Request)
	{
		if (!Controller)
		{
			return;
		}

		if (Controller->IsLocalController())
		{
			Controller->ClientPushUILayer_Implementation(Request);
			return;
		}

		Controller->ClientPushUILayer(Request);
	}

	void PopInGameSettingLayerFromController(
		AFirstPersonPlayerController* Controller,
		UObject* RequestOwner)
	{
		if (!Controller)
		{
			return;
		}

		if (Controller->IsLocalController())
		{
			Controller->ClientPopInGameSettingLayer_Implementation(RequestOwner);
			return;
		}

		Controller->ClientPopInGameSettingLayer(RequestOwner);
	}
}

AFirstPersonPlayerController::AFirstPersonPlayerController()
	: LocalSuitTransitionPhase(ESuitTransitionPhase::Idle)
{
	// set the player camera manager
	PlayerCameraManagerClass = AFirstPersonPlayerCameraManager::StaticClass();
}

void AFirstPersonPlayerController::ServerRequestRelevantAudioAtLocation_Implementation(
	const FOutlierAudioPlayRequest& Request)
{
	UOutlierAudioSubsystem* AudioSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>()
		: nullptr;
	if (AudioSubsystem)
	{
		AudioSubsystem->HandleServerRelevantAtLocationRequest(this, Request);
	}
}

void AFirstPersonPlayerController::ClientPlayResolvedAudio_Implementation(
	const FOutlierResolvedAudioPlay& ResolvedPlay)
{
	if (!IsLocalController())
	{
		return;
	}

	UOutlierAudioSubsystem* AudioSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>()
		: nullptr;
	if (AudioSubsystem)
	{
		AudioSubsystem->PlayResolvedAudioLocally(ResolvedPlay);
	}
}

void AFirstPersonPlayerController::ClientStopResolvedAudio_Implementation(
	int32 AudioInstanceId)
{
	if (!IsLocalController())
	{
		return;
	}

	UOutlierAudioSubsystem* AudioSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>()
		: nullptr;
	if (AudioSubsystem)
	{
		AudioSubsystem->StopLoopAudioLocally(AudioInstanceId);
	}
}

void AFirstPersonPlayerController::ClientPushUILayer_Implementation(
	const FUILayerPushRequest& Request)
{
	if (!IsLocalController())
	{
		return;
	}

	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr;
	if (!LayerSubsystem)
	{
		return;
	}

	if (!LayerSubsystem->PushWidget(Request).IsValid())
	{
		return;
	}

	if (UUILayerKeyHintWidget* KeyHint = Cast<UUILayerKeyHintWidget>(
		LayerSubsystem->FindWidgetByOwnerAndClass(Request.RequestOwner, Request.WidgetClass)))
	{
		KeyHint->SetVisibility(ESlateVisibility::HitTestInvisible);
		return;
	}

	UInGameSettingWidget* InGameSetting = Cast<UInGameSettingWidget>(
		LayerSubsystem->FindWidgetByOwnerAndClass(Request.RequestOwner, Request.WidgetClass));
	if (!InGameSetting || !InGameSetting->GetKeyHintWidgetClass())
	{
		return;
	}

	// 메뉴와 힌트는 같은 소유자로 묶어 ClientPopInGameSettingLayer에서 함께 닫는다.
	FUILayerPushRequest HintRequest;
	HintRequest.WidgetClass = InGameSetting->GetKeyHintWidgetClass();
	HintRequest.LayerTag = UILayerTags::Modal();
	HintRequest.InputModeTag = Request.InputModeTag;
	HintRequest.RequestOwner = Request.RequestOwner;
	HintRequest.FocusTarget = EUILayerFocusTarget::None;
	HintRequest.bShowCursor = Request.bShowCursor;
	HintRequest.bReceivesInput = false;
	if (LayerSubsystem->PushWidget(HintRequest).IsValid())
	{
		if (UUserWidget* Hint = LayerSubsystem->FindWidgetByOwnerAndClass(
			Request.RequestOwner, HintRequest.WidgetClass))
		{
			Hint->SetVisibility(ESlateVisibility::HitTestInvisible);
		}
	}
}

void AFirstPersonPlayerController::ShowGameOverPendingFromServer(
	const FGameOverPendingRequest& Request,
	bool bIsRequester)
{
	if (IsLocalController())
	{
		ClientShowGameOverPending_Implementation(Request, bIsRequester);
	}
	else
	{
		ClientShowGameOverPending(Request, bIsRequester);
	}
}

void AFirstPersonPlayerController::CloseGameOverPendingFromServer()
{
	if (IsLocalController())
	{
		ClientCloseGameOverPending_Implementation();
	}
	else
	{
		ClientCloseGameOverPending();
	}
}

bool AFirstPersonPlayerController::HasGameOverPendingWidgetClass() const
{
	const UGameOverWidget* GameOverDefault = GameOverWidgetClass
		? GameOverWidgetClass->GetDefaultObject<UGameOverWidget>()
		: nullptr;
	return GameOverDefault && GameOverDefault->GetGameOverPendingWidgetClass() != nullptr;
}

void AFirstPersonPlayerController::ClientShowGameOverPending_Implementation(
	const FGameOverPendingRequest& Request,
	bool bIsRequester)
{
	if (!GameOverRoundId.IsValid() || Request.RoundId != GameOverRoundId)
	{
		return;
	}
	if (!IsLocalController())
	{
		return;
	}
	if (UGameOverWidget* GameOver = FindGameOverWidget())
	{
		if (!GameOver->ShowPendingRequest(Request, bIsRequester))
		{
			ServerNotifyGameOverPendingUnavailable(Request.RoundId, Request.ProposalId);
		}
		return;
	}
	// 이미 준비 완료한 화면이 사라졌다면 재생성 콜백을 기다리지 않고 현재 제안을 취소한다.
	if (bGameOverReadySent)
	{
		ServerNotifyGameOverPendingUnavailable(Request.RoundId, Request.ProposalId);
		return;
	}
	// 화면 준비 전 요청은 기존 생성 경로가 처리할 수 있도록 보관한다.
	QueuedGameOverPendingRequest = Request;
	bQueuedGameOverPendingRequester = bIsRequester;
	bHasQueuedGameOverPendingRequest = true;
}

void AFirstPersonPlayerController::ClientCloseGameOverPending_Implementation()
{
	bHasQueuedGameOverPendingRequest = false;
	if (UGameOverWidget* GameOver = FindGameOverWidget())
	{
		GameOver->ClosePendingRequest();
	}
}

void AFirstPersonPlayerController::BeginGameOverRespawnTransition_Implementation()
{
	StopClientGameOverStreaming();
	ReleaseGameOverStreamingSources(GameOverStreamingSourceRound);
	GameOverRoundId.Invalidate();
	bGameOverReadySent = false;
	bHasQueuedGameOverPendingRequest = false;
	if (ULocalPlayerPostProcessSubsystem* PPSubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>()
		: nullptr)
	{
		PPSubsystem->OnDeathBlackNoiseStarted.RemoveAll(this);
		PPSubsystem->StartGameOverBlackout();
	}
}

void AFirstPersonPlayerController::ClientBeginCheckpointRestartTransition_Implementation()
{
	// GameOver와 달리 HUD가 켜진 상태라 사망 사유로 직접 접는다.
	// 암막과 HUD는 리로드된 새 Pawn을 잡을 때 기존 사망 연출 해제 경로가 함께 되돌린다.
	CollapseMainWidgetForDeath();
	if (ULocalPlayerPostProcessSubsystem* PPSubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>()
		: nullptr)
	{
		PPSubsystem->StartGameOverBlackout();
	}
}

void AFirstPersonPlayerController::ClientRestoreGameOverSelection_Implementation(
	const FGuid& RoundId, const FGuid& StreamingScopeId)
{
	if (!IsLocalController() || !RoundId.IsValid())
	{
		return;
	}
	// 전환 시작 때 닫힌 UI만 복구한다. 이미 끝난 사망 연출은 다시 시작하지 않는다.
	GameOverRoundId = RoundId;
	bGameOverReadySent = false;
	bHasQueuedGameOverPendingRequest = false;
	StartClientGameOverStreaming(RoundId, StreamingScopeId);
	PushGameOverWidget();
}

void AFirstPersonPlayerController::FreezeGameOverStreamingSources(const FGuid& RoundId)
{
	if (GameOverStreamingSourceRound == RoundId)
	{
		return;
	}
	// 기존 볼륨 요청의 비동기 처리는 유지하고, 사망 시점부터 카메라로 요청을 다시 계산하지 않는다.
	if (!GameOverStreamingSourceRound.IsValid())
	{
		bGameOverWasUsingStreamingVolumes = bIsUsingStreamingVolumes;
		bIsUsingStreamingVolumes = false;
	}
	GameOverStreamingSourceRound = RoundId;
	GameOverStreamingSources.Reset();
	Super::GetStreamingSourcesInternal(GameOverStreamingSources);
	// 사망 카메라가 먼저 바뀐 경우에도 유지 중인 게임플레이 Pawn을 기준으로 셀을 요청한다.
	if (const APawn* GameplayPawn = GetPawn(); GameplayPawn && GetViewTarget() != GameplayPawn)
	{
		for (FWorldPartitionStreamingSource& Source : GameOverStreamingSources)
		{
			GameplayPawn->GetActorEyesViewPoint(Source.Location, Source.Rotation);
		}
	}
}

void AFirstPersonPlayerController::ReleaseGameOverStreamingSources(const FGuid& RoundId)
{
	if (GameOverStreamingSourceRound == RoundId)
	{
		if (GameOverStreamingSourceRound.IsValid())
		{
			bIsUsingStreamingVolumes = bGameOverWasUsingStreamingVolumes;
		}
		GameOverStreamingSourceRound.Invalidate();
		GameOverStreamingSources.Reset();
	}
}

bool AFirstPersonPlayerController::GetStreamingSourcesInternal(
	TArray<FWorldPartitionStreamingSource>& OutStreamingSources) const
{
	if (GameOverStreamingSourceRound.IsValid())
	{
		OutStreamingSources.Append(GameOverStreamingSources);
		return !GameOverStreamingSources.IsEmpty();
	}
	return Super::GetStreamingSourcesInternal(OutStreamingSources);
}

void AFirstPersonPlayerController::StartClientGameOverStreaming(const FGuid& RoundId, const FGuid& ScopeId)
{
	StopClientGameOverStreaming();
	if (!ScopeId.IsValid())
	{
		return;
	}
	if (!HasAuthority() && !GameOverStreamingSourceRound.IsValid() && GetWorld())
	{
		GetWorld()->ProcessLevelStreamingVolumes();
	}
	FreezeGameOverStreamingSources(RoundId);
	GameOverClientStreamingScopeId = ScopeId;
	GameOverClientStreaming = {};
	GameOverLastReportedGeneration.Reset();
	GameOverNextStreamingDiagnosticTime = 0.0;
	bGameOverStreamingReportedReady = false;
	bGameOverStreamingReportedFailure = false;
	GameOverClientStreamingTicker = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &AFirstPersonPlayerController::TickClientGameOverStreaming));
}

void AFirstPersonPlayerController::ClientRefreshGameOverStreaming_Implementation(const FGuid& RoundId, const FGuid& ScopeId)
{
	if (RoundId == GameOverRoundId && ScopeId != GameOverClientStreamingScopeId)
	{
		StartClientGameOverStreaming(RoundId, ScopeId);
	}
}

void AFirstPersonPlayerController::StopClientGameOverStreaming()
{
	if (GameOverClientStreamingTicker.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(GameOverClientStreamingTicker);
		GameOverClientStreamingTicker.Reset();
	}
}

void AFirstPersonPlayerController::ClientStopGameOverStreaming_Implementation(const FGuid& RoundId, bool bKeepSources)
{
	if (RoundId != GameOverStreamingSourceRound)
	{
		return;
	}
	StopClientGameOverStreaming();
	if (!bKeepSources)
	{
		ReleaseGameOverStreamingSources(RoundId);
	}
}

bool AFirstPersonPlayerController::TickClientGameOverStreaming(float DeltaTime)
{
	const UOutlierArenaSubsystem* Arena = GetWorld() ? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!Arena || !GameOverRoundId.IsValid() || GameOverRoundId != GameOverStreamingSourceRound)
	{
		GameOverClientStreamingTicker.Reset();
		return false;
	}

	const uint32 Generation = Arena->GetGameplayGeneration();
	const FGameOverStreamingStatus Status = Arena->GetGameOverStreamingStatus(GameOverStreamingSources);
	const bool bReady = GameOverClientStreaming.Observe(Generation, Status, GFrameCounter);
	const double Now = FPlatformTime::Seconds();
	// 같은 컨트롤러의 Reliable RPC로 준비와 철회를 순서대로 전달한다. 미완료 목록은 낮은 빈도로 갱신한다.
	if (!GameOverLastReportedGeneration.IsSet() || GameOverLastReportedGeneration.GetValue() != Generation
		|| bReady != bGameOverStreamingReportedReady || Status.bFailed != bGameOverStreamingReportedFailure
		|| (!bReady && Now >= GameOverNextStreamingDiagnosticTime))
	{
		GameOverLastReportedGeneration = Generation;
		bGameOverStreamingReportedReady = bReady;
		bGameOverStreamingReportedFailure = Status.bFailed;
		GameOverNextStreamingDiagnosticTime = Now + 2.0;
		const FString Pending = !bReady && Status.PendingContent.IsEmpty()
			? TEXT("waiting for three stable frames") : FString::Join(Status.PendingContent, TEXT(", "));
		ServerNotifyGameOverStreaming(GameOverRoundId, GameOverClientStreamingScopeId,
			Generation, bReady, Status.bFailed, Pending.Left(1024));
	}
	return GameOverClientStreamingTicker.IsValid();
}

void AFirstPersonPlayerController::RequestOpenInGameSetting()
{
	if (!IsLocalController())
	{
		return;
	}

	ServerOpenInGameSetting();
}

void AFirstPersonPlayerController::RequestCloseInGameSetting()
{
	if (!IsLocalController())
	{
		return;
	}

	ServerCloseInGameSetting();
}

void AFirstPersonPlayerController::RequestLeaveGame(bool bQuitAfterLeave)
{
	if (!IsLocalController() || bExplicitLeaveRequested)
	{
		return;
	}

	// 앱 종료는 서버 확인과 복귀 Travel이 끝난 뒤 GameInstance에서 실행한다.
	bExplicitLeaveRequested = true;
	OnExplicitLeaveStateChanged.Broadcast();
	ServerRequestLeaveGame(bQuitAfterLeave);
}

void AFirstPersonPlayerController::ConfirmExplicitLeaveFromServer(
	bool bAccepted, bool bQuitAfterLeave)
{
	if (IsLocalController())
	{
		ClientConfirmExplicitLeave_Implementation(bAccepted, bQuitAfterLeave);
	}
	else
	{
		ClientConfirmExplicitLeave(bAccepted, bQuitAfterLeave);
	}
}

void AFirstPersonPlayerController::ClientConfirmExplicitLeave_Implementation(
	bool bAccepted, bool bQuitAfterLeave)
{
	bExplicitLeaveRequested = bAccepted;
	if (bAccepted)
	{
		if (UOutlierGameInstance* OutlierGameInstance =
			Cast<UOutlierGameInstance>(GetGameInstance()))
		{
			if (bQuitAfterLeave)
			{
				OutlierGameInstance->RequestQuitAfterExplicitLeave();
			}
			else
			{
				OutlierGameInstance->PrepareForExplicitLeave();
			}
		}
	}
	OnExplicitLeaveStateChanged.Broadcast();
}

void AFirstPersonPlayerController::RequestGameOverPendingChoice(
	const FGameOverPendingRequest& Request)
{
	if (IsLocalController())
	{
		if (!GameOverRoundId.IsValid())
		{
			return;
		}
		FGameOverPendingRequest CurrentRequest = Request;
		CurrentRequest.RoundId = GameOverRoundId;
		CurrentRequest.ProposalId.Invalidate();
		ServerRequestGameOverPendingChoice(CurrentRequest);
	}
}

void AFirstPersonPlayerController::RequestGameOverPendingResponse(
	const FGameOverPendingRequest& Request, bool bApprove)
{
	if (IsLocalController())
	{
		if (Request.RoundId == GameOverRoundId && Request.ProposalId.IsValid())
		{
			ServerRespondGameOverPending(Request.RoundId, Request.ProposalId, bApprove);
		}
	}
}

void AFirstPersonPlayerController::RequestCheckpointRestart()
{
	// 로컬 플래그는 UI 요청을 거르는 용도다. 실제 요청 권한과 리로드 상태는 서버 GameMode가 다시 판정한다.
	if (!IsLocalController() || !bCanRequestCheckpointRestart)
	{
		return;
	}

	ServerRequestCheckpointRestart();
}

void AFirstPersonPlayerController::RequestCheckpointRestartResponse(bool bApprove)
{
	if (!IsLocalController()
		|| CheckpointRestartVoteView != EOutlierCheckpointRestartVoteView::ResponderPrompt)
	{
		return;
	}

	ServerRespondCheckpointRestart(bApprove);
}

void AFirstPersonPlayerController::RequestCancelCheckpointRestart()
{
	if (!IsLocalController()
		|| CheckpointRestartVoteView != EOutlierCheckpointRestartVoteView::RequesterWaiting)
	{
		return;
	}

	ServerCancelCheckpointRestart();
}

void AFirstPersonPlayerController::ClientConfigureCheckpointRestart_Implementation(
	bool bCanRequest)
{
	bCanRequestCheckpointRestart = bCanRequest;
	OnCheckpointRestartVoteViewChanged.Broadcast(CheckpointRestartVoteView);
}

void AFirstPersonPlayerController::ClientSetCheckpointRestartVoteView_Implementation(
	EOutlierCheckpointRestartVoteView VoteView)
{
	CheckpointRestartVoteView = VoteView;
	OnCheckpointRestartVoteViewChanged.Broadcast(CheckpointRestartVoteView);
}

FGuid AFirstPersonPlayerController::RequestDeveloperConvenienceReturnToTitle(
	const FDeveloperConvenienceSnapshot& ExpectedState)
{
	if (!IsLocalController())
	{
		return FGuid();
	}
	FDeveloperConvenienceTitleRequest Request;
	Request.RequestId = FGuid::NewGuid();
	Request.MatchId = ExpectedState.MatchId;
	Request.SessionId = ExpectedState.SessionId;
	Request.GameplayGeneration = ExpectedState.GameplayGeneration;
	ServerRequestDeveloperConvenienceReturnToTitle(Request);
	return Request.RequestId;
}

void AFirstPersonPlayerController::ServerRequestDeveloperConvenienceReturnToTitle_Implementation(
	FDeveloperConvenienceTitleRequest Request)
{
	FDeveloperConvenienceTitleResult Result;
	Result.RequestId = Request.RequestId;
	Result.MatchId = Request.MatchId;
	Result.SessionId = Request.SessionId;
	Result.GameplayGeneration = Request.GameplayGeneration;
	if (auto* Mode = GetWorld()->GetAuthGameMode<AOutlierGameMode>())
	{
		Result.Result = Mode->RequestDeveloperConvenienceReturnToTitle(this, Request);
	}
	ClientDeveloperConvenienceTitleResult(Result);
}

void AFirstPersonPlayerController::ClientDeveloperConvenienceTitleResult_Implementation(
	FDeveloperConvenienceTitleResult Result)
{
	OnDeveloperConvenienceTitleResult.Broadcast(Result);
}

void AFirstPersonPlayerController::ClientPrepareForTitleReturn_Implementation(bool bWaitForServerTravel)
{
	if (bClientTitleReturnPrepared)
	{
		return;
	}
	bClientTitleReturnPrepared = true;
	ClientPrepareForArenaExit_Implementation();
	if (auto* Instance = Cast<UOutlierGameInstance>(GetGameInstance()))
	{
		Instance->PrepareForTitleReturn(bWaitForServerTravel);
	}
}

void AFirstPersonPlayerController::ClientPrepareForArenaExit_Implementation()
{
	EndPresetTransition(PresetTransitionRequestId);
	PresetTransitionGeneration = 0;
	ClearDeveloperConveniencePresentation();
	ClearPendingPresetUpgradeUI();
	bClientArenaExitPrepared = true;
	SetInitialCheckpointRestoreBlackout(false);
	if (auto* Cinematic = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
	{
		Cinematic->ClearLevelCinematics();
	}
	ClearClientArenaContentWait();
	ClearClientGameplayReloadWatchdog();
	ResetClientArenaPlacement();
	bClientReloadBootstrapPending = false;
	bClientGameplayLoadAuthorized = false;
	bClientArenaReadyReported = false;
	PendingArenaReconnectRequestId = 0;
	if (UOutlierArenaSubsystem* Arena = GetWorld() ? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		Arena->OnArenaShown.RemoveAll(this);
		Arena->OnArenaGameplayUnloaded.RemoveAll(this);
		ClearClientArenaGameplayReadyBinding(*Arena);
	}
	ClearLocalElevatorFade();
	ClearLocalSuitTransition();
	bReleaseDeathTransitionOnPossess = false;
	RemoveCameraBlackoutReason(ECameraBlackoutReason::LevelLoad);
	RemoveCameraBlackoutReason(ECameraBlackoutReason::GameOver);
	if (ULocalPlayerPostProcessSubsystem* PP = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>() : nullptr)
	{
		PP->OnDeathBlackNoiseStarted.RemoveAll(this);
		PP->ResetAllPostProcess();
	}
	if (UOutlierGameInstance* OutlierGameInstance =
		Cast<UOutlierGameInstance>(GetGameInstance()))
	{
		OutlierGameInstance->PrepareForExplicitLeave();
	}
}

void AFirstPersonPlayerController::ClientArenaRecoveryFailed_Implementation(
	bool bReturnToLobby, const FString& Reason)
{
	if (bClientGameplayReloadFailed) return;
	bClientGameplayReloadFailed = true;
	UE_LOG(LogTemp, Error, TEXT("[ArenaRecovery][Client] %s"), *Reason);
	if (UOutlierGameInstance* GI = Cast<UOutlierGameInstance>(GetGameInstance()))
	{
		// 기존 UI가 없더라도 복귀는 진행한다. 표시 가능한 로비/타이틀에서 사유를 안내한다.
		GI->SetArenaRecoveryFailureReason(Reason);
	}
	ClientPrepareForArenaExit_Implementation();
	if (UOutlierGameInstance* GI = Cast<UOutlierGameInstance>(GetGameInstance()))
	{
		GI->ReturnAfterArenaRecoveryFailure(bReturnToLobby);
	}
}

void AFirstPersonPlayerController::ClientConfigureListenReconnect_Implementation(FGuid ReconnectToken)
{
	if (UOutlierGameInstance* GameInstance = Cast<UOutlierGameInstance>(GetGameInstance()))
	{
		GameInstance->NotifyListenReconnectToken(ReconnectToken);
	}
}

void AFirstPersonPlayerController::ConfigureCheckpointRestartFromServer(bool bCanRequest)
{
	// Listen Host는 같은 프로세스의 로컬 UI를 즉시 갱신하고, 원격 플레이어만 Client RPC로 전달한다.
	if (IsLocalController())
	{
		ClientConfigureCheckpointRestart_Implementation(bCanRequest);
		return;
	}

	ClientConfigureCheckpointRestart(bCanRequest);
}

void AFirstPersonPlayerController::SetCheckpointRestartVoteViewFromServer(
	EOutlierCheckpointRestartVoteView VoteView)
{
	if (IsLocalController())
	{
		ClientSetCheckpointRestartVoteView_Implementation(VoteView);
		return;
	}

	ClientSetCheckpointRestartVoteView(VoteView);
}

void AFirstPersonPlayerController::CloseCheckpointRestartVoteUIFromServer(
	UObject* RequestOwner)
{
	PopInGameSettingLayerFromController(this, RequestOwner);
}

void AFirstPersonPlayerController::ClientPopInGameSettingLayer_Implementation(
	UObject* RequestOwner)
{
	if (!IsLocalController())
	{
		return;
	}

	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr;
	if (LayerSubsystem)
	{
		LayerSubsystem->PopLayersByOwner(RequestOwner);
	}
}

void AFirstPersonPlayerController::Client_ShowPresetSelect_Implementation(
	const FGuid& RoundId, const FGuid& StreamingScopeId, bool bImmediateSelections)
{
	if (IsEndingPresentationActive()) return;
	if (!IsLocalController() || !RoundId.IsValid() || GameOverRoundId == RoundId)
	{
		return;
	}

	GameOverRoundId = RoundId;
	bGameOverReadySent = false;
	bGameOverImmediateSelections = bImmediateSelections;
	StartClientGameOverStreaming(RoundId, StreamingScopeId);
	CollapseMainWidgetForDeath();

	// 사망 연출을 먼저 돌리고, Black 패스의 Noise 텍스처가 나타나는 순간 위젯을 띄운다.
	// 연출을 못 돌리는 환경이면 기다리지 않고 바로 띄운다.
	if (ULocalPlayerPostProcessSubsystem* PPSubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>()
		: nullptr)
	{
		PPSubsystem->OnDeathBlackNoiseStarted.RemoveAll(this);
		PPSubsystem->OnDeathBlackNoiseStarted.AddUObject(
			this,
			&AFirstPersonPlayerController::HandleDeathBlackNoiseStarted);

		if (PPSubsystem->StartDeathTransition())
		{
			return;
		}

		PPSubsystem->OnDeathBlackNoiseStarted.RemoveAll(this);
	}

	PushGameOverWidget();
}

void AFirstPersonPlayerController::HandleDeathBlackNoiseStarted()
{
	if (ULocalPlayerPostProcessSubsystem* PPSubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>()
		: nullptr)
	{
		PPSubsystem->OnDeathBlackNoiseStarted.RemoveAll(this);
	}

	PushGameOverWidget();
}

void AFirstPersonPlayerController::PushGameOverWidget()
{
	if (IsEndingPresentationActive()) return;
	if (!IsLocalController() || !GameOverRoundId.IsValid() || bGameOverReadySent)
	{
		return;
	}

	if (!GameOverWidgetClass)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[GameOver] GameOverWidgetClass is not set on %s"),
			*GetNameSafe(GetClass()));
		NotifyGameOverUIUnavailable();
		return;
	}

	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr;
	if (!LayerSubsystem)
	{
		NotifyGameOverUIUnavailable();
		return;
	}

	// Discard gameplay playback before widget construction can play its own UI audio.
	if (UOutlierAudioSubsystem* Audio = GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>())
	{
		Audio->StopAllLocalAudio();
	}

	FUILayerPushRequest Request;
	Request.WidgetClass = GameOverWidgetClass;
	Request.LayerTag = UILayerTags::Gameplay();
	Request.InputModeTag = FirstPersonInputModeTags::UI();
	// 페어 합의가 성립하면 서버가 이 PlayerState를 소유자로 레이어를 닫는다.
	Request.RequestOwner = PlayerState;
	Request.FocusTarget = EUILayerFocusTarget::Widget;
	Request.bShowCursor = true;
	Request.bReceivesInput = true;

	if (!LayerSubsystem->PushWidget(Request).IsValid())
	{
		NotifyGameOverUIUnavailable();
		return;
	}
	if (UGameOverWidget* GameOver = FindGameOverWidget())
	{
		GameOver->SetImmediateSelectionMode(bGameOverImmediateSelections);
		if (const TSubclassOf<UUILayerKeyHintWidget> HintClass = GameOver->GetKeyHintWidgetClass())
		{
			FUILayerPushRequest HintRequest;
			HintRequest.WidgetClass = HintClass;
			HintRequest.LayerTag = UILayerTags::Modal();
			HintRequest.InputModeTag = FirstPersonInputModeTags::UI();
			HintRequest.RequestOwner = PlayerState;
			HintRequest.FocusTarget = EUILayerFocusTarget::None;
			HintRequest.bShowCursor = true;
			HintRequest.bReceivesInput = false;
			if (LayerSubsystem->PushWidget(HintRequest).IsValid())
			{
				if (UUserWidget* Hint = LayerSubsystem->FindWidgetByOwnerAndClass(PlayerState, HintClass))
				{
					Hint->SetVisibility(ESlateVisibility::HitTestInvisible);
				}
			}
		}
	}
	if (bHasQueuedGameOverPendingRequest)
	{
		if (UGameOverWidget* GameOver = FindGameOverWidget())
		{
			if (GameOver->ShowPendingRequest(
				QueuedGameOverPendingRequest,
				bQueuedGameOverPendingRequester))
			{
				bHasQueuedGameOverPendingRequest = false;
			}
			else
			{
				// 현재 제안만 취소하게 한다. 원본 GameOver의 준비 통보는 아래에서 그대로 진행한다.
				bHasQueuedGameOverPendingRequest = false;
				ServerNotifyGameOverPendingUnavailable(
					QueuedGameOverPendingRequest.RoundId, QueuedGameOverPendingRequest.ProposalId);
			}
		}
	}

	// 연출 콜백만으로 준비를 알리지 않는다. 실제 위젯 생성과 입력 설정이 끝난 뒤 한 번 통보한다.
	if (FindGameOverWidget())
	{
		// 위젯은 Camera Fade 영향을 받지 않으므로 뒤의 월드(분리된 Pawn 등)만 가린다.
		AddCameraBlackoutReason(ECameraBlackoutReason::GameOver);
		bGameOverReadySent = true;
		ServerNotifyGameOverReady(GameOverRoundId);
	}
	else
	{
		NotifyGameOverUIUnavailable();
	}
}

void AFirstPersonPlayerController::NotifyGameOverUIUnavailable()
{
	const FGuid RoundId = GameOverRoundId;
	StopClientGameOverStreaming();
	ReleaseGameOverStreamingSources(GameOverStreamingSourceRound);
	GameOverRoundId.Invalidate();
	if (RoundId.IsValid())
	{
		ServerNotifyGameOverUnavailable(RoundId);
	}
}

void AFirstPersonPlayerController::ServerNotifyGameOverStreaming_Implementation(const FGuid& RoundId,
	const FGuid& ScopeId, uint32 Generation, bool bReady, bool bFailed, const FString& PendingContent)
{
	if (AOutlierGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GM->OnClientGameOverStreaming(this, RoundId, ScopeId, Generation, bReady, bFailed, PendingContent);
	}
}

void AFirstPersonPlayerController::ServerNotifyGameOverUnavailable_Implementation(const FGuid& RoundId)
{
	if (AOutlierGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GM->OnClientGameOverUnavailable(this, RoundId);
	}
}

void AFirstPersonPlayerController::ServerNotifyGameOverReady_Implementation(const FGuid& RoundId)
{
	if (AOutlierGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GM->OnClientGameOverReady(this, RoundId);
	}
}

void AFirstPersonPlayerController::ServerNotifyGameOverPendingUnavailable_Implementation(
	const FGuid& RoundId, const FGuid& ProposalId)
{
	if (AOutlierGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GM->OnClientGameOverPendingUnavailable(this, RoundId, ProposalId);
	}
}

UGameOverWidget* AFirstPersonPlayerController::FindGameOverWidget() const
{
	ULocalPlayerUILayerSubsystem* LayerSubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr;
	return LayerSubsystem
		? Cast<UGameOverWidget>(LayerSubsystem->FindWidgetByOwnerAndClass(
			PlayerState, GameOverWidgetClass))
		: nullptr;
}

void AFirstPersonPlayerController::ServerRequestGameOverPendingChoice_Implementation(
	const FGameOverPendingRequest& Request)
{
	if (AOutlierGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GM->RequestGameOverPendingChoice(this, Request);
	}
}

void AFirstPersonPlayerController::ServerRespondGameOverPending_Implementation(
	const FGuid& RoundId, const FGuid& ProposalId, bool bApprove)
{
	if (AOutlierGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GM->RespondGameOverPending(this, RoundId, ProposalId, bApprove);
	}
}

uint32 AFirstPersonPlayerController::AllocateUpgradeRequestId()
{
	if (++LastUpgradeRequestId == 0)
	{
		++LastUpgradeRequestId;
	}
	return LastUpgradeRequestId;
}

void AFirstPersonPlayerController::ServerTryActivateUpgradeNode_Implementation(
	AActor* UpgradeOwner, FName NodeIdOrRowName, UOutlierUpgradeSetData* UpgradeSetData, uint32 RequestId)
{
	const bool bSucceeded = RequestId != 0 && TryActivateUpgradeNodeForRequest(UpgradeOwner, NodeIdOrRowName, UpgradeSetData);
	OutlierAudioFeedback::Owner(this, bSucceeded ? TEXT("Audio.Context.UI.Ingame.Upgrade.Active") : TEXT("Audio.Context.UI.Ingame.Upgrade.Fail"), TEXT("Audio.Type.UI"));
	// 거절 경로도 반드시 응답하여 UI가 성공 여부를 추측하지 않게 한다.
	ClientUpgradePurchaseResult(RequestId, UpgradeOwner, NodeIdOrRowName, bSucceeded);
}

void AFirstPersonPlayerController::ClientUpgradePurchaseResult_Implementation(
	uint32 RequestId, AActor* UpgradeOwner, FName RowName, bool bSucceeded)
{
	OnUpgradePurchaseResult.Broadcast(RequestId, UpgradeOwner, RowName, bSucceeded);
}

bool AFirstPersonPlayerController::TryActivateUpgradeNodeForRequest(
	AActor* UpgradeOwner, FName RowName, UOutlierUpgradeSetData* UpgradeSetData)
{
	AOutlierPlayerState* OutlierPlayerState = GetPlayerState<AOutlierPlayerState>();
	if (!HasAuthority() || !IsValid(OutlierPlayerState) || !IsValid(UpgradeOwner) || RowName.IsNone())
	{
		return false;
	}

	// 클라이언트가 다른 플레이어나 다른 역할의 업그레이드 대상을 지정할 수 없게 한다.
	const EOutlierUpgradeRole UpgradeRole = OutlierPlayerState->IsShooterPlayer() ? EOutlierUpgradeRole::Shooter
		: OutlierPlayerState->IsPartnerPlayer() ? EOutlierUpgradeRole::Partner : EOutlierUpgradeRole::None;
	AActor* ExpectedOwner = UpgradeRole == EOutlierUpgradeRole::Shooter
		? static_cast<AActor*>(OutlierPlayerState->GetShooterCharacter())
		: UpgradeRole == EOutlierUpgradeRole::Partner ? static_cast<AActor*>(OutlierPlayerState->GetPartnerCharacter()) : nullptr;
	if (UpgradeOwner != ExpectedOwner)
	{
		return false;
	}

	UOutlierUpgradeComponent* UpgradeComponent = UpgradeOwner->FindComponentByClass<UOutlierUpgradeComponent>();
	if (!IsValid(UpgradeComponent))
	{
		return false;
	}
	UOutlierUpgradeSetData* ServerSetData = UpgradeComponent->GetUpgradeSetData();
	if (UpgradeSetData)
	{
		if (UpgradeSetData->UpgradeRole != UpgradeRole || (ServerSetData && ServerSetData != UpgradeSetData))
		{
			return false;
		}
		// 기존처럼 화면에서 컨텍스트를 주입하는 구성도 지원하되, 서버에 지정된 데이터는 교체하지 않는다.
		if (!ServerSetData)
		{
			UDataTable* Table = UpgradeSetData->UpgradeDataTable;
			if (!Table || Table->GetRowStruct() != FOutlierUpgradeNodeRow::StaticStruct())
			{
				return false;
			}
			const FOutlierUpgradeNodeRow* Row = Table->FindRow<FOutlierUpgradeNodeRow>(RowName, TEXT("UpgradePurchase"), false);
			if (!Row || Row->Role != UpgradeRole)
			{
				return false;
			}
			UpgradeComponent->SetUpgradeSetData(UpgradeSetData);
		}
	}
	FOutlierUpgradeNodeRow Row;
	return UpgradeComponent->GetNodeRow(RowName, Row) && Row.Role == UpgradeRole
		&& UpgradeComponent->TryActivateNodeForPlayerState(RowName, OutlierPlayerState);
}

void AFirstPersonPlayerController::ClientPlayExplosionCameraShake_Implementation(
	TSubclassOf<UCameraShakeBase> CameraShakeClass,
	float Scale,
	bool bAllowInactivePawn)
{
	if (IsEndingPresentationActive()) return;
	if (AFirstPersonPlayerCameraManager* CameraManager =
		Cast<AFirstPersonPlayerCameraManager>(PlayerCameraManager))
	{
		CameraManager->PlayExplosionCameraShake(CameraShakeClass, Scale, bAllowInactivePawn);
	}
}

bool AFirstPersonPlayerController::SetFirstPersonInputMode(FGameplayTag NewInputMode)
{
	if (IsEndingPresentationActive() && NewInputMode != FirstPersonInputModeTags::UI()) return false;
	if (!IsLocalController() || !NewInputMode.IsValid())
	{
		return false;
	}

	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	if (!LocalPlayer)
	{
		return false;
	}

	UEnhancedInputLocalPlayerSubsystem* InputSubsystem =
		LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	if (!InputSubsystem)
	{
		return false;
	}

	const FGameplayTagContainer CurrentInputMode = InputSubsystem->GetInputMode();
	if (CurrentInputMode.Num() == 1 && CurrentInputMode.HasTagExact(NewInputMode))
	{
		CurrentFirstPersonInputMode = NewInputMode;
		return true;
	}

	FGameplayTagContainer InputModeContainer;
	InputModeContainer.AddTag(NewInputMode);

	FModifyContextOptions Options;
	Options.bIgnoreAllPressedKeysUntilRelease = true;
	Options.bForceImmediately = true;

	// 모드 변경을 검증한 뒤 Pawn의 별도 입력 캐시도 비운다. 매핑 재구성만으로는 남을 수 있다.
	if (AFirstPersonCharacter* ControlledCharacter = Cast<AFirstPersonCharacter>(GetPawn()))
	{
		ControlledCharacter->ResetMovementInput();
	}
	InputSubsystem->SetInputMode(InputModeContainer, Options);
	CurrentFirstPersonInputMode = NewInputMode;
	return true;
}

bool AFirstPersonPlayerController::TryRestoreFirstPersonDefaultInputMode(FGameplayTag ExpectedInputMode)
{
	if (!IsLocalController() || !ExpectedInputMode.IsValid())
	{
		return false;
	}

	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	if (!LocalPlayer)
	{
		return false;
	}

	UEnhancedInputLocalPlayerSubsystem* InputSubsystem =
		LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	if (!InputSubsystem)
	{
		return false;
	}

	// A delayed cleanup from one ability must not replace a newer ability's input mode.
	const FGameplayTagContainer CurrentInputMode = InputSubsystem->GetInputMode();
	if (CurrentInputMode.Num() != 1 || !CurrentInputMode.HasTagExact(ExpectedInputMode))
	{
		return false;
	}

	return RestoreFirstPersonDefaultInputMode();
}

bool AFirstPersonPlayerController::RestoreFirstPersonDefaultInputMode()
{
	if (IsEndingPresentationActive()) return false;
	if (!IsLocalController())
	{
		return false;
	}

	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	if (!LocalPlayer)
	{
		return false;
	}

	UEnhancedInputLocalPlayerSubsystem* InputSubsystem =
		LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>();
	if (!InputSubsystem)
	{
		return false;
	}

	const FGameplayTagContainer& DefaultInputMode =
		GetDefault<UEnhancedInputDeveloperSettings>()->DefaultInputMode;
	if (DefaultInputMode.IsEmpty())
	{
		return false;
	}

	FModifyContextOptions Options;
	Options.bIgnoreAllPressedKeysUntilRelease = true;
	Options.bForceImmediately = true;

	if (AFirstPersonCharacter* ControlledCharacter = Cast<AFirstPersonCharacter>(GetPawn()))
	{
		ControlledCharacter->ResetMovementInput();
	}
	InputSubsystem->SetInputMode(DefaultInputMode, Options);
	CurrentFirstPersonInputMode = DefaultInputMode.First();

	SetInputMode(FInputModeGameOnly());
	bShowMouseCursor = false;
	return true;
}

FGameplayTag AFirstPersonPlayerController::GetFirstPersonInputMode() const
{
	 return CurrentFirstPersonInputMode; 
}

bool AFirstPersonPlayerController::IsFirstPersonInputMode(FGameplayTag InputMode) const
{
	return CurrentFirstPersonInputMode.MatchesTagExact(InputMode);
}

void AFirstPersonPlayerController::BeginPlay()
{
	Super::BeginPlay();
	if (IsLocalController())
		if (UOutlierAudioSubsystem* Audio = GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>())
			Audio->EnterGameplayMusic();
	// Pawn이 붙기 전에는 Controller 시점으로 스트리밍 중인 월드가 보이므로 암전한다.
	if (IsLocalController() && !GetPawn())
	{
		AddCameraBlackoutReason(ECameraBlackoutReason::LevelLoad);
	}
	if (ULocalPlayerUISubSystem* UISubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerUISubSystem>()
		: nullptr)
	{
		// LocalPlayer 서브시스템은 Controller / 월드 교체 후에도 살아남는다.
		UISubsystem->SetTransientWidgetsSuppressed(bHudHiddenForDeath
			|| HasCameraBlackoutReason(ECameraBlackoutReason::PresetTransition));
	}

	InitializeOutlierPlayerState();
}

void AFirstPersonPlayerController::AcknowledgePossession(APawn* P)
{
	Super::AcknowledgePossession(P);

	if (IsLocalController() && bClientArenaPlacementInputLocked)
	{
		if (ClientArenaPlacementPawn.Get() != P)
		{
			bClientArenaPlacementPossessionSent = false;
		}
		ClientArenaPlacementPawn = P;
		UpdateClientArenaPlacement();
	}
	else
	{
		ApplyLocalArenaPossessionPresentation(P);
	}
	ReportLoadedLevelsVisibilityToServer();
	TryNotifyArenaStartReady();
}

void AFirstPersonPlayerController::ApplyLocalArenaPossessionPresentation(APawn* P)
{
	if (IsLocalController())
	{
		// 빙의 대상이 바뀌면 "내 Pawn은 팀원 외곽선에서 제외" 판정도 달라진다.
		if (UOutlierStencilSubsystem* Stencils = GetWorld() ? GetWorld()->GetSubsystem<UOutlierStencilSubsystem>() : nullptr)
		{
			Stencils->MarkTeammatesDirty();
		}

		if (P)
		{
			if (UOutlierAudioSubsystem* Audio = GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>())
			{
				Audio->EnterGameplayMusic();
			}
		}

		// 원격 클라이언트는 새 Pawn 확인 시 기존 MainUI의 가시성을 되돌린다.
		if (bReleaseDeathTransitionOnPossess)
		{
			RestoreMainWidgetAfterDeath();
			RemoveCameraBlackoutReason(ECameraBlackoutReason::GameOver);
		}
		if (P)
		{
			if (bClientArenaReadyReported) ClearClientGameplayReloadWatchdog();
			ReleaseLevelLoadBlackoutIfNoIntroPending();
		}

		if (ULocalPlayerPostProcessSubsystem* PPSubsystem = GetLocalPlayer()
			? GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>()
			: nullptr)
		{
			// 리스폰으로 새 폰을 잡은 순간 남은 PP와 사망 연출을 즉시 초기화한다.
			if (bReleaseDeathTransitionOnPossess)
			{
				bReleaseDeathTransitionOnPossess = false;
				PPSubsystem->OnDeathBlackNoiseStarted.RemoveAll(this);
				PPSubsystem->ResetAllPostProcess();
				// 새 Pawn을 실제로 잡은 경우에만 사망 연출을 해제하고,
				// Slate/backbuffer 단계의 기본 CA를 복구한다.
				PPSubsystem->SetChromaticAberrationEnabled(true);
			}

#if UE_BUILD_SHIPPING
			// 기존 렌즈 CA는 Shipping에서만, 게임 폰을 잡은 순간부터 켠다. 끄는 건 사망 연출 시작과 EndPlay.
			// 사망 연출 중(예: 연출 도중 Partner가 적을 해킹해 Possess)에는 새 CA와 겹치지 않게 켜지 않는다.
			// 리스폰 해제는 바로 위에서 끝났으므로 그 경우엔 여기서 다시 켜진다.
			if (!PPSubsystem->IsDeathTransitionActive())
			{
				PPSubsystem->SetChromaticAberrationEnabled(true);
			}
#endif
		}
	}

}

void AFirstPersonPlayerController::ArmDeathTransitionReleaseOnPossess_Implementation()
{
	bReleaseDeathTransitionOnPossess = true;
}

void AFirstPersonPlayerController::AddCameraBlackoutReason(ECameraBlackoutReason Reason)
{
	if (!IsLocalController())
	{
		return;
	}
	CameraBlackoutReasons |= static_cast<uint8>(Reason);
	ApplyCameraBlackout();
	RefreshPairMarkerPresentation();
}

void AFirstPersonPlayerController::RemoveCameraBlackoutReason(ECameraBlackoutReason Reason)
{
	CameraBlackoutReasons &= ~static_cast<uint8>(Reason);
	ApplyCameraBlackout();
	RefreshPairMarkerPresentation();
}

void AFirstPersonPlayerController::ApplyCameraBlackout()
{
	if (!PlayerCameraManager)
	{
		return;
	}
	if (CameraBlackoutReasons != 0)
	{
		// 프리셋 전환만 전체 오디오도 차단한다. UMG는 별도의 Slate 가림이 맡는다.
		PlayerCameraManager->SetManualCameraFade(1.0f, FLinearColor::Black,
			HasCameraBlackoutReason(ECameraBlackoutReason::PresetTransition));
		bCameraBlackoutApplied = true;
	}
	else if (bCameraBlackoutApplied)
	{
		// 다른 시스템이 켠 Fade를 건드리지 않도록 직접 켠 경우에만 끈다.
		PlayerCameraManager->StopCameraFade();
		bCameraBlackoutApplied = false;
	}
}

void AFirstPersonPlayerController::RestoreCameraAfterCinematic()
{
	if (!IsLocalController()) return;
	// 시퀀스는 자체 Manual Fade를 남길 수 있다. 트랙 종료 후 지우고 다른 시스템의 암전 사유는 보존한다.
	if (PlayerCameraManager) PlayerCameraManager->StopCameraFade();
	ApplyCameraBlackout();
	if (IsValid(GetPawn())) SetViewTarget(GetPawn());
}

void AFirstPersonPlayerController::ReleaseLevelLoadBlackoutIfNoIntroPending()
{
	// 첫 Pawn은 Arena 준비 확인용이다. 저장 복원 세대의 배치 해제까지 화면을 가린다.
	if (bClientAwaitingInitialCheckpointPlacement)
	{
		return;
	}

	// 인트로 준비 RPC는 Possess보다 먼저 도착한다. 준비 중이면 시네마틱 시작 시점에 해제한다.
	UOutlierCinematicSubsystem* Cinematic = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>()
		: nullptr;
	const EOutlierCinematicState State = Cinematic ? Cinematic->GetState() : EOutlierCinematicState::Idle;
	if (State == EOutlierCinematicState::Preparing || State == EOutlierCinematicState::Prepared)
	{
		return;
	}
	RemoveCameraBlackoutReason(ECameraBlackoutReason::LevelLoad);
	// Continue 등 인트로 없이 Pawn으로 시작하는 경로도 프런트엔드의 가림을 인계받는다.
	if (Cinematic) Cinematic->EndInitialIntroBlackout();
}

void AFirstPersonPlayerController::ReportLoadedLevelsVisibilityToServer()
{
	if (!IsLocalController())
	{
		return;
	}

	// 엔진은 클라 PC가 커넥션에 묶이는 시점(UNetConnection::HandleClientPlayer)에 한 번
	// 레벨 가시성을 다시 보고한다. 그런데 그 보고는 이미 visible인 레벨만 대상이라,
	// 가시화 대기 중인 셀은 재요청되지 않는다. 게다가 엔진에는 재전송이 없어서
	// (LevelStreaming.cpp의 ClientPendingRequestIndex 대기) 보고가 한 번 유실되면
	// 그 셀은 클라 입장에서 영원히 스트리밍 미완료로 남는다.
	// Possess가 확정된 이 시점에 같은 일을 한 번 더 해서 안전하게 맞춘다.
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	TArray<FUpdateLevelVisibilityLevelInfo> LevelVisibilities;
	for (ULevelStreaming* LevelStreaming : World->GetStreamingLevels())
	{
		if (!LevelStreaming)
		{
			continue;
		}

		const ULevel* Level = LevelStreaming->GetLoadedLevel();
		if (Level && Level->bIsVisible && !Level->bClientOnlyVisible)
		{
			FUpdateLevelVisibilityLevelInfo& LevelVisibility = LevelVisibilities.Emplace_GetRef(Level, true);
			LevelVisibility.PackageName = NetworkRemapPath(LevelVisibility.PackageName, false);
		}
	}

	if (LevelVisibilities.Num() > 0)
	{
		ServerUpdateMultipleLevelsVisibility(LevelVisibilities);
	}
}

void AFirstPersonPlayerController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	// Listen controllers can BeginPlay before SwapPlayerControllers assigns their LocalPlayer.
	// Possession happens after that assignment and is the authoritative host gameplay entry.
	if (IsLocalController() && InPawn)
	{
		if (UOutlierAudioSubsystem* Audio = GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>())
		{
			Audio->EnterGameplayMusic();
		}
	}

	// 리슨 서버 호스트는 서버 Possess에서 로컬 UI를 복구한다.
	if (IsLocalController() && InPawn && !bClientArenaPlacementInputLocked)
	{
		ReleaseLevelLoadBlackoutIfNoIntroPending();
	}
	if (IsLocalController() && InPawn && bClientArenaPlacementInputLocked)
	{
		ClientArenaPlacementPawn = InPawn;
	}
	if (IsLocalController() && InPawn && bReleaseDeathTransitionOnPossess && !bClientArenaPlacementInputLocked)
	{
		RestoreMainWidgetAfterDeath();
		RemoveCameraBlackoutReason(ECameraBlackoutReason::GameOver);
		if (ULocalPlayerPostProcessSubsystem* PPSubsystem = GetLocalPlayer()
			? GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>()
			: nullptr)
		{
			bReleaseDeathTransitionOnPossess = false;
			PPSubsystem->OnDeathBlackNoiseStarted.RemoveAll(this);
			PPSubsystem->ResetAllPostProcess();
			PPSubsystem->SetChromaticAberrationEnabled(true);
		}
	}
	InitializeOutlierPlayerState();
	RegisterCurrentPawnWithPlayerState();
}

void AFirstPersonPlayerController::OnRep_PlayerState()
{
	Super::OnRep_PlayerState();

	InitializeOutlierPlayerState();
	// PlayerState 복제와 PC 연결 순서가 고정되지 않으므로 연결 시점에도 팀원 대상을 다시 찾는다.
	if (UOutlierStencilSubsystem* Stencils = GetWorld() ? GetWorld()->GetSubsystem<UOutlierStencilSubsystem>() : nullptr)
	{
		Stencils->MarkTeammatesDirty();
	}
}

void AFirstPersonPlayerController::FlushPressedKeys()
{
	// Focus loss flushes PlayerInput directly, bypassing our InputKey release handling.
	if (IsLocalController())
	{
		if (AFirstPersonCharacter* ControlledCharacter = Cast<AFirstPersonCharacter>(GetPawn()))
		{
			ControlledCharacter->ResetMovementInput();
		}
		if (auto* Cinematic = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
		{
			Cinematic->ResetCompleteHold();
		}
	}
	Super::FlushPressedKeys();
}

bool AFirstPersonPlayerController::InputKey(const FInputKeyEventArgs& Params)
{
	if (IsLocalController())
	{
		if ((Params.Event == IE_Pressed || Params.Event == IE_Repeat)
			&& HandleDeveloperConvenienceKey(Params.Key,
				IsInputKeyDown(EKeys::LeftShift) || IsInputKeyDown(EKeys::RightShift), Params.Event == IE_Repeat))
		{
			return true;
		}
		if (auto* Cinematic = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
		{
			// 스킵 홀드 키(누름/반복/해제)가 점프·위젯 확인 등으로 새지 않도록 Enhanced Input보다 먼저 처리한다.
			if (Cinematic->HandleCompleteCinematicKey(Params.Key, Params.Event))
			{
				return true;
			}
		}
	}
	return Super::InputKey(Params);
}

void AFirstPersonPlayerController::ServerDebugTogglePairInvulnerability_Implementation()
{
	const AOutlierPlayerState* Requester = GetPlayerState<AOutlierPlayerState>();
	if (!HasAuthority() || !Requester || Requester->GetPairId() == INDEX_NONE) return;

	// Shooter 상태를 단일 기준으로 사용한다. Partner가 빙의 중이거나 Pawn이 없어도 페어로 찾는다.
	AOutlierPlayerState* ShooterState = Requester->IsShooterPlayer() ? GetPlayerState<AOutlierPlayerState>() : nullptr;
	if (!ShooterState && Requester->IsPartnerPlayer())
	{
		const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr;
		if (!GameState) return;
		for (APlayerState* State : GameState->PlayerArray)
		{
			AOutlierPlayerState* Candidate = Cast<AOutlierPlayerState>(State);
			if (Candidate && Candidate->IsShooterPlayer() && Candidate->GetPairId() == Requester->GetPairId())
			{
				ShooterState = Candidate;
				break;
			}
		}
	}
	if (!ShooterState) return;
	const bool bEnabled = !ShooterState->IsDebugPairInvulnerable();
	if (!ShooterState->SetDebugPairInvulnerable(bEnabled)) return;
	ClientMessage(bEnabled ? TEXT("Shooter / Partner Invulnerability ON") : TEXT("Shooter / Partner Invulnerability OFF"));
	OUTLIER_LOG(Core, LogOutlier, Log, TEXT("[DebugInvulnerability] Pair=%d Enabled=%d RequestedBy=%s"),
		ShooterState->GetPairId(), bEnabled, *GetName());
}

void AFirstPersonPlayerController::ServerDebugGrantStealthUpgrades_Implementation()
{
	AOutlierPlayerState* State = GetPlayerState<AOutlierPlayerState>();
	if (!HasAuthority() || !State || !State->IsShooterPlayer()) return;
	AShooterCharacter* Shooter = State->GetShooterCharacter();
	UOutlierUpgradeComponent* Upgrades = IsValid(Shooter) ? Shooter->FindComponentByClass<UOutlierUpgradeComponent>() : nullptr;
	if (!Upgrades) return;

	TArray<FName> Rows;
	Upgrades->GetNodeRowNames(Rows);
	TArray<FName> Nodes = State->GetActivatedUpgradeNodeIds(EOutlierUpgradeRole::Shooter);
	const int32 Before = Nodes.Num();
	const FGameplayTag StealthTag = FGameplayTag::RequestGameplayTag(TEXT("Ability.Shooter.Stealth"));
	for (FName RowName : Rows)
	{
		FOutlierUpgradeNodeRow Row;
		if (Upgrades->GetNodeRow(RowName, Row) && Row.Role == EOutlierUpgradeRole::Shooter
			&& (Row.AbilityTag == StealthTag || Row.TreeId == TEXT("Stealth")) && !Row.bInitiallyActivated)
		{
			Nodes.AddUnique(RowName);
		}
	}
	const int32 Added = Nodes.Num() - Before;
	if (Added > 0)
	{
		// Use the PlayerState source of truth and normal projection/replication;
		// preserve currency and every unrelated upgrade. Repeated presses are idempotent.
		State->RestoreCheckpointProgress(State->GetNodeCount(), EOutlierUpgradeRole::Shooter, Nodes);
	}
	ClientMessage(FString::Printf(TEXT("Stealth upgrades granted (+%d)"), Added));
	OUTLIER_LOG(Core, LogOutlier, Log, TEXT("[DebugStealthUpgrades] Player=%s Added=%d Total=%d"), *GetNameSafe(State), Added, Nodes.Num());
}

void AFirstPersonPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	// only add IMCs for local player controllers
	if (!IsLocalPlayerController())
	{
		return;
	}

	// A standalone controller can be local before SetPlayer attaches its ULocalPlayer.
	// SetPlayer initializes input again when that association is ready.
	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	if (!LocalPlayer)
	{
		return;
	}

	// Add Input Mapping Contexts
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>())
	{
		for (UInputMappingContext* CurrentContext : DefaultMappingContexts)
		{
			Subsystem->AddMappingContext(CurrentContext, 0);
		}

		CurrentFirstPersonInputMode = Subsystem->GetInputMode().First();
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("[OutlierInputDebug] EnhancedInputLocalPlayerSubsystem is null: %s"), *GetNameSafe(this));
	}

	// UI 입력은 폰이 아니라 컨트롤러 InputComponent에 묶어, 사망으로 폰이 없을 때도 유지한다.
	UEnhancedInputComponent* EnhancedInputComponent = Cast<UEnhancedInputComponent>(InputComponent);
	ULocalPlayerUILayerSubsystem* LayerSubsystem = LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>();
	if (!LayerSubsystem || !LayerSubsystem->BindWidgetInput(EnhancedInputComponent, ControllerInputConfig))
	{
		return;
	}

	for (UInputAction* EscapeAction : { ControllerInputConfig->WidgetEscapeAction.Get(), ControllerInputConfig->InGameSettingAction.Get() })
	{
		if (EscapeAction)
		{
			EscapeAction->bTriggerWhenPaused = true;
			EnhancedInputComponent->BindAction(
				EscapeAction, ETriggerEvent::Started, this, &AFirstPersonPlayerController::HandleWidgetEscapeInput);
		}
	}
}

void AFirstPersonPlayerController::HandleWidgetEscapeInput()
{
	if (DeveloperConvenienceState.SessionId.IsValid()
		&& HandleDeveloperConvenienceKey(EKeys::Escape, false, false)) return;
	ULocalPlayerUILayerSubsystem* LayerSubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerUILayerSubsystem>()
		: nullptr;
	const bool bHandled = LayerSubsystem && LayerSubsystem->RouteWidgetEscapeInput(false);
	const bool bGameOverVisible = FindGameOverWidget() != nullptr;
	if (bHandled)
	{
		return;
	}

	// 사망 중에는 UI 응답 외에 설정 창을 새로 열지 않는다.
	if (GetPawn() && !bGameOverVisible)
	{
		OutlierAudioFeedback::Local(this, TEXT("Audio.Context.UI.Menu.Click"));
		RequestOpenInGameSetting();
	}
}

void AFirstPersonPlayerController::PlayWidgetEscapeLocal2DAudio()
{
	const UOutlierUIAudioSettings* Settings = GetDefault<UOutlierUIAudioSettings>();
	if (!Settings->UITypeTag.IsValid() || !Settings->WidgetEscape.IsValid())
	{
		return;
	}

	UOutlierAudioSubsystem* AudioSubsystem = GetGameInstance()
		? GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>()
		: nullptr;
	if (!AudioSubsystem)
	{
		return;
	}

	FOutlierAudioPlayRequest Request;
	Request.EventTag = Settings->UITypeTag;
	Request.ContextTags.AddTag(Settings->WidgetEscape);
	Request.EmitterActor = GetPawn() ? static_cast<AActor*>(GetPawn()) : this;
	AudioSubsystem->PlayLocal2D(Request);
}




TSubclassOf<UMainUIBase> AFirstPersonPlayerController::GetMainUIClass_Implementation() const
{
	return MainUIClass;
}

void AFirstPersonPlayerController::BindMainUI()
{

}

void AFirstPersonPlayerController::PawnLeavingGame()
{
	// 엔진은 Logout보다 먼저 PawnLeavingGame에서 Pawn을 파괴한다. 재접속 대상만 여기서
	// 분리하고, 이후 Logout이 진행 정보·ACK·재접속 제한 시간을 기존 순서대로 정리한다.
	if (AOutlierGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr;
		Mode && Mode->PreserveGameplayPawnForReconnect(this))
	{
		return;
	}
	Super::PawnLeavingGame();
}

void AFirstPersonPlayerController::Destroyed()
{
	// 엔진은 Destroyed에서 Pauser를 다른 플레이어로 넘길 수 있다. 그 전에 GameOver 소유권을 정리한다.
	if (AOutlierGameMode* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GM->CancelGameOverPendingForDisconnect(this);
	}
	Super::Destroyed();
}

void AFirstPersonPlayerController::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	ClearPairMarkerSources();
	StopClientGameOverStreaming();
	ReleaseGameOverStreamingSources(GameOverStreamingSourceRound);
	EndPresetTransition(PresetTransitionRequestId);
	SetInitialCheckpointRestoreBlackout(false);
	ClearPendingPresetUpgradeUI();
	ClearDeveloperHitPresentation();
	ClearDeveloperConveniencePresentation();
	ClearPresentationProtection();
	if (ULocalPlayer* Local = GetLocalPlayer(); Local && Local->PlayerController == this)
	{
		if (auto* Cinematic = Local->GetSubsystem<UOutlierCinematicSubsystem>())
			Cinematic->ClearLevelCinematics();
	}
	ClearVitalitySources();
	GameOverRoundId.Invalidate();
	ClearLocalElevatorFade();
	ClearLocalSuitTransition();
	ClearClientArenaContentWait();
	ClearClientGameplayReloadWatchdog();
	// 재접속이나 역할 Controller 교체로 이전 PC가 먼저 파괴될 수 있다. Delegate가 남아 있으면
	// 다음 Generation의 Ready를 폐기될 PC가 받아 서버에 잘못 보고하므로 여기서 직접 끊는다.
	if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>()
		: nullptr)
	{
		ArenaSubsystem->OnArenaGameplayUnloaded.RemoveAll(this);
		ClearClientArenaGameplayReadyBinding(*ArenaSubsystem);
		ArenaSubsystem->OnArenaShown.RemoveAll(this);
	}

	// AddToViewport로 붙인 Widget은 GameViewportClient가 들고 있어서 PC가 파괴돼도
	// 화면에 남는다. Role에 따라 Controller를 교체할 때 이전 Controller의 MainUI가
	// 그대로 보이므로 직접 정리한다.
	if (UMainUIBase* MainUI = ShooterUIInstance)
	{
		if (ULocalPlayer* LP = GetLocalPlayer())
		{
			if (ULocalPlayerUISubSystem* UISubsystem = LP->GetSubsystem<ULocalPlayerUISubSystem>())
			{
				UISubsystem->UnregisterMainUI(MainUI);
			}

			if (ULocalPlayerUILayerSubsystem* LayerSubsystem =
				LP->GetSubsystem<ULocalPlayerUILayerSubsystem>())
			{
				LayerSubsystem->UnregisterMainUI(MainUI);
			}
		}

		MainUI->RemoveFromParent();
		ShooterUIInstance = nullptr;
	}

	// PostProcess 서브시스템은 LocalPlayer 소속이라 맵을 옮겨도 살아남는다.
	// 월드 이탈 시 진행 중인 모든 효과를 정리해 로비 / 타이틀까지 따라가지 않게 한다.
	// 교체돼서 이미 LocalPlayer를 넘겨준 옛 PC는 새 PC가 켠 상태를 건드리면 안 된다.
	ULocalPlayer* LP = GetLocalPlayer();
	if (LP && LP->PlayerController == this)
	{
		if (ULocalPlayerUISubSystem* UISubsystem = LP->GetSubsystem<ULocalPlayerUISubSystem>())
		{
			UISubsystem->SetTransientWidgetsSuppressed(false);
		}
		if (ULocalPlayerPostProcessSubsystem* PPSubsystem =
			LP->GetSubsystem<ULocalPlayerPostProcessSubsystem>())
		{
			PPSubsystem->OnDeathBlackNoiseStarted.RemoveAll(this);
			PPSubsystem->ResetAllPostProcess();
		}
	}

	Super::EndPlay(EndPlayReason);
}

void AFirstPersonPlayerController::SetPawn(APawn* InPawn)
{
	if (HasAuthority() && GetPawn() != InPawn) ClearPresentationProtection();
	if (LocalElevatorExecutionId.IsValid() && LocalElevatorFadePawn.Get() != InPawn)
	{
		ClearLocalElevatorFade();
	}
	// SetPawn은 서버 Possess와 클라이언트 Pawn RepNotify 양쪽에서 호출된다.
	// GetPawn은 RepNotify 진입 전에 이미 바뀔 수 있으므로 시작 당시 Pawn과 비교한다.
	if (LocalSuitTransitionId.IsValid() && LocalSuitTransitionPawn.Get() != InPawn)
	{
		ClearLocalSuitTransition();
	}
	Super::SetPawn(InPawn);
}

void AFirstPersonPlayerController::SendElevatorFadeFromServer(
	AElevatorShaftController* Shaft, const FGuid& ExecutionId, bool bReveal, float Duration)
{
	if (!HasAuthority() || IsActorBeingDestroyed() || !IsValid(Shaft)
		|| Shaft->GetWorld() != GetWorld() || !ExecutionId.IsValid())
	{
		return;
	}
	if (IsLocalController())
	{
		ApplyLocalElevatorFade(Shaft, ExecutionId, bReveal, Duration);
	}
	else
	{
		ClientSetElevatorFade(Shaft, ExecutionId, bReveal, Duration);
	}
}

void AFirstPersonPlayerController::ClearElevatorFadeFromServer(
	AElevatorShaftController* Shaft, const FGuid& ExecutionId)
{
	if (!HasAuthority() || !ExecutionId.IsValid()) return;
	if (IsLocalController())
	{
		ClientClearElevatorFade_Implementation(Shaft, ExecutionId);
	}
	else
	{
		ClientClearElevatorFade(Shaft, ExecutionId);
	}
}

void AFirstPersonPlayerController::SendElevatorArrivalPreparationFromServer(
	AElevatorShaftController* Shaft, const FGuid& ExecutionId)
{
	if (!HasAuthority() || IsActorBeingDestroyed() || !IsValid(Shaft)
		|| Shaft->GetWorld() != GetWorld() || !ExecutionId.IsValid()) return;
	if (IsLocalController()) ClientPrepareElevatorArrival_Implementation(Shaft, ExecutionId);
	else ClientPrepareElevatorArrival(Shaft, ExecutionId);
}

void AFirstPersonPlayerController::ClientPrepareElevatorArrival_Implementation(
	AElevatorShaftController* Shaft, FGuid ExecutionId)
{
	if (!IsLocalController() || !ExecutionId.IsValid() || LocalElevatorExecutionId != ExecutionId
		|| !IsValid(Shaft) || LocalElevatorShaft.Get() != Shaft || bLocalElevatorRevealing
		|| !bLocalElevatorFadeReadySent || bLocalElevatorArrivalReadySent
		|| LocalElevatorFadePawn.Get() != GetPawn())
	{
		UE_LOG(LogTemp, Warning, TEXT("[ElevatorArrivalRequestRejected] Player=%s Authority=%d Execution=%s LocalExecution=%s Local=%d ValidExecution=%d Shaft=%s ShaftMatch=%d Revealing=%d FadeReady=%d ArrivalReadySent=%d PawnMatch=%d"),
			*GetName(), HasAuthority(), *ExecutionId.ToString(), *LocalElevatorExecutionId.ToString(),
			IsLocalController(), ExecutionId.IsValid(), *GetNameSafe(Shaft), LocalElevatorShaft.Get() == Shaft,
			bLocalElevatorRevealing, bLocalElevatorFadeReadySent, bLocalElevatorArrivalReadySent,
			LocalElevatorFadePawn.Get() == GetPawn());
		return;
	}

	// 요청 RPC보다 도착층/이동 상태 복제가 늦을 수 있다. 실제 로컬 준비를 확인할 때까지 암전을 유지한다.
	LastElevatorArrivalWaitDiagnostic.Reset();
	OUTLIER_LOG(Core, LogTemp, Log, TEXT("[ElevatorArrivalRequest] Player=%s Authority=%d Shaft=%s Execution=%s Pawn=%s"),
		*GetName(), HasAuthority(), *GetNameSafe(Shaft), *ExecutionId.ToString(), *GetNameSafe(GetPawn()));
	GetWorldTimerManager().SetTimer(ElevatorArrivalPollTimer,
		FTimerDelegate::CreateUObject(this, &AFirstPersonPlayerController::PollElevatorArrivalReady, ExecutionId),
		0.02f, true);
	PollElevatorArrivalReady(ExecutionId);
}

void AFirstPersonPlayerController::PollElevatorArrivalReady(FGuid ExecutionId)
{
	AElevatorShaftController* Shaft = LocalElevatorShaft.Get();
	if (LocalElevatorExecutionId != ExecutionId || !IsValid(Shaft)
		|| LocalElevatorFadePawn.Get() != GetPawn() || bLocalElevatorRevealing
		|| bLocalElevatorArrivalReadySent)
	{
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[ElevatorArrivalPollStopped] Player=%s Execution=%s ExecutionMatch=%d ShaftValid=%d PawnMatch=%d Revealing=%d ArrivalReadySent=%d"),
			*GetName(), *ExecutionId.ToString(), LocalElevatorExecutionId == ExecutionId, IsValid(Shaft),
			LocalElevatorFadePawn.Get() == GetPawn(), bLocalElevatorRevealing, bLocalElevatorArrivalReadySent);
		GetWorldTimerManager().ClearTimer(ElevatorArrivalPollTimer);
		return;
	}
	// 층 준비와 Pawn의 Teleport 복제는 별도로 도착한다. 둘 다 확인한 뒤에만 화면 복구를 예약한다.
	if (!Shaft->AreArrivalVisualsReady(ExecutionId) || !Shaft->IsArrivalPawnReady(GetPawn()))
	{
		if (OUTLIER_LOG_ACTIVE(Core, LogTemp, Log))
		{
			const FString Diagnostic = Shaft->DescribeArrivalReadiness(ExecutionId, GetPawn());
			if (LastElevatorArrivalWaitDiagnostic != Diagnostic)
			{
				LastElevatorArrivalWaitDiagnostic = Diagnostic;
				UE_LOG(LogTemp, Log, TEXT("[ElevatorArrivalWait] Player=%s Authority=%d Shaft=%s Execution=%s %s PawnLocation=%s"),
					*GetName(), HasAuthority(), *GetNameSafe(Shaft), *ExecutionId.ToString(), *Diagnostic,
					GetPawn() ? *GetPawn()->GetActorLocation().ToString() : TEXT("None"));
			}
		}
		return;
	}

	GetWorldTimerManager().ClearTimer(ElevatorArrivalPollTimer);
	// Listen의 즉시 ACK가 다음 단계에 재진입할 수 있으므로 전송 전에 완료를 기록한다.
	bLocalElevatorArrivalReadySent = true;
	OUTLIER_LOG(Core, LogTemp, Log, TEXT("[ElevatorArrivalReadySent] Player=%s Authority=%d Shaft=%s Execution=%s"),
		*GetName(), HasAuthority(), *GetNameSafe(Shaft), *ExecutionId.ToString());
	if (HasAuthority()) ServerNotifyElevatorArrivalReady_Implementation(Shaft, ExecutionId);
	else ServerNotifyElevatorArrivalReady(Shaft, ExecutionId);
}

void AFirstPersonPlayerController::ServerNotifyElevatorArrivalReady_Implementation(
	AElevatorShaftController* Shaft, FGuid ExecutionId)
{
	if (HasAuthority() && IsValid(Shaft) && Shaft->GetWorld() == GetWorld() && ExecutionId.IsValid())
	{
		Shaft->NotifyClientArrivalReady(this, ExecutionId);
	}
}

void AFirstPersonPlayerController::SendElevatorScheduledRevealFromServer(
	AElevatorShaftController* Shaft, const FGuid& ExecutionId, double StartServerTime, float Duration)
{
	if (!HasAuthority() || IsActorBeingDestroyed() || !IsValid(Shaft)
		|| Shaft->GetWorld() != GetWorld() || !ExecutionId.IsValid()) return;
	if (IsLocalController()) ClientScheduleElevatorReveal_Implementation(Shaft, ExecutionId, StartServerTime, Duration);
	else ClientScheduleElevatorReveal(Shaft, ExecutionId, StartServerTime, Duration);
}

void AFirstPersonPlayerController::ClientScheduleElevatorReveal_Implementation(
	AElevatorShaftController* Shaft, FGuid ExecutionId, double StartServerTime, float Duration)
{
	if (!IsLocalController() || !ExecutionId.IsValid() || LocalElevatorExecutionId != ExecutionId
		|| !IsValid(Shaft) || LocalElevatorShaft.Get() != Shaft || bLocalElevatorRevealing
		|| !bLocalElevatorArrivalReadySent || bLocalElevatorRevealScheduled
		|| !FMath::IsFinite(StartServerTime) || !FMath::IsFinite(Duration) || Duration < 0.0f
		|| LocalElevatorFadePawn.Get() != GetPawn()) return;

	ElevatorServerClock = GetWorld()->GetGameState();
	if (!ElevatorServerClock.IsValid()) return;
	ElevatorRevealStartServerTime = StartServerTime;
	ElevatorRevealDuration = Duration;
	bLocalElevatorRevealScheduled = true;
	GetWorldTimerManager().SetTimer(ElevatorRevealTimer,
		FTimerDelegate::CreateUObject(this, &AFirstPersonPlayerController::PollElevatorScheduledReveal, ExecutionId),
		0.01f, true);
	PollElevatorScheduledReveal(ExecutionId);
}

void AFirstPersonPlayerController::PollElevatorScheduledReveal(FGuid ExecutionId)
{
	AElevatorShaftController* Shaft = LocalElevatorShaft.Get();
	const AGameStateBase* Clock = ElevatorServerClock.Get();
	if (LocalElevatorExecutionId != ExecutionId || !IsValid(Shaft) || !Clock
		|| LocalElevatorFadePawn.Get() != GetPawn() || bLocalElevatorRevealing)
	{
		GetWorldTimerManager().ClearTimer(ElevatorRevealTimer);
		return;
	}
	const double Elapsed = Clock->GetServerWorldTimeSeconds() - ElevatorRevealStartServerTime;
	if (Elapsed < 0.0) return;
	// 소유 PC의 RPC가 Shaft 상태 복제보다 먼저 도착할 수 있어 도착 좌표계 전환을 함께 기다린다.
	const EElevatorShaftState State = Shaft->GetShaftState();
	if (State != EElevatorShaftState::Arriving && State != EElevatorShaftState::Decelerating) return;
	// 수신 시각 대신 공통 서버 시각에 맞춘다. 늦게 받은 클라이언트도 복구 종료 시각을 늘리지 않는다.
	GetWorldTimerManager().ClearTimer(ElevatorRevealTimer);
	const float RemainingDuration = static_cast<float>(
		FMath::Max(0.0, static_cast<double>(ElevatorRevealDuration) - Elapsed));
	ApplyLocalElevatorFade(Shaft, ExecutionId, true, RemainingDuration);
}

void AFirstPersonPlayerController::ClientSetElevatorFade_Implementation(
	AElevatorShaftController* Shaft, FGuid ExecutionId, bool bReveal, float Duration)
{
	ApplyLocalElevatorFade(Shaft, ExecutionId, bReveal, Duration);
}

void AFirstPersonPlayerController::ClientClearElevatorFade_Implementation(
	AElevatorShaftController* Shaft, FGuid ExecutionId)
{
	// 종료 시 Shaft가 먼저 사라져 참조가 null로 도착해도 실행 ID로 정리할 수 있다.
	if (LocalElevatorExecutionId == ExecutionId
		&& (!IsValid(Shaft) || LocalElevatorShaft.Get() == Shaft))
	{
		ClearLocalElevatorFade();
	}
}

void AFirstPersonPlayerController::ApplyLocalElevatorFade(
	AElevatorShaftController* Shaft, const FGuid& ExecutionId, bool bReveal, float Duration)
{
	if (!IsLocalController() || !IsValid(Shaft) || Shaft->GetWorld() != GetWorld()
		|| !ExecutionId.IsValid() || !FMath::IsFinite(Duration) || Duration < 0.0f
		|| !IsValid(GetPawn()) || LocalSuitTransitionId.IsValid() || ATuto_PassageTransitionVolume::IsLocalTransitionActive(this))
	{
		return;
	}
	if (!bReveal)
	{
		if (LocalElevatorExecutionId.IsValid()) return;
		ULocalPlayerPostProcessSubsystem* PP = FindLocalPostProcessSubsystem(this);
		if (!PP)
		{
			UE_LOG(LogOutlier, Warning, TEXT("[Elevator] Missing local blackout presentation PC=%s"), *GetName());
			return; // 화면이 준비되지 않았다면 서버에 완료를 가장하지 않는다.
		}
		LocalElevatorShaft = Shaft;
		LocalElevatorFadePawn = GetPawn();
		LocalElevatorExecutionId = ExecutionId;
		ElevatorPostProcessSubsystem = PP;
		SetIgnoreLookInput(true);
		bElevatorOwnsLookInputBlock = true;
	}
	else if (LocalElevatorExecutionId != ExecutionId || LocalElevatorShaft.Get() != Shaft
		|| bLocalElevatorRevealing || !bLocalElevatorFadeReadySent)
	{
		return;
	}

	ULocalPlayerPostProcessSubsystem* PP = ElevatorPostProcessSubsystem.Get();
	if (!PP) return;
	// 수신 -> 실제 PP 완료 -> 소유 PC RPC -> Shaft의 페어/단계/시간 검증 순서다.
	// 같은 PP를 사용하는 슈트 연출의 콜백은 건드리지 않고 이 실행의 핸들만 교체한다.
	UnbindElevatorFadeCallbacks();
	bLocalElevatorRevealing = bReveal;
	bLocalElevatorFadeReadySent = false;
	if (bReveal)
	{
		ElevatorRevealedHandle = PP->OnScreenBlackoutRevealed.AddUObject(
			this, &AFirstPersonPlayerController::HandleElevatorFadeFinished, ExecutionId, true);
		PP->StartScreenBlackoutReveal(Duration);
	}
	else
	{
		ElevatorCoveredHandle = PP->OnScreenBlackoutCovered.AddUObject(
			this, &AFirstPersonPlayerController::HandleElevatorFadeFinished, ExecutionId, false);
		PP->StartScreenBlackout(Duration);
	}
}

void AFirstPersonPlayerController::HandleElevatorFadeFinished(FGuid ExecutionId, bool bReveal)
{
	AElevatorShaftController* Shaft = LocalElevatorShaft.Get();
	if (LocalElevatorExecutionId != ExecutionId || !ExecutionId.IsValid() || !IsValid(Shaft)
		|| bLocalElevatorRevealing != bReveal || bLocalElevatorFadeReadySent
		|| LocalElevatorFadePawn.Get() != GetPawn())
	{
		return;
	}
	UnbindElevatorFadeCallbacks();
	// Listen의 동기 응답이 다음 단계/정리를 바로 실행할 수 있어 전송 전에 중복을 막는다.
	bLocalElevatorFadeReadySent = true;
	if (HasAuthority())
	{
		ServerNotifyElevatorFadeFinished_Implementation(Shaft, ExecutionId, bReveal);
	}
	else
	{
		ServerNotifyElevatorFadeFinished(Shaft, ExecutionId, bReveal);
	}
}

void AFirstPersonPlayerController::ServerNotifyElevatorFadeFinished_Implementation(
	AElevatorShaftController* Shaft, FGuid ExecutionId, bool bReveal)
{
	if (HasAuthority() && IsValid(Shaft) && Shaft->GetWorld() == GetWorld() && ExecutionId.IsValid())
	{
		// 발신자는 RPC 소유 Controller로 고정한다. 진행 권위는 Shaft가 검증한다.
		Shaft->NotifyClientFadeFinished(this, ExecutionId, bReveal);
	}
}

void AFirstPersonPlayerController::UnbindElevatorFadeCallbacks()
{
	if (ULocalPlayerPostProcessSubsystem* PP = ElevatorPostProcessSubsystem.Get())
	{
		PP->OnScreenBlackoutCovered.Remove(ElevatorCoveredHandle);
		PP->OnScreenBlackoutRevealed.Remove(ElevatorRevealedHandle);
	}
	ElevatorCoveredHandle.Reset();
	ElevatorRevealedHandle.Reset();
}

void AFirstPersonPlayerController::ClearLocalElevatorFade()
{
	GetWorldTimerManager().ClearTimer(ElevatorArrivalPollTimer);
	GetWorldTimerManager().ClearTimer(ElevatorRevealTimer);
	ElevatorServerClock.Reset();
	ElevatorRevealStartServerTime = 0.0;
	ElevatorRevealDuration = 0.0f;
	bLocalElevatorArrivalReadySent = false;
	bLocalElevatorRevealScheduled = false;
	if (!LocalElevatorExecutionId.IsValid()) return;
	LocalElevatorExecutionId.Invalidate();
	UnbindElevatorFadeCallbacks();
	if (bElevatorOwnsLookInputBlock)
	{
		SetIgnoreLookInput(false);
		bElevatorOwnsLookInputBlock = false;
	}
	const ULocalPlayer* LP = GetLocalPlayer();
	if (LP && LP->PlayerController == this)
	{
		if (ULocalPlayerPostProcessSubsystem* PP = ElevatorPostProcessSubsystem.Get())
		{
			PP->StartScreenBlackoutReveal(ElevatorCleanupRevealDuration);
		}
	}
	LocalElevatorShaft.Reset();
	LocalElevatorFadePawn.Reset();
	ElevatorPostProcessSubsystem.Reset();
	bLocalElevatorRevealing = false;
	bLocalElevatorFadeReadySent = false;
}

// 연결 흐름: 서버 단계 요청 -> 두 화면 암전 -> 서버 이동/지급 -> 복제 도착 확인 -> 화면 복귀.
// 로컬 ID/단계는 콜백을 구분하기 위한 값일 뿐, 슈트 획득과 단계 진행의 권위는 Shooter 서버에 있다.
void AFirstPersonPlayerController::SendSuitTransitionPhaseFromServer(
	AShooterCharacter* Shooter, const FGuid& TransitionId, ESuitTransitionPhase Phase, const FOutlierScreenTransitionTiming& Timing)
{
	if (!HasAuthority() || IsActorBeingDestroyed() || !TransitionId.IsValid())
	{
		return;
	}
	// Dedicated Server에서는 로컬 준비 응답을 만들지 않는다. Listen Host만 직접 같은 수신 경로에 진입한다.
	const FVector PartnerDestination = IsValid(Shooter) ? Shooter->GetSuitTransitionPartnerDestination() : FVector::ZeroVector;
	if (IsLocalController())
	{
		ApplyLocalSuitTransitionPhase(Shooter, TransitionId, Phase, Timing, PartnerDestination);
	}
	else
	{
		ClientSetSuitTransitionPhase(Shooter, TransitionId, Phase, Timing, PartnerDestination);
	}
}

void AFirstPersonPlayerController::ClientSetSuitTransitionPhase_Implementation(
	AShooterCharacter* Shooter, FGuid TransitionId, ESuitTransitionPhase Phase, FOutlierScreenTransitionTiming Timing,
	FVector PartnerDestination)
{
	ApplyLocalSuitTransitionPhase(Shooter, TransitionId, Phase, Timing, PartnerDestination);
}

void AFirstPersonPlayerController::ApplyLocalSuitTransitionPhase(
	AShooterCharacter* Shooter, const FGuid& TransitionId, ESuitTransitionPhase Phase, const FOutlierScreenTransitionTiming& Timing,
	const FVector& PartnerDestination)
{
	const float Duration = Phase == ESuitTransitionPhase::FadingOut ? Timing.FadeOutDuration
		: Phase == ESuitTransitionPhase::Applying ? Timing.BlackHoldDuration : Timing.FadeInDuration;
	if (!IsLocalController() || !TransitionId.IsValid())
	{
		return;
	}
	// 종료는 Pawn/Shooter가 먼저 제거되어도 수신해야 한다. 이전 ID의 종료는 새 연출을 건드리지 않는다.
	if (Phase == ESuitTransitionPhase::Idle)
	{
		if (LocalSuitTransitionId == TransitionId)
		{
			ClearLocalSuitTransition();
		}
		return;
	}
	if (!IsValid(Shooter) || !IsValid(GetPawn()) || !FMath::IsFinite(Duration) || Duration < 0.0f)
	{
		return;
	}
	if (Phase == ESuitTransitionPhase::FadingOut)
	{
		if (LocalSuitTransitionId.IsValid() || LocalElevatorExecutionId.IsValid() || ATuto_PassageTransitionVolume::IsLocalTransitionActive(this))
		{
			return;
		}
		LocalSuitTransitionShooter = Shooter;
		LocalSuitTransitionPawn = GetPawn();
		LocalSuitTransitionId = TransitionId;
		LocalSuitCleanupRevealDuration = Timing.CleanupRevealDuration;
	}
	else
	{
		// Reliable 요청 순서를 따른다. 중복/역행 요청으로 완료 플래그를 초기화하거나 연출을 재시작하지 않는다.
		const bool bNextPhase = (Phase == ESuitTransitionPhase::Applying
			&& LocalSuitTransitionPhase == ESuitTransitionPhase::FadingOut)
			|| (Phase == ESuitTransitionPhase::FadingIn
				&& LocalSuitTransitionPhase == ESuitTransitionPhase::Applying);
		if (LocalSuitTransitionId != TransitionId || LocalSuitTransitionShooter.Get() != Shooter
			|| LocalSuitTransitionPawn.Get() != GetPawn() || !bNextPhase)
		{
			return;
		}
	}
	LocalSuitTransitionPhase = Phase;
	bLocalSuitTransitionReadySent = false;
	if (Phase == ESuitTransitionPhase::Applying)
	{
		// 단계 RPC와 Pawn 이동 복제는 도착 순서가 다르다. 같은 전환의 서버 목적지를 따로 보관한다.
		LocalSuitPartnerDestination = PartnerDestination;
	}
	// 일반 실행은 실제 완료 콜백을 기다린다. 미연결 연출의 PIE 테스트 응답은 아래 기본 훅에서만 생성한다.
	switch (Phase)
	{
	case ESuitTransitionPhase::FadingOut:
		RequestSuitFadeOut(TransitionId, Duration);
		break;
	case ESuitTransitionPhase::Applying:
		RequestSuitPresentationReady(TransitionId);
		break;
	case ESuitTransitionPhase::FadingIn:
		RequestSuitFadeIn(TransitionId, Duration);
		break;
	default:
		break;
	}
}

void AFirstPersonPlayerController::NotifySuitFadeOutFinished(const FGuid& TransitionId)
{
	NotifySuitTransitionPhaseFinished(TransitionId, ESuitTransitionPhase::FadingOut);
}

void AFirstPersonPlayerController::NotifySuitPresentationReady(const FGuid& TransitionId)
{
	NotifySuitTransitionPhaseFinished(TransitionId, ESuitTransitionPhase::Applying);
}

void AFirstPersonPlayerController::NotifySuitFadeInFinished(const FGuid& TransitionId)
{
	NotifySuitTransitionPhaseFinished(TransitionId, ESuitTransitionPhase::FadingIn);
}

void AFirstPersonPlayerController::NotifySuitTransitionPhaseFinished(
	const FGuid& TransitionId, ESuitTransitionPhase Phase)
{
	AShooterCharacter* Shooter = LocalSuitTransitionShooter.Get();
	if (!IsLocalController() || !TransitionId.IsValid() || LocalSuitTransitionId != TransitionId
		|| LocalSuitTransitionPhase != Phase || bLocalSuitTransitionReadySent || !IsValid(Shooter)
		|| !LocalSuitTransitionPawn.IsValid() || LocalSuitTransitionPawn.Get() != GetPawn())
	{
		return;
	}
	// Listen Host의 즉시 응답은 서버 단계를 재진입할 수 있다. 전송 전에 중복 방지 플래그부터 기록한다.
	bLocalSuitTransitionReadySent = true;
	if (HasAuthority())
	{
		ServerNotifySuitTransitionPhaseFinished_Implementation(Shooter, TransitionId, Phase);
	}
	else
	{
		ServerNotifySuitTransitionPhaseFinished(Shooter, TransitionId, Phase);
	}
}

void AFirstPersonPlayerController::ServerNotifySuitTransitionPhaseFinished_Implementation(
	AShooterCharacter* Shooter, FGuid TransitionId, ESuitTransitionPhase Phase)
{
	if (HasAuthority() && IsValid(Shooter))
	{
		// Sender는 클라이언트 인자로 받지 않는다. 이 RPC를 소유한 Controller만 준비 신호의 발신자가 된다.
		Shooter->AcknowledgeSuitTransition(this, TransitionId, Phase);
	}
}

void AFirstPersonPlayerController::ClearLocalSuitTransition()
{
	if (!LocalSuitTransitionId.IsValid())
	{
		return;
	}
	const FGuid Id = LocalSuitTransitionId;
	// 정리 콜백이 이전 완료 콜백을 호출해도 더 이상 서버에 전달되지 않도록 먼저 무효화한다.
	LocalSuitTransitionId.Invalidate();
	LocalSuitTransitionPhase = ESuitTransitionPhase::Idle;
	LocalSuitTransitionShooter.Reset();
	LocalSuitTransitionPawn.Reset();
	LocalSuitPartnerDestination = FVector::ZeroVector;
	bLocalSuitTransitionReadySent = false;
	RequestSuitTransitionCleanup(Id);
}

// Suit 전환 연출: 암전은 LocalPlayer PP의 Screen Blackout(Slate 이후, HUD 포함)으로 그린다.
// 다른 연출(사망/해킹)과 파라미터를 공유하지 않으므로 여기서 다른 연출을 해제하지 않는다.
// LocalPlayer가 없는 Controller는 연출도 완료 응답도 만들지 않고 서버 timeout에 맡긴다.
// 비동기 콜백은 요청 ID를 값으로 캡처한다. 늦게 온 콜백은 Notify의 현재 ID/단계 검증에서 버려진다.
void AFirstPersonPlayerController::RequestSuitFadeOut(const FGuid& TransitionId, float Duration)
{
	// 테스트도 기존 ID/소유자 검증과 서버 최소 시간을 거친다. 화면이 실제로 가려졌다는 보장은 없다.
	if (ShouldBypassSuitPresentationForTesting(GetWorld()))
	{
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[SuitTransition] PIE presentation bypass Controller=%s Phase=FadingOut"), *GetName());
		NotifySuitFadeOutFinished(TransitionId);
		return;
	}
	ULocalPlayerPostProcessSubsystem* PPSubsystem = FindLocalPostProcessSubsystem(this);
	if (!PPSubsystem)
	{
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[SuitTransition] No LocalPlayer presentation Controller=%s Phase=FadingOut"), *GetName());
		return;
	}
	PPSubsystem->OnScreenBlackoutCovered.RemoveAll(this);
	PPSubsystem->OnScreenBlackoutRevealed.RemoveAll(this);
	PPSubsystem->OnScreenBlackoutCovered.AddUObject(
		this, &AFirstPersonPlayerController::HandleSuitScreenBlackoutCovered, TransitionId);
	PPSubsystem->StartScreenBlackout(Duration);
}

void AFirstPersonPlayerController::RequestSuitPresentationReady(const FGuid& TransitionId)
{
	// 테스트에서는 복제/첫 포즈 완료를 기다리지 않는다.
	if (ShouldBypassSuitPresentationForTesting(GetWorld()))
	{
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[SuitTransition] PIE presentation bypass Controller=%s Phase=Applying"), *GetName());
		NotifySuitPresentationReady(TransitionId);
		return;
	}
	if (!FindLocalPostProcessSubsystem(this))
	{
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[SuitTransition] No LocalPlayer presentation Controller=%s Phase=Applying"), *GetName());
		return;
	}
	// 암전은 FadeOut에서 1로 올린 채 둔다. RPC 도착/BlackHold 경과가 아닌 복제된 외형과 무기 표시를 확인한다.
	bSuitPresentationReadyObserved = false;
	SuitPresentationPollCount = 0;
	GetWorldTimerManager().SetTimer(SuitPresentationPollTimer,
		FTimerDelegate::CreateUObject(this, &AFirstPersonPlayerController::PollSuitPresentationReady, TransitionId),
		SuitPresentationPollInterval, true);
}

void AFirstPersonPlayerController::RequestSuitFadeIn(const FGuid& TransitionId, float Duration)
{
	if (ShouldBypassSuitPresentationForTesting(GetWorld()))
	{
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[SuitTransition] PIE presentation bypass Controller=%s Phase=FadingIn"), *GetName());
		NotifySuitFadeInFinished(TransitionId);
		return;
	}
	ULocalPlayerPostProcessSubsystem* PPSubsystem = FindLocalPostProcessSubsystem(this);
	if (!PPSubsystem)
	{
		OUTLIER_LOG(Core, LogTemp, Log, TEXT("[SuitTransition] No LocalPlayer presentation Controller=%s Phase=FadingIn"), *GetName());
		return;
	}
	PPSubsystem->OnScreenBlackoutCovered.RemoveAll(this);
	PPSubsystem->OnScreenBlackoutRevealed.RemoveAll(this);
	PPSubsystem->OnScreenBlackoutRevealed.AddUObject(
		this, &AFirstPersonPlayerController::HandleSuitScreenBlackoutRevealed, TransitionId);
	PPSubsystem->StartScreenBlackoutReveal(Duration);
}

void AFirstPersonPlayerController::RequestSuitTransitionCleanup(const FGuid& TransitionId)
{
	// 정상 종료, 취소, Pawn 교체와 EndPlay가 공유한다. 정상 종료면 암전은 이미 0이라 남은 일이 없다.
	GetWorldTimerManager().ClearTimer(SuitPresentationPollTimer);
	bSuitPresentationReadyObserved = false;
	if (ULocalPlayerPostProcessSubsystem* PPSubsystem = FindLocalPostProcessSubsystem(this))
	{
		PPSubsystem->OnScreenBlackoutCovered.RemoveAll(this);
		PPSubsystem->OnScreenBlackoutRevealed.RemoveAll(this);
		// 취소로 화면이 덮인 채 끝나면 튀지 않게 남은 만큼 걷어낸다. 서브시스템은 Controller보다 오래 살아 끝까지 진행된다.
		PPSubsystem->StartScreenBlackoutReveal(LocalSuitCleanupRevealDuration);
	}
}

void AFirstPersonPlayerController::HandleSuitScreenBlackoutCovered(FGuid TransitionId)
{
	if (ULocalPlayerPostProcessSubsystem* PPSubsystem = FindLocalPostProcessSubsystem(this))
	{
		PPSubsystem->OnScreenBlackoutCovered.RemoveAll(this);
	}
	NotifySuitFadeOutFinished(TransitionId);
}

void AFirstPersonPlayerController::HandleSuitScreenBlackoutRevealed(FGuid TransitionId)
{
	if (ULocalPlayerPostProcessSubsystem* PPSubsystem = FindLocalPostProcessSubsystem(this))
	{
		PPSubsystem->OnScreenBlackoutRevealed.RemoveAll(this);
	}
	NotifySuitFadeInFinished(TransitionId);
}

void AFirstPersonPlayerController::PollSuitPresentationReady(FGuid TransitionId)
{
	if (LocalSuitTransitionId != TransitionId || LocalSuitTransitionPhase != ESuitTransitionPhase::Applying)
	{
		GetWorldTimerManager().ClearTimer(SuitPresentationPollTimer);
		bSuitPresentationReadyObserved = false;
		return;
	}
	if (!IsSuitPresentationReady())
	{
		bSuitPresentationReadyObserved = false;
		if (++SuitPresentationPollCount == SuitPresentationStallLogPolls)
		{
			const AShooterCharacter* Shooter = LocalSuitTransitionShooter.Get();
			const APartnerCharacter* Partner = IsValid(Shooter) ? Shooter->GetPartnerCharacter() : nullptr;
			UE_LOG(LogTemp, Warning,
				TEXT("[SuitTransition] Presentation not ready Controller=%s ShooterSuitApplied=%d ShooterWeapon=%d PartnerWeapon=%d PartnerArrived=%d ArrivalDistance=%.1f"),
				*GetName(),
				IsValid(Shooter) && Shooter->GetAppliedPresentation() == EShooterPresentation::Suit ? 1 : 0,
				IsValid(Shooter) && IsWeaponPresentedOn(Shooter->GetCurrentWeapon(), Shooter) ? 1 : 0,
				!Partner ? -1 : IsWeaponPresentedOn(Partner->GetCurrentWeapon(), Partner) ? 1 : 0,
				IsSuitPartnerArrivalReady() ? 1 : 0,
				IsValid(Partner) ? FVector::Dist(Partner->GetActorLocation(), LocalSuitPartnerDestination) : -1.0f);
		}
		return;
	}
	if (!bSuitPresentationReadyObserved)
	{
		bSuitPresentationReadyObserved = true;
		return;
	}
	GetWorldTimerManager().ClearTimer(SuitPresentationPollTimer);
	bSuitPresentationReadyObserved = false;
	NotifySuitPresentationReady(TransitionId);
}

bool AFirstPersonPlayerController::IsSuitPartnerArrivalReady() const
{
	const AShooterCharacter* Shooter = LocalSuitTransitionShooter.Get();
	const APartnerCharacter* Partner = IsValid(Shooter) ? Shooter->GetPartnerCharacter() : nullptr;
	// 두 화면 모두 도착을 확인한다. 소유자는 Capsule, 관찰자는 네트워크 보간 중인 표시 Mesh도 기다린다.
	// 월드 원점은 유효한 목적지이므로 0 벡터를 미수신 표시로 사용하지 않는다.
	constexpr float ArrivalTolerance = 5.0f;
	if (!IsValid(Partner) || LocalSuitPartnerDestination.ContainsNaN()
		|| !Partner->GetActorLocation().Equals(LocalSuitPartnerDestination, ArrivalTolerance))
	{
		return false;
	}
	const UCharacterMovementComponent* Movement = Partner->GetCharacterMovement();
	return Movement && (Partner->IsLocallyControlled() || Movement->bNetworkSmoothingComplete);
}

bool AFirstPersonPlayerController::IsSuitPresentationReady() const
{
	// 두 화면 모두 Shooter의 새 외형(Mesh/ABP)과 Rifle 부착을 확인한다.
	// Shooter 포인터는 서버 RPC 인자로 받았으므로 이 클라이언트에 복제되어 있다.
	const AShooterCharacter* Shooter = LocalSuitTransitionShooter.Get();
	if (!IsSuitPartnerArrivalReady() || !IsValid(Shooter) || Shooter->GetAppliedPresentation() != EShooterPresentation::Suit
		|| !IsWeaponPresentedOn(Shooter->GetCurrentWeapon(), Shooter))
	{
		return false;
	}
	// Partner는 자기 Pawn에 지급된 무기도 확인한다. Shooter 화면은 Partner 무기 복제를 기다리지 않는다.
	if (const APartnerCharacter* Partner = Cast<APartnerCharacter>(GetPawn()))
	{
		return IsWeaponPresentedOn(Partner->GetCurrentWeapon(), Partner);
	}
	return true;
}

void AFirstPersonPlayerController::BindPostProcessSubSystem()
{
}

void AFirstPersonPlayerController::InitializeOutlierPlayerState()
{
	BindPairMarkerSources(GetPlayerState<AOutlierPlayerState>());
	if (ULocalPlayer* LocalPlayer = GetLocalPlayer(); LocalPlayer && LocalPlayer->PlayerController == this)
	{
		if (ULocalPlayerSettingsSubsystem* Settings = LocalPlayer->GetSubsystem<ULocalPlayerSettingsSubsystem>())
		{
			Settings->RefreshInputSettingsContext();
		}
	}
	if (!HasAuthority())
	{
		return;
	}

	AOutlierPlayerState* OutlierPlayerState = GetPlayerState<AOutlierPlayerState>();
	if (!OutlierPlayerState)
	{
		UE_LOG(LogTemp, Warning, TEXT("[OutlierInputDebug] InitializeOutlierPlayerState failed: PlayerState null PC=%s"), *GetNameSafe(this));
		return;
	}

	if (VitalityPlayerState.Get() != OutlierPlayerState)
	{
		ClearVitalitySources();
		VitalityPlayerState = OutlierPlayerState;
		VitalityCharactersHandle = OutlierPlayerState->OnPlayerCharactersChanged.AddUObject(
			this, &ThisClass::RefreshVitalitySources);
	}
	RefreshVitalitySources(OutlierPlayerState);

	//OutlierPlayerState->SetPlayerRole(DefaultPlayerRole);
	//OutlierPlayerState->SetPairId(DefaultPairId);
	if (URoomCombatSubsystem* Combat = GetWorld()->GetSubsystem<URoomCombatSubsystem>())
	{
		if (Combat->IsCombatMusicActive())
		{
			Combat->SendCombatMusicToPlayer(OutlierPlayerState, true, false);
		}
	}

}

void AFirstPersonPlayerController::ClientArenaLoad_Implementation(
	FVector InSpawnLocation, uint32 ReconnectRequestId, uint32 GameplayGeneration)
{
	HandleClientArenaLoad(InSpawnLocation, ReconnectRequestId, GameplayGeneration, FGuid());
}

void AFirstPersonPlayerController::ClientAdmitListenArena_Implementation(
	FVector InSpawnLocation, uint32 GameplayGeneration, const FGuid& MatchId, bool bUseStageBootstrap)
{
	HandleClientArenaLoad(InSpawnLocation, 0, GameplayGeneration, MatchId, bUseStageBootstrap);
}

void AFirstPersonPlayerController::HandleClientArenaLoad(
	FVector InSpawnLocation, uint32 ReconnectRequestId, uint32 GameplayGeneration, const FGuid& MatchId,
	bool bUseStageBootstrap)
{
	if (bClientGameplayReloadFailed || bClientArenaExitPrepared) return;
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ArenaSubsystem)
	{
		UE_LOG(LogTemp, Error, TEXT("[ArenaLevels] ClientArenaLoad has no subsystem"));
		return;
	}
	// 재접속 준비 ACK의 0은 유지하되, 파편 등 로컬 세대 검증은 실제 서버 세대에 맞춘다.
	if (GetNetMode() == NM_Client && !ArenaSubsystem->SynchronizeClientGameplayGeneration(GameplayGeneration))
	{
		UE_LOG(LogTemp, Warning, TEXT("[ArenaLevels] Reject stale generation for client load Gen=%u Current=%u"),
			GameplayGeneration, ArenaSubsystem->GetGameplayGeneration());
		return;
	}
	ApplyServerArenaSpawnLocation(InSpawnLocation);
	PendingArenaReconnectRequestId = ReconnectRequestId;
	bClientArenaReadyReported = false;
	bClientArenaPlacementReady = false;
	bClientArenaPlacementPossessionSent = false;
	// Room 재검증이 같은 리로드 안에서 추가 로딩을 요청할 수 있다. 기존 세대는 유지한다.
	if (!ClientGameplayReloadWatchdogHandle.IsValid()) PendingGameplayGeneration = 0;
	if (ReconnectRequestId != 0 && !ClientGameplayReloadWatchdogHandle.IsValid())
	{
		// 일반 재접속도 초기 Arena/콘텐츠 준비가 끝나기 전에는 무한 대기하지 않는다.
		ClientGameplayReloadStartedAt = FPlatformTime::Seconds();
		ClientGameplayReloadWatchdogHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateUObject(this, &AFirstPersonPlayerController::TickClientGameplayReloadWatchdog), 0.25f);
	}
	bHasPendingArenaRequest = true;
	bUseListenStageBootstrapForAck = bUseStageBootstrap;
	ArenaSubsystem->OnArenaShown.RemoveAll(this);
	ArenaSubsystem->EnsureArenaLoaded(MatchId, bUseStageBootstrap);
	if (bUseStageBootstrap || ArenaSubsystem->IsArenaContentReady())
	{
		// 신규 Listen 입장은 기존 안정 프레임 검사에서 Stage 1·2의 실제 표시를 기다린다.
		HandleArenaShown();
	}
	else
	{
		ArenaSubsystem->OnArenaShown.AddUObject(this, &AFirstPersonPlayerController::HandleArenaShown);
	}
}

/*
void AFirstPersonPlayerController::Server_RequestArenaReload_Implementation()
{
	if (AOutlierGameMode* GameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GameMode->DebugReloadArena(this);
	}
}
*/

void AFirstPersonPlayerController::ApplyServerArenaSpawnLocation(const FVector& InSpawnLocation)
{
	PendingArenaSpawnLocation = InSpawnLocation;
	ClientArenaReadyStableFrames = 0;
	OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaLevels] Spawn target %s"), *InSpawnLocation.ToString());
}

void AFirstPersonPlayerController::ClientArenaGameplayReload_Implementation(
	uint32 GameplayGeneration, FVector InSpawnLocation)
{
	if (bClientGameplayReloadFailed || bClientArenaExitPrepared) return;
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (GameplayGeneration == PendingGameplayGeneration && GameplayGeneration != 0)
	{
		// 같은 세대의 재전송은 수명을 다시 시작하지 않는다. 잃어버린 ACK만 다시 보낸다.
		ClientRetryArenaGameplayReload_Implementation(GameplayGeneration);
		return;
	}
	if (!ArenaSubsystem || !UOutlierArenaSubsystem::IsGameplayGenerationNewer(
		GameplayGeneration, PendingGameplayGeneration))
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][Client] RejectReloadRPC PC=%s Gen=%u PendingGen=%u Subsystem=%d"),
			*GetNameSafe(this), GameplayGeneration, PendingGameplayGeneration,
			ArenaSubsystem ? 1 : 0);
		return;
	}

	// 오래된 리로드 요청은 위에서 거부한다. 유효한 리로드가 시작될 때만 이전 슈트 연출 콜백을 끊는다.
	ClearPendingPresetUpgradeUI();
	if (ATuto_PassageTransitionVolume* Passage = LocalPassageTransitionVolume.Get()) Passage->ResetLocalPassageForReload();
	ClearLocalElevatorFade();
	ClearLocalSuitTransition();
	ClearClientArenaContentWait();
	ClearClientGameplayReloadWatchdog();
	ResetClientArenaPlacement();
	bClientArenaPlacementInputLocked = true;
	ClientGameplayReloadStartedAt = FPlatformTime::Seconds();
	bClientGameplayReloadFailed = false;
	bClientArenaReadyReported = false;
	bClientGameplayLoadAuthorized = false;
	bClientReloadBootstrapPending = false;
	PendingArenaReconnectRequestId = 0;
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReload][Client] ReloadRPC PC=%s Gen=%u Spawn=%s LevelsReady=%d"),
		*GetNameSafe(this), GameplayGeneration, *InSpawnLocation.ToString(),
		ArenaSubsystem->IsGameplayLevelsReady() ? 1 : 0);
	ApplyServerArenaSpawnLocation(InSpawnLocation);
	// 리로드 동안 기존 Pawn이 사라져 Controller 시점이 노출된다. 새 Pawn을 잡을 때 해제된다.
	AddCameraBlackoutReason(ECameraBlackoutReason::LevelLoad);
	bReleaseDeathTransitionOnPossess = true;
	bHasPendingArenaRequest = true;
	PendingGameplayGeneration = GameplayGeneration;
	ClientGameplayReloadWatchdogHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(this, &AFirstPersonPlayerController::TickClientGameplayReloadWatchdog), 0.25f);
	ContinueClientGameplayReload();
}

void AFirstPersonPlayerController::ContinueClientGameplayReload()
{
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ArenaSubsystem || bClientGameplayReloadFailed || PendingGameplayGeneration == 0)
	{
		return;
	}
	// 재접속으로 Controller만 바뀌어도 진행 중인 세대의 unload/ready 통보를 다시 받아야 한다.
	ArenaSubsystem->OnArenaGameplayUnloaded.RemoveAll(this);
	ClearClientArenaGameplayReadyBinding(*ArenaSubsystem);
	ArenaSubsystem->OnArenaGameplayUnloaded.AddUObject(this, &AFirstPersonPlayerController::HandleArenaGameplayUnloaded);
	ClientArenaGameplayReadyHandle = ArenaSubsystem->OnArenaGameplayReady.AddUObject(
		this, &AFirstPersonPlayerController::HandleArenaGameplayReady);
	if (ArenaSubsystem->GetGameplayGeneration() == PendingGameplayGeneration)
	{
		bClientReloadBootstrapPending = false;
		if (ArenaSubsystem->IsGameplayLevelsReady())
		{
			HandleArenaGameplayReady(PendingGameplayGeneration);
		}
		else if (ArenaSubsystem->IsGameplayReloadUnloaded(PendingGameplayGeneration))
		{
			HandleArenaGameplayUnloaded(PendingGameplayGeneration);
		}
		return;
	}
	if (!ArenaSubsystem->IsGameplayReloadBootstrapReady())
	{
		// 새 연결은 Arena와 스트리밍 목록부터 만든다. 초기 Ready를 현재 세대 Ready로 오인하지 않는다.
		bClientReloadBootstrapPending = true;
		ArenaSubsystem->OnArenaShown.RemoveAll(this);
		ArenaSubsystem->OnArenaShown.AddUObject(this, &AFirstPersonPlayerController::HandleArenaShown);
		ArenaSubsystem->EnsureArenaLoaded();
		if (ArenaSubsystem->IsGameplayReloadBootstrapReady())
		{
			ContinueClientGameplayReload();
		}
		return;
	}
	bClientReloadBootstrapPending = false;
	ArenaSubsystem->OnArenaShown.RemoveAll(this);
	if (!ArenaSubsystem->BeginClientGameplayReload(PendingGameplayGeneration))
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReload][Client] BeginReloadFailed PC=%s Gen=%u Phase=%s"),
			*GetNameSafe(this), PendingGameplayGeneration,
			*UEnum::GetValueAsString(ArenaSubsystem->GetGameplayReloadPhase()));
	}
	else if (bClientGameplayLoadAuthorized)
	{
		ArenaSubsystem->AllowGameplayLevelLoad(PendingGameplayGeneration);
	}
}

void AFirstPersonPlayerController::HandleArenaGameplayUnloaded(uint32 GameplayGeneration)
{
	if (bClientArenaExitPrepared || bClientGameplayReloadFailed || GameplayGeneration != PendingGameplayGeneration)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][Client] IgnoreUnloadedEvent Gen=%u PendingGen=%u"),
			GameplayGeneration, PendingGameplayGeneration);
		return;
	}
	if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		ArenaSubsystem->OnArenaGameplayUnloaded.RemoveAll(this);
	}
	OUTLIER_LOG(Core, LogTemp, Display,
		TEXT("[ArenaReload][Client] SendUnloadACK PC=%s Gen=%u LocalUnloadAndGCMs=%.1f"),
		*GetNameSafe(this), GameplayGeneration,
		ClientGameplayReloadStartedAt > 0.0
			? (FPlatformTime::Seconds() - ClientGameplayReloadStartedAt) * 1000.0 : -1.0);
	ServerNotifyArenaGameplayUnloaded(GameplayGeneration);
}

void AFirstPersonPlayerController::ClientActivateArenaGameplayLevels_Implementation(
	uint32 GameplayGeneration)
{
	if (bClientArenaExitPrepared || bClientGameplayReloadFailed || GameplayGeneration != PendingGameplayGeneration)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[ArenaReload][Client] RejectActivateRPC Gen=%u PendingGen=%u"),
			GameplayGeneration, PendingGameplayGeneration);
		return;
	}
	bClientGameplayLoadAuthorized = true;
	if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaReload][Client] ActivateRPC PC=%s Gen=%u LocalUnloaded=%d ElapsedMs=%.1f"),
			*GetNameSafe(this), GameplayGeneration,
			ArenaSubsystem->IsGameplayReloadUnloaded(GameplayGeneration) ? 1 : 0,
			ClientGameplayReloadStartedAt > 0.0
				? (FPlatformTime::Seconds() - ClientGameplayReloadStartedAt) * 1000.0 : -1.0);
		if (!bClientReloadBootstrapPending) ArenaSubsystem->AllowGameplayLevelLoad(GameplayGeneration);
	}
	else
	{
		UE_LOG(LogTemp, Error,
			TEXT("[ArenaReload][Client] ActivateRPC failed: arena subsystem missing Gen=%u"),
			GameplayGeneration);
	}
}

void AFirstPersonPlayerController::ClearClientArenaGameplayReadyBinding(UOutlierArenaSubsystem& ArenaSubsystem)
{
	// 마커도 같은 Ready 이벤트를 구독하므로 클라이언트 로딩에 쓰는 핸들만 해제한다.
	if (ClientArenaGameplayReadyHandle.IsValid())
	{
		ArenaSubsystem.OnArenaGameplayReady.Remove(ClientArenaGameplayReadyHandle);
		ClientArenaGameplayReadyHandle.Reset();
	}
}

void AFirstPersonPlayerController::HandleArenaShown()
{
	if (!bHasPendingArenaRequest)
	{
		return;
	}
	if (bClientReloadBootstrapPending)
	{
		ContinueClientGameplayReload();
		return;
	}
	if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		ArenaSubsystem->OnArenaShown.RemoveAll(this);
		ClearClientArenaGameplayReadyBinding(*ArenaSubsystem);
	}
	bWaitingForArenaStart = true;
	TryNotifyArenaStartReady();
}

void AFirstPersonPlayerController::HandleArenaGameplayReady(uint32 GameplayGeneration)
{
	if (GameplayGeneration == PendingGameplayGeneration)
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaReload][Client] LevelsReady PC=%s Gen=%u ElapsedMs=%.1f"),
			*GetNameSafe(this), GameplayGeneration,
			ClientGameplayReloadStartedAt > 0.0
				? (FPlatformTime::Seconds() - ClientGameplayReloadStartedAt) * 1000.0 : -1.0);
		HandleArenaShown();
	}
}

/*
void AFirstPersonPlayerController::ArenaDumpClientGameplayReload()
{
	UE_LOG(LogTemp, Display,
		TEXT("[ArenaReload][Client] Dump PC=%s Gen=%u WaitingStart=%d PendingRequest=%d ElapsedMs=%.1f"),
		*GetNameSafe(this), PendingGameplayGeneration,
		bWaitingForArenaStart ? 1 : 0, bHasPendingArenaRequest ? 1 : 0,
		ClientGameplayReloadStartedAt > 0.0
			? (FPlatformTime::Seconds() - ClientGameplayReloadStartedAt) * 1000.0 : 0.0);
	if (const UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		ArenaSubsystem->DumpGameplayReloadState();
	}
}

void AFirstPersonPlayerController::ArenaDumpClientGameplayActors()
{
	if (const UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		ArenaSubsystem->DumpGameplayActorState();
	}
}
*/

void AFirstPersonPlayerController::ServerNotifyArenaReady_Implementation(
	uint32 GameplayGeneration, uint32 ReconnectRequestId)
{
	if (AOutlierGameMode* GameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GameMode->OnClientArenaReady(this, GameplayGeneration, ReconnectRequestId);
	}
}

void AFirstPersonPlayerController::ClientReceiveArenaPlacement_Implementation(
	uint32 Generation, const FArenaTransitionPlacementSnapshot& Snapshot)
{
	if (!IsLocalController() || bClientGameplayReloadFailed || bClientArenaExitPrepared)
	{
		return;
	}
	if (HasAuthority() && Generation != PendingGameplayGeneration)
	{
		ResetClientArenaPlacement();
		PendingGameplayGeneration = Generation;
		bClientArenaPlacementInputLocked = true;
		bClientArenaReadyReported = true;
		PendingArenaReconnectRequestId = 0;
		ClearClientGameplayReloadWatchdog();
		ClientGameplayReloadStartedAt = FPlatformTime::Seconds();
		ClientGameplayReloadWatchdogHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateUObject(this, &AFirstPersonPlayerController::TickClientGameplayReloadWatchdog), 0.25f);
	}
	if (Generation != PendingGameplayGeneration)
	{
		return;
	}
	if (!bClientArenaPlacementInputLocked)
	{
		if (ClientArenaPlacementOriginalStartAt <= 0.0 || Snapshot.Revision == ClientArenaPlacement.Revision)
		{
			return;
		}
		// 양쪽 해제가 완료되기 전에 배치가 바뀌면 다시 잠그고 최초 리로드 기한으로 검증한다.
		bClientArenaPlacementInputLocked = true;
		ClientArenaPlacementReleaseRevision = 0;
		AddCameraBlackoutReason(ECameraBlackoutReason::LevelLoad);
		ClientGameplayReloadStartedAt = ClientArenaPlacementOriginalStartAt;
		ClientGameplayReloadWatchdogHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateUObject(this, &AFirstPersonPlayerController::TickClientGameplayReloadWatchdog), 0.25f);
	}
	if (Snapshot.Revision != ClientArenaPlacement.Revision)
	{
		ClientArenaPlacement = Snapshot;
		ClientArenaPlacementInstances.Reset();
		bClientArenaPlacementReady = false;
		bClientArenaPlacementPossessionSent = false;
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaPlacement][Client] Snapshot Gen=%u Revision=%u Request=%u PC=%s Checkpoint=%s SaveReason=%s Room=%s Targets=%d"),
			Generation, Snapshot.Revision, PendingArenaReconnectRequestId, *GetNameSafe(this),
			*Snapshot.CheckpointId.ToString(), *Snapshot.SaveReason.ToString(), *Snapshot.RoomTag.ToString(), Snapshot.Targets.Num());
	}
	UpdateClientArenaPlacement();
}

void AFirstPersonPlayerController::ServerNotifyArenaPlacement_Implementation(uint32 Generation,
	uint32 ReconnectRequestId, uint32 Revision, bool bReady, APawn* ConfirmedPawn)
{
	if (AOutlierGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		Mode->OnClientArenaPlacementReady(this, Generation, ReconnectRequestId, Revision, bReady, ConfirmedPawn);
	}
}

void AFirstPersonPlayerController::ClientReleaseArenaPlacement_Implementation(uint32 Generation, uint32 Revision)
{
	if (bClientGameplayReloadFailed || bClientArenaExitPrepared || Generation != PendingGameplayGeneration
		|| Revision == 0 || Revision != ClientArenaPlacement.Revision)
	{
		return;
	}
	if (bClientArenaPlacementInputLocked)
	{
		ClientArenaPlacementReleaseRevision = Revision;
		UpdateClientArenaPlacement();
	}
	else if (ClientArenaPlacementReleaseRevision == Revision
		&& ClientArenaPlacementPawn.IsValid() && ClientArenaPlacementPawn.Get() == GetPawn())
	{
		ServerNotifyArenaPlacementReleased(Generation, PendingArenaReconnectRequestId, Revision, GetPawn());
	}
}

void AFirstPersonPlayerController::ServerNotifyArenaPlacementReleased_Implementation(
	uint32 Generation, uint32 ReconnectRequestId, uint32 Revision, APawn* ReleasedPawn)
{
	if (AOutlierGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		Mode->OnClientArenaPlacementReleased(this, Generation, ReconnectRequestId, Revision, ReleasedPawn);
	}
}

void AFirstPersonPlayerController::UpdateClientArenaPlacement(bool bFromWatchdog)
{
	if (!bClientArenaPlacementInputLocked || !bClientArenaReadyReported || ClientArenaPlacement.Revision == 0)
	{
		return;
	}
	// Listen 호스트의 로컬 RPC는 서버 호출 안에서 즉시 실행된다. 배치 배포·Possess가 끝난
	// 뒤 기존 감시 루프에서 확인을 보고해, 아직 순회 중인 서버 대기 목록을 변경하지 않는다.
	if (HasAuthority() && !bFromWatchdog)
	{
		return;
	}
	TArray<FArenaTransitionPlacementPart> Parts;
	TArray<TWeakObjectPtr<AActor>> Instances;
	FString PendingTarget;
	bool bHoldForTest = false;
#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
	if (const IConsoleVariable* Hold = IConsoleManager::Get().FindConsoleVariable(TEXT("Outlier.Test.HoldArenaPlacement")))
	{
		bHoldForTest = Hold->GetBool();
	}
	if (bHoldForTest)
	{
		PendingTarget = TEXT("TestDelayedPlacement");
	}
#endif
	bool bReady = !bHoldForTest && OutlierArenaTransitionPlacement::ReadTargets(*GetWorld(), ClientArenaPlacement.Targets,
		Parts, PendingTarget, &Instances)
		&& OutlierArenaTransitionPlacement::Matches(ClientArenaPlacement.Parts, Parts, PendingTarget);
	// 새 Pawn을 받은 뒤에는 로컬 충돌 월드에서도 해당 역할의 스폰 위치를 확인한다.
	const APawn* PlacementPawn = ClientArenaPlacementPawn.Get();
	if (bReady && PlacementPawn && !ClientArenaPlacement.Targets.IsEmpty()
		&& !OutlierArenaTransitionPlacement::IsSpawnCapsuleReady(*PlacementPawn, PlacementPawn->GetActorLocation()))
	{
		PendingTarget = TEXT("SpawnCapsule");
		bReady = false;
	}
	if (bReady && bClientArenaPlacementReady && Instances != ClientArenaPlacementInstances)
	{
		PendingTarget = TEXT("InstanceChanged");
		bReady = false;
	}
	if (!bReady && ClientArenaPlacementPendingReason != PendingTarget)
	{
		OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Client] Waiting Gen=%u Target=%s"),
			PendingGameplayGeneration, *PendingTarget);
		ClientArenaPlacementPendingReason = MoveTemp(PendingTarget);
	}
	if (bReady != bClientArenaPlacementReady)
	{
		bClientArenaPlacementReady = bReady;
		bClientArenaPlacementPossessionSent = false;
		ClientArenaPlacementInstances = bReady ? MoveTemp(Instances) : TArray<TWeakObjectPtr<AActor>>{};
		if (!HasAuthority() || !bReady)
		{
			ServerNotifyArenaPlacement(PendingGameplayGeneration, PendingArenaReconnectRequestId,
				ClientArenaPlacement.Revision, bReady, nullptr);
		}
	}
	if (!bReady || !ClientArenaPlacementPawn.IsValid() || ClientArenaPlacementPawn.Get() != GetPawn())
	{
		return;
	}
	if (!bClientArenaPlacementPossessionSent)
	{
		// 서버가 두 Pawn의 실제 도착도 확인할 때까지 입력과 로딩 화면을 유지한다.
		bClientArenaPlacementPossessionSent = true;
		OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Client] ConfirmPawn Gen=%u Revision=%u Request=%u PC=%s Pawn=%s"),
			PendingGameplayGeneration, ClientArenaPlacement.Revision, PendingArenaReconnectRequestId,
			*GetNameSafe(this), *GetNameSafe(ClientArenaPlacementPawn.Get()));
		ServerNotifyArenaPlacement(PendingGameplayGeneration, PendingArenaReconnectRequestId,
			ClientArenaPlacement.Revision, true, ClientArenaPlacementPawn.Get());
	}
	if (ClientArenaPlacementReleaseRevision == ClientArenaPlacement.Revision)
	{
		APawn* NewPawn = ClientArenaPlacementPawn.Get();
		ClientArenaPlacementOriginalStartAt = ClientGameplayReloadStartedAt;
		bClientArenaPlacementInputLocked = false;
		SetInitialCheckpointRestoreBlackout(false);
		ApplyLocalArenaPossessionPresentation(NewPawn);
		OUTLIER_LOG(Core, LogTemp, Display, TEXT("[ArenaPlacement][Client] ReleaseApplied Gen=%u Revision=%u Request=%u PC=%s"),
			PendingGameplayGeneration, ClientArenaPlacement.Revision, PendingArenaReconnectRequestId, *GetNameSafe(this));
		ServerNotifyArenaPlacementReleased(PendingGameplayGeneration, PendingArenaReconnectRequestId,
			ClientArenaPlacement.Revision, NewPawn);
	}
}

bool AFirstPersonPlayerController::IsArenaPlacementInputLocked() const
{
	const AOutlierGameMode* Mode = HasAuthority() && GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr;
	return bClientArenaPlacementInputLocked || (Mode && Mode->IsArenaGameplayTransitionLocked());
}

bool AFirstPersonPlayerController::IsMoveInputIgnored() const
{
	// ClientRestart가 엔진 입력 카운터를 초기화해도 페어의 준비 잠금을 유지한다.
	return bClientArenaPlacementInputLocked || Super::IsMoveInputIgnored();
}

bool AFirstPersonPlayerController::IsLookInputIgnored() const
{
	return bClientArenaPlacementInputLocked || Super::IsLookInputIgnored();
}

void AFirstPersonPlayerController::ResetClientArenaPlacement()
{
	bClientArenaPlacementInputLocked = false;
	ClientArenaPlacement = {};
	ClientArenaPlacementInstances.Reset();
	ClientArenaPlacementPawn.Reset();
	ClientArenaPlacementReleaseRevision = 0;
	ClientArenaPlacementOriginalStartAt = 0.0;
	bClientArenaPlacementReady = false;
	bClientArenaPlacementPossessionSent = false;
	ClientArenaPlacementPendingReason.Reset();
}

void AFirstPersonPlayerController::ServerNotifyArenaGameplayUnloaded_Implementation(
	uint32 GameplayGeneration)
{
	if (AOutlierGameMode* GameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GameMode->OnClientArenaGameplayUnloaded(this, GameplayGeneration);
	}
}

void AFirstPersonPlayerController::ClientRetryArenaGameplayReload_Implementation(
	uint32 GameplayGeneration)
{
	if (bClientArenaExitPrepared || GameplayGeneration != PendingGameplayGeneration || bClientGameplayReloadFailed)
	{
		return;
	}
	if (bClientArenaPlacementInputLocked && ClientArenaPlacementPawn.IsValid()
		&& ClientArenaPlacementPawn.Get() == GetPawn())
	{
		// 이미 받은 Pawn은 유지하고 현재 리비전에서 로컬 충돌을 다시 확인한 뒤 보고한다.
		bClientArenaPlacementPossessionSent = false;
		UpdateClientArenaPlacement();
		return;
	}
	if (bClientArenaReadyReported)
	{
		ServerNotifyArenaReady(GameplayGeneration, PendingArenaReconnectRequestId);
		return;
	}
	ContinueClientGameplayReload();
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	if (!ArenaSubsystem)
	{
		return;
	}
	if (ArenaSubsystem->IsGameplayReloadStalled(GameplayGeneration))
	{
		ArenaSubsystem->RetryStalledGameplayReload(GameplayGeneration);
	}
	if (ArenaSubsystem->IsGameplayReloadUnloaded(GameplayGeneration))
	{
		ServerNotifyArenaGameplayUnloaded(GameplayGeneration);
	}
}

void AFirstPersonPlayerController::ServerNotifyArenaGameplayReloadFailed_Implementation(uint32 GameplayGeneration)
{
	if (AOutlierGameMode* GameMode = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
	{
		GameMode->OnClientArenaGameplayReloadFailed(this, GameplayGeneration);
	}
}

void AFirstPersonPlayerController::ClientPrepareForArenaStart_Implementation(
	FVector InSpawnLocation)
{
	ApplyServerArenaSpawnLocation(InSpawnLocation);
	PendingGameplayGeneration = 0;
	PendingArenaReconnectRequestId = 0;
	bHasPendingArenaRequest = true;
	bWaitingForArenaStart = true;
	if (UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr)
	{
		ArenaSubsystem->EnsureArenaLoaded();
	}
	TryNotifyArenaStartReady();
}

void AFirstPersonPlayerController::ClientPrepareForInitialCheckpointRestore_Implementation()
{
	if (!IsLocalController() || bClientArenaExitPrepared || bClientGameplayReloadFailed)
	{
		return;
	}

	AddCameraBlackoutReason(ECameraBlackoutReason::LevelLoad);
	SetInitialCheckpointRestoreBlackout(true);
}

void AFirstPersonPlayerController::SetInitialCheckpointRestoreBlackout(bool bEnabled)
{
	if (bClientAwaitingInitialCheckpointPlacement == bEnabled)
	{
		return;
	}

	// 서브레벨 리로드가 인트로를 정리해도 HUD 가림은 배치 해제 또는 Arena 이탈까지 남는다.
	bClientAwaitingInitialCheckpointPlacement = bEnabled;
	SetViewportTransitionCover(bEnabled, InitialCheckpointRestoreCover, InitialCheckpointRestoreViewport);
}

void AFirstPersonPlayerController::ClientPrepareArenaIntro_Implementation(const FGuid& IntroId)
{
	if (auto* Cinematic = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
		Cinematic->PrepareInitialIntro(this, IntroId);
}

void AFirstPersonPlayerController::ClientStartArenaIntro_Implementation(const FGuid& IntroId)
{
	if (auto* Cinematic = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
		Cinematic->StartCinematic(IntroId);
}

void AFirstPersonPlayerController::ClientCompleteArenaIntro_Implementation(const FGuid& IntroId)
{
	if (auto* Cinematic = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
		Cinematic->CompleteCinematic(IntroId);
}

void AFirstPersonPlayerController::ClientReleaseArenaIntro_Implementation(const FGuid& IntroId)
{
	if (auto* Cinematic = GetLocalPlayer() ? GetLocalPlayer()->GetSubsystem<UOutlierCinematicSubsystem>() : nullptr)
		Cinematic->ReleaseCinematic(IntroId);
}

void AFirstPersonPlayerController::ServerNotifyCinematic_Implementation(const FOutlierCinematicContext& Context)
{
	if (auto* GM = GetWorld() ? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr)
		GM->HandleCinematicContext(this, Context);
}

void AFirstPersonPlayerController::TryNotifyArenaStartReady()
{
	if (!bWaitingForArenaStart || !IsLocalController() || !bHasPendingArenaRequest
		|| ClientArenaContentTickerHandle.IsValid())
	{
		return;
	}
	ClientArenaReadyStableFrames = 0;
	ClientArenaContentTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
		FTickerDelegate::CreateUObject(
			this, &AFirstPersonPlayerController::TickClientArenaContentReady));
}

bool AFirstPersonPlayerController::TickClientArenaContentReady(float DeltaTime)
{
	constexpr int32 RequiredStableFrames = 3;
	constexpr double WatchdogTimeoutSeconds = 10.0;
	UOutlierArenaSubsystem* ArenaSubsystem = GetWorld()
		? GetWorld()->GetSubsystem<UOutlierArenaSubsystem>() : nullptr;
	const bool bContentReady = ArenaSubsystem && (bUseListenStageBootstrapForAck
		? ArenaSubsystem->IsArenaStartContentReady() : ArenaSubsystem->IsArenaContentReady());
	const bool bReady = bWaitingForArenaStart && IsLocalController() && bHasPendingArenaRequest && bContentReady;
	if (!bReady)
	{
		ClientArenaReadyStableFrames = 0;
		ClientArenaWaitSeconds += DeltaTime;
		if (ClientArenaWaitSeconds >= WatchdogTimeoutSeconds)
		{
			ClientArenaWaitSeconds = 0.0;
			UE_LOG(LogTemp, Error,
				TEXT("[ArenaLevels] Client content wait stalled Generation=%u ContentReady=%d Phase=%d"),
				PendingGameplayGeneration,
				bContentReady ? 1 : 0,
				ArenaSubsystem ? static_cast<int32>(ArenaSubsystem->GetGameplayReloadPhase()) : -1);
			if (PendingGameplayGeneration == 0 && ArenaSubsystem)
			{
				ArenaSubsystem->EnsureArenaLoaded();
			}
		}
		return true;
	}
	if (++ClientArenaReadyStableFrames < RequiredStableFrames)
	{
		return true;
	}
	bWaitingForArenaStart = false;
	bHasPendingArenaRequest = false;
	bUseListenStageBootstrapForAck = false;
	bClientArenaReadyReported = true;
	ClientArenaReadyStableFrames = 0;
	ClientArenaWaitSeconds = 0.0;
	ClientArenaContentTickerHandle.Reset();
	if (PendingGameplayGeneration != 0)
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[ArenaReload][Client] SendReadyACK PC=%s Gen=%u TotalMs=%.1f StableFrames=%d"),
			*GetNameSafe(this), PendingGameplayGeneration,
			ClientGameplayReloadStartedAt > 0.0
				? (FPlatformTime::Seconds() - ClientGameplayReloadStartedAt) * 1000.0 : -1.0,
			RequiredStableFrames);
	}
#if !UE_BUILD_SHIPPING
	if (PendingGameplayGeneration == 0 && PendingArenaReconnectRequestId == 0
		&& FParse::Param(FCommandLine::Get(), TEXT("OutlierArenaEntryTiming")))
	{
		UE_LOG(LogTemp, Display, TEXT("[ArenaEntryTiming] ReadyACK Seconds=%.6f"), FPlatformTime::Seconds());
	}
#endif
	ServerNotifyArenaReady(PendingGameplayGeneration, PendingArenaReconnectRequestId);
	UpdateClientArenaPlacement();
	return false;
}

void AFirstPersonPlayerController::ClearClientArenaContentWait()
{
	if (ClientArenaContentTickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ClientArenaContentTickerHandle);
		ClientArenaContentTickerHandle.Reset();
	}
	ClientArenaReadyStableFrames = 0;
	ClientArenaWaitSeconds = 0.0;
	bWaitingForArenaStart = false;
	bHasPendingArenaRequest = false;
	bUseListenStageBootstrapForAck = false;
}

bool AFirstPersonPlayerController::TickClientGameplayReloadWatchdog(float DeltaTime)
{
	(void)DeltaTime;
	if (bClientGameplayReloadFailed || ClientGameplayReloadStartedAt <= 0.0)
	{
		ClientGameplayReloadWatchdogHandle.Reset();
		return false;
	}
	// 목록 준비가 표시 완료보다 먼저 끝나는 재접속은 OnArenaShown 없이도 다음 단계로 진행한다.
	if (bClientReloadBootstrapPending) ContinueClientGameplayReload();
	UpdateClientArenaPlacement(/*bFromWatchdog=*/true);
	if (ClientGameplayReloadStartedAt <= 0.0)
	{
		return false;
	}
	const UOutlierArenaSettings* Settings = GetDefault<UOutlierArenaSettings>();
	const double Timeout = PendingGameplayGeneration != 0
		? (Settings ? FMath::Max(Settings->ArenaGameplayReloadFailureSeconds, 1.0f) : 60.0)
		: (Settings ? FMath::Max(Settings->ArenaWorkerReconnectGraceSeconds, 1.0f) : 30.0);
	if (FPlatformTime::Seconds() - ClientGameplayReloadStartedAt >= Timeout)
	{
		// Arena bootstrap, Ready ACK 이후의 Possess 대기도 같은 최초 마감 안에 포함한다.
		ClientGameplayReloadWatchdogHandle.Reset();
		FailClientGameplayReload(TEXT("Gameplay reload exceeded the total recovery deadline."));
		return false;
	}
	return true;
}

void AFirstPersonPlayerController::ClearClientGameplayReloadWatchdog()
{
	if (ClientGameplayReloadWatchdogHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(ClientGameplayReloadWatchdogHandle);
		ClientGameplayReloadWatchdogHandle.Reset();
	}
	ClientGameplayReloadStartedAt = 0.0;
}

void AFirstPersonPlayerController::FailClientGameplayReload(const FString& Reason)
{
	if (bClientGameplayReloadFailed) return;
	ServerNotifyArenaGameplayReloadFailed(PendingGameplayGeneration);
	UOutlierGameInstance* GI = Cast<UOutlierGameInstance>(GetGameInstance());
	const bool bReturnToLobby = GI && GI->ShouldReturnToLobbyAfterRecoveryFailure();
	ClientArenaRecoveryFailed_Implementation(bReturnToLobby, Reason);
}

void AFirstPersonPlayerController::ServerOpenInGameSetting_Implementation()
{
	AOutlierGameMode* GameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>() : nullptr;
	if (!GameMode || !InGameSettingWidgetClass)
	{
		return;
	}

	AShooterCharacter* ShooterCharacter = nullptr;
	APartnerCharacter* PartnerCharacter = nullptr;
	ResolvePairCharactersForController(this, ShooterCharacter, PartnerCharacter);
	AFirstPersonPlayerController* ShooterController = ShooterCharacter
		? Cast<AFirstPersonPlayerController>(ShooterCharacter->GetController()) : nullptr;
	AFirstPersonPlayerController* PartnerController = PartnerCharacter
		? Cast<AFirstPersonPlayerController>(PartnerCharacter->GetController()) : nullptr;
	AFirstPersonPlayerController* OtherController = ShooterController == this
		? PartnerController : ShooterController;

	const AOutlierPlayerState* RequestingPlayerState = GetPlayerState<AOutlierPlayerState>();
	AActor* PausingCharacter = GetPawn();
	if (RequestingPlayerState && RequestingPlayerState->IsShooterPlayer() && ShooterCharacter)
	{
		PausingCharacter = ShooterCharacter;
	}
	else if (RequestingPlayerState && RequestingPlayerState->IsPartnerPlayer() && PartnerCharacter)
	{
		PausingCharacter = PartnerCharacter;
	}

	GameMode->BeginSettingsPause(this, PausingCharacter, OtherController);
}

void AFirstPersonPlayerController::ShowInGameSettingFromServer(
	AActor* LayerOwner, bool bShowSettings)
{
	if (!HasAuthority() || !LayerOwner || !InGameSettingWidgetClass)
	{
		return;
	}
	const UInGameSettingWidget* SettingDefault =
		InGameSettingWidgetClass->GetDefaultObject<UInGameSettingWidget>();
	const TSubclassOf<UUserWidget> WidgetClass = bShowSettings
		? TSubclassOf<UUserWidget>(InGameSettingWidgetClass)
		: TSubclassOf<UUserWidget>(SettingDefault->GetInGamePauseWidgetClass());
	if (!WidgetClass)
	{
		return;
	}

	if (bShowSettings)
	{
		const AOutlierGameMode* GameMode = GetWorld()->GetAuthGameMode<AOutlierGameMode>();
		ConfigureCheckpointRestartFromServer(
			GameMode && GameMode->CanControllerRequestCheckpointRestart(this));
	}

	// 같은 정지 세션의 소유자를 계속 사용해 이전 화면과 키 힌트를 먼저 제거한다.
	// 이 함수는 상태가 바뀐 플레이어에게만 호출하므로 상대의 상세 설정은 건드리지 않는다.
	PopInGameSettingLayerFromController(this, LayerOwner);
	FUILayerPushRequest Request;
	Request.WidgetClass = WidgetClass;
	Request.LayerTag = UILayerTags::GameMenu();
	Request.InputModeTag = FirstPersonInputModeTags::UI();
	Request.RequestOwner = LayerOwner;
	AShooterCharacter* ShooterCharacter = nullptr;
	APartnerCharacter* PartnerCharacter = nullptr;
	ResolvePairCharactersForController(this, ShooterCharacter, PartnerCharacter);
	Request.ContextActors = { ShooterCharacter, PartnerCharacter, LayerOwner };
	Request.FocusTarget = bShowSettings ? EUILayerFocusTarget::Widget : EUILayerFocusTarget::None;
	Request.bShowCursor = bShowSettings;
	Request.bReceivesInput = true;
	PushUILayerToController(this, Request);
}

void AFirstPersonPlayerController::ServerCloseInGameSetting_Implementation()
{
	AOutlierGameMode* OutlierGameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>()
		: nullptr;
	// 늦게 도착한 설정 닫기 요청이 GameOver 정지를 해제하지 않도록 소유 흐름을 먼저 확인한다.
	if (OutlierGameMode && OutlierGameMode->IsGameOverSelectionActive())
	{
		return;
	}
	if (OutlierGameMode && OutlierGameMode->HandleCheckpointRestartEscape(this))
	{
		return;
	}

	if (OutlierGameMode)
	{
		OutlierGameMode->EndSettingsPause(this);
	}
}

void AFirstPersonPlayerController::ServerRequestLeaveGame_Implementation(bool bQuitAfterLeave)
{
	AOutlierGameMode* OutlierGameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>()
		: nullptr;
	if (!OutlierGameMode || !OutlierGameMode->HandleExplicitPlayerLeave(this, bQuitAfterLeave))
	{
		ConfirmExplicitLeaveFromServer(false, bQuitAfterLeave);
	}
}

void AFirstPersonPlayerController::ServerRequestCheckpointRestart_Implementation()
{
	if (AOutlierGameMode* OutlierGameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>()
		: nullptr)
	{
		OutlierGameMode->RequestCheckpointRestart(this);
	}
}

void AFirstPersonPlayerController::ServerRespondCheckpointRestart_Implementation(
	bool bApprove)
{
	if (AOutlierGameMode* OutlierGameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>()
		: nullptr)
	{
		OutlierGameMode->RespondCheckpointRestart(this, bApprove);
	}
}

void AFirstPersonPlayerController::ServerCancelCheckpointRestart_Implementation()
{
	if (AOutlierGameMode* OutlierGameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>()
		: nullptr)
	{
		OutlierGameMode->CancelCheckpointRestart(this);
	}
}

void AFirstPersonPlayerController::RegisterCurrentPawnWithPlayerState()
{
	if (!HasAuthority())
	{
		return;
	}

	AShooterCharacter* ShooterCharacter = Cast<AShooterCharacter>(GetPawn());
	APartnerCharacter* PartnerCharacter = Cast<APartnerCharacter>(GetPawn());
	AOutlierPlayerState* OutlierPlayerState = GetPlayerState<AOutlierPlayerState>();
	if (!OutlierPlayerState)
	{
		if (ShooterCharacter || PartnerCharacter)
		{
			UE_LOG(LogTemp, Warning, TEXT("[OutlierInputDebug] RegisterCurrentPawnWithPlayerState failed: PlayerState null PC=%s"), *GetNameSafe(this));
		}
		return;
	}

	// Temporary enemy possession retains the registered partner pawn and role.
	if (ShooterCharacter)
	{
		OutlierPlayerState->SetPlayerRole(EOutlierPlayerRole::Shooter);
		OutlierPlayerState->SetShooterCharacter(ShooterCharacter);
	}
	else if (PartnerCharacter)
	{
		OutlierPlayerState->SetPlayerRole(EOutlierPlayerRole::Partner);
		OutlierPlayerState->SetPartnerCharacter(PartnerCharacter);
	}
	if (AOutlierGameMode* GameMode = GetWorld()
		? GetWorld()->GetAuthGameMode<AOutlierGameMode>()
		: nullptr)
	{
		GameMode->RefreshPairLinks(OutlierPlayerState);
	}
}

void AFirstPersonPlayerController::ControlMainWidget(bool InFlag) const
{
	if (!IsLocalController())
	{
		return;
	}

	if (ShooterUIInstance)
	{
		// 해킹 및 EMP 취소 후 HUD를 복원할 때도 슈트 획득 조건을 적용한다.
		const AOutlierPlayerState* OutlierPlayerState = GetPlayerState<AOutlierPlayerState>();
		const bool bSuitAcquired = OutlierPlayerState && OutlierPlayerState->GetAcquiredSuit();
		ShooterUIInstance->ModulesControl(InFlag && bSuitAcquired);
	}
}

void FHudWidgetCollapseState::Apply(UWidget* Widget, bool bShow)
{
	if (!Widget)
	{
		return;
	}

	if (!bShow && !bCollapsed)
	{
		VisibilityBeforeCollapse = Widget->GetVisibility();
		Widget->SetVisibility(ESlateVisibility::Collapsed);
		bCollapsed = true;
	}
	else if (bShow && bCollapsed)
	{
		Widget->SetVisibility(VisibilityBeforeCollapse);
		bCollapsed = false;
	}
}

void AFirstPersonPlayerController::CollapseMainWidgetForDeath()
{
	bHudHiddenForDeath = true;
	if (IsLocalController())
	{
		if (UActorBasedWidgetSubsystem* Subsystem = GetWorld()->GetSubsystem<UActorBasedWidgetSubsystem>())
		{
			Subsystem->DismissRegisteredWidgets();
		}
	}
	// 튜토리얼 보이스는 자막과 함께 끝난다. 중단된 체인은 리스폰 후 재개하지 않고 버린다.
	if (UOutlierAudioSubsystem* Audio = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>() : nullptr)
	{
		Audio->StopLocalVoices(GetLocalPlayer());
	}
	if (ULocalPlayerUISubSystem* UISubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerUISubSystem>()
		: nullptr)
	{
		UISubsystem->SetTransientWidgetsSuppressed(true);
	}
	RefreshHudVisibility();
}

void AFirstPersonPlayerController::RestoreMainWidgetAfterDeath()
{
	bHudHiddenForDeath = false;
	if (ULocalPlayerUISubSystem* UISubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<ULocalPlayerUISubSystem>()
		: nullptr)
	{
		UISubsystem->SetTransientWidgetsSuppressed(HasCameraBlackoutReason(ECameraBlackoutReason::PresetTransition));
	}
	RefreshHudVisibility();
}

void AFirstPersonPlayerController::RefreshHudVisibility()
{
	if (IsHudHiddenForDeath() || IsEndingPresentationActive())
	{
		ClearDeveloperHitPresentation();
	}
	const bool bWasCollapsed = MainWidgetCollapseState.bCollapsed;
	MainWidgetCollapseState.Apply(ShooterUIInstance, ShouldShowMainWidget());
	RefreshPairMarkerPresentation();
	if (bWasCollapsed != MainWidgetCollapseState.bCollapsed && GetLocalPlayer())
	{
		// 사망/Partner 빙의로 HUD 루트만 접혀도, 닫기/복귀 시점에 과거 잔상을 버린다.
		if (ULocalPlayerUISubSystem* UI = GetLocalPlayer()->GetSubsystem<ULocalPlayerUISubSystem>())
			UI->RefreshVitalityPresentation();
	}
}

bool AFirstPersonPlayerController::ShouldShowMainWidget() const
{
	return !bHudHiddenForDeath && !HasCameraBlackoutReason(ECameraBlackoutReason::PresetTransition);
}

void AFirstPersonPlayerController::RefreshPostProcessState()
{
	
}

// Owning RPC transport only; the volume owns the local sequence and its lifetime.
void AFirstPersonPlayerController::ClientStartPassageFade_Implementation(
	ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId, FOutlierScreenTransitionTiming Timing)
{
	if (!IsLocalController() || !IsValid(Volume) || Volume->GetWorld() != GetWorld()
		|| LocalSuitTransitionId.IsValid() || LocalElevatorExecutionId.IsValid()) return;
	Volume->StartLocalPassageFade(this, ExecutionId, Timing);
}

void AFirstPersonPlayerController::ServerNotifyPassageCovered_Implementation(
	ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId)
{
	if (HasAuthority() && IsValid(Volume) && Volume->GetWorld() == GetWorld())
		Volume->NotifyScreenCovered(this, ExecutionId);
}

void AFirstPersonPlayerController::ClientRevealPassage_Implementation(
	ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId, FVector Destination)
{
	if (IsLocalController() && IsValid(Volume) && Volume->GetWorld() == GetWorld())
		Volume->RevealLocalPassage(this, ExecutionId, Destination);
}

void AFirstPersonPlayerController::ClientClearPassageFade_Implementation(
	ATuto_PassageTransitionVolume* Volume, FGuid ExecutionId)
{
	if (IsLocalController() && IsValid(Volume) && Volume->GetWorld() == GetWorld())
		Volume->CancelLocalPassage(this, ExecutionId);
}

void AFirstPersonPlayerController::ClearVitalitySources()
{
	if (AOutlierPlayerState* State = VitalityPlayerState.Get())
		State->OnPlayerCharactersChanged.Remove(VitalityCharactersHandle);
	VitalityCharactersHandle.Reset();
	VitalityPlayerState.Reset();
	for (int32 Index = 0; Index < 2; ++Index)
	{
		if (UOutlierAbilitySystemComponent* Source = VitalitySources[Index].Get())
			Source->OnVitalityPresentationChanged.Remove(VitalitySourceHandles[Index]);
		VitalitySources[Index].Reset();
		VitalitySourceHandles[Index].Reset();
	}
	GetWorldTimerManager().ClearTimer(VitalityFlushTimer);
	PendingVitalityUpdates.Reset();
}

void AFirstPersonPlayerController::RefreshVitalitySources(AOutlierPlayerState* State)
{
	if (!HasAuthority() || !State || State != VitalityPlayerState.Get()) return;
	AShooterCharacter* Shooter = State->GetShooterCharacter();
	APartnerCharacter* Partner = State->GetPartnerCharacter();
	UOutlierAbilitySystemComponent* Sources[] = {
		Shooter ? Cast<UOutlierAbilitySystemComponent>(Shooter->GetAbilitySystemComponent()) : nullptr,
		Partner ? Cast<UOutlierAbilitySystemComponent>(Partner->GetAbilitySystemComponent()) : nullptr
	};
	for (int32 SourceIndex = 0; SourceIndex < 2; ++SourceIndex)
	{
		UOutlierAbilitySystemComponent* Source = Sources[SourceIndex];
		if (VitalitySources[SourceIndex].Get() == Source &&
			(Source || (!VitalitySourceHandles[SourceIndex].IsValid()
				&& VitalityGenerations[SourceIndex == 0 ? 0 : 2] != 0))) continue;
		if (UOutlierAbilitySystemComponent* Previous = VitalitySources[SourceIndex].Get())
			Previous->OnVitalityPresentationChanged.Remove(VitalitySourceHandles[SourceIndex]);
		VitalitySources[SourceIndex] = Source;
		VitalitySourceHandles[SourceIndex].Reset();
		const int32 FirstChannel = SourceIndex == 0 ? 0 : 2;
		const int32 LastChannel = SourceIndex == 0 ? 1 : 2;
		for (int32 Channel = FirstChannel; Channel <= LastChannel; ++Channel)
		{
			++VitalityGenerations[Channel];
			VitalitySequences[Channel] = 0;
		}
		TArray<FOutlierVitalityPresentationUpdate> Snapshots;
		if (Source)
		{
			Source->GetVitalityPresentationSnapshot(Snapshots);
			VitalitySourceHandles[SourceIndex] = Source->OnVitalityPresentationChanged.AddUObject(
				this, &ThisClass::QueueVitalityPresentation);
		}
		else
		{
			// 원본이 사라진 채널도 새 세대의 0 스냅샷으로 잔상과 이전 캐시를 지운다.
			for (int32 Channel = FirstChannel; Channel <= LastChannel; ++Channel)
			{
				FOutlierVitalityPresentationUpdate Empty;
				Empty.Channel = static_cast<EOutlierVitalityChannel>(Channel);
				Empty.Policy = EOutlierVitalityUpdatePolicy::Immediate;
				Empty.bSnapshot = true;
				Snapshots.Add(Empty);
			}
		}
		for (const FOutlierVitalityPresentationUpdate& Snapshot : Snapshots) QueueVitalityPresentation(Snapshot);
	}
}

void AFirstPersonPlayerController::QueueVitalityPresentation(const FOutlierVitalityPresentationUpdate& Update)
{
	if (!HasAuthority()) return;
	const int32 Channel = static_cast<int32>(Update.Channel);
	if (Channel < 0 || Channel >= 3) return;
	FOutlierVitalityPresentationUpdate OrderedUpdate = Update;
	OrderedUpdate.Generation = VitalityGenerations[Channel];
	OrderedUpdate.Sequence = ++VitalitySequences[Channel];
	if (Update.Channel == EOutlierVitalityChannel::PartnerHealth)
	{
		OUTLIER_LOG(Core, LogTemp, Display,
			TEXT("[PartnerHP][ServerQueue] PC=%s World=%s Source=%s HP=%.2f/%.2f Gen=%u Seq=%u Snapshot=%d Policy=%d"),
			*GetNameSafe(this), *GetNameSafe(GetWorld()), *GetNameSafe(Update.Source.Get()),
			Update.Current, Update.Maximum, OrderedUpdate.Generation, OrderedUpdate.Sequence,
			Update.bSnapshot, static_cast<int32>(Update.Policy));
	}
	PendingVitalityUpdates.Add(OrderedUpdate);
	// 같은 프레임은 RPC 하나로 묶되, 소모/피격의 원인과 순서는 합치거나 덮어쓰지 않는다.
	if (!VitalityFlushTimer.IsValid())
		VitalityFlushTimer = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::FlushVitalityPresentation);
}

void AFirstPersonPlayerController::FlushVitalityPresentation()
{
	VitalityFlushTimer.Invalidate();
	if (PendingVitalityUpdates.IsEmpty()) return;
	ClientApplyVitalityPresentation(PendingVitalityUpdates);
	PendingVitalityUpdates.Reset();
}

void AFirstPersonPlayerController::ClientApplyVitalityPresentation_Implementation(
	const TArray<FOutlierVitalityPresentationUpdate>& Updates)
{
	for (const FOutlierVitalityPresentationUpdate& Update : Updates)
	{
		if (Update.Channel == EOutlierVitalityChannel::PartnerHealth)
		{
			OUTLIER_LOG(Core, LogTemp, Display,
				TEXT("[PartnerHP][ClientRPC] PC=%s World=%s LocalPlayer=%s Source=%s HP=%.2f/%.2f Gen=%u Seq=%u"),
				*GetNameSafe(this), *GetNameSafe(GetWorld()), *GetNameSafe(GetLocalPlayer()),
				*GetNameSafe(Update.Source.Get()), Update.Current, Update.Maximum, Update.Generation, Update.Sequence);
		}
	}
	if (ULocalPlayer* LocalPlayer = GetLocalPlayer())
	{
		if (ULocalPlayerUISubSystem* UI = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
			for (const FOutlierVitalityPresentationUpdate& Update : Updates) UI->ApplyVitalityPresentation(Update);
	}
}

void AFirstPersonPlayerController::ReceivedPlayer()
{
	Super::ReceivedPlayer();
	BindPairMarkerSources(GetPlayerState<AOutlierPlayerState>());
	// Listen 전환에서는 최초 서버 Snapshot보다 LocalPlayer 연결이 늦을 수 있다.
	if (ULocalPlayer* LocalPlayer = GetLocalPlayer())
	{
		// Listen 호스트는 BeginPlay 시점에 LocalPlayer가 없을 수 있어 여기서도 레벨 로드 암전을 건다.
		if (!GetPawn())
		{
			AddCameraBlackoutReason(ECameraBlackoutReason::LevelLoad);
		}
		// Controller 교체는 세대 번호의 새 시작점이다. 이전 Controller의 캐시는 이어받지 않는다.
		if (ULocalPlayerUISubSystem* UI = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
			UI->ResetVitalityPresentation();
		ServerRequestVitalitySnapshot();
	}
}

void AFirstPersonPlayerController::ServerRequestVitalitySnapshot_Implementation()
{
	if (!VitalityPlayerState.IsValid()) InitializeOutlierPlayerState();
	if (!VitalityPlayerState.IsValid()) return;
	RefreshVitalitySources(VitalityPlayerState.Get());
	for (int32 SourceIndex = 0; SourceIndex < 2; ++SourceIndex)
	{
		if (UOutlierAbilitySystemComponent* Source = VitalitySources[SourceIndex].Get())
		{
			TArray<FOutlierVitalityPresentationUpdate> Snapshots;
			Source->GetVitalityPresentationSnapshot(Snapshots);
			for (const FOutlierVitalityPresentationUpdate& Snapshot : Snapshots) QueueVitalityPresentation(Snapshot);
		}
	}
}
