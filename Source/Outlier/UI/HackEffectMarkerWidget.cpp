#include "UI/HackEffectMarkerWidget.h"

void UHackEffectMarkerWidget::NativeOnInitialized()
{
	HudPresentation.ReferenceDistance = ReferenceDistance;
	HudPresentation.DistanceScaleWeightRange = FVector2f(DistanceScaleWeightRange);
	HudPresentation.MinScale = MinSizeScale;
	HudPresentation.MaxScale = MaxSizeScale;
	HudPresentation.bClampToViewportEdges = bClampToViewportEdges;
	Super::NativeOnInitialized();
}
