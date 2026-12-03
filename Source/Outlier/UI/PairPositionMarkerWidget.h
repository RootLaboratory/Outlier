#pragma once

#include "UI/TargetPointHudWidget.h"
#include "TimerManager.h"
#include "PairPositionMarkerWidget.generated.h"

class UImage;
class UTexture2D;
enum class EOutlierPlayerRole : uint8;

UCLASS(Blueprintable)
class OUTLIER_API UPairPositionMarkerWidget : public UTargetPointWidget
{
	GENERATED_BODY()

public:
	explicit UPairPositionMarkerWidget(const FObjectInitializer& ObjectInitializer);
	void SetTargetRole(EOutlierPlayerRole Role);
	void SetRearIndicatorVisible(bool bVisible);
	double GetOffscreenArrowInset() const;
	void UpdateOffscreenArrow(FVector2D EdgeDirection);
	void PlayDamagePulse(float RemainingSeconds);
	void StopDamagePulse();
	void UpdateDamagePulse();

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair Marker")
	FVector2D MarkerSize = FVector2D(32.0);

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair Marker|Damage")
	FLinearColor DamagePulseColor = FLinearColor::Red;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair Marker|Damage", meta = (ClampMin = "0.001", Units = "s"))
	float DamagePulseDuration = 0.6f;

protected:
	virtual void NativeConstruct() override;
	virtual void NativeDestruct() override;

	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "Pair Marker")
	TObjectPtr<UImage> RoleIcon;
	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional), Category = "Pair Marker")
	TObjectPtr<UWidget> RearIndicator;
	// Canvas에서 역할 아이콘과 중심을 맞춘 Auto Size 이미지다.
	UPROPERTY(BlueprintReadOnly, meta = (BindWidgetOptional), Category = "Pair Marker|Offscreen Arrow")
	TObjectPtr<UImage> OffscreenArrow;

	// 지정한 반경이 작으면 아이콘과 화살표가 겹치지 않는 반경을 사용한다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair Marker|Offscreen Arrow", meta = (ClampMin = "0.0"))
	float OffscreenArrowRadius = 24.0f;

	// T_OffscreenIndicator_Arrow 원본의 왼쪽 방향을 화면 각도의 기준인 오른쪽에 맞춘다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair Marker|Offscreen Arrow", meta = (Units = "deg"))
	float OffscreenArrowAngleOffset = 180.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair Marker")
	TObjectPtr<UTexture2D> ShooterIcon;
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Pair Marker")
	TObjectPtr<UTexture2D> PartnerIcon;

private:
	friend class FPairPositionMarkerLifecycleTest;
	friend class FPairPositionMarkerDamageTest;

	void ApplyRoleIcon();
	void ApplyDamagePulseTint(float RemainingFraction);
	double GetOffscreenArrowOrbitRadius(double ArrowHalfDiagonal) const;
	EOutlierPlayerRole TargetRole;
	FTimerHandle DamagePulseTimer;
	TOptional<FLinearColor> OriginalRoleIconTint;
	FLinearColor DamagePulseStartTint;
};
