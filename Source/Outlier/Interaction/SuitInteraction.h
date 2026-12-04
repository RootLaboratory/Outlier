#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Interface/InteractableInterface.h"
#include "SuitInteraction.generated.h"

class AFirstPersonCharacter;
class ALaserWeapon;
class ARangedWeaponBase;
class AShooterCharacter;
class AWeaponBase;
class UInteractableComponent;
class USceneComponent;
class USkeletalMesh;
class UStaticMeshComponent;

UCLASS(Blueprintable)
class OUTLIER_API ASuitInteraction : public AActor, public IInteractableInterface
{
	GENERATED_BODY()

public:
	ASuitInteraction();

	virtual UInteractableComponent* GetInteractableComponent() const override;
	virtual bool Interact(AFirstPersonCharacter* Interactor) override;
	virtual bool DefersInteractionCompletion() const override { return true; }
	bool CanReserveFor(AShooterCharacter* ShooterCharacter) const;
	bool IsReservedFor(const AShooterCharacter* ShooterCharacter) const;

#if WITH_EDITOR
	// PIE 테스트 도구도 실제 슈트 지급과 같은 콘텐츠 설정을 읽는다.
	TSubclassOf<AWeaponBase> GetEditorShooterRifleClass() const { return ShooterRifleClass; }
	TSubclassOf<ARangedWeaponBase> GetEditorPartnerWeaponClass() const;
	TSubclassOf<ALaserWeapon> GetEditorPartnerLaserClass() const;
	USkeletalMesh* GetEditorShooterFirstPersonMesh() const { return ShooterFirstPersonMesh; }
	USkeletalMesh* GetEditorShooterThirdPersonMesh() const { return ShooterThirdPersonMesh; }
#endif

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Component")
	TObjectPtr<USceneComponent> SceneRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Component")
	TObjectPtr<UInteractableComponent> InteractableComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Component")
	TObjectPtr<USceneComponent> InteractionTargetPoint;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Component")
	TObjectPtr<UStaticMeshComponent> SuitDisplayMesh;

	// Shooter BP의 SuitPresentation 미설정 기간에만 사용하는 이전 콘텐츠 호환 필드다.
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Suit|Mesh")
	TObjectPtr<USkeletalMesh> ShooterFirstPersonMesh;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Suit|Mesh")
	TObjectPtr<USkeletalMesh> ShooterThirdPersonMesh;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Suit|Weapon")
	TSubclassOf<AWeaponBase> ShooterRifleClass;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Suit|Weapon")
	TSubclassOf<ARangedWeaponBase> PartnerPistolClass;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Suit|Weapon")
	TSubclassOf<ALaserWeapon> PartnerLaserClass;

	// 한 자루만 지정한 기존 슈트 Blueprint의 클래스는 보존한다.
	UPROPERTY()
	TSubclassOf<ARangedWeaponBase> PartnerWeaponClass;

	// Shooter의 Yaw 기준 상대 위치다. 두 화면이 가려진 뒤 서버에서만 이동한다.
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Suit|Transition")
	FVector PartnerTeleportOffset = FVector(0.0f, 200.0f, 0.0f);

private:
	friend class AShooterCharacter;
	bool ReserveFor(AShooterCharacter* ShooterCharacter);
	bool CommitReservedSuit(AShooterCharacter* ShooterCharacter);
	void ReleaseReservation(AShooterCharacter* ShooterCharacter);
	bool SpawnStoredWeapons();
	AWeaponBase* SpawnStoredWeapon(UClass* WeaponClass);
	bool ApplySuit(AShooterCharacter* ShooterCharacter);
	void ConsumeInteraction();
	void DestroyAfterInteraction();
	void DestroyStoredWeapons();

	UPROPERTY(Transient)
	TObjectPtr<AWeaponBase> StoredShooterRifle;

	UPROPERTY(Transient)
	TObjectPtr<ARangedWeaponBase> StoredPartnerPistol;

	UPROPERTY(Transient)
	TObjectPtr<ALaserWeapon> StoredPartnerLaser;

	bool bConsumed = false;
	TWeakObjectPtr<AShooterCharacter> ReservedShooter;
};
