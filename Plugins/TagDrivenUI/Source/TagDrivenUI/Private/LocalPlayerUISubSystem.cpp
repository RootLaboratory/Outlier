// Fill out your copyright notice in the Description page of Project Settings.
#include "LocalPlayerUISubSystem.h"
#include "TagDrivenUILog.h"
#include "GameFramework/PlayerController.h"
#include "AbilityIconUI.h"
#include "MainUIBase.h"
#include "HPBarUI.h"
#include "AmmoUI.h"
#include "GangTongMainUI.h"
#include "DynamicCrossHair.h"
#include "EventDrivenUI.h"
#include "StaticCrossHair.h"
#include "DamageFeedbackLayer.h"
#include "PartnerHPUI.h"
#include "PartnerHealthUI.h"
#include "PartnerLeftHudWidget.h"
#include "AbilitySlotUI.h"
#include "ShooterMainWidget.h"
#include "TagDrivenUIGameplayTags.h"
#include "Engine/World.h"
#include "InfoCanvasBase.h"

UInfoCanvasBase* ULocalPlayerUISubSystem::GetInfoCanvas() const
{
	UMainUIBase* MainUI = GetMainUI();
	return MainUI && IsValid(MainUI->InfoLayer) ? MainUI->InfoLayer.Get() : nullptr;
}

bool ULocalPlayerUISubSystem::DispatchInfoRequest(UInfoCanvasBase* Canvas, const FOutlierPendingInfoRequest& Pending)
{
	if (!Canvas) return false;
	switch (Pending.Operation)
	{
	case EOutlierInfoRequestOperation::Show:
		return Canvas->EnqueueInfo(Pending.Region, Pending.Request);
	case EOutlierInfoRequestOperation::Complete:
		return Canvas->CompleteInfo(Pending.Region, Pending.Request.EventTag);
	case EOutlierInfoRequestOperation::Overlap:
		return Canvas->NotifyInfoOverlap(Pending.Region, Pending.Request.EventTag);
	default:
		return false;
	}
}

bool ULocalPlayerUISubSystem::SubmitInfoRequest(const FOutlierPendingInfoRequest& Pending)
{
	if (IsEndingPresentationActive()) return false;
	UWorld* World = GetWorld();
	if (bIsDeinitializing || bClearingEventInfo || !World || World->bIsTearingDown || !Pending.Request.EventTag.IsValid())
	{
		return false;
	}
	if (Pending.Operation == EOutlierInfoRequestOperation::Show
		&& (!FMath::IsFinite(Pending.Request.Duration) || Pending.Request.Duration < 0.0f))
	{
		return false;
	}
	if (UInfoCanvasBase* Canvas = GetInfoCanvas(); Canvas && (!bDispatchingInfoRequests
		|| Pending.Operation != EOutlierInfoRequestOperation::Show))
	{
		return DispatchInfoRequest(Canvas, Pending);
	}
	if (Pending.Operation == EOutlierInfoRequestOperation::Show)
	{
		for (int32 Index = PendingInfoRequests.Num() - 1; Index >= 0; --Index)
		{
			const FOutlierPendingInfoRequest& Existing = PendingInfoRequests[Index];
			if (Existing.Region != Pending.Region) continue;
			// 종료 명령 뒤의 Show는 HUD 생성 전이라도 새 발생으로 본다.
			if (Existing.Operation != EOutlierInfoRequestOperation::Show
				&& (Existing.Request.EventTag == Pending.Request.EventTag
					|| Existing.Request.EventTag == Pending.Request.OriginEventTag)) break;
			if (Existing.Operation == EOutlierInfoRequestOperation::Show
				&& Existing.Request.EventTag == Pending.Request.EventTag
				&& Existing.Request.OriginEventTag == Pending.Request.OriginEventTag) return true;
		}
	}
	if (Pending.Operation != EOutlierInfoRequestOperation::Show
		&& !PendingInfoRequests.ContainsByPredicate([&Pending](const FOutlierPendingInfoRequest& Existing)
		{
			return Existing.Operation == EOutlierInfoRequestOperation::Show
				&& Existing.Region == Pending.Region && (Existing.Request.EventTag == Pending.Request.EventTag
					|| Existing.Request.OriginEventTag == Pending.Request.EventTag);
		}))
	{
		return false;
	}
	FOutlierPendingInfoRequest Copy = Pending;
	Copy.World = World;
	PendingInfoRequests.Add(Copy);
	return true;
}

bool ULocalPlayerUISubSystem::QueueInfoEvent(EOutlierInfoRegion Region, const FOutlierInfoWidgetRequest& Request)
{
	FOutlierPendingInfoRequest Pending;
	Pending.Region = Region;
	Pending.Request = Request;
	if (!Pending.Request.OriginEventTag.IsValid()) Pending.Request.OriginEventTag = Request.EventTag;
	return SubmitInfoRequest(Pending);
}

bool ULocalPlayerUISubSystem::CancelInfoEvent(EOutlierInfoRegion Region, FGameplayTag EventTag)
{
	if (!EventTag.IsValid()) return false;
	const int32 Removed = PendingInfoRequests.RemoveAll([Region, EventTag](const FOutlierPendingInfoRequest& Pending)
	{
		return Pending.Region == Region && (Pending.Request.EventTag == EventTag || Pending.Request.OriginEventTag == EventTag);
	});
	UInfoCanvasBase* Canvas = GetInfoCanvas();
	return (Canvas && Canvas->CancelInfo(Region, EventTag)) || Removed > 0;
}

bool ULocalPlayerUISubSystem::CompleteInfoEvent(EOutlierInfoRegion Region, FGameplayTag EventTag)
{
	FOutlierPendingInfoRequest Pending;
	Pending.Region = Region;
	Pending.Operation = EOutlierInfoRequestOperation::Complete;
	Pending.Request.EventTag = EventTag;
	return SubmitInfoRequest(Pending);
}

bool ULocalPlayerUISubSystem::NotifyInfoOverlap(FGameplayTag EventTag)
{
	return NotifyInfoOverlap(EOutlierInfoRegion::Upper, EventTag);
}

bool ULocalPlayerUISubSystem::NotifyInfoOverlap(EOutlierInfoRegion Region, FGameplayTag EventTag)
{
	FOutlierPendingInfoRequest Pending;
	Pending.Region = Region;
	Pending.Operation = EOutlierInfoRequestOperation::Overlap;
	Pending.Request.EventTag = EventTag;
	return SubmitInfoRequest(Pending);
}

void ULocalPlayerUISubSystem::ClearEventInfo()
{
	if (bClearingEventInfo) return;
	TGuardValue<bool> ClearingGuard(bClearingEventInfo, true);
	PendingInfoRequests.Reset();
	if (UInfoCanvasBase* Canvas = GetInfoCanvas()) Canvas->ClearInfoQueues();
}

bool ULocalPlayerUISubSystem::ShowEventUpper(const FOutlierInfoWidgetRequest& Request)
{
	return QueueInfoEvent(EOutlierInfoRegion::Upper, Request);
}

bool ULocalPlayerUISubSystem::HideEventUpper(FGameplayTag EventTag)
{
	return CancelInfoEvent(EOutlierInfoRegion::Upper, EventTag);
}

bool ULocalPlayerUISubSystem::ShowEventGif(FGameplayTag EventTag, FGameplayTag GifTag)
{
	FOutlierInfoWidgetRequest Request;
	Request.EventTag = EventTag;
	Request.GifTag = GifTag;
	Request.EndCondition = EOutlierInfoEndCondition::Time;
	return GifTag.IsValid() && QueueInfoEvent(EOutlierInfoRegion::Right, Request);
}

bool ULocalPlayerUISubSystem::HideEventGif(FGameplayTag EventTag)
{
	return CancelInfoEvent(EOutlierInfoRegion::Right, EventTag);
}

bool ULocalPlayerUISubSystem::ShowEventScript(FGameplayTag EventTag, FGameplayTag TTSTag)
{
	FOutlierInfoWidgetRequest Request;
	Request.EventTag = EventTag;
	Request.TTSTag = TTSTag;
	return QueueInfoEvent(EOutlierInfoRegion::BottomTTS, Request);
}

void ULocalPlayerUISubSystem::FinishEventScript(FGameplayTag EventTag, bool bCompleted)
{
	// 전달되지 않은 자막은 음성과 함께 만료된다. 활성 위젯은 수명을 스스로 정한다.
	PendingInfoRequests.RemoveAll([EventTag](const FOutlierPendingInfoRequest& Pending)
	{
		return Pending.Region == EOutlierInfoRegion::BottomTTS && Pending.Request.EventTag == EventTag;
	});
	if (UInfoCanvasBase* Canvas = GetInfoCanvas())
	{
		Canvas->FinishInfoSource(EOutlierInfoRegion::BottomTTS, EventTag, bCompleted);
	}
}

void ULocalPlayerUISubSystem::RefreshEventUI()
{
	if (bDispatchingInfoRequests || bIsDeinitializing || bClearingEventInfo) return;
	TGuardValue<bool> DispatchGuard(bDispatchingInfoRequests, true);
	while (!PendingInfoRequests.IsEmpty())
	{
		UInfoCanvasBase* Canvas = GetInfoCanvas();
		if (!Canvas) break;
		const FOutlierPendingInfoRequest Pending = PendingInfoRequests[0];
		PendingInfoRequests.RemoveAt(0);
		if (Pending.World.IsValid() && Pending.World.Get() == GetWorld() && !Pending.World->bIsTearingDown)
		{
			DispatchInfoRequest(Canvas, Pending);
		}
	}
}

void ULocalPlayerUISubSystem::HandleInfoWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources)
{
	if (EndingWorld.Get() == World)
	{
		EndingWorld.Reset();
		bTransientWidgetsSuppressed = false;
	}
	if (World == GetWorld() || World == VitalityWorld.Get()) ResetVitalityPresentation();
	PendingInfoRequests.RemoveAll([World](const FOutlierPendingInfoRequest& Pending)
	{
		return !Pending.World.IsValid() || Pending.World.Get() == World;
	});
	if (UInfoCanvasBase* Canvas = GetInfoCanvas(); Canvas && Canvas->GetWorld() == World)
	{
		ClearEventInfo();
	}
}

void ULocalPlayerUISubSystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	InfoWorldCleanupHandle = FWorldDelegates::OnWorldCleanup.AddUObject(this, &ThisClass::HandleInfoWorldCleanup);
	//UE_LOG(LogTemp, Warning, TEXT("LocalPlayerUISubSystem Initialized"));
}

void ULocalPlayerUISubSystem::Deinitialize()
{
	bIsDeinitializing = true;
	ResetVitalityPresentation();
	FWorldDelegates::OnWorldCleanup.Remove(InfoWorldCleanupHandle);
	ClearEventInfo();
	Super::Deinitialize();
}

void ULocalPlayerUISubSystem::RegisterMainUI(UMainUIBase* InMainUI)
{
	if (IsEndingPresentationActive())
	{
		if (IsValid(InMainUI)) InMainUI->RemoveFromParent();
		return;
	}
	if (!IsValid(InMainUI)) return;
	if (MainUIInstance != InMainUI)
	{
		TGuardValue<bool> ClearingGuard(bClearingEventInfo, true);
		if (UInfoCanvasBase* PreviousCanvas = GetInfoCanvas()) PreviousCanvas->ClearInfoQueues();
	}
	MainUIInstance = InMainUI;
	if (bTransientWidgetsSuppressed)
	{
		FlushMainUITransientWidgets();
	}

	// 마지막으로 받은 슈트 상태를 새 MainUI 에 물려준다.
	// 위젯이 신호보다 늦게 생겨도 게이트가 맞도록 하는 유일한 경로다.
	OnShooterSuitAcquiredChanged(bShooterSuitAcquired);
	if (CachedPartnerDistanceMeters != INDEX_NONE)
	{
		MainUIInstance->SetConnectionDistance(CachedPartnerDistanceMeters);
	}
	OnPartnerConnectionChanged(bPartnerConnectionLost);
	OnPartnerKnockDownChanged(bPartnerKnockedDown);
	RefreshVitalityPresentation();
	RefreshEventUI();
}

void ULocalPlayerUISubSystem::UnregisterMainUI(UMainUIBase* InMainUI)
{
	if (MainUIInstance == InMainUI)
	{
		ClearEventInfo();
		MainUIInstance = nullptr;
	}
}

bool ULocalPlayerUISubSystem::IsEndingPresentationActive() const
{
	return EndingWorld.IsValid() && EndingWorld.Get() == GetWorld();
}

void ULocalPlayerUISubSystem::BeginEndingPresentation()
{
	EndingWorld = GetWorld();
	SetTransientWidgetsSuppressed(true);
	if (UMainUIBase* MainUI = GetMainUI())
	{
		MainUI->SetVisibility(ESlateVisibility::Collapsed);
		MainUI->RemoveFromParent();
	}
}

void ULocalPlayerUISubSystem::FlushMainUITransientWidgets()
{
	ClearEventInfo();
	if (UMainUIBase* MainUI = GetMainUI())
	{
		MainUI->FlushTransientWidgets();
	}
}

void ULocalPlayerUISubSystem::SetTransientWidgetsSuppressed(bool bSuppressed)
{
	if (!bSuppressed && IsEndingPresentationActive()) return;
	bTransientWidgetsSuppressed = bSuppressed;
	if (bSuppressed)
	{
		FlushMainUITransientWidgets();
	}
}

UMainUIBase* ULocalPlayerUISubSystem::GetMainUI() const
{
	return IsValid(MainUIInstance) ? MainUIInstance.Get() : nullptr;
}

UEventDrivenUI* ULocalPlayerUISubSystem::GetModule(const FGameplayTag& ModuleTag) const
{
	UMainUIBase* MainUI = GetMainUI();
	return MainUI ? MainUI->GetModule(ModuleTag) : nullptr;
}

UEventDrivenUI* ULocalPlayerUISubSystem::GetModuleAny(
	const FGameplayTag& FirstTag,
	const FGameplayTag& SecondTag
) const
{
	if (UEventDrivenUI* FirstModule = GetModule(FirstTag))
	{
		return FirstModule;
	}

	return GetModule(SecondTag);
}

void ULocalPlayerUISubSystem::OnRep_HUDActivate(bool bShouldActivate)
{
	if (IsEndingPresentationActive()) return;
	UMainUIBase* MainUI = GetMainUI();
	if (!MainUI)
	{
		return;

	}

	if (bShouldActivate)
	{
		MainUI->ModuleActivate();
	}
	else
	{
		MainUI->ModuleDeActivate();
	}

}

void ULocalPlayerUISubSystem::OnRep_HealthChanged(float InHealth, float MaxHealth)
{
	ApplyLegacyVitalityPresentation(EOutlierVitalityChannel::ShooterHealth, InHealth, MaxHealth);
}

void ULocalPlayerUISubSystem::OnRep_PartnerHealthChanged(float InHealth, float MaxHealth)
{
	ApplyLegacyVitalityPresentation(EOutlierVitalityChannel::PartnerHealth, InHealth, MaxHealth);
}

void ULocalPlayerUISubSystem::OnRep_PartnerShieldChanged(float InPartnerShield, float MaxPartnerShield)
{
	float Ratio = MaxPartnerShield > 0.0f ? InPartnerShield / MaxPartnerShield : 0.0f;

	if (!GetMainUI())
	{
		return;
	}

	if (UHPBarUI* HPBarUI = Cast<UHPBarUI>(GetModuleAny(TagDrivenUITags::Shooter::HP(), TagDrivenUITags::Partner::HP())))
	{
		//UE_LOG(LogTemp, Error, TEXT("PartnerShield Changed, %f"), Ratio);
		HPBarUI->PartnerShieldChanged(Ratio);
	}
}

void ULocalPlayerUISubSystem::OnRep_ShieldChanged( float InCurShield,  float InMaxShield)
{
	ApplyLegacyVitalityPresentation(EOutlierVitalityChannel::ShooterShield, InCurShield, InMaxShield);
}

void ULocalPlayerUISubSystem::ApplyVitalityPresentation(const FOutlierVitalityPresentationUpdate& Update)
{
	const uint8 Index = static_cast<uint8>(Update.Channel);
	if (Index >= static_cast<uint8>(EOutlierVitalityChannel::Count) || bIsDeinitializing) return;
	const uint8 Bit = 1 << Index;
	CachedVitality.SetNum(static_cast<int32>(EOutlierVitalityChannel::Count));
	const FOutlierVitalityPresentationUpdate& Previous = CachedVitality[Index];
	if (Update.Channel == EOutlierVitalityChannel::PartnerHealth)
	{
		// Receive 뒤 Accepted가 없으면 아래 세대/순서/Source 검사에서 제외된 업데이트다.
		UE_LOG(LogTagDrivenUITrace, Display,
			TEXT("[PartnerHP][Receive] World=%s Source=%s Valid=%d HP=%.2f/%.2f Gen=%u Seq=%u Snapshot=%d Stream=%d PreviousSource=%s PreviousGen=%u PreviousSeq=%u"),
			*GetNameSafe(GetWorld()), *GetNameSafe(Update.Source.Get()), IsValid(Update.Source),
			Update.Current, Update.Maximum, Update.Generation, Update.Sequence, Update.bSnapshot,
			(VitalityStreamMask & Bit) != 0, *GetNameSafe(Previous.Source.Get()), Previous.Generation, Previous.Sequence);
	}
	if ((VitalityStreamMask & Bit) != 0)
	{
		// 새 Pawn의 Snapshot보다 늦게 도착한 이전 수명의 RPC와 중복 항목은 재생하지 않는다.
		const int32 GenerationDelta = static_cast<int32>(Update.Generation - Previous.Generation);
		if (GenerationDelta < 0) return;
		// 최초 Snapshot은 Actor 복제보다 먼저 도착해 Source가 비어 있을 수 있다.
		// 같은 세대의 유효한 후속 참조는 허용하고, 이미 확인한 Source의 교체는 차단한다.
		const bool bSourceMismatch = IsValid(Previous.Source) && Update.Source != Previous.Source;
		if (GenerationDelta == 0 && (bSourceMismatch
			|| static_cast<int32>(Update.Sequence - Previous.Sequence) <= 0)) return;
		if (GenerationDelta > 0 && !Update.bSnapshot) return;
	}
	else if (!Update.bSnapshot)
	{
		return;
	}
	if (!Update.bSnapshot && !IsValid(Update.Source)) return;

	VitalityWorld = GetWorld();
	CachedVitality[Index] = Update;
	VitalityReceivedMask |= Bit;
	VitalityStreamMask |= Bit;
	UEventDrivenUI* Module = Update.Channel == EOutlierVitalityChannel::PartnerHealth
		? GetModule(TagDrivenUITags::Partner::Health())
		: GetModuleAny(TagDrivenUITags::Shooter::HP(), TagDrivenUITags::Partner::HP());
	if (Update.Channel == EOutlierVitalityChannel::PartnerHealth)
	{
		UE_LOG(LogTagDrivenUITrace, Display,
			TEXT("[PartnerHP][Accepted] World=%s Module=%s Class=%s PartnerHealthUI=%d HP=%.2f/%.2f"),
			*GetNameSafe(GetWorld()), *GetNameSafe(Module), *GetNameSafe(Module ? Module->GetClass() : nullptr),
			Cast<UPartnerHealthUI>(Module) != nullptr, Update.Current, Update.Maximum);
	}
	ApplyCachedVitalityToModule(Module, Update.bSnapshot, Update.Channel);
}

void ULocalPlayerUISubSystem::ApplyLegacyVitalityPresentation(EOutlierVitalityChannel Channel, float Current, float Maximum)
{
	const uint8 Index = static_cast<uint8>(Channel);
	const uint8 Bit = 1 << Index;
	// 원인과 값이 결합된 서버 스트림이 시작된 뒤에는 raw Attribute 통지로 덮어쓰지 않는다.
	if ((VitalityStreamMask & Bit) != 0 || bIsDeinitializing) return;
	CachedVitality.SetNum(static_cast<int32>(EOutlierVitalityChannel::Count));
	FOutlierVitalityPresentationUpdate& Cached = CachedVitality[Index];
	VitalityWorld = GetWorld();
	Cached.Channel = Channel;
	Cached.Current = Current;
	Cached.Maximum = Maximum;
	Cached.Policy = EOutlierVitalityUpdatePolicy::Animated;
	const bool bFirstState = (VitalityReceivedMask & Bit) == 0;
	VitalityReceivedMask |= Bit;
	UEventDrivenUI* Module = Channel == EOutlierVitalityChannel::PartnerHealth
		? GetModule(TagDrivenUITags::Partner::Health())
		: GetModuleAny(TagDrivenUITags::Shooter::HP(), TagDrivenUITags::Partner::HP());
	ApplyCachedVitalityToModule(Module, bFirstState, Channel);
}

void ULocalPlayerUISubSystem::ApplyCachedVitalityToModule(UEventDrivenUI* Module, bool bImmediate, EOutlierVitalityChannel Channel)
{
	if (!Module) return;
	for (int32 Index = 0; Index < CachedVitality.Num(); ++Index)
	{
		if ((VitalityReceivedMask & (1 << Index)) == 0) continue;
		const FOutlierVitalityPresentationUpdate& Cached = CachedVitality[Index];
		if (Channel != EOutlierVitalityChannel::Count && Cached.Channel != Channel) continue;
		const bool bSnap = bImmediate || Cached.Policy == EOutlierVitalityUpdatePolicy::Immediate;
		if (UHPBarUI* HP = Cast<UHPBarUI>(Module))
		{
			if (Cached.Channel == EOutlierVitalityChannel::ShooterHealth) HP->SetHealthState(Cached.Current, Cached.Maximum, bSnap);
			else if (Cached.Channel == EOutlierVitalityChannel::ShooterShield) HP->SetShieldState(Cached.Current, Cached.Maximum, bSnap);
		}
		else if (UPartnerHealthUI* PartnerHP = Cast<UPartnerHealthUI>(Module);
			PartnerHP && Cached.Channel == EOutlierVitalityChannel::PartnerHealth)
		{
			PartnerHP->SetHealthState(Cached.Current, Cached.Maximum, bSnap);
		}
	}
}

void ULocalPlayerUISubSystem::RefreshVitalityPresentation()
{
	// 재등록/숨김 복귀는 최신 Snapshot만 즉시 반영한다. 누락된 과거 연출은 쌓아두지 않는다.
	ApplyCachedVitalityToModule(GetModuleAny(TagDrivenUITags::Shooter::HP(), TagDrivenUITags::Partner::HP()), true);
	ApplyCachedVitalityToModule(GetModule(TagDrivenUITags::Partner::Health()), true);
}

void ULocalPlayerUISubSystem::ResetVitalityPresentation()
{
	VitalityWorld.Reset();
	CachedVitality.Reset();
	VitalityReceivedMask = 0;
	VitalityStreamMask = 0;
}

void ULocalPlayerUISubSystem::OnShooterSuitAcquiredChanged(bool bAcquired)
{
	bShooterSuitAcquired = bAcquired;
	UMainUIBase* MainUI = GetMainUI();
	if (!MainUI) return;
	MainUI->SetShooterSuitAcquired(bAcquired);
	if (UGangTongMainUI* PartnerMainUI = Cast<UGangTongMainUI>(MainUI))
	{
		PartnerMainUI->SetSuitGatedModulesEnabled(bAcquired);
	}
	if (UShooterMainWidget* ShooterMainUI = Cast<UShooterMainWidget>(MainUI))
	{
		ShooterMainUI->SetCrosshairSuitAcquired(bAcquired);
	}
}

void ULocalPlayerUISubSystem::SyncRegisteredModule(UEventDrivenUI* InModule)
{
	ApplyCachedVitalityToModule(InModule, true);
	if (UAmmoUI* AmmoUI = Cast<UAmmoUI>(InModule))
	{
		AmmoUI->SetAmmoState(CachedAmmoCount, CachedMaxAmmo);
		AmmoUI->SetWeaponOverchargeActive(bCachedWeaponOvercharge);
		AmmoUI->SetInfiniteAmmoDisplayActive(bCachedInfiniteAmmoDisplay);
	}
}

void ULocalPlayerUISubSystem::OnRep_AmmoCountChanged(int32 InCurrentAmmo, int32 InMaxAmmo)
{
	// 모듈이 아직 등록되기 전이어도 값은 남겨둔다 (SyncRegisteredModule 이 재생).
	CachedAmmoCount = InCurrentAmmo;
	CachedMaxAmmo = InMaxAmmo;

	if (!GetMainUI())
	{
		return;
	}

	if (UAmmoUI* AmmoUI = Cast<UAmmoUI>(GetModuleAny(TagDrivenUITags::Shooter::Ammo(), TagDrivenUITags::Partner::Ammo())))
	{
		AmmoUI->SetAmmoState(InCurrentAmmo, InMaxAmmo);
	}

}

void ULocalPlayerUISubSystem::OnRep_WeaponOverchargeChanged(bool bActive)
{
	// 탄약과 같이 모듈 등록 전 신호도 남겨두고 SyncRegisteredModule 에서 재생한다.
	bCachedWeaponOvercharge = bActive;

	if (UAmmoUI* AmmoUI = Cast<UAmmoUI>(GetModule(TagDrivenUITags::Shooter::Ammo())))
	{
		AmmoUI->SetWeaponOverchargeActive(bActive);
	}
}

void ULocalPlayerUISubSystem::OnRep_InfiniteAmmoDisplayChanged(bool bActive)
{
	bCachedInfiniteAmmoDisplay = bActive;

	if (UAmmoUI* AmmoUI = Cast<UAmmoUI>(GetModule(TagDrivenUITags::Shooter::Ammo())))
	{
		AmmoUI->SetInfiniteAmmoDisplayActive(bActive);
	}
}

void ULocalPlayerUISubSystem::OnDamageFeedback(
	AActor* DamagedCharacter,
	const FVector& DamageOrigin,
	const float HealthDamage,
	const float ShieldDamage)
{
	if (bTransientWidgetsSuppressed)
	{
		return;
	}
	UMainUIBase* MainUI = GetMainUI();
	if (MainUI && MainUI->DamageFeedbackLayer)
	{
		MainUI->DamageFeedbackLayer->ShowDamageFeedback(DamagedCharacter, DamageOrigin, HealthDamage, ShieldDamage);
	}
}

void ULocalPlayerUISubSystem::ClearDamageFeedback()
{
	UMainUIBase* MainUI = GetMainUI();
	if (MainUI && MainUI->DamageFeedbackLayer)
	{
		MainUI->DamageFeedbackLayer->ClearDamageFeedback();
	}
}

void ULocalPlayerUISubSystem::OnRep_ShooterConditionRefresh()
{
	if (UPartnerLeftHudWidget* PartnerLeftHUD = Cast<UPartnerLeftHudWidget>(
		GetModule(TagDrivenUITags::Partner::HP())))
	{
		PartnerLeftHUD->RefreshShooterConditionUI();
	}
}

void ULocalPlayerUISubSystem::OnRep_PlayerStateChanged(EUIPlayerState State)
{

	if (UDynamicCrossHair* CrossHairUI = Cast<UDynamicCrossHair>(GetModuleAny(TagDrivenUITags::Shooter::CrossHair(), TagDrivenUITags::Partner::CrossHair())))
	{
		CrossHairUI->SetPlayerState(State);
	}
	else
	{
		//UE_LOG(LogTemp, Error, TEXT("UNVALID CLASS NOT DynamicCrossHairClass"));
	}
}



void ULocalPlayerUISubSystem::PartnerDistanceUpdate(const float Distance)
{
	if (UPartnerLeftHudWidget* PartnerLeftHUD = Cast<UPartnerLeftHudWidget>(GetModule(TagDrivenUITags::Partner::DistanceLimit())))
	{
		PartnerLeftHUD->UpdateDistanceRatio(Distance);
	}
}

void ULocalPlayerUISubSystem::PartnerConnectionDistanceUpdate(int32 Meters)
{
	if (Meters == CachedPartnerDistanceMeters)
	{
		return;
	}
	CachedPartnerDistanceMeters = Meters;
	if (UMainUIBase* MainUI = GetMainUI())
	{
		MainUI->SetConnectionDistance(Meters);
	}
}

void ULocalPlayerUISubSystem::OnCurrentWeaponChanged(EWidgetWeaponType WeaponType)
{
	if (UShooterMainWidget* ShooterMainUI = Cast<UShooterMainWidget>(GetMainUI()))
	{
		ShooterMainUI->OnChangeWeapon(WeaponType);
	}
}

void ULocalPlayerUISubSystem::OnCurrentAbilityChanged(const FGameplayTag& AbilityTag)
{
	if (UShooterMainWidget* ShooterMainUI = Cast<UShooterMainWidget>(GetMainUI()))
	{
		ShooterMainUI->SetCurrentAbilityPresentation(AbilityTag);
	}
}

void ULocalPlayerUISubSystem::SetShooterAbilitySkillCount(const FGameplayTag& AbilityTag, int32 SkillCount)
{
	if (UAbilitySlotUI* AbilityIcon = Cast<UAbilitySlotUI>(GetModule(TagDrivenUITags::Shooter::CurrentAbility())))
	{
		AbilityIcon->SetAbilitySkillCount(AbilityTag, SkillCount);
	}
}

void ULocalPlayerUISubSystem::SetShooterAbilityChargeState(const FGameplayTag& AbilityTag, int32 CurrentCharges,
	int32 MaxCharges, float RechargeDuration, float RechargeRemaining, bool bPlayRecoveryFeedback)
{
	if (UAbilitySlotUI* AbilityIcon = Cast<UAbilitySlotUI>(GetModule(TagDrivenUITags::Shooter::CurrentAbility())))
	{
		AbilityIcon->SetAbilityChargeState(AbilityTag, CurrentCharges, MaxCharges, RechargeDuration, RechargeRemaining, bPlayRecoveryFeedback);
	}
}

void ULocalPlayerUISubSystem::SetPartnerAbilityChargeState(const FGameplayTag& AbilityTag, int32 CurrentCharges,
	int32 MaxCharges, float RechargeDuration, float RechargeRemaining, bool bPlayRecoveryFeedback, bool bTemporarilyBlocked)
{
	// Partner는 능력별 고정 슬롯을 사용하므로 선택 스킬 모듈 대신 등록된 태그로 찾는다.
	if (UMainUIBase* MainUI = GetMainUI())
	{
		if (UAbilitySlotUI* Slot = MainUI->GetAbilitySlot(AbilityTag))
		{
			Slot->SetAbilityChargeState(AbilityTag, CurrentCharges, MaxCharges,
				RechargeDuration, RechargeRemaining, bPlayRecoveryFeedback, bTemporarilyBlocked);
		}
	}
}

void ULocalPlayerUISubSystem::ResetShooterAbilityState(const FGameplayTag& SelectedAbilityTag)
{
	if (UMainUIBase* MainUI = GetMainUI())
	{
		MainUI->ResetAbilityCooldowns();
	}

	if (UAbilitySlotUI* CurrentAbilityIcon = Cast<UAbilitySlotUI>(
		GetModule(TagDrivenUITags::Shooter::CurrentAbility())))
	{
		CurrentAbilityIcon->ResetCooldown();
		if (UShooterMainWidget* ShooterMainUI = Cast<UShooterMainWidget>(GetMainUI()))
		{
			ShooterMainUI->SetCurrentAbilityPresentation(SelectedAbilityTag);
		}
	}
}

bool ULocalPlayerUISubSystem::ApplyCurrentAbilityCooldownIfMatches(const FGameplayTag& AbilityTag, float CoolTime)
{
	if (UAbilitySlotUI* CurrentAbilityIcon = Cast<UAbilitySlotUI>(GetModule(TagDrivenUITags::Shooter::CurrentAbility())))
	{
		return CurrentAbilityIcon->ApplyCooldownIfMatches(AbilityTag, CoolTime);
	}

	return false;
}

void ULocalPlayerUISubSystem::OnRep_Aiming()
{
	if (UCrossHairBase* CrossHairBase = Cast<UCrossHairBase>(GetModuleAny(TagDrivenUITags::Shooter::CrossHair(), TagDrivenUITags::Partner::CrossHair())))
	{
		CrossHairBase->OnAiming();
	}
	
}

void ULocalPlayerUISubSystem::OnRep_AimingOff()
{
	if (UCrossHairBase* CrossHairBase = Cast<UCrossHairBase>(GetModuleAny(TagDrivenUITags::Shooter::CrossHair(), TagDrivenUITags::Partner::CrossHair())))
	{
		CrossHairBase->OnAimingOff();
	}
}


void ULocalPlayerUISubSystem::OnRep_AttackSign(EAttackSign InType)
{

	if (UCrossHairBase* CrossHairBase = Cast<UCrossHairBase>(GetModuleAny(TagDrivenUITags::Shooter::CrossHair(), TagDrivenUITags::Partner::CrossHair())))
	{
		//UE_LOG(LogTemp, Error, TEXT("CrossHair Instance Class: %s"), *GetNameSafe(CrossHairBase->GetClass()));
		//UE_LOG(LogTemp, Error, TEXT("OnRep_AttackSign %d"), (uint8)InType);
		CrossHairBase->SpawnAttackSign(InType);
	}
}

void ULocalPlayerUISubSystem::OnRep_ShootCrosshairChanged(float InFireRate, float InElapsedTime)
{
	// Shooter의 선택된 모듈에서 라이플의 슈트 조건을 검사한다. 권총은 항상 사용할 수 있다.
	// Partner는 기존 슈트 획득 조건을 유지한다.
	if (!bShooterSuitAcquired && !Cast<UShooterMainWidget>(GetMainUI())) return;

	UEventDrivenUI* CrossHairModule = GetModuleAny(TagDrivenUITags::Shooter::CrossHair(), TagDrivenUITags::Partner::CrossHair());
	if (!CrossHairModule)
	{
		UE_LOG(LogTagDrivenUITrace, Log, TEXT("[LocalPlayerUISubSystem] ShootCrosshair skipped: MainUI or CrossHair module is not ready"));
		return;
	}

	if (UDynamicCrossHair* CrossHairBase = Cast<UDynamicCrossHair>(CrossHairModule))
	{
		//UE_LOG(LogTemp, Log, TEXT("OnRep_ShootCrosshairChanged"));
		CrossHairBase->On_RepShoot();
	}
	else if (UStaticCrossHair* Crosshair = Cast<UStaticCrossHair>(CrossHairModule))
	{
		Crosshair->SetCoolTime(InFireRate, InElapsedTime);
		//UE_LOG(LogTemp, Log, TEXT("InFireRate %f"), InFireRate);

	}
	else
		UE_LOG(LogTemp, Log, TEXT("Type Error"));

}

void ULocalPlayerUISubSystem::OnRep_ShooterHPStateChanged(const FGameplayTag& InShooterConditionTag)
{
	if (UPartnerLeftHudWidget* PartnerLeftHUD = Cast<UPartnerLeftHudWidget>(
		GetModule(TagDrivenUITags::Partner::HP())))
	{
		PartnerLeftHUD->SetShooterCondition(InShooterConditionTag);
	}
}

void ULocalPlayerUISubSystem::OnRep_ShooterDynamicCrosshairChanged(bool InFlag)
{
	if (!bShooterSuitAcquired)
	{
		return;
	}

	if (UCrossHairBase* Crosshair = Cast<UCrossHairBase>(GetModule(TagDrivenUITags::Shooter::CrossHair())))
	{
		if (InFlag)
		{
			Crosshair->OnAiming();
		}
		else
		{
			Crosshair->OnAimingOff();
		}
	}
}

void ULocalPlayerUISubSystem::OnAbilityDisabledByDistance()
{
	if (UMainUIBase* MainUI = GetMainUI())
	{
		MainUI->On_RepAbilityDisabledByDistance();
	}
}

void ULocalPlayerUISubSystem::OnAbilityEnabledByDistance()
{
	if (UMainUIBase* MainUI = GetMainUI())
	{
		MainUI->On_RepAbilityabledByDistance();
	}
}

void ULocalPlayerUISubSystem::OnPartnerConnectionChanged(bool bLost)
{
	bPartnerConnectionLost = bLost;
	if (UMainUIBase* MainUI = GetMainUI())
	{
		MainUI->SetConnectionLost(bLost);
	}
}

void ULocalPlayerUISubSystem::OnPartnerKnockDownChanged(bool bKnockedDown)
{
	bPartnerKnockedDown = bKnockedDown;
	if (!bKnockedDown)
	{
		PartnerKnockDownWorld.Reset();
		PartnerKnockDownStartTime = 0.0f;
		PartnerKnockDownDuration = 0.0f;
	}
	if (UGangTongMainUI* PartnerMainUI = Cast<UGangTongMainUI>(GetMainUI()))
	{
		// 다른 월드에서 받은 시간은 기준이 다르므로 넘기지 않는다.
		const bool bTimingValid = PartnerKnockDownWorld.IsValid() && PartnerKnockDownWorld.Get() == GetWorld();
		PartnerMainUI->SetKnockDownTiming(PartnerKnockDownStartTime, bTimingValid ? PartnerKnockDownDuration : 0.0f);
		PartnerMainUI->SetKnockedDown(bKnockedDown);
	}
}

void ULocalPlayerUISubSystem::SetPartnerKnockDownTiming(float Duration, float ElapsedTime)
{
	UWorld* World = GetWorld();
	PartnerKnockDownWorld = World;
	PartnerKnockDownDuration = World ? FMath::Max(0.0f, Duration) : 0.0f;
	PartnerKnockDownStartTime = World ? World->GetTimeSeconds() - FMath::Max(0.0f, ElapsedTime) : 0.0f;
	if (UGangTongMainUI* PartnerMainUI = Cast<UGangTongMainUI>(GetMainUI()))
	{
		PartnerMainUI->SetKnockDownTiming(PartnerKnockDownStartTime, PartnerKnockDownDuration);
	}
}

void ULocalPlayerUISubSystem::OnAbilityUsed(const FGameplayTag& AbilityTag, float CoolTime)
{
	if (!AbilityTag.IsValid() || CoolTime < 0.0f)
	{
		return;
	}

	UMainUIBase* MainUI = GetMainUI();
	if (!MainUI)
	{
		return;
	}

	if (UAbilitySlotUI* Slot = MainUI->GetAbilitySlot(AbilityTag))
	{
		// 서버의 시작/종료 통지를 막대와 Glow에도 함께 반영한다.
		Slot->ApplyCooldownIfMatches(AbilityTag, CoolTime);
	}
	else if (UAbilityIconUI* Icon = MainUI->GetAbilityIcon(AbilityTag))
	{
		// 0초를 새 타이머로 넣으면 갱신되지 않는 쿨타임 상태가 남으므로 명시적으로 종료한다.
		if (CoolTime == 0.0f)
		{
			Icon->CooldownDone();
		}
		else
		{
			Icon->SetCoolTime(CoolTime);
		}
	}

	if (UAbilitySlotUI* CurrentAbilityIcon = Cast<UAbilitySlotUI>(GetModule(TagDrivenUITags::Shooter::CurrentAbility())))
	{
		CurrentAbilityIcon->ApplyCooldownIfMatches(AbilityTag, CoolTime);
	}
}
