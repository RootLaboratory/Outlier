#pragma once

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "FirstPerson/FirstPersonPlayerController.h"
#include "Input/ControllerInputConfig.h"
#include "Misc/AutomationTest.h"
#include "UObject/UnrealType.h"
#include "Widgets/SOverlay.h"

namespace OutlierInputTests
{
inline bool AssignControllerInputConfig(FAutomationTestBase& Test, APlayerController& Controller)
{
	UControllerInputConfig* Config = LoadObject<UControllerInputConfig>(nullptr,
		TEXT("/Game/Datas/Input/DA_ControllerInputConfig.DA_ControllerInputConfig"));
	FObjectPropertyBase* ConfigProperty = FindFProperty<FObjectPropertyBase>(Controller.GetClass(), TEXT("ControllerInputConfig"));
	if (!Test.TestNotNull(TEXT("Authored controller input config"), Config)
		|| !Test.TestNotNull(TEXT("Native controller input config property"), ConfigProperty)) return false;
	ConfigProperty->SetObjectPropertyValue_InContainer(&Controller, Config);
	return true;
}

// Provide the owning instance and a Slate host without opening a window.
class FLocalPlayerViewport
{
public:
	FLocalPlayerViewport(UWorld& World, FWorldContext& Context)
		: Instance(NewObject<UGameInstance>(GEngine)), ViewportOverlay(SNew(SOverlay))
	{
		World.SetGameInstance(Instance);
		Context.OwningGameInstance = Instance;
		Instance->OnWorldChanged(nullptr, &World);
		Instance->Init();

		UGameViewportClient* Viewport = NewObject<UGameViewportClient>(GEngine);
		Viewport->Init(Context, Instance, false);
		Viewport->SetViewportOverlayWidget(nullptr, ViewportOverlay);
		Context.GameViewport = Viewport;
	}

	bool SetPlayer(FAutomationTestBase& Test, APlayerController& Controller)
	{
		FString Error;
		Player = Instance->CreateLocalPlayer(0, Error, false);
		if (!Test.TestNotNull(*FString::Printf(TEXT("Local player is created: %s"), *Error), Player)) return false;
		Controller.SetPlayer(Player);
		return true;
	}

	void Shutdown()
	{
		if (Player)
		{
			if (APlayerController* Controller = Player->PlayerController)
			{
				Controller->Player = nullptr;
				Player->PlayerController = nullptr;
			}
			Instance->RemoveLocalPlayer(Player);
			Player = nullptr;
		}
		Instance->Shutdown();
	}

private:
	UGameInstance* Instance;
	const TSharedRef<SOverlay> ViewportOverlay;
	ULocalPlayer* Player = nullptr;
};
}

#endif
