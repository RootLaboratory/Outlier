#pragma once

#include "CoreMinimal.h"

enum class EOutlierArenaSlotState : uint8
{
	Starting,
	Ready,
	Allocated,
	InMatch,
	Releasing,
	Failed
};

enum class EOutlierArenaControlMessageType : uint8
{
	// Worker 프로세스가 Arena World 준비 전에도 Lobby와 생존 채널을 맺기 위한 메시지.
	Starting,
	Ready,
	Allocate,
	Release,
	InMatch,
	Releasing,
	// Worker가 주기적으로 보내고 Lobby가 그대로 되돌려준다. Lobby가 사라진 것을
	// 감지하는 유일한 수단이므로 MatchId를 요구하지 않는다.
	Heartbeat
};

struct FOutlierMatchSaveContext
{
	FGuid OwnerId;
	FGuid SaveId;
	FString KeyVerifier;
	bool bContinue = false;
	// 로컬 Listen 입장에만 사용하는 선로드 순서. 저장 및 Worker 핸드오프 형식에 포함하지 않는다.
	uint8 ListenResumeStage = 0;

	bool IsValid() const
	{
		return OwnerId.IsValid() && SaveId.IsValid() && KeyVerifier.Len() == 40;
	}
};

struct FOutlierArenaControlMessage
{
	EOutlierArenaControlMessageType Type = EOutlierArenaControlMessageType::Ready;
	int32 SlotId = INDEX_NONE;
	uint32 ProcessId = 0;
	FGuid MatchId;
	FOutlierMatchSaveContext SaveContext;
};

enum class EOutlierArenaFrameDecodeResult : uint8
{
	NeedMoreData,
	Message,
	Invalid
};

namespace OutlierArenaControl
{
	inline constexpr int32 MaxMessageBytes = 16 * 1024;

	OUTLIER_API bool EncodeFrame(
		const FOutlierArenaControlMessage& Message,
		TArray<uint8>& OutFrame);
	OUTLIER_API EOutlierArenaFrameDecodeResult TryDecodeFrame(
		TArray<uint8>& InOutBuffer,
		FOutlierArenaControlMessage& OutMessage,
		FString& OutError);
}

struct FOutlierArenaSlotRecord
{
	int32 SlotId = INDEX_NONE;
	int32 Port = 0;
	FString Address;
	EOutlierArenaSlotState State = EOutlierArenaSlotState::Failed;
	uint32 ProcessId = 0;
	FGuid MatchId;
};

class OUTLIER_API FOutlierArenaSlotRegistry
{
public:
	static constexpr int32 MinSlotCount = 1;
	static constexpr int32 MaxSlotCount = 256;

	void Initialize(const FString& Host, int32 BasePort, int32 SlotCount);

	bool MarkStarting(int32 SlotId, uint32 ProcessId);
	bool MarkReady(int32 SlotId, uint32 ProcessId);
	bool TryAllocate(const FGuid& MatchId, FOutlierArenaSlotRecord& OutSlot);
	bool MarkInMatch(int32 SlotId, const FGuid& MatchId);
	bool MarkReleasing(int32 SlotId, const FGuid& MatchId);
	bool ReleaseAllocation(const FGuid& MatchId);
	bool MarkFailed(int32 SlotId);

	FOutlierArenaSlotRecord* FindSlot(int32 SlotId);
	const FOutlierArenaSlotRecord* FindSlot(int32 SlotId) const;
	int32 Num() const { return Slots.Num(); }
	const TArray<FOutlierArenaSlotRecord>& GetSlots() const { return Slots; }

private:
	TArray<FOutlierArenaSlotRecord> Slots;
};
