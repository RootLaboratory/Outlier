#include "UI/PairPositionMarkerWidget.h"

#include "Components/Image.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "OutlierPlayerState.h"

namespace
{
constexpr double OffscreenArrowGap = 4.0;
}

UPairPositionMarkerWidget::UPairPositionMarkerWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer), TargetRole(EOutlierPlayerRole::None)
{
	HudPresentation.MinScale = 1.0f;
	HudPresentation.MaxScale = 1.0f;
	HudPresentation.bKeepBehindCamera = true;
}

void UPairPositionMarkerWidget::NativeConstruct()
{
	Super::NativeConstruct();
	ApplyRoleIcon();
	SetRearIndicatorVisible(false);
	if (OffscreenArrow)
	{
		OffscreenArrow->SetRenderTransformPivot(FVector2D(0.5));
		UpdateOffscreenArrow(FVector2D::ZeroVector);
	}
	StopDamagePulse();
}

void UPairPositionMarkerWidget::SetRearIndicatorVisible(bool bVisible)
{
	if (RearIndicator)
	{
		RearIndicator->SetVisibility(bVisible ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
	}
}

double UPairPositionMarkerWidget::GetOffscreenArrowOrbitRadius(double ArrowHalfDiagonal) const
{
	// 두 이미지의 모서리를 포함하는 원 사이에 간격을 두면 대각선에서도 같은 반경으로 돌 수 있다.
	const double MarkerHalfDiagonal = MarkerSize.Size() * 0.5;
	return FMath::Max(double(OffscreenArrowRadius), MarkerHalfDiagonal + ArrowHalfDiagonal + OffscreenArrowGap);
}

double UPairPositionMarkerWidget::GetOffscreenArrowInset() const
{
	if (!OffscreenArrow)
	{
		return 0.0;
	}

	// 원형 이동과 이미지 회전을 모두 포함한 범위에서 마커 바깥으로 나오는 길이만 예약한다.
	const double ArrowHalfDiagonal = FVector2D(OffscreenArrow->GetBrush().GetImageSize()).Size() * 0.5;
	const double MarkerHalfExtent = FMath::Min(MarkerSize.X, MarkerSize.Y) * 0.5;
	return GetOffscreenArrowOrbitRadius(ArrowHalfDiagonal) + ArrowHalfDiagonal - MarkerHalfExtent;
}

void UPairPositionMarkerWidget::UpdateOffscreenArrow(FVector2D EdgeDirection)
{
	if (!OffscreenArrow)
	{
		return;
	}

	if (EdgeDirection.IsNearlyZero())
	{
		OffscreenArrow->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}

	// Canvas에서 맞춘 아이콘 중심을 기준으로 화살표를 옮기고, 이미지 자체는 그 자리에서 회전시킨다.
	const double ArrowHalfDiagonal = FVector2D(OffscreenArrow->GetBrush().GetImageSize()).Size() * 0.5;
	OffscreenArrow->SetRenderTranslation(EdgeDirection * GetOffscreenArrowOrbitRadius(ArrowHalfDiagonal));
	const double ScreenAngle = FMath::RadiansToDegrees(FMath::Atan2(EdgeDirection.Y, EdgeDirection.X));
	OffscreenArrow->SetRenderTransformAngle(FRotator::NormalizeAxis(float(ScreenAngle + OffscreenArrowAngleOffset)));
	OffscreenArrow->SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UPairPositionMarkerWidget::NativeDestruct()
{
	StopDamagePulse();
	Super::NativeDestruct();
}

void UPairPositionMarkerWidget::PlayDamagePulse(float RemainingSeconds)
{
	UWorld* World = GetWorld();
	if (!RoleIcon || !World || !FMath::IsFinite(RemainingSeconds) || RemainingSeconds <= 0.0f)
	{
		return;
	}

	FTimerManager& Timers = World->GetTimerManager();
	if (Timers.GetTimerRemaining(DamagePulseTimer) <= 0.0f)
	{
		StopDamagePulse();
		OriginalRoleIconTint = RoleIcon->GetColorAndOpacity();
		FLinearColor HitTint = DamagePulseColor;
		HitTint.A = OriginalRoleIconTint.GetValue().A;
		RoleIcon->SetColorAndOpacity(HitTint);
	}
	// 연속 피격은 현재 색에서 다시 복귀를 시작해 색이 갑자기 바뀌지 않도록 한다.
	DamagePulseStartTint = RoleIcon->GetColorAndOpacity();
	Timers.SetTimer(DamagePulseTimer, this, &ThisClass::StopDamagePulse, RemainingSeconds, false);
}

void UPairPositionMarkerWidget::StopDamagePulse()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(DamagePulseTimer);
	}
	if (OriginalRoleIconTint.IsSet() && RoleIcon)
	{
		RoleIcon->SetColorAndOpacity(OriginalRoleIconTint.GetValue());
	}
	OriginalRoleIconTint.Reset();
}

void UPairPositionMarkerWidget::UpdateDamagePulse()
{
	if (!OriginalRoleIconTint.IsSet())
	{
		return;
	}
	if (const UWorld* World = GetWorld())
	{
		const FTimerManager& Timers = World->GetTimerManager();
		const float Rate = Timers.GetTimerRate(DamagePulseTimer);
		if (Rate > 0.0f)
		{
			ApplyDamagePulseTint(Timers.GetTimerRemaining(DamagePulseTimer) / Rate);
		}
	}
}

void UPairPositionMarkerWidget::ApplyDamagePulseTint(float RemainingFraction)
{
	const float Blend = FMath::Clamp(RemainingFraction, 0.0f, 1.0f);
	RoleIcon->SetColorAndOpacity(FMath::Lerp(OriginalRoleIconTint.GetValue(), DamagePulseStartTint, Blend));
}

void UPairPositionMarkerWidget::SetTargetRole(EOutlierPlayerRole Role)
{
	if (TargetRole != Role)
	{
		TargetRole = Role;
		ApplyRoleIcon();
	}
}

void UPairPositionMarkerWidget::ApplyRoleIcon()
{
	if (!RoleIcon)
	{
		return;
	}

	UTexture2D* Texture = nullptr;
	switch (TargetRole)
	{
	case EOutlierPlayerRole::Shooter:
		Texture = ShooterIcon.Get();
		break;
	case EOutlierPlayerRole::Partner:
		Texture = PartnerIcon.Get();
		break;
	default:
		break;
	}
	// WBP의 ScaleBox가 역할별 원본 비율을 유지할 수 있도록 브러시 크기도 갱신한다.
	if (Texture && RoleIcon->GetBrush().GetResourceObject() == Texture)
	{
		RoleIcon->SetBrushSize(FVector2D(Texture->GetSizeX(), Texture->GetSizeY()));
	}
	RoleIcon->SetBrushFromTexture(Texture, true);
}
