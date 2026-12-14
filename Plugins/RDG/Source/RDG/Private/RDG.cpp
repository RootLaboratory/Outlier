// Copyright Epic Games, Inc. All Rights Reserved.

#include "RDG.h"

#include "Debug/RDGDebugWindowManager.h"
#include "FRDGDeathChromaticAberrationPass.h"
#include "FRDGOverlayPass.h"
#include "FRDGPixelSortingPass.h"
#include "FRDGSceneColorCopyPass.h"
#include "FRDGScreenBlackoutPass.h"
#include "FRDGSplitPrismPass.h"
#include "FRDGUIChromaticAberrationPass.h"
#include "FRDGZoomBlurPass.h"
#include "Framework/Application/SlateApplication.h"
#include "LocalPlayerPostProcessSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/Paths.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "Rendering/SlateRenderer.h"
#include "ScreenPass.h"
#include "ShaderCore.h"

#if WITH_EDITOR
#include "ToolMenus.h"
#endif

#define LOCTEXT_NAMESPACE "FRDGModule"

void FRDGModule::StartupModule()
{
	DebugWindowManager = MakeUnique<FRDGDebugWindowManager>();

	const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("RDG"));
	if (!Plugin.IsValid())
	{
		return;
	}

	const FString ShaderDirectory = FPaths::Combine(Plugin->GetBaseDir(), TEXT("Shader"));
	AddShaderSourceDirectoryMapping(TEXT("/Plugin/RDG"), ShaderDirectory);

	if (FSlateApplication::IsInitialized())
	{
		RegisterSlateHook();
	}

	FCoreDelegates::OnPostEngineInit.AddRaw(this, &FRDGModule::RegisterSlateHook);

#if WITH_EDITOR
	if (!IsRunningCommandlet())
	{
		UToolMenus::RegisterStartupCallback(
			FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FRDGModule::RegisterMenus));
	}
#endif
}

void FRDGModule::RegisterSlateHook()
{
	if (!FSlateApplication::IsInitialized())
	{
		return;
	}

	if (!BackBufferReadyHandle.IsValid())
	{
		if (FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer())
		{
			BackBufferReadyHandle =
				Renderer->OnAddBackBufferReadyToPresentPass().AddRaw(
					this,
					&FRDGModule::HandleBackBufferReadyRDG);
			SlatePreTickHandle = FSlateApplication::Get().OnPreTick().AddRaw(
				this, &FRDGModule::UpdateBackBufferParameters);
		}
	}
}

void FRDGModule::UpdateBackBufferParameters(float DeltaTime)
{
	if (!IsInGameThread() || !GEngine)
	{
		return;
	}

	TMap<const SWindow*, FBackBufferParameters> FrameParameters;
	for (const FWorldContext& WorldContext : GEngine->GetWorldContexts())
	{
		UWorld* World = WorldContext.World();
		if (!World || !(World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE || World->WorldType == EWorldType::GamePreview))
		{
			continue;
		}

		UGameInstance* GameInstance = World->GetGameInstance();
		if (!GameInstance)
		{
			continue;
		}

		UGameViewportClient* ViewportClient = GameInstance->GetGameViewportClient();
		if (!ViewportClient)
		{
			continue;
		}

		const TSharedPtr<SWindow> GameWindow = ViewportClient->GetWindow();
		if (!GameWindow.IsValid() || FrameParameters.Contains(GameWindow.Get()))
		{
			continue;
		}

		ULocalPlayer* LocalPlayer = GameInstance->GetFirstGamePlayer();
		if (!LocalPlayer)
		{
			continue;
		}

		if (ULocalPlayerPostProcessSubsystem* Subsystem = LocalPlayer->GetSubsystem<ULocalPlayerPostProcessSubsystem>())
		{
			Subsystem->TickFrame();
			const FPostProcessStrcture& SceneParameters = Subsystem->GetPostProcessStrcture();
			FrameParameters.Add(GameWindow.Get(), FBackBufferParameters{
				SceneParameters.PixelSorting, SceneParameters.ZoomBlur, Subsystem->GetUIPostProcessStrcture()});
		}
	}

	// Queue value snapshots before Slate submits the frame. World contexts and
	// local-player subsystems are owned by the game thread.
	ENQUEUE_RENDER_COMMAND(RDGUpdateBackBufferParameters)(
		[this, FrameParameters = MoveTemp(FrameParameters)](FRHICommandListImmediate&) mutable
		{
			RenderThreadBackBufferParameters = MoveTemp(FrameParameters);
		});
}

#if WITH_EDITOR
void FRDGModule::RegisterMenus()
{
	FToolMenuOwnerScoped OwnerScoped(this);

	if (UToolMenu* WindowMenu = UToolMenus::Get()->ExtendMenu(TEXT("LevelEditor.MainMenu.Window")))
	{
		FToolMenuSection& Section = WindowMenu->FindOrAddSection(
			TEXT("RDG"),
			LOCTEXT("RDGMenuSection", "RDG"));

		Section.AddMenuEntry(
			TEXT("OpenRDGGraphicsDebugger"),
			LOCTEXT("OpenRDGGraphicsDebugger", "RDG Graphics Debugger"),
			LOCTEXT("OpenRDGGraphicsDebuggerTooltip", "Open the RDG post-process debugger window."),
			FSlateIcon(),
			FUIAction(FExecuteAction::CreateRaw(this, &FRDGModule::OpenDebugWindowFromMenu)));
	}
}

void FRDGModule::OpenDebugWindowFromMenu()
{
	if (DebugWindowManager.IsValid())
	{
		DebugWindowManager->OpenWindow();
	}
}
#endif

void FRDGModule::ShutdownModule()
{
	FCoreDelegates::OnPostEngineInit.RemoveAll(this);
#if WITH_EDITOR
	if (UToolMenus::IsToolMenuUIEnabled())
	{
		UToolMenus::UnRegisterStartupCallback(this);
		UToolMenus::UnregisterOwner(this);
	}
#endif

	if (DebugWindowManager.IsValid())
	{
		DebugWindowManager->CloseWindow();
	}

	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().OnPreTick().Remove(SlatePreTickHandle);
		if (FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer())
		{
			Renderer->OnAddBackBufferReadyToPresentPass().Remove(BackBufferReadyHandle);
		}
	}

	if (SlatePreTickHandle.IsValid())
	{
		FlushRenderingCommands();
	}
	SlatePreTickHandle.Reset();
	BackBufferReadyHandle.Reset();
	DebugWindowManager.Reset();
}

// Slate가 그린 뒤, present 직전의 backbuffer에 도는 체인:
// Pixel Sorting -> Zoom Blur -> Split Prism -> Chromatic Aberration -> Death Chromatic Aberration -> Overlay -> Screen Blackout -> Present
//
// Screen Blackout은 맨 끝이라 HUD와 앞선 효과까지 전부 덮는다.
//
// 두 CA는 동시에 켜지지 않는다. 사망 연출이 시작될 때 기존 렌즈 CA를 끄고 사망 CA를 켠다.
//
// Split Prism은 CA보다 앞이라 렌즈 CA가 갈라진 결과 위에 얹힌다. 블러는 Tonemap 앞 씬 PP(SplitPrismDefocus)가 따로 맡는다.
//
// 줌 블러가 정렬보다 뒤인 이유: 먼저 흐리면 대비가 뭉개져 임계값을 넘는 픽셀이
// 줄어들어 정렬 결과가 약해짐. 반대 순서면 줄무늬가 살아있는 채로 부드러워지고,
// 정렬의 축소 합성 경계까지 자연스럽게 덮어줌.
void FRDGModule::HandleBackBufferReadyRDG(FRDGBuilder& GraphBuilder, SWindow& Window, FRDGTexture* BackBuffer)
{
	if (!BackBuffer)
	{
		return;
	}

	const FBackBufferParameters* Parameters = RenderThreadBackBufferParameters.Find(&Window);
	if (!Parameters)
	{
		return;
	}

	const FPixelSortingParameters& PixelSortingParams = Parameters->PixelSorting;
	const FZoomBlurParameters& ZoomBlurParams = Parameters->ZoomBlur;
	const FUIChromaticAberrationParameters& ChromaticParams = Parameters->UI.ChromaticAberration;
	const FDeathChromaticAberrationParameters& DeathChromaticParams = Parameters->UI.DeathChromaticAberration;
	const FOverlayParameters& OverlayParams = Parameters->UI.Overlay;
	const FSplitPrismParameters& SplitPrismParams = Parameters->UI.SplitPrism;
	const FScreenBlackoutParameters& ScreenBlackoutParams = Parameters->UI.ScreenBlackout;

	if (!PixelSortingParams.bEnabled
		&& !ZoomBlurParams.bEnabled
		&& !SplitPrismParams.bEnabled
		&& !ChromaticParams.bEnabled
		&& !DeathChromaticParams.bEnabled
		&& !OverlayParams.bEnabled
		&& !ScreenBlackoutParams.bEnabled)
	{
		return;
	}

	FScreenPassTexture Current(
		BackBuffer,
		FIntRect(FIntPoint::ZeroValue, BackBuffer->Desc.Extent));

	Current = FRDGPixelSortingPass::AddPass(GraphBuilder, Current, PixelSortingParams);
	Current = FRDGZoomBlurPass::AddPass(GraphBuilder, Current, ZoomBlurParams);
	Current = FRDGSplitPrismPass::AddPass(GraphBuilder, Current, SplitPrismParams);
	Current = FRDGUIChromaticAberrationPass::AddPass(GraphBuilder, Current, ChromaticParams);
	Current = FRDGDeathChromaticAberrationPass::AddPass(GraphBuilder, Current, DeathChromaticParams);
	Current = FRDGOverlayPass::AddPass(GraphBuilder, Current, OverlayParams);
	Current = FRDGScreenBlackoutPass::AddPass(GraphBuilder, Current, ScreenBlackoutParams);

	if (!Current.IsValid() || Current.Texture == BackBuffer)
	{
		return;
	}

	// 픽셀 소팅 출력은 UAV를 쓸 수 있는 PF_R8G8B8A8이라 backbuffer 포맷(PF_B8G8R8A8 등)과
	// 다를 수 있음. 단순 복사 대신 셰이더 blit으로 넘겨서 포맷/스위즐 변환까지 처리함.
	FScreenPassRenderTarget BackBufferTarget(
		BackBuffer,
		FIntRect(FIntPoint::ZeroValue, BackBuffer->Desc.Extent),
		ERenderTargetLoadAction::ENoAction);

	FRDGSceneColorCopyPass::AddPass(GraphBuilder, Current, BackBufferTarget);
}

#undef LOCTEXT_NAMESPACE
	
IMPLEMENT_MODULE(FRDGModule, RDG)
