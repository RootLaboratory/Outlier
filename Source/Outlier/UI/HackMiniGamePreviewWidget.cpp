#include "UI/HackMiniGamePreviewWidget.h"

#include "Components/Image.h"
#include "Engine/Texture2D.h"
#include "IImageWrapperModule.h"
#include "Modules/ModuleManager.h"
#include "RHIGlobals.h"

bool FHackMiniGamePreviewChunk::IsValid() const
{
	using namespace HackMiniGamePreview;
	return Sequence != 0 && Count > 0 && Count <= MaxChunks && Index < Count && Bytes.Num() > 0
		&& (Index + 1 == Count ? Bytes.Num() <= ChunkBytes : Bytes.Num() == ChunkBytes);
}

bool UHackMiniGamePreviewWidget::ReceiveFrameChunk(const FHackMiniGamePreviewChunk& Chunk)
{
	using namespace HackMiniGamePreview;
	if (!Chunk.IsValid() || Chunk.Sequence < PendingSequence) return false;
	if (Chunk.Sequence > PendingSequence)
	{
		PendingSequence = Chunk.Sequence;
		ReceivedChunks = 0;
		FrameChunks.Reset();
		FrameChunks.SetNum(Chunk.Count);
	}
	const uint32 IndexBit = 1u << Chunk.Index;
	if (FrameChunks.Num() != Chunk.Count || (ReceivedChunks & IndexBit) != 0) return false;
	FrameChunks[Chunk.Index] = Chunk.Bytes;
	ReceivedChunks |= IndexBit;
	if (ReceivedChunks != (1u << Chunk.Count) - 1u) return false;

	TArray<uint8> Compressed;
	Compressed.Reserve(Chunk.Count * ChunkBytes);
	for (const TArray<uint8>& Part : FrameChunks) Compressed.Append(Part);
	FrameChunks.Reset();
	return DisplayFrame(Compressed);
}

bool UHackMiniGamePreviewWidget::DisplayFrame(const TArray<uint8>& Compressed)
{
	using namespace HackMiniGamePreview;
	if (!PreviewImage || GUsingNullRHI || Compressed.IsEmpty() || Compressed.Num() > MaxFrameBytes) return false;

	IImageWrapperModule& ImageWrapper = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	// Inspect the JPEG dimensions before decoding data relayed from another client.
	const TSharedPtr<IImageWrapper> Decoder = ImageWrapper.CreateImageWrapper(EImageFormat::JPEG);
	FImage Decoded;
	if (!Decoder || !Decoder->SetCompressed(Compressed.GetData(), Compressed.Num())
		|| Decoder->GetWidth() != Width || Decoder->GetHeight() != Height
		|| !ImageWrapper.DecompressImage(Compressed.GetData(), Compressed.Num(), Decoded)) return false;
	Decoded.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);

	if (!FrameTexture)
	{
		FrameTexture = UTexture2D::CreateTransient(Width, Height, PF_B8G8R8A8);
		if (!FrameTexture) return false;
		FrameTexture->NeverStream = true;
		FrameTexture->SRGB = true;
		FrameTexture->AddressX = TA_Clamp;
		FrameTexture->AddressY = TA_Clamp;
		FrameTexture->UpdateResource();
	}
	// Rebind if a widget rebuild or Blueprint changed the image brush.
	const FSlateBrush& CurrentBrush = PreviewImage->GetBrush();
	if (CurrentBrush.GetResourceObject() != FrameTexture || CurrentBrush.Tiling != ESlateBrushTileType::NoTile)
	{
		FSlateBrush Brush = CurrentBrush;
		Brush.SetResourceObject(FrameTexture);
		Brush.Tiling = ESlateBrushTileType::NoTile;
		PreviewImage->SetBrush(Brush);
	}

	auto* Pixels = new TArray64<uint8>(MoveTemp(Decoded.RawData));
	const auto* Region = new FUpdateTextureRegion2D(0, 0, 0, 0, Width, Height);
	FrameTexture->UpdateTextureRegions(0, 1, Region, Width * sizeof(FColor), sizeof(FColor), Pixels->GetData(),
		[Pixels](uint8*, const FUpdateTextureRegion2D* UsedRegion)
		{
			delete Pixels;
			delete UsedRegion;
		});
	return true;
}
