#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "OutlierPlayerState.h"
#include "UI/TargetPointHudWidget.h"
#include "PingLayerWidget.generated.h"

class APlayerController;
class UImage;
class UMaterialInterface;

// 마우스 휠 클릭 핑 표시 레이어. Shooter/GangTong 메인 HUD WBP 안에 PingLayer라는 이름으로 미리 배치해 캐싱한다.
// 평소에는 Image를 접어 두고, PlayerState가 핑 복제를 받으면 ShowPing/HidePing으로 해당 역할 Image만 켜고 끈다.
// 틱에서 핑의 화면 위치, 등장 연출, 만료를 갱신한다. HUD가 사망 등으로 접히면 함께 숨는다.
// WBP 구성: 루트 CanvasPanel 아래 ShooterPingImage / PartnerPingImage (둘 다 CanvasPanel 직속, 레이어는 화면 전체 앵커).
// SizeBox 등으로 감싸면 CanvasPanelSlot이 아니어서 위치·크기가 적용되지 않는다.
UCLASS(Abstract, Blueprintable)
class OUTLIER_API UPingLayerWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	UPingLayerWidget(const FObjectInitializer& ObjectInitializer);

	// 해당 Controller의 Character HUD에 캐싱된 PingLayer. 없으면 null.
	static UPingLayerWidget* FindForPlayer(const APlayerController* Controller);

	// 새 Sequence면 남은 시간을 처음부터 다시 시작하고 OnPingStarted를 부른다.
	void ShowPing(EOutlierPlayerRole Role, const FOutlierPingState& Ping, bool bOwnPing);
	void HidePing(EOutlierPlayerRole Role);

protected:
	virtual void NativeOnInitialized() override;
	virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

	// 핑이 보이는 시간(초). WBP에서 덮어쓴다. 새 핑이 오면 남은 시간이 이 값으로 다시 시작된다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ping", meta = (ClampMin = "0.1", Units = "s"))
	float PingDuration = 4.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ping", meta = (ClampMin = "0.01", Units = "s"))
	float PingEntranceDuration = 0.26f;

	// 화면 투영 설정. 기본값은 화면 밖 핑을 가장자리에 붙여 보여 준다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ping")
	FTargetPointHudSettings HudPresentation;

	// 핑 이미지 크기 = 브러시 텍스처 원본 해상도 × 이 배율. 텍스처 비율을 그대로 유지한다.
	// 기본값은 310px 높이 텍스처가 약 48px로 보이도록 맞춘 값이다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ping", meta = (ClampMin = "0.01"))
	float PingImageScale = 0.155f;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Ping")
	TObjectPtr<UImage> ShooterPingImage;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Ping")
	TObjectPtr<UImage> PartnerPingImage;

	// 위젯 블루프린트 클래스 기본값에서 두 핑 이미지에 적용할 UI 머티리얼을 지정한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ping")
	TObjectPtr<UMaterialInterface> PingMarkerMaterial;

	// 핑을 찍은 플레이어와 다른 화면에서 사용할 색상.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ping")
	FLinearColor RemotePingColor = FLinearColor(0.20f, 0.70f, 1.0f, 1.0f);

	// 새 핑이 표시되기 시작할 때(재입력 포함) 연출용으로 호출된다.
	UFUNCTION(BlueprintImplementableEvent, Category = "Ping")
	void OnPingStarted(EOutlierPlayerRole Role, bool bOwnPing);

private:
	struct FActivePing
	{
		FVector Location = FVector::ZeroVector;
		double StartServerTime = 0.0;
		uint32 Sequence = 0;
		float EntranceElapsed = 0.0f;
		bool bVisible = false;
	};

	FActivePing* GetActivePing(EOutlierPlayerRole Role);
	UImage* GetPingImage(EOutlierPlayerRole Role) const;
	double GetServerTime() const;
	// 원본 이미지의 크기에 배율과 반동 여백을 적용한다.
	FVector2D GetPingImageSize(const UImage& Image, float& OutMarkerHeight) const;
	// 만료됐으면 숨기고 false. 아니면 화면 위치를 갱신한다.
	bool UpdatePingPlacement(EOutlierPlayerRole Role, float InDeltaTime = 0.0f);

	FActivePing ShooterPing;
	FActivePing PartnerPing;
};
