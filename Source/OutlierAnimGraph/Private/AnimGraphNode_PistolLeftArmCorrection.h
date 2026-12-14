#pragma once

#include "AnimGraphNode_Base.h"
#include "Shooter/Anim/AnimNode_PistolLeftArmCorrection.h"
#include "AnimGraphNode_PistolLeftArmCorrection.generated.h"

UCLASS()
class UAnimGraphNode_PistolLeftArmCorrection : public UAnimGraphNode_Base
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = Settings)
	FAnimNode_PistolLeftArmCorrection Node;

public:
	virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
	virtual FText GetTooltipText() const override;
	virtual FString GetNodeCategory() const override;
	virtual void ValidateAnimNodeDuringCompilation(USkeleton* ForSkeleton, FCompilerResultsLog& MessageLog) override;
};
