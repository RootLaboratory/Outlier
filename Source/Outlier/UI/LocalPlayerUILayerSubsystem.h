#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Subsystems/LocalPlayerSubsystem.h"
#include "UI/UILayerTypes.h"
#include "Components/SlateWrapperTypes.h"
#include "LocalPlayerUILayerSubsystem.generated.h"

class UControllerInputConfig;
class UEnhancedInputComponent;
class UMainUIBase;
class UPanelWidget;
class UUILayerRootWidget;
class UUILayerKeyHintWidget;
class UUserWidget;
class UWidget;
class UEnemyHudWidget;
enum class EDroneDamagePreviewAction : uint8;

struct FUILayerEntry
{
	FUILayerHandle Handle;
	FGameplayTag LayerTag;
	FGameplayTag InputModeTag;
	TWeakObjectPtr<UUserWidget> Widget;
	TWeakObjectPtr<UWidget> HitTestBlocker;
	TWeakObjectPtr<UObject> RequestOwner;
	EUILayerFocusTarget FocusTarget = EUILayerFocusTarget::Widget;
	bool bShowCursor = true;
	bool bReceivesInput = true;
	bool bCenterCursorOnFirstInput = false;
};

UCLASS()
class OUTLIER_API ULocalPlayerUILayerSubsystem : public ULocalPlayerSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	void RegisterMainUI(UMainUIBase* MainUI);
	void UnregisterMainUI(UMainUIBase* MainUI);
	bool IsMainUIRegistered(const UMainUIBase* MainUI) const;

	bool EnsureLayerRoot();
	void DestroyLayerRoot();

	void RegisterLayerContainer(FGameplayTag LayerTag, UPanelWidget* Container);
	void UnregisterLayerContainer(FGameplayTag LayerTag, UPanelWidget* Container);

	FUILayerHandle PushWidget(const FUILayerPushRequest& Request);

	FUILayerHandle PushWidget(
		FGameplayTag LayerTag,
		UUserWidget* Widget,
		FGameplayTag InputModeTag,
		UObject* RequestOwner,
		EUILayerFocusTarget FocusTarget = EUILayerFocusTarget::Widget,
		bool bShowCursor = true,
		bool bReceivesInput = true,
		bool bCenterCursorOnFirstInput = false);

	FUILayerHandle PushInputScope(
		FGameplayTag LayerTag,
		FGameplayTag InputModeTag,
		UObject* RequestOwner,
		EUILayerFocusTarget FocusTarget = EUILayerFocusTarget::GameViewport,
		bool bShowCursor = false,
		bool bReceivesInput = true);

	FUILayerHandle ReplaceWidget(
		FUILayerHandle PreviousHandle,
		FGameplayTag LayerTag,
		UUserWidget* Widget,
		FGameplayTag InputModeTag,
		UObject* RequestOwner,
		EUILayerFocusTarget FocusTarget = EUILayerFocusTarget::Widget,
		bool bShowCursor = true,
		bool bReceivesInput = true);

	bool PopLayer(FUILayerHandle Handle);
	bool PopWidget(UUserWidget* Widget);
	int32 PopLayersByOwner(UObject* RequestOwner);
	void ClearAllLayers();
	// 이 월드의 최종 화면 상태다. 사전 검증된 두 위젯만 추가할 수 있다.
	void BeginEndingPresentation(UUserWidget* Ending, UUserWidget* Hint);
	bool IsEndingPresentationActive() const;

	bool RefocusLayer(FUILayerHandle Handle, EUILayerFocusTarget FocusTarget);
	bool IsLayerActive(FGameplayTag LayerTag) const;
	UUserWidget* GetTopLayerWidget() const;
	UUserWidget* FindWidgetByOwnerAndClass(
		UObject* RequestOwner,
		TSubclassOf<UUserWidget> WidgetClass) const;
	// 현재 레이어에 올라가 있는 키 힌트 위젯. 화면별로 힌트를 교체할 때 이전 힌트를 찾는 데 쓴다.
	TArray<UUILayerKeyHintWidget*> GetActiveKeyHintWidgets() const;
	FGameplayTag GetActiveInputModeTag() const;
	bool RouteWidgetEscapeInput(bool bPopUnhandledInput = true);
	bool RouteWidgetConfirmedInput();
	bool RouteWidgetUpInput();
	bool RouteWidgetDownInput();
	bool RouteWidgetLeftInput();
	bool RouteWidgetRightInput();
	bool RouteWidgetSettingBackupInput();
	// Route before focused Slate controls consume menu keys in GameAndUI mode.
	bool RouteWidgetPreviewKeyDown(UUserWidget* SourceWidget, const FKeyEvent& KeyEvent);
	// 위젯 IMC를 추가하고 Confirm/상하좌우/SettingBackup을 레이어 라우팅에 직접 묶는다.
	// Escape는 컨트롤러마다 동작이 달라 성공 시 각 컨트롤러가 직접 바인딩한다.
	bool BindWidgetInput(UEnhancedInputComponent* InputComponent, const UControllerInputConfig* Config);
	const UControllerInputConfig* GetWidgetInputConfig() const { return WidgetInputConfig; }

private:
	void HandleDroneDamagePreview(EDroneDamagePreviewAction Action);
	void StopDroneDamagePreview();
	UFUNCTION()
	void HandleDronePreviewPawnChanged(APawn* OldPawn, APawn* NewPawn);
	UPROPERTY(Transient)
	TObjectPtr<UEnemyHudWidget> DronePreviewHud;
	TWeakObjectPtr<UMainUIBase> DronePreviewMainUI;
	TWeakObjectPtr<APlayerController> DronePreviewController;
	FUILayerHandle DronePreviewLayer;
	ESlateVisibility DronePreviewPreviousVisibility = ESlateVisibility::Visible;
	float DronePreviewHealthRatio = 1.0f;
	FString DronePreviewMessage = TEXT("Preview swaps to Drone HUD. Damage -20% reveals one random corner per step.");

	TWeakObjectPtr<UWorld> EndingWorld;
	TWeakObjectPtr<UUserWidget> EndingWidget;
	TWeakObjectPtr<UUserWidget> EndingHint;
	bool AttachWidgetToLayer(
		FGameplayTag LayerTag,
		UUserWidget* Widget,
		EUILayerFocusTarget FocusTarget,
		int32 ZOrder,
		UWidget*& OutHitTestBlocker);
	void RemoveInvalidLayers();
	const FUILayerEntry* FindTopInputLayer() const;
	FUILayerEntry* FindLayer(FUILayerHandle Handle);
	int32 GetLayerPriority(FGameplayTag LayerTag) const;
	bool RouteWidgetInput(
		bool (*InputExecutor)(UObject*),
		bool bPopUnhandledInput);
	void ClearAllLayersInternal(bool bRestoreDefaultInput);

	void RefreshTopLayerInput();
	void RefreshPostProcessSuspension();
	void ApplyLayerInput(const FUILayerEntry& Layer);
	void ApplyDefaultInput();

	APlayerController* GetLocalPlayerController() const;

	UPROPERTY(Transient)
	TObjectPtr<UUILayerRootWidget> LayerRootWidget;

	// HUD(MainUI) 아래에 깔리는 연출 전용 루트. LayerRootWidget 과 짝으로 관리한다.
	UPROPERTY(Transient)
	TObjectPtr<UUILayerRootWidget> BackdropRootWidget;

	UPROPERTY(Transient)
	TMap<FGameplayTag, TObjectPtr<UPanelWidget>> LayerContainers;

	// 현재 컨트롤러가 바인딩한 위젯 입력. 키 힌트 위젯이 표시할 액션을 여기서 읽는다.
	UPROPERTY(Transient)
	TObjectPtr<const UControllerInputConfig> WidgetInputConfig;

	TWeakObjectPtr<UMainUIBase> RegisteredMainUI;
	TArray<FUILayerEntry> LayerEntries;
	FUILayerHandle CachedTopLayerHandle;
	TWeakObjectPtr<UUserWidget> CachedInputWidget;
	FGameplayTag CachedInputModeTag;
	int32 NextLayerId = 1;
	bool bIsDeinitializing = false;
	bool bIsClearingLayers = false;
};
