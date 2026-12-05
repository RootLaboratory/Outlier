#include "Shooter/ShooterPlayerController.h"

#include "Drone/Partner/PartnerCharacter.h"
#include "OutlierPlayerState.h"
#include "UI/HackMiniGamePreviewWidget.h"

void AShooterPlayerController::ClientStartPartnerHackPreview_Implementation(APartnerCharacter* Partner, uint32 RequestId,
	const TSoftClassPtr<UHackMiniGamePreviewWidget>& WidgetClass, float Height)
{
	if (!IsLocalController() || !IsValid(Partner) || !RequestId || WidgetClass.IsNull()) return;
	ClearPartnerHackPreview();
	HackPreviewPartner = Partner;
	PartnerHackPreviewRequest = RequestId;
	PartnerHackPreviewClass = WidgetClass;
	PartnerHackPreviewHeight = Height;
}

void AShooterPlayerController::ClientReceiveFirstPartnerHackPreviewFrame_Implementation(APartnerCharacter* Partner,
	uint32 RequestId, const TArray<uint8>& Frame)
{
	if (RequestId && RequestId == PartnerHackPreviewRequest && Partner == HackPreviewPartner.Get()
		&& !bPartnerHackPreviewHasFrame && !Frame.IsEmpty() && Frame.Num() <= HackMiniGamePreview::MaxFrameBytes)
	{
		PendingFirstPartnerHackPreviewFrame = Frame;
	}
}

void AShooterPlayerController::ClientReceivePartnerHackPreview_Implementation(APartnerCharacter* Partner, uint32 RequestId,
	const FHackMiniGamePreviewChunk& Chunk)
{
	if (RequestId == PartnerHackPreviewRequest && Partner == HackPreviewPartner.Get()
		&& PartnerHackPreviewWidget && PartnerHackPreviewWidget->ReceiveFrameChunk(Chunk))
	{
		MarkPartnerHackPreviewFrameReceived();
	}
}

void AShooterPlayerController::MarkPartnerHackPreviewFrameReceived()
{
	bPartnerHackPreviewHasFrame = true;
	PartnerHackPreviewLastFrame = FPlatformTime::Seconds();
	PendingFirstPartnerHackPreviewFrame.Reset();
}

void AShooterPlayerController::ClientStopPartnerHackPreview_Implementation(APartnerCharacter* Partner, uint32 RequestId)
{
	if (RequestId == PartnerHackPreviewRequest && (!HackPreviewPartner.IsValid() || Partner == HackPreviewPartner.Get()))
	{
		ClearPartnerHackPreview();
	}
}

void AShooterPlayerController::ClearPartnerHackPreview()
{
	if (PartnerHackPreviewLayer) PartnerHackPreviewLayer->Release();
	PartnerHackPreviewLayer = nullptr;
	PartnerHackPreviewWidget = nullptr;
	HackPreviewPartner.Reset();
	PartnerHackPreviewClass.Reset();
	PendingFirstPartnerHackPreviewFrame.Reset();
	PartnerHackPreviewRequest = 0;
	bPartnerHackPreviewHasFrame = false;
}

void AShooterPlayerController::UpdatePartnerHackPreview()
{
	const APartnerCharacter* Partner = HackPreviewPartner.Get();
	const AOutlierPlayerState* State = GetPlayerState<AOutlierPlayerState>();
	if (!Partner || (State && (State->IsOnlyASpectator() || State->GetPlayerRole() == EOutlierPlayerRole::Partner)))
	{
		ClearPartnerHackPreview();
		return;
	}
	if (!State || !State->IsShooterPlayer() || State->GetPartnerCharacter() != Partner)
	{
		if (PartnerHackPreviewWidget) PartnerHackPreviewWidget->SetVisibility(ESlateVisibility::Collapsed);
		return;
	}
	if (!PartnerHackPreviewWidget)
	{
		UClass* WidgetClass = PartnerHackPreviewClass.LoadSynchronous();
		PartnerHackPreviewWidget = WidgetClass ? CreateWidget<UHackMiniGamePreviewWidget>(this, WidgetClass) : nullptr;
		if (!PartnerHackPreviewWidget)
		{
			UE_LOG(LogTemp, Warning, TEXT("[HackMiniGamePreview] Could not create Shooter widget for request %u"), PartnerHackPreviewRequest);
			ClearPartnerHackPreview();
			return;
		}
	}
	if (!PartnerHackPreviewLayer)
	{
		PartnerHackPreviewLayer = UTargetPointHudWidget::CreateForPlayer(this, this);
		if (!PartnerHackPreviewLayer) return;
		PartnerHackPreviewLayer->AddContent(PartnerHackPreviewWidget);
	}
	if (!PendingFirstPartnerHackPreviewFrame.IsEmpty())
	{
		if (PartnerHackPreviewWidget->DisplayFrame(PendingFirstPartnerHackPreviewFrame))
		{
			MarkPartnerHackPreviewFrameReceived();
		}
		else
		{
			PendingFirstPartnerHackPreviewFrame.Reset();
		}
	}
	const double FrameAge = FPlatformTime::Seconds() - PartnerHackPreviewLastFrame;
	const bool bFrameFresh = FrameAge < HackMiniGamePreview::FrameTimeout;
	const bool bShow = bPartnerHackPreviewHasFrame && !Partner->IsHidden() && bFrameFresh;
	FTargetPointHudSettings Settings = PartnerHackPreviewWidget->HudPresentation;
	Settings.MinScale = Settings.MaxScale = 1.0f;
	Settings.bKeepBehindCamera = false;
	Settings.bClampToViewportEdges = false;
	const FVector Point = Partner->GetActorLocation() + FVector::UpVector * PartnerHackPreviewHeight;
	const FVector2D Size = PartnerHackPreviewWidget->GetDesiredSize();
	PartnerHackPreviewLayer->UpdateContent(PartnerHackPreviewWidget, bShow, Point,
		Size.X > 0.0 && Size.Y > 0.0 ? Size : FVector2D(256.0, 144.0), Settings, FVector2D(0.5, 1.0));
}
