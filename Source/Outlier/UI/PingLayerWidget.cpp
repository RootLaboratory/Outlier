#include "UI/PingLayerWidget.h"

#include "Components/CanvasPanelSlot.h"
#include "Components/Image.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "GameFramework/GameStateBase.h"
#include "MainUIBase.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
const FName PingEntranceProgressParameter(TEXT("PingEntranceProgress"));
const FName PingMarkerHeightParameter(TEXT("PingMarkerHeight"));
const FName PingMarkerTextureParameter(TEXT("PingMarkerTexture"));
const FName RemotePingColorParameter(TEXT("RemotePingColor"));
const FName IsRemotePingParameter(TEXT("IsRemotePing"));
}

UPingLayerWidget::UPingLayerWidget(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	static ConstructorHelpers::FObjectFinderOptional<UMaterialInterface> DefaultMarkerMaterial(
		TEXT("/Game/Material/Widget/M_PingMarker.M_PingMarker"));
	PingMarkerMaterial = DefaultMarkerMaterial.Get();
	HudPresentation.bKeepBehindCamera = true;
	// 핑은 UI 마커라 거리와 상관없이 같은 크기로 보인다. 원근 스케일을 끈다.
	HudPresentation.MinScale = 1.0f;
	HudPresentation.MaxScale = 1.0f;
}

UPingLayerWidget* UPingLayerWidget::FindForPlayer(const APlayerController* Controller)
{
	const AFirstPersonPlayerController* FirstPersonController = Cast<AFirstPersonPlayerController>(Controller);
	const UMainUIBase* MainUI = FirstPersonController ? FirstPersonController->GetMainUIInstance() : nullptr;
	return MainUI ? Cast<UPingLayerWidget>(MainUI->PingLayer) : nullptr;
}

void UPingLayerWidget::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	SetVisibility(ESlateVisibility::SelfHitTestInvisible);

	UTexture* MarkerTexture = nullptr;
	if (PingMarkerMaterial && PingMarkerMaterial->GetTextureParameterValue(
		FHashedMaterialParameterInfo(PingMarkerTextureParameter), MarkerTexture) && MarkerTexture)
	{
		for (UImage* Image : { ShooterPingImage.Get(), PartnerPingImage.Get() })
		{
			if (Image && Image->GetBrush().GetResourceObject() == MarkerTexture)
			{
				Image->SetBrushFromMaterial(PingMarkerMaterial);
			}
		}
	}

	HidePing(EOutlierPlayerRole::Shooter);
	HidePing(EOutlierPlayerRole::Partner);
}

UPingLayerWidget::FActivePing* UPingLayerWidget::GetActivePing(EOutlierPlayerRole Role)
{
	switch (Role)
	{
	case EOutlierPlayerRole::Shooter: return &ShooterPing;
	case EOutlierPlayerRole::Partner: return &PartnerPing;
	default: return nullptr;
	}
}

UImage* UPingLayerWidget::GetPingImage(EOutlierPlayerRole Role) const
{
	switch (Role)
	{
	case EOutlierPlayerRole::Shooter: return ShooterPingImage;
	case EOutlierPlayerRole::Partner: return PartnerPingImage;
	default: return nullptr;
	}
}

double UPingLayerWidget::GetServerTime() const
{
	const AGameStateBase* GameState = GetWorld() ? GetWorld()->GetGameState() : nullptr;
	return GameState ? GameState->GetServerWorldTimeSeconds() : 0.0;
}

FVector2D UPingLayerWidget::GetPingImageSize(const UImage& Image, float& OutMarkerHeight) const
{
	const FSlateBrush& Brush = Image.GetBrush();
	UTexture* Texture = Cast<UTexture>(Brush.GetResourceObject());
	OutMarkerHeight = 1.0f;
	if (const UMaterialInterface* BrushMaterial = Cast<UMaterialInterface>(Brush.GetResourceObject()))
	{
		if (BrushMaterial->GetTextureParameterValue(FHashedMaterialParameterInfo(PingMarkerTextureParameter), Texture))
		{
			BrushMaterial->GetScalarParameterValue(FHashedMaterialParameterInfo(PingMarkerHeightParameter), OutMarkerHeight);
			OutMarkerHeight = FMath::Clamp(OutMarkerHeight, 0.01f, 1.0f);
		}
	}
	FVector2D SourceSize = Texture
		? FVector2D(Texture->GetSurfaceWidth(), Texture->GetSurfaceHeight())
		: FVector2D::ZeroVector;
	if (SourceSize.X <= 0.0 || SourceSize.Y <= 0.0)
	{
		SourceSize = FVector2D(Brush.GetImageSize());
	}
	if (SourceSize.X <= 0.0 || SourceSize.Y <= 0.0)
	{
		return FVector2D(48.0, 48.0 / OutMarkerHeight);
	}
	SourceSize.Y /= OutMarkerHeight;
	return SourceSize * FMath::Max(0.01f, PingImageScale);
}

void UPingLayerWidget::ShowPing(EOutlierPlayerRole Role, const FOutlierPingState& Ping, bool bOwnPing)
{
	FActivePing* Active = GetActivePing(Role);
	UImage* Image = GetPingImage(Role);
	if (!Active || !Image)
	{
		return;
	}
	// 같은 핑의 중복 복제는 남은 시간을 건드리지 않는다.
	const bool bNewPing = !Active->bVisible || Active->Sequence != Ping.Sequence;
	Active->Location = Ping.Location;
	Active->StartServerTime = Ping.StartServerTime;
	Active->Sequence = Ping.Sequence;
	Active->bVisible = true;
	if (bNewPing)
	{
		Active->EntranceElapsed = 0.0f;
	}
	if (UMaterialInstanceDynamic* Material = Image->GetDynamicMaterial())
	{
		Material->SetVectorParameterValue(RemotePingColorParameter, RemotePingColor);
		Material->SetScalarParameterValue(IsRemotePingParameter, bOwnPing ? 0.0f : 1.0f);
	}
	// 서버 시작 시각 기준이라 늦게 받은 핑은 남은 시간만큼만 보이고, 이미 끝난 핑은 바로 숨는다.
	if (UpdatePingPlacement(Role) && bNewPing)
	{
		OnPingStarted(Role, bOwnPing);
	}
}

void UPingLayerWidget::HidePing(EOutlierPlayerRole Role)
{
	if (FActivePing* Active = GetActivePing(Role))
	{
		Active->bVisible = false;
	}
	if (UImage* Image = GetPingImage(Role))
	{
		Image->SetVisibility(ESlateVisibility::Collapsed);
	}
}

void UPingLayerWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);
	// 핑이 정지해 있어도 카메라 회전에 따라 화면 위치가 변한다. 보이는 핑만 갱신한다.
	for (const EOutlierPlayerRole Role : { EOutlierPlayerRole::Shooter, EOutlierPlayerRole::Partner })
	{
		if (const FActivePing* Active = GetActivePing(Role); Active && Active->bVisible)
		{
			UpdatePingPlacement(Role, InDeltaTime);
		}
	}
}

bool UPingLayerWidget::UpdatePingPlacement(EOutlierPlayerRole Role, float InDeltaTime)
{
	FActivePing* Active = GetActivePing(Role);
	UImage* Image = GetPingImage(Role);
	if (!Active || !Image || !Active->bVisible)
	{
		return false;
	}
	if (GetServerTime() - Active->StartServerTime >= PingDuration)
	{
		HidePing(Role);
		return false;
	}
	// 정지 상태의 화살표 끝을 핑 좌표에 맞추고, 브러시 아래 여백은 반동에 쓴다.
	float MarkerHeight;
	const FVector2D PingImageSize = GetPingImageSize(*Image, MarkerHeight);
	const FVector2D PingPivot(0.5, MarkerHeight);
	FVector2D Position;
	float Scale = 1.0f;
	if (!HudPresentation.Project(GetOwningPlayer(), Active->Location, PingImageSize, Position, Scale, PingPivot))
	{
		// 투영 실패는 일시적일 수 있으니 핑은 유지하고 이번 프레임만 숨긴다.
		Image->SetVisibility(ESlateVisibility::Collapsed);
		return true;
	}
	if (UCanvasPanelSlot* CanvasSlot = Cast<UCanvasPanelSlot>(Image->Slot))
	{
		CanvasSlot->SetAutoSize(false);
		CanvasSlot->SetAnchors(FAnchors(0.0f, 0.0f));
		CanvasSlot->SetAlignment(PingPivot);
		CanvasSlot->SetSize(PingImageSize);
		CanvasSlot->SetPosition(Position + PingImageSize * Scale * PingPivot);
	}
	Image->SetRenderTransformPivot(PingPivot);
	Image->SetRenderScale(FVector2D(Scale));
	const float EntranceDuration = FMath::Max(0.01f, PingEntranceDuration);
	if (Active->EntranceElapsed < EntranceDuration)
	{
		if (Image->IsVisible())
		{
			Active->EntranceElapsed = FMath::Min(EntranceDuration, Active->EntranceElapsed + InDeltaTime);
		}
		if (UMaterialInstanceDynamic* Material = Image->GetDynamicMaterial())
		{
			Material->SetScalarParameterValue(PingEntranceProgressParameter, Active->EntranceElapsed / EntranceDuration);
		}
	}
	Image->SetVisibility(ESlateVisibility::HitTestInvisible);
	return true;
}
