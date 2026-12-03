// Fill out your copyright notice in the Description page of Project Settings.

#include "ConnectionLostWidget.h"
#include "Components/TextBlock.h"

void UConnectionLostWidget::SetDistanceMeters(int32 Meters)
{
	Meters = FMath::Max(0, Meters);
	if (!DistanceText || Meters == DisplayedDistanceMeters)
	{
		return;
	}

	DisplayedDistanceMeters = Meters;
	DistanceText->SetText(FText::Format(
		NSLOCTEXT("ConnectionLostWidget", "Distance", "{0}M"),
		FText::AsNumber(Meters, &FNumberFormattingOptions::DefaultNoGrouping())));
}
