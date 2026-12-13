// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "FPostProcessStructures.h"
#include "Modules/ModuleManager.h"

class FRDGBuilder;
class FRDGTexture;
class SWindow;
class FRDGDebugWindowManager;

class FRDGModule : public IModuleInterface
{
public:
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

private:
	struct FBackBufferParameters
	{
		FPixelSortingParameters PixelSorting;
		FZoomBlurParameters ZoomBlur;
		FPostProcessStrctureUI UI;
	};

	void HandleBackBufferReadyRDG(FRDGBuilder& GraphBuilder, SWindow& Window, FRDGTexture* BackBuffer);
	void UpdateBackBufferParameters(float DeltaTime);
	void RegisterSlateHook();
#if WITH_EDITOR
	void RegisterMenus();
	void OpenDebugWindowFromMenu();
#endif

	FDelegateHandle SlatePreTickHandle;
	FDelegateHandle BackBufferReadyHandle;
	TMap<const SWindow*, FBackBufferParameters> RenderThreadBackBufferParameters;
	TUniquePtr<FRDGDebugWindowManager> DebugWindowManager;
};
