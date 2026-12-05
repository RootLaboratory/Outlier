#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "UILayerKeyHintWidget.generated.h"

class UInputActionKeyDisplayWidget;

UCLASS(Abstract, Blueprintable)
class OUTLIER_API UUILayerKeyHintWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintCallable, Category = "UI|Input")
	void RefreshKeyTexts();

	UFUNCTION(BlueprintCallable, Category = "UI|Input")
	void SetConfirmedHintText(const FText& InHintText);

	UFUNCTION(BlueprintCallable, Category = "UI|Input")
	void SetEscapeHintText(const FText& InHintText);

	UFUNCTION(BlueprintCallable, Category = "UI|Input")
	void SetSettingBackupHintText(const FText& InHintText);

	UFUNCTION(BlueprintCallable, Category = "UI|Input")
	void ClearHintTextOverrides();

protected:
	virtual void NativeConstruct() override;

	// 각각 Confirm/Escape용 IA를 물고 있다가, 리바인드가 일어나면 스스로
	// 표시를 갱신하는 공용 키 표시 부품이다.
	// 실제 IA는 RefreshKeyTexts에서 UI Layer의 InputConfig로부터 얻어와
	// 매 프레임이 아니라 필요할 때만 꽂아준다.
	UPROPERTY(BlueprintReadOnly, meta = (BindWidget))
	TObjectPtr<UInputActionKeyDisplayWidget> ConfirmedKeyDisplay;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget))
	TObjectPtr<UInputActionKeyDisplayWidget> EscapeKeyDisplay;

	// 설정 화면 전용 힌트(WBP_SettingHintKey)에만 배치한다. 없는 힌트 WBP는 영향받지 않는다.
	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional))
	TObjectPtr<UInputActionKeyDisplayWidget> SettingBackupKeyDisplay;
};
