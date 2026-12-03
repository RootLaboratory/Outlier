#include "Drone/Partner/EmpTestActor.h"
#include "Logging/OutlierLog.h"
#include "Drone/Partner/EMPableComponent.h"
#include "Drone/Partner/EMPFrameBillboardActor.h"
#include "Drone/Partner/EMPGameplayTags.h"

AEmpTestActor::AEmpTestActor()
{
	PrimaryActorTick.bCanEverTick = false;
	bReplicates = true;

	EMPComponent = CreateDefaultSubobject<UEMPableComponent>(TEXT("EMPComponent"));
}

void AEmpTestActor::BeginPlay()
{
	Super::BeginPlay();

	if (HasAuthority() && EMPComponent)
	{
		EMPComponent->AddEMPTag(EMPGameplayTags::Target::EMPable());
	}
}

UEMPableComponent* AEmpTestActor::GetEMPableComponent() const
{
	return EMPComponent;
}

void AEmpTestActor::HandleEMPStarted(FGameplayTag EffectTag)
{
	OUTLIER_LOG(Partner, LogTemp, Log, TEXT("EMP started: %s Effect=%s"), *GetNameSafe(this), *EffectTag.ToString());
}

void AEmpTestActor::HandleEMPEnded(FGameplayTag EffectTag)
{
	OUTLIER_LOG(Partner, LogTemp, Log, TEXT("EMP ended: %s Effect=%s"), *GetNameSafe(this), *EffectTag.ToString());
}
