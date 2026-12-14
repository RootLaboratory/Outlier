#if WITH_DEV_AUTOMATION_TESTS

#include "Audio/OutlierAudioSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierAudioBankDiscoveryTest,
	"Outlier.Audio.Bank.AcceptsRequestsDuringDiscovery", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierAudioBankDiscoveryTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Audio test world"), World)) return false;
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	TStrongObjectPtr<UGameInstance> GameInstance(NewObject<UGameInstance>(GEngine));
	World->SetGameInstance(GameInstance.Get());
	GameInstance->OnWorldChanged(nullptr, World);
	ON_SCOPE_EXIT
	{
		World->DestroyWorld(false);
		GameInstance->OnWorldChanged(World, nullptr);
		GEngine->DestroyWorldContext(World);
	};
	TStrongObjectPtr<UOutlierAudioSubsystem> Audio(NewObject<UOutlierAudioSubsystem>(GameInstance.Get()));
	FStreamableManager StreamableManager;
	Audio->BankMetadataLoadHandle = StreamableManager.RequestAsyncLoad(
		FSoftObjectPath(TEXT("/Game/Audio/Banks/AB_Weapon.AB_Weapon")), FStreamableDelegate(),
		FStreamableManager::DefaultAsyncLoadPriority, false, true);
	if (!TestTrue(TEXT("Bank metadata fetch is pending"), Audio->BankMetadataLoadHandle.IsValid())) return false;
	ON_SCOPE_EXIT
	{
		Audio->BankMetadataLoadHandle->CancelHandle();
		Audio->BankMetadataLoadHandle.Reset();
	};

	FOutlierAudioPlayRequest Request;
	Request.EventTag = FGameplayTag::RequestGameplayTag(TEXT("Audio.Type.Weapon"));
	Request.ContextTags.AddTag(FGameplayTag::RequestGameplayTag(TEXT("Audio.Context.Player.01.Type.Rifle.Shoot")));
	Request.bHasLocation = true;
	TestTrue(TEXT("Standard fire request is accepted while metadata is pending"),
		Audio->PlayRelevantAtLocationFromServer(Request));
	const auto* Pending = Audio->PendingPlaysByType.Find(Request.EventTag);
	if (!TestNotNull(TEXT("Request was queued for the bank"), Pending)) return false;
	if (!TestEqual(TEXT("Request was queued once"), Pending->Num(), 1)) return false;

	FOutlierAudioPlayRequest Restored;
	TestTrue(TEXT("Request is retained in its own world"), (*Pending)[0].Restore(World, Restored));
	TestEqual(TEXT("Deferred fire request retains its Context"), Restored.ContextTags, Request.ContextTags);
	TStrongObjectPtr<UWorld> OtherWorld(NewObject<UWorld>());
	TestFalse(TEXT("Deferred fire request cannot cross a world change"), (*Pending)[0].Restore(OtherWorld.Get(), Restored));
	Audio->HandleVoiceWorldCleanup(World, true, true);
	TestTrue(TEXT("World cleanup drops the queued request"), Pending->IsEmpty());
	return true;
}

#endif
