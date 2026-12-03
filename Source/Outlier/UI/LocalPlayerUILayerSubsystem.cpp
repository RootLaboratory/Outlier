#include "UI/LocalPlayerUILayerSubsystem.h"
#include "Audio/OutlierAudioFeedback.h"
#include "Audio/OutlierAudioSubsystem.h"
#include "Engine/GameInstance.h"

#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/PanelWidget.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "FrontendPlayerController.h"
#include "Input/ControllerInputConfig.h"
#include "InputAction.h"
#include "MainUIBase.h"
#include "LocalPlayerPostProcessSubsystem.h"
#include "UI/InGamePauseWidget.h"
#include "UI/DeveloperConvenienceWidget.h"
#include "UI/InGameSettingWidget.h"
#include "UI/UpgradeMachineWidget.h"
#include "UI/UILayerGameplayTags.h"
#include "UI/UILayerContextReceiver.h"
#include "UI/UILayerInputReceiver.h"
#include "UI/UILayerKeyHintWidget.h"
#include "UI/UILayerRootWidget.h"
#include "Widgets/SViewport.h"

namespace
{
	// 레이어 입력 우선순위. 값이 클수록 입력을 먼저 가져간다.
	// Gameplay 는 알 수 없는 태그가 들어왔을 때의 기본값도 겸한다.
	constexpr int32 SystemLayerPriority = 400;
	constexpr int32 ModalLayerPriority = 300;
	constexpr int32 GameMenuLayerPriority = 200;
	constexpr int32 GameplayLayerPriority = 100;

	// Backdrop 은 HUD 아래에 깔리는 연출 전용이라 입력 경쟁에서 항상 진다.
	constexpr int32 BackdropLayerPriority = 50;

	// HUD(MainUI)는 뷰포트 ZOrder 0 에 붙는다.
	// 스택 루트는 그 위, Backdrop 루트는 그 아래에 놓여 HUD 를 사이에 둔다.
	// 음수를 쓰되 -1 은 피한다. 최종적으로 SOverlay::AddSlot(ZOrder) 까지 그대로 내려가는데
	// 거기서 -1(INDEX_NONE)은 "ZOrder 미지정"으로 해석돼 맨 위에 붙어버린다.
	constexpr int32 LayerRootZOrder = 1000;
	constexpr int32 BackdropRootZOrder = -1000;
}

bool ULocalPlayerUILayerSubsystem::IsEndingPresentationActive() const
{
	return EndingWorld.IsValid() && EndingWorld.Get() == GetWorld();
}

void ULocalPlayerUILayerSubsystem::BeginEndingPresentation(UUserWidget* Ending, UUserWidget* Hint)
{
	EndingWorld = GetWorld();
	EndingWidget = Ending;
	EndingHint = Hint;
	ClearAllLayersInternal(true);
}

void ULocalPlayerUILayerSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<ULocalPlayerPostProcessSubsystem>();
	if (auto* PP = GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>())
	{
		PP->OnDroneDamagePreviewRequested.BindUObject(this, &ULocalPlayerUILayerSubsystem::HandleDroneDamagePreview);
		PP->DroneDamagePreviewStatus.BindLambda([this]() { return DronePreviewMessage; });
	}
}

void ULocalPlayerUILayerSubsystem::Deinitialize()
{
	StopDroneDamagePreview();
	if (auto* PP = GetLocalPlayer()->GetSubsystem<ULocalPlayerPostProcessSubsystem>())
	{
		PP->OnDroneDamagePreviewRequested.Unbind();
		PP->DroneDamagePreviewStatus.Unbind();
	}
	bIsDeinitializing = true;
	ClearAllLayersInternal(false);
	DestroyLayerRoot();
	RegisteredMainUI.Reset();

	Super::Deinitialize();
}

void ULocalPlayerUILayerSubsystem::RegisterMainUI(UMainUIBase* MainUI)
{
	if (IsEndingPresentationActive())
	{
		if (IsValid(MainUI)) MainUI->RemoveFromParent();
		return;
	}
	if (!IsValid(MainUI))
	{
		return;
	}

	RegisteredMainUI = MainUI;
	EnsureLayerRoot();
}

void ULocalPlayerUILayerSubsystem::UnregisterMainUI(UMainUIBase* MainUI)
{
	if (DronePreviewMainUI.Get() == MainUI) StopDroneDamagePreview();
	if (IsEndingPresentationActive())
	{
		if (RegisteredMainUI.Get() == MainUI) RegisteredMainUI.Reset();
		return;
	}
	if (RegisteredMainUI.Get() != MainUI)
	{
		return;
	}

	ClearAllLayers();
	DestroyLayerRoot();
	RegisteredMainUI.Reset();
}

bool ULocalPlayerUILayerSubsystem::IsMainUIRegistered(const UMainUIBase* MainUI) const
{
	return MainUI && RegisteredMainUI.Get() == MainUI;
}

bool ULocalPlayerUILayerSubsystem::EnsureLayerRoot()
{
	APlayerController* PlayerController = GetLocalPlayerController();
	if (!PlayerController)
	{
		return false;
	}

	if (IsValid(LayerRootWidget)
		&& LayerRootWidget->GetOwningPlayer() == PlayerController
		&& LayerRootWidget->IsInViewport()
		&& IsValid(BackdropRootWidget)
		&& BackdropRootWidget->GetOwningPlayer() == PlayerController
		&& BackdropRootWidget->IsInViewport())
	{
		return true;
	}

	// Local player subsystems survive travel, but viewport widgets and player
	// controllers do not. Discard any layer state owned by the previous world.
	ClearAllLayersInternal(false);
	DestroyLayerRoot();

	//Layer 관리를 위해서 만드는 Canvas.

	LayerRootWidget = CreateWidget<UUILayerRootWidget>(
		PlayerController,
		UUILayerRootWidget::StaticClass());

	if (!LayerRootWidget)
	{
		return false;
	}

	BackdropRootWidget = CreateWidget<UUILayerRootWidget>(
		PlayerController,
		UUILayerRootWidget::StaticClass());

	if (!BackdropRootWidget)
	{
		// 한쪽만 살아남으면 순서가 반쪽짜리가 된다. 둘 다 없는 상태로 되돌린다.
		DestroyLayerRoot();
		return false;
	}

	LayerRootWidget->AddToViewport(LayerRootZOrder);
	BackdropRootWidget->AddToViewport(BackdropRootZOrder);

	RegisterLayerContainer(UILayerTags::Gameplay(), LayerRootWidget->GetGameplayLayer());
	RegisterLayerContainer(UILayerTags::GameMenu(), LayerRootWidget->GetGameMenuLayer());
	RegisterLayerContainer(UILayerTags::Modal(), LayerRootWidget->GetModalLayer());
	RegisterLayerContainer(UILayerTags::System(), LayerRootWidget->GetSystemLayer());
	RegisterLayerContainer(UILayerTags::Backdrop(), BackdropRootWidget->GetBackdropLayer());
	return true;
}

void ULocalPlayerUILayerSubsystem::DestroyLayerRoot()
{
	LayerContainers.Reset();

	if (IsValid(LayerRootWidget))
	{
		LayerRootWidget->RemoveFromParent();
	}

	if (IsValid(BackdropRootWidget))
	{
		BackdropRootWidget->RemoveFromParent();
	}

	LayerRootWidget = nullptr;
	BackdropRootWidget = nullptr;
}

void ULocalPlayerUILayerSubsystem::RegisterLayerContainer(
	FGameplayTag LayerTag,
	UPanelWidget* Container)
{
	if (!LayerTag.IsValid() || !IsValid(Container))
	{
		return;
	}

	LayerContainers.Add(LayerTag, Container);
}

void ULocalPlayerUILayerSubsystem::UnregisterLayerContainer(
	FGameplayTag LayerTag,
	UPanelWidget* Container)
{
	if (const TObjectPtr<UPanelWidget>* RegisteredContainer = LayerContainers.Find(LayerTag);
		RegisteredContainer && RegisteredContainer->Get() == Container)
	{
		LayerContainers.Remove(LayerTag);
	}
}

FUILayerHandle ULocalPlayerUILayerSubsystem::PushWidget(
	const FUILayerPushRequest& Request)
{
	if (IsEndingPresentationActive()) return {};
	if (!Request.WidgetClass
		|| !Request.LayerTag.IsValid()
		|| !Request.InputModeTag.IsValid())
	{
		return {};
	}

	for (const FUILayerEntry& ExistingEntry : LayerEntries)
	{
		UUserWidget* ExistingWidget = ExistingEntry.Widget.Get();
		if (ExistingEntry.RequestOwner.Get() == Request.RequestOwner
			&& IsValid(ExistingWidget)
			&& ExistingWidget->IsA(Request.WidgetClass))
		{
			if (ExistingWidget->GetClass()->ImplementsInterface(
				UUILayerContextReceiver::StaticClass()))
			{
				TArray<AActor*> ContextActors;
				ContextActors.Reserve(Request.ContextActors.Num());
				for (AActor* ContextActor : Request.ContextActors)
				{
					ContextActors.Add(ContextActor);
				}

				IUILayerContextReceiver::Execute_InitializeUILayerContext(
					ExistingWidget,
					ContextActors);
			}

			return ExistingEntry.Handle;
		}
	}

	APlayerController* PlayerController = GetLocalPlayerController();
	if (!PlayerController)
	{
		return {};
	}

	UUserWidget* Widget = CreateWidget<UUserWidget>(
		PlayerController,
		Request.WidgetClass);
	if (!Widget)
	{
		return {};
	}

	if (Widget->GetClass()->ImplementsInterface(UUILayerContextReceiver::StaticClass()))
	{
		TArray<AActor*> ContextActors;
		ContextActors.Reserve(Request.ContextActors.Num());
		for (AActor* ContextActor : Request.ContextActors)
		{
			ContextActors.Add(ContextActor);
		}

		IUILayerContextReceiver::Execute_InitializeUILayerContext(
			Widget,
			ContextActors);
	}

	return PushWidget(
		Request.LayerTag,
		Widget,
		Request.InputModeTag,
		Request.RequestOwner,
		Request.FocusTarget,
		Request.bShowCursor,
		Request.bReceivesInput);
}

FUILayerHandle ULocalPlayerUILayerSubsystem::PushWidget(
	FGameplayTag LayerTag,
	UUserWidget* Widget,
	FGameplayTag InputModeTag,
	UObject* RequestOwner,
	EUILayerFocusTarget FocusTarget,
	bool bShowCursor,
	bool bReceivesInput,
	bool bCenterCursorOnFirstInput)
{
	if (IsEndingPresentationActive() && Widget != EndingWidget.Get() && Widget != EndingHint.Get()) return {};
	if (!LayerTag.IsValid() || !InputModeTag.IsValid() || !IsValid(Widget))
	{
		return {};
	}

	for (const FUILayerEntry& ExistingEntry : LayerEntries)
	{
		if (ExistingEntry.Widget.Get() == Widget)
		{
			return ExistingEntry.Handle;
		}
	}

	if (!EnsureLayerRoot())
	{
		return {};
	}

	const FUILayerHandle Handle{NextLayerId++};
	UWidget* HitTestBlocker = nullptr;
	if (!AttachWidgetToLayer(
		LayerTag,
		Widget,
		FocusTarget,
		Handle.Id,
		HitTestBlocker))
	{
		return {};
	}

	FUILayerEntry& Entry = LayerEntries.AddDefaulted_GetRef();
	Entry.Handle = Handle;
	Entry.LayerTag = LayerTag;
	Entry.InputModeTag = InputModeTag;
	Entry.Widget = Widget;
	Entry.HitTestBlocker = HitTestBlocker;
	Entry.RequestOwner = RequestOwner;
	Entry.FocusTarget = FocusTarget;
	Entry.bShowCursor = bShowCursor;
	Entry.bReceivesInput = bReceivesInput;
	Entry.bCenterCursorOnFirstInput = bCenterCursorOnFirstInput;

	if (auto* Audio = GetWorld()->GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>()) Audio->BindMenuButtons(Widget);
	RefreshTopLayerInput();
	return Handle;
}

FUILayerHandle ULocalPlayerUILayerSubsystem::PushInputScope(
	FGameplayTag LayerTag,
	FGameplayTag InputModeTag,
	UObject* RequestOwner,
	EUILayerFocusTarget FocusTarget,
	bool bShowCursor,
	bool bReceivesInput)
{
	if (IsEndingPresentationActive()) return {};
	if (!LayerTag.IsValid() || !InputModeTag.IsValid())
	{
		return {};
	}

	FUILayerEntry& Entry = LayerEntries.AddDefaulted_GetRef();
	Entry.Handle = FUILayerHandle{NextLayerId++};
	Entry.LayerTag = LayerTag;
	Entry.InputModeTag = InputModeTag;
	Entry.RequestOwner = RequestOwner;
	Entry.FocusTarget = FocusTarget;
	Entry.bShowCursor = bShowCursor;
	Entry.bReceivesInput = bReceivesInput;

	RefreshTopLayerInput();
	return Entry.Handle;
}

FUILayerHandle ULocalPlayerUILayerSubsystem::ReplaceWidget(
	FUILayerHandle PreviousHandle,
	FGameplayTag LayerTag,
	UUserWidget* Widget,
	FGameplayTag InputModeTag,
	UObject* RequestOwner,
	EUILayerFocusTarget FocusTarget,
	bool bShowCursor,
	bool bReceivesInput)
{
	if (!PreviousHandle.IsValid()
		|| !LayerTag.IsValid()
		|| !InputModeTag.IsValid()
		|| !IsValid(Widget)
		|| !EnsureLayerRoot())
	{
		return {};
	}

	const int32 Index = LayerEntries.IndexOfByPredicate(
		[PreviousHandle](const FUILayerEntry& Entry)
		{
			return Entry.Handle == PreviousHandle;
		});
	if (Index == INDEX_NONE)
	{
		return {};
	}

	const FUILayerHandle NewHandle{NextLayerId++};
	UWidget* HitTestBlocker = nullptr;
	if (!AttachWidgetToLayer(
		LayerTag,
		Widget,
		FocusTarget,
		NewHandle.Id,
		HitTestBlocker))
	{
		return {};
	}

	if (UWidget* PreviousBlocker = LayerEntries[Index].HitTestBlocker.Get())
	{
		PreviousBlocker->RemoveFromParent();
	}

	if (UUserWidget* PreviousWidget = LayerEntries[Index].Widget.Get();
		PreviousWidget && PreviousWidget != Widget)
	{
		PreviousWidget->RemoveFromParent();
	}

	FUILayerEntry& Entry = LayerEntries[Index];
	Entry.Handle = NewHandle;
	Entry.LayerTag = LayerTag;
	Entry.InputModeTag = InputModeTag;
	Entry.Widget = Widget;
	Entry.HitTestBlocker = HitTestBlocker;
	Entry.RequestOwner = RequestOwner;
	Entry.FocusTarget = FocusTarget;
	Entry.bShowCursor = bShowCursor;
	Entry.bReceivesInput = bReceivesInput;

	RefreshTopLayerInput();
	return NewHandle;
}

bool ULocalPlayerUILayerSubsystem::PopLayer(FUILayerHandle Handle)
{
	if (!Handle.IsValid())
	{
		return false;
	}

	const int32 Index = LayerEntries.IndexOfByPredicate(
		[Handle](const FUILayerEntry& Entry)
		{
			return Entry.Handle == Handle;
		});

	if (Index == INDEX_NONE)
	{
		return false;
	}

	if (UUserWidget* Widget = LayerEntries[Index].Widget.Get())
	{
		Widget->RemoveFromParent();
	}

	if (UWidget* HitTestBlocker = LayerEntries[Index].HitTestBlocker.Get())
	{
		HitTestBlocker->RemoveFromParent();
	}

	LayerEntries.RemoveAt(Index);
	RefreshTopLayerInput();
	return true;
}

bool ULocalPlayerUILayerSubsystem::PopWidget(UUserWidget* Widget)
{
	if (!IsValid(Widget))
	{
		return false;
	}

	const int32 Index = LayerEntries.IndexOfByPredicate(
		[Widget](const FUILayerEntry& Entry)
		{
			return Entry.Widget.Get() == Widget;
		});

	if (Index == INDEX_NONE)
	{
		return false;
	}

	return PopLayer(LayerEntries[Index].Handle);
}

int32 ULocalPlayerUILayerSubsystem::PopLayersByOwner(UObject* RequestOwner)
{
	if (!RequestOwner)
	{
		return 0;
	}

	int32 RemovedCount = 0;
	for (int32 Index = LayerEntries.Num() - 1; Index >= 0; --Index)
	{
		if (LayerEntries[Index].RequestOwner.Get() != RequestOwner)
		{
			continue;
		}

		if (UUserWidget* Widget = LayerEntries[Index].Widget.Get())
		{
			Widget->RemoveFromParent();
		}

		if (UWidget* HitTestBlocker = LayerEntries[Index].HitTestBlocker.Get())
		{
			HitTestBlocker->RemoveFromParent();
		}

		LayerEntries.RemoveAt(Index);
		++RemovedCount;
	}

	if (RemovedCount > 0)
	{
		RefreshTopLayerInput();
	}

	return RemovedCount;
}

void ULocalPlayerUILayerSubsystem::ClearAllLayers()
{
	if (IsEndingPresentationActive()) return;
	ClearAllLayersInternal(true);
}

void ULocalPlayerUILayerSubsystem::ClearAllLayersInternal(
	bool bRestoreDefaultInput)
{
	if (bIsClearingLayers)
	{
		return;
	}

	TGuardValue<bool> ClearingGuard(bIsClearingLayers, true);
	StopDroneDamagePreview();

	// Widget 제거 콜백이 LayerEntries를 갱신할 수 있으므로 먼저 목록을 분리한다.
	TArray<FUILayerEntry> EntriesToRemove = MoveTemp(LayerEntries);
	RefreshPostProcessSuspension();

	CachedTopLayerHandle.Reset();
	CachedInputWidget.Reset();
	CachedInputModeTag = FGameplayTag();

	for (FUILayerEntry& Entry : EntriesToRemove)
	{
		if (UWidget* HitTestBlocker = Entry.HitTestBlocker.Get())
		{
			HitTestBlocker->RemoveFromParent();
		}

		if (UUserWidget* Widget = Entry.Widget.Get())
		{
			Widget->RemoveFromParent();
		}
	}

	if (bRestoreDefaultInput && !bIsDeinitializing)
	{
		RefreshTopLayerInput();
	}
}

bool ULocalPlayerUILayerSubsystem::RefocusLayer(
	FUILayerHandle Handle,
	EUILayerFocusTarget FocusTarget)
{
	FUILayerEntry* Entry = FindLayer(Handle);
	if (!Entry)
	{
		return false;
	}

	Entry->FocusTarget = FocusTarget;
	if (CachedTopLayerHandle == Handle)
	{
		ApplyLayerInput(*Entry);
	}

	return true;
}

bool ULocalPlayerUILayerSubsystem::IsLayerActive(FGameplayTag LayerTag) const
{
	return LayerEntries.ContainsByPredicate(
		[LayerTag](const FUILayerEntry& Entry)
		{
			return Entry.LayerTag.MatchesTagExact(LayerTag);
		});
}

UUserWidget* ULocalPlayerUILayerSubsystem::GetTopLayerWidget() const
{
	return CachedInputWidget.Get();
}

UUserWidget* ULocalPlayerUILayerSubsystem::FindWidgetByOwnerAndClass(
	UObject* RequestOwner,
	TSubclassOf<UUserWidget> WidgetClass) const
{
	if (!WidgetClass)
	{
		return nullptr;
	}

	for (const FUILayerEntry& Entry : LayerEntries)
	{
		UUserWidget* Widget = Entry.Widget.Get();
		if (Entry.RequestOwner.Get() == RequestOwner
			&& IsValid(Widget)
			&& Widget->IsA(WidgetClass))
		{
			return Widget;
		}
	}
	return nullptr;
}

TArray<UUILayerKeyHintWidget*> ULocalPlayerUILayerSubsystem::GetActiveKeyHintWidgets() const
{
	TArray<UUILayerKeyHintWidget*> Hints;
	for (const FUILayerEntry& Entry : LayerEntries)
	{
		if (UUILayerKeyHintWidget* Hint = Cast<UUILayerKeyHintWidget>(Entry.Widget.Get()); IsValid(Hint))
		{
			Hints.Add(Hint);
		}
	}
	return Hints;
}

FGameplayTag ULocalPlayerUILayerSubsystem::GetActiveInputModeTag() const
{
	return CachedInputModeTag;
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetEscapeInput(bool bPopUnhandledInput)
{
	if (auto* Controller = Cast<AFirstPersonPlayerController>(GetLocalPlayerController());
		Controller && Controller->GetDeveloperConvenienceState().SessionId.IsValid())
		return Controller->HandleDeveloperConvenienceKey(EKeys::Escape, false, false);
	auto* Audio = GetWorld()->GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>();
	const uint64 Before = Audio ? Audio->MenuAudioSerial : 0;
	const bool bHandled = RouteWidgetInput(&IUILayerInputReceiver::Execute_HandleUILayerEscape, bPopUnhandledInput);
	if (bHandled && Audio && Audio->MenuAudioSerial == Before)
		OutlierAudioFeedback::Local(this, TEXT("Audio.Context.UI.Menu.Back"));
	return bHandled;
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetConfirmedInput()
{
	auto* Audio = GetWorld()->GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>();
	const uint64 Before = Audio ? Audio->MenuAudioSerial : 0;
	const bool bHandled = RouteWidgetInput(&IUILayerInputReceiver::Execute_HandleUILayerConfirmed, false);
	if (bHandled && Audio && Audio->MenuAudioSerial == Before)
		OutlierAudioFeedback::Local(this, TEXT("Audio.Context.UI.Menu.Click"));
	return bHandled;
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetUpInput()
{
	return RouteWidgetInput(
		&IUILayerInputReceiver::Execute_HandleUILayerUp,
		false);
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetDownInput()
{
	return RouteWidgetInput(
		&IUILayerInputReceiver::Execute_HandleUILayerDown,
		false);
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetLeftInput()
{
	return RouteWidgetInput(
		&IUILayerInputReceiver::Execute_HandleUILayerLeft,
		false);
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetRightInput()
{
	return RouteWidgetInput(
		&IUILayerInputReceiver::Execute_HandleUILayerRight,
		false);
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetSettingBackupInput()
{
	// 힌트처럼 입력을 받지 않는 레이어를 제외한 최상단 위젯만 소비한다. 처리되지 않아도 레이어는 닫지 않는다.
	auto* Audio = GetWorld()->GetGameInstance()->GetSubsystem<UOutlierAudioSubsystem>();
	const uint64 Before = Audio ? Audio->MenuAudioSerial : 0;
	const bool bHandled = RouteWidgetInput(&IUILayerInputReceiver::Execute_HandleUILayerSettingBackup, false);
	if (bHandled && Audio && Audio->MenuAudioSerial == Before)
		OutlierAudioFeedback::Local(this, TEXT("Audio.Context.UI.Menu.Click"));
	return bHandled;
}

bool ULocalPlayerUILayerSubsystem::BindWidgetInput(
	UEnhancedInputComponent* InputComponent,
	const UControllerInputConfig* Config)
{
	if (!InputComponent || !Config)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[UIInput] Cannot bind widget input. LocalPlayer=%s Config=%s Component=%s"),
			*GetNameSafe(GetLocalPlayer()), *GetNameSafe(Config), *GetNameSafe(InputComponent));
		return false;
	}

	WidgetInputConfig = Config;

	if (Config->WidgetMappingContext)
	{
		if (UEnhancedInputLocalPlayerSubsystem* InputSubsystem = GetLocalPlayer()
			? GetLocalPlayer()->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>()
			: nullptr)
		{
			InputSubsystem->AddMappingContext(Config->WidgetMappingContext, 0);

#if WITH_EDITOR
			// PIE에서는 에디터가 ESC를 Stop 단축키로 먼저 가져가므로 PIE 전용 IMC를 같이 붙인다.
			// Standalone은 GIsEditor가 false라 원본 IMC의 ESC만 쓴다.
			// 키 힌트는 우선순위가 높은 컨텍스트의 키부터 보여주므로 한 단계 위에 둬서 PIE 키가 표시되게 한다.
			if (GIsEditor)
			{
				for (const UInputMappingContext* PIEMappingContext : Config->PIEMappingContexts)
				{
					if (PIEMappingContext)
					{
						InputSubsystem->AddMappingContext(PIEMappingContext, 1);
					}
				}
			}
#endif
		}
	}

	TWeakObjectPtr<ULocalPlayerUILayerSubsystem> WeakThis(this);
	auto BindRoute = [InputComponent, WeakThis](
		UInputAction* Action, bool (ULocalPlayerUILayerSubsystem::*Route)())
	{
		if (!Action)
		{
			return;
		}

		// 일시정지 중에도 설정/게임오버 UI는 조작할 수 있어야 한다.
		Action->bTriggerWhenPaused = true;
		InputComponent->BindActionValueLambda(Action, ETriggerEvent::Started,
			[WeakThis, Route](const FInputActionValue&)
			{
				if (ULocalPlayerUILayerSubsystem* Subsystem = WeakThis.Get())
				{
					(Subsystem->*Route)();
				}
			});
	};

	BindRoute(Config->WidgetConfirmedAction, &ULocalPlayerUILayerSubsystem::RouteWidgetConfirmedInput);
	BindRoute(Config->WidgetUpAction, &ULocalPlayerUILayerSubsystem::RouteWidgetUpInput);
	BindRoute(Config->WidgetDownAction, &ULocalPlayerUILayerSubsystem::RouteWidgetDownInput);
	BindRoute(Config->WidgetLeftAction, &ULocalPlayerUILayerSubsystem::RouteWidgetLeftInput);
	BindRoute(Config->WidgetRightAction, &ULocalPlayerUILayerSubsystem::RouteWidgetRightInput);
	BindRoute(Config->WidgetSettingBackupAction, &ULocalPlayerUILayerSubsystem::RouteWidgetSettingBackupInput);
	return true;
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetPreviewKeyDown(UUserWidget* SourceWidget, const FKeyEvent& KeyEvent)
{
	if (CachedInputWidget.Get() != SourceWidget || !WidgetInputConfig) return false;
	const UEnhancedInputLocalPlayerSubsystem* InputSubsystem = GetLocalPlayer()
		? GetLocalPlayer()->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	if (!InputSubsystem) return false;

	const auto IsMapped = [InputSubsystem, &KeyEvent](const UInputAction* Action)
	{
		return Action && InputSubsystem->QueryKeysMappedToAction(Action).Contains(KeyEvent.GetKey());
	};
	// Match the Enhanced Input Started bindings: holding a key must not confirm twice.
	const auto Route = [&KeyEvent](auto&& Callback)
	{
		return KeyEvent.IsRepeat() || Callback();
	};
	if (IsMapped(WidgetInputConfig->WidgetEscapeAction)) return Route([this] { return RouteWidgetEscapeInput(); });
	if (IsMapped(WidgetInputConfig->WidgetConfirmedAction)) return Route([this] { return RouteWidgetConfirmedInput(); });
	if (IsMapped(WidgetInputConfig->WidgetUpAction)) return Route([this] { return RouteWidgetUpInput(); });
	if (IsMapped(WidgetInputConfig->WidgetDownAction)) return Route([this] { return RouteWidgetDownInput(); });
	if (IsMapped(WidgetInputConfig->WidgetLeftAction)) return Route([this] { return RouteWidgetLeftInput(); });
	if (IsMapped(WidgetInputConfig->WidgetRightAction)) return Route([this] { return RouteWidgetRightInput(); });
	if (IsMapped(WidgetInputConfig->WidgetSettingBackupAction)) return Route([this] { return RouteWidgetSettingBackupInput(); });
	return false;
}

bool ULocalPlayerUILayerSubsystem::RouteWidgetInput(
	bool (*InputExecutor)(UObject*),
	bool bPopUnhandledInput)
{
	UUserWidget* InputWidget = CachedInputWidget.Get();
	if (!IsValid(InputWidget)
		|| !InputWidget->GetClass()->ImplementsInterface(UUILayerInputReceiver::StaticClass()))
	{
		return false;
	}

	const FUILayerHandle RoutedLayerHandle = CachedTopLayerHandle;
	if (InputExecutor(InputWidget))
	{
		return true;
	}

	if (!bPopUnhandledInput)
	{
		return false;
	}

	// An unhandled escape request closes only the layer that received the input.
	return PopLayer(RoutedLayerHandle);
}

bool ULocalPlayerUILayerSubsystem::AttachWidgetToLayer(
	FGameplayTag LayerTag,
	UUserWidget* Widget,
	EUILayerFocusTarget FocusTarget,
	int32 ZOrder,
	UWidget*& OutHitTestBlocker)
{
	OutHitTestBlocker = nullptr;

	const TObjectPtr<UPanelWidget>* ContainerPtr = LayerContainers.Find(LayerTag);
	UPanelWidget* Container = ContainerPtr ? ContainerPtr->Get() : nullptr;
	if (!Container || !Widget)
	{
		return false;
	}

	if (Widget->GetParent())
	{
		Widget->RemoveFromParent();
	}

	if (UCanvasPanel* Canvas = Cast<UCanvasPanel>(Container))
	{
		const int32 BaseZOrder = ZOrder * 2;
		if (FocusTarget == EUILayerFocusTarget::Widget)
		{
			UButton* HitTestBlocker = NewObject<UButton>(Canvas);
			if (!HitTestBlocker)
			{
				return false;
			}

			FButtonStyle TransparentButtonStyle;
			FSlateBrush TransparentBrush;
			TransparentBrush.DrawAs = ESlateBrushDrawType::NoDrawType;
			TransparentBrush.TintColor = FSlateColor(FLinearColor::Transparent);
			TransparentButtonStyle
				.SetNormal(TransparentBrush)
				.SetHovered(TransparentBrush)
				.SetPressed(TransparentBrush)
				.SetDisabled(TransparentBrush);

			HitTestBlocker->SetStyle(TransparentButtonStyle);
			HitTestBlocker->SetVisibility(ESlateVisibility::Visible);

			if (UCanvasPanelSlot* BlockerSlot = Canvas->AddChildToCanvas(HitTestBlocker))
			{
				BlockerSlot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
				BlockerSlot->SetOffsets(FMargin(0.0f));
				BlockerSlot->SetAlignment(FVector2D::ZeroVector);
				BlockerSlot->SetAutoSize(false);
				BlockerSlot->SetZOrder(BaseZOrder);
				OutHitTestBlocker = HitTestBlocker;
			}
			else
			{
				return false;
			}
		}

		if (UCanvasPanelSlot* Slot = Canvas->AddChildToCanvas(Widget))
		{
			Slot->SetAnchors(FAnchors(0.0f, 0.0f, 1.0f, 1.0f));
			Slot->SetOffsets(FMargin(0.0f));
			Slot->SetAlignment(FVector2D::ZeroVector);
			Slot->SetAutoSize(false);
			Slot->SetZOrder(BaseZOrder + 1);
			return true;
		}

		if (OutHitTestBlocker)
		{
			OutHitTestBlocker->RemoveFromParent();
			OutHitTestBlocker = nullptr;
		}
		return false;
	}

	return Container->AddChild(Widget) != nullptr;
}

void ULocalPlayerUILayerSubsystem::RemoveInvalidLayers()
{
	LayerEntries.RemoveAll(
		[](const FUILayerEntry& Entry)
		{
			const bool bWidgetWasDestroyed = Entry.Widget.IsExplicitlyNull() == false
				&& !Entry.Widget.IsValid();
			const bool bOwnerWasDestroyed = Entry.RequestOwner.IsExplicitlyNull() == false
				&& !Entry.RequestOwner.IsValid();
			return bWidgetWasDestroyed || bOwnerWasDestroyed;
		});
}

const FUILayerEntry* ULocalPlayerUILayerSubsystem::FindTopInputLayer() const
{
	const FUILayerEntry* BestEntry = nullptr;
	int32 BestPriority = MIN_int32;

	for (const FUILayerEntry& Entry : LayerEntries)
	{
		if (!Entry.bReceivesInput)
		{
			continue;
		}

		const int32 Priority = GetLayerPriority(Entry.LayerTag);
		if (!BestEntry
			|| Priority > BestPriority
			|| (Priority == BestPriority && Entry.Handle.Id > BestEntry->Handle.Id))
		{
			BestEntry = &Entry;
			BestPriority = Priority;
		}
	}

	return BestEntry;
}

FUILayerEntry* ULocalPlayerUILayerSubsystem::FindLayer(FUILayerHandle Handle)
{
	return LayerEntries.FindByPredicate(
		[Handle](const FUILayerEntry& Entry)
		{
			return Entry.Handle == Handle;
		});
}

int32 ULocalPlayerUILayerSubsystem::GetLayerPriority(FGameplayTag LayerTag) const
{
	if (LayerTag.MatchesTagExact(UILayerTags::System()))
	{
		return SystemLayerPriority;
	}
	if (LayerTag.MatchesTagExact(UILayerTags::Modal()))
	{
		return ModalLayerPriority;
	}
	if (LayerTag.MatchesTagExact(UILayerTags::GameMenu()))
	{
		return GameMenuLayerPriority;
	}
	if (LayerTag.MatchesTagExact(UILayerTags::Backdrop()))
	{
		return BackdropLayerPriority;
	}
	return GameplayLayerPriority;
}

void ULocalPlayerUILayerSubsystem::RefreshPostProcessSuspension()
{
	ULocalPlayer* LocalPlayer = GetLocalPlayer();
	ULocalPlayerPostProcessSubsystem* PostProcess = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerPostProcessSubsystem>() : nullptr;
	if (!PostProcess)
	{
		return;
	}

	// 최상위 레이어만 보면 설정 위에 확인 창이 뜨는 순간 효과가 재개된다.
	// 스택에 대상 메뉴가 하나라도 남아 있는 동안 유지하고 마지막 메뉴가 닫힐 때 해제한다.
	const bool bSuspendUIEffects = LayerEntries.ContainsByPredicate([](const FUILayerEntry& Entry)
	{
		const UUserWidget* Widget = Entry.Widget.Get();
		return Widget && (Widget->IsA<UUpgradeMachineWidget>()
			|| Widget->IsA<UInGameSettingWidget>() || Widget->IsA<UInGamePauseWidget>()
			|| Widget->IsA<UDeveloperConvenienceWidget>());
	});
	PostProcess->SetUIEffectsSuspended(bSuspendUIEffects);
}

void ULocalPlayerUILayerSubsystem::RefreshTopLayerInput()
{
	RemoveInvalidLayers();
	RefreshPostProcessSuspension();

	if (const FUILayerEntry* TopLayer = FindTopInputLayer())
	{
		CachedTopLayerHandle = TopLayer->Handle;
		CachedInputWidget = TopLayer->Widget;
		CachedInputModeTag = TopLayer->InputModeTag;
		ApplyLayerInput(*TopLayer);
	}
	else
	{
		CachedTopLayerHandle.Reset();
		CachedInputWidget.Reset();
		CachedInputModeTag = FGameplayTag();
		ApplyDefaultInput();
	}
}

void ULocalPlayerUILayerSubsystem::ApplyLayerInput(const FUILayerEntry& Layer)
{
	APlayerController* PlayerController = GetLocalPlayerController();
	if (!PlayerController)
	{
		return;
	}

	bool bInputModeApplied = false;
	if (AFirstPersonPlayerController* FirstPersonController =
		Cast<AFirstPersonPlayerController>(PlayerController))
	{
		bInputModeApplied = FirstPersonController->SetFirstPersonInputMode(Layer.InputModeTag);
	}
	else if (AFrontendPlayerController* FrontendController =
		Cast<AFrontendPlayerController>(PlayerController))
	{
		bInputModeApplied = FrontendController->SetFrontendInputMode(Layer.InputModeTag);
	}

	if (!bInputModeApplied)
	{
		return;
	}

	FInputModeGameAndUI InputMode;
	if (Layer.FocusTarget == EUILayerFocusTarget::Widget)
	{
		if (UUserWidget* Widget = Layer.Widget.Get())
		{
			InputMode.SetWidgetToFocus(Widget->TakeWidget());
		}
	}
	else if (Layer.FocusTarget == EUILayerFocusTarget::GameViewport)
	{
		// FSlateApplication 의 GameViewport 는 프로세스 전역 하나라서, 단일 프로세스 PIE 에서는
		// 마지막 클라이언트 창을 가리킨다. 이 로컬 플레이어의 뷰포트를 직접 지정해야
		// 리슨 서버 호스트의 키보드 포커스가 다른 창으로 넘어가지 않는다.
		const ULocalPlayer* LocalPlayer = PlayerController->GetLocalPlayer();
		if (LocalPlayer && LocalPlayer->ViewportClient)
		{
			InputMode.SetWidgetToFocus(LocalPlayer->ViewportClient->GetGameViewportWidget());
		}
	}

	InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
	InputMode.SetHideCursorDuringCapture(false);
	const FUILayerHandle Handle = Layer.Handle;
	const bool bShowCursor = Layer.bShowCursor;
	const bool bCenterCursorOnFirstInput = Layer.bCenterCursorOnFirstInput;
	PlayerController->SetInputMode(InputMode);
	PlayerController->bShowMouseCursor = bShowCursor;
	if (bShowCursor && bCenterCursorOnFirstInput && CachedTopLayerHandle == Handle)
	{
		if (FUILayerEntry* ActiveLayer = FindLayer(Handle); ActiveLayer && ActiveLayer->bCenterCursorOnFirstInput)
		{
			int32 Width = 0;
			int32 Height = 0;
			PlayerController->GetViewportSize(Width, Height);
			if (Width > 0 && Height > 0)
			{
				// 최초 입력 적용에서만 이동한다. 상위 메뉴를 닫거나 포커스를 다시 잡아도 위치는 유지된다.
				ActiveLayer->bCenterCursorOnFirstInput = false;
				PlayerController->SetMouseLocation(Width / 2, Height / 2);
			}
		}
	}
}

void ULocalPlayerUILayerSubsystem::ApplyDefaultInput()
{
	APlayerController* PlayerController = GetLocalPlayerController();
	if (AFirstPersonPlayerController* FirstPersonController =
		Cast<AFirstPersonPlayerController>(PlayerController))
	{
		FirstPersonController->RestoreFirstPersonDefaultInputMode();
	}
	else if (AFrontendPlayerController* FrontendController =
		Cast<AFrontendPlayerController>(PlayerController))
	{
		FrontendController->RestoreFrontendDefaultInputMode();
	}
}

APlayerController* ULocalPlayerUILayerSubsystem::GetLocalPlayerController() const
{
	const ULocalPlayer* LocalPlayer = GetLocalPlayer();
	APlayerController* PlayerController = LocalPlayer && GetWorld()
		? LocalPlayer->GetPlayerController(GetWorld())
		: nullptr;
	return PlayerController && PlayerController->IsLocalController()
		? PlayerController
		: nullptr;
}
