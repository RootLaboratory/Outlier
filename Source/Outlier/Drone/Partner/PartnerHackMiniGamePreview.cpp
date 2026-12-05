#include "Drone/Partner/PartnerHackComponent.h"

#include "Drone/Partner/HackableComponent.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Components/Widget.h"
#include "Framework/Application/SlateApplication.h"
#include "ImageUtils.h"
#include "Input/HittestGrid.h"
#include "Misc/App.h"
#include "OutlierGameMode.h"
#include "OutlierPlayerState.h"
#include "RHIGPUReadback.h"
#include "Shooter/ShooterPlayerController.h"
#include "Slate/WidgetRenderer.h"
#include "TextureResource.h"
#include "UI/HackMiniGameWidget.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/SNullWidget.h"
#include "Widgets/SCanvas.h"

struct FHackMiniGamePreviewReadback
{
	FRHIGPUTextureReadback Pixels{TEXT("HackMiniGamePreview")};
	TAtomic<bool> bCopyEnqueued{false};
};

namespace
{
	void DrawPreviewSource(FWidgetRenderer& Renderer, UTextureRenderTarget2D* Target,
		const TSharedRef<SWidget>& Content, const FGeometry& PaintGeometry, FVector2D DesktopOffset)
	{
		const FSlateRect PaintBounds = PaintGeometry.GetLayoutBoundingRect();
		// Keep the on-screen layout and desktop offset. Only the offscreen output moves to (0,0).
		const TSharedPtr<SWidget> OriginalParent = Content->GetParentWidget();
		const TSharedRef<SVirtualWindow> Window = SNew(SVirtualWindow).Size(PaintBounds.GetSize());
		Window->SetContent(Content);
		FHittestGrid CaptureHitTests;
		const FPaintArgs PaintArgs(nullptr, CaptureHitTests, DesktopOffset, FSlateApplication::Get().GetCurrentTime(), 0.0f);
		Renderer.ViewOffset = -FVector2D(PaintBounds.GetTopLeft());
		Renderer.DrawWindow(PaintArgs, Target, Window, PaintGeometry, PaintBounds, 0.0f);
		Window->SetContent(SNullWidget::NullWidget);
		Content->AssignParentWidget(OriginalParent);
		Renderer.ViewOffset = FVector2D::ZeroVector;
	}
}

AShooterPlayerController* UPartnerHackComponent::ResolveMiniGamePreviewShooter() const
{
	const AOutlierPlayerState* PartnerState = PartnerCharacter ? PartnerCharacter->GetPlayerState<AOutlierPlayerState>() : nullptr;
	const UWorld* World = GetWorld();
	const AOutlierGameMode* GameMode = World ? World->GetAuthGameMode<AOutlierGameMode>() : nullptr;
	if (!PartnerState || !PartnerState->IsPartnerPlayer() || PartnerState->IsOnlyASpectator() || !GameMode) return nullptr;
	const AOutlierPlayerState* ShooterState = GameMode->FindPairedPlayerState(*PartnerState);
	return ShooterState && ShooterState->IsShooterPlayer() && !ShooterState->IsOnlyASpectator()
		&& ShooterState->GetPartnerCharacter() == PartnerCharacter
		? Cast<AShooterPlayerController>(ShooterState->GetPlayerController()) : nullptr;
}

bool UPartnerHackComponent::StartServerMiniGamePreview()
{
	StopServerMiniGamePreview();
	if (!HackMiniGamePreviewWidgetClass || !ActiveHackRequestId) return false;
	AShooterPlayerController* Shooter = ResolveMiniGamePreviewShooter();
	if (!Shooter) return false;
	PreviewShooter = Shooter;
	ServerPreviewRequest = ActiveHackRequestId;
	Shooter->ClientStartPartnerHackPreview(PartnerCharacter, ServerPreviewRequest, TSoftClassPtr<UHackMiniGamePreviewWidget>(HackMiniGamePreviewWidgetClass.Get()),
		HackMiniGamePreviewHeight);
	return true;
}

void UPartnerHackComponent::StopServerMiniGamePreview()
{
	if (AShooterPlayerController* Shooter = PreviewShooter.Get())
	{
		Shooter->ClientStopPartnerHackPreview(PartnerCharacter, ServerPreviewRequest);
	}
	PreviewShooter.Reset();
	ServerPreviewRequest = ServerPreviewSequence = ServerPreviewChunks = 0;
	ServerPreviewChunkCount = 0;
	LastServerPreviewFrameTime = 0.0;
	bServerPreviewRelayedFirstFrame = false;
	ServerPreviewReceivingFrame.Reset();
	ServerPreviewSendingFrame.Reset();
	ServerPreviewNextFrame.Reset();
	ServerPreviewSendIndex = 0;
}

void UPartnerHackComponent::ServerStopHackMiniGamePreview_Implementation(uint32 RequestId)
{
	if (RequestId != 0 && RequestId == ServerPreviewRequest) StopServerMiniGamePreview();
}

AShooterPlayerController* UPartnerHackComponent::ResolveActiveMiniGamePreviewShooter(uint32 RequestId)
{
	if (!RequestId || RequestId != ServerPreviewRequest || RequestId != ActiveHackRequestId
		|| !IsValid(ActiveHackableComponent) || !IsActiveHackLifetimeCurrent()) return nullptr;
	AShooterPlayerController* Shooter = PreviewShooter.Get();
	if (!Shooter || Shooter != ResolveMiniGamePreviewShooter())
	{
		StopServerMiniGamePreview();
		return nullptr;
	}
	return Shooter;
}

void UPartnerHackComponent::ServerRelayFirstHackMiniGamePreviewFrame_Implementation(uint32 RequestId, const TArray<uint8>& Frame)
{
	using namespace HackMiniGamePreview;
	if (bServerPreviewRelayedFirstFrame || Frame.IsEmpty() || Frame.Num() > MaxFrameBytes) return;
	if (AShooterPlayerController* Shooter = ResolveActiveMiniGamePreviewShooter(RequestId))
	{
		bServerPreviewRelayedFirstFrame = true;
		Shooter->ClientReceiveFirstPartnerHackPreviewFrame(PartnerCharacter, RequestId, Frame);
	}
}

void UPartnerHackComponent::ServerRelayHackMiniGamePreview_Implementation(uint32 RequestId, const FHackMiniGamePreviewChunk& Chunk)
{
	using namespace HackMiniGamePreview;
	if (!Chunk.IsValid() || Chunk.Sequence <= 1 || Chunk.Sequence < ServerPreviewSequence) return;
	if (!ResolveActiveMiniGamePreviewShooter(RequestId)) return;

	if (Chunk.Sequence != ServerPreviewSequence)
	{
		const double Now = FPlatformTime::Seconds();
		ServerPreviewSequence = Chunk.Sequence;
		ServerPreviewChunks = 0;
		// Allow jitter between accepted frames, but never accept unbounded chunks from a client.
		ServerPreviewChunkCount = Now - LastServerPreviewFrameTime >= FrameInterval * 0.5 ? Chunk.Count : 0;
		ServerPreviewReceivingFrame.SetNum(ServerPreviewChunkCount);
		if (ServerPreviewChunkCount) LastServerPreviewFrameTime = Now;
	}
	const uint32 IndexBit = 1u << Chunk.Index;
	if (Chunk.Count != ServerPreviewChunkCount || (ServerPreviewChunks & IndexBit) != 0) return;
	ServerPreviewChunks |= IndexBit;
	ServerPreviewReceivingFrame[Chunk.Index] = Chunk;
	if (ServerPreviewChunks == (1u << ServerPreviewChunkCount) - 1u)
	{
		// Keep the in-flight frame intact and replace only the frame that has not started sending.
		ServerPreviewNextFrame = MoveTemp(ServerPreviewReceivingFrame);
	}
}

void UPartnerHackComponent::FlushServerMiniGamePreview()
{
	if (ServerPreviewSendingFrame.IsEmpty() && ServerPreviewNextFrame.IsEmpty()) return;
	AShooterPlayerController* Shooter = ResolveActiveMiniGamePreviewShooter(ServerPreviewRequest);
	if (!Shooter) return;

	if (ServerPreviewSendingFrame.IsEmpty())
	{
		ServerPreviewSendingFrame = MoveTemp(ServerPreviewNextFrame);
	}

	const UNetConnection* ShooterConnection = Shooter->GetNetConnection();
	const bool bLocalShooter = Shooter->IsLocalController();
	for (; ServerPreviewSendIndex < ServerPreviewSendingFrame.Num(); ++ServerPreviewSendIndex)
	{
		const FHackMiniGamePreviewChunk& Chunk = ServerPreviewSendingFrame[ServerPreviewSendIndex];
		const bool bNetReady = ShooterConnection && ShooterConnection->IsNetReady();
		if (!bLocalShooter && !bNetReady) return;
		Shooter->ClientReceivePartnerHackPreview(PartnerCharacter, ServerPreviewRequest, Chunk);
	}
	ServerPreviewSendingFrame.Reset();
	ServerPreviewSendIndex = 0;
}

void UPartnerHackComponent::StopLocalMiniGamePreview()
{
	const uint32 RequestId = LocalPreviewRequest;
	LocalPreviewRequest = LocalPreviewSequence = 0;
	LocalPreviewSendingFrame.Reset();
	LocalPreviewSendIndex = 0;
	NextPreviewCaptureTime = 0.0;
	MiniGamePreviewReadback.Reset();
	if (MiniGamePreviewRenderer)
	{
		BeginCleanup(MiniGamePreviewRenderer);
		MiniGamePreviewRenderer = nullptr;
	}
	MiniGamePreviewCaptureTarget = nullptr;
	MiniGamePreviewSourceTarget = nullptr;
	if (RequestId && GetOwner() && !GetOwner()->IsActorBeingDestroyed() && PartnerCharacter && PartnerCharacter->IsLocallyControlled())
	{
		ServerStopHackMiniGamePreview(RequestId);
	}
}

void UPartnerHackComponent::FlushLocalMiniGamePreview()
{
	using namespace HackMiniGamePreview;
	const UNetDriver* NetDriver = PartnerCharacter->GetNetDriver();
	const UNetConnection* ServerConnection = NetDriver ? NetDriver->ServerConnection.Get() : nullptr;
	const bool bLocalServer = PartnerCharacter->HasAuthority();
	FHackMiniGamePreviewChunk Chunk;
	Chunk.Sequence = LocalPreviewSequence;
	Chunk.Count = FMath::DivideAndRoundUp(static_cast<int32>(LocalPreviewSendingFrame.Num()), ChunkBytes);
	for (; LocalPreviewSendIndex < Chunk.Count; ++LocalPreviewSendIndex)
	{
		Chunk.Index = LocalPreviewSendIndex;
		const bool bNetReady = ServerConnection && ServerConnection->IsNetReady();
		if (!bLocalServer && !bNetReady) return;

		const int32 Offset = LocalPreviewSendIndex * ChunkBytes;
		Chunk.Bytes.Reset();
		Chunk.Bytes.Append(LocalPreviewSendingFrame.GetData() + Offset,
			FMath::Min(ChunkBytes, static_cast<int32>(LocalPreviewSendingFrame.Num()) - Offset));
		ServerRelayHackMiniGamePreview(LocalPreviewRequest, Chunk);
	}
	LocalPreviewSendingFrame.Reset();
	LocalPreviewSendIndex = 0;
}

void UPartnerHackComponent::CaptureMiniGamePreview()
{
	using namespace HackMiniGamePreview;
	if (!HackMiniGameWidget || !PartnerCharacter || !PartnerCharacter->IsLocallyControlled()
		|| !FApp::CanEverRender() || GUsingNullRHI || !FSlateApplication::IsInitialized())
	{
		StopLocalMiniGamePreview();
		return;
	}

	if (!LocalPreviewSendingFrame.IsEmpty())
	{
		FlushLocalMiniGamePreview();
		if (!LocalPreviewSendingFrame.IsEmpty()) return;
	}

	if (MiniGamePreviewReadback)
	{
		if (!MiniGamePreviewReadback->bCopyEnqueued.Load() || !MiniGamePreviewReadback->Pixels.IsReady())
		{
			return;
		}
		int32 SourcePitch = 0;
		const FColor* Data = static_cast<const FColor*>(MiniGamePreviewReadback->Pixels.Lock(SourcePitch));
		TArray<FColor> Colors;
		if (Data && SourcePitch >= Width)
		{
			Colors.SetNumUninitialized(Width * Height);
			for (int32 Row = 0; Row < Height; ++Row)
			{
				FMemory::Memcpy(Colors.GetData() + Row * Width, Data + Row * SourcePitch, Width * sizeof(FColor));
			}
		}
		if (Data) MiniGamePreviewReadback->Pixels.Unlock();
		MiniGamePreviewReadback.Reset();

		if (!Colors.IsEmpty())
		{
			TArray64<uint8> Encoded;
			const FImageView Image(Colors.GetData(), Width, Height);
			for (const int32 Quality : {70, 45, 25})
			{
				Encoded.Reset();
				if (FImageUtils::CompressImage(Encoded, TEXT("jpg"), Image, Quality)
					&& Encoded.Num() > 0 && Encoded.Num() <= MaxFrameBytes) break;
				Encoded.Reset();
			}
			if (!Encoded.IsEmpty())
			{
				NextPreviewCaptureTime = FMath::Max(NextPreviewCaptureTime,
					FPlatformTime::Seconds() + Encoded.Num() / BytesPerSecond);
				const uint32 Sequence = ++LocalPreviewSequence;
				if (Sequence == 1)
				{
					// Deliver one complete initial image even if a stream packet is dropped.
					TArray<uint8> FirstFrame;
					FirstFrame.Append(Encoded.GetData(), static_cast<int32>(Encoded.Num()));
					ServerRelayFirstHackMiniGamePreviewFrame(LocalPreviewRequest, FirstFrame);
				}
				else
				{
					LocalPreviewSendingFrame = MoveTemp(Encoded);
					FlushLocalMiniGamePreview();
				}
			}
		}
	}

	const double Now = FPlatformTime::Seconds();
	if (Now < NextPreviewCaptureTime) return;
	UWidget* Root = HackMiniGameWidget->GetRootWidget();
	const TSharedPtr<SWidget> Content = Root ? Root->GetCachedWidget() : nullptr;
	if (!Content || !Content->GetParentWidget())
	{
		return;
	}
	const FGeometry PaintGeometry = Content->GetPaintSpaceGeometry();
	const FVector2D SourceSize = PaintGeometry.GetLayoutBoundingRect().GetSize();
	if (SourceSize.X < 1.0 || SourceSize.Y < 1.0
		|| SourceSize.X > GetMax2DTextureDimension() || SourceSize.Y > GetMax2DTextureDimension())
	{
		return;
	}
	NextPreviewCaptureTime = Now + FrameInterval;

	if (!MiniGamePreviewRenderer)
	{
		MiniGamePreviewRenderer = new FWidgetRenderer(true, true);
		MiniGamePreviewRenderer->SetApplyColorDeficiencyCorrection(false);
		MiniGamePreviewCaptureTarget = NewObject<UTextureRenderTarget2D>(this);
		MiniGamePreviewCaptureTarget->AddressX = TA_Clamp;
		MiniGamePreviewCaptureTarget->AddressY = TA_Clamp;
		MiniGamePreviewCaptureTarget->ClearColor = FLinearColor(0.008f, 0.013f, 0.022f, 1.0f);
		MiniGamePreviewCaptureTarget->TargetGamma = 1.0f;
		MiniGamePreviewCaptureTarget->InitCustomFormat(Width, Height, PF_B8G8R8A8, true);
		MiniGamePreviewCaptureTarget->UpdateResourceImmediate(true);
		MiniGamePreviewSourceTarget = NewObject<UTextureRenderTarget2D>(this);
		MiniGamePreviewSourceTarget->AddressX = TA_Clamp;
		MiniGamePreviewSourceTarget->AddressY = TA_Clamp;
		MiniGamePreviewSourceTarget->ClearColor = FLinearColor::Transparent;
		MiniGamePreviewSourceTarget->TargetGamma = 1.0f;
	}

	const FIntPoint SourcePixels(FMath::CeilToInt32(SourceSize.X), FMath::CeilToInt32(SourceSize.Y));
	if (MiniGamePreviewSourceTarget->SizeX != SourcePixels.X || MiniGamePreviewSourceTarget->SizeY != SourcePixels.Y)
	{
		MiniGamePreviewSourceTarget->InitCustomFormat(SourcePixels.X, SourcePixels.Y, PF_B8G8R8A8, true);
		MiniGamePreviewSourceTarget->UpdateResourceImmediate(true);
	}

	const FVector2D DesktopOffset = Content->GetTickSpaceGeometry().GetAbsolutePosition() - PaintGeometry.GetAbsolutePosition();
	DrawPreviewSource(*MiniGamePreviewRenderer, MiniGamePreviewSourceTarget, Content.ToSharedRef(), PaintGeometry, DesktopOffset);

	FSlateBrush Brush;
	Brush.SetResourceObject(MiniGamePreviewSourceTarget);
	const FVector2D FrameSize(Width, Height);
	const FVector2D ImageSize = SourceSize * FMath::Min(FrameSize.X / SourceSize.X, FrameSize.Y / SourceSize.Y);
	const FVector2D ImageOrigin = (FrameSize - ImageSize) * 0.5;
	const TSharedRef<SCanvas> Frame = SNew(SCanvas)
		+ SCanvas::Slot().Position(ImageOrigin).Size(ImageSize)[SNew(SImage).Image(&Brush)];

	FVector2D CursorPosition;
	FLinearColor CursorTint;
	if (const FSlateBrush* Cursor = HackMiniGameWidget->GetPreviewCursor(CursorPosition, CursorTint))
	{
		const double CursorScale = ImageSize.X / HackMiniGameWidget->GetCachedGeometry().GetLocalSize().X;
		Frame->AddSlot().Position(ImageOrigin + CursorPosition * ImageSize).Size(FVector2D(Cursor->GetImageSize()) * CursorScale)
			[SNew(SImage).Image(Cursor).ColorAndOpacity(CursorTint)];
	}
	MiniGamePreviewRenderer->DrawWidget(MiniGamePreviewCaptureTarget, Frame, FrameSize, 0.0f);

	FTextureRenderTargetResource* Resource = MiniGamePreviewCaptureTarget->GameThread_GetRenderTargetResource();
	MiniGamePreviewReadback = MakeShared<FHackMiniGamePreviewReadback, ESPMode::ThreadSafe>();
	ENQUEUE_RENDER_COMMAND(ReadHackMiniGamePreview)(
		[Resource, Readback = MiniGamePreviewReadback](FRHICommandListImmediate& RHICmdList)
		{
			Readback->Pixels.EnqueueCopy(RHICmdList, Resource->GetRenderTargetTexture());
			Readback->bCopyEnqueued.Store(true);
		});
}
