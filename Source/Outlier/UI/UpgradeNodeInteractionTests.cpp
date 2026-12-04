#if WITH_DEV_AUTOMATION_TESTS

#include "UI/UpgradeNodeWidget.h"
#include "UI/UpgradeDescWidget.h"
#include "UI/UpgradeNodeGroupWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/Image.h"
#include "Drone/Partner/PartnerCharacter.h"
#include "Engine/Engine.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "FileMediaSource.h"
#include "IMediaEventSink.h"
#include "MediaPlayer.h"
#include "MediaTexture.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/AutomationTest.h"
#include "OutlierPlayerState.h"
#include "OutlierGameMode.h"
#include "Shooter/ShooterCharacter.h"
#include "UObject/UnrealType.h"
#include "PopupRetainerBox.h"
#include "Upgrade/OutlierUpgradeComponent.h"
#include "Upgrade/OutlierUpgradeSetData.h"

// 테스트는 입력 장치를 흉내 내지 않고 실제 위젯의 상태 전이와 전송 경로를 호출한다.
struct FUpgradeNodeInteractionTestAccess
{
	static void ConfigureUnlock(UUpgradeNodeWidget* Node, UMaterialInterface* Material)
	{
		Node->bUseUnlockPresentation = true;
		Node->UnlockLock = NewObject<UImage>(Node);
		Node->UnlockLock->SetBrushFromMaterial(Material);
		Node->Icon = NewObject<UImage>(Node);
		Node->Glow = NewObject<UImage>(Node);
		Node->NodeIconTextureOverride = NewObject<UTexture2D>(Node);
		Node->bUseMaterialStateColors = false;
		Node->RefreshNodeTexture();
	}
	static bool AdvanceUnlock(UUpgradeNodeWidget* Node, float Seconds) { return Node->AdvanceUnlockPlayback(Seconds); }
	static float UnlockFrame(UUpgradeNodeWidget* Node)
	{
		float Value = -1.0f;
		if (Node->UnlockMaterial) Node->UnlockMaterial->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("FrameIndex")), Value);
		return Value;
	}
	static UImage* LockImage(UUpgradeNodeWidget* Node) { return Node->UnlockLock; }
	static bool ActivatedAppearance(UUpgradeNodeWidget* Node) { return Node->ShouldShowActivatedAppearance(); }
	static void HideUnlock(UUpgradeNodeWidget* Node)
	{
		Node->SetVisibility(ESlateVisibility::Collapsed);
		Node->TickUnlockPlayback(0.0f);
	}
	static UUpgradeNodeWidget* MakeNode()
	{
		UDataTable* Table = NewObject<UDataTable>();
		Table->RowStruct = FOutlierUpgradeNodeRow::StaticStruct();
		Table->AddRow(TEXT("Node"), FOutlierUpgradeNodeRow());
		UOutlierUpgradeComponent* Component = NewObject<UOutlierUpgradeComponent>();
		Component->SetUpgradeDataTable(Table);
		UUpgradeNodeWidget* Node = NewObject<UUpgradeNodeWidget>();
		Node->SetUpgradeComponent(Component);
		FOutlierUpgradeNodeViewData View;
		Component->GetNodeViewData(TEXT("Node"), View);
		Node->InjectViewData(View);
		return Node;
	}

	static void Begin(UUpgradeNodeWidget* Node) { Node->bHoldingUpgrade = true; Node->HoldProgress = 0.0f; }
	static UImage* ConfigureFill(UUpgradeNodeWidget* Node, UMaterialInterface* Material)
	{
		if (!Node->Background)
		{
			Node->Background = NewObject<UImage>(Node);
			Node->Background->SetBrushFromTexture(NewObject<UTexture2D>());
		}
		Node->NodeFill = NewObject<UImage>(Node);
		Node->NodeFillMaterial = Material;
		Node->RefreshNodeAppearance();
		return Node->Background;
	}
	static UMaterialInstanceDynamic* FillMaterial(UUpgradeNodeWidget* Node) { return Node->BackgroundMaterial; }
	static float MaterialProgress(UMaterialInstanceDynamic* Material)
	{
		float Value = -1.0f;
		if (Material) Material->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Progress")), Value);
		return Value;
	}
	static UImage* OldFillImage(UUpgradeNodeWidget* Node) { return Node->NodeFill; }
	static void ConfigureIconFill(UUpgradeNodeWidget* Node, UMaterialInterface* Material)
	{
		Node->Icon = NewObject<UImage>(Node);
		Node->NodeFillMaterial = Material;
		Node->RefreshNodeAppearance();
		Node->RefreshNodeTexture();
	}
	static void RefreshAppearance(UUpgradeNodeWidget* Node) { Node->RefreshNodeAppearance(); }
	static void Hover(UUpgradeNodeWidget* Node)
	{
		// 설명창을 숨기는 조기 반환 경로에서도 강조는 적용되어야 한다. 상태는 각 테스트에서 주입한다.
		Node->bSuppressDescUntilUnhover = true;
		Node->HandleHovered();
	}
	static void ConfigureAppearance(UUpgradeNodeWidget* Node, UMaterialInterface* Material)
	{
		Node->NodeColorMaterial = Material;
		Node->Background = NewObject<UImage>(Node);
		Node->Background->SetBrushFromTexture(NewObject<UTexture2D>());
		Node->Frame = NewObject<UImage>(Node);
		Node->Glow = NewObject<UImage>(Node);
		Node->Icon = NewObject<UImage>(Node);
		Node->NodeIconTextureOverride = NewObject<UTexture2D>();
		for (UImage* Image : { Node->Frame.Get(), Node->Glow.Get(), Node->Icon.Get() })
		{
			Image->SetBrushFromTexture(Node->NodeIconTextureOverride);
		}
		Node->RefreshNodeAppearance();
	}
	static UImage* FrameImage(UUpgradeNodeWidget* Node) { return Node->Frame; }
	static UImage* GlowImage(UUpgradeNodeWidget* Node) { return Node->Glow; }
	static UImage* IconImage(UUpgradeNodeWidget* Node) { return Node->Icon; }
	static UMaterialInstanceDynamic* FrameMID(UUpgradeNodeWidget* Node) { return Node->FrameMaterial; }
	static UMaterialInstanceDynamic* IconMID(UUpgradeNodeWidget* Node) { return Node->IconMaterial; }
	static bool Advance(UUpgradeNodeWidget* Node, float Seconds) { return Node->AdvanceHold(Seconds); }
	static void Release(UUpgradeNodeWidget* Node) { Node->HandleReleased(); }
	static void Leave(UUpgradeNodeWidget* Node) { Node->HandleUnhovered(); }
	static void Deactivate(UUpgradeNodeWidget* Node) { Node->HandleApplicationActivationChanged(false); }
	static void Destruct(UUpgradeNodeWidget* Node) { Node->NativeDestruct(); }
	static bool CanBegin(UUpgradeNodeWidget* Node) { return Node->CanBeginHold(); }
	static void ReplaceContext(UUpgradeNodeWidget* Node)
	{
		Node->CachedUpgradeComponent->SetUpgradeSetData(NewObject<UOutlierUpgradeSetData>());
	}

	static void Pending(UUpgradeNodeWidget* Node, AActor* Owner, uint32 Id)
	{
		Node->ResetUpgradeInteraction();
		Node->PendingRequestId = Id;
		Node->PendingNodeRowName = TEXT("Node");
		Node->PendingUpgradeOwner = Owner;
		Node->HoldProgress = 1.0f;
		Node->RequestStartedTime = 100.0;
		Node->RefreshNodeFill();
	}

	static void Result(UUpgradeNodeWidget* Node, AActor* Owner, uint32 Id, bool bSucceeded, FName Row = TEXT("Node"))
	{
		Node->HandleUpgradeResult(Id, Owner, Row, bSucceeded);
	}
	static void Timeout(UUpgradeNodeWidget* Node, double Now) { Node->CheckRequestTimeout(Now); }
	static void SetController(UUpgradeNodeWidget* Node, AFirstPersonPlayerController* Controller) { Node->UpgradeController = Controller; }
	static void Hide(UUpgradeNodeWidget* Node)
	{
		Node->CacheInteractionVisibility();
		Node->SetVisibility(ESlateVisibility::Collapsed);
		Node->TickUpgradeInteraction(0.0f);
	}

	static void SetPlayerState(AFirstPersonPlayerController* Controller, AOutlierPlayerState* State)
	{
		Controller->PlayerState = State;
	}
	static bool Purchase(AFirstPersonPlayerController* Controller, AActor* Owner, FName Row, UOutlierUpgradeSetData* Data)
	{
		return Controller->TryActivateUpgradeNodeForRequest(Owner, Row, Data);
	}
	static void ReceiveConvenienceState(AFirstPersonPlayerController* Controller)
	{
		Controller->OnRep_DeveloperConvenienceState();
	}
	static void DeliverResult(AFirstPersonPlayerController* Controller, AActor* Owner, uint32 Id, bool bSucceeded)
	{
		Controller->ClientUpgradePurchaseResult_Implementation(Id, Owner, TEXT("Node"), bSucceeded);
	}
	static void Submit(UUpgradeNodeWidget* Node, AFirstPersonPlayerController* Controller)
	{
		Node->UpgradeController = Controller;
		Node->HoldProgress = 1.0f;
		Node->RequestUpgrade();
	}

	static void SetStatusTextures(UUpgradeDescWidget* Desc, UImage* Image, const TArray<UTexture2D*>& Textures)
	{
		Desc->StatusImage = Image;
		Desc->AvailableTexture = Textures[0];
		Desc->InsufficientDisabledTexture = Textures[1];
		Desc->PrerequisiteDisabledTexture = Textures[2];
		Desc->PurchasedDisabledTexture = Textures[3];
	}

	static void SetPreviewImage(UUpgradeDescWidget* Desc)
	{
		if (!Desc->MediaImage) Desc->MediaImage = NewObject<UImage>(Desc);
	}
	static void HoverDescription(UUpgradeNodeWidget* Node) { Node->HandleHovered(); }
	static bool HoverDescriptionVisible(UUpgradeNodeWidget* Node) { return Node->bHoverDescVisible; }
	static UFileMediaSource* PreviewSource(UUpgradeDescWidget* Desc) { return Desc->CurrentPreviewMedia.Get(); }
	static UMediaPlayer* PreviewPlayer(UUpgradeDescWidget* Desc) { return Desc->PreviewPlayer; }
	static UImage* PreviewImage(UUpgradeDescWidget* Desc) { return Desc->MediaImage; }
	static bool DescriptionOpen(UUpgradeDescWidget* Desc) { return Desc->bDescriptionOpen; }
	static void SeedPreviewSession(UUpgradeDescWidget* Desc)
	{
		// 디코더와 파일 없이 열기 결과와 상태 갱신에 따른 표시/정리 계약을 검증한다.
		Desc->SetVisibility(ESlateVisibility::Visible);
		Desc->bDescriptionOpen = true;
		Desc->bPreviewOpening = true;
		Desc->PreviewPlayer = NewObject<UMediaPlayer>(Desc);
		Desc->PreviewTexture = NewObject<UMediaTexture>(Desc);
		Desc->MediaImage->SetBrushResourceObject(Desc->PreviewTexture);
		Desc->MediaImage->SetVisibility(ESlateVisibility::HitTestInvisible);
	}
	static void PreviewFailed(UUpgradeDescWidget* Desc, UMediaPlayer* Player)
	{
		Desc->HandlePreviewMediaEvent(Player, EMediaEvent::MediaOpenFailed);
	}
	static void BindPreviewVisibility(UUpgradeDescWidget* Desc) { Desc->BindPreviewVisibility(); }
	static void DestructDescription(UUpgradeDescWidget* Desc) { Desc->NativeDestruct(); }
	static void AddPopupRetainer(UUpgradeDescWidget* Desc) { Desc->PopupRetainer = NewObject<UPopupRetainerBox>(Desc); }
	static void RemovePopupRetainer(UUpgradeDescWidget* Desc) { Desc->PopupRetainer = nullptr; }
	static void FinishPopupClose(UUpgradeDescWidget* Desc) { Desc->HandlePopupClosed(); }
};

namespace UpgradeNodeInteractionTests
{
	struct FTestWorld
	{
		UWorld* World = nullptr;

		FTestWorld()
		{
			const FName Name = MakeUniqueObjectName(GetTransientPackage(), UWorld::StaticClass(), TEXT("UpgradeHoldTestWorld"));
			World = UWorld::CreateWorld(EWorldType::Game, false, Name, GetTransientPackage());
			if (World && GEngine)
			{
				World->AddToRoot();
				GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
			}
		}

		~FTestWorld()
		{
			if (World)
			{
				World->DestroyWorld(false);
				if (GEngine) GEngine->DestroyWorldContext(World);
				World->RemoveFromRoot();
			}
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeHoldTimingTest, "Outlier.UI.Upgrade.Hold.Timing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeHoldTimingTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	Access::Begin(Node);
	TestFalse(TEXT("A short press cannot complete"), Access::Advance(Node, 0.25f));
	TestEqual(TEXT("Progress follows the hold duration"), Node->GetHoldProgress(), 0.25f);
	TestFalse(TEXT("Three quarters remains incomplete"), Access::Advance(Node, 0.5f));
	TestTrue(TEXT("Exactly one second completes"), Access::Advance(Node, 0.25f));
	TestEqual(TEXT("Completion reaches one"), Node->GetHoldProgress(), 1.0f);
	TestFalse(TEXT("Continued input cannot complete twice"), Access::Advance(Node, 2.0f));
	TestFalse(TEXT("Holding ends at completion"), Node->IsHoldingUpgrade());
	Node->ResetUpgradeInteraction();
	Node->HoldDuration = 2.0f;
	Access::Begin(Node);
	TestFalse(TEXT("A custom duration is respected"), Access::Advance(Node, 1.0f));
	TestEqual(TEXT("One second of a two second hold is half"), Node->GetHoldProgress(), 0.5f);
	Node->ResetUpgradeInteraction();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeHoldCancellationTest, "Outlier.UI.Upgrade.Hold.Cancellation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeHoldCancellationTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::Release(Node);
	TestEqual(TEXT("Release clears progress immediately"), Node->GetHoldProgress(), 0.0f);
	TestFalse(TEXT("Release prevents a later completion"), Access::Advance(Node, 1.0f));
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::Leave(Node);
	TestEqual(TEXT("Leaving clears progress immediately"), Node->GetHoldProgress(), 0.0f);
	TestFalse(TEXT("Reentry alone cannot resume"), Access::Advance(Node, 1.0f));
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::Deactivate(Node);
	TestEqual(TEXT("App deactivation clears progress"), Node->GetHoldProgress(), 0.0f);
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::Hide(Node);
	TestEqual(TEXT("Hidden widgets cannot finish holding"), Node->GetHoldProgress(), 0.0f);
	Node->SetVisibility(ESlateVisibility::Visible);
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::Destruct(Node);
	TestFalse(TEXT("Destruction stops holding"), Node->IsHoldingUpgrade());
	TestEqual(TEXT("Reconstruction cannot inherit progress"), Node->GetHoldProgress(), 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeHoldEligibilityTest, "Outlier.UI.Upgrade.Hold.Eligibility",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeHoldEligibilityTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	TestTrue(TEXT("An affordable unlocked node is eligible"), Access::CanBegin(Node));
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, false);
	TestFalse(TEXT("Losing affordability cancels holding"), Node->IsHoldingUpgrade());
	TestEqual(TEXT("Losing affordability clears progress"), Node->GetHoldProgress(), 0.0f);
	TestFalse(TEXT("An unaffordable node is ineligible"), Access::CanBegin(Node));
	Node->SetNodeState(EOutlierUpgradeNodeState::Locked, true);
	TestFalse(TEXT("A locked node is ineligible even with enough currency"), Access::CanBegin(Node));
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestFalse(TEXT("An activated node is ineligible"), Access::CanBegin(Node));
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Node->bAlwaysShowUnlockedIcon = true;
	TestFalse(TEXT("A display-only node is ineligible"), Access::CanBegin(Node));
	Node->bAlwaysShowUnlockedIcon = false;
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::ReplaceContext(Node);
	TestEqual(TEXT("Replacing data on the same component clears progress"), Node->GetHoldProgress(), 0.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Node->InjectNodeData(TEXT("Other"), FOutlierUpgradeNodeRow());
	TestEqual(TEXT("Changing node identity clears old progress"), Node->GetHoldProgress(), 0.0f);
	Node->SetUpgradeComponent(nullptr);
	TestFalse(TEXT("A missing component is ineligible"), Access::CanBegin(Node));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradePurchaseResponseOrderTest, "Outlier.UI.Upgrade.Purchase.ResponseOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradePurchaseResponseOrderTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UpgradeNodeInteractionTests::FTestWorld Context;
	if (!TestNotNull(TEXT("Response test world exists"), Context.World)) return false;
	AActor* Owner = Context.World->SpawnActor<AActor>();
	AActor* OtherOwner = Context.World->SpawnActor<AActor>();
	if (!TestNotNull(TEXT("Request owner exists"), Owner) || !TestNotNull(TEXT("Other owner exists"), OtherOwner)) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	Access::Pending(Node, Owner, 1);
	Access::Result(Node, Owner, 2, false);
	Access::Result(Node, OtherOwner, 1, false);
	Access::Result(Node, Owner, 1, false, TEXT("Other"));
	TestTrue(TEXT("Unrelated responses leave the current request pending"), Node->IsUpgradeRequestPending());
	Access::Result(Node, Owner, 1, true);
	TestTrue(TEXT("Success response waits for replicated activation"), Node->IsUpgradeRequestPending());
	TestTrue(TEXT("Success response cannot predict activation"), Node->GetNodeState() == EOutlierUpgradeNodeState::Unlocked);
	Access::Release(Node);
	Access::Leave(Node);
	TestEqual(TEXT("Release after submission preserves pending progress"), Node->GetHoldProgress(), 1.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestFalse(TEXT("Replicated activation completes the request"), Node->IsUpgradeRequestPending());
	TestEqual(TEXT("Activated state no longer needs temporary fill"), Node->GetHoldProgress(), 0.0f);
	Access::Result(Node, Owner, 1, false);
	TestTrue(TEXT("Late rejection cannot undo activation"), Node->GetNodeState() == EOutlierUpgradeNodeState::Activated);

	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Access::Pending(Node, Owner, 3);
	Access::Result(Node, Owner, 3, false);
	TestFalse(TEXT("Matching rejection clears pending state"), Node->IsUpgradeRequestPending());
	TestEqual(TEXT("Rejection clears progress"), Node->GetHoldProgress(), 0.0f);
	TestTrue(TEXT("Rejection permits a new hold"), Access::CanBegin(Node));
	Access::Pending(Node, Owner, 4);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	Access::Result(Node, Owner, 4, true);
	TestFalse(TEXT("Replication before response also completes once"), Node->IsUpgradeRequestPending());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradePurchaseTimeoutTest, "Outlier.UI.Upgrade.Purchase.Timeout",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradePurchaseTimeoutTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UpgradeNodeInteractionTests::FTestWorld Context;
	if (!TestNotNull(TEXT("Timeout test world exists"), Context.World)) return false;
	AActor* Owner = Context.World->SpawnActor<AActor>();
	if (!TestNotNull(TEXT("Request owner exists"), Owner)) return false;
	AFirstPersonPlayerController* Controller = Context.World->SpawnActor<AFirstPersonPlayerController>();
	if (!TestNotNull(TEXT("Request controller exists"), Controller)) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	Access::SetController(Node, Controller);
	Access::Pending(Node, Owner, 10);
	Access::Timeout(Node, 104.99);
	TestTrue(TEXT("Request remains pending before its deadline"), Node->IsUpgradeRequestPending());
	Access::Timeout(Node, 105.0);
	TestFalse(TEXT("Deadline clears local pending state"), Node->IsUpgradeRequestPending());
	Access::Pending(Node, Owner, 11);
	Access::Result(Node, Owner, 10, false);
	TestTrue(TEXT("An expired request cannot cancel a new request"), Node->IsUpgradeRequestPending());
	Node->ResetUpgradeInteraction();
	Access::Result(Node, Owner, 11, true);
	TestFalse(TEXT("Closing the screen invalidates the old request"), Node->IsUpgradeRequestPending());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradePurchaseAuthorityTest, "Outlier.UI.Upgrade.Purchase.Authority",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradePurchaseAuthorityTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UpgradeNodeInteractionTests::FTestWorld Context;
	if (!TestNotNull(TEXT("Purchase test world exists"), Context.World)) return false;
	// Actor RPC는 ProcessEvent를 거친다. 월드의 Actor 초기화가 빠지면 서버/응답 함수가 실행되지 않는다.
	// BeginPlay 없이 RPC 실행 조건만 준비해, 실제 위젯 요청부터 서버 비용 차감과 응답까지 검증한다.
	Context.World->InitializeActorsForPlay(FURL());
	if (!TestTrue(TEXT("The test world can dispatch actor RPCs"), Context.World->AreActorsInitialized())) return false;
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AFirstPersonPlayerController* Controller = Context.World->SpawnActor<AFirstPersonPlayerController>();
	AOutlierPlayerState* State = Context.World->SpawnActor<AOutlierPlayerState>();
	APartnerCharacter* Partner = Context.World->SpawnActor<APartnerCharacter>(
		FVector::ZeroVector, FRotator::ZeroRotator, SpawnParameters);
	if (!TestNotNull(TEXT("Controller exists"), Controller) || !TestNotNull(TEXT("PlayerState exists"), State)
		|| !TestNotNull(TEXT("Partner exists"), Partner)) return false;
	Access::SetPlayerState(Controller, State);
	State->SetPairId(1);
	State->SetPlayerRole(EOutlierPlayerRole::Partner);
	State->SetPartnerCharacter(Partner);
	Partner->SetPlayerState(State);
	TestTrue(TEXT("Test currency is granted"), State->AddNode(3));

	UDataTable* Table = NewObject<UDataTable>();
	Table->RowStruct = FOutlierUpgradeNodeRow::StaticStruct();
	FOutlierUpgradeNodeRow Row;
	Row.Role = EOutlierUpgradeRole::Partner;
	Row.Cost = 2;
	Table->AddRow(TEXT("Node"), Row);
	Row.Cost = 5;
	Table->AddRow(TEXT("Expensive"), Row);
	Row.Cost = 0;
	Row.ParentId = TEXT("Expensive");
	Table->AddRow(TEXT("Locked"), Row);
	UOutlierUpgradeSetData* Data = NewObject<UOutlierUpgradeSetData>();
	Data->UpgradeRole = EOutlierUpgradeRole::Partner;
	Data->UpgradeDataTable = Table;
	UOutlierUpgradeComponent* Component = Partner->GetUpgradeComponent();
	if (!TestNotNull(TEXT("Partner upgrade component exists"), Component)) return false;
	Component->SetUpgradeSetData(Data);

	UOutlierUpgradeSetData* OtherData = NewObject<UOutlierUpgradeSetData>();
	OtherData->UpgradeRole = EOutlierUpgradeRole::Partner;
	OtherData->UpgradeDataTable = Table;
	TestFalse(TEXT("A different data asset cannot replace the server context"), Access::Purchase(Controller, Partner, TEXT("Node"), OtherData));
	OtherData->UpgradeRole = EOutlierUpgradeRole::Shooter;
	TestFalse(TEXT("A different role is rejected"), Access::Purchase(Controller, Partner, TEXT("Node"), OtherData));
	AActor* OtherOwner = Context.World->SpawnActor<AActor>();
	TestFalse(TEXT("A different owner is rejected"), Access::Purchase(Controller, OtherOwner, TEXT("Node"), Data));
	TestFalse(TEXT("An unknown row is rejected"), Access::Purchase(Controller, Partner, TEXT("Missing"), Data));
	// [Upgrade]의 대괄호가 정규식으로 해석되지 않도록 실제 로그 문자열 그대로 비교한다.
	AddExpectedErrorPlain(TEXT("[Upgrade] Activate failed: insufficient node"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("The server rejects insufficient currency"), Access::Purchase(Controller, Partner, TEXT("Expensive"), Data));
	AddExpectedErrorPlain(TEXT("[Upgrade] Activate failed: locked"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("The server rejects a missing prerequisite"), Access::Purchase(Controller, Partner, TEXT("Locked"), Data));
	TestEqual(TEXT("Rejected requests do not spend currency"), State->GetNodeCount(), 3);

	UUpgradeNodeWidget* Node = NewObject<UUpgradeNodeWidget>();
	Node->NodeRowName = TEXT("Node");
	Node->SetUpgradePlayerState(State);
	Node->SetUpgradeComponent(Component);
	Access::Begin(Node);
	TestFalse(TEXT("Half a hold does not finish"), Access::Advance(Node, 0.5f));
	TestEqual(TEXT("An incomplete hold does not spend currency"), State->GetNodeCount(), 3);
	TestFalse(TEXT("An incomplete hold does not activate"), Component->IsNodeActivated(TEXT("Node")));
	TestTrue(TEXT("The full hold finishes once"), Access::Advance(Node, 0.5f));

	int32 ResponseCount = 0;
	bool bResponseSucceeded = false;
	uint32 ResponseId = 0;
	const FDelegateHandle ResponseHandle = Controller->OnUpgradePurchaseResult.AddLambda(
		[&](uint32 Id, AActor* Owner, FName Name, bool bSucceeded)
		{
			++ResponseCount;
			ResponseId = Id;
			bResponseSucceeded = bSucceeded;
		});
	// 실제 위젯 전송 경로를 사용해 Listen 호스트처럼 상태 변경이 응답보다 먼저 일어나는 경우를 검증한다.
	Access::Submit(Node, Controller);
	TestEqual(TEXT("One completed hold receives one response"), ResponseCount, 1);
	TestTrue(TEXT("The response has a request identity"), ResponseId != 0);
	TestTrue(TEXT("The server accepts the valid purchase"), bResponseSucceeded);
	TestEqual(TEXT("The server spends the cost once"), State->GetNodeCount(), 1);
	TestTrue(TEXT("Authoritative activation reaches the widget"), Node->GetNodeState() == EOutlierUpgradeNodeState::Activated);
	TestFalse(TEXT("Synchronous activation does not leave a pending request"), Node->IsUpgradeRequestPending());
	TestFalse(TEXT("The held input cannot complete again"), Access::Advance(Node, 1.0f));
	AddExpectedErrorPlain(TEXT("[Upgrade] Activate failed: already activated"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("The server also rejects a duplicate purchase"), Access::Purchase(Controller, Partner, TEXT("Node"), Data));
	TestEqual(TEXT("A duplicate request cannot spend the cost twice"), State->GetNodeCount(), 1);
	Access::DeliverResult(Controller, Partner, ResponseId, false);
	TestTrue(TEXT("A late response cannot undo activation"), Node->GetNodeState() == EOutlierUpgradeNodeState::Activated);
	Controller->OnUpgradePurchaseResult.Remove(ResponseHandle);
	Node->ResetUpgradeInteraction();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDeveloperConvenienceCurrencyTest, "Outlier.UI.DeveloperConvenience.Currency",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDeveloperConvenienceCurrencyTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UpgradeNodeInteractionTests::FTestWorld Context;
	UWorld* World = Context.World;
	if (!TestNotNull(TEXT("Currency fixture world"), World))
	{
		return false;
	}
	World->InitializeActorsForPlay(FURL());
	UClass* ModeClass = LoadClass<AOutlierGameMode>(nullptr, TEXT("/Game/Blueprints/Outlier/BP_OutlierGM.BP_OutlierGM_C"));
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!TestNotNull(TEXT("Project GameMode class"), ModeClass) || !TestNotNull(TEXT("Concrete Shooter class"), ShooterClass))
	{
		return false;
	}
	auto* Mode = World->SpawnActor<AOutlierGameMode>(ModeClass);
	auto* Shooter = World->SpawnActor<AShooterCharacter>(ShooterClass);
	auto* Partner = World->SpawnActor<APartnerCharacter>();
	auto* ShooterPC = World->SpawnActor<AFirstPersonPlayerController>();
	auto* PartnerPC = World->SpawnActor<AFirstPersonPlayerController>();
	if (!Mode || !Shooter || !Partner || !ShooterPC || !PartnerPC)
	{
		AddError(TEXT("Currency fixture actors must spawn"));
		return false;
	}
	auto* AuthorityMode = FindFProperty<FObjectPropertyBase>(UWorld::StaticClass(), TEXT("AuthorityGameMode"));
	if (!TestNotNull(TEXT("Authority GameMode property"), AuthorityMode))
	{
		return false;
	}
	AuthorityMode->SetObjectPropertyValue_InContainer(World, Mode);
	const auto MakeState = [World](AFirstPersonPlayerController* PC, EOutlierPlayerRole Role)
	{
		auto* State = World->SpawnActor<AOutlierPlayerState>();
		State->SetOwner(PC);
		State->SetPairId(7);
		State->SetPlayerRole(Role);
		PC->PlayerState = State;
		return State;
	};
	auto* ShooterState = MakeState(ShooterPC, EOutlierPlayerRole::Shooter);
	auto* PartnerState = MakeState(PartnerPC, EOutlierPlayerRole::Partner);
	for (auto* State : { ShooterState, PartnerState })
	{
		State->SetShooterCharacter(Shooter);
		State->SetPartnerCharacter(Partner);
	}
	Shooter->SetPlayerState(ShooterState);
	Partner->SetPlayerState(PartnerState);
	Mode->RefreshDeveloperConveniencePair(ShooterState, PartnerState);
	const auto MakeData = [](EOutlierUpgradeRole Role)
	{
		auto* Table = NewObject<UDataTable>();
		Table->RowStruct = FOutlierUpgradeNodeRow::StaticStruct();
		FOutlierUpgradeNodeRow Row;
		Row.Role = Role;
		Row.Cost = 5;
		Table->AddRow(TEXT("Free"), Row);
		Table->AddRow(TEXT("Next"), Row);
		Row.ParentId = TEXT("MissingParent");
		Table->AddRow(TEXT("Locked"), Row);
		auto* Data = NewObject<UOutlierUpgradeSetData>();
		Data->UpgradeRole = Role;
		Data->UpgradeDataTable = Table;
		return Data;
	};
	auto* ShooterData = MakeData(EOutlierUpgradeRole::Shooter);
	auto* PartnerData = MakeData(EOutlierUpgradeRole::Partner);
	auto* ShooterUpgrade = Shooter->GetUpgradeComponent();
	auto* PartnerUpgrade = Partner->GetUpgradeComponent();
	ShooterUpgrade->SetUpgradeSetData(ShooterData);
	PartnerUpgrade->SetUpgradeSetData(PartnerData);
	auto* ShooterNode = NewObject<UUpgradeNodeWidget>();
	auto* PartnerNode = NewObject<UUpgradeNodeWidget>();
	ShooterNode->NodeRowName = TEXT("Next");
	PartnerNode->NodeRowName = TEXT("Next");
	ShooterNode->SetUpgradePlayerState(ShooterState);
	PartnerNode->SetUpgradePlayerState(PartnerState);
	ShooterNode->SetUpgradeComponent(ShooterUpgrade);
	PartnerNode->SetUpgradeComponent(PartnerUpgrade);
	const auto PublishOptions = [&]()
	{
		Mode->PublishDeveloperConvenienceState();
		// 이 월드에는 NetDriver/LocalPlayer가 없으므로 원격 수신의 OnRep 경계를 직접 실행한다.
		Access::ReceiveConvenienceState(ShooterPC);
		Access::ReceiveConvenienceState(PartnerPC);
	};
	TestFalse(TEXT("Default policy rejects unaffordable UI"), ShooterNode->CanAfford());
	AddExpectedErrorPlain(TEXT("[Upgrade] Activate failed: insufficient node"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("Default server policy rejects zero balance"), Access::Purchase(ShooterPC, Shooter, TEXT("Free"), ShooterData));

	Mode->DeveloperConvenienceState.Options.bConsumeCurrency = false;
	PublishOptions();
	// 수신 알림으로 두 노드가 갱신되며 원본 비용은 무료 모드에서도 그대로 보존한다.
	TestTrue(TEXT("Shooter UI refreshes without balance changes"), ShooterNode->CanAfford());
	TestTrue(TEXT("Partner UI refreshes without balance changes"), PartnerNode->CanAfford());
	TestTrue(TEXT("Component eligibility shares free policy"), ShooterUpgrade->CanActivateNode(TEXT("Free")));
	FOutlierUpgradeNodeViewData View;
	ShooterUpgrade->GetNodeViewData(TEXT("Free"), View);
	TestTrue(TEXT("Component view shares free policy"), View.bCanAfford);
	TestEqual(TEXT("Original cost is preserved"), View.NodeRow.Cost, 5);
	TestTrue(TEXT("Shooter purchases with zero currency"), Access::Purchase(ShooterPC, Shooter, TEXT("Free"), ShooterData));
	TestEqual(TEXT("Free purchase does not change currency"), ShooterState->GetNodeCount(), 0);
	AddExpectedErrorPlain(TEXT("[Upgrade] Activate failed: already activated"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("Free mode rejects duplicate purchases"), Access::Purchase(ShooterPC, Shooter, TEXT("Free"), ShooterData));
	AddExpectedErrorPlain(TEXT("[Upgrade] Activate failed: locked"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("Free mode retains prerequisites"), Access::Purchase(ShooterPC, Shooter, TEXT("Locked"), ShooterData));
	TestFalse(TEXT("Free mode retains owner restrictions"), Access::Purchase(ShooterPC, Partner, TEXT("Next"), PartnerData));
	TestFalse(TEXT("Free mode retains role restrictions"), Access::Purchase(PartnerPC, Partner, TEXT("Next"), ShooterData));
	Partner->SetPlayerState(nullptr);
	TestNull(TEXT("Original Partner body has no controller during possession"), Partner->GetController());
	TestTrue(TEXT("Explicit PlayerState keeps original Partner purchase free"), Access::Purchase(PartnerPC, Partner, TEXT("Free"), PartnerData));
	TestEqual(TEXT("Partner free purchase keeps balance"), PartnerState->GetNodeCount(), 0);

	// Actor 역할만 바꿔 GameMode가 없는 원격 표시 경로도 실제 복제 스냅샷으로 검증한다.
	Partner->SetRole(ROLE_SimulatedProxy);
	TestFalse(TEXT("Client uses the owning PlayerState snapshot"), PartnerUpgrade->ShouldConsumeNodeCost(PartnerState));
	FDeveloperConvenienceSnapshot InvalidSnapshot = PartnerPC->GetDeveloperConvenienceState();
	InvalidSnapshot.PairId = 99;
	PartnerPC->SetDeveloperConvenienceStateFromServer(InvalidSnapshot);
	TestTrue(TEXT("Mismatched client snapshot falls back to normal cost"), PartnerUpgrade->ShouldConsumeNodeCost(PartnerState));
	Partner->SetRole(ROLE_Authority);
	PublishOptions();
	Access::Begin(ShooterNode);
	Mode->DeveloperConvenienceState.Options.bConsumeCurrency = true;
	PublishOptions();
	TestFalse(TEXT("ON restores unaffordable UI"), ShooterNode->CanAfford());
	TestFalse(TEXT("ON cancels a now unaffordable hold"), ShooterNode->IsHoldingUpgrade());
	TestFalse(TEXT("ON updates the injected Partner context"), PartnerNode->CanAfford());
	TestTrue(TEXT("Previously purchased free upgrade remains"), ShooterState->GetActivatedUpgradeNodeIds(EOutlierUpgradeRole::Shooter).Contains(TEXT("Free")));
	TestEqual(TEXT("ON does not charge retroactively"), ShooterState->GetNodeCount(), 0);
	ShooterState->AddNode(7);
	TestTrue(TEXT("ON permits a funded purchase"), Access::Purchase(ShooterPC, Shooter, TEXT("Next"), ShooterData));
	TestEqual(TEXT("ON charges the original cost"), ShooterState->GetNodeCount(), 2);

	Mode->DeveloperConvenienceState.Options.bConsumeCurrency = false;
	Mode->DeveloperConvenienceState.SessionId = FGuid::NewGuid();
	Mode->InvalidateDeveloperConvenienceSession();
	TestFalse(TEXT("Closing menu preserves free policy"), PartnerUpgrade->ShouldConsumeNodeCost(PartnerState));
	--Mode->DeveloperConvenienceState.GameplayGeneration;
	Mode->RefreshDeveloperConveniencePair(ShooterState, PartnerState);
	TestFalse(TEXT("Same-pair generation refresh preserves free policy"), PartnerUpgrade->ShouldConsumeNodeCost(PartnerState));
	auto* ReplacementPartner = World->SpawnActor<APartnerCharacter>();
	PartnerState->SetPartnerCharacter(ReplacementPartner);
	ReplacementPartner->GetUpgradeComponent()->SetUpgradeSetData(PartnerData);
	TestFalse(TEXT("Replacement Pawn reads the preserved policy"), ReplacementPartner->GetUpgradeComponent()->ShouldConsumeNodeCost(PartnerState));
	Mode->ResetDeveloperConvenienceState();
	TestTrue(TEXT("Match reset restores normal costs"), PartnerUpgrade->ShouldConsumeNodeCost(PartnerState));
	// 표시 값을 임시 주입해 이전 컨텍스트의 알림이 더 이상 위젯을 갱신하지 않는지 확인한다.
	ShooterNode->SetUpgradePlayerState(PartnerState);
	View.RowName = TEXT("Next");
	View.State = EOutlierUpgradeNodeState::Unlocked;
	View.bCanAfford = true;
	ShooterNode->InjectViewData(View);
	ShooterPC->OnDeveloperConvenienceStateChanged.Broadcast(ShooterPC->GetDeveloperConvenienceState());
	TestTrue(TEXT("Previous context no longer refreshes the widget"), ShooterNode->CanAfford());
	PartnerPC->OnDeveloperConvenienceStateChanged.Broadcast(PartnerPC->GetDeveloperConvenienceState());
	TestFalse(TEXT("New context refreshes the widget"), ShooterNode->CanAfford());
	Access::Destruct(ShooterNode);
	View.bCanAfford = true;
	ShooterNode->InjectViewData(View);
	PartnerPC->OnDeveloperConvenienceStateChanged.Broadcast(PartnerPC->GetDeveloperConvenienceState());
	TestTrue(TEXT("Destructed widget no longer receives convenience changes"), ShooterNode->CanAfford());
	auto* ConsumeProperty = FindFProperty<FBoolProperty>(UOutlierUpgradeComponent::StaticClass(), TEXT("bConsumeNodeCost"));
	if (TestNotNull(TEXT("Existing local cost setting"), ConsumeProperty))
	{
		ConsumeProperty->SetPropertyValue_InContainer(PartnerUpgrade, false);
		TestFalse(TEXT("Existing free component setting remains supported"), PartnerUpgrade->ShouldConsumeNodeCost(PartnerState));
	}
	ShooterNode->ResetUpgradeInteraction();
	PartnerNode->ResetUpgradeInteraction();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeDescStatusImageTest, "Outlier.UI.Upgrade.Description.StatusImage",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeDescStatusImageTest::RunTest(const FString& Parameters)
{
	// 추상 설명창의 실제 BP 클래스를 사용하되, 이미지 선택은 임시 텍스처로 독립적으로 검증한다.
	UClass* DescClass = LoadClass<UUpgradeDescWidget>(nullptr,
		TEXT("/Game/Blueprints/Widget/FirstPerson/Upgrade/WBP_UpgradeRegularDesc.WBP_UpgradeRegularDesc_C"));
	if (!TestNotNull(TEXT("Regular description BP exists"), DescClass)) return false;
	UUpgradeDescWidget* Desc = NewObject<UUpgradeDescWidget>(GetTransientPackage(), DescClass);
	UImage* Image = NewObject<UImage>(Desc);
	TArray<UTexture2D*> Textures;
	for (int32 Index = 0; Index < 4; ++Index) Textures.Add(NewObject<UTexture2D>());
	FUpgradeNodeInteractionTestAccess::SetStatusTextures(Desc, Image, Textures);
	const FOutlierUpgradeNodeRow Row;
	Desc->UpdateNodeData(TEXT("Node"), Row, EOutlierUpgradeNodeState::Unlocked, 1, true);
	TestTrue(TEXT("Purchasable nodes use the new default image"), Image->GetBrush().GetResourceObject() == Textures[0]);
	Desc->UpdateNodeData(TEXT("Node"), Row, EOutlierUpgradeNodeState::Unlocked, 0, false);
	TestTrue(TEXT("Insufficient currency uses its existing image"), Image->GetBrush().GetResourceObject() == Textures[1]);
	Desc->UpdateNodeData(TEXT("Node"), Row, EOutlierUpgradeNodeState::Locked, 1, true);
	TestTrue(TEXT("Locked nodes use the prerequisite image"), Image->GetBrush().GetResourceObject() == Textures[2]);
	Desc->UpdateNodeData(TEXT("Node"), Row, EOutlierUpgradeNodeState::Activated, 0, false);
	TestTrue(TEXT("Activation takes priority over affordability"), Image->GetBrush().GetResourceObject() == Textures[3]);
	TestTrue(TEXT("Status images cannot intercept node input"), Image->GetVisibility() == ESlateVisibility::HitTestInvisible);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeFillIndependenceTest, "Outlier.UI.Upgrade.Fill.IndependentMaterials",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeFillIndependenceTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_UI_NodeFill.M_UI_NodeFill"));
	if (!TestNotNull(TEXT("Node fill material exists"), Material)) return false;
	// 같은 MID를 설정해도 각각 복제되어야 한다. 공용 원본의 진행도는 변경하지 않는다.
	UMaterialInstanceDynamic* SharedMaterial = UMaterialInstanceDynamic::Create(Material, GetTransientPackage());
	SharedMaterial->SetScalarParameterValue(TEXT("Progress"), 0.9f);
	UUpgradeNodeWidget* First = Access::MakeNode();
	UUpgradeNodeWidget* Second = Access::MakeNode();
	First->UnlockedColor = FLinearColor(0.2f, 0.3f, 0.4f);
	First->ActivatedColor = FLinearColor(0.7f, 0.8f, 0.9f);
	First->NodeFillTexture = NewObject<UTexture2D>();
	Second->NodeFillTexture = NewObject<UTexture2D>();
	Access::ConfigureAppearance(First, nullptr);
	Access::ConfigureAppearance(Second, nullptr);
	Access::ConfigureFill(First, SharedMaterial);
	Access::ConfigureFill(Second, SharedMaterial);
	UMaterialInstanceDynamic* FirstMID = Access::FillMaterial(First);
	UMaterialInstanceDynamic* SecondMID = Access::FillMaterial(Second);
	if (!TestNotNull(TEXT("First node owns a MID"), FirstMID)
		|| !TestNotNull(TEXT("Second node owns a MID"), SecondMID)) return false;
	TestTrue(TEXT("Nodes never share their fill MID"), FirstMID != SecondMID && FirstMID != SharedMaterial && SecondMID != SharedMaterial);
	TestTrue(TEXT("Layers also own separate MIDs"), FirstMID != Access::FrameMID(First)
		&& FirstMID != Access::IconMID(First) && Access::FrameMID(First) != Access::IconMID(First));
	Access::Begin(First);
	Access::Advance(First, 0.4f);
	float Progress = -1.0f;
	TestTrue(TEXT("Fill material exposes Progress"), FirstMID->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Progress")), Progress));
	TestTrue(TEXT("First node fills from the configured visual start"), FMath::IsNearlyEqual(Progress, 0.52f));
	SecondMID->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Progress")), Progress);
	TestEqual(TEXT("The other node stays empty"), Progress, 0.0f);
	SharedMaterial->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Progress")), Progress);
	TestEqual(TEXT("The shared source is untouched"), Progress, 0.9f);
	UTexture* Mask = nullptr;
	TestTrue(TEXT("Fill material exposes NodeTexture"), FirstMID->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("NodeTexture")), Mask));
	TestTrue(TEXT("Each node uses its own mask"), Mask == First->NodeFillTexture.Get());
	SecondMID->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("NodeTexture")), Mask);
	TestTrue(TEXT("The second mask is independent"), Mask == Second->NodeFillTexture.Get());
	FLinearColor Color;
	TestTrue(TEXT("State material exposes UnlockedColor"), FirstMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color));
	TestEqual(TEXT("Base color follows the node"), Color, First->UnlockedColor);
	TestTrue(TEXT("State material exposes ActivatedColor"), FirstMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("ActivatedColor")), Color));
	TestEqual(TEXT("Activated color follows the node"), Color, First->ActivatedColor);
	TestTrue(TEXT("The frame uses the same progress"), FMath::IsNearlyEqual(Access::MaterialProgress(Access::FrameMID(First)), 0.52f));
	TestTrue(TEXT("The icon uses the same progress"), FMath::IsNearlyEqual(Access::MaterialProgress(Access::IconMID(First)), 0.52f));
	Access::IconMID(First)->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("NodeTexture")), Mask);
	TestTrue(TEXT("The icon keeps its own image instead of the background mask"), Mask == First->NodeIconTextureOverride.Get());
	Access::FrameMID(First)->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("NodeTexture")), Mask);
	TestTrue(TEXT("The frame also keeps its own image"), Mask == First->NodeIconTextureOverride.Get());
	Access::RefreshAppearance(First);
	TestTrue(TEXT("State refresh reuses the existing MID"), Access::FillMaterial(First) == FirstMID);
	Access::RefreshAppearance(Second);
	TestTrue(TEXT("The second node also reuses its MID"), Access::FillMaterial(Second) == SecondMID);
	Access::Release(First);
	FirstMID->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("Progress")), Progress);
	TestEqual(TEXT("Cancellation resets the material immediately"), Progress, 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeFillStateTest, "Outlier.UI.Upgrade.Fill.StateTransitions",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeFillStateTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_UI_NodeFill.M_UI_NodeFill"));
	if (!TestNotNull(TEXT("Node fill material exists"), Material)) return false;
	UpgradeNodeInteractionTests::FTestWorld Context;
	if (!TestNotNull(TEXT("Fill test world exists"), Context.World)) return false;
	AActor* Owner = Context.World->SpawnActor<AActor>();
	if (!TestNotNull(TEXT("Request owner exists"), Owner)) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	Access::ConfigureAppearance(Node, nullptr);
	UImage* Fill = Access::ConfigureFill(Node, Material);
	const TSharedRef<SWidget> FillSlate = Fill->TakeWidget();
	Access::RefreshAppearance(Node);
	UMaterialInstanceDynamic* FillMID = Access::FillMaterial(Node);
	if (!TestNotNull(TEXT("Background has a state material"), FillMID)) return false;
	TestEqual(TEXT("Idle starts at the base state"), Access::MaterialProgress(FillMID), 0.0f);
	TestTrue(TEXT("The base image stays visible and cannot intercept input"), Fill->GetVisibility() == ESlateVisibility::HitTestInvisible);
	TestTrue(TEXT("The old separate fill overlay is hidden"), Access::OldFillImage(Node)->GetVisibility() == ESlateVisibility::Hidden);
	FLinearColor Color;
	FillMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("ActivatedColor")), Color);
	TestEqual(TEXT("Zero progress has no activated boundary pixel"), Color, Node->UnlockedColor);
	Access::Begin(Node);
	Access::Advance(Node, 0.0f);
	TestEqual(TEXT("A new hold displays the default twenty percent"), Access::MaterialProgress(FillMID), 0.2f);
	TestEqual(TEXT("The actual purchase hold still begins at zero"), Node->GetHoldProgress(), 0.0f);
	Access::Advance(Node, 0.5f);
	TestTrue(TEXT("Partial hold transitions the existing image"), FMath::IsNearlyEqual(Access::MaterialProgress(FillMID), 0.6f));
	TestEqual(TEXT("The purchase timer stays at half"), Node->GetHoldProgress(), 0.5f);
	Access::Leave(Node);
	TestEqual(TEXT("Leaving immediately restores base progress"), Access::MaterialProgress(FillMID), 0.0f);
	Access::Pending(Node, Owner, 1);
	Access::Release(Node);
	Access::Result(Node, Owner, 1, true);
	TestEqual(TEXT("Success response preserves full progress until activation arrives"), Access::MaterialProgress(FillMID), 1.0f);
	TestTrue(TEXT("Full appearance alone cannot activate the node"), Node->GetNodeState() == EOutlierUpgradeNodeState::Unlocked);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestEqual(TEXT("Activation clears temporary hold progress"), Node->GetHoldProgress(), 0.0f);
	TestEqual(TEXT("The material keeps the actual activated appearance"), Access::MaterialProgress(FillMID), 1.0f);
	TestEqual(TEXT("Activation does not hide the existing background"), Fill->GetRenderOpacity(), 1.0f);
	FillMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color);
	TestEqual(TEXT("Full progress has no inactive boundary pixel"), Color, Node->ActivatedColor);
	TestEqual(TEXT("Activation keeps Glow on"), Access::GlowImage(Node)->GetRenderOpacity(), 1.0f);
	Access::Leave(Node);
	TestEqual(TEXT("Leaving an activated node preserves Glow"), Access::GlowImage(Node)->GetRenderOpacity(), 1.0f);
	Access::RefreshAppearance(Node);
	TestEqual(TEXT("Refreshing an activated node never replays fill"), Access::MaterialProgress(FillMID), 1.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Access::Pending(Node, Owner, 2);
	Access::Result(Node, Owner, 2, false);
	TestEqual(TEXT("Rejection restores base progress"), Access::MaterialProgress(FillMID), 0.0f);
	Access::Pending(Node, Owner, 3);
	Access::Timeout(Node, 106.0);
	TestEqual(TEXT("Timeout restores base progress"), Access::MaterialProgress(FillMID), 0.0f);
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::Deactivate(Node);
	TestEqual(TEXT("Focus loss restores base progress"), Access::MaterialProgress(FillMID), 0.0f);
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	Access::Destruct(Node);
	TestEqual(TEXT("Widget removal restores base progress"), Access::MaterialProgress(FillMID), 0.0f);
	Node->bAlwaysShowUnlockedIcon = true;
	Access::RefreshAppearance(Node);
	TestEqual(TEXT("Display-only activated nodes also show the full appearance"), Access::MaterialProgress(FillMID), 1.0f);
	UUpgradeNodeWidget* Unconfigured = Access::MakeNode();
	UImage* MissingFill = Access::ConfigureFill(Unconfigured, nullptr);
	Access::Begin(Unconfigured);
	Access::Advance(Unconfigured, 0.5f);
	TestNull(TEXT("Missing state material is safe"), Access::FillMaterial(Unconfigured));
	TestEqual(TEXT("Missing material preserves the existing image"), MissingFill->GetRenderOpacity(), 1.0f);
	Unconfigured->ResetUpgradeInteraction();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeIconTextureFillTest, "Outlier.UI.Upgrade.Fill.IconTextures",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeIconTextureFillTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_UI_NodeFill.M_UI_NodeFill"));
	if (!TestNotNull(TEXT("Node fill material exists"), Material)) return false;
	float Mode = -1.0f;
	if (!TestTrue(TEXT("Apply the texture fill graph before this test"),
		Material->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("UseActivatedTexture")), Mode))) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	Node->LockedIconTextureOverride = NewObject<UTexture2D>();
	Node->UnlockedIconTextureOverride = NewObject<UTexture2D>();
	Access::ConfigureIconFill(Node, Material);
	UMaterialInstanceDynamic* MID = Access::IconMID(Node);
	if (!TestNotNull(TEXT("An icon without a background receives its own MID"), MID)) return false;
	MID->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("UseActivatedTexture")), Mode);
	TestEqual(TEXT("Separate icon images enable texture blending"), Mode, 1.0f);
	Node->HoldFillStartProgress = 0.4f;
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	TestTrue(TEXT("Icon texture blending uses the node's configured start"), FMath::IsNearlyEqual(Access::MaterialProgress(MID), 0.7f));
	Access::Release(Node);
	TestEqual(TEXT("Cancellation restores the basic image"), Access::MaterialProgress(MID), 0.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestTrue(TEXT("Activation reuses the icon MID"), MID == Access::IconMID(Node));
	TestEqual(TEXT("Activation retains the full active image"), Access::MaterialProgress(MID), 1.0f);
	UTexture* Texture = nullptr;
	MID->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("NodeTexture")), Texture);
	TestTrue(TEXT("Activation does not replace the base texture"), Texture == Node->LockedIconTextureOverride.Get());
	MID->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("ActivatedTexture")), Texture);
	TestTrue(TEXT("The active texture remains bound separately"), Texture == Node->UnlockedIconTextureOverride.Get());
	Node->LockedIconTextureOverride = nullptr;
	Node->UnlockedIconTextureOverride = nullptr;
	Node->NodeIconTextureOverride = NewObject<UTexture2D>();
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	MID->GetScalarParameterValue(FHashedMaterialParameterInfo(TEXT("UseActivatedTexture")), Mode);
	TestEqual(TEXT("A single image falls back to color filling"), Mode, 0.0f);
	MID->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("ActivatedTexture")), Texture);
	TestTrue(TEXT("Fallback clears the previously bound active image"), Texture == Node->NodeIconTextureOverride.Get());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeHoverAppearanceTest, "Outlier.UI.Upgrade.Hover.StateRestoration",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeHoverAppearanceTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_NodeColor.M_NodeColor"));
	if (!TestNotNull(TEXT("Node color material exists"), Material)) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	Access::ConfigureAppearance(Node, Material);
	UMaterialInstanceDynamic* FrameMID = Access::FrameMID(Node);
	UMaterialInstanceDynamic* IconMID = Access::IconMID(Node);
	if (!TestNotNull(TEXT("Frame material exists"), FrameMID) || !TestNotNull(TEXT("Icon material exists"), IconMID)) return false;
	for (EOutlierUpgradeNodeState State : { EOutlierUpgradeNodeState::Locked, EOutlierUpgradeNodeState::Unlocked, EOutlierUpgradeNodeState::Activated })
	{
		Node->SetNodeState(State, false);
		const bool bActivated = State == EOutlierUpgradeNodeState::Activated;
		const FLinearColor StateColor = bActivated ? Node->ActivatedColor
			: State == EOutlierUpgradeNodeState::Locked ? Node->LockedColor : Node->UnlockedColor;
		Access::Hover(Node);
		FLinearColor Color;
		TestTrue(TEXT("Frame material exposes Color"), FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Color")), Color));
		TestEqual(TEXT("Hover highlights the frame while preserving activated color"), Color, bActivated ? StateColor : Node->HoverColor);
		IconMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Color")), Color);
		TestEqual(TEXT("Hover preserves the icon state color"), Color, StateColor);
		TestEqual(TEXT("Hover shows Glow even when purchase is unavailable"), Access::GlowImage(Node)->GetRenderOpacity(), 1.0f);
		Access::Leave(Node);
		FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("Color")), Color);
		TestEqual(TEXT("Leaving restores the frame state color"), Color, StateColor);
		TestEqual(TEXT("Only activated nodes keep Glow after leaving"), Access::GlowImage(Node)->GetRenderOpacity(), bActivated ? 1.0f : 0.0f);
	}
	const TSharedRef<SWidget> FrameSlate = Access::FrameImage(Node)->TakeWidget();
	Access::RefreshAppearance(Node);
	TestTrue(TEXT("Frame cannot intercept input"), Access::FrameImage(Node)->GetVisibility() == ESlateVisibility::HitTestInvisible);
	TestTrue(TEXT("Icon cannot intercept input"), Access::IconImage(Node)->GetVisibility() == ESlateVisibility::HitTestInvisible);
	// 일반 이미지 모드도 디자이너에서 지정한 Tint를 잃지 않고 되돌아와야 한다.
	Node->bUseMaterialStateColors = false;
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	const FLinearColor OriginalTint(0.7f, 0.5f, 0.3f, 0.8f);
	Access::FrameImage(Node)->SetColorAndOpacity(OriginalTint);
	Access::Hover(Node);
	Access::RefreshAppearance(Node);
	TestEqual(TEXT("Repeated refresh does not accumulate hover tint"), Access::FrameImage(Node)->GetColorAndOpacity(), OriginalTint * Node->HoverColor);
	Access::Leave(Node);
	TestEqual(TEXT("Plain image restores its original tint"), Access::FrameImage(Node)->GetColorAndOpacity(), OriginalTint);

	// 새 채움 머티리얼에서도 호버는 기본 쪽 색상만 강조하고 활성 쪽 색상은 유지한다.
	UMaterialInterface* StateMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_UI_NodeFill.M_UI_NodeFill"));
	if (!TestNotNull(TEXT("Node state material exists"), StateMaterial)) return false;
	Node->bUseMaterialStateColors = true;
	Access::ConfigureFill(Node, StateMaterial);
	FrameMID = Access::FrameMID(Node);
	IconMID = Access::IconMID(Node);
	if (!TestNotNull(TEXT("State frame material exists"), FrameMID) || !TestNotNull(TEXT("State icon material exists"), IconMID)) return false;
	Node->SetNodeState(EOutlierUpgradeNodeState::Locked, false);
	FLinearColor Color;
	FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color);
	TestEqual(TEXT("Locked base color reaches the state material"), Color, Node->LockedColor);
	Access::Hover(Node);
	FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color);
	TestEqual(TEXT("Locked nodes can still highlight their frame"), Color, Node->HoverColor);
	Access::Leave(Node);
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Access::Hover(Node);
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color);
	TestEqual(TEXT("Partial fill keeps hover on the base portion of the frame"), Color, Node->HoverColor);
	FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("ActivatedColor")), Color);
	TestEqual(TEXT("Partial fill keeps the configured activated color"), Color, Node->ActivatedColor);
	IconMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color);
	TestEqual(TEXT("The icon base is independent of frame hover"), Color, Node->UnlockedColor);
	Access::Leave(Node);
	FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color);
	TestEqual(TEXT("Leaving restores the state material base color"), Color, Node->UnlockedColor);
	TestEqual(TEXT("Leaving resets progress on the frame"), Access::MaterialProgress(FrameMID), 0.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	Access::Hover(Node);
	FrameMID->GetVectorParameterValue(FHashedMaterialParameterInfo(TEXT("UnlockedColor")), Color);
	TestEqual(TEXT("Hover never replaces an activated frame color"), Color, Node->ActivatedColor);
	TestEqual(TEXT("Hover keeps activated progress full"), Access::MaterialProgress(FrameMID), 1.0f);
	Access::Leave(Node);
	Node->NodeFillMaterial = nullptr;
	Access::RefreshAppearance(Node);
	TestNull(TEXT("Removing the fill material clears the background MID"), Access::FillMaterial(Node));
	UTexture* Texture = nullptr;
	TestTrue(TEXT("Removing state fill restores the regular color material"), Access::FrameMID(Node)->GetTextureParameterValue(FHashedMaterialParameterInfo(TEXT("Texture")), Texture));
	TestTrue(TEXT("Removing state fill preserves the original frame texture"), Texture == Node->NodeIconTextureOverride.Get());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeUnlockTimingTest, "Outlier.UI.Upgrade.Unlock.Timing",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeUnlockTimingTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_SkillUnlock.M_SkillUnlock"));
	if (!TestNotNull(TEXT("Unlock material exists"), Material)) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	const TSharedRef<SWidget> SlateWidget = Node->TakeWidget();
	Access::ConfigureUnlock(Node, Material);
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	TestEqual(TEXT("Unpurchased lock stays on frame zero"), Access::UnlockFrame(Node), 0.0f);
	TestTrue(TEXT("Closed lock is visible"), Access::LockImage(Node)->GetVisibility() == ESlateVisibility::HitTestInvisible);
	TestTrue(TEXT("Existing locked icon is hidden to avoid two locks"), Access::IconImage(Node)->GetVisibility() == ESlateVisibility::Hidden);
	Access::Begin(Node);
	Access::Advance(Node, 0.5f);
	TestEqual(TEXT("Holding does not advance the unlock animation"), Access::UnlockFrame(Node), 0.0f);
	int32 Completions = 0;
	const FDelegateHandle Handle = Node->OnUnlockPresentationFinished.AddLambda([&Completions](UUpgradeNodeWidget*) { ++Completions; });
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestTrue(TEXT("Gameplay activation is immediate"), Node->GetNodeState() == EOutlierUpgradeNodeState::Activated);
	TestTrue(TEXT("New activation starts lock playback"), Node->IsUnlockPresentationPlaying());
	TestFalse(TEXT("Active appearance waits for the lock"), Access::ActivatedAppearance(Node));
	TestEqual(TEXT("Active glow waits for the lock"), Access::GlowImage(Node)->GetRenderOpacity(), 0.0f);
	TestTrue(TEXT("Last frame keeps its own display interval"), Access::AdvanceUnlock(Node, 0.58f));
	TestEqual(TEXT("Last valid frame is 18, not the blank cell"), Access::UnlockFrame(Node), 18.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	Access::Release(Node);
	TestEqual(TEXT("Duplicate state and release do not restart playback"), Access::UnlockFrame(Node), 18.0f);
	TestEqual(TEXT("Entering the last frame is not completion"), Completions, 0);
	TestFalse(TEXT("Full duration finishes playback"), Access::AdvanceUnlock(Node, 0.03f));
	TestEqual(TEXT("Completion is sent once"), Completions, 1);
	TestTrue(TEXT("Active appearance is shown after completion"), Access::ActivatedAppearance(Node));
	TestTrue(TEXT("Lock disappears after completion"), Access::LockImage(Node)->GetVisibility() == ESlateVisibility::Collapsed);
	TestTrue(TEXT("Active icon is visible"), Access::IconImage(Node)->GetVisibility() == ESlateVisibility::HitTestInvisible);
	TestFalse(TEXT("Finished playback cannot run again"), Access::AdvanceUnlock(Node, 1.0f));
	TestEqual(TEXT("No second completion"), Completions, 1);
	Node->OnUnlockPresentationFinished.Remove(Handle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeUnlockLifecycleTest, "Outlier.UI.Upgrade.Unlock.Lifecycle",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeUnlockLifecycleTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_SkillUnlock.M_SkillUnlock"));
	if (!TestNotNull(TEXT("Unlock material exists"), Material)) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	const TSharedRef<SWidget> SlateWidget = Node->TakeWidget();
	Access::ConfigureUnlock(Node, Material);
	Node->ResetUnlockPresentation();
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestFalse(TEXT("Initial active state skips playback"), Node->IsUnlockPresentationPlaying());
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestTrue(TEXT("Later activation plays once"), Node->IsUnlockPresentationPlaying());
	Access::HideUnlock(Node);
	TestFalse(TEXT("Hiding cancels playback"), Node->IsUnlockPresentationPlaying());
	Node->SetVisibility(ESlateVisibility::Visible);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestFalse(TEXT("Showing the same purchase does not replay"), Node->IsUnlockPresentationPlaying());
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	TestEqual(TEXT("Reset returns to the closed frame"), Access::UnlockFrame(Node), 0.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	Node->ResetUnlockPresentation();
	TestFalse(TEXT("Context cleanup cancels the old completion"), Access::AdvanceUnlock(Node, 5.0f));
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestFalse(TEXT("Reopening uses the current activated state"), Node->IsUnlockPresentationPlaying());
	Node->bUseUnlockPresentation = false;
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	TestTrue(TEXT("Unselected nodes hide the lock"), Access::LockImage(Node)->GetVisibility() == ESlateVisibility::Collapsed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeUnlockMissingMaterialTest, "Outlier.UI.Upgrade.Unlock.MissingMaterial",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeUnlockMissingMaterialTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	AddExpectedErrorPlain(TEXT("[Upgrade.Unlock] Invalid UnlockLock"), EAutomationExpectedErrorFlags::Contains, 1);
	Access::ConfigureUnlock(Node, nullptr);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestFalse(TEXT("Missing material never leaves an unlock wait"), Node->IsUnlockPresentationPlaying());
	TestTrue(TEXT("Missing material keeps the authoritative active appearance"), Access::ActivatedAppearance(Node));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeFirstSkillPurchasePresentationTest, "Outlier.UI.Upgrade.Unlock.FirstSkillPurchase",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeFirstSkillPurchasePresentationTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UpgradeNodeInteractionTests::FTestWorld Context;
	UClass* GroupClass = LoadClass<UUpgradeNodeGroupWidget>(nullptr, TEXT("/Game/Blueprints/Widget/FirstPerson/Upgrade/WBP_ShooterNodeGroup.WBP_ShooterNodeGroup_C"));
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr, TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	if (!TestNotNull(TEXT("Purchase world"), Context.World) || !TestNotNull(TEXT("Shooter upgrade group"), GroupClass)
		|| !TestNotNull(TEXT("Shooter pawn class"), ShooterClass)) return false;
	Context.World->InitializeActorsForPlay(FURL());
	auto* Controller = Context.World->SpawnActor<AFirstPersonPlayerController>();
	auto* State = Context.World->SpawnActor<AOutlierPlayerState>();
	auto* Shooter = Context.World->SpawnActor<AShooterCharacter>(ShooterClass);
	auto* Group = CreateWidget<UUpgradeNodeGroupWidget>(Context.World, GroupClass);
	if (!TestNotNull(TEXT("Controller"), Controller) || !TestNotNull(TEXT("PlayerState"), State)
		|| !TestNotNull(TEXT("Shooter"), Shooter) || !TestNotNull(TEXT("Upgrade widget"), Group)) return false;
	Access::SetPlayerState(Controller, State);
	State->SetOwner(Controller);
	State->SetPairId(1);
	State->SetPlayerRole(EOutlierPlayerRole::Shooter);
	State->SetShooterCharacter(Shooter);
	Shooter->SetPlayerState(State);
	TestTrue(TEXT("Currency for the three first purchases"), State->AddNode(100));
	const TSharedRef<SWidget> SlateWidget = Group->TakeWidget();
	UOutlierUpgradeComponent* Component = Shooter->GetUpgradeComponent();
	if (!TestNotNull(TEXT("Shooter upgrade component"), Component) || !TestNotNull(TEXT("Shooter upgrade data"), Group->GetUpgradeSetData())) return false;
	// The fixture has no BeginPlay. Let the group install the authored set and initialize the row cache.
	Component->SetUpgradeSetData(nullptr);
	Group->InjectUpgradeContext(Shooter, nullptr, Component, State);

	for (FName WidgetName : { FName(TEXT("Reflection_001")), FName(TEXT("Stealth_001")), FName(TEXT("Overcharge_001")) })
	{
		const FString Label = WidgetName.ToString();
		auto* Node = Cast<UUpgradeNodeWidget>(Group->GetWidgetFromName(WidgetName));
		if (!TestNotNull(Label, Node)) continue;
		if (!TestTrue(Label + TEXT(" starts unpurchased"), Node->GetNodeState() == EOutlierUpgradeNodeState::Unlocked)) continue;
		Access::Submit(Node, Controller);
		if (!TestTrue(Label + TEXT(" purchase reaches authoritative activation"),
			Node->GetNodeState() == EOutlierUpgradeNodeState::Activated && Component->IsNodeActivated(Node->GetNodeRowName()))) continue;
		if (!TestTrue(Label + TEXT(" starts playback on purchase"), Node->IsUnlockPresentationPlaying())) continue;
		TestEqual(Label + TEXT(" starts at the closed frame"), Access::UnlockFrame(Node), 0.0f);
		const bool bStillPlaying = Access::AdvanceUnlock(Node, 2.0f / 60.0f);
		TestTrue(FString::Printf(TEXT("%s is still playing after two frames (authored duration %.3fs)"),
			*Label, Node->UnlockDuration), bStillPlaying);
		if (!bStillPlaying) continue;
		TestTrue(Label + TEXT(" advances the lock sprite"), Access::UnlockFrame(Node) > 0.0f);
		TestFalse(Label + TEXT(" defers activated appearance"), Access::ActivatedAppearance(Node));
		TestTrue(Label + TEXT(" is still playing just before 0.4 seconds"), Access::AdvanceUnlock(Node, 0.399f - 2.0f / 60.0f));
		TestEqual(Label + TEXT(" displays the final sprite frame before completion"), Access::UnlockFrame(Node), 18.0f);
		TestFalse(Label + TEXT(" still defers activated appearance on the final frame"), Access::ActivatedAppearance(Node));
		TestFalse(Label + TEXT(" finishes just after 0.4 seconds"), Access::AdvanceUnlock(Node, 0.002f));
		TestTrue(Label + TEXT(" shows activated appearance after playback"), Access::ActivatedAppearance(Node));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeUnlockResponseOrderTest, "Outlier.UI.Upgrade.Unlock.ResponseOrder",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeUnlockResponseOrderTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UpgradeNodeInteractionTests::FTestWorld Context;
	if (!TestNotNull(TEXT("Response world exists"), Context.World)) return false;
	AActor* Owner = Context.World->SpawnActor<AActor>();
	UMaterialInterface* Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Material/Widget/M_SkillUnlock.M_SkillUnlock"));
	if (!TestNotNull(TEXT("Purchase owner exists"), Owner) || !TestNotNull(TEXT("Unlock material exists"), Material)) return false;
	UUpgradeNodeWidget* Node = Access::MakeNode();
	const TSharedRef<SWidget> SlateWidget = Node->TakeWidget();
	Access::ConfigureUnlock(Node, Material);
	Access::Pending(Node, Owner, 1);
	Access::Result(Node, Owner, 1, true);
	TestFalse(TEXT("Success response alone cannot open the lock"), Node->IsUnlockPresentationPlaying());
	TestTrue(TEXT("Success response still waits for activation"), Node->IsUpgradeRequestPending());
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	TestTrue(TEXT("Activation after response starts playback"), Node->IsUnlockPresentationPlaying());
	Access::AdvanceUnlock(Node, 0.3f);
	Access::Result(Node, Owner, 1, false);
	TestEqual(TEXT("Late response cannot reset the lock frame"), Access::UnlockFrame(Node), 9.0f);
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Access::Pending(Node, Owner, 2);
	Node->SetNodeState(EOutlierUpgradeNodeState::Activated, true);
	Access::Result(Node, Owner, 2, true);
	TestTrue(TEXT("Activation before response also plays once"), Node->IsUnlockPresentationPlaying());
	TestFalse(TEXT("Replication clears the request independently of animation"), Node->IsUpgradeRequestPending());
	Node->SetNodeState(EOutlierUpgradeNodeState::Unlocked, true);
	Access::Pending(Node, Owner, 3);
	Access::Result(Node, Owner, 3, false);
	TestFalse(TEXT("Rejected purchase does not play"), Node->IsUnlockPresentationPlaying());
	TestEqual(TEXT("Rejected purchase leaves the closed frame"), Access::UnlockFrame(Node), 0.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeDescHoverLifetimeTest, "Outlier.UI.Upgrade.Description.HoverLifetime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeDescHoverLifetimeTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UClass* DescClass = LoadClass<UUpgradeDescWidget>(nullptr,
		TEXT("/Game/Blueprints/Widget/FirstPerson/Upgrade/WBP_UpgradeRegularDesc.WBP_UpgradeRegularDesc_C"));
	if (!TestNotNull(TEXT("Regular description BP exists"), DescClass)) return false;
	UUpgradeDescWidget* Desc = NewObject<UUpgradeDescWidget>(GetTransientPackage(), DescClass);
	// 실제 가시성/부모 숨김 경로를 검증하도록 Slate 수명을 테스트 끝까지 보존한다.
	const TSharedRef<SWidget> DescSlate = Desc->TakeWidget();
	Access::AddPopupRetainer(Desc);
	UCanvasPanel* Canvas = NewObject<UCanvasPanel>();
	Canvas->AddChild(Desc);
	const TSharedRef<SWidget> CanvasSlate = Canvas->TakeWidget();
	UUpgradeNodeWidget* Node = NewObject<UUpgradeNodeWidget>();
	Canvas->AddChild(Node);
	Node->SetUpgradeDescWidget(Desc);
	Node->InjectNodeData(TEXT("A"), FOutlierUpgradeNodeRow());
	Access::HoverDescription(Node);
	TestTrue(TEXT("Node hover opens the description"), Access::DescriptionOpen(Desc));
	TestTrue(TEXT("Node tracks the open description"), Access::HoverDescriptionVisible(Node));
	TestEqual(TEXT("Description and all children pass pointer input through"),
		Desc->GetVisibility(), ESlateVisibility::HitTestInvisible);

	// 월드나 타이머 진행 없이 언호버 호출만으로 닫기가 시작되어야 한다.
	Access::Leave(Node);
	TestFalse(TEXT("Unhover immediately begins closing"), Access::DescriptionOpen(Desc));
	TestFalse(TEXT("Unhover clears the node's logical open state"), Access::HoverDescriptionVisible(Node));
	TestEqual(TEXT("Closing keeps the description visible for its animation"),
		Desc->GetVisibility(), ESlateVisibility::HitTestInvisible);
	Access::FinishPopupClose(Desc);
	TestEqual(TEXT("Only close completion collapses the description"), Desc->GetVisibility(), ESlateVisibility::Collapsed);

	// 닫히는 중 재진입하면 다시 열고, 이전 완료 알림은 새 표시를 지우지 않는다.
	Access::HoverDescription(Node);
	Access::Leave(Node);
	Access::HoverDescription(Node);
	Access::FinishPopupClose(Desc);
	TestTrue(TEXT("Reentry during closing reopens the description"), Access::DescriptionOpen(Desc));
	TestTrue(TEXT("Reentry restores the node's logical open state"), Access::HoverDescriptionVisible(Node));
	TestEqual(TEXT("Reopening still passes all pointer input through"),
		Desc->GetVisibility(), ESlateVisibility::HitTestInvisible);
	TestTrue(TEXT("A stale close preserves the current node data"), Desc->GetCurrentNodeRowName() == TEXT("A"));
	Node->DismissDescription();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeDescPreviewStateTest, "Outlier.UI.Upgrade.Description.PreviewState",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeDescPreviewStateTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UClass* DescClass = LoadClass<UUpgradeDescWidget>(nullptr,
		TEXT("/Game/Blueprints/Widget/FirstPerson/Upgrade/WBP_UpgradeRegularDesc.WBP_UpgradeRegularDesc_C"));
	if (!TestNotNull(TEXT("Regular description BP exists"), DescClass)) return false;
	UUpgradeDescWidget* Desc = NewObject<UUpgradeDescWidget>(GetTransientPackage(), DescClass);
	// 실제 가시성/부모 숨김 경로를 검증하도록 Slate 수명을 테스트 끝까지 보존한다.
	const TSharedRef<SWidget> DescSlate = Desc->TakeWidget();
	UFileMediaSource* SourceA = NewObject<UFileMediaSource>(Desc);
	UFileMediaSource* SourceB = NewObject<UFileMediaSource>(Desc);
	const FOutlierUpgradeNodeRow Row;
	UCanvasPanel* Canvas = NewObject<UCanvasPanel>();
	Canvas->AddChild(Desc);
	const TSharedRef<SWidget> CanvasSlate = Canvas->TakeWidget();
	UUpgradeNodeWidget* NodeA = NewObject<UUpgradeNodeWidget>();
	UUpgradeNodeWidget* NodeB = NewObject<UUpgradeNodeWidget>();
	for (UUpgradeNodeWidget* Node : { NodeA, NodeB })
	{
		Canvas->AddChild(Node);
		Node->SetUpgradeDescWidget(Desc);
	}
	NodeA->InjectNodeData(TEXT("A"), Row);
	NodeB->InjectNodeData(TEXT("B"), Row);
	NodeA->PreviewMedia = SourceA;
	NodeB->PreviewMedia = SourceB;
	// MediaImage를 붙이기 전이라 파일을 열지 않는다. 실제 호버 경로의 노드 -> Desc 전달을 검증한다.
	Access::HoverDescription(NodeA);
	TestTrue(TEXT("A forwards its instance media"), Access::PreviewSource(Desc) == SourceA);
	Access::HoverDescription(NodeB);
	TestTrue(TEXT("B replaces media in the same cached description"), Access::PreviewSource(Desc) == SourceB);
	NodeA->DismissDescription();
	NodeA->PreviewMedia = nullptr;
	Access::HoverDescription(NodeA);
	TestNull(TEXT("An unconfigured node cannot reuse another node's media"), Access::PreviewSource(Desc));
	Desc->InjectNodeData(Row, EOutlierUpgradeNodeState::Unlocked, 0, false);
	TestNull(TEXT("Legacy injection without RowName cannot reuse previous media"), Access::PreviewSource(Desc));

	Access::SetPreviewImage(Desc);
	const TSharedRef<SWidget> PreviewSlate = Access::PreviewImage(Desc)->TakeWidget();
	Desc->UpdateNodeData(TEXT("A"), Row, EOutlierUpgradeNodeState::Locked, 0, false);
	Access::SeedPreviewSession(Desc);
	UMediaPlayer* Session = Access::PreviewPlayer(Desc);
	UObject* Texture = Access::PreviewImage(Desc)->GetBrush().GetResourceObject();
	for (EOutlierUpgradeNodeState State : { EOutlierUpgradeNodeState::Locked,
		EOutlierUpgradeNodeState::Unlocked, EOutlierUpgradeNodeState::Activated })
	{
		for (bool bCanAfford : { false, true })
		{
			Desc->UpdateNodeData(TEXT("A"), Row, State, bCanAfford ? 10 : 0, bCanAfford);
			TestTrue(TEXT("State/currency refresh keeps the same session"), Access::PreviewPlayer(Desc) == Session);
			TestTrue(TEXT("All purchase states keep the video visible"), Access::PreviewImage(Desc)->IsVisible());
			TestTrue(TEXT("State refresh keeps the current frame"), Access::PreviewImage(Desc)->GetBrush().GetResourceObject() == Texture);
		}
	}
	Desc->HideNodeData(TEXT("B"));
	TestTrue(TEXT("Another node cannot close this session"), Access::PreviewPlayer(Desc) == Session);
	// TakeWidget은 BP의 Retainer도 바인딩한다. 이 사례는 닫힘 애니메이션이 없는
	// 위젯의 즉시 정리 경로를 검사하므로 해당 선택 바인딩을 명시적으로 비운다.
	Access::RemovePopupRetainer(Desc);
	Desc->HideNodeData(TEXT("A"));
	TestNull(TEXT("Closing without a retainer releases the player"), Access::PreviewPlayer(Desc));
	TestNull(TEXT("Closing clears the image resource"), Access::PreviewImage(Desc)->GetBrush().GetResourceObject());
	TestFalse(TEXT("Closing ends the presentation"), Access::DescriptionOpen(Desc));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FUpgradeDescPreviewLifetimeTest, "Outlier.UI.Upgrade.Description.PreviewLifetime",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FUpgradeDescPreviewLifetimeTest::RunTest(const FString& Parameters)
{
	using Access = FUpgradeNodeInteractionTestAccess;
	UClass* DescClass = LoadClass<UUpgradeDescWidget>(nullptr,
		TEXT("/Game/Blueprints/Widget/FirstPerson/Upgrade/WBP_UpgradeRegularDesc.WBP_UpgradeRegularDesc_C"));
	if (!TestNotNull(TEXT("Regular description BP exists"), DescClass)) return false;
	UUpgradeDescWidget* Desc = NewObject<UUpgradeDescWidget>(GetTransientPackage(), DescClass);
	// 실제 가시성/부모 숨김 경로를 검증하도록 Slate 수명을 테스트 끝까지 보존한다.
	const TSharedRef<SWidget> DescSlate = Desc->TakeWidget();
	Access::SetPreviewImage(Desc);
	const TSharedRef<SWidget> PreviewSlate = Access::PreviewImage(Desc)->TakeWidget();
	Desc->ShowNodeData(TEXT("A"), FOutlierUpgradeNodeRow(), EOutlierUpgradeNodeState::Locked, 0, false, nullptr);
	TestTrue(TEXT("Missing media still opens the description"), Access::DescriptionOpen(Desc));
	TestFalse(TEXT("Missing media hides only the preview"), Access::PreviewImage(Desc)->IsVisible());
	Access::SeedPreviewSession(Desc);
	UMediaPlayer* PreviousPlayer = Access::PreviewPlayer(Desc);
	Desc->ClearNodeData();
	Access::SeedPreviewSession(Desc);
	UMediaPlayer* CurrentPlayer = Access::PreviewPlayer(Desc);
	Access::PreviewFailed(Desc, PreviousPlayer);
	TestTrue(TEXT("A stale callback cannot clear the new session"), Access::PreviewPlayer(Desc) == CurrentPlayer);
	Access::PreviewFailed(Desc, CurrentPlayer);
	TestNull(TEXT("Current open failure releases the player"), Access::PreviewPlayer(Desc));
	TestTrue(TEXT("Open failure preserves the description"), Access::DescriptionOpen(Desc));
	TestFalse(TEXT("Open failure hides the preview"), Access::PreviewImage(Desc)->IsVisible());

	Access::AddPopupRetainer(Desc);
	Access::SeedPreviewSession(Desc);
	Desc->HideNodeData(TEXT("A"));
	Desc->UpdateNodeData(TEXT("A"), FOutlierUpgradeNodeRow(), EOutlierUpgradeNodeState::Activated, 0, false);
	TestFalse(TEXT("Purchase refresh cannot reopen a closing description"), Access::DescriptionOpen(Desc));
	Access::FinishPopupClose(Desc);
	TestTrue(TEXT("Purchase refresh preserves the pending clear"), Desc->GetCurrentNodeRowName().IsNone());
	TestNull(TEXT("Popup close releases the old session"), Access::PreviewPlayer(Desc));
	Desc->ShowNodeData(TEXT("A"), FOutlierUpgradeNodeRow(), EOutlierUpgradeNodeState::Activated, 0, false, nullptr);
	Access::FinishPopupClose(Desc);
	TestTrue(TEXT("A stale popup close cannot hide a reopened description"), Access::DescriptionOpen(Desc));
	TestTrue(TEXT("Reopening preserves the selected row"), Desc->GetCurrentNodeRowName() == TEXT("A"));
	Desc->ClearNodeData();

	// 부모 숨김은 자식의 NativeDestruct를 호출하지 않을 수 있어 실제 가시성 이벤트로 검증한다.
	UUpgradeDescWidget* Parent = NewObject<UUpgradeDescWidget>(GetTransientPackage(), DescClass);
	const TSharedRef<SWidget> ParentSlate = Parent->TakeWidget();
	Parent->SetVisibility(ESlateVisibility::Visible);
	// 일반 UWidget의 FieldNotify는 소유 WidgetTree의 확장에 등록된다.
	// 실제 UMG와 같은 Outer로 생성해야 중간 Panel의 가시성 변경도 전달된다.
	UCanvasPanel* Canvas = Parent->WidgetTree->ConstructWidget<UCanvasPanel>();
	Canvas->AddChild(Desc);
	const TSharedRef<SWidget> CanvasSlate = Canvas->TakeWidget();
	Access::SeedPreviewSession(Desc);
	Access::BindPreviewVisibility(Desc);
	Parent->SetVisibility(ESlateVisibility::Collapsed);
	TestNull(TEXT("Parent hide closes cached media"), Access::PreviewPlayer(Desc));
	TestFalse(TEXT("Parent hide ends the presentation"), Access::DescriptionOpen(Desc));
	Parent->SetVisibility(ESlateVisibility::Visible);
	Access::SeedPreviewSession(Desc);
	Desc->SetVisibility(ESlateVisibility::Visible);
	Access::BindPreviewVisibility(Desc);
	Canvas->SetVisibility(ESlateVisibility::Hidden);
	TestNull(TEXT("An intermediate panel hide also releases media"), Access::PreviewPlayer(Desc));
	Access::SeedPreviewSession(Desc);
	Access::DestructDescription(Desc);
	TestNull(TEXT("Destruction releases media even without a close animation"), Access::PreviewPlayer(Desc));
	TestNull(TEXT("Destruction releases the brush resource"), Access::PreviewImage(Desc)->GetBrush().GetResourceObject());
	return true;
}

#endif
