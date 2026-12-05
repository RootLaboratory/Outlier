// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "Shooter/ShooterCharacter.h"
#include "UI/ShooterAbilityUI.h"
#include "ShooterPlayerController.generated.h"



class AShooterCharacter;
class APartnerCharacter;
class UHackMiniGamePreviewWidget;
class UTargetPointHudWidget;
struct FHackMiniGamePreviewChunk;
class AOutlierPlayerState;
class ULocalPlayerUISubSystem;
class UOutlierAbilitySystemComponent;
struct FGameplayTag;
struct FOnAttributeChangeData;
/**
 * Basic player controller class for shooter gameplay.
 * Manages possession and respawn behavior.
 */
UCLASS(abstract)
class OUTLIER_API AShooterPlayerController : public AFirstPersonPlayerController 
{
	GENERATED_BODY()

protected:
	/** Pawn class used when respawning the player. */
	UPROPERTY(EditAnywhere, Category = "Shooter|Respawn")
	TSubclassOf<AShooterCharacter> CharacterClass;

	/** Tag applied to the possessed player pawn. */
	UPROPERTY(EditAnywhere, Category = "Shooter|Player")
	FName PlayerPawnTag = FName("Player");

	/** Gameplay initialization */
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void PlayerTick(float DeltaTime) override;
	virtual void OnRep_PlayerState() override;
	void BindSuitPlayerStateDelegates();
	void UnbindSuitPlayerStateDelegates();
	void HandleAcquiredSuitChanged(AOutlierPlayerState* ChangedPlayerState);

	UPROPERTY()
	TObjectPtr<AOutlierPlayerState> BoundSuitPlayerState;

	/** Input mapping context setup */
	virtual void SetupInputComponent() override;

	/** Pawn initialization */
	virtual void OnPossess(APawn* InPawn) override;
	virtual void ReceivedPlayer() override;
	virtual void AcknowledgePossession(APawn* P) override;
	void BindShooterCharacterDelegates(AShooterCharacter* ShooterCharacter);
	void UnbindShooterCharacterDelegates();
	void RefreshShooterVitalityUI();
	void RefreshShooterSuitUI();
	void HandleShooterHealthAttributeChanged(const FOnAttributeChangeData& ChangeData);
	void HandleShooterShieldAttributeChanged(const FOnAttributeChangeData& ChangeData);
	void HandleShooterPartnerShieldAttributeChanged(const FOnAttributeChangeData& ChangeData);

	//UI
	ULocalPlayerUISubSystem* GetLocalUISubsystem() const;
	void HandleShooterHealthChanged(float CurrentHealth, float MaxHealth);
	void HandleShooterShieldChanged(float CurrentShield, float MaxShield);
	void HandleShooterPartnerShieldChanged(float CurrentPartnerShield, float MaxPartnerShield);
	void HandleShooterConditionChanged(const FGameplayTag& ConditionTag);
	void HandleShooterDynamicCrosshair(bool InFlag);

	void CleanupPossessedShooterWeapons();

	virtual void BindMainUI() override;

	virtual void BindPostProcessSubSystem() override;

	UFUNCTION()
	void HandleMovementStateChanged(EMovementState NewState);

	UFUNCTION()
	void OnWeaponChanged(EWeaponType NewType);

	UFUNCTION()
	void HandleAbilitySelected(FGameplayTag AbilityTag);

	UFUNCTION()
	void  HandleShooterAimingBlur(bool InFlag, int32 WeaponStencilValue);

	// UI 관련
	// 총알
	// 피격 등등

public:
	AShooterPlayerController();
	virtual void FlushPressedKeys() override;
	virtual bool InputKey(const FInputKeyEventArgs& Params) override;

	// 슈트 HUD 표시는 Pawn 연결 순서와 무관하게 자기 PS에서 읽어 적용한다.
	void RefreshShooterSuitHUDFromPlayerState();

	UFUNCTION(Client, Reliable)
	void ClientNotifyMeleeTargeted(AActor* Target, AShooterCharacter* SourceShooter, bool bTargeted);

	UFUNCTION(Client, Reliable)
	void ClientStartPartnerHackPreview(APartnerCharacter* Partner, uint32 RequestId,
		const TSoftClassPtr<UHackMiniGamePreviewWidget>& WidgetClass, float Height);
	UFUNCTION(Client, Reliable)
	void ClientReceiveFirstPartnerHackPreviewFrame(APartnerCharacter* Partner, uint32 RequestId, const TArray<uint8>& Frame);
	UFUNCTION(Client, Unreliable)
	void ClientReceivePartnerHackPreview(APartnerCharacter* Partner, uint32 RequestId, const FHackMiniGamePreviewChunk& Chunk);
	UFUNCTION(Client, Reliable)
	void ClientStopPartnerHackPreview(APartnerCharacter* Partner, uint32 RequestId);

	void SocketDistanceUpdate(float Distance); //테스팅.

	UPROPERTY()
	TObjectPtr<UShooterAbilityUI>  AbilityUIInstance;

	UPROPERTY()
	TObjectPtr<AShooterCharacter> BoundShooterCharacter;

	UPROPERTY()
	TObjectPtr<UOutlierAbilitySystemComponent> BoundShooterAbilitySystem;

	FDelegateHandle HealthChangedHandle;
	FDelegateHandle MaxHealthChangedHandle;
	FDelegateHandle ShieldChangedHandle;
	FDelegateHandle MaxShieldChangedHandle;
	FDelegateHandle PartnerShieldChangedHandle;
	FDelegateHandle MaxPartnerShieldChangedHandle;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Ability UI")
	TSubclassOf<UShooterAbilityUI> AbilityUIClass;

private:
	void ClearPartnerHackPreview();
	void UpdatePartnerHackPreview();
	void MarkPartnerHackPreviewFrameReceived();

	UPROPERTY(Transient)
	TObjectPtr<UTargetPointHudWidget> PartnerHackPreviewLayer;
	UPROPERTY(Transient)
	TObjectPtr<UHackMiniGamePreviewWidget> PartnerHackPreviewWidget;
	TWeakObjectPtr<APartnerCharacter> HackPreviewPartner;
	TSoftClassPtr<UHackMiniGamePreviewWidget> PartnerHackPreviewClass;
	TArray<uint8> PendingFirstPartnerHackPreviewFrame;
	uint32 PartnerHackPreviewRequest = 0;
	float PartnerHackPreviewHeight = 0.0f;
	double PartnerHackPreviewLastFrame = 0.0;
	bool bPartnerHackPreviewHasFrame = false;
};
