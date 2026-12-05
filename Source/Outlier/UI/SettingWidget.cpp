#include "UI/SettingWidget.h"
#include "Audio/OutlierAudioFeedback.h"

#include "Audio/OutlierAudioSubsystem.h"
#include "Components/WidgetSwitcher.h"
#include "Engine/LocalPlayer.h"
#include "Settings/LocalPlayerSettingsSubsystem.h"
#include "Engine/World.h"
#include "UI/LocalPlayerUILayerSubsystem.h"
#include "UI/SettingButtonsWidget.h"
#include "UI/SettingGraphicPageWidget.h"
#include "UI/SettingSoundPageWidget.h"
#include "UI/SettingInputPageWidget.h"
#include "UI/UILayerGameplayTags.h"
#include "UI/UILayerKeyHintWidget.h"

void USettingWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetIsFocusable(true);
	if (SettingButtons)
	{
		SettingButtons->OnPageRequested.AddUObject(this, &ThisClass::HandlePageRequested);
		SettingButtons->OnExitRequested.AddUObject(this, &ThisClass::PopSelfFromLayer);
	}
	if (InputPage) InputPage->OnKeyboardCaptureRequested.AddUObject(this, &ThisClass::HandleKeyboardCaptureRequested);
}

void USettingWidget::NativePreConstruct()
{
	Super::NativePreConstruct();
#if WITH_EDITORONLY_DATA
	if (IsDesignTime() && SettingSwitcher)
	{
		UWidget* PreviewPage = nullptr;
		switch (PreviewPageIndex)
		{
		case 0: PreviewPage = GraphicPage; break;
		case 1: PreviewPage = SoundPage; break;
		case 2: PreviewPage = InputPage; break;
		}
		if (PreviewPage && SettingSwitcher->GetChildIndex(PreviewPage) != INDEX_NONE)
		{
			SettingSwitcher->SetActiveWidget(PreviewPage);
			if (SettingButtons) SettingButtons->SetSelectedPage(PreviewPageIndex);
		}
	}
#endif
}

void USettingWidget::NativeConstruct()
{
	Super::NativeConstruct();
	// In-game settings must preserve paused voices and feedback for Continue.
	if (const ULocalPlayer* LocalPlayer = GetOwningLocalPlayer();
		LocalPlayer && (!GetWorld() || !GetWorld()->IsPaused()))
	{
		if (UGameInstance* GameInstance = LocalPlayer->GetGameInstance())
		{
			if (UOutlierAudioSubsystem* Audio = GameInstance->GetSubsystem<UOutlierAudioSubsystem>())
				Audio->StopTransientLocalAudio();
		}
	}
	SetActiveSettingPage(0);
	FocusArea = EFocusArea::Buttons;
	if (SettingButtons) SettingButtons->FocusSelectedPageButton();
	bIsOnLayer = true;
	RequestKeyHintSync();
}

void USettingWidget::NativeDestruct()
{
	FlushPendingSettings();
	if (ActivePage) ActivePage->DeactivatePage();
	ActivePage = nullptr;
	bIsOnLayer = false;
	RequestKeyHintSync();
	Super::NativeDestruct();
}

void USettingWidget::FlushPendingSettings() const
{
	if (IsDesignTime()) return;
	if (ULocalPlayerSettingsSubsystem* Settings = GetOwningLocalPlayer()
		? GetOwningLocalPlayer()->GetSubsystem<ULocalPlayerSettingsSubsystem>() : nullptr)
	{
		Settings->FlushPendingSettings();
	}
}

void USettingWidget::BeginDestroy()
{
	if (KeyHintSyncHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(KeyHintSyncHandle);
		KeyHintSyncHandle.Reset();
	}
	Super::BeginDestroy();
}

void USettingWidget::RequestKeyHintSync()
{
	if (IsDesignTime() || KeyHintSyncHandle.IsValid()) return;
	// 일시정지 중에도 돌아야 하므로 월드 타이머 대신 코어 티커를 쓴다.
	KeyHintSyncHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this,
		[this](float)
		{
			KeyHintSyncHandle.Reset();
			SyncKeyHintLayer();
			return false;
		}));
}

void USettingWidget::SyncKeyHintLayer()
{
	// 같은 프레임에 Push/Pop이 겹쳐도 마지막 상태만 반영한다.
	if (bIsOnLayer) ShowSettingKeyHint();
	else HideSettingKeyHint();
}

void USettingWidget::ShowSettingKeyHint()
{
	if (KeyHintLayerHandle.IsValid() || !KeyHintWidgetClass) return;
	ULocalPlayer* LocalPlayer = GetOwningLocalPlayer();
	ULocalPlayerUILayerSubsystem* Layers = LocalPlayer
		? LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>() : nullptr;
	APlayerController* OwningPlayer = GetOwningPlayer();
	if (!Layers || !OwningPlayer) return;
	const FGameplayTag InputModeTag = Layers->GetActiveInputModeTag();
	if (!InputModeTag.IsValid()) return;

	if (!ActiveKeyHintWidget)
	{
		ActiveKeyHintWidget = CreateWidget<UUILayerKeyHintWidget>(OwningPlayer, KeyHintWidgetClass);
		if (!ActiveKeyHintWidget) return;
	}

	// 기존 힌트(Title/일시정지 메뉴)는 내리지 않고 숨기기만 해서, 원래 소유자의 정리 흐름을 건드리지 않는다.
	SuspendedKeyHints.Reset();
	for (UUILayerKeyHintWidget* Hint : Layers->GetActiveKeyHintWidgets())
	{
		if (Hint == ActiveKeyHintWidget || Hint->GetVisibility() == ESlateVisibility::Collapsed) continue;
		SuspendedKeyHints.Emplace(Hint, Hint->GetVisibility());
		Hint->SetVisibility(ESlateVisibility::Collapsed);
	}

	ActiveKeyHintWidget->SetVisibility(ESlateVisibility::HitTestInvisible);
	KeyHintLayerHandle = Layers->PushWidget(
		UILayerTags::Modal(),
		ActiveKeyHintWidget,
		InputModeTag,
		this,
		EUILayerFocusTarget::None,
		true,
		false);
	if (!KeyHintLayerHandle.IsValid()) HideSettingKeyHint();
}

void USettingWidget::HideSettingKeyHint()
{
	if (KeyHintLayerHandle.IsValid())
	{
		if (ULocalPlayer* LocalPlayer = GetOwningLocalPlayer())
		{
			if (ULocalPlayerUILayerSubsystem* Layers = LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>())
				Layers->PopLayer(KeyHintLayerHandle);
		}
		KeyHintLayerHandle.Reset();
	}

	// 숨겨 둔 사이 원래 소유자가 직접 Visibility를 바꿨다면 그 값을 존중한다.
	for (const TPair<TWeakObjectPtr<UUILayerKeyHintWidget>, ESlateVisibility>& Suspended : SuspendedKeyHints)
	{
		UUILayerKeyHintWidget* Hint = Suspended.Key.Get();
		if (Hint && Hint->GetVisibility() == ESlateVisibility::Collapsed) Hint->SetVisibility(Suspended.Value);
	}
	SuspendedKeyHints.Reset();
}

void USettingWidget::InitializeUILayerContext_Implementation(const TArray<AActor*>& ContextActors) {}

bool USettingWidget::SetActiveSettingPage(int32 PageIndex)
{
	USettingPageWidget* Page = nullptr;
	switch (PageIndex)
	{
	case 0: Page = GraphicPage; break;
	case 1: Page = SoundPage; break;
	case 2: Page = InputPage; break;
	default: return false;
	}
	if (!SettingSwitcher || !Page || SettingSwitcher->GetChildIndex(Page) == INDEX_NONE) return false;
	if (ActivePage)
	{
		// 탭을 떠날 때 그 동안 바뀐 사운드·감도를 한 번에 저장한다.
		if (ActivePage != Page) FlushPendingSettings();
		ActivePage->DeactivatePage();
	}
	SettingSwitcher->SetActiveWidget(Page);
	ActivePage = Page;
	ActivePage->ActivatePage();
	if (SettingButtons) SettingButtons->SetSelectedPage(PageIndex);
	return true;
}

void USettingWidget::HandlePageRequested(int32 PageIndex)
{
	if (ActivePage && ActivePage->IsCapturingKeyboardInput()) return;
	if (SetActiveSettingPage(PageIndex))
	{
		FocusArea = EFocusArea::Buttons;
		if (SettingButtons) SettingButtons->FocusSelectedButton();
	}
}

void USettingWidget::HandleKeyboardCaptureRequested()
{
	FocusArea = EFocusArea::Page;
	SetKeyboardFocus();
}

void USettingWidget::FocusActivePage(bool bLastTarget)
{
	FocusArea = EFocusArea::Page;
	if (ActivePage) ActivePage->FocusPage(bLastTarget);
}

bool USettingWidget::RoutePageInput(ESettingPageInput Input)
{
	return ActivePage && ActivePage->HandlePageInput(Input);
}

bool USettingWidget::HandleUILayerEscape_Implementation()
{
	if (RoutePageInput(ESettingPageInput::Escape)) return true;
	PopSelfFromLayer();
	return true;
}

bool USettingWidget::HandleUILayerConfirmed_Implementation()
{
	if (ActivePage && ActivePage->IsCapturingKeyboardInput()) return RoutePageInput(ESettingPageInput::Confirm);
	if (FocusArea == EFocusArea::Buttons)
	{
		if (SettingButtons && SettingButtons->IsExitSelected()) PopSelfFromLayer();
		return true;
	}
	RoutePageInput(ESettingPageInput::Confirm);
	return true;
}

bool USettingWidget::HandleUILayerUp_Implementation()
{
	if (ActivePage && ActivePage->IsCapturingKeyboardInput()) return RoutePageInput(ESettingPageInput::Up);
	if (FocusArea == EFocusArea::Buttons && SettingButtons)
		SettingButtons->OffsetSelection(-1);
	else if (FocusArea == EFocusArea::Page && !RoutePageInput(ESettingPageInput::Up))
	{
		FocusArea = EFocusArea::Buttons;
		if (SettingButtons) SettingButtons->FocusSelectedPageButton();
	}
	return true;
}

bool USettingWidget::HandleUILayerDown_Implementation()
{
	if (ActivePage && ActivePage->IsCapturingKeyboardInput()) return RoutePageInput(ESettingPageInput::Down);
	if (FocusArea == EFocusArea::Buttons)
	{
		if (SettingButtons) SettingButtons->OffsetSelection(1);
	}
	else if (FocusArea == EFocusArea::Page && !RoutePageInput(ESettingPageInput::Down))
	{
		FocusArea = EFocusArea::Buttons;
		if (SettingButtons) SettingButtons->FocusExitButton();
	}
	return true;
}

bool USettingWidget::HandleUILayerLeft_Implementation()
{
	if (ActivePage && ActivePage->IsCapturingKeyboardInput()) return RoutePageInput(ESettingPageInput::Left);
	if (FocusArea == EFocusArea::Page && !RoutePageInput(ESettingPageInput::Left))
	{
		FocusArea = EFocusArea::Buttons;
		if (SettingButtons) SettingButtons->FocusSelectedPageButton();
	}
	return true;
}

bool USettingWidget::HandleUILayerRight_Implementation()
{
	if (ActivePage && ActivePage->IsCapturingKeyboardInput()) return RoutePageInput(ESettingPageInput::Right);
	if (FocusArea == EFocusArea::Buttons && SettingButtons && !SettingButtons->IsExitSelected()) FocusActivePage();
	else if (FocusArea == EFocusArea::Page) RoutePageInput(ESettingPageInput::Right);
	return true;
}

bool USettingWidget::HandleUILayerSettingBackup_Implementation()
{
	// 키 입력 대기 중의 B는 새 키 후보다. 리바인드 쪽에서 처리하도록 초기화하지 않고 소비만 한다.
	if (!ActivePage || ActivePage->IsCapturingKeyboardInput()) return true;
	ActivePage->ResetPageToDefaultSettings();
	return true;
}

FReply USettingWidget::NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
	if (ActivePage && ActivePage->HandlePageKeyDown(InKeyEvent)) return FReply::Handled();
	if (ULocalPlayer* LocalPlayer = GetOwningLocalPlayer())
	{
		if (ULocalPlayerUILayerSubsystem* Layers = LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>())
		{
			if (Layers->RouteWidgetPreviewKeyDown(this, InKeyEvent)) return FReply::Handled();
		}
	}
	return Super::NativeOnPreviewKeyDown(InGeometry, InKeyEvent);
}

FReply USettingWidget::NativeOnPreviewMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent)
{
	const FVector2D Position = InMouseEvent.GetScreenSpacePosition();
	if (ActivePage) ActivePage->HandlePagePointerDown(InMouseEvent);
	if (SettingButtons && SettingButtons->HandlePointerDown(InMouseEvent))
	{
		FocusArea = EFocusArea::Buttons;
	}
	else if (ActivePage && ActivePage->GetCachedGeometry().IsUnderLocation(Position)) FocusArea = EFocusArea::Page;
	return Super::NativeOnPreviewMouseButtonDown(InGeometry, InMouseEvent);
}

void USettingWidget::PopSelfFromLayer()
{
	if (IsInViewport() || GetParent()) OutlierAudioFeedback::Local(this, TEXT("Audio.Context.UI.Menu.Back"));
	if (ActivePage) ActivePage->DeactivatePage();
	ActivePage = nullptr;
	if (ULocalPlayer* LocalPlayer = GetOwningLocalPlayer())
	{
		if (ULocalPlayerUILayerSubsystem* Layers = LocalPlayer->GetSubsystem<ULocalPlayerUILayerSubsystem>())
			Layers->PopWidget(this);
	}
}
