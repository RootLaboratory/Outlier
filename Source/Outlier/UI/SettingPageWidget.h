#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "SettingPageWidget.generated.h"

class ULocalPlayerSettingsSubsystem;
class UScrollBar;
class UScrollBox;
class SScrollBarTrack;

UENUM(BlueprintType)
enum class ESettingPageInput : uint8
{
	Confirm, Up, Down, Left, Right, Escape
};

// Only the containing SettingWidget receives layer input. Pages consume injected input.
UCLASS(Abstract, Blueprintable)
class OUTLIER_API USettingPageWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	virtual void ActivatePage();
	virtual void DeactivatePage();
	virtual bool HandlePageInput(ESettingPageInput Input);
	virtual bool HandlePageKeyDown(const FKeyEvent& KeyEvent);
	virtual void HandlePagePointerDown(const FPointerEvent& PointerEvent);
	virtual bool IsCapturingKeyboardInput() const { return false; }
	void FocusPage(bool bLastTarget = false);

	// SettingBackup 입력: 이 페이지가 담당하는 값만 캐싱해 둔 게임 초기값으로 되돌린다.
	bool ResetPageToDefaultSettings();

	DECLARE_MULTICAST_DELEGATE(FOnKeyboardCaptureRequested);
	FOnKeyboardCaptureRequested OnKeyboardCaptureRequested;

protected:
	virtual void NativePreConstruct() override;
	virtual void NativeConstruct() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;
	virtual void RebuildKeyboardFocusTargets();
	virtual void FocusCurrentKeyboardTarget();
	bool MoveKeyboardFocus(int32 Direction);
	ULocalPlayerSettingsSubsystem* GetSettingsSubsystem() const;

	// 게임 초기값을 페이지에 캐싱한다. 준비가 안 됐으면 false를 돌려 다음 Construct/리셋 때 다시 시도한다.
	virtual bool CacheDefaultSettings() { return true; }
	// 캐싱된 초기값을 실제 설정에 적용한다. 호출 시점에는 캐싱이 끝나 있다.
	virtual bool ApplyDefaultSettings() { return false; }

	// Optional pair: PageScrollBox's own bar is hidden and PageScrollBar, placed anywhere in the layout, drives it.
	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional), Category = "Setting|Scroll")
	TObjectPtr<UScrollBox> PageScrollBox;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional), Category = "Setting|Scroll")
	TObjectPtr<UScrollBar> PageScrollBar;

	// UI units. Zero keeps the standard content-proportional thumb.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Setting|Scroll", meta = (ClampMin = "0.0"))
	float PageScrollBarThumbLength = 0.0f;

	// Used only in the designer before Slate has an arranged track geometry.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Setting|Scroll", meta = (ClampMin = "1.0"))
	float PageScrollBarPreviewTrackLength = 600.0f;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UWidget>> KeyboardFocusTargets;
	int32 CurrentFocusedIndex = INDEX_NONE;

private:
	bool EnsureDefaultSettingsCached();
	bool bDefaultSettingsCached = false;

	void UpdatePageScrollBar();
	float GetFixedThumbFraction();
	TWeakPtr<SScrollBarTrack> CachedScrollBarTrack;
	void HandlePageScrollBarScrolled(float OffsetFraction);
};
