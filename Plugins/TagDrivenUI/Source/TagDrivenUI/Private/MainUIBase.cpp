// Fill out your copyright notice in the Description page of Project Settings.
#include "MainUIBase.h"
#include "AbilityIconUI.h"
#include "AbilitySlotUI.h"
#include "Components/CanvasPanel.h"
#include "Components/PanelWidget.h"
#include "ConnectionLostWidget.h"
#include "Components/Widget.h"
#include "DamageFeedbackLayer.h"
#include "EventDrivenUI.h"
#include "LocalPlayerUISubSystem.h"
#include "Engine/LocalPlayer.h"
#include "InfoCanvasBase.h"

void UMainUIBase::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
	Super::NativeTick(MyGeometry, InDeltaTime);

	for (const TPair<FGameplayTag, TObjectPtr<UAbilityIconUI>>& AbilitySection : AbilitySections)
	{
		UAbilityIconUI* Icon = AbilitySection.Value;
		// 공용 슬롯은 자체 Tick에서 게이지와 연출을 함께 갱신한다.
		if (AbilitySlots.Contains(AbilitySection.Key) || !Icon || !Icon->IsCooldowning())
		{
			continue;
		}

		Icon->UpdateCoolTime(InDeltaTime);
	}
}

UEventDrivenUI* UMainUIBase::GetModule(const FGameplayTag& ModuleTag) const
{
	const TObjectPtr<UEventDrivenUI>* FoundModule = Modules.Find(ModuleTag);
	return FoundModule ? FoundModule->Get() : nullptr;
}

void UMainUIBase::AddAbilityIconEntry(UAbilityIconUI* Icon, const FGameplayTag& AbilityTag)
{
	if (!Icon || !AbilityTag.IsValid())
	{
		return;
	}

	AbilitySections.Add(AbilityTag, Icon);
}

UAbilityIconUI* UMainUIBase::GetAbilityIcon(const FGameplayTag& AbilityTag) const
{
	const TObjectPtr<UAbilityIconUI>* Found = AbilitySections.Find(AbilityTag);
	return Found ? Found->Get() : nullptr;
}

void UMainUIBase::ResetAbilityCooldowns()
{
	for (const auto& Entry : AbilitySlots)
	{
		if (Entry.Value)
		{
			Entry.Value->ResetCooldown();
		}
	}
	for (const TPair<FGameplayTag, TObjectPtr<UAbilityIconUI>>& AbilitySection : AbilitySections)
	{
		if (UAbilityIconUI* Icon = AbilitySection.Value)
		{
			Icon->CooldownDone();
		}
	}
}

void UMainUIBase::FlushTransientWidgets()
{
	if (DamageFeedbackLayer)
	{
		DamageFeedbackLayer->ClearDamageFeedback();
	}
	if (InfoLayer)
	{
		InfoLayer->ClearInfoQueues();
	}
}

// 거리 잠금 표시는 HUD마다 다르다(Shooter: CurrentAbility의 LockIcon). 표시가 필요한 HUD만 override한다.
void UMainUIBase::On_RepAbilityDisabledByDistance()
{
}

void UMainUIBase::On_RepAbilityabledByDistance()
{
}

void UMainUIBase::NativeOnInitialized()
{
	Super::NativeOnInitialized();
	// 연결 상태는 서버 판정이 도착할 때만 연다. WBP 디자이너 기본값과 무관하게 숨긴 채 시작한다.
	SetConnectionLost(false);
}

void UMainUIBase::SetConnectionLost(bool bLost)
{
	bConnectionLost = bLost;
	RefreshConnectionVisibility();
}

void UMainUIBase::SetConnectionDistance(int32 Meters)
{
	ConnectionDistanceMeters = FMath::Max(0, Meters);
	PushConnectionDistance();
}

void UMainUIBase::RefreshConnectionVisibility()
{
	if (ConnectionWidget)
	{
		ConnectionWidget->SetVisibility(bModulesActive && bConnectionLost
			? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	// 보이는 순간 마지막 거리로 바로 채운다.
	PushConnectionDistance();
}

void UMainUIBase::PushConnectionDistance()
{
	// 숨겨진 동안에는 넘기지 않는다. 텍스트 갱신은 위젯이 맡는다.
	if (!bModulesActive || !bConnectionLost || ConnectionDistanceMeters == INDEX_NONE)
	{
		return;
	}

	if (UConnectionLostWidget* ConnectionLost = Cast<UConnectionLostWidget>(ConnectionWidget))
	{
		ConnectionLost->SetDistanceMeters(ConnectionDistanceMeters);
	}
}

void UMainUIBase::ModulesControl(bool Flag)
{
	const bool bWasActive = bModulesActive;
	bModulesActive = Flag;

	if (!DefaultLayer)
	{
		RefreshConnectionVisibility();
		return;
	}

	// 루트는 열어 둔다. 레이어 컨테이너만 바꾸고 내부 위젯 상태는 건드리지 않는다.
	DefaultLayer->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
	for (int32 Index = 0; Index < DefaultLayer->GetChildrenCount(); ++Index)
	{
		UWidget* Layer = DefaultLayer->GetChildAt(Index);
		// 데미지 피드백은 스스로 표시/축소하며, 모듈이 꺼져 있어도 살아 있어야 한다.
		if (Layer && Layer != DamageFeedbackLayer.Get())
		{
			Layer->SetVisibility(Flag ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
		}
	}
	if (!Flag)
	{
		ApplyExceptionVisibility();
	}
	else if (!bWasActive)
	{
		if (ULocalPlayer* LocalPlayer = GetOwningLocalPlayer())
		{
			if (ULocalPlayerUISubSystem* UI = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
			{
				// 실제 숨김 복귀 때만 동기화한다. 반복되는 슈트 상태 갱신으로 잔상을 끊지 않는다.
				UI->RefreshVitalityPresentation();
			}
		}
	}
	// 전체 레이어 가시성을 바꾼 뒤 연결 경고의 개별 표시 조건을 다시 적용한다.
	RefreshConnectionVisibility();
}

void UMainUIBase::ShowExceptionLayer(UWidget* Layer)
{
	if (!DefaultLayer || !Layer)
	{
		return;
	}

	// 열기 전에 브랜치를 찾는다. 사망으로 숨겨진 MainUI는 여기서 열지 않는다.
	TArray<UWidget*> Branch;
	for (UWidget* Widget = Layer; Widget && Widget != DefaultLayer; Widget = Widget->GetParent())
	{
		Branch.Add(Widget);
		if (Widget->GetParent() == DefaultLayer)
		{
			for (UWidget* BranchWidget : Branch)
			{
				BranchWidget->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
			}
			return;
		}
	}
}

void UMainUIBase::ModuleActivate()
{
	ModulesControl(true);
}

void UMainUIBase::ModuleDeActivate()
{
	ModulesControl(false);
}
//TMap<FGameplayTag, TObjectPtr<UAbilityIconUI>> AbilitySections;

void UMainUIBase::AbilitySectionControl(bool Flag)
{
	for (const auto& Entry : AbilitySlots)
	{
		if (Entry.Value)
		{
			Entry.Value->SetVisibility(Flag ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
		}
	}
	if (Flag)
	{
		for (TPair<FGameplayTag, TObjectPtr<UAbilityIconUI>> Module : AbilitySections)
		{
			UAbilityIconUI* Widget = Module.Value;
			{
				if (Widget)
				{
					Widget->VisibilityControl(true);
				}
			}
		}
	}
	else
	{
		for (TPair<FGameplayTag, TObjectPtr<UAbilityIconUI>> Module : AbilitySections)
		{
			UAbilityIconUI* Widget = Module.Value;
			{
				if (Widget)
				{
					Widget->VisibilityControl(false);
				}
			}
		}
	}
}

UAbilitySlotUI* UMainUIBase::GetAbilitySlot(const FGameplayTag& AbilityTag) const
{
	const auto* Found = AbilitySlots.Find(AbilityTag);
	return Found ? Found->Get() : nullptr;
}

void UMainUIBase::RegisterAbilitySlot(UAbilitySlotUI* AbilitySlot, const FGameplayTag& AbilityTag)
{
	if (!AbilitySlot || !AbilityTag.IsValid())
	{
		return;
	}
	AbilitySlot->SetCurrentAbility(AbilityTag);
	AbilitySlots.Add(AbilityTag, AbilitySlot);
	RegisterAbilityIcon(AbilitySlot->CurrentAbilityIcon, AbilityTag, true);
}

void UMainUIBase::RegisterAbilityIcon(UAbilityIconUI* Icon, const FGameplayTag& AbilityTag, bool bUnlock)
{
	if (!Icon || !AbilityTag.IsValid())
	{
		return;
	}

	Icon->AbilityTag = AbilityTag;
	AddAbilityIconEntry(Icon, AbilityTag);

	if (bUnlock)
	{
		Icon->AbilityUnLock();
	}
}

void UMainUIBase::SetModuleActive(UEventDrivenUI* InModule, bool bActive)
{
	if (!InModule)
	{
		return;
	}

	if (bActive)
	{
		InModule->Activate();
	}
	else
	{
		InModule->Deactivate();
	}
}

void UMainUIBase::RegisterModule(UEventDrivenUI* InModule)
{
	if (!InModule)
	{
		return;
	}

	RegisterModule(InModule->ModuleTag, InModule);
}

void UMainUIBase::RegisterModule(const FGameplayTag& ModuleTag, UEventDrivenUI* InModule)
{
	if (!ModuleTag.IsValid())
	{
		return;
	}

	if (InModule)
	{
		InModule->ModuleTag = ModuleTag;
	}

	Modules.Add(ModuleTag, InModule);

	if (!InModule)
	{
		return;
	}

	// 값 푸시는 "그 순간 등록돼 있던" 모듈에만 닿는다. 나중에 붙는 멤버 위젯은 BP 기본값
	// 그대로 남으므로(UAmmoUI::Temp_AmmoCount 가 40 으로 시작) 마지막 값을 물려준다.
	// 가시성은 여기서 건드리지 않는다 — 전체 게이트를 쓰지 않는 화면(Partner)의
	// BP 기본 가시성을 등록만으로 뒤집게 된다.
	if (ULocalPlayer* LocalPlayer = GetOwningLocalPlayer())
	{
		if (ULocalPlayerUISubSystem* UISubsystem = LocalPlayer->GetSubsystem<ULocalPlayerUISubSystem>())
		{
			UISubsystem->SyncRegisteredModule(InModule);
		}
	}
}
