#include "OutlierGameInstance.h"

#include "Engine/Engine.h"
#include "Engine/NetConnection.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "EngineLogs.h"
#include "IPAddress.h"
#include "Misc/ConfigCacheIni.h"

#define LOCTEXT_NAMESPACE "OutlierIpListenHost"

namespace
{
	const FTopLevelAssetPath IpNetDriverClassPath(TEXT("/Script/OnlineSubsystemUtils"), TEXT("IpNetDriver"));
	const FName IpNetDriverClass(*IpNetDriverClassPath.ToString());

	bool DoesProfileUseIpListen()
	{
		bool bHostIpListenFromTitle = false;
		GConfig->GetBool(TEXT("Outlier.Network"), TEXT("bHostIpListenFromTitle"), bHostIpListenFromTitle, GEngineIni);
		return bHostIpListenFromTitle;
	}

	TSharedPtr<const FInternetAddr> GetIpListenBindAddress(const UWorld* World)
	{
		UNetDriver* Driver = World ? World->GetNetDriver() : nullptr;
		if (!Driver || World->GetNetMode() != NM_ListenServer
			|| Driver->GetClass()->GetClassPathName() != IpNetDriverClassPath || !Driver->IsNetResourceValid())
		{
			return nullptr;
		}

		return Driver->GetLocalAddr();
	}

#if WITH_EDITOR
	bool IsPieListenHostReceivingOnPort(int32 Port)
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::PIE)
			{
				const TSharedPtr<const FInternetAddr> Address = GetIpListenBindAddress(Context.World());
				if (Address && Address->GetPort() == Port)
				{
					return true;
				}
			}
		}
		return false;
	}
#endif
}

FString UOutlierGameInstance::GetTitleMapPackage()
{
	FString DefaultMap;
	GConfig->GetString(TEXT("/Script/EngineSettings.GameMapsSettings"), TEXT("GameDefaultMap"), DefaultMap, GEngineIni);
	return FSoftObjectPath(DefaultMap).GetLongPackageName();
}

bool UOutlierGameInstance::IsTitleWorld(const UWorld* World)
{
	return World && UWorld::RemovePIEPrefix(World->GetOutermost()->GetName()) == GetTitleMapPackage();
}

#if WITH_EDITOR
FGameInstancePIEResult UOutlierGameInstance::StartPlayInEditorGameInstance(
	ULocalPlayer* LocalPlayer, const FGameInstancePIEParameters& Params)
{
	const FGameInstancePIEResult Result = Super::StartPlayInEditorGameInstance(LocalPlayer, Params);
	if (Result.IsSuccess())
	{
		// PIE가 성공적으로 연 호스트 포트를 인스턴스에 보관해 타이틀 월드가 교체되어도 다시 사용한다.
		if (const TSharedPtr<const FInternetAddr> Address = GetIpListenBindAddress(GetWorld()))
		{
			InitialPieListenPort = Address->GetPort();
		}
	}
	return Result;
}

void UOutlierGameInstance::RememberPieListenHost(UWorld* LoadedWorld)
{
	if (InitialPieListenHostAddress || LoadedWorld->WorldType != EWorldType::PIE || LoadedWorld->GetNetMode() != NM_Client)
	{
		return;
	}

	UNetDriver* Driver = LoadedWorld->GetNetDriver();
	UNetConnection* Connection = Driver ? Driver->ServerConnection : nullptr;
	const TSharedPtr<const FInternetAddr> Address = Connection ? Connection->GetRemoteAddr() : nullptr;
	if (Address && IsPieListenHostReceivingOnPort(Address->GetPort()))
	{
		// 타이틀 복귀로 연결이 닫혀도 같은 에디터 세션에서 처음 접속한 리슨 호스트 주소를 유지한다.
		InitialPieListenHostAddress = Address->Clone();
	}
}
#endif

bool UOutlierGameInstance::ShouldRejoinPieListenHostFromTitle() const
{
	const UWorld* World = GetWorld();
	return InitialPieListenHostAddress && IsTitleWorld(World) && World->GetNetMode() == NM_Standalone;
}

void UOutlierGameInstance::RequestPieListenHostRejoin()
{
#if WITH_EDITOR
	FWorldContext* Context = GetWorldContext();
	if (IsTitleConnectionPending() || !ShouldRejoinPieListenHostFromTitle() || !GEngine || !Context
		|| !Context->TravelURL.IsEmpty() || Context->PendingNetGame || bTitleReturnPending)
	{
		return;
	}
	if (!IsPieListenHostReceivingOnPort(InitialPieListenHostAddress->GetPort()))
	{
		return;
	}

	PrepareForExplicitLeave();
	bTriedConnect = true;
	bPieListenJoinPending = true;
	PieListenJoinFailure = FText::GetEmpty();
	const FString HostAddress = InitialPieListenHostAddress->ToString(true);
	GEngine->SetClientTravel(GetWorld(), *HostAddress, TRAVEL_Absolute);
	OnTitleConnectionStatusChanged.Broadcast();
#endif
}

void UOutlierGameInstance::FailPieListenHostRejoin()
{
	bPieListenJoinPending = false;
	PieListenJoinFailure = LOCTEXT("PieJoinFailed", "호스트에 연결하지 못했습니다. 다시 시작을 눌러 주세요.");
	OnTitleConnectionStatusChanged.Broadcast();
}

bool UOutlierGameInstance::ConsumePieListenLobbyRequest(const UWorld* World)
{
	if (!bPieListenJoinPending || GetWorld() != World || !IsTitleWorld(World) || World->GetNetMode() != NM_Client)
	{
		return false;
	}

	bPieListenJoinPending = false;
	OnTitleConnectionStatusChanged.Broadcast();
	return true;
}

bool UOutlierGameInstance::ShouldStartIpListenHostFromTitle() const
{
	const UWorld* World = GetWorld();
	return (DoesProfileUseIpListen() || InitialPieListenPort > 0)
		&& IsTitleWorld(World) && World->GetNetMode() == NM_Standalone;
}

void UOutlierGameInstance::RequestIpListenHost()
{
	FWorldContext* Context = GetWorldContext();
	if (IsIpListenHostStarting() || !ShouldStartIpListenHostFromTitle() || !GEngine || !Context
		|| !Context->TravelURL.IsEmpty() || Context->PendingNetGame || bTitleReturnPending)
	{
		return;
	}

#if WITH_SERVER_CODE
	const FNetDriverDefinition* Definition = GEngine->NetDriverDefinitions.FindByPredicate(
		[](const FNetDriverDefinition& Entry) { return Entry.DefName == NAME_GameNetDriver; });
	if (!Definition || Definition->DriverClassName != IpNetDriverClass)
	{
		FailIpListenHost(LOCTEXT("InvalidDriver", "리슨 서버를 열려면 IP 네트워크 드라이버가 필요합니다."));
		return;
	}

	const FString TitleMapPackage = GetTitleMapPackage();
	FURL ListenUrl(&Context->LastURL, *TitleMapPackage, TRAVEL_Absolute);
	ListenUrl.AddOption(TEXT("listen"));
	if (InitialPieListenPort > 0)
	{
		ListenUrl.Port = InitialPieListenPort;
	}
	if (!ListenUrl.Valid || ListenUrl.Port <= 0 || ListenUrl.Port > MAX_uint16 || !GEngine->MakeSureMapNameIsValid(ListenUrl.Map))
	{
		FailIpListenHost(LOCTEXT("InvalidDestination", "타이틀 맵 또는 수신 포트 설정이 올바르지 않습니다."));
		return;
	}

	// 기존 월드에서 요청을 한 번 예약하고, 새 월드의 드라이버가 열렸을 때 결과를 확정한다.
	PendingIpListenPort = ListenUrl.Port;
	IpListenHostFailure = FText::GetEmpty();
	PrepareForExplicitLeave();
	bTriedConnect = true;
	GEngine->SetClientTravel(GetWorld(), *ListenUrl.ToString(), TRAVEL_Absolute);
	OnTitleConnectionStatusChanged.Broadcast();
#else
	FailIpListenHost(LOCTEXT("HostingUnavailable", "이 빌드는 리슨 서버를 열 수 없습니다."));
#endif
}

void UOutlierGameInstance::FinalizeIpListenHostAfterMapLoad(UWorld* LoadedWorld)
{
	const TSharedPtr<const FInternetAddr> Address = GetIpListenBindAddress(LoadedWorld);
	// 0.0.0.0과 ::는 유효한 수신 바인딩이다. 소켓과 실제 포트로 준비 상태를 판단한다.
	if (!IsTitleWorld(LoadedWorld) || !Address || Address->GetPort() != PendingIpListenPort)
	{
		const FText Reason = FText::Format(LOCTEXT("PortUnavailable", "UDP 포트 {0}에서 IP 리슨 서버를 열 수 없습니다."),
			FText::AsNumber(PendingIpListenPort, &FNumberFormattingOptions::DefaultNoGrouping()));
		if (LoadedWorld->GetNetMode() == NM_ListenServer)
		{
			// IpNetDriver가 다른 포트로 바인딩했으면 그 방을 닫고 타이틀에서 재시도한다.
			ReturnToMainMenu();
		}
		FailIpListenHost(Reason);
		return;
	}

	PendingIpListenPort = 0;
	UE_LOG(LogNet, Display, TEXT("[IpListenHost] Ready BindAddress=%s"), *Address->ToString(true));
	OnTitleConnectionStatusChanged.Broadcast();
	// 월드 로드가 완료되면 새 타이틀 위젯이 같은 시작 요청을 이어받는다.
	OnTitleLobbyConnectionReady.Broadcast(LoadedWorld);
}

void UOutlierGameInstance::FailIpListenHost(const FText& Reason)
{
	PendingIpListenPort = 0;
	IpListenHostFailure = FText::Format(LOCTEXT("Failed", "리슨 서버 시작 실패\n{0}"), Reason);
	UE_LOG(LogNet, Warning, TEXT("[IpListenHost] %s"), *Reason.ToString());
	OnTitleConnectionStatusChanged.Broadcast();
}

FText UOutlierGameInstance::GetTitleConnectionStatus() const
{
	if (!IsTitleWorld(GetWorld()) || IsTitleConnectionPending())
	{
		return FText::GetEmpty();
	}

	if (ShouldRejoinPieListenHostFromTitle())
	{
		return PieListenJoinFailure;
	}

	return ShouldStartIpListenHostFromTitle() ? IpListenHostFailure : FText::GetEmpty();
}

#undef LOCTEXT_NAMESPACE
