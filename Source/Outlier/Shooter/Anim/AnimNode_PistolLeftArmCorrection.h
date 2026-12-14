#pragma once

#include "Animation/AnimNodeBase.h"
#include "AnimNode_PistolLeftArmCorrection.generated.h"

USTRUCT(BlueprintInternalUseOnly)
struct OUTLIER_API FAnimNode_PistolLeftArmCorrection : public FAnimNode_Base
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Links)
	FPoseLink Source;

	virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
	virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
	virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
	virtual void Evaluate_AnyThread(FPoseContext& Output) override;
	virtual bool HasPreUpdate() const override { return true; }
	virtual void PreUpdate(const UAnimInstance* InAnimInstance) override;

private:
	bool bUsesShooterProxy = false;
};
