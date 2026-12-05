#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Containers/Ticker.h"
#include "UI/UILayerContextReceiver.h"
#include "UI/UILayerInputReceiver.h"
#include "UI/UILayerTypes.h"
#include "SettingWidget.generated.h"

class USettingButtonsWidget;
class USettingPageWidget;
class USettingGraphicPageWidget;
class USettingSoundPageWidget;
class USettingInputPageWidget;
class UWidgetSwitcher;
class UUILayerKeyHintWidget;
enum class ESettingPageInput : uint8;

UCLASS(Abstract, Blueprintable)
class OUTLIER_API USettingWidget : public UUserWidget,
	public IUILayerContextReceiver,
	public IUILayerInputReceiver
{
	GENERATED_BODY()

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativePreConstruct() override;
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;
	virtual void BeginDestroy() override;
	virtual FReply NativeOnPreviewMouseButtonDown(const FGeometry& InGeometry, const FPointerEvent& InMouseEvent) override;
	virtual FReply NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;
	virtual void InitializeUILayerContext_Implementation(const TArray<AActor*>& ContextActors) override;
	virtual bool HandleUILayerEscape_Implementation() override;
	virtual bool HandleUILayerConfirmed_Implementation() override;
	virtual bool HandleUILayerUp_Implementation() override;
	virtual bool HandleUILayerDown_Implementation() override;
	virtual bool HandleUILayerLeft_Implementation() override;
	virtual bool HandleUILayerRight_Implementation() override;
	// 힌트를 제외한 최상단 레이어일 때만 라우팅된다. 현재 Switcher 페이지 값만 초기화한다.
	virtual bool HandleUILayerSettingBackup_Implementation() override;

	UFUNCTION(BlueprintCallable, Category = "UI|Layer")
	void PopSelfFromLayer();

	// WBP_SettingWidget contains SettingButtons (including ExitButton) and SettingSwitcher.
	// GraphicPage, SoundPage, and InputPage are nested WBP instances, each deriving
	// from its corresponding USetting*PageWidget and placed directly in the switcher.
	// Move InputBindingTable / InputBindingRowWidgetClass defaults to the Input WBP.
	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Setting|Navigation")
	TObjectPtr<USettingButtonsWidget> SettingButtons;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Setting|Navigation")
	TObjectPtr<UWidgetSwitcher> SettingSwitcher;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Setting|Navigation")
	TObjectPtr<USettingGraphicPageWidget> GraphicPage;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Setting|Navigation")
	TObjectPtr<USettingSoundPageWidget> SoundPage;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Setting|Navigation")
	TObjectPtr<USettingInputPageWidget> InputPage;

	// 설정 화면 전용 키 힌트(WBP_SettingHintKey). 이 화면이 열려 있는 동안 기존 힌트를 숨기고 대신 표시한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Setting|Layer")
	TSubclassOf<UUILayerKeyHintWidget> KeyHintWidgetClass;

	// PageIndex is the tab index: Graphic=0, Sound=1, Input=2.
	UFUNCTION(BlueprintCallable, Category = "Setting|Navigation")
	bool SetActiveSettingPage(int32 PageIndex);

#if WITH_EDITORONLY_DATA
	// Select which switcher page to show in the WBP designer: Graphic=0, Sound=1, Input=2.
	UPROPERTY(EditAnywhere, Category = "Setting|Preview", meta = (ClampMin = "0", ClampMax = "2"))
	int32 PreviewPageIndex = 0;
#endif

private:
	enum class EFocusArea : uint8 { Buttons, Page };
	bool RoutePageInput(ESettingPageInput Input);
	void HandlePageRequested(int32 PageIndex);
	void HandleKeyboardCaptureRequested();
	void FocusActivePage(bool bLastTarget = false);
	// 탭 전환·설정창 닫기 때 바뀐 사운드·감도를 한 번에 저장한다.
	void FlushPendingSettings() const;

	UPROPERTY(Transient)
	TObjectPtr<USettingPageWidget> ActivePage;
	EFocusArea FocusArea = EFocusArea::Page;

	// --- 키 힌트 교체 ---
	// Construct/Destruct는 레이어 Push/Pop 처리 도중(LayerEntries 수정 중)에 불리므로 레이어 조작은 다음 틱에 맞춘다.
	void RequestKeyHintSync();
	void SyncKeyHintLayer();
	void ShowSettingKeyHint();
	void HideSettingKeyHint();

	UPROPERTY(Transient)
	TObjectPtr<UUILayerKeyHintWidget> ActiveKeyHintWidget;
	FUILayerHandle KeyHintLayerHandle;
	// 설정 힌트를 보이는 동안 숨겨 둔 기존 힌트와 원래 Visibility.
	TArray<TPair<TWeakObjectPtr<UUILayerKeyHintWidget>, ESlateVisibility>> SuspendedKeyHints;
	FTSTicker::FDelegateHandle KeyHintSyncHandle;
	bool bIsOnLayer = false;
};
