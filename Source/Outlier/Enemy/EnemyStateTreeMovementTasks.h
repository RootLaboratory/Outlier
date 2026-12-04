#pragma once

#include "CoreMinimal.h"
#include "EnemyBase.h"
#include "Room/RoomCombatSubsystem.h"
#include "Drone/FlightPathfinding.h"
#include "Drone/FlightMovementComponentBase.h"
#include "StateTreeExecutionContext.h"
#include "StateTreeExecutionTypes.h"
#include "StateTreeTaskBase.h"
#include "EnemyStateTreeMovementTasks.generated.h"

class AAIController;
class AEnemyAIController;
class UCapsuleComponent;
class URoomCombatSubsystem;

UENUM(BlueprintType)
enum class EEnemyFlightMoveResult : uint8
{
	None, Moving, Arrived, Blocked, TimedOut, Invalid, Interrupted
};

USTRUCT()
struct FEnemyFlyToLocationTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AEnemyBase> Enemy = nullptr;

	// 귀환과 사격 후 재배치는 Task 진입에서 목적지를 직접 결정한다.
	UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
	FVector Destination = FVector::ZeroVector;

	// 귀환 분기는 외부 목적지 바인딩 대신 진입 시 원래 방의 안전한 목적지를 다시 구한다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bReturnHome = false;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float AcceptanceRadius = 50.0f;

	// RuntimeStat.MoveSpeed를 기준으로 이 Task에서 사용할 이동 속도 비율이다.
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float SpeedMultiplier = 1.0f;

	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bRecoveryReposition = false;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (EditCondition = "bRecoveryReposition", ClampMin = "1.0", Units = "cm"))
	float RecoveryRepositionDistance = 200.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (EditCondition = "bRecoveryReposition", ClampMin = "1.0", Units = "cm"))
	float MinRecoveryRepositionDistance = 75.0f;
	TWeakObjectPtr<AActor> RecoveryRepositionTarget;
	bool bWaitingForRecoveryRepositionEnd = false;

	UPROPERTY(EditAnywhere, Category = Parameter)
	FFlightSpeedProfile SpeedProfile;

	FFlightSpeedProfileState SpeedProfileState;
	TArray<float> WaypointSpeedLimits;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSpeed = 180.0f;

	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bRotateTowardDestination = true;

	// 0이면 기존 순찰의 무제한 이동 동작을 보존한다.
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0", Units = "s"))
	float MoveTimeout = 0.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0", Units = "s"))
	float NoProgressTimeout = 0.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1.0", Units = "cm"))
	float ProgressDistance = 25.0f;
	UPROPERTY(EditAnywhere, Category = Output)
	EEnemyFlightMoveResult MoveResult = EEnemyFlightMoveResult::None;

	// 직접 비행과 경로 비행 모두 현재 상태에 허용된 등록 Room 공간으로 제한한다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bUsePathfinding = false;
	// 선회 EQS가 검증한 Actor 좌표 경로를 사용한다. A*와 동시에 켜지 않는다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bUsePlannedPath = false;
	// 순찰 선정에서 얻은 A* 경로를 최초 이동에 재사용한다. 이후 장애물은 일반 A* 재탐색으로 처리한다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bUseInitialPath = false;
	// 후퇴 EQS의 스냅샷을 전달한다. 다른 이동에는 끄고, 후퇴는 A* / 정확한 목적지만 사용한다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bConstrainRetreatPath = false;
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bAllowShortRetreat = false;
	UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
	FVector RetreatStart = FVector::ZeroVector;
	UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
	FVector RetreatOrigin = FVector::ZeroVector;
	UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
	FVector RetreatDirection = FVector::ZeroVector;
	UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
	TArray<FVector> PlannedWaypoints;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1.0", Units = "cm"))
	float PathCellSize = 100.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0", Units = "cm"))
	float PathClearance = 5.0f;
	// 플레이어/마지막 목격 좌표가 막혔으면 이 범위 안의 접근점으로 보정한다. 정확한 지점 이동은 0.
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0", Units = "cm"))
	float GoalSearchRadius = 200.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1.0", Units = "cm"))
	float SearchPadding = 800.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1", ClampMax = "65536"))
	int32 MaxSearchNodes = 512;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "1", ClampMax = "262144"))
	int32 MaxCollisionChecks = 2048;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.01"))
	float MaxSearchMilliseconds = 4.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.01", Units = "s"))
	float RepathInterval = 0.5f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0"))
	int32 MaxRepathAttempts = 3;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.01", Units = "s"))
	float RepathTimeout = 3.0f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.01", Units = "s"))
	float PathCheckInterval = 0.1f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0", Units = "cm"))
	float DestinationChangeDistance = 25.0f;
	UPROPERTY(EditAnywhere, Category = Output)
	EFlightPathStatus PathStatus = EFlightPathStatus::Unavailable;

	UPROPERTY(Transient)
	TObjectPtr<UCapsuleComponent> CachedCapsule = nullptr;
	UPROPERTY(Transient)
	TObjectPtr<URoomCombatSubsystem> CachedRoomSubsystem = nullptr;
	UPROPERTY(Transient)
	TWeakObjectPtr<ARoomVolume> CachedRoom;
	FEnemyMovementRoomContext MovementRooms;
	EEnemyCombatState CapturedMovementState = EEnemyCombatState::NonCombat;
	int32 CapturedMovementGeneration = 0;
	int32 CapturedMovementLease = 0;
	// 전술 목적지의 회차를 이동에도 인계한다. 0인 순찰·수색·귀환은 기존 수명을 따른다.
	uint64 CapturedCombatTacticalSerial = 0;
	uint64 CapturedCombatReservationRequest = 0;
	bool bTacticalSightReposition = false;
	// 에셋의 선회/후퇴 옵션과 분리해 검증된 혼합 A* 경로만 재사용한다.
	bool bCombatNavigationPath = false;
	bool bCombatNavigationProgressOnly = false;
	UPROPERTY(Transient)
	FGameplayTag PathRoomTag;
	UPROPERTY(Transient)
	TArray<FVector> PathWaypoints;
	UPROPERTY(Transient)
	int32 WaypointIndex = 0;
	UPROPERTY(Transient)
	int32 RepathAttempts = 0;
	UPROPERTY(Transient)
	float RetryElapsed = 0.0f;
	UPROPERTY(Transient)
	float RetryDelay = 0.0f;
	UPROPERTY(Transient)
	float SegmentCheckElapsed = 0.0f;
	UPROPERTY(Transient)
	bool bWaitingForPath = false;
	UPROPERTY(Transient)
	bool bRepathEpisode = false;

	UPROPERTY(Transient)
	TObjectPtr<AAIController> CachedController = nullptr;
	UPROPERTY(Transient)
	float MoveElapsed = 0.0f;
	UPROPERTY(Transient)
	float NoProgressElapsed = 0.0f;
	UPROPERTY(Transient)
	float BestDistance = 0.0f;
	UPROPERTY(Transient)
	FVector LastDestination = FVector::ZeroVector;
	UPROPERTY(Transient)
	bool bOwnsMovement = false;
	bool bDiagnosticMovementReported = false;
	FVector LastPathPosition = FVector::ZeroVector;
	// 조사 회전의 통과 검사와 최종 실패 문맥은 경로 배열 정리 이후에도 인계할 수 있어야 한다.
	FVector LastNoiseProgressLocation = FVector::ZeroVector;
	FBox NoiseInvestigationSearchBounds = FBox(ForceInit);
	float TravelledPathLength = 0.0f;

	// 채택한 소리 좌표를 추적한다. 기존 순찰/전투 이동은 이 옵션을 사용하지 않는다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bInvestigateNoise = false;
	UPROPERTY(EditAnywhere, Category = Output)
	bool bNoiseSearchReady = false;
	uint64 CapturedNoiseSerial = 0;
	// 수색/귀환 회차가 바뀐 뒤 도착한 경로 결과는 새 행동에 적용하지 않는다.
	uint64 CapturedSearchSerial = 0;
	uint64 CapturedReturnHomeSerial = 0;
};

// 지상 NavMesh에 투영하지 않는다. 설정에 따라 직접 이동하거나 검증된 비행 경로를 추종한다.
USTRUCT(meta = (DisplayName = "Enemy Fly To Location", Category = "Enemy|Movement"))
struct OUTLIER_API FEnemyFlyToLocationTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()

	using FInstanceDataType = FEnemyFlyToLocationTaskInstanceData;

	FEnemyFlyToLocationTask();

	virtual const UStruct* GetInstanceDataType() const override
	{
		return FInstanceDataType::StaticStruct();
	}

	virtual EStateTreeRunStatus EnterState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(
		FStateTreeExecutionContext& Context,
		float DeltaTime) const override;
	virtual void ExitState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
};

#if WITH_DEV_AUTOMATION_TESTS
// 통합 테스트의 캐시 입력으로 실제 Fly 경로 시작/추종/정리 함수를 호출한다.
namespace EnemyFlightTesting
{
	OUTLIER_API EStateTreeRunStatus StartPath(FEnemyFlyToLocationTaskInstanceData& Data);
	OUTLIER_API EStateTreeRunStatus TickPath(FEnemyFlyToLocationTaskInstanceData& Data, float DeltaTime);
	OUTLIER_API bool CheckDirectBoundary(FEnemyFlyToLocationTaskInstanceData& Data, float DeltaTime);
	OUTLIER_API void PrepareSpeedLimits(FEnemyFlyToLocationTaskInstanceData& Data);
	OUTLIER_API void Stop(FEnemyFlyToLocationTaskInstanceData& Data);
}
#endif

USTRUCT()
struct FEnemyStationaryFireTaskInstanceData
{
	GENERATED_BODY()
	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AEnemyBase> Enemy = nullptr;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.01", Units = "s"))
	float MinDuration = 0.5f;
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.01", Units = "s"))
	float MaxDuration = 1.0f;
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bRepositionAfterBurst = false;
	UPROPERTY(EditAnywhere, Category = Output)
	bool bRecoveryRepositionRequested = false;
	UPROPERTY(EditAnywhere, Category = Output)
	float SelectedDuration = 0.0f;
	UPROPERTY(Transient)
	TObjectPtr<AEnemyAIController> CachedController = nullptr;
	UPROPERTY(Transient)
	TWeakObjectPtr<AActor> CapturedTarget;
	int32 CapturedGeneration = 0;
	int32 CapturedLease = 0;
	float Elapsed = 0.0f;
};

// 이동을 멈춘 채 지정 시간만 유지한다. 조준/발사는 기존 Facing/FireCycle이 담당한다.
USTRUCT(meta = (DisplayName = "Enemy Stationary Fire Hold", Category = "Enemy|Movement"))
struct OUTLIER_API FEnemyStationaryFireTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()
	using FInstanceDataType = FEnemyStationaryFireTaskInstanceData;
	FEnemyStationaryFireTask();
	virtual const UStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, float DeltaTime) const override;
	virtual void ExitState(FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FEnemyFaceLocationTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AEnemyBase> Enemy = nullptr;

	UPROPERTY(EditAnywhere, Category = Parameter)
	FVector TargetLocation = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSpeed = 180.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float AngleTolerance = 1.0f;
};

USTRUCT(meta = (DisplayName = "Enemy Face Location", Category = "Enemy|Movement"))
struct OUTLIER_API FEnemyFaceLocationTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()

	using FInstanceDataType = FEnemyFaceLocationTaskInstanceData;

	FEnemyFaceLocationTask();

	virtual const UStruct* GetInstanceDataType() const override
	{
		return FInstanceDataType::StaticStruct();
	}

	virtual EStateTreeRunStatus EnterState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;

	virtual EStateTreeRunStatus Tick(
		FStateTreeExecutionContext& Context,
		float DeltaTime) const override;
};

USTRUCT()
struct FEnemyMaintainFacingTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AEnemyBase> Enemy = nullptr;

	// 직접 추적할 Actor가 있는 전투 행동에서만 바인딩한다.
	UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
	TObjectPtr<AActor> TargetActor = nullptr;

	// Actor가 없는 LKP 수색/위협 사격에서는 이 좌표만 바인딩한다.
	UPROPERTY(EditAnywhere, Category = Input, meta = (Optional))
	FVector TargetLocation = FVector::ZeroVector;

	// TargetActor가 비어 있으면 AIController가 선택한 현재 Sight 타깃을 사용한다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bUsePreferredVisibleTarget = false;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSpeed = 180.0f;
};

// Move To나 공격 Task와 병렬로 실행하며 TargetLocation을 계속 바라본다.
// 스스로 상태를 완료시키지 않고 다른 실행 Task의 완료/전환을 따른다.
USTRUCT(meta = (DisplayName = "Enemy Maintain Facing", Category = "Enemy|Movement"))
struct OUTLIER_API FEnemyMaintainFacingTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()

	using FInstanceDataType = FEnemyMaintainFacingTaskInstanceData;

	FEnemyMaintainFacingTask();

	virtual const UStruct* GetInstanceDataType() const override
	{
		return FInstanceDataType::StaticStruct();
	}

	virtual EStateTreeRunStatus EnterState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;

	virtual EStateTreeRunStatus Tick(
		FStateTreeExecutionContext& Context,
		float DeltaTime) const override;
};

USTRUCT()
struct FEnemyAlertHoldTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AEnemyBase> Enemy = nullptr;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSpeed = 180.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float ScanHalfAngle = 35.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.1", Units = "s"))
	float ScanHalfPeriod = 1.5f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float AngleTolerance = 1.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSlowdownRate = 6.0f;

	// 시각 발견은 EnemyStat의 Awareness 시간을 사용한다. 이 값들은 다른 경계 사유의 기존 대기용이다.
	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float VisibleCommitDuration = 1.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float LostCommitDuration = 5.0f;

	bool bScanInitialized = false;
	float ScanCenterYaw = 0.0f;
	float ScanElapsedTime = 0.0f;
	double ScanClueAt = -1.0;
	float VisibleElapsedTime = 0.0f;
	float LostElapsedTime = 0.0f;
	bool bOwnsTaskDrivenPitch = false;
};

// Alert에서 직접 보이는 대상을 바라보고, 미발견 대기 중에는 마지막 단서 주변을 수평 탐색한다.
// 확정 시 EnemyBase가 보낸 이벤트가 StateTree를 Battle 또는 NonBattle로 전환한다.
USTRUCT(meta = (DisplayName = "Enemy Resolve Alert", Category = "Enemy|State"))
struct OUTLIER_API FEnemyAlertHoldTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()

	using FInstanceDataType = FEnemyAlertHoldTaskInstanceData;

	FEnemyAlertHoldTask();

	virtual const UStruct* GetInstanceDataType() const override
	{
		return FInstanceDataType::StaticStruct();
	}

	virtual EStateTreeRunStatus EnterState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;

	virtual EStateTreeRunStatus Tick(
		FStateTreeExecutionContext& Context,
		float DeltaTime) const override;
	virtual void ExitState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
};

USTRUCT()
struct FEnemyRotateToAngleAndWaitTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AEnemyBase> Enemy = nullptr;

	UPROPERTY(EditAnywhere, Category = Parameter)
	float RelativeYawDegrees = 90.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSpeed = 180.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float WaitDuration = 1.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float AngleTolerance = 1.0f;

	float TargetYaw = 0.0f;
	float ElapsedWaitTime = 0.0f;
};

USTRUCT(meta = (DisplayName = "Enemy Rotate To Angle And Wait", Category = "Enemy|Movement"))
struct OUTLIER_API FEnemyRotateToAngleAndWaitTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()

	using FInstanceDataType = FEnemyRotateToAngleAndWaitTaskInstanceData;

	FEnemyRotateToAngleAndWaitTask();

	virtual const UStruct* GetInstanceDataType() const override
	{
		return FInstanceDataType::StaticStruct();
	}

	virtual EStateTreeRunStatus EnterState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;

	virtual EStateTreeRunStatus Tick(
		FStateTreeExecutionContext& Context,
		float DeltaTime) const override;
};

USTRUCT(BlueprintType)
struct FEnemyLookAroundStep
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Parameter)
	FRotator RelativeRotation = FRotator::ZeroRotator;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float HoldDuration = 0.2f;
};

USTRUCT()
struct FEnemyLookAroundTaskInstanceData
{
	GENERATED_BODY()

	FEnemyLookAroundTaskInstanceData();

	UPROPERTY(EditAnywhere, Category = Context)
	TObjectPtr<AEnemyBase> Enemy = nullptr;

	// 기본 순서는 중앙 -> 좌 -> 중앙 -> 우 -> 중앙이다.
	UPROPERTY(EditAnywhere, Category = Parameter)
	TArray<FEnemyLookAroundStep> Steps;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSpeed = 120.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float RotationSlowdownRate = 6.0f;

	UPROPERTY(EditAnywhere, Category = Parameter, meta = (ClampMin = "0.0"))
	float AngleTolerance = 2.0f;

	UPROPERTY(EditAnywhere, Category = Parameter)
	bool bRandomizeFirstDirection = true;

	FRotator BaseControlRotation = FRotator::ZeroRotator;
	int32 CurrentStepIndex = 0;
	int32 StepDirection = 1;
	float ElapsedHoldTime = 0.0f;
	bool bOwnsTaskDrivenPitch = false;
};

// 이동을 중지하지 않고 설정된 Pitch/Yaw 지점을 한 번 순회한 뒤 성공한다.
// StateTree에서 이동 Task와 병렬 배치해 LKP 수색과 선회 연출에 공용으로 사용한다.
USTRUCT(meta = (DisplayName = "Enemy Look Around", Category = "Enemy|Movement"))
struct OUTLIER_API FEnemyLookAroundTask : public FStateTreeTaskCommonBase
{
	GENERATED_BODY()

	using FInstanceDataType = FEnemyLookAroundTaskInstanceData;

	FEnemyLookAroundTask();

	virtual const UStruct* GetInstanceDataType() const override
	{
		return FInstanceDataType::StaticStruct();
	}

	virtual EStateTreeRunStatus EnterState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(
		FStateTreeExecutionContext& Context,
		float DeltaTime) const override;
	virtual void ExitState(
		FStateTreeExecutionContext& Context,
		const FStateTreeTransitionResult& Transition) const override;
};
