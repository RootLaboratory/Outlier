// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "ConnectionLostWidget.generated.h"

class UTextBlock;

/**
 * 파트너 경계 이탈(연결 끊김) 표시 위젯. WBP_Shooter_Connect_Lost / WBP_Partner_Connect_Lost의 부모.
 * MainUIBase의 ConnectionWidget으로 배치되며, 표시 중 파트너와의 거리(m)를 DistanceText에 보여준다.
 */
UCLASS(Blueprintable)
class TAGDRIVENUI_API UConnectionLostWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	// 소수점 없는 거리(m). 같은 값이면 텍스트를 다시 만들지 않는다.
	void SetDistanceMeters(int32 Meters);

protected:
	UPROPERTY(BlueprintReadOnly, meta = (BindWidget), Category = "UI|Connection")
	TObjectPtr<UTextBlock> DistanceText;

private:
	int32 DisplayedDistanceMeters = INDEX_NONE;
};
