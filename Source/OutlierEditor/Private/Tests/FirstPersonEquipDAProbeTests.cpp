#if WITH_DEV_AUTOMATION_TESTS

#include "Animation/AnimInstance.h"
#include "Camera/CameraComponent.h"
#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/AutomationTest.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Shooter/Anim/FirstPersonProceduralAnimRuntime.h"
#include "Shooter/Anim/ProceduralAnimValues.h"
#include "Shooter/ShooterCharacter.h"
#include "Shooter/ShooterFirstPersonAnimInstance.h"
#include "Shooter/ShooterInventoryComponent.h"
#include "UObject/UnrealType.h"
#include "Weapon/RangedWeaponBase.h"
#include "Weapon/FirstPickupDiagnostics.h"

namespace
{
constexpr float ProbeStep = 1.0f / 60.0f;

enum class EProbeVariant : uint8
{
	ProceduralOff,
	NoBlend,
	Baseline,
	SourceDA,
	SourceHip
};

const TCHAR* VariantName(EProbeVariant Variant)
{
	switch (Variant)
	{
	case EProbeVariant::ProceduralOff: return TEXT("ProceduralOff");
	case EProbeVariant::NoBlend: return TEXT("NoBlend");
	case EProbeVariant::Baseline: return TEXT("Baseline");
	case EProbeVariant::SourceDA: return TEXT("SourceDA");
	case EProbeVariant::SourceHip: return TEXT("SourceHip");
	default: return TEXT("Unknown");
	}
}

struct FScopedEquipProbeWorld
{
	UWorld* World = nullptr;
	uint64 InitialFrameCounter = GFrameCounter;

	bool Initialize()
	{
		const FName WorldName = MakeUniqueObjectName(nullptr, UWorld::StaticClass(), NAME_None,
			EUniqueObjectNameOptions::GloballyUnique);
		FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
		World = UWorld::CreateWorld(EWorldType::Game, false, WorldName, GetTransientPackage());
		if (!World)
		{
			GEngine->DestroyWorldContext(World);
			return false;
		}
		World->AddToRoot();
		Context.SetCurrentWorld(World);
		World->SetGameInstance(NewObject<UGameInstance>(GEngine));
		if (!World->SetGameMode(FURL()))
		{
			return false;
		}
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		return true;
	}

	~FScopedEquipProbeWorld()
	{
		if (!World)
		{
			return;
		}
		if (World->HasBegunPlay())
		{
			World->BeginTearingDown();
			World->EndPlay(EEndPlayReason::Quit);
			GFrameCounter = InitialFrameCounter;
		}
		GEngine->ShutdownWorldNetDriver(World);
		World->DestroyWorld(true);
		World->SetPhysicsScene(nullptr);
		GEngine->DestroyWorldContext(World);
		World->RemoveFromRoot();
	}
};

void TickProbeWorld(UWorld* World)
{
	World->Tick(LEVELTICK_All, ProbeStep);
	++GFrameCounter;
}

struct FProbeSample
{
	int32 Frame = 0;
	float SwitchLowerAlpha = 0.0f;
	bool bIsEquipping = false;
	float HandGripGap = 0.0f;
	float IKGripGap = 0.0f;
	float HandStep = 0.0f;
	float HipStep = 0.0f;
	float WeaponRootStep = 0.0f;
	float RightHandIKStep = 0.0f;
	FVector Hand = FVector::ZeroVector;
	FVector Grip = FVector::ZeroVector;
	FVector Hip = FVector::ZeroVector;
	FVector WeaponRoot = FVector::ZeroVector;
	FVector RightHandIK = FVector::ZeroVector;

	// 프레임별 원인 분리용: 손/IK/총손 본, 그립 회전, 부착 상태, 슬롯·IK 가중치
	FRotator HandRot = FRotator::ZeroRotator;
	FVector HandIK = FVector::ZeroVector;
	FRotator HandIKRot = FRotator::ZeroRotator;
	FRotator GripRot = FRotator::ZeroRotator;
	FVector RightHand = FVector::ZeroVector;
	FVector GunBone = FVector::ZeroVector;
	FVector AttachSocket = FVector::ZeroVector;
	float WeaponToAttachSocketCm = 0.0f;
	// ik_hand_gun(무기 부착 본) 로컬 공간의 왼손 위치: 절차 오프셋과 무관하게 "총 기준 왼손"을 비교하기 위함
	FVector HandInGun = FVector::ZeroVector;
	FVector HandIKInGun = FVector::ZeroVector;
	float LeftHandFinalIKAlpha = 0.0f;
	float LeftHandReloadIKAlpha = 0.0f;
	float LeftHandFreeAlpha = 0.0f;
	float SlotWeight = 0.0f;
	float LeftHandIKAlpha = 0.0f;
	float WeaponPoseAlpha = 0.0f;
	FVector GripOffset = FVector::ZeroVector;
	bool bWeaponHidden = false;
	FName AttachParentBone = NAME_None;
};

FVector ComponentBoneOrZero(const USkeletalMeshComponent* Mesh, FName Bone)
{
	return Mesh->GetBoneIndex(Bone) != INDEX_NONE ? Mesh->GetSocketLocation(Bone) : FVector::ZeroVector;
}

bool CaptureSample(AShooterCharacter* Shooter, AWeaponBase* Weapon, int32 Frame,
	const FProbeSample* Previous, FProbeSample& OutSample)
{
	USkeletalMeshComponent* Arms = Shooter->GetFirstPersonMesh();
	USkeletalMeshComponent* WeaponMesh = Weapon->GetFirstPersonWeaponMesh();
	if (!Arms || !WeaponMesh || Arms->GetBoneIndex(TEXT("hand_l")) == INDEX_NONE ||
		Arms->GetBoneIndex(TEXT("ik_hand_l")) == INDEX_NONE ||
		!WeaponMesh->DoesSocketExist(Weapon->GetLeftHandIKSocketName()))
	{
		return false;
	}
	const UShooterFirstPersonAnimInstance* Anim = Cast<UShooterFirstPersonAnimInstance>(Arms->GetAnimInstance());
	const FStructProperty* RuntimeProperty = Anim
		? FindFProperty<FStructProperty>(Anim->GetClass(), TEXT("ViewModelProceduralRuntime"))
		: nullptr;
	const FFirstPersonProceduralAnimRuntime* Runtime = RuntimeProperty
		? RuntimeProperty->ContainerPtrToValuePtr<FFirstPersonProceduralAnimRuntime>(Anim)
		: nullptr;
	if (!Anim || !Runtime)
	{
		return false;
	}
	OutSample.Frame = Frame;
	const FTransform HandTransform = Arms->GetSocketTransform(TEXT("hand_l"), RTS_World);
	const FTransform HandIKTransform = Arms->GetSocketTransform(TEXT("ik_hand_l"), RTS_World);
	const FTransform GripTransform = WeaponMesh->GetSocketTransform(Weapon->GetLeftHandIKSocketName(), RTS_World);
	OutSample.Hand = HandTransform.GetLocation();
	OutSample.HandRot = HandTransform.Rotator();
	OutSample.HandIK = HandIKTransform.GetLocation();
	OutSample.HandIKRot = HandIKTransform.Rotator();
	OutSample.Grip = GripTransform.GetLocation();
	OutSample.GripRot = GripTransform.Rotator();
	OutSample.HandGripGap = FVector::Distance(OutSample.Hand, OutSample.Grip);
	OutSample.IKGripGap = FVector::Distance(OutSample.HandIK, OutSample.Grip);
	OutSample.RightHand = ComponentBoneOrZero(Arms, TEXT("hand_r"));
	OutSample.GunBone = ComponentBoneOrZero(Arms, TEXT("ik_hand_gun"));
	if (Arms->GetBoneIndex(TEXT("ik_hand_gun")) != INDEX_NONE)
	{
		const FTransform GunTransform = Arms->GetSocketTransform(TEXT("ik_hand_gun"), RTS_World);
		OutSample.HandInGun = GunTransform.InverseTransformPositionNoScale(OutSample.Hand);
		OutSample.HandIKInGun = GunTransform.InverseTransformPositionNoScale(OutSample.HandIK);
	}
	OutSample.LeftHandFinalIKAlpha = Runtime->LeftHandFinalIKAlpha;
	OutSample.LeftHandReloadIKAlpha = Runtime->LeftHandReloadIKAlpha;
	OutSample.LeftHandFreeAlpha = Runtime->LeftHandFreeAlpha;
	OutSample.bWeaponHidden = WeaponMesh->bHiddenInGame;
	const FName AttachSocketName = WeaponMesh->GetAttachSocketName();
	if (WeaponMesh->GetAttachParent() == Arms && Arms->DoesSocketExist(AttachSocketName))
	{
		OutSample.AttachParentBone = Arms->GetSocketBoneName(AttachSocketName);
		OutSample.AttachSocket = Arms->GetSocketLocation(AttachSocketName);
		OutSample.WeaponToAttachSocketCm = FVector::Distance(
			WeaponMesh->GetComponentLocation(),
			(WeaponMesh->GetRelativeTransform() * Arms->GetSocketTransform(AttachSocketName, RTS_World)).GetLocation());
	}
	OutSample.SlotWeight = Anim->GetSlotMontageGlobalWeight(TEXT("UpperBody"));
	OutSample.LeftHandIKAlpha = Runtime->LeftHandIKAlpha;
	OutSample.WeaponPoseAlpha = Runtime->WeaponPoseAlpha;
	OutSample.GripOffset = Runtime->LeftHandGripOffsetLoc;
	OutSample.HandStep = Previous ? FVector::Distance(Previous->Hand, OutSample.Hand) : 0.0f;
	OutSample.Hip = Runtime->HipPoseLoc;
	OutSample.WeaponRoot = Runtime->WeaponRootLocOffset;
	OutSample.RightHandIK = Runtime->RightHandIKLocOffset;
	OutSample.HipStep = Previous ? FVector::Distance(Previous->Hip, OutSample.Hip) : 0.0f;
	OutSample.WeaponRootStep = Previous ? FVector::Distance(Previous->WeaponRoot, OutSample.WeaponRoot) : 0.0f;
	OutSample.RightHandIKStep = Previous ? FVector::Distance(Previous->RightHandIK, OutSample.RightHandIK) : 0.0f;
	// 1P Equip은 몽타주가 없으므로 실제 Procedural Lower/Raise 진행값을 기록한다.
	OutSample.SwitchLowerAlpha = Shooter->GetFirstPersonSwitchLowerAlpha();
	OutSample.bIsEquipping = Shooter->GetActionLock() == EShooterActionLock::Equip;
	return FMath::IsFinite(OutSample.HandGripGap) && FMath::IsFinite(OutSample.IKGripGap);
}

void ApplyVariant(UProceduralAnimValues* Destination, const UProceduralAnimValues* Source, EProbeVariant Variant)
{
	if (Variant == EProbeVariant::SourceDA)
	{
		Destination->WeaponValues = Source->WeaponValues;
		Destination->RecoilValues = Source->RecoilValues;
		return;
	}
	FWeaponValues& To = Destination->WeaponValues;
	const FWeaponValues& From = Source->WeaponValues;
	switch (Variant)
	{
	case EProbeVariant::SourceHip:
		To.HipPoseLoc = From.HipPoseLoc;
		To.HipPoseRot = From.HipPoseRot;
		break;
	default:
		break;
	}
}

bool RunProbeCase(FAutomationTestBase& Test, EWeaponType SourceType, EProbeVariant Variant,
	TArray<FProbeSample>& OutSamples)
{
	FScopedEquipProbeWorld Fixture;
	if (!Fixture.Initialize())
	{
		Test.AddError(TEXT("Could not initialize the transient Shooter world"));
		return false;
	}
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PistolClass = LoadClass<ARangedWeaponBase>(nullptr,
		TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"));
	UClass* RifleClass = LoadClass<ARangedWeaponBase>(nullptr,
		TEXT("/Game/Blueprints/Weapon/BP_Rifle.BP_Rifle_C"));
	if (!ShooterClass || !PistolClass || !RifleClass)
	{
		Test.AddError(TEXT("Shooter, pistol or rifle Blueprint could not be loaded"));
		return false;
	}
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(ShooterClass,
		FTransform::Identity, SpawnParameters);
	APlayerController* Controller = Fixture.World->SpawnActor<APlayerController>();
	ARangedWeaponBase* Pistol = Fixture.World->SpawnActor<ARangedWeaponBase>(PistolClass,
		FTransform::Identity, SpawnParameters);
	ARangedWeaponBase* Rifle = Fixture.World->SpawnActor<ARangedWeaponBase>(RifleClass,
		FTransform::Identity, SpawnParameters);
	if (!Shooter || !Controller || !Pistol || !Rifle)
	{
		Test.AddError(TEXT("Shooter fixture actors could not be spawned"));
		return false;
	}
	Controller->Possess(Shooter);
	Controller->SetAsLocalPlayerController();
	Controller->SetControlRotation(FRotator::ZeroRotator);
	Shooter->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	// Rifle은 Suit 상태에서만 사용하는 현재 계약에 맞춰 두 방향의 교체를 측정한다.
	// 초기 소유자 Raise도 서버 ActionLock보다 늦게 끝날 수 있으므로 실제 Tick으로 기다린다.
	if (!Shooter->SetSuitPresentation(true))
	{
		Test.AddError(TEXT("Equip probe requires Suit presentation for the rifle"));
		return false;
	}
	for (int32 Frame = 0; Frame < 360 && Shooter->IsWeaponEquipInputBlocked(); ++Frame)
	{
		TickProbeWorld(Fixture.World);
	}
	USkeletalMeshComponent* Arms = Shooter->GetFirstPersonMesh();
	if (Arms && !Arms->GetAnimInstance())
	{
		Arms->InitAnim(true);
	}
	if (!Shooter->IsLocallyControlled() || !Arms || !Arms->GetAnimInstance())
	{
		Test.AddError(FString::Printf(TEXT("Shooter requires a locally controlled first-person AnimInstance: Local=%d Mesh=%s Anim=%s"),
			Shooter->IsLocallyControlled() ? 1 : 0, *GetNameSafe(Arms),
			*GetNameSafe(Arms ? Arms->GetAnimInstance() : nullptr)));
		return false;
	}
	Arms->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	// IK 본 베이크 소스 결정용: 가상 본(VB hand_gun 등)의 소스/타깃 본을 기록
	if (Arms->GetSkeletalMeshAsset() && Arms->GetSkeletalMeshAsset()->GetSkeleton())
	{
		for (const FVirtualBone& VirtualBone : Arms->GetSkeletalMeshAsset()->GetSkeleton()->GetVirtualBones())
		{
			Test.AddInfo(FString::Printf(TEXT("VirtualBone %s: Source=%s Target=%s"),
				*VirtualBone.VirtualBoneName.ToString(), *VirtualBone.SourceBoneName.ToString(),
				*VirtualBone.TargetBoneName.ToString()));
		}
	}
	ARangedWeaponBase* Source = SourceType == EWeaponType::Pistol ? Pistol : Rifle;
	ARangedWeaponBase* Target = SourceType == EWeaponType::Pistol ? Rifle : Pistol;
	// 아직 장착 전인 무기는 Owner가 없어 공통 DA를 반환한다. 곧 적용할 presentation의 DA를 먼저 읽는다.
	const FName StateDAPropertyName = Shooter->GetAppliedPresentation() == EShooterPresentation::Suit
		? FName(TEXT("SuitProceduralValues")) : FName(TEXT("PreSuitProceduralValues"));
	const auto ReadPresentationDA = [StateDAPropertyName](const AWeaponBase* Weapon)
	{
		const FObjectProperty* Property = FindFProperty<FObjectProperty>(Weapon->GetClass(), StateDAPropertyName);
		const UProceduralAnimValues* StateDA = Property
			? Cast<UProceduralAnimValues>(Property->GetObjectPropertyValue_InContainer(Weapon)) : nullptr;
		return StateDA ? StateDA : Weapon->GetFirstPersonProceduralValues();
	};
	const UProceduralAnimValues* SourceDA = ReadPresentationDA(Source);
	const UProceduralAnimValues* TargetDA = ReadPresentationDA(Target);
	if (!SourceDA || !TargetDA)
	{
		Test.AddError(TEXT("Weapon fixture has no first-person procedural DA"));
		return false;
	}
	if (Variant != EProbeVariant::Baseline)
	{
		UProceduralAnimValues* Override = DuplicateObject<UProceduralAnimValues>(TargetDA, Target);
		Override->SetFlags(RF_Transient);
		ApplyVariant(Override, SourceDA, Variant);
		FObjectProperty* Property = FindFProperty<FObjectProperty>(Target->GetClass(),
			StateDAPropertyName);
		if (!Property)
		{
			Test.AddError(TEXT("Weapon DA property was not found"));
			return false;
		}
		Property->SetObjectPropertyValue_InContainer(Target, Override);
	}
	UShooterInventoryComponent* Inventory = Shooter->GetInventoryComponent();
	if (!Inventory)
	{
		Test.AddError(TEXT("Shooter inventory is missing"));
		return false;
	}
	Inventory->HandleEquipWeapon(Source);
	if (Shooter->GetCurrentWeapon() != Source)
	{
		Test.AddError(FString::Printf(TEXT("Shooter could not equip the source weapon: Weapon=%s Dead=%d SuitBlocked=%d EquipBlocked=%d Lock=%d Presentation=%d"),
			*GetNameSafe(Source), Shooter->IsDead(), Shooter->IsSuitTransitionBlocked(),
			Shooter->IsWeaponEquipInputBlocked(), static_cast<int32>(Shooter->GetActionLock()),
			static_cast<int32>(Shooter->GetAppliedPresentation())));
		return false;
	}
	for (int32 Frame = 0; Frame < 360 && Shooter->IsWeaponEquipInputBlocked(); ++Frame)
	{
		TickProbeWorld(Fixture.World);
	}
	if (Shooter->IsWeaponEquipInputBlocked())
	{
		Test.AddError(TEXT("Source Equip did not finish"));
		return false;
	}
	for (int32 Frame = 0; Frame < 15; ++Frame)
	{
		TickProbeWorld(Fixture.World);
	}
	FProbeSample BeforeSwitch;
	if (!CaptureSample(Shooter, Source, -1, nullptr, BeforeSwitch))
	{
		Test.AddError(TEXT("Source pose could not be sampled before switching weapons"));
		return false;
	}
	Inventory->HandleEquipWeapon(Target);
	if (Shooter->GetCurrentWeapon() != Target || Shooter->GetActionLock() != EShooterActionLock::Equip)
	{
		Test.AddError(TEXT("Shooter did not start the target Equip"));
		return false;
	}
	Target->GetFirstPersonWeaponMesh()->VisibilityBasedAnimTickOption =
		EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	int32 PostEquipFrames = 0;
	for (int32 Frame = 0; Frame < 360; ++Frame)
	{
		TickProbeWorld(Fixture.World);
		FProbeSample Sample;
		if (!CaptureSample(Shooter, Target, Frame, OutSamples.IsEmpty() ? &BeforeSwitch : &OutSamples.Last(), Sample))
		{
			Test.AddError(TEXT("Finalized hand/IK/grip transforms could not be sampled"));
			return false;
		}
		OutSamples.Add(Sample);
		if (Shooter->GetActionLock() == EShooterActionLock::Equip)
		{
			PostEquipFrames = 0;
		}
		else if (++PostEquipFrames >= 20)
		{
			break;
		}
	}
	if (OutSamples.IsEmpty() || Shooter->IsActionLocked())
	{
		Test.AddError(TEXT("Target Equip did not produce a complete sample sequence"));
		return false;
	}
	return true;
}

FString TransformJson(const FTransform& Transform)
{
	const FVector L = Transform.GetLocation();
	const FQuat Q = Transform.GetRotation();
	return FString::Printf(TEXT("{\"loc\":[%.4f,%.4f,%.4f],\"quat\":[%.6f,%.6f,%.6f,%.6f]}"),
		L.X, L.Y, L.Z, Q.X, Q.Y, Q.Z, Q.W);
}

// Equip 재생성용: 정착된 평상시 포즈에서 카메라/팔 컴포넌트/전체 본/무기 변환을 JSON으로 덤프
bool DumpSettledFraming(FAutomationTestBase& Test, EWeaponType WeaponType, bool bProceduralOff, FString& OutJson)
{
	FScopedEquipProbeWorld Fixture;
	if (!Fixture.Initialize())
	{
		Test.AddError(TEXT("Could not initialize the transient Shooter world"));
		return false;
	}
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* WeaponClass = LoadClass<ARangedWeaponBase>(nullptr, WeaponType == EWeaponType::Pistol
		? TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C")
		: TEXT("/Game/Blueprints/Weapon/BP_Rifle.BP_Rifle_C"));
	if (!ShooterClass || !WeaponClass)
	{
		Test.AddError(TEXT("Shooter or weapon Blueprint could not be loaded"));
		return false;
	}
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(ShooterClass, FTransform::Identity, SpawnParameters);
	APlayerController* Controller = Fixture.World->SpawnActor<APlayerController>();
	ARangedWeaponBase* Weapon = Fixture.World->SpawnActor<ARangedWeaponBase>(WeaponClass, FTransform::Identity, SpawnParameters);
	if (!Shooter || !Controller || !Weapon)
	{
		Test.AddError(TEXT("Framing fixture actors could not be spawned"));
		return false;
	}
	Controller->Possess(Shooter);
	Controller->SetAsLocalPlayerController();
	Controller->SetControlRotation(FRotator::ZeroRotator);
	Shooter->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	const bool bSuit = WeaponType == EWeaponType::Rifle;
	if (bSuit && !Test.TestTrue(TEXT("Rifle framing uses the authored Suit presentation"), Shooter->SetSuitPresentation(true)))
	{
		return false;
	}
	USkeletalMeshComponent* Arms = Shooter->GetFirstPersonMesh();
	if (Arms && !Arms->GetAnimInstance())
	{
		Arms->InitAnim(true);
	}
	UCameraComponent* Camera = Shooter->GetFirstPersonCameraComponent();
	if (!Arms || !Arms->GetAnimInstance() || !Camera)
	{
		Test.AddError(TEXT("Framing fixture requires first-person arms, AnimInstance and camera"));
		return false;
	}
	Arms->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	Shooter->GetInventoryComponent()->HandleEquipWeapon(Weapon);
	Weapon->GetFirstPersonWeaponMesh()->VisibilityBasedAnimTickOption =
		EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	for (int32 Frame = 0; Frame < 360 && Shooter->IsActionLocked(); ++Frame)
	{
		TickProbeWorld(Fixture.World);
	}
	for (int32 Frame = 0; Frame < 90; ++Frame)
	{
		TickProbeWorld(Fixture.World);
	}

	const FTransform ArmsWorld = Arms->GetComponentTransform();
	const auto ToArms = [&ArmsWorld](const FTransform& World) { return World.GetRelativeTransform(ArmsWorld); };
	USkeletalMeshComponent* WeaponMesh = Weapon->GetFirstPersonWeaponMesh();
	const FBoxSphereBounds WeaponLocalBounds = WeaponMesh->CalcBounds(FTransform::Identity);

	const UShooterFirstPersonAnimInstance* Anim = Cast<UShooterFirstPersonAnimInstance>(Arms->GetAnimInstance());
	const FStructProperty* RuntimeProperty = Anim
		? FindFProperty<FStructProperty>(Anim->GetClass(), TEXT("ViewModelProceduralRuntime"))
		: nullptr;
	const FFirstPersonProceduralAnimRuntime* Runtime = RuntimeProperty
		? RuntimeProperty->ContainerPtrToValuePtr<FFirstPersonProceduralAnimRuntime>(Anim)
		: nullptr;

	TArray<FString> Bones;
	for (int32 BoneIndex = 0; BoneIndex < Arms->GetNumBones(); ++BoneIndex)
	{
		Bones.Add(FString::Printf(TEXT("\"%s\":%s"), *Arms->GetBoneName(BoneIndex).ToString(),
			*TransformJson(Arms->GetBoneTransform(BoneIndex, FTransform::Identity))));
	}
	const FName GripSocket = Weapon->GetLeftHandIKSocketName();
	OutJson = FString::Printf(
		TEXT("{\"weapon\":\"%s\",\"outfit\":\"%s\",\"proceduralOff\":%s,")
		TEXT("\"cameraInArms\":%s,\"cameraFov\":%.3f,\"firstPersonFov\":%.3f,\"firstPersonFovEnabled\":%s,\"aspectRatio\":%.4f,")
		TEXT("\"armsWorld\":%s,\"weaponMeshInArms\":%s,\"weaponAttachSocket\":\"%s\",\"weaponAttachBone\":\"%s\",")
		TEXT("\"weaponLocalBoundsOrigin\":[%.3f,%.3f,%.3f],\"weaponLocalBoundsExtent\":[%.3f,%.3f,%.3f],")
		TEXT("\"gripSocketInArms\":%s,\"hipPoseLoc\":[%.4f,%.4f,%.4f],\"hipPoseRot\":[%.4f,%.4f,%.4f],")
		TEXT("\"bones\":{%s}}"),
		WeaponType == EWeaponType::Pistol ? TEXT("Pistol") : TEXT("Rifle"), bSuit ? TEXT("Suit") : TEXT("Workwear"),
		bProceduralOff ? TEXT("true") : TEXT("false"),
		*TransformJson(ToArms(Camera->GetComponentTransform())), Camera->FieldOfView, Camera->FirstPersonFieldOfView,
		Camera->bEnableFirstPersonFieldOfView ? TEXT("true") : TEXT("false"), Camera->AspectRatio,
		*TransformJson(ArmsWorld), *TransformJson(ToArms(WeaponMesh->GetComponentTransform())),
		*WeaponMesh->GetAttachSocketName().ToString(), *Arms->GetSocketBoneName(WeaponMesh->GetAttachSocketName()).ToString(),
		WeaponLocalBounds.Origin.X, WeaponLocalBounds.Origin.Y, WeaponLocalBounds.Origin.Z,
		WeaponLocalBounds.BoxExtent.X, WeaponLocalBounds.BoxExtent.Y, WeaponLocalBounds.BoxExtent.Z,
		*TransformJson(WeaponMesh->DoesSocketExist(GripSocket) ? ToArms(WeaponMesh->GetSocketTransform(GripSocket, RTS_World)) : FTransform::Identity),
		Runtime ? Runtime->HipPoseLoc.X : 0.0, Runtime ? Runtime->HipPoseLoc.Y : 0.0, Runtime ? Runtime->HipPoseLoc.Z : 0.0,
		Runtime ? Runtime->HipPoseRot.Pitch : 0.0, Runtime ? Runtime->HipPoseRot.Yaw : 0.0, Runtime ? Runtime->HipPoseRot.Roll : 0.0,
		*FString::Join(Bones, TEXT(",")));
	return true;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierFirstPersonEquipDAProbeTest,
	"Outlier.Animation.FP.EquipDAProbe",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierFirstPersonEquipDAProbeTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (const IConsoleVariable* ForceOff = IConsoleManager::Get().FindConsoleVariable(
		TEXT("outlier.FPAnimForceProceduralOff")))
	{
		if (ForceOff->GetInt() != 0)
		{
			AddError(TEXT("Set outlier.FPAnimForceProceduralOff 0 before running this probe"));
			return false;
		}
	}
	IConsoleVariable* BlendDuration = IConsoleManager::Get().FindConsoleVariable(
		TEXT("outlier.FPAnimWeaponSwitchBlendDuration"));
	if (!BlendDuration || BlendDuration->GetFloat() <= 0.0f)
	{
		AddError(TEXT("Weapon switch blend duration must be positive before running this probe"));
		return false;
	}
	const float OriginalBlendDuration = BlendDuration->GetFloat();
	IConsoleVariable* ForceProceduralOff = IConsoleManager::Get().FindConsoleVariable(
		TEXT("outlier.FPAnimForceProceduralOff"));
	TArray<FString> CsvLines;
	CsvLines.Add(TEXT("Direction,Variant,Frame,SwitchLowerAlpha,EquipState,HandGripGapCm,IKGripGapCm,HandStepCm,HipStepCm,WeaponRootStepCm,RightHandIKStepCm,HandX,HandY,HandZ,GripX,GripY,GripZ,")
		TEXT("SlotWeight,LeftHandIKAlpha,WeaponPoseAlpha,WeaponHidden,AttachBone,WeaponToAttachSocketCm,")
		TEXT("HandPitch,HandYaw,HandRoll,HandIKX,HandIKY,HandIKZ,HandIKPitch,HandIKYaw,HandIKRoll,GripPitch,GripYaw,GripRoll,")
		TEXT("RightHandX,RightHandY,RightHandZ,GunBoneX,GunBoneY,GunBoneZ,AttachSocketX,AttachSocketY,AttachSocketZ,")
		TEXT("HandInGunX,HandInGunY,HandInGunZ,HandIKInGunX,HandIKInGunY,HandIKInGunZ,LeftHandFinalIKAlpha,LeftHandFreeAlpha,LeftHandReloadIKAlpha"));
	for (EWeaponType SourceType : {EWeaponType::Pistol, EWeaponType::Rifle})
	{
		const TCHAR* Direction = SourceType == EWeaponType::Pistol ? TEXT("PistolToRifle") : TEXT("RifleToPistol");
		TArray<FProbeSample> ProceduralOff;
		TArray<FProbeSample> Baseline;
		TArray<FProbeSample> NoBlend;
		for (EProbeVariant Variant : {EProbeVariant::ProceduralOff, EProbeVariant::NoBlend,
			EProbeVariant::Baseline, EProbeVariant::SourceDA, EProbeVariant::SourceHip})
		{
			if (Variant == EProbeVariant::ProceduralOff && !ForceProceduralOff)
			{
				continue;
			}
			TArray<FProbeSample> Samples;
			const bool bNoBlend = Variant == EProbeVariant::NoBlend;
			BlendDuration->Set(bNoBlend ? 0.0f : OriginalBlendDuration, ECVF_SetByCode);
			if (Variant == EProbeVariant::ProceduralOff)
			{
				ForceProceduralOff->Set(1, ECVF_SetByCode);
			}
			const bool bCaseSucceeded = RunProbeCase(*this, SourceType, Variant, Samples);
			BlendDuration->Set(OriginalBlendDuration, ECVF_SetByCode);
			if (ForceProceduralOff)
			{
				ForceProceduralOff->Set(0, ECVF_SetByCode);
			}
			if (!bCaseSucceeded)
			{
				return false;
			}
			if (Variant == EProbeVariant::Baseline && !NoBlend.IsEmpty())
			{
				// 교체 블렌드는 절차 포즈 채널을 유지한다. 왼손의 최종 월드 이동은
				// 새 무기의 그립 IK도 포함하므로 NoBlend보다 작아야 하는 값이 아니다.
				TestTrue(FString::Printf(TEXT("%s retains the first-frame procedural pose"), Direction),
					FMath::IsNearlyZero(Samples[0].HipStep)
					&& FMath::IsNearlyZero(Samples[0].WeaponRootStep)
					&& FMath::IsNearlyZero(Samples[0].RightHandIKStep));
				if (!TestEqual(TEXT("Blended and unblended probes cover the same frames"), Samples.Num(), NoBlend.Num()))
				{
					return false;
				}
				for (int32 Index = 0; Index < Samples.Num(); ++Index)
				{
					TestEqual(TEXT("Pose blending preserves hand-to-grip convergence"), Samples[Index].HandGripGap, NoBlend[Index].HandGripGap);
					TestEqual(TEXT("Pose blending preserves IK-to-grip convergence"), Samples[Index].IKGripGap, NoBlend[Index].IKGripGap);
				}
				TestTrue(FString::Printf(TEXT("%s blended first-frame Hip step"), Direction),
					Samples[0].HipStep <= NoBlend[0].HipStep + 0.01f);
				TestTrue(FString::Printf(TEXT("%s blended first-frame WeaponRoot step"), Direction),
					Samples[0].WeaponRootStep <= NoBlend[0].WeaponRootStep + 0.01f);
				TestTrue(FString::Printf(TEXT("%s blended first-frame right-hand IK step"), Direction),
					Samples[0].RightHandIKStep <= NoBlend[0].RightHandIKStep + 0.01f);
				TestTrue(FString::Printf(TEXT("%s reaches unblended Hip target"), Direction),
					FVector::Distance(Samples.Last().Hip, NoBlend.Last().Hip) < 0.05f);
				TestTrue(FString::Printf(TEXT("%s reaches unblended WeaponRoot target"), Direction),
					FVector::Distance(Samples.Last().WeaponRoot, NoBlend.Last().WeaponRoot) < 0.05f);
				TestTrue(FString::Printf(TEXT("%s reaches unblended right-hand IK target"), Direction),
					FVector::Distance(Samples.Last().RightHandIK, NoBlend.Last().RightHandIK) < 0.05f);
			}
			float MaxGap = 0.0f;
			float MaxHandStep = 0.0f;
			float MaxBaselineHandDelta = 0.0f;
			float SettledGapSum = 0.0f;
			float MaxEquipRightHandGunGap = 0.0f;
			float MaxEquipHandInGunDelta = 0.0f;
			float MaxEquipHandIKInGunDelta = 0.0f;
			float MaxEquipIKHandGap = 0.0f;
			int32 ActiveEquipFrames = 0;
			const float SettledRightHandGunGap = FVector::Distance(Samples.Last().RightHand, Samples.Last().GunBone);
			for (int32 Index = 0; Index < Samples.Num(); ++Index)
			{
				const FProbeSample& Sample = Samples[Index];
				if (Sample.bIsEquipping)
				{
					++ActiveEquipFrames;
					MaxEquipRightHandGunGap = FMath::Max(MaxEquipRightHandGunGap,
						FVector::Distance(Sample.RightHand, Sample.GunBone));
					MaxEquipIKHandGap = FMath::Max(MaxEquipIKHandGap, FVector::Distance(Sample.HandIK, Sample.Hand));
					// 1P 몽타주가 없는 장착 진행 구간에서 Procedural OFF 기준과 총 기준 손 위치를 비교한다.
					if (ProceduralOff.IsValidIndex(Index) && ProceduralOff[Index].bIsEquipping)
					{
						MaxEquipHandInGunDelta = FMath::Max(MaxEquipHandInGunDelta,
							FVector::Distance(Sample.HandInGun, ProceduralOff[Index].HandInGun));
						MaxEquipHandIKInGunDelta = FMath::Max(MaxEquipHandIKInGunDelta,
							FVector::Distance(Sample.HandIKInGun, ProceduralOff[Index].HandInGun));
					}
				}
				MaxGap = FMath::Max(MaxGap, Sample.HandGripGap);
				MaxHandStep = FMath::Max(MaxHandStep, Sample.HandStep);
				if (Baseline.IsValidIndex(Index))
				{
					MaxBaselineHandDelta = FMath::Max(MaxBaselineHandDelta,
						FVector::Distance(Sample.Hand, Baseline[Index].Hand));
				}
				if (Index >= Samples.Num() - 20)
				{
					SettledGapSum += Sample.HandGripGap;
				}
				CsvLines.Add(FString::Printf(TEXT("%s,%s,%d,%.4f,%d,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,")
					TEXT("%.4f,%.4f,%.4f,%d,%s,%.4f,")
					TEXT("%.3f,%.3f,%.3f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,")
					TEXT("%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,")
					TEXT("%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f"),
					Direction, VariantName(Variant), Sample.Frame, Sample.SwitchLowerAlpha,
					Sample.bIsEquipping ? 1 : 0, Sample.HandGripGap, Sample.IKGripGap,
					Sample.HandStep, Sample.HipStep, Sample.WeaponRootStep, Sample.RightHandIKStep,
					Sample.Hand.X, Sample.Hand.Y, Sample.Hand.Z,
					Sample.Grip.X, Sample.Grip.Y, Sample.Grip.Z,
					Sample.SlotWeight, Sample.LeftHandIKAlpha, Sample.WeaponPoseAlpha, Sample.bWeaponHidden ? 1 : 0,
					*Sample.AttachParentBone.ToString(), Sample.WeaponToAttachSocketCm,
					Sample.HandRot.Pitch, Sample.HandRot.Yaw, Sample.HandRot.Roll,
					Sample.HandIK.X, Sample.HandIK.Y, Sample.HandIK.Z,
					Sample.HandIKRot.Pitch, Sample.HandIKRot.Yaw, Sample.HandIKRot.Roll,
					Sample.GripRot.Pitch, Sample.GripRot.Yaw, Sample.GripRot.Roll,
					Sample.RightHand.X, Sample.RightHand.Y, Sample.RightHand.Z,
					Sample.GunBone.X, Sample.GunBone.Y, Sample.GunBone.Z,
					Sample.AttachSocket.X, Sample.AttachSocket.Y, Sample.AttachSocket.Z,
					Sample.HandInGun.X, Sample.HandInGun.Y, Sample.HandInGun.Z,
					Sample.HandIKInGun.X, Sample.HandIKInGun.Y, Sample.HandIKInGun.Z,
					Sample.LeftHandFinalIKAlpha, Sample.LeftHandFreeAlpha, Sample.LeftHandReloadIKAlpha));
			}
			TestTrue(FString::Printf(TEXT("%s %s samples the Procedural Equip window"), Direction, VariantName(Variant)), ActiveEquipFrames > 0);
			AddInfo(FString::Printf(TEXT("%s %s: frames=%d max grip gap=%.2f cm, settled gap=%.2f cm, max hand step=%.2f cm, max hand deviation from baseline=%.2f cm, equip right-hand/gun gap=%.2f cm (settled %.2f cm), equip left-hand-in-gun delta vs ProceduralOff=%.2f cm, ik_hand_l-in-gun delta=%.2f cm, equip ik_hand_l/hand_l gap=%.2f cm"),
				Direction, VariantName(Variant), Samples.Num(), MaxGap,
				SettledGapSum / 20.0f, MaxHandStep, MaxBaselineHandDelta,
				MaxEquipRightHandGunGap, SettledRightHandGunGap, MaxEquipHandInGunDelta, MaxEquipHandIKInGunDelta,
				MaxEquipIKHandGap));
			if (Variant != EProbeVariant::ProceduralOff)
			{
				for (const FProbeSample& Sample : Samples)
				{
					TestEqual(TEXT("Final IK follows ordinary grip IK through Raise"),
						Sample.LeftHandFinalIKAlpha, Sample.LeftHandIKAlpha);
					// Reload 복귀 중 남아 있는 action IK도 free-hand 목표의 보완 가중치에 포함된다.
					TestTrue(TEXT("Free-hand target complements grip and reload IK"),
						FMath::IsNearlyEqual(Sample.LeftHandFreeAlpha,
							1.0f - FMath::Clamp(Sample.LeftHandIKAlpha + Sample.LeftHandReloadIKAlpha, 0.0f, 1.0f)));
					if (Sample.bIsEquipping && Sample.WeaponPoseAlpha > 0.999f)
					{
						TestTrue(TEXT("Settled weapon pose retains its grip during Equip"), Sample.LeftHandIKAlpha > 0.99f);
					}
				}
			}
			if (Variant == EProbeVariant::ProceduralOff)
			{
				ProceduralOff = MoveTemp(Samples);
			}
			else if (Variant == EProbeVariant::Baseline)
			{
				Baseline = MoveTemp(Samples);
			}
			else if (Variant == EProbeVariant::NoBlend)
			{
				NoBlend = MoveTemp(Samples);
			}
		}
	}
	const FString OutputPath = FPaths::ProjectSavedDir() / TEXT("ProceduralAnimExports") /
		FString::Printf(TEXT("EquipDAProbe_%s.csv"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
	if (!FFileHelper::SaveStringArrayToFile(CsvLines, *OutputPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		AddError(FString::Printf(TEXT("Could not save Equip DA probe CSV: %s"), *OutputPath));
		return false;
	}
	AddInfo(FString::Printf(TEXT("Frame samples: %s"), *OutputPath));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierFirstPersonFramingDumpTest,
	"Outlier.Animation.FP.FramingDump",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FOutlierFirstPersonFramingDumpTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	IConsoleVariable* ForceProceduralOff = IConsoleManager::Get().FindConsoleVariable(
		TEXT("outlier.FPAnimForceProceduralOff"));
	if (!ForceProceduralOff)
	{
		AddError(TEXT("outlier.FPAnimForceProceduralOff is not registered"));
		return false;
	}
	IConsoleVariable* EyeAlign = IConsoleManager::Get().FindConsoleVariable(TEXT("outlier.FPViewModelEyeAlign"));
	if (!EyeAlign)
	{
		AddError(TEXT("outlier.FPViewModelEyeAlign is not registered"));
		return false;
	}
	TArray<FString> Entries;
	for (bool bEyeAlign : {false, true})
	{
		for (EWeaponType WeaponType : {EWeaponType::Rifle, EWeaponType::Pistol})
		{
			for (bool bProceduralOff : {true, false})
			{
				ForceProceduralOff->Set(bProceduralOff ? 1 : 0, ECVF_SetByCode);
				EyeAlign->Set(bEyeAlign ? 1 : 0, ECVF_SetByCode);
				FString Json;
				const bool bSucceeded = DumpSettledFraming(*this, WeaponType, bProceduralOff, Json);
				ForceProceduralOff->Set(0, ECVF_SetByCode);
				EyeAlign->Set(0, ECVF_SetByCode);
				if (!bSucceeded)
				{
					return false;
				}
				Entries.Add(FString::Printf(TEXT("{\"eyeAlign\":%s,"), bEyeAlign ? TEXT("true") : TEXT("false")) + Json.Mid(1));
			}
		}
	}
	const FString OutputPath = FPaths::ProjectSavedDir() / TEXT("ProceduralAnimExports") /
		FString::Printf(TEXT("FPFraming_%s.json"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
	if (!FFileHelper::SaveStringToFile(TEXT("[") + FString::Join(Entries, TEXT(",")) + TEXT("]"), *OutputPath,
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		AddError(FString::Printf(TEXT("Could not save framing dump: %s"), *OutputPath));
		return false;
	}
	AddInfo(FString::Printf(TEXT("Framing dump: %s"), *OutputPath));
	return true;
}

namespace
{
bool RunFirstPickupTest(FAutomationTestBase& Test, int32 Mode)
{
	IConsoleVariable* Probe = IConsoleManager::Get().FindConsoleVariable(TEXT("outlier.FPFirstPickupTest"));
	if (!Probe)
	{
		Test.AddError(TEXT("First-pickup diagnostic console variable is missing"));
		return false;
	}
	const int32 PreviousMode = Probe->GetInt();
	struct FRestoreMode
	{
		IConsoleVariable* Variable;
		int32 Value;
		~FRestoreMode() { Variable->Set(Value, ECVF_SetByCode); }
	} RestoreMode{ Probe, PreviousMode };
	Probe->Set(Mode, ECVF_SetByCode);
	FScopedEquipProbeWorld Fixture;
	if (!Fixture.Initialize())
	{
		Test.AddError(TEXT("First-pickup world could not be initialized"));
		return false;
	}
	UClass* ShooterClass = LoadClass<AShooterCharacter>(nullptr,
		TEXT("/Game/Blueprints/Shooter/BP_ShooterCharacter.BP_ShooterCharacter_C"));
	UClass* PistolClass = LoadClass<ARangedWeaponBase>(nullptr,
		TEXT("/Game/Blueprints/Weapon/BP_Pistol.BP_Pistol_C"));
	if (!ShooterClass || !PistolClass)
	{
		Test.AddError(TEXT("Saved Shooter/Pistol Blueprints are required"));
		return false;
	}
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AShooterCharacter* Shooter = Fixture.World->SpawnActor<AShooterCharacter>(ShooterClass,
		FTransform::Identity, SpawnParameters);
	APlayerController* Controller = Fixture.World->SpawnActor<APlayerController>();
	if (!Shooter || !Controller || !Shooter->GetFirstPersonMesh())
	{
		Test.AddError(TEXT("First-pickup actors or FP mesh are missing"));
		return false;
	}
	Controller->Possess(Shooter);
	Controller->SetAsLocalPlayerController();
	Shooter->GetCharacterMovement()->SetMovementMode(MOVE_Flying);
	USkeletalMeshComponent* Arms = Shooter->GetFirstPersonMesh();
	Arms->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	if (!Arms->GetAnimInstance())
	{
		Arms->InitAnim(true);
	}
	if (!Shooter->IsLocallyControlled() || !Arms->GetAnimInstance())
	{
		Test.AddError(TEXT("First-pickup fixture requires local FP animation"));
		return false;
	}
	for (int32 Frame = 0; Frame < 30; ++Frame)
	{
		TickProbeWorld(Fixture.World);
	}
	const FFloatProperty* RaiseDuration = FindFProperty<FFloatProperty>(Shooter->GetClass(),
		TEXT("FirstPersonSwitchRaiseDuration"));
	if (!RaiseDuration)
	{
		Test.AddError(TEXT("Raise duration property is missing"));
		return false;
	}
	const int32 RaiseFrameBudget = FMath::CeilToInt(
		FMath::Max(RaiseDuration->GetPropertyValue_InContainer(Shooter), 0.05f) / ProbeStep) + 3;
	TArray<FString> Csv;
	Csv.Add(TEXT("Pass,Mode,Frame,LowerAlpha,PoseAlpha,GripAlpha,FinalGripAlpha,PSOPending,HasProxy,GripX,GripY,GripZ,HandGripGapCm"));
	bool bPassed = true;
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		const double SpawnStart = FPlatformTime::Seconds();
		ARangedWeaponBase* Pickup = Fixture.World->SpawnActor<ARangedWeaponBase>(PistolClass,
			FTransform::Identity, SpawnParameters);
		Test.AddInfo(FString::Printf(TEXT("Pass=%d world pickup spawn %.3f ms (class already loaded)"),
			Pass, (FPlatformTime::Seconds() - SpawnStart) * 1000.0));
		if (!Pickup)
		{
			Test.AddError(TEXT("Pistol pickup could not be spawned"));
			return false;
		}
		const double InteractStart = FPlatformTime::Seconds();
		if (!Test.TestTrue(TEXT("Actual server pickup succeeds"), Pickup->Interact(Shooter)))
		{
			return false;
		}
		Test.AddInfo(FString::Printf(TEXT("Pass=%d Interact including owned copy/equip %.3f ms"),
			Pass, (FPlatformTime::Seconds() - InteractStart) * 1000.0));
		AWeaponBase* Owned = Shooter->GetCurrentWeapon();
		if (!Test.TestNotNull(TEXT("Pickup immediately assigns CurrentWeapon on authority"), Owned))
		{
			return false;
		}
		bPassed &= Test.TestTrue(TEXT("Pickup grants a distinct persistent owned copy"),
			Owned != Pickup && Owned->GetOwner() == Shooter && Owned->GetLevel() == Fixture.World->PersistentLevel);
		bPassed &= Test.TestEqual(TEXT("Pickup starts fully lowered before local Raise"),
			Shooter->GetFirstPersonSwitchLowerAlpha(), 1.0f);
		int32 FirstRaisedFrame = INDEX_NONE;
		for (int32 Frame = 0; Frame < 120; ++Frame)
		{
			TickProbeWorld(Fixture.World);
			FProbeSample Sample;
			if (!CaptureSample(Shooter, Owned, Frame, nullptr, Sample))
			{
				Test.AddError(TEXT("FP hand, grip socket or runtime sample is missing"));
				return false;
			}
			const USkeletalMeshComponent* Mesh = Owned->GetFirstPersonWeaponMesh();
			Csv.Add(FString::Printf(TEXT("%d,%d,%d,%.6f,%.6f,%.6f,%.6f,%d,%d,%.6f,%.6f,%.6f,%.6f"), Pass, Mode, Frame,
				Sample.SwitchLowerAlpha, Sample.WeaponPoseAlpha, Sample.LeftHandIKAlpha,
				Sample.LeftHandFinalIKAlpha, Mesh->IsPSOPrecaching(), Mesh->GetSceneProxy() != nullptr,
				Sample.GripOffset.X, Sample.GripOffset.Y, Sample.GripOffset.Z, Sample.HandGripGap));
			if (FirstRaisedFrame == INDEX_NONE && Sample.SwitchLowerAlpha <= KINDA_SMALL_NUMBER)
			{
				FirstRaisedFrame = Frame;
			}
			if ((Mode & 2) != 0 && Frame == 1)
			{
				bPassed &= Test.TestEqual(TEXT("Pose isolation snaps FP pose without skipping Raise"), Sample.WeaponPoseAlpha, 1.0f);
			}
			bPassed &= Test.TestEqual(TEXT("Equip keeps final IK on ordinary grip"), Sample.LeftHandFinalIKAlpha, Sample.LeftHandIKAlpha);
		}
		bPassed &= Test.TestTrue(TEXT("Local Raise completes within authored duration plus tick allowance"),
			FirstRaisedFrame != INDEX_NONE && FirstRaisedFrame <= RaiseFrameBudget);
		for (int32 Frame = 0; Frame < 360 && Shooter->IsActionLocked(); ++Frame)
		{
			TickProbeWorld(Fixture.World);
		}
		bPassed &= Test.TestFalse(TEXT("Equip lock eventually releases before repeated pickup"), Shooter->IsActionLocked());
	}
	const FString Directory = FPaths::ProjectSavedDir() / TEXT("ProceduralAnimExports");
	IFileManager::Get().MakeDirectory(*Directory, true);
	const FString Path = Directory / FString::Printf(TEXT("FirstPickup_Mode%d_%s.csv"), Mode,
		*FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
	bPassed &= Test.TestTrue(TEXT("First-pickup samples saved"), FFileHelper::SaveStringToFile(
		FString::Join(Csv, TEXT("\n")), *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM));
	Test.AddInfo(FString::Printf(TEXT("Samples: %s. Synthetic 60 Hz editor world; not a cold packaged rendering benchmark."), *Path));
	return bPassed;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierFirstPickupBaseline, "Outlier.Animation.FP.FirstPickup.Baseline",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOutlierFirstPickupBaseline::RunTest(const FString& Parameters)
{
	return RunFirstPickupTest(*this, 1);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierFirstPickupPose, "Outlier.Animation.FP.FirstPickup.PoseIsolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOutlierFirstPickupPose::RunTest(const FString& Parameters)
{
	return RunFirstPickupTest(*this, 3);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierFirstPickupGrip, "Outlier.Animation.FP.FirstPickup.GripIsolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOutlierFirstPickupGrip::RunTest(const FString& Parameters)
{
	return RunFirstPickupTest(*this, 5);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOutlierFirstPickupCombined, "Outlier.Animation.FP.FirstPickup.CombinedIsolation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FOutlierFirstPickupCombined::RunTest(const FString& Parameters)
{
	return RunFirstPickupTest(*this, 7);
}

#endif
