#include "AnimGraphNode_PistolLeftArmCorrection.h"

#include "AnimGraphNode_Root.h"
#include "Animation/AnimBlueprint.h"
#include "EdGraph/EdGraph.h"
#include "Kismet2/CompilerResultsLog.h"
#include "Shooter/ShooterFirstPersonAnimInstance.h"

#define LOCTEXT_NAMESPACE "OutlierPistolLeftArmCorrection"

FText UAnimGraphNode_PistolLeftArmCorrection::GetNodeTitle(ENodeTitleType::Type TitleType) const
{
	return LOCTEXT("Title", "Pistol Left Arm Correction");
}

FText UAnimGraphNode_PistolLeftArmCorrection::GetTooltipText() const
{
	return LOCTEXT("Tooltip", "Apply first-person pistol correction after the final grip IK. Connect directly to Output Pose.");
}

FString UAnimGraphNode_PistolLeftArmCorrection::GetNodeCategory() const
{
	return TEXT("Outlier|First Person");
}

void UAnimGraphNode_PistolLeftArmCorrection::ValidateAnimNodeDuringCompilation(
	USkeleton* ForSkeleton, FCompilerResultsLog& MessageLog)
{
	Super::ValidateAnimNodeDuringCompilation(ForSkeleton, MessageLog);

	const UAnimBlueprint* Blueprint = GetAnimBlueprint();
	if (!Blueprint || !Blueprint->ParentClass ||
		!Blueprint->ParentClass->IsChildOf(UShooterFirstPersonAnimInstance::StaticClass()))
	{
		MessageLog.Error(TEXT("@@ requires a ShooterFirstPersonAnimInstance Animation Blueprint."), this);
		return;
	}

	const auto* SourceNode = Cast<UAnimGraphNode_PistolLeftArmCorrection>(MessageLog.FindSourceObject(this));
	if (SourceNode && SourceNode->GetGraph()->GetOuter() == Blueprint &&
		SourceNode->GetGraph()->GetFName() == TEXT("AnimGraph"))
	{
		for (const UEdGraphPin* Pin : SourceNode->Pins)
		{
			if (Pin->Direction == EGPD_Output && Pin->LinkedTo.Num() == 1 &&
				Pin->LinkedTo[0]->GetOwningNode()->IsA<UAnimGraphNode_Root>())
			{
				return;
			}
		}
	}

	MessageLog.Error(TEXT("@@ must connect directly to Output Pose in the main AnimGraph."), this);
}

#undef LOCTEXT_NAMESPACE
