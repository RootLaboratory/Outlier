#pragma once

#include "CoreMinimal.h"
#include "Enemy/EnemyAdaptationTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "EnemyAdaptationSubsystem.generated.h"

class AEnemyBase;
class UEnemyAdaptationDefinition;
class UNiagaraSystem;

DECLARE_MULTICAST_DELEGATE_OneParam(
	FOnEnemyAdaptationUpdated,
	const FEnemyAdaptationUpdateResult&);

UCLASS()
class OUTLIER_API UEnemyAdaptationSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	bool RegisterEnemy(AEnemyBase* Enemy);
	void UnregisterEnemy(AEnemyBase* Enemy);
	void ResetActiveEnemies();

	bool IsEnemyRegistered(AEnemyBase* Enemy) const;
	int32 GetRegisteredEnemyCount() const;
	const UEnemyAdaptationDefinition* GetDefinition() const { return ActiveDefinition.Get(); }
	int32 GetCurrentGunAdaptationStack() const { return CurrentGunAdaptationStack; }
	EEnemyAdaptationState GetCurrentAdaptationState() const { return CurrentAdaptationState; }
	float GetCurrentGunDamageMultiplier() const;

	// Save/Load와 Checkpoint 복원에서 공용 Stack만 되돌릴 때 사용한다.
	// 활성 Enemy 목록은 별도 런타임 수명이므로 이 API에서 다시 만들지 않는다.
	bool SetGunAdaptationStack(int32 NewStack);

	// 처치가 발생한 시점의 Generation/Lease를 함께 검증해 Pool Actor가 재사용된 뒤
	// 늦게 도착한 이전 처치 이벤트가 새 개체의 Stack을 변경하지 못하게 한다.
	bool ReportEnemyDefeat(
		AEnemyBase* Enemy,
		int32 GameplayGeneration,
		int32 PoolLeaseSerial,
		EEnemyFinalKillCategory KillCategory,
		FEnemyAdaptationUpdateResult& OutResult);

	// 권총은 실제 내성 단계에서 처치 없이도 방어막을 파괴한다. 치명타 경로는
	// bConsumeDefeat를 함께 넘겨 같은 수명의 처치 보고가 다시 Stack을 바꾸지 않게 한다.
	bool ReportShieldBreakingHit(
		AEnemyBase* Enemy,
		int32 GameplayGeneration,
		int32 PoolLeaseSerial,
		bool bConsumeDefeat,
		FEnemyAdaptationUpdateResult& OutResult);

	FOnEnemyAdaptationUpdated OnAdaptationUpdated;

#if WITH_DEV_AUTOMATION_TESTS
	bool IsAcceptingRegistrationsForTesting() const { return bAcceptingRegistrations; }
	void SetDefinitionForTesting(UEnemyAdaptationDefinition* Definition);
#endif

private:
	struct FEnemyRegistration
	{
		int32 GameplayGeneration = 0;
		int32 PoolLeaseSerial = 0;
		bool bDefeatReported = false;
	};

	bool CanRegisterEnemy(const AEnemyBase* Enemy) const;
	bool IsCurrentRegistration(
		const AEnemyBase* Enemy,
		const FEnemyRegistration& Registration,
		int32 GameplayGeneration,
		int32 PoolLeaseSerial) const;
	bool ResolveCurrentRegistration(
		AEnemyBase* Enemy,
		int32 GameplayGeneration,
		int32 PoolLeaseSerial,
		FEnemyRegistration*& OutRegistration);
	void ApplyAdaptationBreak(FEnemyAdaptationUpdateResult& OutResult);
	void FinalizeAdaptationUpdate(FEnemyAdaptationUpdateResult& OutResult);
	void ApplyAdaptationBreakToCombatField(
		const FEnemyAdaptationUpdateResult& Result);
	void CollectAdaptationBreakTargets(
		TArray<TWeakObjectPtr<AEnemyBase>>& OutTargets) const;
	const TCHAR* ResolveAdaptationBreakExclusionReason(
		const AEnemyBase* Enemy,
		const FEnemyRegistration& Registration) const;
	void SynchronizeActiveEnemyStates();
	void SynchronizeEnemyState(
		AEnemyBase* Enemy,
		const FEnemyRegistration& Registration) const;
	EEnemyAdaptationState ResolveEnemyPresentationState(
		const AEnemyBase* Enemy,
		const FEnemyRegistration& Registration) const;
	void RefreshResolvedState();
	void ResetAdaptationState();
	void LoadConfiguredDefinition();
	void HandleArenaShown();
	void HandleArenaGameplayReloadStarted(uint32 GameplayGeneration);
	void HandleArenaGameplayGCReady(uint32 GameplayGeneration);
	void HandleArenaGameplayReady(uint32 GameplayGeneration);
	void HandleArenaReleased();

	TMap<TWeakObjectPtr<AEnemyBase>, FEnemyRegistration> ActiveEnemies;
	UPROPERTY(Transient)
	TObjectPtr<UEnemyAdaptationDefinition> ActiveDefinition;
	// 파괴 순간 동기 로드로 끊기지 않도록 정의를 읽을 때 미리 잡아둔다.
	UPROPERTY(Transient)
	TObjectPtr<UNiagaraSystem> ShieldBreakVFX;
	int32 CurrentGunAdaptationStack = 0;
	EEnemyAdaptationState CurrentAdaptationState = EEnemyAdaptationState::Normal;
	uint32 ActiveGameplayGeneration = 0;
	bool bAcceptingRegistrations = false;
};
