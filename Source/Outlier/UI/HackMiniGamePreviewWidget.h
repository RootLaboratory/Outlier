#pragma once

#include "UI/TargetPointHudWidget.h"
#include "HackMiniGamePreviewWidget.generated.h"

class UImage;
class UTexture2D;

namespace HackMiniGamePreview
{
	inline constexpr int32 CaptureReferenceWidth = 1920;
	inline constexpr int32 CaptureReferenceHeight = 1080;
	inline constexpr int32 PreviewDownscaleFactor = 6;
	inline constexpr int32 Width = CaptureReferenceWidth / PreviewDownscaleFactor;
	inline constexpr int32 Height = CaptureReferenceHeight / PreviewDownscaleFactor;
	inline constexpr int32 ChunkBytes = 850;
	inline constexpr int32 MaxChunks = 16;
	inline constexpr int32 MaxFrameBytes = ChunkBytes * MaxChunks;
	inline constexpr double FrameInterval = 1.0 / 8.0;
	inline constexpr double BytesPerSecond = 48000.0;
	inline constexpr double FrameTimeout = 2.0;
}

USTRUCT()
struct FHackMiniGamePreviewChunk
{
	GENERATED_BODY()

	UPROPERTY()
	uint32 Sequence = 0;

	UPROPERTY()
	uint8 Index = 0;

	UPROPERTY()
	uint8 Count = 0;

	UPROPERTY()
	TArray<uint8> Bytes;

	bool IsValid() const;
};

UCLASS(Abstract, Blueprintable)
class OUTLIER_API UHackMiniGamePreviewWidget : public UTargetPointWidget
{
	GENERATED_BODY()

public:
	bool ReceiveFrameChunk(const FHackMiniGamePreviewChunk& Chunk);
	bool DisplayFrame(const TArray<uint8>& Compressed);

protected:
	UPROPERTY(BlueprintReadOnly, meta = (BindWidget))
	TObjectPtr<UImage> PreviewImage;

private:
	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> FrameTexture;

	uint32 PendingSequence = 0;
	uint32 ReceivedChunks = 0;
	TArray<TArray<uint8>> FrameChunks;
};
