// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Character.h"
#include "Weapon/WeaponBase.h"
#include "GameplayTagContainer.h"
#include "GenericTeamAgentInterface.h"
#include "Interface/RoomTagInterface.h"
#include "Interface/GameplayTagProviderInterface.h"
#include "PostProcess/OutlierStealthVisualTarget.h"
#include "Interaction/InteractableComponent.h"
#include "FirstPersonCharacter.generated.h"

class USkeletalMeshComponent;
class UCameraComponent;
class USceneComponent;
class UPrimitiveComponent;
class UFirstPersonInputConfig;
class UInputAction;
struct FInputActionValue;
class URoomTagComponent;
class ULocalPlayerSettingsSubsystem;
class AFirstPersonCharacter;
class UEnemyRoomSubsystem;
class UOutlierArenaSubsystem;
class AInteractionNode;
class UPartnerHackComponent;
class UPartnerEMPComponent;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnWeaponChanged, EWeaponType, NewWeaponType);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnSuitTransitionParticipantInvalidated, AFirstPersonCharacter*);

UENUM(BlueprintType)
enum class EInteractionTraceMode : uint8
{
	LineTrace,
	SphereTrace
};

UCLASS()
class OUTLIER_API AFirstPersonCharacter : public ACharacter, public IGameplayTagProviderInterface, public IGenericTeamAgentInterface, public IRoomTagInterface, public IOutlierStealthVisualTarget
{
	GENERATED_BODY()
	friend class FInteractionNodePresentationTest;
	friend class FInteractionNodeEmissivePredictionTest;
	friend class FInteractionNodeHoldAttemptTest;
	friend class FInteractionNodeActorHoverTest;
	friend class FPartnerMovementRecoveryTest;
	// 상호작용 세션은 캐릭터의 기존 입력 가능 판정을 재사용한다.
	friend class UInteractableComponent;

protected:
	/** Pawn Mesh : first person view(arms; seen only by self) */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	USkeletalMeshComponent* FirstPersonMesh;

	/** First Person Camera */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	UCameraComponent* FirstPersonCamera;

	/** First Person Camera Root */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	USceneComponent* FirstPersonCameraRoot;

	/** Root used to keep first-person arms and weapon in camera space */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	USceneComponent* FirstPersonViewModelRoot;

	/** 동료 마커를 3인칭 메시 상단에 자동으로 배치한다. */
	UPROPERTY(EditDefaultsOnly, Category = "Pair Marker")
	bool bUseAutomaticPairMarkerAnchor = true;

	/** 자동 배치를 끄거나 메시가 없을 때 사용하는 동료 마커 기준점. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components)
	TObjectPtr<USceneComponent> PairMarkerAnchor;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Components, meta = (AllowPrivateAccess = "true"))
	URoomTagComponent* RoomTagComponent;

	/** Input Config */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Input")
	TObjectPtr<UFirstPersonInputConfig> InputConfig;

	/** Relevant AtLocation event requested by this owning client on Interaction input. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Audio|Input", meta = (Categories = "Audio.Type"))
	FGameplayTag InteractionAudioEventTag;

	/** Runtime context supplied with the Interaction audio request. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Audio|Input", meta = (Categories = "Audio.Context"))
	FGameplayTagContainer InteractionAudioContextTags;

	/** Sphere overlap radius used to show nearby interaction widgets. */
	UPROPERTY(EditDefaultsOnly, Category = "Ping", meta = (ClampMin = "100.0", Units = "cm"))
	float MaxPingDistance = 10000.0f;

	// 서버가 받는 최소 입력 간격. 연타로 복제가 몰리지 않게 막는다.
	UPROPERTY(EditDefaultsOnly, Category = "Ping", meta = (ClampMin = "0.0", Units = "s"))
	float MinPingInterval = 0.2f;

	double LastServerPingTime = -1.0;

	UPROPERTY(EditDefaultsOnly, Category = "Interaction", meta = (DisplayName = "Interaction Widget Exposed Range", ClampMin = "0.0", Units = "cm"))
	float InteractionWidgetExposedRange = 100.0f;

	/** Outer detection radius; always at least 1 cm larger than the widget sphere. */
	UPROPERTY(EditDefaultsOnly, Category = "Interaction", meta = (ClampMin = "1.0", Units = "cm"))
	float OutlineSphereRange = 200.0f;

	/** Visible, available or hack-locked actors in the outer sphere, excluding the inner cache. */
	UPROPERTY(Transient, BlueprintReadOnly, Category = "Interaction")
	TArray<TObjectPtr<AActor>> OutlineInteractables;

	/** 카메라에서 끝점까지의 거리. SphereTrace는 구 중심을 이 거리만큼 이동시키며, 구 반경은 끝점 바깥까지 확장된다. */
	UPROPERTY(EditDefaultsOnly, Category = "Interaction", meta = (DisplayName = "Interaction Available Range", ClampMin = "0.0", Units = "cm"))
	float InteractionAvailableRange = 100.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Gameplay Tags")
	FGameplayTagContainer OwnedQueryTags;

	UPROPERTY(ReplicatedUsing = OnRep_CurrentWeapon, EditAnywhere, Category = Weapon)
	AWeaponBase* CurrentWeapon;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = Weapon)
	EWeaponType CurrentWeaponType = EWeaponType::Unarmed;

	UPROPERTY(Transient)
	TObjectPtr<AWeaponBase> LastReplicatedWeapon;

	UFUNCTION()
	void OnRep_CurrentWeapon();

public:
	/** Sets default values for this character's properties */
	AFirstPersonCharacter(const FObjectInitializer& ObjectInitializer = FObjectInitializer::Get());

	virtual FGenericTeamId GetGenericTeamId() const override;

	virtual URoomTagComponent* GetRoomTagComp() const override;

	void TryInteract();
	void EndInteract();
	void NotifyHoldInteractCompleted(AActor* CompletedActor);
	void NotifyHoldInteractInvalidated(AActor* TargetActor);
	void CompleteDeferredInteraction(AActor* TargetActor, bool bSucceeded);
	bool IsSuitTransitionBlocked() const { return SuitTransitionBlockId.IsValid(); }
	bool AcquireSuitTransitionBlock(const FGuid& TransitionId);
	void ReleaseSuitTransitionBlock(const FGuid& TransitionId);
	// 입력 잠금과 독립적인 서버 보호다. 겹친 연출은 자신이 획득한 실행만 해제한다.
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Presentation|Protection")
	bool AcquirePresentationProtection(UObject* ProtectionOwner, const FGuid& ExecutionId);
	UFUNCTION(BlueprintCallable, BlueprintAuthorityOnly, Category = "Presentation|Protection")
	void ReleasePresentationProtection(UObject* ProtectionOwner, const FGuid& ExecutionId);
	UFUNCTION(BlueprintPure, Category = "Presentation|Protection")
	bool IsPresentationProtected() const { return !PresentationProtectionOwners.IsEmpty(); }
	virtual bool TeleportTo(const FVector& DestLocation, const FRotator& DestRotation,
		bool bIsATest = false, bool bNoCheck = false) override;
	/** 저장된 이동 의도와 미소비 입력만 정리하며 현재 속도는 유지한다. */
	virtual void ResetMovementInput();
	FOnSuitTransitionParticipantInvalidated OnSuitTransitionParticipantInvalidated;

	/** Builds and submits the owning-client world request bound to InteractionAudioEventTag. */
	UFUNCTION(BlueprintCallable, Category = "Outlier|Audio")
	bool PlayInteractionRelevantAtLocationAudio();

protected:

	virtual void TryStartAttack();

	virtual void TryStopAttack();
	virtual void HandleAttackInputReleased();

	void MoveInput(const FInputActionValue& Value);
	void StopMoveInput();

	virtual void LookInput(const FInputActionValue& Value);

	UFUNCTION()
	void HandleMouseSensitivityChanged(float NewValue);

	virtual void DoMove(float Right, float Forward);

	void DoAim(float Yaw, float Pitch);

	void HandleInteractionInputStarted();

	// --- 핑 (마우스 휠 클릭) ---
	// 메인 HUD에 PingLayer가 있을 때만 카메라 정면을 트레이스해서 서버에 보낸다.
	// 서버는 PlayerState의 핑 슬롯을 덮어쓰고, 페어 양쪽 HUD의 PingLayer가 그 값을 읽어 표시한다.
	void HandlePingInput();
	bool CanRequestPing() const;

	UFUNCTION(Server, Reliable)
	void ServerRequestPing(FVector_NetQuantize Location);

	virtual bool CanInteract() const;
	bool IsArenaPlacementInputLocked() const;
	virtual void PrepareForSuitTransition();
	virtual void OnSuitTransitionBlockChanged() {}
	virtual bool CanResumeMovementAfterSuitTransition() const { return true; }
	virtual bool CanRestoreFlyingAfterSuitTransition() const { return false; }
	virtual void UnPossessed() override;

	virtual uint32 BeginWeaponPickupInput(AWeaponBase* Pickup) { return 0; }
	uint32 GetActiveWeaponPickupRequest() const { return ActiveWeaponPickupRequest; }

	UFUNCTION(Server, Reliable)
	void ServerInteract(AActor* TargetActor, int32 HoldAttemptId = 0,
		FVector_NetQuantizeNormal NodeAimDirection = FVector::ZeroVector, uint32 WeaponPickupRequest = 0);

	UFUNCTION(Server, Reliable)
	void ServerBeginHoldInteract(AActor* TargetActor, int32 HoldAttemptId = 0, FVector_NetQuantizeNormal NodeAimDirection = FVector::ZeroVector);

	UFUNCTION(Server, Reliable)
	void ServerCancelHoldInteract(AActor* TargetActor, int32 HoldAttemptId = 0);

	UFUNCTION(Client, Reliable)
	void ClientOnInteractSucceeded(
		AActor* TargetActor,
		EInteractionFlowResult FlowResult,
		int32 HoldAttemptId = 0);

	UFUNCTION(Client, Reliable)
	void ClientOnHoldInteractFailed(AActor* TargetActor, int32 HoldAttemptId = 0);

	// 서버에서 적용된 피해를 로컬 HUD에 방향 정보와 함께 전달한다.
	// HealthDamage 는 실드를 넘어 Health 에 실제로 들어간 양이며, HUD 피격 단계 계산에 쓴다.
	UFUNCTION(Client, Reliable)
	void ClientShowDamageFeedback(FVector_NetQuantize DamageOrigin, float HealthDamage, float ShieldDamage = 0.0f);

protected:

	/** Set up input action bindings */
	virtual void SetupPlayerInputComponent(class UInputComponent* PlayerInputComponent) override;

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif


public:
	USkeletalMeshComponent* GetFirstPersonMesh() const { return FirstPersonMesh; }

	UCameraComponent* GetFirstPersonCameraComponent() const { return FirstPersonCamera; }

	USceneComponent* GetFirstPersonCameraRoot() const { return FirstPersonCameraRoot; }

	USceneComponent* GetFirstPersonViewModelRoot() const { return FirstPersonViewModelRoot; }

	FVector GetPairMarkerAnchorLocation() const;

	virtual void EquipWeapon(AWeaponBase* Weapon);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	virtual FGameplayTagContainer GetOwnedGameplayTagsForQuery() const override;

	virtual FGameplayTag GetCurrentRoomTag() const override;

	virtual FGameplayTag GetDefaultRoomTag() const override;

	EWeaponType GetWeaponType() const;

	AWeaponBase* GetCurrentWeapon() const { return CurrentWeapon; }

	// IOutlierStealthVisualTarget : 은신 적용 대상 메시만 알려준다 ( 적용/복구는 UMaterialPostProcessSubsystem 담당 ).
	virtual void CollectStealthMeshes(
		TArray<UMeshComponent*>& OutFirstPersonMeshes,
		TArray<UMeshComponent*>& OutThirdPersonMeshes) const override;
	/** 부착 트리 밖에 생성한 시각 효과. 시퀀서 숨김/복원은 로컬 서브시스템이 담당한다. */
	virtual void CollectDetachedCinematicVisuals(TArray<USceneComponent*>& OutComponents) const {}

	virtual void OnMoveInputUpdated(const FVector2D& MoveValue);

public:
	UPROPERTY(BlueprintAssignable)
	FOnWeaponChanged OnWeaponChanged;

private:
	float InteractionTraceInterval = 0.1f;
	uint32 ActiveWeaponPickupRequest = 0;

private:
	void CancelLocalHoldInteract(bool bNotifyServer);
	UFUNCTION()
	void OnRep_SuitTransitionBlockId();
	UPROPERTY(ReplicatedUsing = OnRep_SuitTransitionBlockId)
	FGuid SuitTransitionBlockId;

	struct FPresentationProtectionOwner
	{
		TWeakObjectPtr<UObject> Owner;
		uint32 Generation = 0;
	};
	TMap<FGuid, FPresentationProtectionOwner> PresentationProtectionOwners;
	TWeakObjectPtr<UEnemyRoomSubsystem> PresentationEnemyRooms;
	TWeakObjectPtr<UOutlierArenaSubsystem> PresentationArena;
	void ClearPresentationProtection(uint32 Generation);
	UFUNCTION()
	void HandlePresentationOwnerEndPlay(AActor* ProtectionOwner, EEndPlayReason::Type Reason);
	bool bSuitTransitionOwnsMovementStop = false;
	TEnumAsByte<EMovementMode> MovementModeBeforeSuitTransition = MOVE_None;
	uint8 CustomMovementModeBeforeSuitTransition = 0;

	void UpdateInteractableFocus();
	void UpdateNodeInteractionHover();
	void CacheInteractionNode(AActor* Actor);
	TArray<TWeakObjectPtr<AInteractionNode>> InteractionNodes;
	FDelegateHandle NodeSpawnedHandle;
	TWeakObjectPtr<AInteractionNode> HoveredInteractionNode;
	TWeakObjectPtr<UPartnerHackComponent> NodeBlockingHack;
	TWeakObjectPtr<UPartnerEMPComponent> NodeBlockingEMP;
	bool BuildNodeInteractionRay(FVector& Start, FVector& Direction) const;
	AInteractionNode* FindNodeAlongRay(const FVector& Start, const FVector& Direction) const;
	bool ValidateNodeStart(const AInteractionNode* Node, const FVector& Direction) const;
	bool CanMaintainNodeInteraction(const AInteractionNode* Node) const;
	bool HasNodeInteractionPath(const AInteractionNode* Node, const FVector& Start, const FVector& End) const;
	bool CanUseNodeInteraction() const;

	void SyncInteractableKeyWidgets(const TArray<AActor*>& CurrentInteractables);
	void SyncOutlineInteractables(const TArray<AActor*>& CurrentInteractables);
	void ClearInteractionDetection();

	void GetInteractablesInRange(TArray<AActor*>& OutInteractables) const;
	void GetInteractablesInSphere(float Range, bool bOutlineSphere, TArray<AActor*>& OutInteractables) const;
	void NormalizeInteractionSphereRanges();

	AActor* FindInteractTargetByTrace(FVector* OutNodeAimDirection = nullptr) const;
	AActor* FindLegacyInteractTargetByTrace(const AActor* ValidateAimAssistTarget = nullptr) const;
	bool IsValidLegacyInteractTarget(AActor* TargetActor, const UPrimitiveComponent* TargetComponent) const;
	// Trace가 상호작용 대상을 맞히지 못했을 때 카메라 조준선과의 수직 거리가 허용치 안인 후보를 계산한다. 통과하면 OutDistance(cm)를 채운다.
	bool EvaluateInteractAimAssistCandidate(AActor* Candidate, const FVector& CameraLocation,
		const FVector& CameraForward, double MaxRayDistance, double& OutDistance) const;
	// 자유 커서가 화면 가장자리를 가리킬 수 있도록 허용하되 뒤쪽 방향 요청은 거절한다.
	UPROPERTY(EditDefaultsOnly, Category = "Interaction|Node", meta = (ClampMin = "1.0", ClampMax = "89.0", Units = "deg"))
	float NodeMaxAimAngle = 80.0f;

	bool IsInteractTargetByTrace(AActor* TargetActor) const;
	bool HasInteractionLineOfSight(const AActor* TargetActor, const UPrimitiveComponent* TargetComponent) const;

	// void ArenaReload();

	UPROPERTY(EditDefaultsOnly, Category = "Interaction")
	TEnumAsByte<ECollisionChannel> InteractionTraceChannel = ECC_Visibility;

	/** Wall/occluder query, independent of the interactable detection channel. */
	UPROPERTY(EditDefaultsOnly, Category = "Interaction")
	TEnumAsByte<ECollisionChannel> InteractionVisibilityTraceChannel = ECC_Visibility;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true"))
	EInteractionTraceMode InteractionTraceMode = EInteractionTraceMode::LineTrace;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Interaction", meta = (AllowPrivateAccess = "true", EditCondition = "InteractionTraceMode == EInteractionTraceMode::SphereTrace", ClampMin = "0.0"))
	float InteractionSphereTraceRadius = 4.0f;

	/** Trace가 상호작용 대상을 빗나갔을 때 1차 판정 후보 중 카메라 정면 각도 안의 대상을 선택한다. */
	UPROPERTY(EditDefaultsOnly, Category = "Interaction|AimAssist", meta = (AllowPrivateAccess = "true"))
	bool bEnableInteractAimAssist = true;

	/** 카메라 조준선(레이)에서 후보의 가장 가까운 점까지 허용하는 수직 거리. */
	UPROPERTY(EditDefaultsOnly, Category = "Interaction|AimAssist", meta = (AllowPrivateAccess = "true", EditCondition = "bEnableInteractAimAssist", ClampMin = "0.0", Units = "cm"))
	float InteractAimAssistDistance = 10.0f;

	/** 서버 ControlRotation 지연을 고려해 서버 재검증 시 추가로 허용하는 수직 거리. */
	UPROPERTY(EditDefaultsOnly, Category = "Interaction|AimAssist", meta = (AllowPrivateAccess = "true", EditCondition = "bEnableInteractAimAssist", ClampMin = "0.0", Units = "cm"))
	float InteractAimAssistServerDistanceTolerance = 5.0f;

	/** 가림 확인 Trace를 후보 표면보다 이 거리만큼 앞에서 멈춘다. 벽에 붙은 대상의 뒤쪽 벽을 가림으로 오판하지 않게 한다. */
	UPROPERTY(EditDefaultsOnly, Category = "Interaction|AimAssist", meta = (AllowPrivateAccess = "true", EditCondition = "bEnableInteractAimAssist", ClampMin = "0.0", Units = "cm"))
	float InteractAimAssistOcclusionTolerance = 10.0f;

	UPROPERTY(EditDefaultsOnly, Category = "Interaction|Debug")
	bool bDrawInteractionTrace = false;

	UPROPERTY(EditDefaultsOnly, Category = "Interaction|Debug")
	bool bDrawOutlineSphere = false;

	UPROPERTY()
	AActor* FocusedInteractable = nullptr;

	UPROPERTY()
	TObjectPtr<AActor> HoldingInteractActor;

	bool bAwaitingHoldInteractResult = false;

	UPROPERTY()
	TArray<TObjectPtr<AActor>> NearbyInteractables;

	UPROPERTY(Transient)
	TObjectPtr<ULocalPlayerSettingsSubsystem> BoundSettingsSubsystem;

	UPROPERTY(Transient)
	float MouseSensitivity = 1.0f;

	FTimerHandle InteractionTraceTimerHandle;

};
