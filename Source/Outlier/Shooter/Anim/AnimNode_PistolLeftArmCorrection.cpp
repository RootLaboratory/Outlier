#include "Shooter/Anim/AnimNode_PistolLeftArmCorrection.h"

#include "Shooter/ShooterFirstPersonAnimInstance.h"

void FAnimNode_PistolLeftArmCorrection::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
	Source.Initialize(Context);
}

void FAnimNode_PistolLeftArmCorrection::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
	Source.CacheBones(Context);
}

void FAnimNode_PistolLeftArmCorrection::Update_AnyThread(const FAnimationUpdateContext& Context)
{
	Source.Update(Context);
}

void FAnimNode_PistolLeftArmCorrection::PreUpdate(const UAnimInstance* InAnimInstance)
{
	bUsesShooterProxy = InAnimInstance->IsA<UShooterFirstPersonAnimInstance>();
}

void FAnimNode_PistolLeftArmCorrection::Evaluate_AnyThread(FPoseContext& Output)
{
	Source.Evaluate(Output);
	if (bUsesShooterProxy)
	{
		UShooterFirstPersonAnimInstance::ApplyPistolLeftArmCorrectionFromGraph(Output);
	}
}
