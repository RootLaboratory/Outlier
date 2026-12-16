// Fill out your copyright notice in the Description page of Project Settings.


#include "Shooter/ShooterFirstPersonAnimInstance.h"
#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimMontage.h"
#include "Animation/Skeleton.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Curves/CurveVector.h"
#include "DrawDebugHelpers.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "HAL/IConsoleManager.h"
#include "KismetAnimationLibrary.h"
#include "Outlier.h"
#include "OutlierNetUtils.h"
#include "Shooter/Anim/ProceduralAnimValues.h"
#include "Shooter/ShooterAnimInstance.h"
#include "Shooter/ShooterCharacterMovementComponent.h"
#include "Shooter/ShooterCombatComponent.h"
#include "Weapon/RangedWeaponBase.h"
#include "Weapon/FirstPickupDiagnostics.h"

namespace
{
	TAutoConsoleVariable<int32> CVarOutlierFirstPersonAnimDiagnostics(
		TEXT("outlier.FPAnimDiag"),
		0,
		TEXT("Logs first-person mesh hierarchy and procedural animation state. 0=off, 1=once per second and on weapon changes."),
		ECVF_Cheat);
	TAutoConsoleVariable<int32> CVarOutlierFirstPersonBoneTrace(
		TEXT("outlier.FPAnimBoneTrace"),
		0,
		TEXT("Logs up to 600 finalized first-person action frames. 0=off, 1=Equip, 2=Reload, 3=both."),
		ECVF_Cheat);
	TAutoConsoleVariable<int32> CVarOutlierFirstPersonForceProceduralOff(
		TEXT("outlier.FPAnimForceProceduralOff"),
		0,
		TEXT("Forces procedural animation off in every first-person anim instance. 0=normal, 1=off."),
		ECVF_Cheat);
	bool IsFirstPersonProceduralEnabled(bool bMasterEnabled)
	{
		return bMasterEnabled && CVarOutlierFirstPersonForceProceduralOff.GetValueOnGameThread() == 0;
	}
	TAutoConsoleVariable<int32> CVarOutlierPistolLeftArmCorrection(
		TEXT("outlier.FPPistolLeftArmCorrection"),
		1,
		TEXT("Toggles the first-person pistol proxy left-arm correction. Grip IK, montage and viewmodel depth remain active. 0=off, 1=on."),
		ECVF_Cheat);
	TAutoConsoleVariable<int32> CVarOutlierFirstPersonBoneAxes(
		TEXT("outlier.FPAnimBoneAxes"),
		0,
		TEXT("Draws finalized hand, gun-pivot and weapon-grip axes during FPAnimBoneTrace capture. 0=off, 1=on."),
		ECVF_Cheat);
	TAutoConsoleVariable<int32> CVarOutlierFirstPersonDAAxis(
		TEXT("outlier.FPAnimDAAxis"),
		0,
		TEXT("Draws DA axes independently of frame logging. 0=off, 5-6=Reload, 7=Aim pose location, 8=Aim midpoint in, 9=Aim midpoint out, 10=Aim final bone axes/rotation. 1-4 are retired."),
		ECVF_Cheat);
	TAutoConsoleVariable<float> CVarOutlierFirstPersonAxisSize(
		TEXT("outlier.FPAnimAxisSize"),
		24.0f,
		TEXT("Length in cm of first-person DA and bone debug axes (4-200)."),
		ECVF_Cheat);
	TAutoConsoleVariable<int32> CVarOutlierFirstPersonSightMuzzleAxes(
		TEXT("outlier.FPAnimSightMuzzleAxes"),
		0,
		TEXT("Draws first-person optic and muzzle axes plus their forward directions and camera aim. 0=off, 1=on."),
		ECVF_Cheat);
	TAutoConsoleVariable<float> CVarOutlierFirstPersonSightMuzzleRayLength(
		TEXT("outlier.FPAnimSightMuzzleRayLength"),
		60.0f,
		TEXT("Length in cm of the sight, muzzle and camera direction arrows (4-200)."),
		ECVF_Cheat);
	TAutoConsoleVariable<float> CVarOutlierFirstPersonSightMuzzleThickness(
		TEXT("outlier.FPAnimSightMuzzleThickness"),
		1.0f,
		TEXT("Thickness of the sight/muzzle debug axes and direction arrows (0-5)."),
		ECVF_Cheat);
	TAutoConsoleVariable<int32> CVarOutlierFirstPersonSightMuzzleCameraRay(
		TEXT("outlier.FPAnimSightMuzzleCameraRay"),
		1,
		TEXT("Draws the camera direction arrow in the sight/muzzle overlay. 0=off, 1=on."),
		ECVF_Cheat);
	TAutoConsoleVariable<float> CVarOutlierFirstPersonWeaponSwitchBlendDuration(
		TEXT("outlier.FPAnimWeaponSwitchBlendDuration"),
		0.15f,
		TEXT("Seconds to blend first-person Hip, WeaponRoot and right-hand IK runtime offsets after switching firearm DAs. 0 disables the blend."),
		ECVF_Cheat);

	constexpr float RifleSprintToAimLeftArmBlendSpeed = 5.0f;
	constexpr float RifleSprintToAimPoseBlendSpeed = 6.0f;
	constexpr float RifleReloadEntryDuration = 0.24f;
	constexpr float PistolMaxLeftElbowAngle = 150.0f;
	constexpr float PistolReloadArmBlendDuration = 0.15f;
	constexpr float SuitPistolADSReloadArmBlendDuration = 0.19f;
	constexpr float SuitPistolReloadEntryDuration = 0.30f;
	constexpr float SuitPistolSprintReloadSpeed = 12.0f;
	constexpr float SuitPistolReloadToAimBlendSpeed = 4.5f;
	constexpr float SuitPistolReloadToAimCatchUpSpeed = 8.25f;
	constexpr float SuitPistolReloadToAimCatchUpStartSprintAlpha = 0.65f;
	constexpr float SuitPistolReloadToAimCatchUpFullSprintAlpha = 0.31f;
	constexpr float SuitPistolReloadToAimGripRecoveryFraction = 0.22f;
	constexpr float SuitPistolReloadToAimElbowExtensionSpeed = 240.0f;
	constexpr float SuitPistolReloadAimReleaseElbowFlexionSpeed = 180.0f;
	constexpr float SuitPistolReloadAimReleaseSprintBlendSpeed = 3.4f;
	constexpr float SuitPistolReloadGripReturnSpeed = 240.0f;
	constexpr float WorkwearPistolReloadEntryDuration = 0.25f;
	constexpr float WorkwearAutoReloadAimGripReleaseRateScale = 2.5f;
	constexpr float PistolLevelAimToleranceDegrees = 1.0f;
	constexpr float WorkwearReloadSprintAimMaxReleaseSlowdown = 0.22f;
	constexpr float WorkwearReloadLookUpSprintReleaseStepSeconds = 0.04f;
	constexpr float WorkwearReloadSprintReturnEaseWeight = 0.60f;
	constexpr float WorkwearReloadSprintReturnJoinStart = 0.60f;
	constexpr float WorkwearReloadSprintReturnJoinEnd = 0.90f;
	constexpr float WorkwearAutoReloadRecoilSettleProgress = 0.30f;
	constexpr float WorkwearAutoReloadGripReleaseProgress = 0.60f;
	constexpr float WorkwearAutoReloadGripJoinProgress = 1.40f;
	constexpr float WorkwearAutoReloadGripHoldWeight = 0.25f;
	constexpr float WorkwearAutoReloadGripHandoffSeconds = 0.22f;
	constexpr float WorkwearPistolAutoReloadTravelBlendStart = 0.32f;
	constexpr float WorkwearPistolAutoReloadTravelBlendEnd = 0.62f;
	constexpr double WorkwearPistolAutoReloadTravelSoftSpeed = 108.0;
	constexpr double WorkwearPistolAutoReloadTravelSpeed = 156.0;
	constexpr float WorkwearAutoReloadWristSmoothingStart = 0.04f;
	constexpr float WorkwearAutoReloadWristSmoothingFull = 0.13f;
	constexpr float WorkwearAutoReloadWristSmoothingFade = 1.08f;
	constexpr float WorkwearAutoReloadWristSmoothingEnd = 1.40f;
	constexpr double WorkwearAutoReloadWristSoftSpeed = 240.0;
	constexpr double WorkwearAutoReloadWristPeakSpeed = 365.0;
	constexpr float SuitPistolAutoReloadWristReleaseDuration = 0.36f;
	constexpr double PistolAutoReloadWristTravelSpeed = 480.0;
	constexpr double PistolAutoReloadWristRotationSpeed = 660.0;
	constexpr double SuitPistolAutoReloadWristRotationSpeed = 480.0;
	constexpr double SuitPistolAutoReloadWristResponse = 28.0;
	constexpr float WorkwearPistolSprintReloadReleaseDuration = 0.40f;
	constexpr float WorkwearPistolSprintReloadPoseDuration = 0.33f;
	constexpr float WorkwearPistolReloadGripRotationSpeed = 420.0f;
	constexpr float WorkwearPistolSprintReturnWristSpeed = 330.0f;
	constexpr double WorkwearPistolSprintReturnGripCorrection = 2.0;
	constexpr float WorkwearPistolDownAimElbowExtensionSpeed = 330.0f;
	constexpr float WorkwearPistolSprintReloadWristSpeed = 300.0f;
	constexpr float WorkwearPistolSprintReloadElbowFlexionSpeed = 315.0f;

	float GetSmoothWindowWeight(float Value, float FadeInStart, float FadeInEnd, float FadeOutStart, float FadeOutEnd)
	{
		return FMath::SmoothStep(FadeInStart, FadeInEnd, Value) *
			(1.0f - FMath::SmoothStep(FadeOutStart, FadeOutEnd, Value));
	}

	float GetPistolAutoReloadAimAlpha(float PreviousRuntimeAimAlpha, float RuntimeAimAlpha,
		float DeltaSeconds, bool bSuitPistol)
	{
		const float AimReturnResponse = bSuitPistol ? 22.0f : 20.0f;
		// 작업복은 조준 복귀 알파에 따라 총이 올라가는 속도를 늘림
		const float WorkwearAimReturnRate = FMath::Lerp(2.6f, 4.6f,
			FMath::SmoothStep(0.0f, 0.28f, PreviousRuntimeAimAlpha));
		// 조준기가 화면에서 가장 빠르게 올라오는 초반에는 복귀 속도를 낮춤
		const float WorkwearAimReturnEaseIn = FMath::Lerp(0.42f, 1.0f,
			FMath::SmoothStep(0.0f, 0.09f, PreviousRuntimeAimAlpha));
		const float MaxAimReturnRate = bSuitPistol ? 6.8f : WorkwearAimReturnRate * WorkwearAimReturnEaseIn;
		const float MaxAimReturnStepTime = bSuitPistol ? 1.0f / 30.0f : 1.0f / 35.0f;
		float StepTime = FMath::Clamp(DeltaSeconds, 0.0f, MaxAimReturnStepTime);
		if (!bSuitPistol)
		{
			// 조준 복귀가 진행된 뒤에는 긴 프레임의 경과 시간을 일부 반영함
			const float LongFrameCatchUp = FMath::Clamp((DeltaSeconds - 1.0f / 24.0f) * 0.5f, 0.0f, 0.019f);
			StepTime += LongFrameCatchUp * FMath::SmoothStep(0.0f, 0.24f, PreviousRuntimeAimAlpha);
		}
		const float Follow = 1.0f - FMath::Exp(-AimReturnResponse * StepTime);
		const float RateLimitedStep = MaxAimReturnRate * StepTime;
		const float MaxAimStep = bSuitPistol ? RateLimitedStep : FMath::Min(RateLimitedStep, 0.175f);
		const float AimStep = FMath::Min((RuntimeAimAlpha - PreviousRuntimeAimAlpha) * Follow, MaxAimStep);
		return PreviousRuntimeAimAlpha + AimStep;
	}

	float GetSuitPistolReloadPoseProgress(float Time, float InitialSpeed, float FullSpeed)
	{
		// Sprint 기여도가 줄어들수록 자세 인계가 빨라지도록 연속 시간에 맞춰 계산
		const float Decay = FMath::Exp(-FullSpeed * Time);
		return InitialSpeed * (1.0f - Decay) / (InitialSpeed + (FullSpeed - InitialSpeed) * Decay);
	}

	FVector GetPistolLeftArmReachOffset(
		const USkeletalMeshComponent& ArmsMesh,
		const FVector& ShoulderOffsetDelta)
	{
		static const FName ShoulderBone(TEXT("upperarm_l"));
		static const FName ElbowBone(TEXT("lowerarm_l"));
		static const FName HandBone(TEXT("hand_l"));
		const USkeletalMesh* Mesh = ArmsMesh.GetSkeletalMeshAsset();
		const int32 ShoulderIndex = ArmsMesh.GetBoneIndex(ShoulderBone);
		const int32 ElbowIndex = ArmsMesh.GetBoneIndex(ElbowBone);
		const int32 HandIndex = ArmsMesh.GetBoneIndex(HandBone);
		if (!Mesh || ShoulderIndex == INDEX_NONE || ElbowIndex == INDEX_NONE || HandIndex == INDEX_NONE)
		{
			return FVector::ZeroVector;
		}

		const FReferenceSkeleton& Skeleton = Mesh->GetRefSkeleton();
		if (Skeleton.GetParentIndex(ElbowIndex) != ShoulderIndex || Skeleton.GetParentIndex(HandIndex) != ElbowIndex)
		{
			return FVector::ZeroVector;
		}

		// IK 평가 결과에서 팔이 늘어나 있을 수 있으므로 기준 자세의 뼈 길이를 사용
		const TArray<FTransform>& ReferencePose = Skeleton.GetRefBonePose();
		const double UpperLength = ReferencePose[ElbowIndex].GetTranslation().Size();
		const double LowerLength = ReferencePose[HandIndex].GetTranslation().Size();
		const double CosMaxAngle = FMath::Cos(FMath::DegreesToRadians(PistolMaxLeftElbowAngle));
		const double MaxReach = FMath::Sqrt(FMath::Square(UpperLength) + FMath::Square(LowerLength) -
			2.0 * UpperLength * LowerLength * CosMaxAngle);
		const FVector Shoulder = ArmsMesh.GetBoneTransform(ShoulderIndex, FTransform::Identity).GetLocation() + ShoulderOffsetDelta;
		const FVector ToHand = ArmsMesh.GetBoneTransform(HandIndex, FTransform::Identity).GetLocation() - Shoulder;
		const double ReachExcess = ToHand.Size() - MaxReach;
		return ReachExcess > 0.0 ? ToHand.GetSafeNormal() * ReachExcess : FVector::ZeroVector;
	}

	FVector GetPitchCurveVectorValue(const UCurveVector* Curve, const FVector& FallbackValue, float AimPitch, float MinPitch, float MaxPitch)
	{
		if (!Curve)
		{
			return FallbackValue;
		}

		const float LowPitch = FMath::Min(MinPitch, MaxPitch);
		const float HighPitch = FMath::Max(MinPitch, MaxPitch);
		const float ClampedPitch = FMath::Clamp(AimPitch, LowPitch, HighPitch);
		return Curve->GetVectorValue(ClampedPitch);
	}

	FRotator GetPitchCurveRotatorValue(const UCurveVector* Curve, const FRotator& FallbackValue, float AimPitch, float MinPitch, float MaxPitch)
	{
		if (!Curve)
		{
			return FallbackValue;
		}

		const FVector CurveValue = GetPitchCurveVectorValue(Curve, FVector::ZeroVector, AimPitch, MinPitch, MaxPitch);
		return FRotator(CurveValue.Y, CurveValue.Z, CurveValue.X);
	}

	FRotator BlendRotatorOffset(const FRotator& A, const FRotator& B, float Alpha)
	{
		return FQuat::Slerp(A.Quaternion(), B.Quaternion(), FMath::Clamp(Alpha, 0.0f, 1.0f)).Rotator();
	}

	float GetSmootherStepAlpha(float Alpha)
	{
		const float ClampedAlpha = FMath::Clamp(Alpha, 0.0f, 1.0f);
		return ClampedAlpha * ClampedAlpha * ClampedAlpha * (ClampedAlpha * (ClampedAlpha * 6.0f - 15.0f) + 10.0f);
	}

	float GetEasedAlpha(float Alpha, float Strength)
	{
		const float ClampedStrength = FMath::Clamp(Strength, 0.0f, 3.0f);
		const int32 FullEaseCount = FMath::FloorToInt(ClampedStrength);
		const float PartialEaseAlpha = ClampedStrength - static_cast<float>(FullEaseCount);

		float EasedAlpha = FMath::Clamp(Alpha, 0.0f, 1.0f);
		for (int32 EaseIndex = 0; EaseIndex < FullEaseCount; ++EaseIndex)
		{
			EasedAlpha = GetSmootherStepAlpha(EasedAlpha);
		}

		return FMath::Lerp(EasedAlpha, GetSmootherStepAlpha(EasedAlpha), PartialEaseAlpha);
	}

	float GetWorkwearReloadSprintAimWeight(float AimPitch, float SprintAlpha)
	{
		return FMath::SmoothStep(0.0f, 20.0f, -AimPitch) * FMath::SmoothStep(0.0f, 0.05f, SprintAlpha);
	}

	// 빈 탄창 ADS 재장전에서 초기 그립을 유지하고, 조준이 풀리는 중간의 인계만 완화
	float GetWorkwearEmptyReloadGripReleaseScale(float AimGripHoldAlpha)
	{
		constexpr float HandoffFadeInStart = 0.56f;
		constexpr float HandoffFadeInEnd = 0.78f;
		constexpr float HandoffFadeOutStart = 0.83f;
		constexpr float HandoffFadeOutEnd = 0.98f;
		constexpr float MaxHandoffReduction = 0.12f;
		const float GripRelease = 1.0f - AimGripHoldAlpha;
		const float HandoffWeight = GetSmoothWindowWeight(
			GripRelease, HandoffFadeInStart, HandoffFadeInEnd, HandoffFadeOutStart, HandoffFadeOutEnd);
		return (1.0f - FMath::Square(AimGripHoldAlpha)) * (1.0f - MaxHandoffReduction * HandoffWeight);
	}

	float GetWorkwearAimReturnReloadIKAlpha(float AppliedReloadIKAlpha, float ReloadIKCrossfadeAlpha,
		float AimAlpha, float SprintAimWeight)
	{
		constexpr float GripRecoveryStartAimAlpha = 0.5f;
		constexpr float ExcessIKFullReductionAimAlpha = 0.8f;
		constexpr float MinReloadIKLimit = 0.05f;
		constexpr float BaseReloadIKLimit = 0.39f;
		constexpr float AimInfluenceOnReloadIKLimit = 0.75f;
		const float SettledAimGrip = FMath::Square(FMath::SmoothStep(GripRecoveryStartAimAlpha, 1.0f, AimAlpha));
		const float SprintAimGrip = FMath::Square(AimAlpha);
		const float GripRecovery = FMath::Lerp(SettledAimGrip, FMath::Max(SettledAimGrip, SprintAimGrip), SprintAimWeight);

		// 같은 ADS 자세에서 더 크게 남은 재장전 IK는 초과분만 줄임
		const float ReloadIKLimit = FMath::Max(MinReloadIKLimit,
			BaseReloadIKLimit * FMath::Square(1.0f - AimInfluenceOnReloadIKLimit * AimAlpha));
		const float ExcessReloadIK = FMath::Max(0.0f, ReloadIKCrossfadeAlpha - ReloadIKLimit);
		AppliedReloadIKAlpha -= ExcessReloadIK * SprintAimWeight *
			FMath::SmoothStep(GripRecoveryStartAimAlpha, ExcessIKFullReductionAimAlpha, AimAlpha);
		return AppliedReloadIKAlpha * (1.0f - GripRecovery);
	}
}

class FShooterFirstPersonAnimProxy final : public FAnimInstanceProxy
{
public:
	explicit FShooterFirstPersonAnimProxy(UAnimInstance* Instance)
		: FAnimInstanceProxy(Instance)
	{
	}

	virtual void Initialize(UAnimInstance* Instance) override
	{
		FAnimInstanceProxy::Initialize(Instance);
		bHasPreviousPose = false;
		bHasWorkwearReloadGripPose = false;
		WorkwearGripReturnMontageId = INDEX_NONE;
		TrackedReloadSetbackMontageId = INDEX_NONE;
		PistolAutoReloadGrip.Reset();
		ResetWorkwearAutoReloadMotion();
	}

	void CapturePistolAutoReloadGrip(const UShooterFirstPersonAnimInstance& ShooterAnim, bool bConfirmedAutoReload = false)
	{
		const AShooterCharacter* Character = ShooterAnim.CachedShooterCharacter;
		const ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(ShooterAnim.CurrentWeapon);
		const USkeletalMeshComponent* Arms = ShooterAnim.GetOwningComponent();
		if (!CanTrackPistolAutoReloadGrip(ShooterAnim) || !Character->IsAimInputHeld() ||
			!Weapon || Weapon != Character->GetCurrentWeapon() || !Arms ||
			(!bConfirmedAutoReload && ShooterAnim.ViewModelProceduralRuntime.bIsReloading) ||
			(ShooterAnim.ViewModelProceduralRuntime.AimAlpha <= KINDA_SMALL_NUMBER &&
				!(bConfirmedAutoReload && HasCapturedPistolAutoReloadGrip())))
		{
			return;
		}

		const double Now = Character->GetWorld()->GetTimeSeconds();
		const uint32 EquipGeneration = Character->GetEquipActionGeneration();
		if (bConfirmedAutoReload)
		{
			// 발사 반동을 먼저 받은 경우 발사 직전 그립을 유지한다.
			if (HasCapturedPistolAutoReloadGrip() && PistolAutoReloadGrip->Weapon.Get() == Weapon &&
				PistolAutoReloadGrip->EquipGeneration == EquipGeneration &&
				Now - PistolAutoReloadGrip->CaptureTime <= WorkwearPistolReloadEntryDuration)
			{
				PistolAutoReloadGrip->CaptureTime = Now;
				return;
			}
		}
		else
		{
			const UShooterCombatComponent* Combat = GetCachedCombatComponent(*Character);
			// 승인 뒤 도착한 반동이 재장전 시작 자세를 덮지 않게 한다.
			if ((Combat && Combat->IsAutoReloadRequestActive()) ||
				(Weapon->GetCurrentAmmo() > (Character->HasAuthority() ? 0 : 1) &&
					!Weapon->ShouldHoldLastRoundAimGrip()))
			{
				return;
			}
		}

		// 재장전이 시작된 뒤에는 미리 저장해 둔 조준 그립만 사용함
		if (ShooterAnim.ViewModelProceduralRuntime.bIsReloading)
		{
			return;
		}

		static const FName GunBone(TEXT("ik_hand_gun"));
		static const FName ShoulderBone(TEXT("upperarm_l"));
		static const FName ElbowBone(TEXT("lowerarm_l"));
		static const FName WristBone(TEXT("hand_l"));
		const int32 Gun = Arms->GetBoneIndex(GunBone);
		const int32 Shoulder = Arms->GetBoneIndex(ShoulderBone);
		const int32 Elbow = Arms->GetBoneIndex(ElbowBone);
		const int32 Wrist = Arms->GetBoneIndex(WristBone);
		if (Gun == INDEX_NONE || Shoulder == INDEX_NONE || Elbow == INDEX_NONE || Wrist == INDEX_NONE)
		{
			return;
		}

		// 반동 또는 재장전 몽타주를 적용하기 전 화면에 표시된 그립과 팔 길이를 저장한다.
		const FTransform GunTransform = Arms->GetBoneTransform(Gun);
		const FTransform WristTransform = Arms->GetBoneTransform(Wrist);
		PistolAutoReloadEntryWeight = 0.0f;
		FPistolAutoReloadGrip& Entry = PistolAutoReloadGrip.Emplace();
		Entry.Weapon = ShooterAnim.CurrentWeapon;
		Entry.EquipGeneration = EquipGeneration;
		Entry.CaptureTime = Now;
		Entry.WristInGun = WristTransform.GetRelativeTransform(GunTransform);
		Entry.ElbowInGun = GunTransform.InverseTransformPosition(Arms->GetBoneTransform(Elbow).GetLocation());
		Entry.Reach = FVector::Distance(Arms->GetBoneTransform(Shoulder).GetLocation(), WristTransform.GetLocation());
	}

	bool HasCapturedPistolAutoReloadGrip() const
	{
		return PistolAutoReloadGrip.IsSet() && PistolAutoReloadGrip->MontageId == INDEX_NONE;
	}

	bool HasActivePistolAutoReloadGrip() const
	{
		return PistolAutoReloadGrip.IsSet() && PistolAutoReloadGrip->MontageId != INDEX_NONE;
	}

	bool CanUsePistolAutoReloadGrip(int32 MontageId) const
	{
		return PistolAutoReloadGrip.IsSet() &&
			(PistolAutoReloadGrip->MontageId == MontageId || PistolAutoReloadGrip->MontageId == INDEX_NONE);
	}

	virtual void PreEvaluateAnimation(UAnimInstance* Instance) override
	{
		FAnimInstanceProxy::PreEvaluateAnimation(Instance);
		bEnablePistolLeftArmCorrection = CVarOutlierPistolLeftArmCorrection.GetValueOnGameThread() != 0;
		const UShooterFirstPersonAnimInstance& ShooterAnim = *CastChecked<UShooterFirstPersonAnimInstance>(Instance);
		const USkeletalMeshComponent* Arms = ShooterAnim.GetOwningComponent();
		const USkeletalMesh* Mesh = Arms ? Arms->GetSkeletalMeshAsset() : nullptr;
		const FFirstPersonProceduralAnimRuntime& Runtime = ShooterAnim.ViewModelProceduralRuntime;
		WorkwearReloadDepthOffset = FVector::ZeroVector;
		PistolIronSightHeight = 0.0;
		WorkwearIronSightHandIndex = INDEX_NONE;
		WorkwearReloadSetbackMontageId = INDEX_NONE;
		if (PreviousMesh.Get() != Mesh || PreviousWeapon.Get() != ShooterAnim.CurrentWeapon)
		{
			PistolAutoReloadGrip.Reset();
			bHasPreviousPose = false;
			bHasWorkwearReloadGripPose = false;
			WorkwearSprintReturnStartReloadPose = 0.0f;
			WorkwearGripReturnMontageId = INDEX_NONE;
			ResetWorkwearAutoReloadMotion();
			TrackedReloadSetbackMontageId = INDEX_NONE;
			PreviousMesh = Mesh;
			PreviousWeapon = ShooterAnim.CurrentWeapon;
		}
		// 애니메이션 그래프를 병렬 평가하기 전에 게임 스레드에서 UObject 상태를 읽음
		const bool bSuit = ShooterAnim.CachedPresentation == EShooterPresentation::Suit;
		const bool bWorkwear = ShooterAnim.CachedPresentation == EShooterPresentation::PreSuit;
		bTrackArm = Mesh && ShooterAnim.CurrentWeaponType == EWeaponType::Pistol &&
			(bSuit || bWorkwear) &&
			ShooterAnim.CurrentProceduralValues && ShooterAnim.bEnableProceduralAction &&
			ShooterAnim.bEnableProceduralAim && ShooterAnim.bEnableProceduralLeftHandIK &&
			IsFirstPersonProceduralEnabled(ShooterAnim.bEnableProceduralAnimation) &&
			!ShooterAnim.bIsDead && !ShooterAnim.bIsEquipping;
		if (!bTrackArm)
		{
			PistolAutoReloadGrip.Reset();
			PistolAutoReloadEntryWeight = 0.0f;
			bHasPreviousPose = false;
			SprintReturnThumbWeight = 0.0f;
			bTrackWorkwearReloadGrip = false;
			bHasWorkwearReloadGripPose = false;
			WorkwearSprintReturnStartReloadPose = 0.0f;
			WorkwearGripReturnMontageId = INDEX_NONE;
			ResetWorkwearAutoReloadMotion();
			return;
		}
		UpdatePistolIronSight(ShooterAnim, Runtime, Arms, bSuit);
		static const FName BoneNames[] = {TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l")};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(BoneNames); ++Index)
		{
			MeshBoneIndices[Index] = Arms->GetBoneIndex(BoneNames[Index]);
		}
		bReloading = Runtime.bIsReloading;
		WorkwearAutoReloadElbowWeight = 0.0f;
		SuitAutoReloadElbowWeight = 0.0f;
		SuitAutoReloadElbowEntryWeight = 0.0f;
		UpdatePistolAutoReloadGrip(ShooterAnim);
		// 정지 재장전 보정이 끝나는 프레임에 Sprint가 시작되면 직전 왼팔에서 이어감
		const bool bCanContinueSprintReturn = bWorkwear && bHasPreviousPose && !bReloading &&
			!ShooterAnim.bIsFalling && !ShooterAnim.bIsSliding && Runtime.WallOffsetAlpha <= KINDA_SMALL_NUMBER &&
			Runtime.ReloadPoseAlpha > KINDA_SMALL_NUMBER;
		bStartWorkwearSprintReturn = bCanContinueSprintReturn && bTrackWorkwearReloadGrip &&
			bHasWorkwearReloadGripPose && !bWasReloading && ShooterAnim.bIsSprinting && !Runtime.bIsAiming &&
			ShooterAnim.WorkwearReloadStartAimAlpha <= KINDA_SMALL_NUMBER;
		if (bStartWorkwearSprintReturn)
		{
			WorkwearSprintReturnStartReloadPose = Runtime.ReloadPoseAlpha;
		}
		else if (!bCanContinueSprintReturn)
		{
			WorkwearSprintReturnStartReloadPose = 0.0f;
		}
		WorkwearSprintReturnArmWeight = WorkwearSprintReturnStartReloadPose > KINDA_SMALL_NUMBER
			? FMath::Square(FMath::Min(Runtime.ReloadPoseAlpha / WorkwearSprintReturnStartReloadPose, 1.0f))
			: 0.0f;
		bTrackWorkwearReloadGrip = bWorkwear && !ShooterAnim.bShouldMove && !ShooterAnim.bIsSprinting &&
			!ShooterAnim.bIsFalling && !ShooterAnim.bIsSliding &&
			ShooterAnim.WorkwearSprintReloadStartAlpha <= KINDA_SMALL_NUMBER &&
			ShooterAnim.ViewModelSprintAlpha <= KINDA_SMALL_NUMBER &&
			ShooterAnim.ViewModelReloadIKBlendAlpha > KINDA_SMALL_NUMBER;
		const bool bAutoReloadAimGrip = PistolAutoReloadGrip.IsSet() &&
			PistolAutoReloadGrip->MontageId != INDEX_NONE;
		UpdateWorkwearAutoReloadArmReturn(ShooterAnim, Runtime, bWorkwear, bAutoReloadAimGrip);
		if (bTrackWorkwearReloadGrip || bAutoReloadAimGrip || WorkwearAutoReloadArmTail > 0.0f)
		{
			GunTargetIndex = Arms->GetBoneIndex(TEXT("ik_hand_gun"));
			WorkwearReloadGripProgress = 1.0f - Runtime.ReloadPoseAlpha;
			WorkwearReloadGripOffset = Runtime.LeftHandGripOffsetLoc;
			WorkwearAimGripLocationInGun = ShooterAnim.ViewModelLeftHandGripOffsetLoc;
		}
		bLimitAutoReloadWristStep = (bAutoReloadAimGrip || WorkwearAutoReloadArmTail > 0.0f) && GunTargetIndex != INDEX_NONE &&
			MeshBoneIndices[2] != INDEX_NONE;
		bSmoothWorkwearAutoReload = bWorkwear && bLimitAutoReloadWristStep &&
			MeshBoneIndices[0] != INDEX_NONE && MeshBoneIndices[1] != INDEX_NONE;
		if (!bSmoothWorkwearAutoReload)
		{
			WorkwearWristVelocity = FVector::ZeroVector;
			WorkwearElbowPoleVelocity = 0.0;
			WorkwearElbowBendVelocity = 0.0;
			WorkwearWristAngularVelocity = FVector::ZeroVector;
		}
		SuitAutoReloadWristDamping = bSuit && bAutoReloadAimGrip
			? (bReloading ? 1.0f : 1.0f - FMath::SmoothStep(0.8f, 1.0f, Runtime.LeftHandFinalIKAlpha))
			: 0.0f;
		if (bLimitAutoReloadWristStep)
		{
			const FTransform Gun = Arms->GetBoneTransform(GunTargetIndex, FTransform::Identity);
			const FTransform Wrist = Arms->GetBoneTransform(MeshBoneIndices[2], FTransform::Identity);
			PreviousAutoReloadWristInGun = Wrist.GetRelativeTransform(Gun);
		}
		if (bSuit && bLimitAutoReloadWristStep)
		{
			// 슈트 하향 조준에서는 재장전 진입과 그립 복귀 때 직전 팔꿈치 자세를 이어감
			const float DownAimWeight = FMath::SmoothStep(20.0f, 60.0f, -ShooterAnim.AimPitch);
			SuitAutoReloadElbowWeight = bReloading
				? SuitAutoReloadElbowEntryWeight
				: DownAimWeight * (1.0f - FMath::SmoothStep(0.985f, 1.0f, Runtime.LeftHandFinalIKAlpha));
		}
		if ((bWorkwear || SuitAutoReloadElbowWeight > KINDA_SMALL_NUMBER) && bLimitAutoReloadWristStep &&
			MeshBoneIndices[0] != INDEX_NONE && MeshBoneIndices[1] != INDEX_NONE)
		{
			const FTransform Gun = Arms->GetBoneTransform(GunTargetIndex, FTransform::Identity);
			const FVector Shoulder = Arms->GetBoneTransform(MeshBoneIndices[0], FTransform::Identity).GetLocation();
			const FVector Elbow = Arms->GetBoneTransform(MeshBoneIndices[1], FTransform::Identity).GetLocation();
			const FVector Wrist = Arms->GetBoneTransform(MeshBoneIndices[2], FTransform::Identity).GetLocation();
			PreviousAutoReloadShoulderInGun = Gun.InverseTransformPosition(Shoulder);
			PreviousAutoReloadElbowInGun = Gun.InverseTransformPosition(Elbow);
			PreviousAutoReloadElbowAngle = GetAutoReloadBend(Shoulder, Elbow, Wrist);
			if (bWorkwear)
			{
				WorkwearAutoReloadElbowWeight = bReloading ? WorkwearAutoReloadTravelCorrection
					: 1.0f - FMath::SmoothStep(0.98f, 1.0f, Runtime.LeftHandFinalIKAlpha);
			}
		}
		const AShooterCharacter* Character = ShooterAnim.CachedShooterCharacter;
		const int32 ReloadMontageId = ShooterAnim.WorkwearSprintReloadMontageId;
		if (!bTrackWorkwearReloadGrip || !Character || !Character->WantsToAim() ||
			Runtime.WallOffsetAlpha > KINDA_SMALL_NUMBER)
		{
			WorkwearGripReturnMontageId = INDEX_NONE;
		}
		else if (ReloadMontageId != INDEX_NONE && ReloadMontageId != WorkwearGripReturnMontageId)
		{
			WorkwearGripReturnMontageId = INDEX_NONE;
			const ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(ShooterAnim.CurrentWeapon);
			const UShooterCombatComponent* Combat = GetCachedCombatComponent(*Character);
			if (bReloading && Combat && Combat->IsAutoReloadRequestActive() && Weapon && Weapon->GetCurrentAmmo() == 0 &&
				ShooterAnim.WorkwearReloadAimAlpha > KINDA_SMALL_NUMBER &&
				GunTargetIndex != INDEX_NONE && MeshBoneIndices[2] != INDEX_NONE)
			{
				// 자동 재장전으로 그립을 놓기 직전의 위치와 방향을 총 기준으로 저장함
				const FTransform Gun = Arms->GetBoneTransform(GunTargetIndex);
				WorkwearAimGripInGun = Arms->GetBoneTransform(MeshBoneIndices[2]).GetRelativeTransform(Gun);
				WorkwearGripReturnMontageId = ReloadMontageId;
			}
		}
		constexpr float GripIKReadyAlpha = 0.995f;
		// 복귀 중에는 그래프의 그립 IK가 자리 잡은 뒤에 위치와 방향을 함께 넘김
		WorkwearReloadGripGraphWeight = bReloading
			? FMath::SmoothStep(0.95f, GripIKReadyAlpha, Runtime.LeftHandFinalIKAlpha)
			: FMath::SmoothStep(GripIKReadyAlpha, 1.0f, Runtime.LeftHandFinalIKAlpha);
		if (bTrackWorkwearReloadGrip && bReloading && ShooterAnim.CachedShooterCharacter &&
			ShooterAnim.WorkwearReloadStartAimAlpha > KINDA_SMALL_NUMBER && Runtime.WallOffsetAlpha <= KINDA_SMALL_NUMBER)
		{
			const ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(ShooterAnim.CurrentWeapon);
			const FAnimMontageInstance* Montage = ShooterAnim.GetActiveMontageInstance();
			if (Weapon && Weapon->GetCurrentAmmo() == 0 && Montage &&
				Montage->GetInstanceID() == ShooterAnim.WorkwearSprintReloadMontageId)
			{
				const float Progress = Montage->GetPosition() / WorkwearPistolReloadEntryDuration;
				// 조준 해제 끝에서 총이 몸 쪽으로 과하게 들어오는 깊이만 완화함
				constexpr float DepthCorrectionStart = 0.60f;
				constexpr float DepthCorrectionPeak = 0.89f;
				constexpr float DepthCorrectionEnd = 1.35f;
				constexpr float MaxDepthCorrectionCm = 2.5f;
				const float Weight = GetSmoothWindowWeight(Progress, DepthCorrectionStart, DepthCorrectionPeak,
					DepthCorrectionPeak, DepthCorrectionEnd);
				const FVector ViewForward = ShooterAnim.CachedShooterCharacter->GetViewRotation().Vector();
				WorkwearReloadDepthOffset = Arms->GetComponentTransform().InverseTransformVector(ViewForward * (MaxDepthCorrectionCm * Weight));
				const int32 SectionIndex = Montage->Montage->GetSectionIndex(Montage->GetCurrentSection());
				if (SectionIndex != INDEX_NONE)
				{
					float SectionStart;
					float SectionEnd;
					Montage->Montage->GetSectionStartAndEndTime(SectionIndex, SectionStart, SectionEnd);
					const float Start = WorkwearPistolReloadEntryDuration * 1.2f;
					const float End = (SectionEnd - SectionStart) * 0.5f;
					const float Time = Montage->GetPosition() - SectionStart;
					const USkeletalMeshComponent* WeaponMesh = Weapon->GetFirstPersonWeaponMesh();
					if (Time > Start && Time < End && WeaponMesh && GunTargetIndex != INDEX_NONE)
					{
						const float ReachProgress = (Time - Start) / (End - Start);
						constexpr float MaxSetbackWeight = 0.85f;
						constexpr float SetbackFadeInEnd = 0.15f;
						constexpr float SetbackFadeOutStart = 0.80f;
						const float SetbackFadeIn = FMath::SmoothStep(0.0f, SetbackFadeInEnd, ReachProgress);
						const float SetbackFadeOut = 1.0f - FMath::SmoothStep(SetbackFadeOutStart, 1.0f, ReachProgress);
						WorkwearReloadSetbackWeight = MaxSetbackWeight * SetbackFadeIn * SetbackFadeOut;
						WorkwearReloadDepthAxis = Arms->GetComponentTransform().InverseTransformVectorNoScale(ViewForward);
						WorkwearReloadWeaponPivotInGun = Arms->GetBoneTransform(GunTargetIndex)
							.InverseTransformPosition(WeaponMesh->GetComponentLocation());
						WorkwearReloadSetbackMontageId = Montage->GetInstanceID();
					}
				}
			}
		}
		bLimitReloadAimReach = ShooterAnim.bSuitPistolReloadToDownAim;
		bAimReleasedDuringReloadHandoff = bLimitReloadAimReach && !Runtime.bIsAiming;
		const bool bReturningToGrip = !bReloading && ShooterAnim.ViewModelReloadIKBlendAlpha > 0.004f;
		// 조준으로 이동 Sprint가 먼저 끝나도 평가된 그립은 아직 Sprint 자세로 복귀 중일 수 있음
		bLimitWorkwearSprintReturnWrist = bWorkwear && bReturningToGrip &&
			(ShooterAnim.bIsSprinting || (bHasPreviousPose && bLimitWorkwearSprintReturnWrist && Runtime.bIsAiming));
		SprintReturnGripWeight = bLimitWorkwearSprintReturnWrist && ShooterAnim.bIsSprinting &&
			!Runtime.bIsAiming && Runtime.AimAlpha <= 0.02f && Runtime.WallOffsetAlpha <= KINDA_SMALL_NUMBER
			? FMath::SmoothStep(0.15f, 0.55f, Runtime.SprintAlpha) : 0.0f;
		if (!bHasPreviousPose || !bLimitWorkwearSprintReturnWrist ||
			Runtime.WallOffsetAlpha > KINDA_SMALL_NUMBER || ShooterAnim.bIsFalling || ShooterAnim.bIsSliding)
		{
			SprintReturnThumbWeight = 0.0f;
		}
		else if (SprintReturnGripWeight > KINDA_SMALL_NUMBER)
		{
			const float SprintAlpha = FMath::Clamp(Runtime.SprintAlpha, 0.0f, 1.0f);
			const float ReleaseProgress = 2.0f * SprintAlpha - 1.0f;
			// 손이 화면 밖으로 이동하는 동안 엄지를 서서히 펼침
			const float ThumbPhase = SprintAlpha <= 0.5f
				? SprintAlpha
				: 0.5f + 0.5f * FMath::Cube(ReleaseProgress);
			SprintReturnThumbWeight = SprintReturnGripWeight * FMath::Sin(PI * ThumbPhase);
		}
		else if (SprintReturnThumbWeight > KINDA_SMALL_NUMBER)
		{
			// 엄지가 굽혀진 상태에서 조준 입력이 Sprint 복귀를 끊을 수 있음
			const float AimSpeed = ShooterAnim.CurrentProceduralValues->WeaponValues.AimInterpSpeedIn;
			SprintReturnThumbWeight *= AimSpeed > 0.0f ? FMath::Exp(-AimSpeed * GetDeltaSeconds()) : 0.0f;
		}
		if (SprintReturnThumbWeight > KINDA_SMALL_NUMBER)
		{
			ThumbJointIndex = Arms->GetBoneIndex(TEXT("thumb_02_l"));
			ThumbDistalIndex = Arms->GetBoneIndex(TEXT("thumb_03_l"));
			IndexDistalIndex = Arms->GetBoneIndex(TEXT("index_03_l"));
		}
		const bool bWorkwearReloadFromSprint = bWorkwear && bReloading && ShooterAnim.WorkwearSprintReloadAlpha >= 0.0f;
		const bool bWorkwearReloadSprintWrist = bWorkwearReloadFromSprint && ShooterAnim.ViewModelSprintAlpha > 0.004f;
		// Sprint 알파가 먼저 끝나도 손목이 재장전 자세를 따라잡을 때까지 기존 회전 속도를 유지
		bSmoothWorkwearReloadWrist = bWorkwearReloadFromSprint &&
			(bWorkwearReloadSprintWrist || (bHasPreviousPose && bWasReloading && bWorkwearReloadWristWasLimited));
		const bool bWorkwearSprintHandoff = bWorkwear && (bReloading
			? bWorkwearReloadSprintWrist ||
				(ShooterAnim.ViewModelSprintAlpha > 0.004f && Runtime.LeftHandFinalIKAlpha > 0.35f)
			: bLimitWorkwearSprintReturnWrist);
		ReloadGripRotationSpeed = bWorkwear ? WorkwearPistolReloadGripRotationSpeed : SuitPistolReloadGripReturnSpeed;
		const bool bCanSmoothReloadRotation = bHasPreviousPose && !ShooterAnim.bIsFalling && !ShooterAnim.bIsSliding;
		// 재장전 몽타주가 Sprint 자세를 모두 넘겨받은 뒤 팔꿈치 굽힘 속도를 제한
		bSmoothWorkwearReloadElbow = bWorkwearReloadFromSprint && bCanSmoothReloadRotation &&
			ShooterAnim.WorkwearSprintReloadAlpha == 0.0f;
		// 재장전 뒤 Sprint 자세가 아직 남아 있으면 수평 ADS 첫 프레임에 팔이 급하게 접힐 수 있음
		bLimitWorkwearSprintAimElbow = bCanSmoothReloadRotation && bLimitWorkwearSprintReturnWrist &&
			!ShooterAnim.bIsSprinting && Runtime.bIsAiming && Runtime.SprintAlpha > KINDA_SMALL_NUMBER &&
		FMath::IsNearlyZero(ShooterAnim.AimPitch, PistolLevelAimToleranceDegrees);
		bSmoothWorkwearReloadWrist &= bCanSmoothReloadRotation;
		bSmoothReloadGripRotation = bCanSmoothReloadRotation && !bAutoReloadAimGrip &&
			((bSuit && bReturningToGrip && !bLimitReloadAimReach) || bWorkwearSprintHandoff);
		if (bSmoothReloadGripRotation || bSmoothWorkwearReloadWrist)
		{
			GripTargetIndex = Arms->GetBoneIndex(TEXT("ik_hand_l"));
			GunTargetIndex = Arms->GetBoneIndex(TEXT("ik_hand_gun"));
			bSmoothReloadGripRotation &= GripTargetIndex != INDEX_NONE && GunTargetIndex != INDEX_NONE;
			bSmoothWorkwearReloadWrist &= GunTargetIndex != INDEX_NONE && MeshBoneIndices[2] != INDEX_NONE;
			if (bSmoothReloadGripRotation || bSmoothWorkwearReloadWrist)
			{
				const FTransform PreviousGun = Arms->GetBoneTransform(GunTargetIndex, FTransform::Identity);
				if (bSmoothReloadGripRotation)
				{
					PreviousGripInGun = PreviousGun.InverseTransformRotation(
						Arms->GetBoneTransform(GripTargetIndex, FTransform::Identity).GetRotation());
				}
				if (bSmoothWorkwearReloadWrist)
				{
					PreviousWristInGun = PreviousGun.InverseTransformRotation(
						Arms->GetBoneTransform(MeshBoneIndices[2], FTransform::Identity).GetRotation());
				}
				if (bLimitWorkwearSprintReturnWrist && MeshBoneIndices[2] != INDEX_NONE)
				{
					PreviousReturnWrist = Arms->GetBoneTransform(MeshBoneIndices[2], FTransform::Identity).GetRotation();
				}
			}
		}
		ReloadHandoffTime = ShooterAnim.SuitReloadEntry.bActive
			? ShooterAnim.SuitReloadEntry.Elapsed : -1.0f;
		// Sprint와 ADS가 함께 적용되는 동안 평가된 자세에 팔꿈치 굽힘 여유를 둠
		const bool bCanCorrectReach = !bReloading && !ShooterAnim.bIsFalling && !ShooterAnim.bIsSliding &&
			Runtime.LeftHandFinalIKAlpha >= 1.0f - KINDA_SMALL_NUMBER;
		ReachCorrectionWeight = (bSuit || (bWorkwear && Runtime.bIsAiming)) && bCanCorrectReach
			? FMath::SmoothStep(0.0f, 20.0f, -ShooterAnim.AimPitch) *
				FMath::SmoothStep(0.0f, 0.25f, Runtime.SprintAlpha) *
				FMath::SmoothStep(0.0f, 0.20f, ShooterAnim.ViewModelAimAlpha)
			: 0.0f;
		if (bWorkwear && bReturningToGrip && !ShooterAnim.bIsFalling && !ShooterAnim.bIsSliding)
		{
			// 그립 복귀를 앞당길 때 어깨 쪽을 조정해 IK로 계산한 손의 경로를 유지
			const float ReloadSprintAimWeight = GetWorkwearReloadSprintAimWeight(ShooterAnim.AimPitch, ShooterAnim.ViewModelSprintAlpha) *
				FMath::SmoothStep(0.0f, 0.15f, Runtime.AimAlpha);
			ReachCorrectionWeight = FMath::Max(ReachCorrectionWeight, ReloadSprintAimWeight);
		}
		bLimitWorkwearAimExtension = bWorkwear && ReachCorrectionWeight > KINDA_SMALL_NUMBER;
		const bool bStationaryGrip = !ShooterAnim.bShouldMove && !ShooterAnim.bIsFalling &&
			!ShooterAnim.bIsSliding && Runtime.SprintAlpha <= KINDA_SMALL_NUMBER;
		const float StationaryGripAlpha = bStationaryGrip ? 1.0f - Runtime.AimAlpha : 0.0f;
		AppliedHandoffStrength = bSuit ? FMath::Max(Runtime.AimAlpha, StationaryGripAlpha) : 0.0f;
		AppliedAimAlpha = Runtime.AimAlpha;
	}

	virtual bool Evaluate_WithRoot(FPoseContext& Output, FAnimNode_Base* InRootNode) override
	{
		if (!bTrackArm || !InRootNode || InRootNode != GetRootNode())
		{
			return false;
		}

		bPistolLeftArmCorrected = false;
		{
			TGuardValue<bool> EvaluatingRoot(bEvaluatingPistolRoot, true);
			EvaluateAnimationNode_WithRoot(Output, InRootNode);
		}
		// 노드가 연결되지 않은 그래프도 기존과 같은 보정을 한 번 적용한다.
		if (!bPistolLeftArmCorrected)
		{
			ApplyPistolLeftArmCorrection(Output);
		}
		return true;
	}

	void ApplyPistolLeftArmCorrectionFromGraph(FPoseContext& Output)
	{
		if (bEvaluatingPistolRoot && !bPistolLeftArmCorrected)
		{
			ApplyPistolLeftArmCorrection(Output);
		}
	}

private:
	void UpdatePistolIronSight(const UShooterFirstPersonAnimInstance& ShooterAnim,
		const FFirstPersonProceduralAnimRuntime& Runtime, const USkeletalMeshComponent* Arms, bool bSuit)
	{
		if (Runtime.AimAlpha > KINDA_SMALL_NUMBER)
		{
			const ARangedWeaponBase* Weapon = Cast<ARangedWeaponBase>(ShooterAnim.CurrentWeapon);
			const UStaticMeshComponent* Optic = Weapon ? Weapon->GetFirstSightMesh() : nullptr;
			if (!Optic || Optic->bHiddenInGame)
			{
				if (bSuit)
				{
					constexpr double SuitPistolIronSightHeight = 1.65;
					PistolIronSightHeight = SuitPistolIronSightHeight * Runtime.AimAlpha;
				}
				else if (Weapon && Runtime.WallOffsetAlpha <= KINDA_SMALL_NUMBER)
				{
					const float PitchWeight = FMath::SmoothStep(5.0f, 56.0f, -ShooterAnim.AimPitch);
					const float AimWeight = FMath::SmoothStep(0.85f, 0.985f, Runtime.AimAlpha);
					WorkwearIronSightWeight = PitchWeight * AimWeight;
					const AShooterCharacter* Character = ShooterAnim.CachedShooterCharacter;
					const AController* Controller = Character ? Character->GetController() : nullptr;
					const USkeletalMeshComponent* WeaponMesh = Weapon->GetFirstPersonWeaponMesh();
					static const FName SightSocket(TEXT("Sight"));
					static const FName HandBone(TEXT("hand_r"));
					if (WorkwearIronSightWeight > KINDA_SMALL_NUMBER && Controller && WeaponMesh &&
						WeaponMesh->DoesSocketExist(SightSocket))
					{
						WorkwearIronSightHandIndex = Arms->GetBoneIndex(HandBone);
						if (WorkwearIronSightHandIndex != INDEX_NONE)
						{
							FVector ViewLocation;
							FRotator ViewRotation;
							Controller->GetPlayerViewPoint(ViewLocation, ViewRotation);
							WorkwearIronSightViewInArms = Arms->GetComponentTransform().InverseTransformPosition(ViewLocation);
							WorkwearIronSightInHand = Arms->GetBoneTransform(WorkwearIronSightHandIndex)
								.InverseTransformPosition(WeaponMesh->GetSocketLocation(SightSocket));
						}
					}
				}
			}
		}
	}

	void UpdateWorkwearAutoReloadArmReturn(const UShooterFirstPersonAnimInstance& ShooterAnim,
		const FFirstPersonProceduralAnimRuntime& Runtime, bool bWorkwear, bool bAutoReloadAimGrip)
	{
		const bool bCanFinishWorkwearArmReturn = bWorkwear && !bReloading &&
			Runtime.WallOffsetAlpha <= KINDA_SMALL_NUMBER &&
			!ShooterAnim.bIsSprinting && !ShooterAnim.bIsFalling && !ShooterAnim.bIsSliding;
		if (!bCanFinishWorkwearArmReturn || bAutoReloadAimGrip)
		{
			WorkwearAutoReloadArmTail = 0.0f;
			bWorkwearAutoReloadArmCaughtUp = false;
		}
		else if (bHadWorkwearAutoReloadGrip && Runtime.bIsAiming && Runtime.AimAlpha >= 0.97f)
		{
			// 재장전이 끝난 뒤 애님 그래프의 팔꿈치 자세에 합류할 때까지 보정을 유지함
			WorkwearAutoReloadArmTail = WorkwearAutoReloadArmTailDuration;
		}
		else if (bWorkwearAutoReloadArmCaughtUp &&
			WorkwearAutoReloadArmTail <= WorkwearAutoReloadArmTailDuration - 0.12f)
		{
			WorkwearAutoReloadArmTail = 0.0f;
		}
		else
		{
			WorkwearAutoReloadArmTail = FMath::Max(0.0f, WorkwearAutoReloadArmTail - GetDeltaSeconds());
		}
		bHadWorkwearAutoReloadGrip = bWorkwear && bAutoReloadAimGrip;
	}

	static bool CanTrackPistolAutoReloadGrip(const UShooterFirstPersonAnimInstance& ShooterAnim)
	{
		const AShooterCharacter* Character = ShooterAnim.CachedShooterCharacter;
		return Character &&
			Character->IsLocallyControlled() &&
			(ShooterAnim.CachedPresentation == EShooterPresentation::PreSuit ||
			 ShooterAnim.CachedPresentation == EShooterPresentation::Suit) &&
			ShooterAnim.CurrentWeaponType == EWeaponType::Pistol && !ShooterAnim.bShouldMove &&
			!ShooterAnim.bIsSprinting && !ShooterAnim.bIsFalling && !ShooterAnim.bIsSliding &&
			!ShooterAnim.bIsEquipping && !ShooterAnim.bIsDead &&
			ShooterAnim.ViewModelSprintAlpha <= KINDA_SMALL_NUMBER &&
			ShooterAnim.ViewModelProceduralRuntime.WallOffsetAlpha <= KINDA_SMALL_NUMBER;
	}

	const UShooterCombatComponent* GetCachedCombatComponent(const AShooterCharacter& Character)
	{
		if (CombatOwner.Get() != &Character)
		{
			CombatOwner = &Character;
			CachedCombat = Character.FindComponentByClass<UShooterCombatComponent>();
		}
		return CachedCombat.Get();
	}

	void UpdatePistolAutoReloadGrip(const UShooterFirstPersonAnimInstance& ShooterAnim)
	{
		PistolAutoReloadEntryWeight = 0.0f;
		PistolAutoReloadWristWeight = 0.0f;
		WorkwearAutoReloadTravelCorrection = 0.0f;
		WorkwearAutoReloadWristWeight = 0.0f;
		bAutoReloadProceduralActive = false;
		if (!PistolAutoReloadGrip.IsSet())
		{
			return;
		}

		FPistolAutoReloadGrip& Entry = PistolAutoReloadGrip.GetValue();
		const AShooterCharacter* Character = ShooterAnim.CachedShooterCharacter;
		if (!CanTrackPistolAutoReloadGrip(ShooterAnim) || !Character->IsAimInputHeld() || !Entry.Weapon.IsValid() ||
			Entry.Weapon.Get() != ShooterAnim.CurrentWeapon || Entry.EquipGeneration != Character->GetEquipActionGeneration())
		{
			PistolAutoReloadGrip.Reset();
			return;
		}

		const UAnimMontage* ReloadMontage = Character->GetFirstPersonReloadMontage();
		const FAnimMontageInstance* Montage = bReloading && ReloadMontage
			? ShooterAnim.GetActiveInstanceForMontage(ReloadMontage) : nullptr;
		const bool bWaitingForMontage = Entry.MontageId == INDEX_NONE;
		const double SinceCapture = Character->GetWorld()->GetTimeSeconds() - Entry.CaptureTime;
		if (bWaitingForMontage && SinceCapture > WorkwearPistolReloadEntryDuration)
		{
			PistolAutoReloadGrip.Reset();
			return;
		}
		if (!Montage)
		{
			const FFirstPersonProceduralAnimRuntime& Runtime = ShooterAnim.ViewModelProceduralRuntime;
			if (!bWaitingForMontage && !bReloading &&
				Runtime.AimAlpha >= 0.98f &&
				(Runtime.LeftHandFinalIKAlpha >= 1.0f - KINDA_SMALL_NUMBER ||
				 (Runtime.ReloadPoseAlpha <= KINDA_SMALL_NUMBER && ShooterAnim.ViewModelReloadIKBlendAlpha <= KINDA_SMALL_NUMBER)))
			{
				PistolAutoReloadGrip.Reset();
			}
			return;
		}

		const int32 MontageId = Montage->GetInstanceID();
		if (!bWaitingForMontage && Entry.MontageId != MontageId)
		{
			PistolAutoReloadGrip.Reset();
			return;
		}

		if (bWaitingForMontage)
		{
			const UShooterCombatComponent* Combat = GetCachedCombatComponent(*Character);
			if (!Combat || !Combat->IsAutoReloadRequestActive())
			{
				return;
			}
			// 요청이 소비된 뒤에도 이 몽타주가 이어지는 동안 발사 직전 포즈를 사용한다.
			Entry.MontageId = MontageId;
			const int32 Section = ReloadMontage->GetSectionIndex(Montage->GetCurrentSection());
			if (Section != INDEX_NONE)
			{
				float SectionEnd;
				ReloadMontage->GetSectionStartAndEndTime(Section, Entry.SectionStart, SectionEnd);
			}
		}
		const float Elapsed = Montage->GetPosition() - Entry.SectionStart;
		const float Progress = Elapsed / WorkwearPistolReloadEntryDuration;
		if (ShooterAnim.CachedPresentation == EShooterPresentation::Suit)
		{
			SuitAutoReloadElbowEntryWeight = 1.0f - FMath::SmoothStep(0.28f, 0.48f, Elapsed);
		}
		if (ShooterAnim.CachedPresentation == EShooterPresentation::PreSuit)
		{
			WorkwearAutoReloadTravelCorrection = 1.0f - FMath::SmoothStep(
				WorkwearPistolAutoReloadTravelBlendStart, WorkwearPistolAutoReloadTravelBlendEnd, Elapsed);
			WorkwearAutoReloadWristWeight = FMath::SmoothStep(
				WorkwearAutoReloadWristSmoothingStart, WorkwearAutoReloadWristSmoothingFull, Elapsed) *
				(1.0f - FMath::SmoothStep(WorkwearAutoReloadWristSmoothingFade, WorkwearAutoReloadWristSmoothingEnd, Elapsed));
		}
		GunTargetIndex = ShooterAnim.GetOwningComponent()->GetBoneIndex(TEXT("ik_hand_gun"));
		const float ReleaseTime = FMath::Max(
			ShooterAnim.CurrentProceduralValues->WeaponValues.LeftHandActionProceduralReleaseTime, 0.0f);
		bAutoReloadProceduralActive = ShooterAnim.IsMontageInProceduralActionWindow(ReloadMontage, ReleaseTime);
		// 반동 구간에서는 발사 직전 그립을 따라가고, 손이 그립을 떠나는 동안 남은 보정을 서서히 넘긴다.
		const float RecoilSettle = FMath::SmoothStep(0.0f, WorkwearAutoReloadRecoilSettleProgress, Progress);
		const float GripRelease = FMath::SmoothStep(WorkwearAutoReloadGripReleaseProgress, WorkwearAutoReloadGripJoinProgress, Progress);
		PistolAutoReloadEntryWeight = FMath::Lerp(1.0f, WorkwearAutoReloadGripHoldWeight, RecoilSettle) * (1.0f - GripRelease);
		// 슈트는 손이 그립에서 떨어지는 동안 재장전 손목 방향을 별도로 받아들인다.
		PistolAutoReloadWristWeight = ShooterAnim.CachedPresentation == EShooterPresentation::Suit
			? 1.0f - FMath::SmoothStep(0.0f, SuitPistolAutoReloadWristReleaseDuration, Elapsed)
			: PistolAutoReloadEntryWeight;
		if (ShooterAnim.CachedPresentation == EShooterPresentation::PreSuit)
		{
			// 저장된 그립에서 재장전 자세로 넘어가며 위치 보정을 서서히 해제함
			PistolAutoReloadEntryWeight = 1.0f - FMath::SmoothStep(0.0f, WorkwearAutoReloadGripHandoffSeconds, Elapsed);
			PistolAutoReloadWristWeight = PistolAutoReloadEntryWeight;
		}
	}

	void ApplyPistolLeftArmCorrection(FPoseContext& Output)
	{
		bPistolLeftArmCorrected = true;
		const FBoneContainer& PoseBones = Output.Pose.GetBoneContainer();
		const FCompactPoseBoneIndex Bones[] = {
			PoseBones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshBoneIndices[0])),
			PoseBones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshBoneIndices[1])),
			PoseBones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshBoneIndices[2]))
		};
		for (const FCompactPoseBoneIndex Bone : Bones)
		{
			if (Bone.GetInt() == INDEX_NONE)
			{
				bHasPreviousPose = false;
				bHasWorkwearReloadGripPose = false;
				return;
			}
		}
		if (!bEnablePistolLeftArmCorrection)
		{
			// 그래프의 몽타주·그립 IK와 공통 깊이 보정은 유지한다.
			bHasPreviousPose = false;
			bHasWorkwearReloadGripPose = false;
			WorkwearSprintReturnArmWeight = 0.0f;
			WorkwearSprintReturnStartReloadPose = 0.0f;
			ApplyViewmodelOffsets(Output.Pose);
			return;
		}
		if (PistolAutoReloadEntryWeight > KINDA_SMALL_NUMBER || PistolAutoReloadWristWeight > KINDA_SMALL_NUMBER)
		{
			ApplyPistolAutoReloadGrip(Output.Pose, Bones);
			bHasWorkwearReloadGripPose = false;
		}
		else if (bTrackWorkwearReloadGrip || (PistolAutoReloadGrip.IsSet() && PistolAutoReloadGrip->MontageId != INDEX_NONE))
		{
			BlendWorkwearReloadGrip(Output.Pose, Bones);
		}
		else
		{
			bHasWorkwearReloadGripPose = false;
		}

		if (!bReloading || !bHasPreviousPose || PistolAutoReloadEntryWeight > KINDA_SMALL_NUMBER)
		{
			HandoffStrength = 0.0f;
		}
		else if (!bWasReloading)
		{
			// 손이 팔 사슬을 따라가도록 로컬 공간에서 직전 평가 자세부터 블렌드
			HandoffStrength = PreviousHandoffStrength;
			HandoffElapsed = 0.0f;
			HandoffDuration = FMath::Lerp(PistolReloadArmBlendDuration, SuitPistolADSReloadArmBlendDuration,
				FMath::SmoothStep(0.75f, 1.0f, PreviousAimAlpha));
		}

		if (HandoffStrength > 0.0f && HandoffElapsed < HandoffDuration)
		{
			HandoffElapsed = ReloadHandoffTime >= 0.0f ? ReloadHandoffTime : HandoffElapsed + GetDeltaSeconds();
			const float Weight = HandoffStrength *
				(1.0f - FMath::SmoothStep(0.0f, HandoffDuration, HandoffElapsed));
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Bones); ++Index)
			{
				FTransform& Bone = Output.Pose[Bones[Index]];
				Bone.BlendWith(PreviousPose[Index], Weight);
			}
		}

		CorrectSprintAimReach(Output, Bones);
		if (!bSmoothWorkwearReloadElbow)
		{
			PreviousWorkwearReloadElbowAngle = -1.0;
		}
		bWorkwearReloadWristWasLimited = false;
		if (bSmoothReloadGripRotation || bSmoothWorkwearReloadWrist)
		{
			SmoothReloadGripRotation(Output.Pose, Bones[2]);
			if (SprintReturnGripWeight > KINDA_SMALL_NUMBER)
			{
				CorrectSprintReturnGrip(Output.Pose, Bones[0], Bones[2]);
			}
		}
		if (WorkwearSprintReturnArmWeight > KINDA_SMALL_NUMBER)
		{
			// 실제 재장전 포즈 잔여량에 맞춰 팔꿈치와 손목을 Sprint 자세에 같이 넘김
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Bones); ++Index)
			{
				if (bStartWorkwearSprintReturn)
				{
					WorkwearSprintReturnPose[Index] = PreviousPose[Index];
				}
				Output.Pose[Bones[Index]].BlendWith(WorkwearSprintReturnPose[Index], WorkwearSprintReturnArmWeight);
			}
		}
		if (SprintReturnThumbWeight > KINDA_SMALL_NUMBER)
		{
			RelaxSprintReturnThumb(Output.Pose);
		}
		ApplyViewmodelOffsets(Output.Pose);
		if (bSmoothWorkwearAutoReload)
		{
			SmoothWorkwearAutoReload(Output.Pose, Bones);
		}
		else if (bLimitAutoReloadWristStep)
		{
			LimitAutoReloadWristStep(Output.Pose, Bones);
		}

		if (!bReloading)
		{
			for (int32 Index = 0; Index < UE_ARRAY_COUNT(Bones); ++Index)
			{
				PreviousPose[Index] = Output.Pose[Bones[Index]];
			}
		}
		bHasPreviousPose = true;
		bWasReloading = bReloading;
		PreviousHandoffStrength = AppliedHandoffStrength;
		PreviousAimAlpha = AppliedAimAlpha;
	}

	void ApplyViewmodelOffsets(FCompactPose& Pose)
	{
		// 조준기 높이는 뷰모델 루트에서 보정해 양팔과 총의 상대 자세를 유지함
		FVector ViewmodelOffset = WorkwearReloadDepthOffset + GetWorkwearReloadSetbackOffset(Pose) +
			FVector(0.0, 0.0, PistolIronSightHeight);
		if (WorkwearIronSightHandIndex != INDEX_NONE)
		{
			const FCompactPoseBoneIndex Hand = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(WorkwearIronSightHandIndex));
			if (Hand.GetInt() != INDEX_NONE)
			{
				FCSPose<FCompactPose> ComponentPose;
				ComponentPose.InitPose(Pose);
				const FVector Sight = ComponentPose.GetComponentSpaceTransform(Hand).TransformPosition(WorkwearIronSightInHand);
				// Sight 소켓이 실제 가늠쇠보다 낮아 소켓 기준 목표 높이를 따로 사용함
				constexpr double WorkwearSightSocketTargetHeight = -0.82;
				constexpr double MaxIronSightLift = 2.0;
				const double Height = Sight.Z + ViewmodelOffset.Z - WorkwearIronSightViewInArms.Z;
				ViewmodelOffset.Z += FMath::Clamp(WorkwearSightSocketTargetHeight - Height, 0.0, MaxIronSightLift)
					* WorkwearIronSightWeight;
			}
		}
		if (!ViewmodelOffset.IsNearlyZero())
		{
			// 양손과 총을 함께 옮겨 그립 상대 자세와 손목 회전을 유지함
			Pose[FCompactPoseBoneIndex(0)].AddToTranslation(ViewmodelOffset);
		}
	}

	FVector GetWorkwearReloadSetbackOffset(const FCompactPose& Pose)
	{
		const FCompactPoseBoneIndex Gun = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(GunTargetIndex));
		if (WorkwearReloadSetbackMontageId == INDEX_NONE || Gun.GetInt() == INDEX_NONE)
		{
			TrackedReloadSetbackMontageId = INDEX_NONE;
			return FVector::ZeroVector;
		}

		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FVector WeaponPivot = ComponentPose.GetComponentSpaceTransform(Gun).TransformPosition(WorkwearReloadWeaponPivotInGun);
		const double Setback = FVector::DotProduct(WorkwearReloadFarthestPivot - WeaponPivot, WorkwearReloadDepthAxis);
		if (TrackedReloadSetbackMontageId != WorkwearReloadSetbackMontageId || Setback <= 0.0)
		{
			TrackedReloadSetbackMontageId = WorkwearReloadSetbackMontageId;
			WorkwearReloadFarthestPivot = WeaponPivot;
			return FVector::ZeroVector;
		}

		// 탄창 쪽으로 나가는 동안 도달한 깊이보다 총이 되밀리는 양만 완화함
		const double Distance = FMath::Min(Setback, 2.5) * FMath::SmoothStep(0.0, 0.35, Setback);
		return WorkwearReloadDepthAxis * (Distance * WorkwearReloadSetbackWeight);
	}

	void ApplyPistolAutoReloadGrip(FCompactPose& Pose, const FCompactPoseBoneIndex (&Bones)[3])
	{
		const FCompactPoseBoneIndex Gun = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(GunTargetIndex));
		if (Gun.GetInt() == INDEX_NONE)
		{
			return;
		}

		const FPistolAutoReloadGrip& Entry = PistolAutoReloadGrip.GetValue();
		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FTransform GunTransform = ComponentPose.GetComponentSpaceTransform(Gun);
		const FTransform Wrist = ComponentPose.GetComponentSpaceTransform(Bones[2]);
		const FVector Elbow = ComponentPose.GetComponentSpaceTransform(Bones[1]).GetLocation();
		const FVector Shoulder = ComponentPose.GetComponentSpaceTransform(Bones[0]).GetLocation();
		const float Weight = PistolAutoReloadEntryWeight;
		const FVector HandTarget = FMath::Lerp(Wrist.GetLocation(), GunTransform.TransformPosition(Entry.WristInGun.GetLocation()), Weight);
		const FQuat GripRotation = GunTransform.TransformRotation(Entry.WristInGun.GetRotation());
		const FQuat HandRotation = FQuat::Slerp(Wrist.GetRotation(), GripRotation, PistolAutoReloadWristWeight);
		const FVector ElbowTarget = FMath::Lerp(Elbow, GunTransform.TransformPosition(Entry.ElbowInGun), Weight);

		// 초반 반동으로 총이 몸 쪽에 들어와도 손은 그립을 따라간다. 짧아진 도달 거리만 어깨에서 보완한다.
		const FVector Reach = HandTarget - Shoulder;
		const double ShoulderRetraction = FMath::Max(0.0, Entry.Reach - Reach.Size()) * Weight;
		const FVector ShoulderOffset = -Reach.GetSafeNormal() * ShoulderRetraction;
		ApplyPistolReloadArmTarget(Pose, ComponentPose, Bones, HandTarget, HandRotation, ElbowTarget, ShoulderOffset);
	}

	void ResetWorkwearAutoReloadMotion()
	{
		WorkwearAutoReloadArmTail = 0.0f;
		bWorkwearAutoReloadArmCaughtUp = false;
		bHadWorkwearAutoReloadGrip = false;
		WorkwearWristVelocity = FVector::ZeroVector;
		WorkwearElbowPoleVelocity = 0.0;
		WorkwearElbowBendVelocity = 0.0;
		WorkwearWristAngularVelocity = FVector::ZeroVector;
	}

	static double GetAutoReloadBend(const FVector& Shoulder, const FVector& Elbow, const FVector& Wrist)
	{
		const double CosAngle = FVector::DotProduct((Shoulder - Elbow).GetSafeNormal(), (Wrist - Elbow).GetSafeNormal());
		return FMath::Acos(FMath::Clamp(CosAngle, -1.0, 1.0));
	}

	// 그립과 몽타주가 손을 넘겨줄 때 직전 속도에서 이어감
	template <typename T>
	static T FollowReloadMotion(const T& Previous, const T& Target, T& Velocity, double DeltaTime)
	{
		constexpr double Response = 32.0;
		const T Error = Previous - Target;
		const T Displacement = Velocity + Response * Error;
		const double Decay = FMath::Exp(-Response * DeltaTime);
		Velocity = (Velocity - Response * DeltaTime * Displacement) * Decay;
		return Target + (Error + DeltaTime * Displacement) * Decay;
	}

	static FVector LimitReloadDisplacement(const FVector& Step, FVector& Velocity, double MaxStep)
	{
		const double SoftStep = 0.8 * MaxStep;
		const double Length = Step.Size();
		if (Length <= SoftStep)
		{
			return Step;
		}
		const double Headroom = MaxStep - SoftStep;
		const double LimitedStep = SoftStep + Headroom * (1.0 - FMath::Exp((SoftStep - Length) / Headroom));
		const double Scale = LimitedStep / Length;
		Velocity *= Scale;
		return Step * Scale;
	}

	FVector SmoothWorkwearAutoReloadWristLocation(const FVector& WristLocationInGun, double DeltaTime)
	{
		const FVector PreviousWristLocationInGun = PreviousAutoReloadWristInGun.GetLocation();
		FVector WristTargetInGun = WristLocationInGun;
		if (bReloading && PistolAutoReloadGrip.IsSet() && WorkwearAutoReloadTravelCorrection > 0.0f)
		{
			// 작업복이 그립을 놓을 때 손이 옆과 위로 크게 벌어지는 구간만 줄임
			const FVector Grip = PistolAutoReloadGrip->WristInGun.GetLocation();
			FVector ReleaseOffset = WristTargetInGun - Grip;
			const double ReleaseWeight = WorkwearAutoReloadTravelCorrection;
			ReleaseOffset.Y *= FMath::Lerp(1.0, 0.56, ReleaseWeight);
			ReleaseOffset.Z -= FMath::Max(0.0, ReleaseOffset.Z) * 0.70 * ReleaseWeight;
			WristTargetInGun = Grip + ReleaseOffset;
		}
		const FVector HandStep = FollowReloadMotion(
			PreviousWristLocationInGun, WristTargetInGun, WorkwearWristVelocity, DeltaTime) - PreviousWristLocationInGun;
		const double ReleaseProgress = 1.0 - static_cast<double>(PistolAutoReloadEntryWeight);
		const double ReleaseTravelSpeed = FMath::Lerp(108.0, 164.0, FMath::SmoothStep(0.20, 1.0, ReleaseProgress));
		const double MaxTravel = FMath::Lerp(PistolAutoReloadWristTravelSpeed, ReleaseTravelSpeed,
			static_cast<double>(WorkwearAutoReloadTravelCorrection));
		return PreviousWristLocationInGun + LimitReloadDisplacement(
			HandStep, WorkwearWristVelocity, MaxTravel * DeltaTime);
	}

	FQuat SmoothWorkwearAutoReloadWristRotation(const FQuat& WristRotationInGun, double DeltaTime)
	{
		const FQuat PreviousRotation = PreviousAutoReloadWristInGun.GetRotation();
		FQuat RotationError = (WristRotationInGun * PreviousRotation.Inverse()).GetNormalized();
		RotationError.EnforceShortestArcWith(FQuat::Identity);
		FVector RotationAxis;
		double RotationAngle;
		RotationError.ToAxisAndAngle(RotationAxis, RotationAngle);
		const FVector AngularStep = FollowReloadMotion(FVector::ZeroVector, RotationAxis * RotationAngle,
			WorkwearWristAngularVelocity, DeltaTime);
		// 긴 프레임에서도 그립을 놓은 손목의 회전량을 제한함
		const double ReleaseRotationTime = FMath::Min(DeltaTime, 1.0 / 40.0);
		const double MaxRotation = FMath::DegreesToRadians(FMath::Lerp(
			PistolAutoReloadWristRotationSpeed * DeltaTime,
			WorkwearAutoReloadWristPeakSpeed * ReleaseRotationTime,
			static_cast<double>(WorkwearAutoReloadWristWeight)));
		const FVector RotationStep = LimitReloadDisplacement(AngularStep, WorkwearWristAngularVelocity, MaxRotation);
		return FQuat(
			RotationStep.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector), RotationStep.Size()) * PreviousRotation;
	}

	void SmoothWorkwearAutoReload(FCompactPose& Pose, const FCompactPoseBoneIndex (&Bones)[3])
	{
		const FCompactPoseBoneIndex Gun = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(GunTargetIndex));
		const double DeltaTime = FMath::Clamp(static_cast<double>(GetDeltaSeconds()), 0.0, 1.0 / 30.0);
		if (Gun.GetInt() == INDEX_NONE || DeltaTime <= UE_SMALL_NUMBER)
		{
			return;
		}

		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FTransform GunTransform = ComponentPose.GetComponentSpaceTransform(Gun);
		const FTransform& Upper = ComponentPose.GetComponentSpaceTransform(Bones[0]);
		const FTransform& Lower = ComponentPose.GetComponentSpaceTransform(Bones[1]);
		const FTransform& Wrist = ComponentPose.GetComponentSpaceTransform(Bones[2]);
		const FVector UpperSegment = Lower.GetLocation() - Upper.GetLocation();
		const FVector Forearm = Wrist.GetLocation() - Lower.GetLocation();
		const FTransform WristInGun = Wrist.GetRelativeTransform(GunTransform);
		const FVector HandTarget = SmoothWorkwearAutoReloadWristLocation(WristInGun.GetLocation(), DeltaTime);
		const FVector Shoulder = Upper.GetLocation();
		const FVector FilteredWrist = GunTransform.TransformPosition(HandTarget);

		// 보간한 팔꿈치 굽힘에서 도달 거리를 구해 손과 어깨를 따로 보정할 때 굽힘이 커지는 것을 막음
		const bool bFinishingArmReturn = WorkwearAutoReloadArmTail > 0.0f;
		const double BendSpeed = bFinishingArmReturn ? 160.0 : 255.0;
		constexpr double MaxBendFrameTime = 1.0 / 55.0;
		const double MaxBendStep = FMath::DegreesToRadians(BendSpeed * FMath::Min(DeltaTime, MaxBendFrameTime));
		const double GraphBend = GetAutoReloadBend(Shoulder, Lower.GetLocation(), Wrist.GetLocation());
		const double BendTarget = FollowReloadMotion(PreviousAutoReloadElbowAngle, GraphBend,
			WorkwearElbowBendVelocity, DeltaTime);
		const double BendError = BendTarget - PreviousAutoReloadElbowAngle;
		const double BendScale = 1.0 / FMath::Sqrt(1.0 + FMath::Square(BendError / MaxBendStep));
		WorkwearElbowBendVelocity *= BendScale;
		const double Bend = PreviousAutoReloadElbowAngle + BendError * BendScale;
		// 손목이 그립 소켓을 따라가는 동안 팔꿈치도 그래프 자세에 서서히 합류함
		const double ArmReturnAlpha = bReloading || bFinishingArmReturn
			? 0.0 : FMath::SmoothStep(0.38, 0.975, static_cast<double>(AppliedAimAlpha));
		const double AppliedBend = FMath::Lerp(Bend, GraphBend, ArmReturnAlpha);
		const double Reach = FMath::Sqrt(FMath::Max(0.0, UpperSegment.SizeSquared() + Forearm.SizeSquared() -
			2.0 * UpperSegment.Size() * Forearm.Size() * FMath::Cos(AppliedBend)));
		const FVector Span = FilteredWrist - Shoulder;
		const FVector ReachDirection = Span.GetSafeNormal(
			UE_SMALL_NUMBER, (Wrist.GetLocation() - Shoulder).GetSafeNormal());
		const double ReachError = Span.Size() - Reach;
		// 팔 길이로 부족한 거리는 어깨로 보완하고 과도한 이동은 완만하게 제한함
		constexpr double MaxShoulderOffset = 6.0;
		const double SoftShoulderTravel = ReachError / FMath::Sqrt(1.0 + FMath::Square(ReachError / MaxShoulderOffset));
		// 총이 조준 자세로 올라오기 시작할 때부터 어깨 보정을 늘려 손목의 그립 복귀 경로를 유지함
		const double GripReturnAlpha = bReloading ? 0.0 : FMath::SmoothStep(0.0, 0.26, static_cast<double>(AppliedAimAlpha));
		const double ShoulderTravel = FMath::Lerp(SoftShoulderTravel, ReachError, GripReturnAlpha);
		const FVector ShoulderOffset = ReachDirection * ShoulderTravel;
		const FVector Hand = Shoulder + ShoulderOffset + ReachDirection * Reach;

		const FQuat HandRotation = SmoothWorkwearAutoReloadWristRotation(WristInGun.GetRotation(), DeltaTime);

		// 직전 팔꿈치 방향을 현재 IK 평면으로 옮긴 뒤 회전량을 보간함
		const FVector ReachInGun = GunTransform.InverseTransformVectorNoScale(ReachDirection);
		const FVector PreviousWristLocationInGun = PreviousAutoReloadWristInGun.GetLocation();
		const FVector PreviousReach = (PreviousWristLocationInGun - PreviousAutoReloadShoulderInGun).GetSafeNormal(
			UE_SMALL_NUMBER, ReachInGun);
		const FVector UpperInGun = GunTransform.InverseTransformVectorNoScale(UpperSegment);
		const FVector DesiredPole = FVector::VectorPlaneProject(UpperInGun, ReachInGun).GetSafeNormal();
		const FVector LastElbowPole = FVector::VectorPlaneProject(
			PreviousAutoReloadElbowInGun - PreviousAutoReloadShoulderInGun, PreviousReach).GetSafeNormal();
		const FVector TransportedPole = FQuat::FindBetweenNormals(PreviousReach, ReachInGun).RotateVector(LastElbowPole);
		const FVector PreviousPole = TransportedPole.GetSafeNormal(UE_SMALL_NUMBER, DesiredPole);
		const double PoleAngle = FMath::Atan2(FVector::DotProduct(ReachInGun, FVector::CrossProduct(PreviousPole, DesiredPole)),
			FVector::DotProduct(PreviousPole, DesiredPole));
		const double AngularTravel = FollowReloadMotion(0.0, PoleAngle, WorkwearElbowPoleVelocity, DeltaTime);
		const double MaxPoleSpeed = bFinishingArmReturn ? 160.0 : 220.0;
		const double MaxPoleStep = FMath::DegreesToRadians(MaxPoleSpeed) * FMath::Min(DeltaTime, MaxBendFrameTime);
		const double PoleScale = 1.0 / FMath::Sqrt(1.0 + FMath::Square(AngularTravel / MaxPoleStep));
		WorkwearElbowPoleVelocity *= PoleScale;
		const double PoleTravel = FMath::Lerp(AngularTravel * PoleScale, PoleAngle, ArmReturnAlpha);
		const FVector PoleTarget = FQuat(ReachInGun, PoleTravel).RotateVector(PreviousPole);
		const FVector ElbowPole = Shoulder + ShoulderOffset + GunTransform.TransformVectorNoScale(PoleTarget) * UpperSegment.Size();
		const FQuat AppliedRotation = GunTransform.TransformRotation(HandRotation).GetNormalized();
		const FVector Elbow = ApplyPistolReloadArmTarget(Pose, ComponentPose, Bones,
			Hand, AppliedRotation, ElbowPole, ShoulderOffset);
		if (bFinishingArmReturn)
		{
			// 화면의 손목과 팔꿈치가 그래프 자세에 합류하면 보정을 종료함
			bWorkwearAutoReloadArmCaughtUp = FVector::DistSquared(Elbow, Lower.GetLocation()) <= FMath::Square(0.2) &&
				FVector::DistSquared(Hand, Wrist.GetLocation()) <= FMath::Square(0.1) &&
				AppliedRotation.AngularDistance(Wrist.GetRotation()) <= FMath::DegreesToRadians(1.0);
		}
	}

	void LimitAutoReloadWristStep(FCompactPose& Pose, const FCompactPoseBoneIndex (&Bones)[3])
	{
		const FCompactPoseBoneIndex Gun = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(GunTargetIndex));
		if (Gun.GetInt() == INDEX_NONE)
		{
			return;
		}

		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FTransform GunTransform = ComponentPose.GetComponentSpaceTransform(Gun);
		const FTransform Wrist = ComponentPose.GetComponentSpaceTransform(Bones[2]);
		const FTransform PreviousWrist = PreviousAutoReloadWristInGun * GunTransform;
		const double StepTime = FMath::Clamp(static_cast<double>(GetDeltaSeconds()), 0.0, 1.0 / 30.0);
		double MaxTravel = PistolAutoReloadWristTravelSpeed * StepTime;
		const double MaxAngle = FMath::DegreesToRadians(PistolAutoReloadWristRotationSpeed * StepTime);
		const FVector Travel = Wrist.GetLocation() - PreviousWrist.GetLocation();
		if (WorkwearAutoReloadTravelCorrection > 0.0f && StepTime > UE_SMALL_NUMBER)
		{
			const double SoftStep = WorkwearPistolAutoReloadTravelSoftSpeed * StepTime;
			const double TravelSize = Travel.Size();
			const double Excess = TravelSize - SoftStep;
			if (Excess > 0.0)
			{
				// 그립 이탈 중 짧은 이동은 유지하고 큰 이동만 완만하게 제한한다.
				// 탄창에 이르기 전 재장전 자세에 합류하도록 몽타주 시간으로 제한을 해제한다.
				const double Headroom = (WorkwearPistolAutoReloadTravelSpeed - WorkwearPistolAutoReloadTravelSoftSpeed) * StepTime;
				const double SoftLimitedTravel = SoftStep + Headroom * (1.0 - FMath::Exp(-Excess / Headroom));
				const double OriginalStep = FMath::Min(MaxTravel, TravelSize);
				MaxTravel = FMath::Lerp(OriginalStep, SoftLimitedTravel, static_cast<double>(WorkwearAutoReloadTravelCorrection));
			}
		}
		const double Angle = PreviousWrist.GetRotation().AngularDistance(Wrist.GetRotation());
		FQuat HandRotation = Wrist.GetRotation();
		bool bAdjustRotation = false;
		if (Angle > UE_SMALL_NUMBER)
		{
			double RotationStep = FMath::Min(Angle, MaxAngle);
			if (SuitAutoReloadWristDamping > 0.0f && StepTime > UE_SMALL_NUMBER)
			{
				// 손목 방향을 시간 기반으로 따라가고 큰 변화는 속도 상한에 서서히 접근한다.
				const double FollowAngle = Angle * (1.0 - FMath::Exp(-SuitPistolAutoReloadWristResponse * StepTime));
				const double SuitMaxAngle = FMath::DegreesToRadians(SuitPistolAutoReloadWristRotationSpeed * StepTime);
				const double DampedStep = SuitMaxAngle * FollowAngle / FMath::Sqrt(FMath::Square(SuitMaxAngle) + FMath::Square(FollowAngle));
				RotationStep = FMath::Lerp(RotationStep, DampedStep, static_cast<double>(SuitAutoReloadWristDamping));
			}
			else if (WorkwearAutoReloadWristWeight > 0.0f && StepTime > UE_SMALL_NUMBER)
			{
				// 작업복이 그립을 놓은 뒤 빠르게 도는 손목만 직전 표시 자세에서 이어간다.
				const double SoftAngle = FMath::DegreesToRadians(WorkwearAutoReloadWristSoftSpeed * StepTime);
				const double Excess = Angle - SoftAngle;
				if (Excess > 0.0)
				{
					const double Headroom = FMath::DegreesToRadians(
						(WorkwearAutoReloadWristPeakSpeed - WorkwearAutoReloadWristSoftSpeed) * StepTime);
					const double SoftStep = SoftAngle + Headroom * (1.0 - FMath::Exp(-Excess / Headroom));
					RotationStep = FMath::Lerp(RotationStep, SoftStep, static_cast<double>(WorkwearAutoReloadWristWeight));
				}
			}
			bAdjustRotation = RotationStep < Angle;
			if (bAdjustRotation)
			{
				HandRotation = FQuat::Slerp(PreviousWrist.GetRotation(), HandRotation, RotationStep / Angle);
			}
		}

		// 그립과 몽타주가 손을 넘겨주는 프레임도 직전 화면의 손목에서 이어간다.
		const FTransform Elbow = ComponentPose.GetComponentSpaceTransform(Bones[1]);
		const bool bLimitTravel = Travel.SizeSquared() > FMath::Square(MaxTravel);
		FVector HandTarget = bLimitTravel
			? PreviousWrist.GetLocation() + Travel.GetClampedToMaxSize(MaxTravel) : Wrist.GetLocation();
		FVector ElbowTarget = Elbow.GetLocation();
		FVector ShoulderOffset = FVector::ZeroVector;
		const double ElbowWeight = FMath::Max(WorkwearAutoReloadElbowWeight, SuitAutoReloadElbowWeight);
		if (ElbowWeight > KINDA_SMALL_NUMBER && StepTime > UE_SMALL_NUMBER)
		{
			// 재장전 진입과 그립 복귀 때 화면에 표시된 굽힘과 팔꿈치 방향을 이어감
			const FVector Shoulder = ComponentPose.GetComponentSpaceTransform(Bones[0]).GetLocation();
			const FVector PreviousElbow = GunTransform.TransformPosition(PreviousAutoReloadElbowInGun);
			const FVector ElbowTravel = ElbowTarget - PreviousElbow;
			constexpr double ElbowTravelSpeed = 140.0;
			constexpr double WorkwearElbowBendSpeed = 240.0;
			constexpr double SuitElbowBendSpeed = 285.0;
			const bool bSuitHandoff = SuitAutoReloadElbowWeight > KINDA_SMALL_NUMBER;
			const double ElbowBendSpeed = bSuitHandoff ? SuitElbowBendSpeed : WorkwearElbowBendSpeed;
			const double BendStepTime = bSuitHandoff ? StepTime : FMath::Min(StepTime, 1.0 / 55.0);
			constexpr double MaxShoulderOffset = 5.0;
			ElbowTarget = FMath::Lerp(ElbowTarget, PreviousElbow + ElbowTravel.GetClampedToMaxSize(ElbowTravelSpeed * StepTime),
				ElbowWeight);

			// 손목 이동 제한이 반영된 목표 위치를 기준으로 굽힘을 계산함
			const double UpperLength = FVector::Distance(Shoulder, Elbow.GetLocation());
			const double LowerLength = FVector::Distance(Elbow.GetLocation(), Wrist.GetLocation());
			const FVector ShoulderToHand = HandTarget - Shoulder;
			const double Span = FMath::Square(UpperLength) + FMath::Square(LowerLength);
			const double SpanScale = 2.0 * UpperLength * LowerLength;
			if (SpanScale > UE_SMALL_NUMBER)
			{
				const double Bend = FMath::Acos(FMath::Clamp((Span - ShoulderToHand.SizeSquared()) / SpanScale, -1.0, 1.0));
				const double MaxBendStep = FMath::DegreesToRadians(ElbowBendSpeed * BendStepTime);
				const double BendDelta = Bend - PreviousAutoReloadElbowAngle;
				const double RelativeStep = BendDelta / MaxBendStep;
				const double LimitedBend = bSuitHandoff
					? PreviousAutoReloadElbowAngle + FMath::Clamp(BendDelta, -MaxBendStep, MaxBendStep)
					: PreviousAutoReloadElbowAngle + BendDelta / FMath::Sqrt(1.0 + FMath::Square(RelativeStep));
				if (!FMath::IsNearlyEqual(Bend, LimitedBend))
				{
					const double Reach = FMath::Sqrt(FMath::Max(0.0, Span - SpanScale * FMath::Cos(LimitedBend)));
					const double Offset = FMath::Clamp(ShoulderToHand.Size() - Reach, -MaxShoulderOffset, MaxShoulderOffset);
					const FVector ReachDirection = ShoulderToHand.GetSafeNormal();
					const double AppliedOffset = Offset * ElbowWeight;
					ShoulderOffset = ReachDirection * AppliedOffset;
					// 그립을 놓기 시작하면 어깨 보정 후 남은 도달 거리를 손 위치에서 보완함
					const double ReleasedGrip = 1.0 - PistolAutoReloadEntryWeight;
					const double ReleaseWeight = bSuitHandoff
						? (bReloading ? FMath::SmoothStep(0.15, 0.65, ReleasedGrip) * ElbowWeight : 0.0)
						: FMath::SmoothStep(0.18, 0.74, ReleasedGrip) * WorkwearAutoReloadTravelCorrection;
					const double MaxFreeHandReachCorrection = bSuitHandoff ? 3.0 : 5.0;
					const double ReachError = ShoulderToHand.Size() - Reach - AppliedOffset;
					HandTarget -= ReachDirection * FMath::Clamp(ReachError,
						-MaxFreeHandReachCorrection, MaxFreeHandReachCorrection) * ReleaseWeight;
				}
			}
		}
		if (!HandTarget.Equals(Wrist.GetLocation(), KINDA_SMALL_NUMBER) || !ShoulderOffset.IsNearlyZero() ||
			!ElbowTarget.Equals(Elbow.GetLocation(), KINDA_SMALL_NUMBER))
		{
			ApplyPistolReloadArmTarget(Pose, ComponentPose, Bones, HandTarget, HandRotation, ElbowTarget, ShoulderOffset);
		}
		else if (bAdjustRotation)
		{
			Pose[Bones[2]].SetRotation(Elbow.InverseTransformRotation(HandRotation).GetNormalized());
		}
	}

	void BlendWorkwearReloadGrip(FCompactPose& Pose, const FCompactPoseBoneIndex (&Bones)[3])
	{
		const FCompactPoseBoneIndex Gun = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(GunTargetIndex));
		if (Gun.GetInt() == INDEX_NONE)
		{
			bHasWorkwearReloadGripPose = false;
			return;
		}

		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FTransform GunTransform = ComponentPose.GetComponentSpaceTransform(Gun);
		const FTransform Wrist = ComponentPose.GetComponentSpaceTransform(Bones[2]);
		const FVector Elbow = ComponentPose.GetComponentSpaceTransform(Bones[1]).GetLocation();
		const bool bAutoReloadAimGrip = PistolAutoReloadGrip.IsSet() &&
			PistolAutoReloadGrip->MontageId != INDEX_NONE;
		if (bReloading && (bAutoReloadAimGrip
			? bAutoReloadProceduralActive || !bHasWorkwearReloadGripPose
			: WorkwearReloadGripProgress <= KINDA_SMALL_NUMBER))
		{
			// 블렌드아웃 직전의 손목과 팔꿈치를 총 기준으로 저장해 양손이 함께 움직이게 함
			WorkwearReloadWristInGun = GunTransform.InverseTransformPosition(Wrist.GetLocation());
			WorkwearReloadWristRotationInGun = GunTransform.InverseTransformRotation(Wrist.GetRotation());
			WorkwearReloadElbowInGun = GunTransform.InverseTransformPosition(Elbow);
			bHasWorkwearReloadGripPose = true;
			return;
		}
		if (!bHasWorkwearReloadGripPose)
		{
			return;
		}

		const bool bReturnToAimGrip = bAutoReloadAimGrip || WorkwearGripReturnMontageId != INDEX_NONE;
		if (bReturnToAimGrip && WorkwearReloadGripGraphWeight >= 1.0f)
		{
			return;
		}
		const float Progress = FMath::SmoothStep(0.0f, 1.0f, WorkwearReloadGripProgress);
		// 재장전 포즈가 빠지는 동안은 최종 그립으로 이어지는 하나의 타깃만 사용함
		const FVector GripInGun = FMath::Lerp(WorkwearReloadWristInGun, WorkwearReloadGripOffset, Progress);
		FVector HandTarget = GunTransform.TransformPosition(GripInGun);
		FQuat HandRotation = Wrist.GetRotation();
		if (bReturnToAimGrip)
		{
			// 같은 진행률로 위치와 회전을 넘기고 최종 IK가 자리 잡으면 그래프에 합류함
			const FTransform& AimGrip = bAutoReloadAimGrip ? PistolAutoReloadGrip->WristInGun : WorkwearAimGripInGun;
			// 발사 직전 손목에는 시점과 팔 보정이 남아 있어 복귀 위치는 ADS와 같은 그립 소켓을 사용함
			const FVector GripInGunSpace = bAutoReloadAimGrip && !WorkwearAimGripLocationInGun.IsNearlyZero()
				? WorkwearAimGripLocationInGun : AimGrip.GetLocation();
			const FVector GripLocation = GunTransform.TransformPosition(GripInGunSpace);
			const FQuat GripRotation = GunTransform.TransformRotation(AimGrip.GetRotation());
			const FQuat StartRotation = GunTransform.TransformRotation(WorkwearReloadWristRotationInGun);
			HandTarget = FMath::Lerp(GunTransform.TransformPosition(WorkwearReloadWristInGun), GripLocation, Progress);
			HandTarget = FMath::Lerp(HandTarget, Wrist.GetLocation(), WorkwearReloadGripGraphWeight);
			HandRotation = FQuat::Slerp(FQuat::Slerp(StartRotation, GripRotation, Progress),
				Wrist.GetRotation(), WorkwearReloadGripGraphWeight);
		}
		const FVector ElbowTarget = FMath::Lerp(GunTransform.TransformPosition(WorkwearReloadElbowInGun), Elbow, Progress);
		ApplyPistolReloadArmTarget(Pose, ComponentPose, Bones, HandTarget, HandRotation, ElbowTarget, FVector::ZeroVector);
	}

	static FVector ApplyPistolReloadArmTarget(FCompactPose& Pose, FCSPose<FCompactPose>& ComponentPose,
		const FCompactPoseBoneIndex (&Bones)[3], const FVector& HandTarget, const FQuat& HandRotation,
		const FVector& ElbowTarget, const FVector& ShoulderOffset)
	{
		FTransform Upper = ComponentPose.GetComponentSpaceTransform(Bones[0]);
		FTransform Lower = ComponentPose.GetComponentSpaceTransform(Bones[1]);
		const FTransform Wrist = ComponentPose.GetComponentSpaceTransform(Bones[2]);
		const FVector Shoulder = Upper.GetLocation() + ShoulderOffset;
		const FVector Elbow = Lower.GetLocation() + ShoulderOffset;
		const FVector Hand = Wrist.GetLocation() + ShoulderOffset;
		FVector SolvedElbow;
		FVector SolvedWrist;
		UKismetAnimationLibrary::K2_TwoBoneIK(Shoulder, Elbow, Hand, ElbowTarget,
			HandTarget, SolvedElbow, SolvedWrist, false, 1.0f, 1.0f);
		Upper.SetRotation((FQuat::FindBetweenVectors(Elbow - Shoulder, SolvedElbow - Shoulder) * Upper.GetRotation()).GetNormalized());
		Upper.SetLocation(Shoulder);
		Lower.SetRotation((FQuat::FindBetweenVectors(Hand - Elbow, SolvedWrist - SolvedElbow) * Lower.GetRotation()).GetNormalized());
		Lower.SetLocation(SolvedElbow);
		const FTransform Parent = ComponentPose.GetComponentSpaceTransform(Pose.GetParentBoneIndex(Bones[0]));
		Pose[Bones[0]] = Upper.GetRelativeTransform(Parent);
		Pose[Bones[1]] = Lower.GetRelativeTransform(Upper);
		FTransform SolvedHand = Wrist;
		SolvedHand.SetLocation(SolvedWrist);
		SolvedHand.SetRotation(HandRotation);
		Pose[Bones[2]] = SolvedHand.GetRelativeTransform(Lower);
		return SolvedElbow;
	}

	void CorrectSprintReturnGrip(FCompactPose& Pose, FCompactPoseBoneIndex UpperArm, FCompactPoseBoneIndex Wrist)
	{
		const FCompactPoseBoneIndex Grip = Pose.GetBoneContainer().MakeCompactPoseIndex(FMeshPoseBoneIndex(GripTargetIndex));
		if (Grip.GetInt() == INDEX_NONE)
		{
			return;
		}

		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FVector GripGap = ComponentPose.GetComponentSpaceTransform(Grip).GetLocation() -
			ComponentPose.GetComponentSpaceTransform(Wrist).GetLocation();
		const FVector Correction = GripGap.GetClampedToMaxSize(WorkwearPistolSprintReturnGripCorrection) * SprintReturnGripWeight;
		// 팔꿈치 굽힘과 손목 회전을 유지한 채 왼손을 그립 쪽으로 이동
		Pose[UpperArm].AddToTranslation(ComponentPose.GetComponentSpaceTransform(Pose.GetParentBoneIndex(UpperArm))
			.InverseTransformVector(Correction));
	}

	void RelaxSprintReturnThumb(FCompactPose& Pose) const
	{
		const FBoneContainer& Bones = Pose.GetBoneContainer();
		const FCompactPoseBoneIndex Joint = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(ThumbJointIndex));
		const FCompactPoseBoneIndex Distal = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(ThumbDistalIndex));
		const FCompactPoseBoneIndex Index = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(IndexDistalIndex));
		if (Joint.GetInt() == INDEX_NONE || Distal.GetInt() == INDEX_NONE || Index.GetInt() == INDEX_NONE)
		{
			return;
		}

		// 엄지 뿌리와 손목을 고정한 채 엄지를 구부러진 검지 쪽으로 접음
		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FTransform Thumb = ComponentPose.GetComponentSpaceTransform(Joint);
		const FVector DistalDirection = ComponentPose.GetComponentSpaceTransform(Distal).GetLocation() - Thumb.GetLocation();
		const FVector IndexDirection = ComponentPose.GetComponentSpaceTransform(Index).GetLocation() - Thumb.GetLocation();
		const FQuat Flexion = FQuat::FindBetweenVectors(DistalDirection, IndexDirection);
		const FQuat Rotation = FQuat::Slerp(FQuat::Identity, Flexion, SprintReturnThumbWeight) * Thumb.GetRotation();
		Pose[Joint].SetRotation(ComponentPose.GetComponentSpaceTransform(Pose.GetParentBoneIndex(Joint))
			.InverseTransformRotation(Rotation).GetNormalized());
	}

	void SmoothReloadGripRotation(FCompactPose& Pose, FCompactPoseBoneIndex Wrist)
	{
		const FBoneContainer& PoseBones = Pose.GetBoneContainer();
		const FCompactPoseBoneIndex Grip = PoseBones.MakeCompactPoseIndex(FMeshPoseBoneIndex(GripTargetIndex));
		const FCompactPoseBoneIndex Gun = PoseBones.MakeCompactPoseIndex(FMeshPoseBoneIndex(GunTargetIndex));
		if (Gun.GetInt() == INDEX_NONE)
		{
			return;
		}

		FCSPose<FCompactPose> ComponentPose;
		ComponentPose.InitPose(Pose);
		const FQuat GunRotation = ComponentPose.GetComponentSpaceTransform(Gun).GetRotation();
		const FQuat WristRotation = ComponentPose.GetComponentSpaceTransform(Wrist).GetRotation();
		const FTransform WristParent = ComponentPose.GetComponentSpaceTransform(Pose.GetParentBoneIndex(Wrist));
		if (bSmoothWorkwearReloadWrist)
		{
			// 최종 그립 가중치가 줄어드는 동안 재장전 자세도 손목 회전에 영향을 줌
			const FQuat WristInGun = GunRotation.Inverse() * WristRotation;
			const double WristAngle = PreviousWristInGun.AngularDistance(WristInGun);
			const double MaxWristAngle = FMath::DegreesToRadians(WorkwearPistolSprintReloadWristSpeed * GetDeltaSeconds());
			if (WristAngle > MaxWristAngle && WristAngle > UE_SMALL_NUMBER)
			{
				const FQuat SmoothedWrist = GunRotation * FQuat::Slerp(PreviousWristInGun, WristInGun, MaxWristAngle / WristAngle);
				Pose[Wrist].SetRotation(WristParent.InverseTransformRotation(SmoothedWrist).GetNormalized());
				bWorkwearReloadWristWasLimited = true;
			}
		}

		if (!bSmoothReloadGripRotation || Grip.GetInt() == INDEX_NONE)
		{
			return;
		}
		const FQuat GripRotation = ComponentPose.GetComponentSpaceTransform(Grip).GetRotation();
		const FQuat GripInGun = GunRotation.Inverse() * GripRotation;
		const double Angle = PreviousGripInGun.AngularDistance(GripInGun);
		const double MaxAngle = FMath::DegreesToRadians(ReloadGripRotationSpeed * GetDeltaSeconds());
		const bool bLimitGrip = Angle > MaxAngle && Angle > UE_SMALL_NUMBER;
		FQuat SmoothedGrip = GripRotation;
		FQuat SmoothedWrist = WristRotation;
		if (bLimitGrip)
		{
			SmoothedGrip = GunRotation * FQuat::Slerp(PreviousGripInGun, GripInGun, MaxAngle / Angle);
			SmoothedWrist = SmoothedGrip * GripRotation.Inverse() * WristRotation;
		}

		bool bLimitWrist = false;
		if (bLimitWorkwearSprintReturnWrist)
		{
			// 총의 움직임이 그립 회전에 더해지므로 팔 메시 공간에서 손목 회전 속도를 제한
			const double WristAngle = PreviousReturnWrist.AngularDistance(SmoothedWrist);
			const double WristMaxAngle = FMath::DegreesToRadians(WorkwearPistolSprintReturnWristSpeed * GetDeltaSeconds());
			if (WristAngle > WristMaxAngle && WristAngle > UE_SMALL_NUMBER)
			{
				const FQuat LimitedWrist = FQuat::Slerp(PreviousReturnWrist, SmoothedWrist, WristMaxAngle / WristAngle);
				SmoothedGrip = LimitedWrist * SmoothedWrist.Inverse() * SmoothedGrip;
				SmoothedWrist = LimitedWrist;
				bLimitWrist = true;
			}
		}
		if (!bLimitGrip && !bLimitWrist)
		{
			return;
		}

		Pose[Grip].SetRotation(ComponentPose.GetComponentSpaceTransform(Pose.GetParentBoneIndex(Grip))
			.InverseTransformRotation(SmoothedGrip).GetNormalized());
		if (!bSmoothWorkwearReloadWrist)
		{
			Pose[Wrist].SetRotation(WristParent.InverseTransformRotation(SmoothedWrist).GetNormalized());
		}
	}

	void CorrectSprintAimReach(FPoseContext& Output, const FCompactPoseBoneIndex (&Bones)[3])
	{
		if (!bSmoothWorkwearReloadElbow &&
			((!bLimitReloadAimReach && !bLimitWorkwearSprintAimElbow && ReachCorrectionWeight <= KINDA_SMALL_NUMBER) ||
				!bHasPreviousPose || bWasReloading))
		{
			return;
		}

		FTransform& UpperArm = Output.Pose[Bones[0]];
		FTransform& Forearm = Output.Pose[Bones[1]];
		FTransform& Wrist = Output.Pose[Bones[2]];
		FTransform ForearmInParent = Forearm * UpperArm;
		const FTransform WristInParent = Wrist * ForearmInParent;
		const FVector Shoulder = UpperArm.GetLocation();
		const FVector Elbow = ForearmInParent.GetLocation();
		const FVector Hand = WristInParent.GetLocation();
		const double UpperLength = FVector::Distance(Shoulder, Elbow);
		const double LowerLength = FVector::Distance(Elbow, Hand);
		const FVector Reach = Hand - Shoulder;
		const double ReachLength = Reach.Size();
		if (UpperLength < UE_SMALL_NUMBER || LowerLength < UE_SMALL_NUMBER)
		{
			return;
		}
		const auto ReachAtElbowAngle = [UpperLength, LowerLength](double Angle)
		{
			return FMath::Sqrt(FMath::Square(UpperLength) + FMath::Square(LowerLength) -
				2.0 * UpperLength * LowerLength * FMath::Cos(FMath::DegreesToRadians(Angle)));
		};
		double ShoulderCorrection =
			FMath::Max(0.0, ReachLength - ReachAtElbowAngle(PistolMaxLeftElbowAngle)) * ReachCorrectionWeight;
		if (bSmoothWorkwearReloadElbow)
		{
			const double CurrentAngle = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(
				FVector::DotProduct(Shoulder - Elbow, Hand - Elbow) / (UpperLength * LowerLength), -1.0, 1.0)));
			const double MinAngle = PreviousWorkwearReloadElbowAngle -
				WorkwearPistolSprintReloadElbowFlexionSpeed * GetDeltaSeconds();
			PreviousWorkwearReloadElbowAngle = FMath::Max(CurrentAngle, MinAngle);
			// 손의 위치와 회전을 고정하고 팔꿈치가 굽혀지는 만큼 어깨 쪽에서 여유를 확보
			ShoulderCorrection = CurrentAngle < MinAngle ? ReachLength - ReachAtElbowAngle(MinAngle) : 0.0;
		}
		if (bLimitReloadAimReach || bLimitWorkwearAimExtension || bLimitWorkwearSprintAimElbow)
		{
			const FTransform PreviousForearm = PreviousPose[1] * PreviousPose[0];
			const FVector PreviousElbow = PreviousForearm.GetLocation();
			const FVector PreviousUpperDirection = (PreviousPose[0].GetLocation() - PreviousElbow).GetSafeNormal();
			const FVector PreviousLowerDirection = (PreviousForearm.TransformPosition(PreviousPose[2].GetLocation()) -
				PreviousElbow).GetSafeNormal();
			const double PreviousAngle = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(
				FVector::DotProduct(PreviousUpperDirection, PreviousLowerDirection), -1.0, 1.0)));
			if (bLimitReloadAimReach || bLimitWorkwearAimExtension)
			{
				const float ExtensionSpeed = bLimitWorkwearAimExtension
					? WorkwearPistolDownAimElbowExtensionSpeed : SuitPistolReloadToAimElbowExtensionSpeed;
				const double MaxAngle = FMath::Min(180.0, PreviousAngle + ExtensionSpeed * GetDeltaSeconds());
				const double ExtensionCorrection = ReachLength - ReachAtElbowAngle(MaxAngle);
				ShoulderCorrection = FMath::Max(ShoulderCorrection,
					ExtensionCorrection * (bLimitWorkwearAimExtension ? ReachCorrectionWeight : 1.0f));
			}
			if ((bAimReleasedDuringReloadHandoff || bLimitWorkwearSprintAimElbow) && ShoulderCorrection <= 0.0)
			{
				// 손 위치는 유지하고 어깨에서 팔이 접히는 속도만 제한
				const float FlexionSpeed = bLimitWorkwearSprintAimElbow
					? WorkwearPistolSprintReloadElbowFlexionSpeed : SuitPistolReloadAimReleaseElbowFlexionSpeed;
				const double MinAngle = FMath::Max(0.0, PreviousAngle - FlexionSpeed * GetDeltaSeconds());
				ShoulderCorrection = FMath::Min(0.0, ReachLength - ReachAtElbowAngle(MinAngle));
			}
		}
		if (FMath::Abs(ShoulderCorrection) <= UE_SMALL_NUMBER || ReachLength <= UE_SMALL_NUMBER)
		{
			return;
		}

		const FVector Direction = Reach / ReachLength;
		const FVector CorrectedShoulder = Shoulder + Direction * ShoulderCorrection;
		FVector BendDirection = FVector::VectorPlaneProject(Elbow - Shoulder, Direction);
		if (BendDirection.SizeSquared() < FMath::Square(0.5))
		{
			const FVector PreviousElbow = PreviousPose[0].TransformPosition(PreviousPose[1].GetLocation());
			BendDirection = FVector::VectorPlaneProject(PreviousElbow - Shoulder, Direction);
		}
		if (BendDirection.IsNearlyZero())
		{
			return;
		}

		FVector CorrectedElbow;
		FVector SolvedHand;
		UKismetAnimationLibrary::K2_TwoBoneIK(
			CorrectedShoulder, Elbow + (CorrectedShoulder - Shoulder), Hand + (CorrectedShoulder - Shoulder),
			CorrectedShoulder + BendDirection, Hand, CorrectedElbow, SolvedHand, false, 1.0f, 1.0f);
		UpperArm.SetLocation(CorrectedShoulder);
		UpperArm.SetRotation((FQuat::FindBetweenVectors(Elbow - Shoulder, CorrectedElbow - CorrectedShoulder) *
			UpperArm.GetRotation()).GetNormalized());
		ForearmInParent.SetLocation(CorrectedElbow);
		ForearmInParent.SetRotation((FQuat::FindBetweenVectors(Hand - Elbow, Hand - CorrectedElbow) *
			ForearmInParent.GetRotation()).GetNormalized());
		Forearm = ForearmInParent.GetRelativeTransform(UpperArm);
		Wrist = WristInParent.GetRelativeTransform(ForearmInParent);
	}

	TWeakObjectPtr<const USkeletalMesh> PreviousMesh;
	TWeakObjectPtr<AWeaponBase> PreviousWeapon;
	TWeakObjectPtr<const AShooterCharacter> CombatOwner;
	TWeakObjectPtr<const UShooterCombatComponent> CachedCombat;
	struct FPistolAutoReloadGrip
	{
		TWeakObjectPtr<AWeaponBase> Weapon;
		uint32 EquipGeneration = 0;
		double CaptureTime = 0.0;
		int32 MontageId = INDEX_NONE;
		float SectionStart = 0.0f;
		FTransform WristInGun = FTransform::Identity;
		FVector ElbowInGun = FVector::ZeroVector;
		double Reach = 0.0;
	};
	TOptional<FPistolAutoReloadGrip> PistolAutoReloadGrip;
	float PistolAutoReloadEntryWeight = 0.0f;
	float PistolAutoReloadWristWeight = 0.0f;
	float WorkwearAutoReloadTravelCorrection = 0.0f;
	float WorkwearAutoReloadWristWeight = 0.0f;
	bool bAutoReloadProceduralActive = false;
	bool bLimitAutoReloadWristStep = false;
	static constexpr float WorkwearAutoReloadArmTailDuration = 0.65f;
	bool bWorkwearAutoReloadArmCaughtUp = false;
	float WorkwearAutoReloadArmTail = 0.0f;
	bool bHadWorkwearAutoReloadGrip = false;
	bool bSmoothWorkwearAutoReload = false;
	FVector WorkwearWristVelocity = FVector::ZeroVector;
	double WorkwearElbowPoleVelocity = 0.0;
	double WorkwearElbowBendVelocity = 0.0;
	FVector WorkwearWristAngularVelocity = FVector::ZeroVector;
	float SuitAutoReloadWristDamping = 0.0f;
	FTransform PreviousAutoReloadWristInGun = FTransform::Identity;
	int32 MeshBoneIndices[3] = {};
	int32 GripTargetIndex = INDEX_NONE;
	int32 GunTargetIndex = INDEX_NONE;
	int32 ThumbJointIndex = INDEX_NONE;
	int32 ThumbDistalIndex = INDEX_NONE;
	int32 IndexDistalIndex = INDEX_NONE;
	FQuat PreviousGripInGun = FQuat::Identity;
	FTransform PreviousPose[3];
	FTransform WorkwearSprintReturnPose[3];
	float WorkwearSprintReturnStartReloadPose = 0.0f;
	float WorkwearSprintReturnArmWeight = 0.0f;
	bool bStartWorkwearSprintReturn = false;
	FVector WorkwearReloadWristInGun = FVector::ZeroVector;
	FQuat WorkwearReloadWristRotationInGun = FQuat::Identity;
	FTransform WorkwearAimGripInGun = FTransform::Identity;
	FVector WorkwearAimGripLocationInGun = FVector::ZeroVector;
	int32 WorkwearGripReturnMontageId = INDEX_NONE;
	float WorkwearReloadGripGraphWeight = 1.0f;
	FVector WorkwearReloadElbowInGun = FVector::ZeroVector;
	FVector WorkwearReloadGripOffset = FVector::ZeroVector;
	FVector WorkwearReloadDepthOffset = FVector::ZeroVector;
	double PistolIronSightHeight = 0.0;
	int32 WorkwearIronSightHandIndex = INDEX_NONE;
	float WorkwearIronSightWeight = 0.0f;
	FVector WorkwearIronSightInHand = FVector::ZeroVector;
	FVector WorkwearIronSightViewInArms = FVector::ZeroVector;
	FVector WorkwearReloadDepthAxis = FVector::ForwardVector;
	FVector WorkwearReloadWeaponPivotInGun = FVector::ZeroVector;
	FVector WorkwearReloadFarthestPivot = FVector::ZeroVector;
	int32 WorkwearReloadSetbackMontageId = INDEX_NONE;
	int32 TrackedReloadSetbackMontageId = INDEX_NONE;
	float WorkwearReloadSetbackWeight = 0.0f;
	float WorkwearReloadGripProgress = 0.0f;
	bool bTrackWorkwearReloadGrip = false;
	bool bHasWorkwearReloadGripPose = false;
	float ReachCorrectionWeight = 0.0f;
	float SprintReturnGripWeight = 0.0f;
	float SprintReturnThumbWeight = 0.0f;
	float AppliedHandoffStrength = 0.0f;
	float PreviousHandoffStrength = 0.0f;
	FVector PreviousAutoReloadShoulderInGun = FVector::ZeroVector;
	FVector PreviousAutoReloadElbowInGun = FVector::ZeroVector;
	double PreviousAutoReloadElbowAngle = 0.0;
	float WorkwearAutoReloadElbowWeight = 0.0f;
	float SuitAutoReloadElbowWeight = 0.0f;
	float SuitAutoReloadElbowEntryWeight = 0.0f;
	float AppliedAimAlpha = 0.0f;
	float PreviousAimAlpha = 0.0f;
	float ReloadHandoffTime = -1.0f;
	float HandoffElapsed = 0.0f;
	float HandoffStrength = 0.0f;
	float HandoffDuration = PistolReloadArmBlendDuration;
	bool bTrackArm = false;
	bool bEvaluatingPistolRoot = false;
	bool bPistolLeftArmCorrected = false;
	bool bEnablePistolLeftArmCorrection = true;
	bool bLimitReloadAimReach = false;
	bool bLimitWorkwearAimExtension = false;
	bool bAimReleasedDuringReloadHandoff = false;
	float ReloadGripRotationSpeed = SuitPistolReloadGripReturnSpeed;
	FQuat PreviousWristInGun = FQuat::Identity;
	bool bSmoothWorkwearReloadWrist = false;
	bool bSmoothWorkwearReloadElbow = false;
	double PreviousWorkwearReloadElbowAngle = -1.0;
	bool bWorkwearReloadWristWasLimited = false;
	bool bSmoothReloadGripRotation = false;
	bool bLimitWorkwearSprintReturnWrist = false;
	bool bLimitWorkwearSprintAimElbow = false;
	FQuat PreviousReturnWrist = FQuat::Identity;
	bool bReloading = false;
	bool bWasReloading = false;
	bool bHasPreviousPose = false;
};

void UShooterFirstPersonAnimInstance::ApplyPistolLeftArmCorrectionFromGraph(FPoseContext& Output)
{
	static_cast<FShooterFirstPersonAnimProxy&>(*Output.AnimInstanceProxy).ApplyPistolLeftArmCorrectionFromGraph(Output);
}

FAnimInstanceProxy* UShooterFirstPersonAnimInstance::CreateAnimInstanceProxy()
{
	return new FShooterFirstPersonAnimProxy(this);
}

void UShooterFirstPersonAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
	delete static_cast<FShooterFirstPersonAnimProxy*>(InProxy);
}

void UShooterFirstPersonAnimInstance::NativeInitializeAnimation()
{
	Super::NativeInitializeAnimation();
	bWorkwearReloadAimReturn = false;
	bWorkwearManualReload = false;
	WorkwearSprintReloadMontageId = INDEX_NONE;
	WorkwearSprintReloadAlpha = -1.0f;
	WorkwearReloadAimAlpha = 0.0f;
	bWeaponSwitchPoseActive = false;
	WeaponSwitchPoseElapsed = 0.0f;

	if (CachedShooterCharacter)
	{
		CachedShooterCharacter->OnCharacterDeath.RemoveDynamic(this, &UShooterFirstPersonAnimInstance::HandleOwnerDeath);
	}

	APawn* OwnerPawn = TryGetPawnOwner();
	CachedShooterCharacter = Cast<AShooterCharacter>(OwnerPawn);

	if (!CachedShooterCharacter)
	{
		UE_LOG(LogTemp, Warning, TEXT("[FPAnim] NativeInitializeAnimation failed OwnerPawn=%s"), *GetNameSafe(OwnerPawn));
		return;
	}

	if (USkeletalMeshComponent* OwningMesh = GetOwningComponent())
	{
		if (BoneTraceMesh.IsValid() && BoneTraceDelegateHandle.IsValid())
		{
			BoneTraceMesh->UnregisterOnBoneTransformsFinalizedDelegate(BoneTraceDelegateHandle);
		}
		BoneTraceMesh = OwningMesh;
		BoneTraceDelegateHandle = OwningMesh->RegisterOnBoneTransformsFinalizedDelegate(
			FOnBoneTransformsFinalizedMultiCast::FDelegate::CreateUObject(this, &UShooterFirstPersonAnimInstance::TraceFinalizedFirstPersonBones));
		BoneTraceFrameCount = 0;
		UE_LOG(
			LogTemp,
			Log,
			TEXT("%s [FPAnim] Init AnimClass=%s Mesh=%s Owner=%s WeaponType=%d"),
			OutlierNet::GetNetPrefix(CachedShooterCharacter),
			*GetClass()->GetName(),
			*GetNameSafe(OwningMesh),
			*GetNameSafe(CachedShooterCharacter),
			static_cast<int32>(CachedShooterCharacter->GetWeaponType()));
	}

	FirstPersonDiagnosticLogTimeRemaining = 0.0f;
	if (CVarOutlierFirstPersonAnimDiagnostics.GetValueOnGameThread() != 0)
	{
		LogFirstPersonDiagnostics(TEXT("Initialize"));
	}

	CachedShooterCharacter->OnCharacterDeath.AddUniqueDynamic(this, &UShooterFirstPersonAnimInstance::HandleOwnerDeath);

	bIsSliding = CachedShooterCharacter->IsSliding();
	bIsAiming = CachedShooterCharacter->IsAiming();
	bIsReloading = CachedShooterCharacter->IsReloading();
	bIsDead = CachedShooterCharacter->IsDead();
	RefreshPresentationState();
}

void UShooterFirstPersonAnimInstance::RefreshPresentationState()
{
	if (!CachedShooterCharacter)
	{
		CachedShooterCharacter = Cast<AShooterCharacter>(TryGetPawnOwner());
	}
	// 이전 Skeleton의 IK/반동/보간 시작값은 폐기하고, 현재 무기로 새 상태의 목표를 다시 읽는다.
	bWorkwearReloadAimReturn = false;
	bWorkwearManualReload = false;
	WorkwearSprintReloadMontageId = INDEX_NONE;
	WorkwearSprintReloadAlpha = -1.0f;
	WorkwearReloadAimAlpha = 0.0f;
	bWeaponSwitchPoseActive = false;
	WeaponSwitchPoseStart = FWeaponSwitchPose();
	WeaponSwitchPoseElapsed = 0.0f;
	CurrentProceduralValues = nullptr;
	UpdateFirstPersonProceduralValues(0.0f);
	ResetWallOffsetState(true);
	ViewModelProceduralRuntime = FFirstPersonProceduralAnimRuntime();
	RecoilLocSpringState.Reset();
	RecoilRotSpringState.Reset();
	ViewModelRecoilLoc = FVector::ZeroVector;
	ViewModelRecoilRot = FRotator::ZeroRotator;
	ViewModelMovementLoc = FVector::ZeroVector;
	ViewModelMovementRot = FRotator::ZeroRotator;
	ViewModelSwayLoc = FVector::ZeroVector;
	ViewModelSwayRot = FRotator::ZeroRotator;
	ViewModelCurrentStrafeWalkRot = FRotator::ZeroRotator;
	ViewModelStartStopLoc = FVector::ZeroVector;
	ViewModelStartStopRot = FRotator::ZeroRotator;
	TargetSwayRot = FRotator::ZeroRotator;
	ViewModelAimAlpha = 0.0f;
	ReloadAimAlpha = 0.0f;
	ViewModelJumpLandAlpha = 0.0f;
	ViewModelWalkAnimAlpha = 0.0f;
	ViewModelSprintAlpha = 0.0f;
	RifleLeftArmSprintAlpha = 0.0f;
	bRifleSprintAimPoseHandoff = false;
	bPistolSprintAimHandoffActive = false;
	bSuitPistolReloadToDownAim = false;
	bSuitPistolManualReload = false;
	bSuitPistolLevelReloadAimHandoff = false;
	SuitReloadEntry = {};
	CrouchAlpha = 0.0f;
	StrafeWalkAlpha = 0.0f;
	WalkCycleTime = 0.0f;
	StartStopTime = 0.0f;
	StartStopDirection = 0;
	bWasShouldMove = false;
	bBlockStartStopThisFrame = false;
	bWasSprintingLastFrame = false;
	CurrentWeapon = CachedShooterCharacter ? CachedShooterCharacter->GetCurrentWeapon() : nullptr;
	PreviousWeapon = CurrentWeapon;
	CurrentWeaponType = CurrentWeapon ? CurrentWeapon->GetWeaponType() : EWeaponType::Unarmed;
	CurrentProceduralValues = CurrentWeapon ? CurrentWeapon->GetFirstPersonProceduralValues() : nullptr;
	CachedPresentation = CachedShooterCharacter
		? CachedShooterCharacter->GetAppliedPresentation() : EShooterPresentation::Uninitialized;
	if (CachedShooterCharacter)
	{
		bIsAiming = CachedShooterCharacter->IsAiming();
		bIsSprinting = CachedShooterCharacter->IsSprinting();
		bIsSliding = CachedShooterCharacter->IsSliding();
		bIsReloading = CachedShooterCharacter->IsReloading();
		bIsEquipping = CachedShooterCharacter->GetActionLock() == EShooterActionLock::Equip;
		bIsDead = CachedShooterCharacter->IsDead();
		AimPitch = FRotator::NormalizeAxis(CachedShooterCharacter->GetBaseAimRotation().Pitch);
	}
	PrevAimRot = CachedShooterCharacter ? CachedShooterCharacter->GetBaseAimRotation() : FRotator::ZeroRotator;
	ViewModelWeaponPoseAlpha = CurrentWeapon ? 1.0f : 0.0f;
	bHadWeaponPose = CurrentWeapon != nullptr;
	UpdateFirstPersonProceduralValues(0.0f);
	UpdateFirstPersonProceduralRuntime(0.0f);
}

void UShooterFirstPersonAnimInstance::NativeUninitializeAnimation()
{
	bWeaponSwitchPoseActive = false;
	if (BoneTraceMesh.IsValid() && BoneTraceDelegateHandle.IsValid())
	{
		BoneTraceMesh->UnregisterOnBoneTransformsFinalizedDelegate(BoneTraceDelegateHandle);
	}
	BoneTraceDelegateHandle.Reset();
	BoneTraceMesh.Reset();
	BoneTraceFrameCount = 0;

	if (CachedShooterCharacter)
	{
		CachedShooterCharacter->OnCharacterDeath.RemoveDynamic(this, &UShooterFirstPersonAnimInstance::HandleOwnerDeath);
		CachedShooterCharacter = nullptr;
	}

	Super::NativeUninitializeAnimation();
}

void UShooterFirstPersonAnimInstance::NativeUpdateAnimation(float DeltaSeconds)
{
	Super::NativeUpdateAnimation(DeltaSeconds);

	if (!CachedShooterCharacter)
	{
		bWeaponSwitchPoseActive = false;
		APawn* OwnerPawn = TryGetPawnOwner();
		CachedShooterCharacter = Cast<AShooterCharacter>(OwnerPawn);
	}

	if (!CachedShooterCharacter)
	{
		Speed = 0.0f;
		ViewModelProceduralRuntime.MeleeAttackAlpha = 0.0f;
		ViewModelProceduralRuntime.MeleeAttackOffsetLoc = FVector::ZeroVector;
		ViewModelProceduralRuntime.MeleeAttackOffsetRot = FRotator::ZeroRotator;
		Direction = 0.0f;
		CurrentWeapon = nullptr;
		PreviousWeapon = nullptr;
		CurrentWeaponType = EWeaponType::Unarmed;
		bIsCrouching = false;
		bIsSprinting = false;
		bIsSliding = false;
		bIsGrounded = true;
		bIsInAir = false;
		bIsAiming = false;
		bIsReloading = false;
		bIsEquipping = false;
		ViewModelWeaponPoseAlpha = 0.0f;
		ViewModelWeaponEquipDetailAlpha = 0.0f;
		ViewModelSprintExitDetailAlpha = 1.0f;
		ViewModelReloadIKBlendAlpha = 0.0f;
		ViewModelSlideIKBlendAlpha = 0.0f;
		SprintExitDetailBlockTimer = 0.0f;
		bRifleSprintAimPoseHandoff = false;
		bWasSprinting = false;
		bSuitPistolManualReload = false;
		bSuitPistolLevelReloadAimHandoff = false;
		bHadWeaponPose = false;
		return;
	}

	UCharacterMovementComponent* CharacterMovement = CachedShooterCharacter->GetCharacterMovement();
	if (!CharacterMovement)
	{
		ViewModelProceduralRuntime.MeleeAttackAlpha = 0.0f;
		ViewModelProceduralRuntime.MeleeAttackOffsetLoc = FVector::ZeroVector;
		ViewModelProceduralRuntime.MeleeAttackOffsetRot = FRotator::ZeroRotator;
		bWeaponSwitchPoseActive = false;
		Speed = 0.0f;
		Direction = 0.0f;
		bIsGrounded = true;
		bIsInAir = false;
		return;
	}

	Velocity = CharacterMovement->Velocity;
	GroundSpeed = Velocity.Size2D();
	Speed = GroundSpeed;

	Direction = UKismetAnimationLibrary::CalculateDirection(
		Velocity,
		CachedShooterCharacter->GetActorRotation()
	);

	// 상태 먼저 갱신
	bIsCrouching = CachedShooterCharacter->bIsCrouched;
	const bool bPrevSprinting = bIsSprinting;
	bIsSprinting = CachedShooterCharacter->IsSprinting();
	const bool bSprintJustEnded = bPrevSprinting && !bIsSprinting;

	if (bSprintJustEnded)
	{
		bBlockStartStopThisFrame = true;
		StartStopDirection = 0;
		StartStopTime = 0.0f;
	}

	bIsSliding = CachedShooterCharacter->IsSliding();
	bIsAiming = CachedShooterCharacter->IsAiming();
	bIsReloading = CachedShooterCharacter->IsReloading();
	bIsEquipping = CachedShooterCharacter->GetActionLock() == EShooterActionLock::Equip;
	bIsDead = CachedShooterCharacter->IsDead();
	const ARangedWeaponBase* AwaitingReloadPistol = !ViewModelProceduralRuntime.bIsReloading &&
		!CachedShooterCharacter->HasAuthority() &&
		CurrentWeaponType == EWeaponType::Pistol ? Cast<ARangedWeaponBase>(CurrentWeapon) : nullptr;
	if (AwaitingReloadPistol && AwaitingReloadPistol->GetCurrentAmmo() == 0)
	{
		// 탄약은 승인 전에 복제될 수 있다. 조준 블렌드가 사라지기 전에 그립을 보관한다.
		FShooterFirstPersonAnimProxy& Proxy = GetProxyOnGameThread<FShooterFirstPersonAnimProxy>();
		if (!Proxy.HasCapturedPistolAutoReloadGrip())
		{
			Proxy.CapturePistolAutoReloadGrip(*this, true);
		}
	}
	AimPitch = FRotator::NormalizeAxis(CachedShooterCharacter->GetBaseAimRotation().Pitch);

	bIsFalling = CharacterMovement->IsFalling();
	bIsGrounded = CharacterMovement->IsMovingOnGround();
	bIsInAir = bIsFalling;

	// ── 무기 교체 감지와 포즈 알파 초기화 ────────────────────────────────
	AWeaponBase* NewWeapon = CachedShooterCharacter->GetCurrentWeapon();
	const UProceduralAnimValues* NewValues = NewWeapon ? NewWeapon->GetFirstPersonProceduralValues() : nullptr;
	if (CachedPresentation != CachedShooterCharacter->GetAppliedPresentation()
		|| (NewWeapon == CurrentWeapon && NewValues != CurrentProceduralValues))
	{
		RefreshPresentationState();
	}
	const bool bWeaponChanged = NewWeapon != CurrentWeapon;

	if (bWeaponChanged)
	{
		bWorkwearManualReload = false;
		RifleLeftArmSprintAlpha = 0.0f;
		bPistolSprintAimHandoffActive = false;
		bSuitPistolReloadToDownAim = false;
		bSuitPistolManualReload = false;
		bSuitPistolLevelReloadAimHandoff = false;
		ViewModelProceduralRuntime.MeleeAttackAlpha = 0.0f;
		if (CurrentWeaponType == EWeaponType::Melee)
		{
			ViewModelSwayLoc = FVector::ZeroVector;
			ViewModelSwayRot = FRotator::ZeroRotator;
			TargetSwayRot = FRotator::ZeroRotator;
		}
		const bool bWasFirearm = CurrentWeaponType == EWeaponType::Rifle || CurrentWeaponType == EWeaponType::Pistol;
		const bool bIsFirearm = NewWeapon &&
			(NewWeapon->GetWeaponType() == EWeaponType::Rifle || NewWeapon->GetWeaponType() == EWeaponType::Pistol);
		bWeaponSwitchPoseActive = bWasFirearm && bIsFirearm && CurrentProceduralValues &&
			NewWeapon->GetFirstPersonProceduralValues() != CurrentProceduralValues &&
			CachedShooterCharacter->IsLocallyControlled() && !bIsDead &&
			IsFirstPersonProceduralEnabled(bEnableProceduralAnimation) &&
			CVarOutlierFirstPersonWeaponSwitchBlendDuration.GetValueOnGameThread() > 0.0f;
		if (bWeaponSwitchPoseActive)
		{
			WeaponSwitchPoseStart.HipLoc = ViewModelProceduralRuntime.HipPoseLoc;
			WeaponSwitchPoseStart.HipRot = ViewModelProceduralRuntime.HipPoseRot;
			WeaponSwitchPoseStart.WeaponRootLoc = ViewModelProceduralRuntime.WeaponRootLocOffset;
			WeaponSwitchPoseStart.WeaponRootRot = ViewModelProceduralRuntime.WeaponRootRotOffset;
			WeaponSwitchPoseStart.RightHandIKLoc = ViewModelProceduralRuntime.RightHandIKLocOffset;
			WeaponSwitchPoseStart.RightHandIKRot = ViewModelProceduralRuntime.RightHandIKRotOffset;
			WeaponSwitchPoseElapsed = 0.0f;
		}
		ViewModelWeaponPoseAlpha = NewWeapon
			? FMath::Max(ViewModelWeaponPoseAlpha, FMath::Clamp(WeaponPoseEquipInitialAlpha, 0.0f, 1.0f))
			: 0.0f;
		ViewModelWeaponEquipDetailAlpha = 0.0f;
		ViewModelNonSprintProceduralAlpha = 0.0f;
		StartStopDirection = 0;
		StartStopTime = 0.0f;
	}

	CurrentWeapon = NewWeapon;
	PreviousWeapon = CurrentWeapon;
	CurrentWeaponType = CurrentWeapon
		? CurrentWeapon->GetWeaponType()
		: EWeaponType::Unarmed;
	CurrentProceduralValues = CurrentWeapon
		? CurrentWeapon->GetFirstPersonProceduralValues()
		: nullptr;

	// 파생 상태는 그 다음
	bShouldMove = GroundSpeed > 3.0f && !bIsFalling;
	bIsRunOrSprint = bIsSprinting || GroundSpeed > 300.0f;

	const bool bCanUseWeaponPose =
		CurrentWeaponType == EWeaponType::Rifle ||
		CurrentWeaponType == EWeaponType::Pistol ||
		CurrentWeaponType == EWeaponType::Melee;

	const bool bCanUseFirearmProcedural =
		CurrentWeaponType == EWeaponType::Rifle ||
		CurrentWeaponType == EWeaponType::Pistol;
	const ECombatState CombatState = CachedShooterCharacter->GetCombatState();
	const bool bCanUseMeleeDetail = CurrentWeaponType == EWeaponType::Melee &&
		!bIsDead && !bIsEquipping && !bIsSliding &&
		CombatState != ECombatState::Attack && CombatState != ECombatState::Recovery;
	const bool bCanUseSharedDetail = bCanUseFirearmProcedural || bCanUseMeleeDetail;
	const bool bWantsNonSprintDetail = !bIsSprinting && bCanUseSharedDetail;

	const bool bStartedWeaponPose = bCanUseWeaponPose && (!bHadWeaponPose || bWeaponChanged);
	const bool bStoppedSprinting = bWasSprinting && !bIsSprinting;

	if (bStartedWeaponPose)
	{
		ViewModelWeaponEquipDetailAlpha = 0.0f;
		PrevAimRot = CachedShooterCharacter->GetBaseAimRotation();
		StartStopTime = 0.0f;
		StartStopDirection = 0;
	}

	if (bStoppedSprinting)
	{
		SprintExitDetailBlockTimer = 0.0f;
		ViewModelSprintExitDetailAlpha = 1.0f;
		PrevAimRot = CachedShooterCharacter->GetBaseAimRotation();
		StartStopTime = 0.0f;
		StartStopDirection = 0;
	}

	ViewModelWeaponPoseAlpha = FMath::FInterpTo(
		ViewModelWeaponPoseAlpha,
		bCanUseWeaponPose ? 1.0f : 0.0f,
		DeltaSeconds,
		bCanUseWeaponPose ? WeaponPoseEquipInterpSpeed : WeaponPoseUnequipInterpSpeed
	);

	const float EquipDetailDelay = FMath::Clamp(WeaponEquipDetailDelayAlpha, 0.0f, 1.0f);
	const float EquipDetailAlpha = FMath::GetMappedRangeValueClamped(
		FVector2D(EquipDetailDelay, 1.0f),
		FVector2D(0.0f, 1.0f),
		ViewModelWeaponPoseAlpha
	);
	ViewModelWeaponEquipDetailAlpha = bCanUseWeaponPose ? EquipDetailAlpha : 0.0f;

	const FWeaponValues* WeaponValues = CurrentProceduralValues
		? &CurrentProceduralValues->WeaponValues
		: nullptr;

	const float SprintInSpeed = WeaponValues ? WeaponValues->SprintInterpSpeedIn : 9.0f;
	const float SprintOutSpeed = WeaponValues ? WeaponValues->SprintInterpSpeedOut : 8.0f;
	const float NonSprintInSpeed = WeaponValues ? WeaponValues->NonSprintProceduralBlendInSpeed : 10.0f;
	const float NonSprintOutSpeed = WeaponValues ? WeaponValues->NonSprintProceduralBlendOutSpeed : 12.0f;
	const float ReloadBlendInSpeed = WeaponValues ? WeaponValues->ReloadBlendInSpeed : 18.0f;
	const float ReloadBlendOutSpeed = WeaponValues ? WeaponValues->ReloadBlendOutSpeed : 8.0f;
	const float SlideBlendInSpeed = WeaponValues ? WeaponValues->SlideBlendInSpeed : 18.0f;
	const float SlideBlendOutSpeed = WeaponValues ? WeaponValues->SlideBlendOutSpeed : 8.0f;
	const float ReloadIKBlendInSpeed = WeaponValues ? WeaponValues->LeftHandReloadIKBlendInSpeed : ReloadBlendInSpeed;
	const float ReloadIKBlendOutSpeed = WeaponValues ? WeaponValues->LeftHandReloadIKBlendOutSpeed : ReloadBlendOutSpeed;
	const float SlideIKBlendInSpeed = WeaponValues ? WeaponValues->LeftHandSlideIKBlendInSpeed : SlideBlendInSpeed;
	const float SlideIKBlendOutSpeed = WeaponValues ? WeaponValues->LeftHandSlideIKBlendOutSpeed : SlideBlendOutSpeed;
	const float ActionProceduralReleaseTime = WeaponValues ? FMath::Max(WeaponValues->LeftHandActionProceduralReleaseTime, 0.0f) : 0.16f;
	const UAnimMontage* ReloadMontage = CachedShooterCharacter ? CachedShooterCharacter->GetFirstPersonReloadMontage() : nullptr;
	const bool bReloadProceduralActive =
		bIsReloading &&
		bCanUseFirearmProcedural &&
		IsMontageInProceduralActionWindow(ReloadMontage, ActionProceduralReleaseTime);
	const bool bWorkwearPistol = CurrentWeaponType == EWeaponType::Pistol &&
		CachedPresentation == EShooterPresentation::PreSuit;
	// 재장전 몽타주가 손을 놓은 뒤 Sprint 그립 타깃을 적용
	const bool bBlendSprintPoseIn = bIsSprinting && !(bWorkwearPistol && bIsReloading);
	const bool bReloadTakingOverSprint = bWorkwearPistol && ViewModelSprintAlpha > KINDA_SMALL_NUMBER;
	const FAnimMontageInstance* WorkwearReloadInstance =
		bWorkwearPistol && WeaponValues && bEnableProceduralAction &&
		(bEnableProceduralSprint || bEnableProceduralAim) &&
		bReloadProceduralActive && ReloadMontage ? GetActiveInstanceForMontage(ReloadMontage) : nullptr;
	WorkwearSprintReloadAlpha = -1.0f;
	WorkwearReloadAimAlpha = 0.0f;
	if (!WorkwearReloadInstance)
	{
		WorkwearSprintReloadMontageId = INDEX_NONE;
		if (bIsReloading && !ViewModelProceduralRuntime.bIsReloading)
		{
			bWorkwearManualReload = false;
		}
	}
	else
	{
		const int32 MontageId = WorkwearReloadInstance->GetInstanceID();
		if (WorkwearSprintReloadMontageId != MontageId)
		{
			WorkwearSprintReloadMontageId = MontageId;
			const UShooterCombatComponent* Combat = CachedShooterCharacter->FindComponentByClass<UShooterCombatComponent>();
			const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(CurrentWeapon);
			// 리슨 서버의 로컬 수동 요청도 자동 요청 ID로 등록될 수 있음. 권총 자동 장전은 잔탄이 없을 때 시작함
			bWorkwearManualReload = Combat && (!Combat->IsAutoReloadRequestActive() ||
				(CachedShooterCharacter->HasAuthority() && RangedWeapon && RangedWeapon->GetCurrentAmmo() > 0));
			WorkwearSprintReloadStartAlpha = bEnableProceduralSprint ? GetReloadAdjustedSprintAlpha(
				GetEasedAlpha(ViewModelSprintAlpha, WeaponValues->SprintAlphaEaseStrength)) : 0.0f;
			WorkwearReloadStartAimAlpha = bEnableProceduralAim && CachedShooterCharacter->WantsToAim()
				? ViewModelProceduralRuntime.AimAlpha : 0.0f;
		}
		if (WorkwearSprintReloadStartAlpha > KINDA_SMALL_NUMBER)
		{
			// 총과 왼손 그립을 같은 몽타주 진행률로 복귀시킴
			WorkwearSprintReloadAlpha = WorkwearSprintReloadStartAlpha * (1.0f -
				FMath::SmoothStep(0.0f, WorkwearPistolSprintReloadReleaseDuration, WorkwearReloadInstance->GetPosition()));
		}
	}
	// 직전 화면의 ADS와 재장전 자세에 같은 진입 시간을 사용
	const float WorkwearReloadPoseDuration = WorkwearSprintReloadAlpha >= 0.0f
		? WorkwearPistolSprintReloadPoseDuration : WorkwearPistolReloadEntryDuration;
	if (WorkwearReloadInstance && WorkwearReloadStartAimAlpha > KINDA_SMALL_NUMBER)
	{
		WorkwearReloadAimAlpha = WorkwearReloadStartAimAlpha *
			(1.0f - FMath::SmoothStep(0.0f, WorkwearReloadPoseDuration, WorkwearReloadInstance->GetPosition()));
	}
	const bool bSuitPistol = CurrentWeaponType == EWeaponType::Pistol && CachedPresentation == EShooterPresentation::Suit;
	const bool bSuitRifle = CurrentWeaponType == EWeaponType::Rifle && CachedPresentation == EShooterPresentation::Suit;
	if (bSuitPistol && bIsReloading && !ViewModelProceduralRuntime.bIsReloading)
	{
		// 클라이언트에서는 승인과 탄약 복제의 도착 순서가 다를 수 있어 요청 종류를 먼저 확인한다.
		const UShooterCombatComponent* Combat = CachedShooterCharacter->FindComponentByClass<UShooterCombatComponent>();
		const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(CurrentWeapon);
		bSuitPistolManualReload = Combat && (!Combat->IsAutoReloadRequestActive() ||
			(CachedShooterCharacter->HasAuthority() && RangedWeapon && RangedWeapon->GetCurrentAmmo() > 0));
	}
	const FAnimMontageInstance* ReloadInstance = (bSuitPistol || bSuitRifle) && bReloadProceduralActive && ReloadMontage
		? GetActiveInstanceForMontage(ReloadMontage) : nullptr;
	if (!ReloadInstance)
	{
		SuitReloadEntry = {};
	}
	else if (SuitReloadEntry.MontageInstanceId != ReloadInstance->GetInstanceID())
	{
		SuitReloadEntry = {};
		SuitReloadEntry.MontageInstanceId = ReloadInstance->GetInstanceID();
		const int32 SectionIndex = ReloadMontage->GetSectionIndex(Montage_GetCurrentSection(ReloadMontage));
		if (SectionIndex != INDEX_NONE)
		{
			float SectionEnd = 0.0f;
			ReloadMontage->GetSectionStartAndEndTime(SectionIndex, SuitReloadEntry.SectionStart, SectionEnd);
		}
		SuitReloadEntry.StartPose = ViewModelReloadPoseAlpha;
		SuitReloadEntry.StartIK = ViewModelReloadIKBlendAlpha;
		SuitReloadEntry.StartSprint = ViewModelSprintAlpha;
		SuitReloadEntry.StartAppliedSprint = ViewModelProceduralRuntime.SprintAlpha;
		if (bSuitPistol && bEnableProceduralAim &&
			GetProxyOnGameThread<FShooterFirstPersonAnimProxy>().HasCapturedPistolAutoReloadGrip())
		{
			const UShooterCombatComponent* Combat = CachedShooterCharacter->FindComponentByClass<UShooterCombatComponent>();
			if (Combat && Combat->IsAutoReloadRequestActive())
			{
				SuitReloadEntry.StartAutoAim = ViewModelProceduralRuntime.AimAlpha;
			}
		}
		// 정지와 Sprint 모두 재장전 몽타주의 시작 시점에서 그립 인계를 결정
		SuitReloadEntry.bActive = bSuitRifle &&
			(SuitReloadEntry.StartAppliedSprint > 0.1f || (!bShouldMove && !bIsSprinting));
	}
	if (ReloadInstance)
	{
		SuitReloadEntry.Elapsed = FMath::Max(0.0f, ReloadInstance->GetPosition() - SuitReloadEntry.SectionStart);
		SuitReloadEntry.bActive = bSuitPistol
			? SuitReloadEntry.Elapsed <= SuitPistolReloadEntryDuration ||
				ViewModelReloadPoseAlpha < 1.0f - KINDA_SMALL_NUMBER
			: SuitReloadEntry.bActive &&
				(SuitReloadEntry.Elapsed <= RifleReloadEntryDuration ||
					ViewModelReloadPoseAlpha < 1.0f - KINDA_SMALL_NUMBER);
	}
	// 몽타주 경과 시간을 읽을 수 없는 재장전과 다른 무기에는 기존 블렌드를 사용
	const float AppliedReloadBlendInSpeed =
		CurrentWeaponType == EWeaponType::Pistol && CachedPresentation == EShooterPresentation::Suit
		? FMath::Lerp(ReloadBlendInSpeed, SuitPistolSprintReloadSpeed, ViewModelProceduralRuntime.SprintAlpha)
		: ReloadBlendInSpeed;
	
	// ── 액션 알파 (스프린트/재장전/슬라이드 + 각 IK 블렌드) ─────────────
	ViewModelSprintAlpha = FMath::FInterpTo(
		ViewModelSprintAlpha,
		bBlendSprintPoseIn ? 1.0f : 0.0f,
		DeltaSeconds,
		bBlendSprintPoseIn ? SprintInSpeed : SprintOutSpeed
	);

	if (SuitReloadEntry.bActive && bSuitRifle)
	{
		// 프레임 간격과 관계없이 같은 몽타주 시간으로 재장전 자세와 그립 해제를 계산
		const float Progress = FMath::SmoothStep(0.0f, RifleReloadEntryDuration, SuitReloadEntry.Elapsed);
		ViewModelReloadPoseAlpha = FMath::Lerp(SuitReloadEntry.StartPose, 1.0f, Progress);
		ViewModelReloadIKBlendAlpha = FMath::Lerp(SuitReloadEntry.StartIK, 1.0f, Progress);
	}
	else if (bSuitPistol && ReloadInstance && !bSuitPistolManualReload &&
		CachedShooterCharacter->IsAimInputHeld() &&
		(SuitReloadEntry.StartAutoAim > KINDA_SMALL_NUMBER ||
			GetProxyOnGameThread<FShooterFirstPersonAnimProxy>().CanUsePistolAutoReloadGrip(ReloadInstance->GetInstanceID())))
	{
		// 정지 ADS 자동 재장전은 총의 자세와 왼손의 그립을 같은 시간에 넘긴다.
		const float Progress = FMath::SmoothStep(0.0f, WorkwearPistolReloadEntryDuration, SuitReloadEntry.Elapsed);
		ViewModelReloadPoseAlpha = FMath::Lerp(SuitReloadEntry.StartPose, 1.0f, Progress);
		ViewModelReloadIKBlendAlpha = FMath::Lerp(SuitReloadEntry.StartIK, 1.0f, Progress);
	}
	else if (SuitReloadEntry.bActive)
	{
		const float Time = FMath::Min(SuitReloadEntry.Elapsed, SuitPistolReloadEntryDuration);
		const float FullSpeed = FMath::Max(ReloadBlendInSpeed, KINDA_SMALL_NUMBER);
		const float InitialSpeed = FMath::Lerp(FullSpeed, SuitPistolSprintReloadSpeed, SuitReloadEntry.StartAppliedSprint);
		const float PoseAtEnd = GetSuitPistolReloadPoseProgress(SuitPistolReloadEntryDuration, InitialSpeed, FullSpeed);
		const float PoseProgress = GetSuitPistolReloadPoseProgress(Time, InitialSpeed, FullSpeed) / PoseAtEnd;
		const float IKSpeed = FMath::Max(ReloadIKBlendInSpeed, KINDA_SMALL_NUMBER);
		// 재장전 자세가 손목에 적용되기 시작할 때 Sprint 그립 가중치를 더 유지
		constexpr float MaxSprintGripHold = 0.14f;
		constexpr float SprintGripHoldPeakSeconds = 0.045f;
		constexpr float SprintGripHoldEndSeconds = 0.15f;
		const float GripHoldFadeIn = FMath::SmoothStep(0.0f, SprintGripHoldPeakSeconds, Time);
		const float GripHoldFadeOut = 1.0f - FMath::SmoothStep(SprintGripHoldPeakSeconds, SprintGripHoldEndSeconds, Time);
		const float SprintGripHold = MaxSprintGripHold * SuitReloadEntry.StartAppliedSprint * GripHoldFadeIn * GripHoldFadeOut;
		const float IKProgress = (1.0f - SprintGripHold) * PoseProgress * (1.0f - FMath::Exp(-IKSpeed * Time)) /
			(1.0f - FMath::Exp(-IKSpeed * SuitPistolReloadEntryDuration));
		ViewModelReloadPoseAlpha = FMath::Lerp(SuitReloadEntry.StartPose, 1.0f, PoseProgress);
		ViewModelReloadIKBlendAlpha = FMath::Lerp(SuitReloadEntry.StartIK, 1.0f, IKProgress);
	}
	else
	{
		const float PreviousReloadPoseAlpha = ViewModelReloadPoseAlpha;
		ViewModelReloadPoseAlpha = FMath::FInterpTo(
			ViewModelReloadPoseAlpha,
			bReloadProceduralActive ? 1.0f : 0.0f,
			DeltaSeconds,
			bReloadProceduralActive && !bReloadTakingOverSprint ? AppliedReloadBlendInSpeed : ReloadBlendOutSpeed
		);

		if (bWorkwearPistol && bReloadProceduralActive && ReloadMontage)
		{
			// 재장전 초반에 절차적 자세가 몽타주보다 앞서지 않도록 제한
			const float EntryAlpha = FMath::SmoothStep(0.0f, WorkwearReloadPoseDuration, Montage_GetPosition(ReloadMontage));
			ViewModelReloadPoseAlpha = FMath::Min(ViewModelReloadPoseAlpha,
				FMath::Max(PreviousReloadPoseAlpha, EntryAlpha));
		}

		const bool bSuitPistolRecoveringAimGrip = WeaponValues && bSuitPistol && bIsAiming && !bIsReloading &&
			!bShouldMove && !bIsSprinting && !bIsEquipping && !bIsSliding && !bIsFalling && !bIsDead &&
			bEnableProceduralAim && bEnableProceduralLeftHandIK && bEnableProceduralAction &&
			ViewModelSprintAlpha <= KINDA_SMALL_NUMBER && !bSuitPistolReloadToDownAim;
		// 정지 조준 복귀에서 ADS 진행에 맞춰 남은 재장전 IK를 그립에 넘김
		const float AimGripRecoverySpeed = bSuitPistolRecoveringAimGrip
			? FMath::Max(WeaponValues->AimInterpSpeedIn, 0.0f) * ViewModelAimAlpha : 0.0f;
		ViewModelReloadIKBlendAlpha = FMath::FInterpTo(
			ViewModelReloadIKBlendAlpha,
			ViewModelReloadPoseAlpha,
			DeltaSeconds,
			ViewModelReloadPoseAlpha > ViewModelReloadIKBlendAlpha
				? ReloadIKBlendInSpeed : ReloadIKBlendOutSpeed + AimGripRecoverySpeed
		);
	}

	ViewModelSlidePoseAlpha = FMath::FInterpTo(
		ViewModelSlidePoseAlpha,
		(bIsSliding && bCanUseFirearmProcedural) ? 1.0f : 0.0f,
		DeltaSeconds,
		bIsSliding ? SlideBlendInSpeed : SlideBlendOutSpeed
	);

	ViewModelSlideIKBlendAlpha = FMath::FInterpTo(
		ViewModelSlideIKBlendAlpha,
		(bIsSliding && bCanUseFirearmProcedural) ? 1.0f : 0.0f,
		DeltaSeconds,
		bIsSliding ? SlideIKBlendInSpeed : SlideIKBlendOutSpeed
	);

	if (SprintExitDetailBlockTimer > 0.0f)
	{
		SprintExitDetailBlockTimer = FMath::Max(SprintExitDetailBlockTimer - DeltaSeconds, 0.0f);
		ViewModelSprintExitDetailAlpha = 0.0f;
	}
	else
	{
		ViewModelSprintExitDetailAlpha = FMath::FInterpTo(
			ViewModelSprintExitDetailAlpha,
			bWantsNonSprintDetail ? 1.0f : 0.0f,
			DeltaSeconds,
			SprintExitDetailBlendSpeed
		);
	}

	ViewModelNonSprintProceduralAlpha = FMath::FInterpTo(
		ViewModelNonSprintProceduralAlpha,
		bWantsNonSprintDetail ? 1.0f : 0.0f,
		DeltaSeconds,
		(bIsSprinting || (CurrentWeaponType == EWeaponType::Melee && !bCanUseMeleeDetail))
			? NonSprintOutSpeed : NonSprintInSpeed
	);

	if (CachedShooterCharacter->IsLocallyControlled() && (OutlierFirstPickup::GetMode() & 2) != 0 && CurrentWeapon)
	{
		ViewModelWeaponPoseAlpha = 1.0f;
		ViewModelWeaponEquipDetailAlpha = 1.0f;
		ViewModelNonSprintProceduralAlpha = bWantsNonSprintDetail ? 1.0f : 0.0f;
	}
	const bool bNonSprintProceduralReady =
		ViewModelNonSprintProceduralAlpha > 0.95f &&
		ViewModelSprintExitDetailAlpha > 0.95f &&
		ViewModelWeaponEquipDetailAlpha > 0.95f;

	// ── 조준 알파 (벽 근접 시 ADS 해제 반영) ─────────────────────────────
	const FWeaponValues* WeaponValuesForAim = CurrentProceduralValues ? &CurrentProceduralValues->WeaponValues : nullptr;
	const float AimInterpSpeedIn = WeaponValuesForAim ? FMath::Max(WeaponValuesForAim->AimInterpSpeedIn, 0.0f) : 12.0f;
	const float AimInterpSpeedOut = WeaponValuesForAim ? FMath::Max(WeaponValuesForAim->AimInterpSpeedOut, 0.0f) : 12.0f;
	const float WallAimBreakAlpha = ResolveWallAimBreakAlpha(WeaponValuesForAim);
	const bool bWantsAim = bIsAiming;
	const bool bWantsReloadAim = bIsAiming && bIsReloading;
	const float TargetAimAlpha = bWantsAim ? (1.0f - WallAimBreakAlpha) : 0.0f;
	const float TargetReloadAimAlpha = bWantsReloadAim ? (1.0f - WallAimBreakAlpha) : 0.0f;
	const bool bAimBreakingFromWall = WallAimBreakAlpha > KINDA_SMALL_NUMBER;

	ViewModelAimAlpha = CachedShooterCharacter && bCanUseFirearmProcedural
		&& IsFirstPersonProceduralEnabled(bEnableProceduralAnimation) && bEnableProceduralWallOffset
		? CachedShooterCharacter->GetWeaponWallAvoidanceState().AimAlpha
		: FMath::FInterpTo(
		ViewModelAimAlpha,
		TargetAimAlpha,
		DeltaSeconds,
		(bWantsAim && !bAimBreakingFromWall) ? AimInterpSpeedIn : AimInterpSpeedOut
	);

	ReloadAimAlpha = FMath::FInterpTo(
		ReloadAimAlpha,
		TargetReloadAimAlpha,
		DeltaSeconds,
		(bWantsReloadAim && !bAimBreakingFromWall) ? AimInterpSpeedIn : AimInterpSpeedOut
	);

	// ── 이동 관련 알파 (걷기/앉기/스트레이프/낙하) ───────────────────────
	const bool bWantsWalkAnim =
		bCanUseSharedDetail &&
		bShouldMove &&
		!bIsSliding &&
		((bIsSprinting && bCanUseFirearmProcedural) || (!bIsSprinting && bNonSprintProceduralReady));

	ViewModelWalkAnimAlpha = FMath::FInterpTo(
		ViewModelWalkAnimAlpha,
		bWantsWalkAnim ? 1.0f : 0.0f,
		DeltaSeconds,
		8.0f
	);

	CrouchAlpha = FMath::FInterpTo(
		CrouchAlpha,
		bIsCrouching ? 1.0f : 0.0f,
		DeltaSeconds,
		16.0f
	);

	const float StrafeSign = FMath::Clamp(Direction / 90.0f, -1.0f, 1.0f);
	const bool bWantsStrafeWalk =
		bCanUseFirearmProcedural &&
		bShouldMove &&
		!bIsSprinting &&
		!bIsSliding &&
		bNonSprintProceduralReady && 
		FMath::Abs(Direction) >= 30.0f &&
		FMath::Abs(Direction) <= 135.0f;
	StrafeWalkAlpha = FMath::FInterpTo(
		StrafeWalkAlpha,
		bWantsStrafeWalk ? 1.0f : 0.0f,
		DeltaSeconds,
		8.0f
	);

	ViewModelJumpLandAlpha = FMath::FInterpTo(
		ViewModelJumpLandAlpha,
		bIsFalling ? 1.0f : 0.0f,
		DeltaSeconds,
		bIsFalling ? 8.0f : 12.0f
	);

	// ── 무기 데이터 기반 디테일 (아이들 호흡/린/손가락/가감속 모션) ──────
	if (CurrentProceduralValues)
	{
		const bool bCanPlayIdleDetail =
			bCanUseFirearmProcedural &&
			!bShouldMove &&
			!bIsSprinting &&
			!bIsSliding &&
			!bIsReloading &&
			!bIsFalling &&
			ViewModelWeaponPoseAlpha > 0.5f;
		const float TargetIdleIntensity = bCanPlayIdleDetail
			? (bIsAiming ? WeaponValues->IdleAimIntensity : WeaponValues->IdleHipIntensity)
			: 0.0f;
		ViewModelIdleIntensity = FMath::FInterpTo(
			ViewModelIdleIntensity,
			TargetIdleIntensity,
			DeltaSeconds,
			WeaponValues->IdleIntensityInterpSpeed
		);

		const float AimLeanBlockAlpha = FMath::Clamp(ViewModelAimAlpha, 0.0f, 1.0f);
		const float LeanYaw = CachedShooterCharacter
			? CachedShooterCharacter->GetPresentedLeanAlpha() * CachedShooterCharacter->GetFirstPersonLeanWeaponYawDegrees() * (1.0f - AimLeanBlockAlpha)
			: 0.0f;
		const float LeanInterpSpeed = CachedShooterCharacter
			? CachedShooterCharacter->GetFirstPersonLeanWeaponInterpSpeed()
			: 8.0f;
		ViewModelLeanRot = FMath::RInterpTo(
			ViewModelLeanRot,
			FRotator(0.0f, LeanYaw, 0.0f),
			DeltaSeconds,
			LeanInterpSpeed
		);
		ViewModelLeanAlpha = 1.0f;
		bIsLean = FMath::Abs(LeanYaw) > KINDA_SMALL_NUMBER;

		UpdateFingerMovement(DeltaSeconds, *WeaponValues, bCanPlayIdleDetail);

		ViewModelCurrentStrafeWalkRot = FMath::RInterpTo(
			ViewModelCurrentStrafeWalkRot,
			WeaponValues->StrafeWalkRot * StrafeSign * StrafeWalkAlpha,
			DeltaSeconds,
			8.0f
		);

		StartStopDuration = FMath::Max(WeaponValues->StartStopDuration, KINDA_SMALL_NUMBER);
		const bool bCanPlayStartStop =
			bCanUseFirearmProcedural &&
			!bIsSprinting &&
			bNonSprintProceduralReady &&
			!bBlockStartStopThisFrame;

		if (bCanPlayStartStop)
		{
			if (bShouldMove != bWasShouldMove)
			{
				StartStopTime = 0.0f;
				StartStopDirection = bShouldMove ? 1 : -1;
			}

			if (StartStopDirection != 0)
			{
				StartStopTime += DeltaSeconds;
				const float NormalizedTime = FMath::Clamp(StartStopTime / StartStopDuration, 0.0f, 1.0f);
				const float Pulse = FMath::Sin(NormalizedTime * PI);

				ViewModelStartStopLoc = StartStopDirection > 0
					? WeaponValues->StartMoveLoc * Pulse
					: WeaponValues->StopMoveLoc * Pulse;
				ViewModelStartStopRot = StartStopDirection > 0
					? WeaponValues->StartMoveRot * Pulse
					: WeaponValues->StopMoveRot * Pulse;

				if (NormalizedTime >= 1.0f)
				{
					StartStopDirection = 0;
					ViewModelStartStopLoc = FVector::ZeroVector;
					ViewModelStartStopRot = FRotator::ZeroRotator;
				}
			}
		}
		else
		{
			StartStopTime = 0.0f;
			StartStopDirection = 0;
			ViewModelStartStopLoc = FMath::VInterpTo(
				ViewModelStartStopLoc,
				FVector::ZeroVector,
				DeltaSeconds,
				StartStopDisableBlendSpeed
			);
			ViewModelStartStopRot = FMath::RInterpTo(
				ViewModelStartStopRot,
				FRotator::ZeroRotator,
				DeltaSeconds,
				StartStopDisableBlendSpeed
			);
		}

		bWasShouldMove = bShouldMove;
	}
	else
	{
		ViewModelIdleIntensity = FMath::FInterpTo(ViewModelIdleIntensity, 0.0f, DeltaSeconds, 8.0f);
		ViewModelLeanRot = FMath::RInterpTo(ViewModelLeanRot, FRotator::ZeroRotator, DeltaSeconds, 12.0f);
		ViewModelLeanAlpha = 1.0f;
		bIsLean = false;
		bFingerMovementPulseActive = false;
		FingerMovementPulseTime = 0.0f;
		FingerMovementCooldownTime = 0.0f;
		FingerMovementAlpha = 0.0f;
		ViewModelCurrentStrafeWalkRot = FMath::RInterpTo(ViewModelCurrentStrafeWalkRot, FRotator::ZeroRotator, DeltaSeconds, 8.0f);
		ViewModelStartStopLoc = FVector::ZeroVector;
		ViewModelStartStopRot = FRotator::ZeroRotator;
		StartStopDirection = 0;
		bWasShouldMove = bShouldMove;
	}

	if (IsFirstPersonProceduralEnabled(bEnableProceduralAnimation) && bEnableProceduralWallOffset)
	{
		UpdateWallOffset(DeltaSeconds, WeaponValues);
	}
	else
	{
		ResetWallOffsetState(false);
	}
	UpdateFirstPersonProceduralValues(DeltaSeconds);

	if (IsFirstPersonProceduralEnabled(bEnableProceduralAnimation) && bEnableProceduralRecoil)
	{
		UpdateViewModelRecoil(DeltaSeconds);
	}
	else
	{
		ViewModelRecoilLoc = FVector::ZeroVector;
		ViewModelRecoilRot = FRotator::ZeroRotator;
		ViewModelFireIKAlpha = 0.0f;
		RecoilLocSpringState = FVectorSpringState();
		RecoilRotSpringState = FVectorSpringState();
	}
	UpdateFirstPersonProceduralRuntime(DeltaSeconds);
	BlendWeaponSwitchProceduralPose(DeltaSeconds);
	if (CachedShooterCharacter->IsLocallyControlled() &&
		IsFirstPersonProceduralEnabled(bEnableProceduralAnimation))
	{
		ViewModelProceduralRuntime.WeaponSwitchLowerAlpha =
			CachedShooterCharacter->GetFirstPersonSwitchLowerAlpha();
		ViewModelProceduralRuntime.WeaponSwitchLowerLoc = FVector(
			0.0f, 0.0f, -CachedShooterCharacter->GetFirstPersonSwitchLowerDistance());
	}
	UpdateFirstPersonDiagnostics(DeltaSeconds, bWeaponChanged);
	if (OutlierFirstPickup::GetMode() != 0 && CachedShooterCharacter->IsLocallyControlled())
	{
		if (bWeaponChanged)
		{
			FirstPickupDiagnosticFrames = 120;
		}
		if (FirstPickupDiagnosticFrames > 0)
		{
			--FirstPickupDiagnosticFrames;
			const USkeletalMeshComponent* Mesh = CurrentWeapon ? CurrentWeapon->GetFirstPersonWeaponMesh() : nullptr;
			const USkeletalMeshComponent* Arms = GetOwningComponent();
			UE_LOG(LogTemp, Log, TEXT("[FPFirstPickup][Sample] Frame=%llu Wall=%.6f DtMs=%.3f Mode=%d Weapon=%s Anim=%s Lower=%.4f Pose=%.4f Detail=%.4f Grip=%.4f GripOffset=%s PSOPending=%d Proxy=%d Rendered=%d Hidden=%d ArmsPSOPending=%d ArmsProxy=%d"),
				GFrameCounter, FPlatformTime::Seconds(), DeltaSeconds * 1000.0f, OutlierFirstPickup::GetMode(),
				*GetNameSafe(CurrentWeapon), *GetNameSafe(this), CachedShooterCharacter->GetFirstPersonSwitchLowerAlpha(),
				ViewModelWeaponPoseAlpha, ViewModelNonSprintProceduralAlpha, ViewModelProceduralRuntime.LeftHandIKAlpha,
				*ViewModelLeftHandGripOffsetLoc.ToCompactString(), Mesh && Mesh->IsPSOPrecaching(),
				Mesh && Mesh->GetSceneProxy() != nullptr, Mesh && Mesh->WasRecentlyRendered(0.1f), Mesh && Mesh->bHiddenInGame,
				Arms && Arms->IsPSOPrecaching(), Arms && Arms->GetSceneProxy() != nullptr);
		}
	}
	else
	{
		FirstPickupDiagnosticFrames = 0;
	}

	bWasSprinting = bIsSprinting;
	bHadWeaponPose = bCanUseWeaponPose;
	bBlockStartStopThisFrame = false;
}

void UShooterFirstPersonAnimInstance::BlendWeaponSwitchProceduralPose(float DeltaSeconds)
{
	if (!bWeaponSwitchPoseActive)
	{
		return;
	}

	const float Duration = CVarOutlierFirstPersonWeaponSwitchBlendDuration.GetValueOnGameThread();
	if (Duration <= KINDA_SMALL_NUMBER || !CurrentProceduralValues || bIsDead ||
		!IsFirstPersonProceduralEnabled(bEnableProceduralAnimation))
	{
		bWeaponSwitchPoseActive = false;
		return;
	}

	const float LinearAlpha = FMath::Clamp(WeaponSwitchPoseElapsed / Duration, 0.0f, 1.0f);
	if (LinearAlpha >= 1.0f)
	{
		bWeaponSwitchPoseActive = false;
		return;
	}
	const float Alpha = LinearAlpha * LinearAlpha * (3.0f - 2.0f * LinearAlpha);
	auto BlendRotation = [Alpha](const FRotator& From, const FRotator& To)
	{
		return FQuat::Slerp(From.Quaternion(), To.Quaternion(), Alpha).Rotator();
	};

	ViewModelProceduralRuntime.HipPoseLoc = FMath::Lerp(
		WeaponSwitchPoseStart.HipLoc, ViewModelProceduralRuntime.HipPoseLoc, Alpha);
	ViewModelProceduralRuntime.HipPoseRot = BlendRotation(
		WeaponSwitchPoseStart.HipRot, ViewModelProceduralRuntime.HipPoseRot);
	ViewModelProceduralRuntime.WeaponRootLocOffset = FMath::Lerp(
		WeaponSwitchPoseStart.WeaponRootLoc, ViewModelProceduralRuntime.WeaponRootLocOffset, Alpha);
	ViewModelProceduralRuntime.WeaponRootRotOffset = BlendRotation(
		WeaponSwitchPoseStart.WeaponRootRot, ViewModelProceduralRuntime.WeaponRootRotOffset);
	ViewModelProceduralRuntime.RightHandIKLocOffset = FMath::Lerp(
		WeaponSwitchPoseStart.RightHandIKLoc, ViewModelProceduralRuntime.RightHandIKLocOffset, Alpha);
	ViewModelProceduralRuntime.RightHandIKRotOffset = BlendRotation(
		WeaponSwitchPoseStart.RightHandIKRot, ViewModelProceduralRuntime.RightHandIKRotOffset);
	WeaponSwitchPoseElapsed += FMath::Max(DeltaSeconds, 0.0f);
}

void UShooterFirstPersonAnimInstance::UpdateFirstPersonDiagnostics(float DeltaSeconds, bool bWeaponChanged)
{
	if (CVarOutlierFirstPersonAnimDiagnostics.GetValueOnGameThread() == 0)
	{
		FirstPersonDiagnosticLogTimeRemaining = 0.0f;
		return;
	}

	FirstPersonDiagnosticLogTimeRemaining -= DeltaSeconds;
	if (!bWeaponChanged && FirstPersonDiagnosticLogTimeRemaining > 0.0f)
	{
		return;
	}

	LogFirstPersonDiagnostics(bWeaponChanged ? TEXT("WeaponChanged") : TEXT("Periodic"));
	FirstPersonDiagnosticLogTimeRemaining = 1.0f;
}

void UShooterFirstPersonAnimInstance::LogFirstPersonDiagnostics(const TCHAR* Reason) const
{
	USkeletalMeshComponent* FirstPersonMesh = GetOwningComponent();
	const USkeletalMesh* FirstPersonMeshAsset = FirstPersonMesh ? FirstPersonMesh->GetSkeletalMeshAsset() : nullptr;
	const USceneComponent* ViewModelRoot = CachedShooterCharacter ? CachedShooterCharacter->GetFirstPersonViewModelRoot() : nullptr;
	const UCameraComponent* Camera = CachedShooterCharacter ? CachedShooterCharacter->GetFirstPersonCameraComponent() : nullptr;
	const USkeletalMeshComponent* WeaponMesh = CurrentWeapon ? CurrentWeapon->GetFirstPersonWeaponMesh() : nullptr;
	const USkeletalMesh* WeaponMeshAsset = WeaponMesh ? WeaponMesh->GetSkeletalMeshAsset() : nullptr;

	UE_LOG(
		LogOutlier,
		Log,
		TEXT("%s [FPAnimDiag][%s] Owner=%s Local=%d Anim=%s Weapon=%s Type=%d ProceduralData=%s AimPitch=%.2f State(Aim=%d Sprint=%d Reload=%d Equip=%d Slide=%d)"),
		CachedShooterCharacter ? OutlierNet::GetNetPrefix(CachedShooterCharacter) : TEXT("[NoOwner]"),
		Reason,
		*GetNameSafe(CachedShooterCharacter),
		CachedShooterCharacter && CachedShooterCharacter->IsLocallyControlled() ? 1 : 0,
		*GetNameSafe(this),
		*GetNameSafe(CurrentWeapon),
		static_cast<int32>(CurrentWeaponType),
		*GetNameSafe(CurrentProceduralValues),
		AimPitch,
		bIsAiming ? 1 : 0,
		bIsSprinting ? 1 : 0,
		bIsReloading ? 1 : 0,
		bIsEquipping ? 1 : 0,
		bIsSliding ? 1 : 0);

	UE_LOG(
		LogOutlier,
		Log,
		TEXT("%s [FPAnimDiag][Hierarchy] Camera=%s RelLoc=%s WorldLoc=%s ViewRoot=%s Parent=%s RelLoc=%s RelRot=%s WorldLoc=%s"),
		CachedShooterCharacter ? OutlierNet::GetNetPrefix(CachedShooterCharacter) : TEXT("[NoOwner]"),
		*GetNameSafe(Camera),
		Camera ? *Camera->GetRelativeLocation().ToCompactString() : TEXT("None"),
		Camera ? *Camera->GetComponentLocation().ToCompactString() : TEXT("None"),
		*GetNameSafe(ViewModelRoot),
		ViewModelRoot ? *GetNameSafe(ViewModelRoot->GetAttachParent()) : TEXT("None"),
		ViewModelRoot ? *ViewModelRoot->GetRelativeLocation().ToCompactString() : TEXT("None"),
		ViewModelRoot ? *ViewModelRoot->GetRelativeRotation().ToCompactString() : TEXT("None"),
		ViewModelRoot ? *ViewModelRoot->GetComponentLocation().ToCompactString() : TEXT("None"));

	UE_LOG(
		LogOutlier,
		Log,
		TEXT("%s [FPAnimDiag][Mesh] Component=%s Parent=%s Asset=%s Skeleton=%s AnimClass=%s RelLoc=%s RelRot=%s RelScale=%s WorldLoc=%s"),
		CachedShooterCharacter ? OutlierNet::GetNetPrefix(CachedShooterCharacter) : TEXT("[NoOwner]"),
		*GetNameSafe(FirstPersonMesh),
		FirstPersonMesh ? *GetNameSafe(FirstPersonMesh->GetAttachParent()) : TEXT("None"),
		*GetNameSafe(FirstPersonMeshAsset),
		FirstPersonMeshAsset ? *GetNameSafe(FirstPersonMeshAsset->GetSkeleton()) : TEXT("None"),
		FirstPersonMesh ? *GetNameSafe(FirstPersonMesh->GetAnimClass()) : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeLocation().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeRotation().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetRelativeScale3D().ToCompactString() : TEXT("None"),
		FirstPersonMesh ? *FirstPersonMesh->GetComponentLocation().ToCompactString() : TEXT("None"));

	UE_LOG(
		LogOutlier,
		Log,
		TEXT("%s [FPAnimDiag][WeaponMesh] Component=%s Parent=%s Socket=%s Asset=%s Skeleton=%s RelLoc=%s RelRot=%s RelScale=%s WorldLoc=%s"),
		CachedShooterCharacter ? OutlierNet::GetNetPrefix(CachedShooterCharacter) : TEXT("[NoOwner]"),
		*GetNameSafe(WeaponMesh),
		WeaponMesh ? *GetNameSafe(WeaponMesh->GetAttachParent()) : TEXT("None"),
		WeaponMesh ? *WeaponMesh->GetAttachSocketName().ToString() : TEXT("None"),
		*GetNameSafe(WeaponMeshAsset),
		WeaponMeshAsset ? *GetNameSafe(WeaponMeshAsset->GetSkeleton()) : TEXT("None"),
		WeaponMesh ? *WeaponMesh->GetRelativeLocation().ToCompactString() : TEXT("None"),
		WeaponMesh ? *WeaponMesh->GetRelativeRotation().ToCompactString() : TEXT("None"),
		WeaponMesh ? *WeaponMesh->GetRelativeScale3D().ToCompactString() : TEXT("None"),
		WeaponMesh ? *WeaponMesh->GetComponentLocation().ToCompactString() : TEXT("None"));

	UE_LOG(
		LogOutlier,
		Log,
		TEXT("%s [FPAnimDiag][Runtime] HipLoc=%s AimLoc=%s AimAlpha=%.3f WeaponRootLoc=%s WeaponAlpha=%.3f RightIKLoc=%s LeftIKLoc=%s LeftIKAlpha=%.3f MoveLoc=%s RecoilLoc=%s WallLoc=%s WallAlpha=%.3f"),
		CachedShooterCharacter ? OutlierNet::GetNetPrefix(CachedShooterCharacter) : TEXT("[NoOwner]"),
		*ViewModelProceduralRuntime.HipPoseLoc.ToCompactString(),
		*ViewModelProceduralRuntime.AimPoseLoc.ToCompactString(),
		ViewModelProceduralRuntime.AimAlpha,
		*ViewModelProceduralRuntime.WeaponRootLocOffset.ToCompactString(),
		ViewModelProceduralRuntime.WeaponPoseAlpha,
		*ViewModelProceduralRuntime.RightHandIKLocOffset.ToCompactString(),
		*ViewModelProceduralRuntime.LeftHandIKLoc.ToCompactString(),
		ViewModelProceduralRuntime.LeftHandIKAlpha,
		*ViewModelProceduralRuntime.MovementLoc.ToCompactString(),
		*ViewModelProceduralRuntime.RecoilLoc.ToCompactString(),
		*ViewModelProceduralRuntime.WallOffsetLoc.ToCompactString(),
		ViewModelProceduralRuntime.WallOffsetAlpha);
}

void UShooterFirstPersonAnimInstance::TraceFinalizedFirstPersonBones()
{
	const int32 TraceMode = CVarOutlierFirstPersonBoneTrace.GetValueOnGameThread();
	const int32 DAAxisMode = CVarOutlierFirstPersonDAAxis.GetValueOnGameThread();
	const bool bDrawSightMuzzleAxes = CVarOutlierFirstPersonSightMuzzleAxes.GetValueOnGameThread() != 0;
	const bool bDrawBoneAxes = CVarOutlierFirstPersonBoneAxes.GetValueOnGameThread() != 0;
	const float AxisSize = FMath::Clamp(CVarOutlierFirstPersonAxisSize.GetValueOnGameThread(), 4.0f, 200.0f);
	if (TraceMode == 0)
	{
		BoneTraceFrameCount = 0;
	}
	if ((TraceMode == 0 && DAAxisMode == 0 && !bDrawSightMuzzleAxes) ||
		!CachedShooterCharacter || !CachedShooterCharacter->IsLocallyControlled() || !CurrentWeapon)
	{
		return;
	}
	const bool bTraceEquip = (TraceMode & 1) != 0 &&
		(bIsEquipping || CachedShooterCharacter->GetFirstPersonSwitchLowerAlpha() > 0.005f);
	const bool bTraceReload = (TraceMode & 2) != 0 &&
		(bIsReloading || ViewModelProceduralRuntime.ReloadPoseAlpha > 0.005f || ViewModelProceduralRuntime.LeftHandReloadIKAlpha > 0.005f);
	const bool bLogFrame = (bTraceEquip || bTraceReload) && BoneTraceFrameCount < 600;
	if (!bLogFrame && DAAxisMode == 0 && !bDrawSightMuzzleAxes)
	{
		return;
	}

	USkeletalMeshComponent* ArmsMesh = GetOwningComponent();
	USkeletalMeshComponent* WeaponMesh = CurrentWeapon->GetFirstPersonWeaponMesh();
	if (!ArmsMesh || !WeaponMesh)
	{
		return;
	}
	if (bDrawSightMuzzleAxes)
	{
		if (const ARangedWeaponBase* RangedWeapon = Cast<ARangedWeaponBase>(CurrentWeapon))
		{
			if (const UWorld* World = GetWorld())
			{
				const FName MuzzleSocketName = RangedWeapon->GetMuzzleSocketName();
				const FName OpticAimPointName(TEXT("OpticAimPoint"));
				const UStaticMeshComponent* SightMesh = RangedWeapon->GetFirstSightMesh();
				const bool bHasMuzzle = WeaponMesh->DoesSocketExist(MuzzleSocketName);
				const bool bHasOpticPoint = SightMesh && SightMesh->DoesSocketExist(OpticAimPointName);
				const FTransform SightWorld = bHasOpticPoint
					? SightMesh->GetSocketTransform(OpticAimPointName, RTS_World)
					: SightMesh ? SightMesh->GetComponentTransform() : FTransform::Identity;
				const FTransform MuzzleWorld = bHasMuzzle
					? WeaponMesh->GetSocketTransform(MuzzleSocketName, RTS_World) : FTransform::Identity;
				const float DirectionLength = FMath::Clamp(
					CVarOutlierFirstPersonSightMuzzleRayLength.GetValueOnGameThread(), 4.0f, 200.0f);
				const float LineThickness = FMath::Clamp(
					CVarOutlierFirstPersonSightMuzzleThickness.GetValueOnGameThread(), 0.0f, 5.0f);
				const float ArrowSize = FMath::Min(6.0f, DirectionLength * 0.2f);
				if (SightMesh && !SightMesh->bHiddenInGame)
				{
					const FVector Origin = SightWorld.GetLocation();
					DrawDebugCoordinateSystem(World, Origin, SightWorld.Rotator(), AxisSize, false, 0.0f, SDPG_Foreground, LineThickness);
					DrawDebugDirectionalArrow(World, Origin, Origin + SightWorld.GetRotation().GetForwardVector() * DirectionLength,
						ArrowSize, FColor::Cyan, false, 0.0f, SDPG_World, LineThickness);
					DrawDebugString(World, Origin + FVector(0.0f, 0.0f, AxisSize + 5.0f),
						bHasOpticPoint ? TEXT("SIGHT OpticAimPoint") : TEXT("SIGHT component origin (OpticAimPoint missing)"),
						nullptr, FColor::Cyan, 0.0f, false, 0.7f);
				}
				if (bHasMuzzle)
				{
					const FVector Origin = MuzzleWorld.GetLocation();
					DrawDebugCoordinateSystem(World, Origin, MuzzleWorld.Rotator(), AxisSize, false, 0.0f, SDPG_Foreground, LineThickness);
					DrawDebugDirectionalArrow(World, Origin, Origin + MuzzleWorld.GetRotation().GetForwardVector() * DirectionLength,
						ArrowSize, FColor::Yellow, false, 0.0f, SDPG_World, LineThickness);
					DrawDebugString(World, Origin + FVector(0.0f, 0.0f, AxisSize + 5.0f),
						FString::Printf(TEXT("MUZZLE %s"), *MuzzleSocketName.ToString()),
						nullptr, FColor::Yellow, 0.0f, false, 0.7f);
				}
				else
				{
					DrawDebugString(World, WeaponMesh->GetComponentLocation(),
						FString::Printf(TEXT("MUZZLE socket missing: %s"), *MuzzleSocketName.ToString()),
						nullptr, FColor::Yellow, 0.0f, false, 0.7f);
				}
				if (CVarOutlierFirstPersonSightMuzzleCameraRay.GetValueOnGameThread() != 0)
				{
					if (AController* Controller = CachedShooterCharacter->GetController())
					{
						FVector ViewLocation;
						FRotator ViewRotation;
						Controller->GetPlayerViewPoint(ViewLocation, ViewRotation);
						DrawDebugDirectionalArrow(World, ViewLocation, ViewLocation + ViewRotation.Vector() * DirectionLength,
							ArrowSize, FColor::Magenta, false, 0.0f, SDPG_World, LineThickness);
					}
				}
			}
		}
	}
	if (!bLogFrame && DAAxisMode == 0)
	{
		return;
	}
	const FTransform ArmsWorld = ArmsMesh->GetComponentTransform();
	auto BoneLocation = [ArmsMesh](FName BoneName, FVector& OutLocation) -> bool
	{
		if (ArmsMesh->GetBoneIndex(BoneName) == INDEX_NONE)
		{
			return false;
		}
		OutLocation = ArmsMesh->GetSocketTransform(BoneName, RTS_Component).GetLocation();
		return true;
	};
	FVector HandR, HandL, IkHandR, IkHandL, IkHandGun;
	const bool bHasHandR = BoneLocation(TEXT("hand_r"), HandR);
	const bool bHasHandL = BoneLocation(TEXT("hand_l"), HandL);
	const bool bHasIkHandR = BoneLocation(TEXT("ik_hand_r"), IkHandR);
	const bool bHasIkHandL = BoneLocation(TEXT("ik_hand_l"), IkHandL);
	const bool bHasIkHandGun = BoneLocation(TEXT("ik_hand_gun"), IkHandGun);
	const FName GripSocketName = CurrentWeapon->GetLeftHandIKSocketName();
	const bool bHasGrip = WeaponMesh->DoesSocketExist(GripSocketName);
	const FVector Grip = bHasGrip
		? ArmsWorld.InverseTransformPosition(WeaponMesh->GetSocketTransform(GripSocketName, RTS_World).GetLocation())
		: FVector::ZeroVector;
	const FVector WeaponOrigin = ArmsWorld.InverseTransformPosition(WeaponMesh->GetComponentLocation());
	if (DAAxisMode != 0 && CurrentProceduralValues)
	{
		const FWeaponValues& Values = CurrentProceduralValues->WeaponValues;
		FName TargetBone;
		FName FieldName;
		FVector RawOffset = FVector::ZeroVector;
		FVector RuntimeOffset = FVector::ZeroVector;
		switch (DAAxisMode)
		{
		case 5:
			TargetBone = TEXT("ik_hand_r"); FieldName = TEXT("RightHandReloadIKLocOffset");
			RawOffset = Values.RightHandReloadIKLocOffset;
			RuntimeOffset = ViewModelProceduralRuntime.RightHandIKLocOffset;
			break;
		case 6:
			TargetBone = TEXT("ik_hand_l"); FieldName = TEXT("LeftHandReloadIKLoc");
			RawOffset = Values.LeftHandReloadIKLoc;
			RuntimeOffset = ViewModelProceduralRuntime.LeftHandReloadIKLoc;
			break;
		case 7:
			TargetBone = TEXT("VB hand_gun"); FieldName = TEXT("AimPoseLoc");
			RawOffset = Values.AimPoseLoc;
			RuntimeOffset = ViewModelProceduralRuntime.AimPoseLoc;
			break;
		case 8:
		case 9:
		{
			TargetBone = TEXT("VB hand_gun");
			const bool bIn = DAAxisMode == 8;
			FieldName = bIn ? TEXT("AimMidpointOffsetIn") : TEXT("AimMidpointOffsetOut");
			RawOffset = bIn ? Values.AimMidpointOffsetIn : Values.AimMidpointOffsetOut;
			const float MidpointAlpha = (bEnableProceduralAim &&
				(!bEnableProceduralLeftHandIK || ViewModelLeftHandIKAlpha <= KINDA_SMALL_NUMBER) &&
				bIsAiming == bIn)
				? FMath::Sin(FMath::Clamp(ViewModelProceduralRuntime.AimAlpha, 0.0f, 1.0f) * PI)
				: 0.0f;
			RuntimeOffset = RawOffset * MidpointAlpha;
			break;
		}
		case 10:
			TargetBone = TEXT("VB hand_gun"); FieldName = TEXT("AimPoseRot");
			break;
		default:
			break;
		}
		if (DAAxisMode >= 7 && DAAxisMode <= 10 && ArmsMesh->GetBoneIndex(TargetBone) == INDEX_NONE)
		{
			TargetBone = TEXT("ik_hand_gun");
		}
		if (!TargetBone.IsNone() && ArmsMesh->GetBoneIndex(TargetBone) != INDEX_NONE)
		{
			if (const UWorld* World = GetWorld())
			{
				const FTransform BoneWorld = ArmsMesh->GetSocketTransform(TargetBone, RTS_World);
				const FVector Origin = BoneWorld.GetLocation();
				DrawDebugCoordinateSystem(World, Origin, DAAxisMode == 10 ? BoneWorld.Rotator() : ArmsWorld.Rotator(),
					AxisSize, false, 0.0f, SDPG_Foreground, 3.0f);
				if (DAAxisMode != 10)
				{
					DrawDebugDirectionalArrow(World, Origin, Origin + ArmsWorld.TransformVectorNoScale(RawOffset),
						5.0f, FColor::White, false, 0.0f, SDPG_Foreground, 3.0f);
					DrawDebugDirectionalArrow(World, Origin, Origin + ArmsWorld.TransformVectorNoScale(RuntimeOffset),
						5.0f, FColor::Yellow, false, 0.0f, SDPG_Foreground, 3.0f);
				}
				const FString ValueText = DAAxisMode == 10
					? FString::Printf(TEXT("AimPoseRot Bone=%s DA=%s Runtime=%s AimAlpha=%.2f (final axes)"),
						*TargetBone.ToString(),
						*Values.AimPoseRot.ToCompactString(),
						*ViewModelProceduralRuntime.AimPoseRot.ToCompactString(),
						ViewModelProceduralRuntime.AimAlpha)
					: FString::Printf(TEXT("%s Bone=%s DA=%s Runtime=%s AimAlpha=%.2f"), *FieldName.ToString(),
						*TargetBone.ToString(),
						*RawOffset.ToCompactString(), *RuntimeOffset.ToCompactString(),
						ViewModelProceduralRuntime.AimAlpha);
				DrawDebugString(World, Origin + FVector(0.0f, 0.0f, 5.0f),
					ValueText,
					nullptr, FColor::White, 0.0f, false, 0.7f);
			}
		}
	}
	if (bDrawBoneAxes && bLogFrame)
	{
		const UWorld* World = GetWorld();
		if (World)
		{
			if (bHasHandR)
			{
				const FTransform BoneWorld = ArmsMesh->GetSocketTransform(TEXT("hand_r"), RTS_World);
				DrawDebugCoordinateSystem(World, BoneWorld.GetLocation(), BoneWorld.Rotator(), AxisSize * 0.75f, false, 0.0f, SDPG_Foreground, 2.5f);
			}
			if (bHasHandL)
			{
				const FTransform BoneWorld = ArmsMesh->GetSocketTransform(TEXT("hand_l"), RTS_World);
				DrawDebugCoordinateSystem(World, BoneWorld.GetLocation(), BoneWorld.Rotator(), AxisSize * 0.75f, false, 0.0f, SDPG_Foreground, 2.5f);
			}
			if (bHasIkHandGun)
			{
				const FTransform BoneWorld = ArmsMesh->GetSocketTransform(TEXT("ik_hand_gun"), RTS_World);
				DrawDebugCoordinateSystem(World, BoneWorld.GetLocation(), BoneWorld.Rotator(), AxisSize, false, 0.0f, SDPG_Foreground, 3.0f);
			}
			if (bHasGrip)
			{
				const FTransform GripWorld = WeaponMesh->GetSocketTransform(GripSocketName, RTS_World);
				DrawDebugCoordinateSystem(World, GripWorld.GetLocation(), GripWorld.Rotator(), AxisSize, false, 0.0f, SDPG_Foreground, 3.0f);
				if (bHasHandL)
				{
					DrawDebugLine(World, ArmsWorld.TransformPosition(HandL), GripWorld.GetLocation(), FColor::Magenta, false, 0.0f, 0, 2.0f);
				}
			}
		}
	}
	if (!bLogFrame)
	{
		return;
	}
	const UAnimMontage* ActionMontage = bTraceEquip ? nullptr : CachedShooterCharacter->GetFirstPersonReloadMontage();
	const float MontageTime = ActionMontage ? Montage_GetPosition(ActionMontage) : -1.0f;
	++BoneTraceFrameCount;

	UE_LOG(LogOutlier, Log,
		TEXT("[FPBoneTrace] Frame=%llu Sample=%d Anim=%s Class=%s Mesh=%s Master=%d ForceOff=%d Effective=%d Action=%s Weapon=%s MontageTime=%.3f EquipState=%d ReloadState=%d SwitchLower=%.3f GripIK=%.3f FinalIK=%.3f FreeHand=%.3f PoseReload=%.3f IKReload=%.3f WeaponPose=%.3f RightOffset=%s HandR=%s IkHandR=%s HandL=%s IkHandL=%s IkHandGun=%s WeaponOrigin=%s Grip=%s RightBoneGap=%.2f LeftGripGap=%.2f"),
		static_cast<uint64>(GFrameCounter), BoneTraceFrameCount,
		*GetNameSafe(this), *GetNameSafe(GetClass()), *GetNameSafe(ArmsMesh),
		bEnableProceduralAnimation ? 1 : 0,
		CVarOutlierFirstPersonForceProceduralOff.GetValueOnGameThread() != 0 ? 1 : 0,
		IsFirstPersonProceduralEnabled(bEnableProceduralAnimation) ? 1 : 0,
		bTraceEquip ? TEXT("Equip") : TEXT("Reload"),
		*GetNameSafe(CurrentWeapon), MontageTime, bIsEquipping ? 1 : 0, bIsReloading ? 1 : 0,
		CachedShooterCharacter->GetFirstPersonSwitchLowerAlpha(), ViewModelProceduralRuntime.LeftHandIKAlpha,
		ViewModelProceduralRuntime.LeftHandFinalIKAlpha, ViewModelProceduralRuntime.LeftHandFreeAlpha,
		ViewModelProceduralRuntime.ReloadPoseAlpha, ViewModelProceduralRuntime.LeftHandReloadIKAlpha,
		ViewModelProceduralRuntime.WeaponPoseAlpha,
		*ViewModelProceduralRuntime.RightHandIKLocOffset.ToCompactString(),
		bHasHandR ? *HandR.ToCompactString() : TEXT("NA"),
		bHasIkHandR ? *IkHandR.ToCompactString() : TEXT("NA"),
		bHasHandL ? *HandL.ToCompactString() : TEXT("NA"),
		bHasIkHandL ? *IkHandL.ToCompactString() : TEXT("NA"),
		bHasIkHandGun ? *IkHandGun.ToCompactString() : TEXT("NA"),
		*WeaponOrigin.ToCompactString(), bHasGrip ? *Grip.ToCompactString() : TEXT("NA"),
		bHasHandR && bHasIkHandR ? FVector::Distance(HandR, IkHandR) : -1.0f,
		bHasHandL && bHasGrip ? FVector::Distance(HandL, Grip) : -1.0f);
}

void UShooterFirstPersonAnimInstance::AddViewModelRecoil(float GameplayRecoilScale)
{
	AddViewModelRecoil(GameplayRecoilScale, FVector2D::ZeroVector);
}

void UShooterFirstPersonAnimInstance::PreparePistolAutoReloadGrip()
{
	GetProxyOnGameThread<FShooterFirstPersonAnimProxy>().CapturePistolAutoReloadGrip(*this, true);
}

void UShooterFirstPersonAnimInstance::AddViewModelRecoil(float GameplayRecoilScale,
	const FVector2D& NormalizedShotDirection, float UpgradeRecoilMultiplier)
{
	if (!CurrentProceduralValues || !IsFirstPersonProceduralEnabled(bEnableProceduralAnimation) || !bEnableProceduralRecoil)
	{
		return;
	}

	if (CurrentWeaponType == EWeaponType::Pistol)
	{
		GetProxyOnGameThread<FShooterFirstPersonAnimProxy>().CapturePistolAutoReloadGrip(*this);
	}

	const FRecoilValues& RecoilValues = CurrentProceduralValues->RecoilValues;

	const FVector RandomLoc(
		FMath::RandRange(RecoilValues.RandomLocXMin, RecoilValues.RandomLocXMax),
		FMath::RandRange(RecoilValues.RandomLocYMin, RecoilValues.RandomLocYMax),
		FMath::RandRange(RecoilValues.RandomLocZMin, RecoilValues.RandomLocZMax)
	);

	const FVector RandomRot(
		FMath::RandRange(RecoilValues.RandomRotXMin, RecoilValues.RandomRotXMax),
		FMath::RandRange(RecoilValues.RandomRotYMin, RecoilValues.RandomRotYMax),
		FMath::RandRange(RecoilValues.RandomRotZMin, RecoilValues.RandomRotZMax)
	);

	const FVector ShotDirectionLoc(
		0.0f,
		NormalizedShotDirection.X * RecoilValues.DirectionLocYInfluence,
		NormalizedShotDirection.Y * RecoilValues.DirectionLocZInfluence
	);
	const FVector ShotDirectionRot(
		NormalizedShotDirection.X * RecoilValues.DirectionRollInfluence,
		NormalizedShotDirection.Y * RecoilValues.DirectionPitchInfluence,
		NormalizedShotDirection.X * RecoilValues.DirectionYawInfluence
	);

	const float UpgradeScale = FMath::Max(UpgradeRecoilMultiplier, 0.0f);
	const float RecoilScale = GameplayRecoilScale * UpgradeScale;
	ViewModelRecoilLoc += (RecoilValues.RecoilAmplitudeLoc + RandomLoc + ShotDirectionLoc) * RecoilScale;
	ViewModelRecoilRot += FRotator::MakeFromEuler(
		(RecoilValues.RecoilAmplitudeRot + RandomRot + ShotDirectionRot) * RecoilScale
	);

	// 연사 시 반동이 무한 누적되어 총/손이 치솟는 것 방지: 누적값에 상한을 둔다(런어웨이 방지용 넉넉한 캡).
	// 입력뿐 아니라 상한도 같은 비율로 줄여 연사로 상한에 닿아도 업그레이드 효과를 유지한다.
	ViewModelRecoilLoc = ViewModelRecoilLoc.GetClampedToMaxSize(4.0f * UpgradeScale);
	FVector RecoilRotEuler = ViewModelRecoilRot.Euler();
	const float RotationLimit = 10.0f * UpgradeScale;
	RecoilRotEuler.X = FMath::Clamp(RecoilRotEuler.X, -RotationLimit, RotationLimit); // Roll
	RecoilRotEuler.Y = FMath::Clamp(RecoilRotEuler.Y, -RotationLimit, RotationLimit); // Pitch
	RecoilRotEuler.Z = FMath::Clamp(RecoilRotEuler.Z, -RotationLimit, RotationLimit); // Yaw
	ViewModelRecoilRot = FRotator::MakeFromEuler(RecoilRotEuler);
	ViewModelFireIKAlpha = 1.0f;
}

void UShooterFirstPersonAnimInstance::UpdateViewModelRecoil(float DeltaSeconds)
{
	const float FireIKAlphaDecaySpeed = CurrentProceduralValues
		? CurrentProceduralValues->WeaponValues.LeftHandFireIKAlphaDecaySpeed
		: 18.0f;
	ViewModelFireIKAlpha = FMath::FInterpTo(
		ViewModelFireIKAlpha,
		0.0f,
		DeltaSeconds,
		FireIKAlphaDecaySpeed
	);

	if (CurrentProceduralValues)
	{
		const FRecoilValues& RecoilValues = CurrentProceduralValues->RecoilValues;

		// 위치 반동: 스프링 보간으로 0 복귀 (Stiffness/Mass/Damping/TargetVelocity 실제 사용)
		ViewModelRecoilLoc = UKismetMathLibrary::VectorSpringInterp(
			ViewModelRecoilLoc, FVector::ZeroVector, RecoilLocSpringState,
			RecoilValues.StiffnessLoc, RecoilValues.CriticalDampingFactorLoc,
			DeltaSeconds, RecoilValues.MassLoc, RecoilValues.TargetVelocityAmountLoc);

		// 회전 반동: Euler(Roll,Pitch,Yaw)로 펼쳐 스프링 보간 후 복원
		FVector RecoilRotEuler = ViewModelRecoilRot.Euler();
		RecoilRotEuler = UKismetMathLibrary::VectorSpringInterp(
			RecoilRotEuler, FVector::ZeroVector, RecoilRotSpringState,
			RecoilValues.StiffnessRot, RecoilValues.CriticalDampingFactorRot,
			DeltaSeconds, RecoilValues.MassRot, RecoilValues.TargetVelocityAmountRot);
		ViewModelRecoilRot = FRotator::MakeFromEuler(RecoilRotEuler);
	}
	else
	{
		ViewModelRecoilLoc = FMath::VInterpTo(ViewModelRecoilLoc, FVector::ZeroVector, DeltaSeconds, 18.0f);
		ViewModelRecoilRot = FMath::RInterpTo(ViewModelRecoilRot, FRotator::ZeroRotator, DeltaSeconds, 18.0f);
	}
}

void UShooterFirstPersonAnimInstance::HandleOwnerDeath()
{
	bIsDead = true;
	ViewModelProceduralRuntime.MeleeAttackAlpha = 0.0f;
	ViewModelProceduralRuntime.MeleeAttackOffsetLoc = FVector::ZeroVector;
	ViewModelProceduralRuntime.MeleeAttackOffsetRot = FRotator::ZeroRotator;
}

bool UShooterFirstPersonAnimInstance::IsMontageInProceduralActionWindow(const UAnimMontage* Montage, float EarlyReleaseTime) const
{
	if (!Montage)
	{
		return true;
	}

	const UAnimInstance* AnimInstance = GetOwningComponent() ? GetOwningComponent()->GetAnimInstance() : nullptr;
	if (!AnimInstance || !AnimInstance->Montage_IsPlaying(Montage))
	{
		return false;
	}

	float WindowEndTime = Montage->GetPlayLength();
	const FName CurrentSectionName = AnimInstance->Montage_GetCurrentSection(Montage);
	if (!CurrentSectionName.IsNone())
	{
		const int32 SectionIndex = Montage->GetSectionIndex(CurrentSectionName);
		if (SectionIndex != INDEX_NONE)
		{
			float SectionStartTime = 0.0f;
			float SectionEndTime = 0.0f;
			Montage->GetSectionStartAndEndTime(SectionIndex, SectionStartTime, SectionEndTime);
			WindowEndTime = SectionEndTime;
		}
	}

	const float CurrentPosition = AnimInstance->Montage_GetPosition(Montage);
	return CurrentPosition < FMath::Max(WindowEndTime - FMath::Max(EarlyReleaseTime, 0.0f), 0.0f);
}

float UShooterFirstPersonAnimInstance::ResolveWallAimBreakAlpha(const FWeaponValues* WeaponValues) const
{
	if (!IsFirstPersonProceduralEnabled(bEnableProceduralAnimation) || !bEnableProceduralWallOffset
		|| !CachedShooterCharacter || !WeaponValues)
	{
		return 0.0f;
	}

	// ADS 해제도 렌더/TP 애니메이션 평가 순서에 의존하지 않는 같은 벽 상태를 사용한다.
	return CachedShooterCharacter->GetWeaponWallAvoidanceState().GetAimBreakAlpha(*WeaponValues);
}
void UShooterFirstPersonAnimInstance::UpdateFingerMovement(float DeltaSeconds, const FWeaponValues& WeaponValues, bool bCanPlayIdleDetail)
{
	const float FingerBaseAlpha = FMath::Clamp(WeaponValues.FingerMovementAlpha, 0.0f, 1.0f);
	if (!bCanPlayIdleDetail || FingerBaseAlpha <= KINDA_SMALL_NUMBER)
	{
		bFingerMovementPulseActive = false;
		FingerMovementPulseTime = 0.0f;
		FingerMovementCooldownTime = 0.0f;
		FingerMovementAlpha = 0.0f;
		return;
	}

	if (bFingerMovementPulseActive)
	{
		// 펄스 진행 중: 시간이 다 되면 멈추고 다음 발동까지의 쿨다운을 추첨
		FingerMovementPulseTime = FMath::Max(FingerMovementPulseTime - DeltaSeconds, 0.0f);
		FingerMovementAlpha = FingerBaseAlpha;

		if (FingerMovementPulseTime <= 0.0f)
		{
			bFingerMovementPulseActive = false;
			FingerMovementAlpha = 0.0f;
			FingerMovementCooldownTime = FMath::RandRange(
				FMath::Min(WeaponValues.FingerMovementIntervalMinTime, WeaponValues.FingerMovementIntervalMaxTime),
				FMath::Max(WeaponValues.FingerMovementIntervalMinTime, WeaponValues.FingerMovementIntervalMaxTime)
			);
		}
	}
	else
	{
		// 쿨다운 소진 시 새 펄스 시작 (지속 시간 추첨)
		FingerMovementCooldownTime -= DeltaSeconds;

		if (FingerMovementCooldownTime <= 0.0f)
		{
			bFingerMovementPulseActive = true;
			FingerMovementPulseTime = FMath::RandRange(
				FMath::Min(WeaponValues.FingerMovementPulseMinTime, WeaponValues.FingerMovementPulseMaxTime),
				FMath::Max(WeaponValues.FingerMovementPulseMinTime, WeaponValues.FingerMovementPulseMaxTime)
			);
			FingerMovementAlpha = FingerBaseAlpha;
		}
		else
		{
			FingerMovementAlpha = 0.0f;
		}
	}
}

void UShooterFirstPersonAnimInstance::UpdateFirstPersonProceduralValues(float DeltaSeconds)
{
	if (!CurrentProceduralValues)
	{
		ViewModelProceduralRuntime = FFirstPersonProceduralAnimRuntime();
		ViewModelHipPoseLoc = FVector::ZeroVector;
		ViewModelHipPoseRot = FRotator::ZeroRotator;
		ViewModelIdleIntensity = 0.0f;
		ViewModelAimPoseLoc = FVector::ZeroVector;
		ViewModelAimPoseRot = FRotator::ZeroRotator;
		ViewModelSprintPoseLoc = FVector::ZeroVector;
		ViewModelSprintPoseRot = FRotator::ZeroRotator;
		ViewModelLeftHandIKLoc = FVector::ZeroVector;
		ViewModelLeftHandIKRot = FRotator::ZeroRotator;
		ViewModelLeftHandIKAlpha = 0.0f;
		ViewModelLeftHandGripOffsetLoc = FVector::ZeroVector;
		ViewModelLeftHandGripOffsetRot = FRotator::ZeroRotator;
		ViewModelLeftHandActionReturnGripOffsetLoc = FVector::ZeroVector;
		ViewModelLeftHandActionReturnGripOffsetRot = FRotator::ZeroRotator;
		LastLeftHandActionGripOffsetLoc = FVector::ZeroVector;
		LastLeftHandActionGripOffsetRot = FRotator::ZeroRotator;
		PreviousLeftHandActionIKAlpha = 0.0f;
		LeftHandActionReturnTimer = 0.0f;
		ViewModelWeaponPoseAlpha = 0.0f;
		ViewModelWeaponEquipDetailAlpha = 0.0f;
		ViewModelNonSprintProceduralAlpha = 0.0f;
		ViewModelReloadPoseAlpha = 0.0f;
		ViewModelReloadIKBlendAlpha = 0.0f;
		ViewModelFireIKAlpha = 0.0f;
		ViewModelSlidePoseAlpha = 0.0f;
		ViewModelSlideIKBlendAlpha = 0.0f;
		ViewModelSprintExitDetailAlpha = 1.0f;
		SprintExitDetailBlockTimer = 0.0f;
		ViewModelLeftHandJointTargetLoc = FVector::ZeroVector;
		ViewModelStandLeftHandJointTargetLoc = FVector::ZeroVector;
		ViewModelLeftUpperArmPitchLoc = FVector::ZeroVector;
		ViewModelLeftUpperArmPitchRot = FRotator::ZeroRotator;
		ViewModelLeftLowerArmPitchRot = FRotator::ZeroRotator;
		ViewModelStandLeftUpperArmPitchLoc = FVector::ZeroVector;
		ViewModelStandLeftUpperArmPitchRot = FRotator::ZeroRotator;
		ViewModelStandLeftLowerArmPitchRot = FRotator::ZeroRotator;
		ViewModelLeanRot = FRotator::ZeroRotator;
		ViewModelLeanAlpha = 1.0f;
		ViewModelForwardWalkLoc = FVector::ZeroVector;
		ViewModelForwardWalkRot = FRotator::ZeroRotator;
		ViewModelForwardWalkAnimLoc = FVector::ZeroVector;
		ViewModelForwardWalkAnimRot = FRotator::ZeroRotator;
		ViewModelSwayLoc = FVector::ZeroVector;
		ViewModelSwayRot = FRotator::ZeroRotator;
		ViewModelJumpLandLoc = FVector::ZeroVector;
		ViewModelJumpLandRot = FRotator::ZeroRotator;
		ViewModelWallOffsetLoc = FVector::ZeroVector;
		ViewModelWallOffsetRot = FRotator::ZeroRotator;
		WallOffsetLoc = FVector::ZeroVector;
		WallOffsetRot = FRotator::ZeroRotator;
		WallOffsetAlpha = 0.0f;
		WallAvoidUpPose = nullptr;
		WallAvoidDownPose = nullptr;
		WallAvoidUpAlpha = 0.0f;
		WallAvoidDownAlpha = 0.0f;
		WallAvoidSideAlpha = 0.0f;
		WallAvoidSideSign = 0.0f;
		WallHardStopAlpha = 0.0f;
		WallHardStopSafetyAlpha = 0.0f;
		WallMuzzleBlockDownPreferenceAlpha = 0.0f;
		FingerMovementAlpha = 0.0f;
		FingerMovementPulseTime = 0.0f;
		FingerMovementCooldownTime = 0.0f;
		bFingerMovementPulseActive = false;
		bIsLean = false;
		bRifleSprintAimPoseHandoff = false;
		bWasSprinting = false;
		bHadWeaponPose = false;
		return;
	}

	// ── 무기 데이터 → 뷰모델 포즈/피치 커브 값 갱신 ──────────────────────
	const FWeaponValues& WeaponValues = CurrentProceduralValues->WeaponValues;

	ViewModelHipPoseLoc = WeaponValues.HipPoseLoc;
	ViewModelHipPoseRot = WeaponValues.HipPoseRot;
	ViewModelAimPoseLoc = WeaponValues.AimPoseLoc;
	ViewModelAimPoseRot = WeaponValues.AimPoseRot;

	ViewModelSprintPoseLoc = WeaponValues.SprintPoseLoc;
	ViewModelSprintPoseRot = WeaponValues.SprintPoseRot;

	SprintAnimMultiplier = WeaponValues.SprintAnimMultiplier;

	const float PitchSprintAlpha = GetEasedAlpha(ViewModelSprintAlpha, WeaponValues.SprintAlphaEaseStrength);
	const float AimPitchScale = FMath::Lerp(
		1.0f,
		FMath::Clamp(WeaponValues.AimPitchOffsetScale, 0.0f, 1.0f),
		FMath::Clamp(ViewModelAimAlpha, 0.0f, 1.0f)
	);
	const float ScaledAimPitch = AimPitch * AimPitchScale;
	// 권총 ADS 자세가 어깨에서 풀리기 전에 Sprint 의도가 다시 들어올 수 있음
	const float ProceduralAimPitch = bIsSprinting && CurrentWeaponType != EWeaponType::Pistol
		? 0.0f
		: FMath::Lerp(ScaledAimPitch, 0.0f, PitchSprintAlpha);
	const FVector StandPitchLeftHandJointTargetLoc = GetPitchCurveVectorValue(
		WeaponValues.PitchLeftHandJointTargetLocCurve,
		FVector::ZeroVector,
		ProceduralAimPitch,
		WeaponValues.PitchOffsetMin,
		WeaponValues.PitchOffsetMax
	);
	
	const FVector StandPitchLeftUpperArmLoc = GetPitchCurveVectorValue(
		WeaponValues.PitchLeftUpperArmLocCurve,
		FVector::ZeroVector,
		ProceduralAimPitch,
		WeaponValues.PitchOffsetMin,
		WeaponValues.PitchOffsetMax
	);
	const FRotator StandPitchLeftUpperArmRot = GetPitchCurveRotatorValue(
		WeaponValues.PitchLeftUpperArmRotCurve,
		FRotator::ZeroRotator,
		ProceduralAimPitch,
		WeaponValues.PitchOffsetMin,
		WeaponValues.PitchOffsetMax
	);
	const FRotator StandPitchLeftLowerArmRot = WeaponValues.LeftLowerArmRot;

	ViewModelStandLeftHandJointTargetLoc = StandPitchLeftHandJointTargetLoc;
	ViewModelStandLeftUpperArmPitchLoc = StandPitchLeftUpperArmLoc;
	ViewModelStandLeftUpperArmPitchRot = StandPitchLeftUpperArmRot;
	ViewModelStandLeftLowerArmPitchRot = StandPitchLeftLowerArmRot;

	const FVector CrouchPitchLeftHandJointTargetLoc = GetPitchCurveVectorValue(
		WeaponValues.CrouchPitchLeftHandJointTargetLocCurve,
		StandPitchLeftHandJointTargetLoc,
		ProceduralAimPitch,
		WeaponValues.PitchOffsetMin,
		WeaponValues.PitchOffsetMax
	);
	
	const FVector CrouchPitchLeftUpperArmLoc = GetPitchCurveVectorValue(
		WeaponValues.CrouchPitchLeftUpperArmLocCurve,
		StandPitchLeftUpperArmLoc,
		ProceduralAimPitch,
		WeaponValues.PitchOffsetMin,
		WeaponValues.PitchOffsetMax
	);
	const FRotator CrouchPitchLeftUpperArmRot = GetPitchCurveRotatorValue(
		WeaponValues.CrouchPitchLeftUpperArmRotCurve,
		StandPitchLeftUpperArmRot,
		ProceduralAimPitch,
		WeaponValues.PitchOffsetMin,
		WeaponValues.PitchOffsetMax
	);
	
	const float PitchCrouchAlpha = FMath::Clamp(CrouchAlpha, 0.0f, 1.0f);
	ViewModelLeftHandJointTargetLoc = FMath::Lerp(StandPitchLeftHandJointTargetLoc, CrouchPitchLeftHandJointTargetLoc, PitchCrouchAlpha);
	ViewModelLeftUpperArmPitchLoc = FMath::Lerp(StandPitchLeftUpperArmLoc, CrouchPitchLeftUpperArmLoc, PitchCrouchAlpha);
	ViewModelLeftUpperArmPitchRot = BlendRotatorOffset(StandPitchLeftUpperArmRot, CrouchPitchLeftUpperArmRot, PitchCrouchAlpha);
	ViewModelLeftLowerArmPitchRot = StandPitchLeftLowerArmRot;

	const float ForwardWalkStrengthMultiplier = bIsSprinting ? SprintAnimMultiplier : 1.0f;
	ViewModelForwardWalkLoc = WeaponValues.WalkTiltLoc * ForwardWalkStrengthMultiplier;
	ViewModelForwardWalkRot = WeaponValues.WalkTiltRot * ForwardWalkStrengthMultiplier;

	WalkCycleTime += DeltaSeconds * GroundSpeed * 0.01f;

	const float WalkPhase = WalkCycleTime * 2.0f;
	const float X = FMath::Sin(WalkPhase);
	const float Z = FMath::Abs(FMath::Cos(WalkPhase));

	// 회전은 위치보다 살짝 늦게 따라오게 해서 기계적인 느낌을 줄인다
	const float WalkRotPhase = WalkPhase - WeaponValues.WalkAnimRotPhaseOffset;
	const float Xr = FMath::Sin(WalkRotPhase);
	const float Zr = FMath::Abs(FMath::Cos(WalkRotPhase));

	ViewModelForwardWalkAnimLoc = FVector(
		WeaponValues.WalkAnimLocAmplitude.X * X,
		WeaponValues.WalkAnimLocAmplitude.Y * X,
		WeaponValues.WalkAnimLocAmplitude.Z * Z
	) * ViewModelWalkAnimAlpha * ForwardWalkStrengthMultiplier;

	ViewModelForwardWalkAnimRot = FRotator(
		WeaponValues.WalkAnimRotAmplitude.Pitch * Zr,
		WeaponValues.WalkAnimRotAmplitude.Yaw * Xr,
		WeaponValues.WalkAnimRotAmplitude.Roll * Xr
	) * ViewModelWalkAnimAlpha * ForwardWalkStrengthMultiplier;

	const FRotator CurrentAimRot = CachedShooterCharacter->GetBaseAimRotation();
	const float DeltaYaw = FMath::FindDeltaAngleDegrees(PrevAimRot.Yaw, CurrentAimRot.Yaw);
	const float DeltaPitch = FMath::FindDeltaAngleDegrees(PrevAimRot.Pitch, CurrentAimRot.Pitch);

	PrevAimRot = CurrentAimRot;
	if (CurrentWeaponType == EWeaponType::Melee)
	{
		const float LookSpeedRange = FMath::Max(WeaponValues.SwayMaxLookSpeedDegreesPerSecond, 1.0f);
		const float LookDeltaRange = DeltaSeconds > SMALL_NUMBER ? DeltaSeconds * LookSpeedRange : 1.0f;
		const float YawSway = DeltaSeconds > SMALL_NUMBER ? -FMath::Clamp(DeltaYaw / LookDeltaRange, -1.0f, 1.0f) : 0.0f;
		const float PitchSway = DeltaSeconds > SMALL_NUMBER ? -FMath::Clamp(DeltaPitch / LookDeltaRange, -1.0f, 1.0f) : 0.0f;
		const FVector TargetSwayLoc(
			WeaponValues.SwayLocAmplitude.X * PitchSway,
			WeaponValues.SwayLocAmplitude.Y * YawSway,
			WeaponValues.SwayLocAmplitude.Z * PitchSway);
		TargetSwayRot = FRotator(
			WeaponValues.SwayRotAmplitude.Pitch * PitchSway,
			WeaponValues.SwayRotAmplitude.Yaw * YawSway,
			WeaponValues.SwayRotAmplitude.Roll * YawSway);
		ViewModelSwayLoc = FMath::VInterpTo(ViewModelSwayLoc, TargetSwayLoc, DeltaSeconds, 12.0f);
		ViewModelSwayRot = FMath::RInterpTo(ViewModelSwayRot, TargetSwayRot, DeltaSeconds, 12.0f);
	}
	ViewModelJumpLandLoc = WeaponValues.JumpLandLoc;
	ViewModelJumpLandRot = WeaponValues.JumpLandRot;

	const bool bUseFirearmProcedural =
		CurrentWeaponType == EWeaponType::Rifle ||
		CurrentWeaponType == EWeaponType::Pistol;
	const float FirearmIKAlpha = bUseFirearmProcedural ? 1.0f : 0.0f;
	const float LeftHandWeaponPoseAlpha = FMath::Clamp(ViewModelWeaponPoseAlpha, 0.0f, 1.0f);
	const float LeftHandWeaponDetailStart = FMath::Clamp(WeaponDetailAlphaStart, 0.0f, 1.0f);
	const float LeftHandWeaponDetailEnd = FMath::Max(FMath::Clamp(WeaponDetailAlphaEnd, 0.0f, 1.0f), LeftHandWeaponDetailStart + KINDA_SMALL_NUMBER);
	const float LeftHandRawWeaponDetailAlpha = FMath::GetMappedRangeValueClamped(
		FVector2D(LeftHandWeaponDetailStart, LeftHandWeaponDetailEnd),
		FVector2D(0.0f, 1.0f),
		LeftHandWeaponPoseAlpha
	);
	const float LeftHandWeaponDetailAlpha = GetEasedAlpha(LeftHandRawWeaponDetailAlpha, WeaponValues.WeaponDetailAlphaEaseStrength);
	const float LeftHandFirearmAlpha = bUseFirearmProcedural ? LeftHandWeaponDetailAlpha : 0.0f;
	const float LeftHandSlideIKBlendAlpha = FMath::Clamp(ViewModelSlideIKBlendAlpha, 0.0f, 1.0f);
	const bool bAimingDuringPistolReload = CurrentWeaponType == EWeaponType::Pistol && bIsReloading &&
		CachedShooterCharacter && CachedShooterCharacter->IsAimInputHeld();
	const UShooterCombatComponent* Combat = bAimingDuringPistolReload
		? CachedShooterCharacter->FindComponentByClass<UShooterCombatComponent>() : nullptr;
	const bool bPistolAutoReloadFromAim = Combat && Combat->IsAutoReloadRequestActive();
	// 자동 재장전 승인은 탄약 복제보다 먼저 도착할 수 있다. 그립 해제는 재장전 IK에서만 처리한다.
	// 마지막 발 반동이 승인보다 먼저 오면 재장전 시작까지 조준 그립을 유지한다.
	const ARangedWeaponBase* AimPistol = CurrentWeaponType == EWeaponType::Pistol &&
		!bIsReloading && CachedShooterCharacter && CachedShooterCharacter->IsAimInputHeld()
		? Cast<ARangedWeaponBase>(CurrentWeapon) : nullptr;
	const bool bHoldLastRoundAimGrip = AimPistol && AimPistol->ShouldHoldLastRoundAimGrip();
	const float LeftHandFirePoseAlpha = bPistolAutoReloadFromAim || bHoldLastRoundAimGrip
		? 0.0f : FMath::Clamp(ViewModelFireIKAlpha, 0.0f, 1.0f);

	const float LeftHandActionIKAlphaScale =
		FMath::Lerp(1.0f, FMath::Clamp(WeaponValues.LeftHandSlideIKAlphaScale, 0.0f, 1.0f), LeftHandSlideIKBlendAlpha) *
		FMath::Lerp(1.0f, FMath::Clamp(WeaponValues.LeftHandFireIKAlphaScale, 0.0f, 1.0f), LeftHandFirePoseAlpha);
	const bool bSuitPistolMovingAimReturn = CurrentWeaponType == EWeaponType::Pistol &&
		CachedPresentation == EShooterPresentation::Suit && bIsAiming && !bIsReloading &&
		bShouldMove && !bIsSprinting && !bIsEquipping && !bIsFalling && !bIsSliding && !bIsDead &&
		bEnableProceduralAim && bEnableProceduralAction && !bSuitPistolReloadToDownAim &&
		WallOffsetAlpha <= KINDA_SMALL_NUMBER && ViewModelReloadIKBlendAlpha > KINDA_SMALL_NUMBER;
	const float LeftHandSprintAnimMultiplier = FMath::Max(WeaponValues.LeftHandSprintAnimMultiplier, 0.0f);
	const float ReloadAdjustedSprintAlpha =
		GetReloadAdjustedSprintAlpha(GetEasedAlpha(ViewModelSprintAlpha, WeaponValues.SprintAlphaEaseStrength));
	// 총에서 Sprint가 빠진 뒤에 그립만 Sprint 소켓으로 되돌아가지 않도록 적용 자세에 맞춤
	const float GripSprintAlpha = bSuitPistolMovingAimReturn
		? FMath::Min(ReloadAdjustedSprintAlpha, ViewModelProceduralRuntime.SprintAlpha)
		: ReloadAdjustedSprintAlpha;
	const float LeftHandRuntimeSprintAlpha =
		GripSprintAlpha * LeftHandFirearmAlpha * LeftHandSprintAnimMultiplier;
	float TargetLeftHandIKAlpha = 0.0f;
	FVector TargetLeftHandGripOffsetLoc = FVector::ZeroVector;
	FRotator TargetLeftHandGripOffsetRot = FRotator::ZeroRotator;
	bool bUseSuitPistolAimGripRotation = false;
	bool bLeftHandIKSocketValid = false;

	// ── 왼손 그립 소켓 재구성 (무기 소켓 → ik_hand_gun 로컬 오프셋) ──────
	if (FirearmIKAlpha > 0.0f && CurrentWeapon)
	{
		USkeletalMeshComponent* WeaponMesh = CurrentWeapon->GetFirstPersonWeaponMesh();
		USkeletalMeshComponent* ArmsMesh = GetOwningComponent();
		const FName BaseLeftHandSocketName = CurrentWeapon->GetLeftHandIKSocketName();
		const FName LeftHandSprintSocketName = CurrentWeapon->GetLeftHandSprintIKSocketName();
		const bool bHasBaseLeftHandSocket = WeaponMesh && WeaponMesh->DoesSocketExist(BaseLeftHandSocketName);
		const bool bHasSprintLeftHandSocket =
			WeaponMesh &&
			!LeftHandSprintSocketName.IsNone() &&
			WeaponMesh->DoesSocketExist(LeftHandSprintSocketName);

		if (WeaponMesh && ArmsMesh && (bHasBaseLeftHandSocket || bHasSprintLeftHandSocket))
		{
			bLeftHandIKSocketValid = true;
			const FName FallbackSocketName = bHasBaseLeftHandSocket ? BaseLeftHandSocketName : LeftHandSprintSocketName;
			const FTransform BaseSocketWorldTransform = WeaponMesh->GetSocketTransform(FallbackSocketName, RTS_World);
			FTransform SocketWorldTransform = BaseSocketWorldTransform;
			if (bHasBaseLeftHandSocket && bHasSprintLeftHandSocket)
			{
				const FTransform SprintSocketWorldTransform = WeaponMesh->GetSocketTransform(LeftHandSprintSocketName, RTS_World);
				const float SprintSocketBlendAlpha = FMath::Clamp(LeftHandRuntimeSprintAlpha, 0.0f, 1.0f);
				SocketWorldTransform = FTransform(
					FQuat::Slerp(
						BaseSocketWorldTransform.GetRotation(),
						SprintSocketWorldTransform.GetRotation(),
						SprintSocketBlendAlpha
					).GetNormalized(),
					FMath::Lerp(
						BaseSocketWorldTransform.GetLocation(),
						SprintSocketWorldTransform.GetLocation(),
						SprintSocketBlendAlpha
					),
					FVector::OneVector
				);
			}
			const FTransform ArmsWorldTransform = ArmsMesh->GetComponentTransform();
			const FVector SocketLocalLoc = ArmsWorldTransform.InverseTransformPosition(SocketWorldTransform.GetLocation());
			const FRotator SocketLocalRot = ArmsWorldTransform.InverseTransformRotation(SocketWorldTransform.GetRotation()).Rotator();
			// 무기는 그래프에서 ik_hand_gun 본 기준으로 회전하므로(VB hand_gun -> ik_hand_gun CopyBone),
			// 소켓 재구성의 회전 피벗도 무기 메시 원점이 아니라 그 본 위치를 써야 손이 안 떨어진다.
			const int32 WeaponPivotBoneIndex = ArmsMesh->GetBoneIndex(TEXT("ik_hand_gun"));
			// Route 1: 왼손 LeftHandIK 소켓을 ik_hand_gun(총손) 로컬로 변환한 정적 그립 오프셋.
			// 소켓과 총손을 같은(지난) 포즈에서 읽으므로 상대값은 정확하다(강체). 그래프에서 실제 ik_hand_gun에 얹는다.
			if (WeaponPivotBoneIndex != INDEX_NONE)
			{
				const FTransform GunHandCompTransform = ArmsMesh->GetBoneTransform(WeaponPivotBoneIndex, FTransform::Identity);

				// 옛 재구성이 손 타깃에 더하던 sprint 튜닝 오프셋을 raw 값으로 소켓에 합쳐 그립 오프셋에 포함.
				// raw를 쓰는 이유: 절차적 회전은 그래프(ik_hand_gun)가 적용하므로 여기서 또 회전시키면 이중 적용된다.
				// sprint가 아닐 땐 LeftHandRuntimeSprintAlpha=0이라 sprint 항은 0 → 기존 동작 그대로.
				const FVector SprintIKLocRaw = WeaponValues.LeftHandSprintIKLocOffset * LeftHandRuntimeSprintAlpha;
				const FRotator SprintIKRotRaw = WeaponValues.LeftHandSprintIKRotOffset * LeftHandRuntimeSprintAlpha;
				const FQuat SocketLocalQuat = SocketLocalRot.Quaternion();
				const FVector BaseGripSocketLocRaw =
					SocketLocalQuat.RotateVector(WeaponValues.LeftHandGripSocketLocOffset);
				const float ActionPoseAlpha = FMath::Clamp(FMath::Max(ViewModelReloadPoseAlpha, bIsEquipping ? 1.0f : 0.0f), 0.0f, 1.0f);
				const float WallActionLeftHandScale = FMath::Lerp(
					1.0f,
					FMath::Clamp(WeaponValues.WallActionLeftHandScale, 0.0f, 1.0f),
					ActionPoseAlpha
				);
				const float WallVeryCloseSocketOffsetAlpha = FMath::Clamp(
					FMath::InterpEaseOut(0.0f, 1.0f, WallVeryCloseAlpha, 2.0f) *
					WallActionLeftHandScale *
					WeaponValues.LeftHandWallVeryCloseSocketOffsetAlphaScale,
					0.0f,
					1.0f
				);
				const float WallMuzzleBlockSocketOffsetAlpha = FMath::Clamp(
					FMath::InterpEaseOut(0.0f, 1.0f, WallMuzzleBlockAlpha, 2.0f) *
					WallActionLeftHandScale *
					(1.0f - FMath::Clamp(WallMuzzleBlockDownPreferenceAlpha, 0.0f, 1.0f)) *
					(1.0f - WallVeryCloseSocketOffsetAlpha) *
					WeaponValues.LeftHandWallMuzzleBlockSocketOffsetAlphaScale,
					0.0f,
					1.0f
				);
				const FVector WallMuzzleBlockSocketLocRaw =
					SocketLocalQuat.RotateVector(WeaponValues.LeftHandWallMuzzleBlockSocketLocOffset) * WallMuzzleBlockSocketOffsetAlpha;
				const FRotator WallMuzzleBlockSocketRotRaw =
					WeaponValues.LeftHandWallMuzzleBlockSocketRotOffset * WallMuzzleBlockSocketOffsetAlpha;
				const FVector WallVeryCloseSocketLocRaw =
					SocketLocalQuat.RotateVector(WeaponValues.LeftHandWallVeryCloseSocketLocOffset) * WallVeryCloseSocketOffsetAlpha;
				const FRotator WallVeryCloseSocketRotRaw =
					WeaponValues.LeftHandWallVeryCloseSocketRotOffset * WallVeryCloseSocketOffsetAlpha;

				const FVector SocketLocWithOffsets =
					SocketLocalLoc +
					BaseGripSocketLocRaw +
					SprintIKLocRaw +
					WallMuzzleBlockSocketLocRaw +
					WallVeryCloseSocketLocRaw;
				const FQuat SocketRotWithOffsets = (
					SocketLocalQuat *
					WeaponValues.LeftHandGripSocketRotOffset.Quaternion() *
					SprintIKRotRaw.Quaternion() *
					WallMuzzleBlockSocketRotRaw.Quaternion() *
					WallVeryCloseSocketRotRaw.Quaternion()
				).GetNormalized();
				const FTransform SocketCompTransform(SocketRotWithOffsets, SocketLocWithOffsets);
				const FTransform GripOffset = SocketCompTransform.GetRelativeTransform(GunHandCompTransform);
				TargetLeftHandGripOffsetLoc = GripOffset.GetLocation();
				TargetLeftHandGripOffsetRot = GripOffset.Rotator();
				const bool bReloadPoseReleasing = !bIsReloading ||
					ViewModelReloadPoseAlpha < ViewModelProceduralRuntime.ReloadPoseAlpha;
				if (CurrentWeaponType == EWeaponType::Pistol && bReloadPoseReleasing && !bSuitPistolMovingAimReturn &&
					ViewModelReloadIKBlendAlpha > KINDA_SMALL_NUMBER)
				{
					// 재장전 IK가 줄어드는 동안 평가된 손목 회전에서 그립 방향을 이어감
					const int32 HandBoneIndex = ArmsMesh->GetBoneIndex(TEXT("hand_l"));
					if (HandBoneIndex != INDEX_NONE)
					{
						const FQuat AppliedHandRotation = ArmsMesh->GetBoneTransform(HandBoneIndex, FTransform::Identity).GetRotation();
						const FQuat AppliedGripRotation = GunHandCompTransform.InverseTransformRotation(AppliedHandRotation);
						float GripRecoveryAlpha = FMath::Clamp(DeltaSeconds * WeaponValues.ReloadBlendOutSpeed, 0.0f, 1.0f);
						if (CachedPresentation == EShooterPresentation::PreSuit && !bIsReloading &&
							bIsSprinting && !bIsFalling && !bIsSliding)
						{
							// 초반에는 손목 회전을 연속으로 유지하고 권총이 화면에서 빠질 때 Sprint 소켓을 따라감
							const float SprintGripWeight = FMath::SmoothStep(0.04f, 0.40f, LeftHandRuntimeSprintAlpha);
							GripRecoveryAlpha = FMath::Lerp(GripRecoveryAlpha, 1.0f, SprintGripWeight);
						}
						bUseSuitPistolAimGripRotation = CachedPresentation == EShooterPresentation::Suit &&
							bIsAiming && !bIsReloading && !bShouldMove && !bIsSprinting && !bIsEquipping &&
							!bIsSliding && !bIsFalling && !bIsDead && bEnableProceduralAim && bEnableProceduralAction &&
							!bSuitPistolReloadToDownAim && ViewModelSprintAlpha <= KINDA_SMALL_NUMBER &&
							WallOffsetAlpha <= KINDA_SMALL_NUMBER;
						if (bUseSuitPistolAimGripRotation)
						{
							// 조준 복귀 중에는 직전 그립 방향을 소켓으로 한 번만 보간한다.
							const float AimGripStep = 1.0f - FMath::Exp(
								-FMath::Max(WeaponValues.AimInterpSpeedIn, 0.0f) * DeltaSeconds);
							TargetLeftHandGripOffsetRot = FQuat::Slerp(
								ViewModelLeftHandGripOffsetRot.Quaternion(), GripOffset.GetRotation(), AimGripStep).Rotator();
						}
						else
						{
							TargetLeftHandGripOffsetRot = FQuat::Slerp(
								AppliedGripRotation, GripOffset.GetRotation(), GripRecoveryAlpha).Rotator();
						}
					}
				}
			}

			TargetLeftHandIKAlpha = LeftHandFirearmAlpha * LeftHandActionIKAlphaScale;
		}
	}

	ViewModelLeftHandIKLoc = FVector::ZeroVector;
	ViewModelLeftHandIKRot = FRotator::ZeroRotator;
	ViewModelLeftHandIKAlpha = TargetLeftHandIKAlpha;
	const float ActionIKBlendAlphaForTarget = FMath::Clamp(ViewModelReloadIKBlendAlpha, 0.0f, 1.0f);
	const bool bReturningFromActionIK =
		(ActionIKBlendAlphaForTarget > KINDA_SMALL_NUMBER || LeftHandActionReturnTimer > 0.0f);
	if (PreviousLeftHandActionIKAlpha > KINDA_SMALL_NUMBER && ActionIKBlendAlphaForTarget <= KINDA_SMALL_NUMBER)
	{
		LeftHandActionReturnTimer = 0.12f;
	}
	else
	{
		LeftHandActionReturnTimer = FMath::Max(LeftHandActionReturnTimer - DeltaSeconds, 0.0f);
	}
	const float LeftHandIKTargetBlendSpeed = bReturningFromActionIK
		? FMath::Max(WeaponValues.LeftHandIKTargetActionReturnBlendSpeed, 0.0f)
		: FMath::Max(WeaponValues.LeftHandIKTargetBlendSpeed, 0.0f);
	// 벽 단계는 각자의 알파로 이미 그립 타깃을 스무딩하고 있다. 여기서 또
	// 보간하면 벽 오프셋 복귀 중 왼손이 소켓을 늦게 따라가므로, 벽 단계가
	// 하나라도 활성일 때는 스냅한다
	const float WallGripStageAlpha = FMath::Max3(
		FMath::Max(WallOffsetAlpha, WallMuzzleBlockAlpha),
		WallVeryCloseAlpha,
		FMath::Max(WallHardStopAlpha, WallHardStopSafetyAlpha)
	);
	const bool bWallGripSnap = WallGripStageAlpha > KINDA_SMALL_NUMBER && !bReturningFromActionIK;
	const bool bDiagnosticGripSnap = CachedShooterCharacter && CachedShooterCharacter->IsLocallyControlled() &&
		(OutlierFirstPickup::GetMode() & 4) != 0;
	if (!bLeftHandIKSocketValid || LeftHandIKTargetBlendSpeed <= 0.0f || bWallGripSnap || bDiagnosticGripSnap)
	{
		ViewModelLeftHandGripOffsetLoc = TargetLeftHandGripOffsetLoc;
		ViewModelLeftHandGripOffsetRot = TargetLeftHandGripOffsetRot;
	}
	else if (bSuitPistolMovingAimReturn)
	{
		// 움직이는 조준 복귀에서는 같은 소켓과 진행률로 손 위치와 손목 회전을 넘김
		const float GripStep = FMath::Clamp(DeltaSeconds * LeftHandIKTargetBlendSpeed, 0.0f, 1.0f);
		ViewModelLeftHandGripOffsetLoc = FMath::Lerp(ViewModelLeftHandGripOffsetLoc, TargetLeftHandGripOffsetLoc, GripStep);
		ViewModelLeftHandGripOffsetRot = FQuat::Slerp(
			ViewModelLeftHandGripOffsetRot.Quaternion(), TargetLeftHandGripOffsetRot.Quaternion(), GripStep).Rotator();
	}
	else
	{
		ViewModelLeftHandGripOffsetLoc = FMath::VInterpTo(
			ViewModelLeftHandGripOffsetLoc,
			TargetLeftHandGripOffsetLoc,
			DeltaSeconds,
			LeftHandIKTargetBlendSpeed
		);
		ViewModelLeftHandGripOffsetRot = bUseSuitPistolAimGripRotation ? TargetLeftHandGripOffsetRot : FMath::RInterpTo(
			ViewModelLeftHandGripOffsetRot,
			TargetLeftHandGripOffsetRot,
			DeltaSeconds,
			LeftHandIKTargetBlendSpeed
		);
	}

	ViewModelMovementLoc = ViewModelSprintPoseLoc;
	ViewModelMovementRot = ViewModelSprintPoseRot;
}

float UShooterFirstPersonAnimInstance::GetReloadAdjustedSprintAlpha(float EasedSprintAlpha) const
{
	if (bIsReloading && CurrentWeaponType == EWeaponType::Pistol && CachedPresentation == EShooterPresentation::PreSuit &&
		WorkwearSprintReloadAlpha >= 0.0f)
	{
		return WorkwearSprintReloadAlpha;
	}
	if (CurrentWeaponType == EWeaponType::Rifle && SuitReloadEntry.bActive)
	{
		const float Progress = FMath::SmoothStep(0.0f, RifleReloadEntryDuration, SuitReloadEntry.Elapsed);
		return SuitReloadEntry.StartAppliedSprint * (1.0f - Progress);
	}
	const float ReloadSprintScale = GetReloadSprintPoseScale();
	const float SprintAlpha = EasedSprintAlpha * ReloadSprintScale;
	if (CurrentWeaponType == EWeaponType::Pistol && CachedPresentation == EShooterPresentation::PreSuit &&
		bEnableProceduralSprint && bWorkwearManualReload && bIsSprinting && !bIsReloading && !bIsAiming &&
		WorkwearReloadStartAimAlpha <= KINDA_SMALL_NUMBER && ViewModelReloadIKBlendAlpha > KINDA_SMALL_NUMBER &&
		CachedShooterCharacter && !CachedShooterCharacter->IsAimInputHeld())
	{
		// 완화 전 Sprint 가중치를 섞어 복귀 초반에는 자세를 조금 먼저 올리고 중간의 급한 증가를 줄임
		// 팔과 총이 같은 곡선을 쓰고, Sprint 자세가 거의 복원되면 기존 곡선으로 합류
		const float JoinAlpha = FMath::SmoothStep(WorkwearReloadSprintReturnJoinStart, WorkwearReloadSprintReturnJoinEnd, SprintAlpha);
		return FMath::Lerp(SprintAlpha, ViewModelSprintAlpha * ReloadSprintScale, WorkwearReloadSprintReturnEaseWeight * (1.0f - JoinAlpha));
	}
	return SprintAlpha;
}

float UShooterFirstPersonAnimInstance::GetReloadSprintPoseScale() const
{
	if (CurrentWeaponType == EWeaponType::Pistol && CachedPresentation == EShooterPresentation::PreSuit &&
		bIsReloading && ViewModelReloadPoseAlpha >= ViewModelProceduralRuntime.ReloadPoseAlpha)
	{
		// 재장전 자세가 적용될 때 손과 함께 Sprint 자세를 풀어 줌
		return 1.0f - FMath::Clamp(ViewModelReloadIKBlendAlpha, 0.0f, 1.0f);
	}

	// 실제 Run과 SprintAlpha는 유지한다. Reload 포즈와 늦게 복귀하는 손 IK가
	// 모두 빠진 만큼만 무기 내리기/왼손 Sprint 소켓을 함께 복원한다.
	return 1.0f - FMath::Clamp(FMath::Max(ViewModelReloadPoseAlpha, ViewModelReloadIKBlendAlpha), 0.0f, 1.0f);
}

// 프레임마다 계산해 둔 개별 알파/오프셋들을 ABP가 소비하는 런타임 구조체
// (ViewModelProceduralRuntime) 하나로 합성한다
void UShooterFirstPersonAnimInstance::UpdateFirstPersonProceduralRuntime(float DeltaSeconds)
{
	if (!CurrentProceduralValues || !IsFirstPersonProceduralEnabled(bEnableProceduralAnimation))
	{
		ViewModelProceduralRuntime = FFirstPersonProceduralAnimRuntime();
		RifleLeftArmSprintAlpha = 0.0f;
		bPistolSprintAimHandoffActive = false;
		bSuitPistolReloadToDownAim = false;
		bSuitPistolManualReload = false;
		bSuitPistolLevelReloadAimHandoff = false;
		ViewModelLeftHandActionReturnGripOffsetLoc = FVector::ZeroVector;
		ViewModelLeftHandActionReturnGripOffsetRot = FRotator::ZeroRotator;
		LastLeftHandActionGripOffsetLoc = FVector::ZeroVector;
		LastLeftHandActionGripOffsetRot = FRotator::ZeroRotator;
		PreviousLeftHandActionIKAlpha = 0.0f;
		LeftHandActionReturnTimer = 0.0f;
		return;
	}

	const FWeaponValues& WeaponValues = CurrentProceduralValues->WeaponValues;
	const bool bCanUseMeleeAttackOffset = CachedShooterCharacter &&
		CurrentWeaponType == EWeaponType::Melee && !bIsDead && !bIsEquipping &&
		bEnableProceduralAction;
	const ECombatState MeleeCombatState = CachedShooterCharacter
		? CachedShooterCharacter->GetCombatState() : ECombatState::Idle;
	// 타격 Notify 구간만이 아니라 준비/복귀를 포함한다. 취소되거나 몽타주가 끝나면 보정을 해제한다.
	const bool bMeleeAttackOffsetActive = bCanUseMeleeAttackOffset &&
		(MeleeCombatState == ECombatState::Attack || MeleeCombatState == ECombatState::Recovery) &&
		IsMontageInProceduralActionWindow(CachedShooterCharacter->GetFirstPersonMeleeAttackMontage(), 0.0f);
	const float MeleeAttackBlendSpeed = bMeleeAttackOffsetActive
		? WeaponValues.MeleeAttackBlendInSpeed : WeaponValues.MeleeAttackBlendOutSpeed;
	ViewModelProceduralRuntime.MeleeAttackAlpha = bCanUseMeleeAttackOffset
		? FMath::FInterpTo(ViewModelProceduralRuntime.MeleeAttackAlpha,
			bMeleeAttackOffsetActive ? 1.0f : 0.0f, DeltaSeconds, FMath::Max(MeleeAttackBlendSpeed, 0.0f))
		: 0.0f;
	ViewModelProceduralRuntime.MeleeAttackOffsetLoc = bCanUseMeleeAttackOffset
		? WeaponValues.MeleeAttackOffsetLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.MeleeAttackOffsetRot = bCanUseMeleeAttackOffset
		? WeaponValues.MeleeAttackOffsetRot : FRotator::ZeroRotator;

	const float RawSprintAlphaForAim = bEnableProceduralSprint
		? GetEasedAlpha(ViewModelSprintAlpha, WeaponValues.SprintAlphaEaseStrength)
		: 0.0f;
	const float SprintToAimGateAlpha = FMath::GetMappedRangeValueClamped(
		FVector2D(WeaponValues.SprintToAimGateStartSprintAlpha, WeaponValues.SprintToAimGateEndSprintAlpha),
		FVector2D(0.0f, 1.0f),
		RawSprintAlphaForAim
	);
	float RuntimeAimAlpha = bEnableProceduralAim ? ViewModelAimAlpha * SprintToAimGateAlpha : 0.0f;
	const float RuntimeReloadAimAlpha = bEnableProceduralAim ? ReloadAimAlpha * SprintToAimGateAlpha : 0.0f;
	const bool bIsPistol = CurrentWeaponType == EWeaponType::Pistol;
	const bool bCanBlendWeaponAimWithSprint = bEnableProceduralAim && bEnableProceduralLeftHandIK &&
		!bIsReloading && !bIsEquipping && !bIsSliding && !bIsFalling && !bIsDead;
	const bool bCanBlendPistolAimWithSprint = bIsPistol && bCanBlendWeaponAimWithSprint;
	constexpr float PistolFullPitchBlendDegrees = 20.0f;
	float PistolLookUpAlpha = bCanBlendPistolAimWithSprint
		? FMath::SmoothStep(0.0f, PistolFullPitchBlendDegrees, AimPitch) : 0.0f;
	if (bCanBlendPistolAimWithSprint && CachedShooterCharacter && CachedShooterCharacter->IsLocallyControlled())
	{
		// 카메라 갱신 전이라도 위를 보는 로컬 입력이 들어오면 Sprint 자세를 유지하기 시작함
		// 카메라 기준 해제는 유지하고 ADS가 적용되기 시작하면 입력 선행 보정을 줄임
		const float ControlPitch = FRotator::NormalizeAxis(CachedShooterCharacter->GetControlRotation().Pitch);
		const float ControlLookUpAlpha = FMath::SmoothStep(0.0f, PistolFullPitchBlendDegrees, ControlPitch);
		PistolLookUpAlpha += FMath::Max(0.0f, ControlLookUpAlpha - PistolLookUpAlpha) * (1.0f - SprintToAimGateAlpha);
	}
	const float PreviousRuntimeAimAlpha = ViewModelProceduralRuntime.AimAlpha;
	const float PreviousRuntimeSprintAlpha = ViewModelProceduralRuntime.SprintAlpha;
	const bool bCanBlendRifleSprintToAim = CurrentWeaponType == EWeaponType::Rifle && bCanBlendWeaponAimWithSprint;
	const bool bCanBlendRifleSprintPose = bCanBlendRifleSprintToAim &&
		bEnableProceduralSprint && CachedPresentation == EShooterPresentation::Suit;
	const bool bRifleWantsAim = CachedShooterCharacter && CachedShooterCharacter->WantsToAim();
	const UShooterCharacterMovementComponent* RifleMovement = bCanBlendRifleSprintPose && CachedShooterCharacter
		? Cast<UShooterCharacterMovementComponent>(CachedShooterCharacter->GetCharacterMovement()) : nullptr;
	const bool bRifleHasSprintIntent = RifleMovement && bShouldMove && RifleMovement->GetSprintInputIntent();
	const bool bRifleReturningToSprint = bCanBlendRifleSprintPose && !bRifleWantsAim &&
		(bIsSprinting || bRifleHasSprintIntent || bRifleSprintAimPoseHandoff) &&
		PreviousRuntimeAimAlpha > KINDA_SMALL_NUMBER;
	// 적용된 ADS 자세가 화면에 남아 있으면 복귀 블렌드를 시작
	const bool bStartPistolSprintReturn = !bWasSprinting &&
		PreviousRuntimeAimAlpha > FMath::Max(WeaponValues.AimToSprintGateEndAimAlpha, KINDA_SMALL_NUMBER);
	const float PistolLookDownAimAlpha = bCanBlendPistolAimWithSprint && !bIsSprinting
		? FMath::SmoothStep(0.0f, PistolFullPitchBlendDegrees, -AimPitch)
		: 0.0f;
	const bool bStartPistolLookDownAim = bWasSprinting && bIsAiming && PistolLookDownAimAlpha > KINDA_SMALL_NUMBER;
	// 재장전 IK가 대부분 줄어든 뒤의 조준 입력에도 Sprint 자세가 크게 남아 있을 수 있음
	const bool bCanStartReloadToAimHandoff = ViewModelReloadIKBlendAlpha > 0.1f ||
		(ViewModelReloadIKBlendAlpha > 0.004f && PreviousRuntimeSprintAlpha > SuitPistolReloadToAimCatchUpFullSprintAlpha);
	bSuitPistolReloadToDownAim = bCanBlendPistolAimWithSprint && bEnableProceduralAction && bEnableProceduralSprint &&
		CachedPresentation == EShooterPresentation::Suit &&
		(bSuitPistolReloadToDownAim || (bStartPistolLookDownAim && bCanStartReloadToAimHandoff));
	// 재장전 뒤 수평 조준에서도 실제 ADS가 들어오기 전에 Sprint 자세가 급하게 빠질 수 있음
	const bool bWorkwearLevelReloadAim = bEnableProceduralAction && bEnableProceduralSprint &&
		CachedPresentation == EShooterPresentation::PreSuit && bIsAiming && bCanStartReloadToAimHandoff &&
		FMath::IsNearlyZero(AimPitch, PistolLevelAimToleranceDegrees);
	const bool bPistolEnteringAim = bCanBlendPistolAimWithSprint && !bIsSprinting &&
		(bPistolSprintAimHandoffActive || bStartPistolLookDownAim || (bWasSprinting && bWorkwearLevelReloadAim));
	const bool bPistolInterruptedDownAim = bPistolEnteringAim && bStartPistolSprintReturn &&
		PistolLookDownAimAlpha > KINDA_SMALL_NUMBER && ViewModelProceduralRuntime.bIsAiming && !bIsAiming &&
		RuntimeAimAlpha < PreviousRuntimeAimAlpha - KINDA_SMALL_NUMBER;
	const bool bPistolReturningToSprint = bCanBlendPistolAimWithSprint && bIsSprinting && !bIsAiming &&
		(bPistolSprintAimHandoffActive || bStartPistolSprintReturn);
	const bool bSuitPistolDownAimHandoff = bCanBlendPistolAimWithSprint && AimPitch < 0.0f &&
		CachedPresentation == EShooterPresentation::Suit && !bSuitPistolReloadToDownAim;
	const bool bSuitPistolReversingHandoff = bSuitPistolDownAimHandoff && bPistolSprintAimHandoffActive &&
		!bIsAiming && PreviousRuntimeSprintAlpha > KINDA_SMALL_NUMBER;
	bPistolSprintAimHandoffActive = false;
	const float UnfilteredAimAlpha = RuntimeAimAlpha;
	if (bPistolReturningToSprint)
	{
		// 화면에 적용된 ADS 자세가 Sprint 전환 조건으로 인해 더 빨리 풀리지 않도록 유지
		const float AimReleaseAlpha = FMath::FInterpTo(
			PreviousRuntimeAimAlpha, 0.0f, DeltaSeconds, WeaponValues.AimInterpSpeedOut);
		RuntimeAimAlpha = FMath::Max(RuntimeAimAlpha, AimReleaseAlpha);
	}
	if (bSuitPistolReversingHandoff)
	{
		// 짧은 조준 입력은 손이 아직 Sprint 자세를 따라가는 중에 끝날 수 있음
		RuntimeAimAlpha = FMath::Max(RuntimeAimAlpha, FMath::FInterpConstantTo(
			PreviousRuntimeAimAlpha, 0.0f, DeltaSeconds, SuitPistolReloadToAimBlendSpeed));
	}
	if (bRifleReturningToSprint)
	{
		// 조준 해제 입력이 Sprint 이동의 첫 갱신보다 먼저 들어올 수 있음
		const float AimReleaseAlpha = FMath::FInterpConstantTo(
			PreviousRuntimeAimAlpha, 0.0f, DeltaSeconds, RifleSprintToAimPoseBlendSpeed);
		RuntimeAimAlpha = FMath::Max(RuntimeAimAlpha, AimReleaseAlpha);
	}
	constexpr float ReloadAimReturnEndAlpha = 0.9f;
	// 재장전 IK가 일반 그립으로 복귀하는 동안에는 수평 조준에도 ADS 보간을 적용
	const bool bRifleReturningToAimAfterReload = ViewModelReloadIKBlendAlpha > KINDA_SMALL_NUMBER;
	if (bCanBlendRifleSprintPose && bIsAiming && !bShouldMove && !bIsSprinting &&
		!bRifleSprintAimPoseHandoff && PreviousRuntimeSprintAlpha <= KINDA_SMALL_NUMBER &&
		(AimPitch < 0.0f || bRifleReturningToAimAfterReload) && WallOffsetAlpha <= KINDA_SMALL_NUMBER &&
		WeaponValues.AimInterpSpeedIn > 0.0f && RuntimeAimAlpha > PreviousRuntimeAimAlpha)
	{
		float AimBlendSpeed = WeaponValues.AimInterpSpeedIn;
		float PreviousAimProgress = PreviousRuntimeAimAlpha;
		const bool bEaseReloadAimReturn = bRifleReturningToAimAfterReload && AimPitch >= 0.0f;
		if (bEaseReloadAimReturn)
		{
			// 초반에 그립이 급하게 당겨지지 않도록 진행값을 제곱하고, ADS 90% 도달 시간은 맞춤
			PreviousAimProgress = FMath::Sqrt(PreviousRuntimeAimAlpha);
			AimBlendSpeed *= FMath::Loge(1.0f - FMath::Sqrt(ReloadAimReturnEndAlpha)) /
				FMath::Loge(1.0f - ReloadAimReturnEndAlpha);
		}
		const float AimStep = 1.0f - FMath::Exp(-AimBlendSpeed * DeltaSeconds);
		const float AimProgress = FMath::Lerp(PreviousAimProgress, 1.0f, AimStep);
		RuntimeAimAlpha = FMath::Min(RuntimeAimAlpha, bEaseReloadAimReturn ? FMath::Square(AimProgress) : AimProgress);
	}
	const float TargetAimAlpha = RuntimeAimAlpha;
	float SprintReleaseWeight = 0.0f;
	if (bSuitPistolReloadToDownAim)
	{
		// Sprint 자세가 풀리는 후반에 ADS 반영 속도를 점진적으로 높임
		SprintReleaseWeight = 1.0f - FMath::SmoothStep(SuitPistolReloadToAimCatchUpFullSprintAlpha,
			SuitPistolReloadToAimCatchUpStartSprintAlpha, PreviousRuntimeSprintAlpha);
		const float AimBlendSpeed = bIsAiming && TargetAimAlpha > PreviousRuntimeAimAlpha
			? FMath::Lerp(SuitPistolReloadToAimBlendSpeed, SuitPistolReloadToAimCatchUpSpeed, SprintReleaseWeight)
			: SuitPistolReloadToAimBlendSpeed;
		RuntimeAimAlpha = FMath::FInterpConstantTo(
			PreviousRuntimeAimAlpha, TargetAimAlpha, DeltaSeconds, AimBlendSpeed);
	}
	const bool bSuitPistol = bIsPistol && CachedPresentation == EShooterPresentation::Suit;
	const bool bSmoothPistolAutoReloadAim = bIsPistol &&
		(bSuitPistol || CachedPresentation == EShooterPresentation::PreSuit) &&
		bIsAiming && bCanBlendPistolAimWithSprint && CachedShooterCharacter &&
		CachedShooterCharacter->IsAimInputHeld() && WallOffsetAlpha <= KINDA_SMALL_NUMBER &&
		GetProxyOnGameThread<FShooterFirstPersonAnimProxy>().HasActivePistolAutoReloadGrip();
	if (bSmoothPistolAutoReloadAim && RuntimeAimAlpha > PreviousRuntimeAimAlpha)
	{
		// Sprint 자세가 풀릴 때 총과 왼손 그립에 같은 ADS 알파를 적용함
		RuntimeAimAlpha = GetPistolAutoReloadAimAlpha(
			PreviousRuntimeAimAlpha, RuntimeAimAlpha, DeltaSeconds, bSuitPistol);
	}
	// 실제 적용된 ADS 블렌드를 기준으로 Sprint 자세를 줄여 조준 의도가 먼저 들어오는 구간을 처리
	const float AppliedAimWeight = bRifleReturningToSprint ? 1.0f : FMath::Max(PistolLookUpAlpha, PistolLookDownAimAlpha);
	const float AimAlphaForSprintGate = FMath::Lerp(ViewModelAimAlpha, RuntimeAimAlpha, AppliedAimWeight);
	const float AimToSprintGateAlpha = FMath::GetMappedRangeValueClamped(
		FVector2D(WeaponValues.AimToSprintGateStartAimAlpha, WeaponValues.AimToSprintGateEndAimAlpha),
		FVector2D(0.0f, 1.0f),
		bEnableProceduralAim ? FMath::Clamp(AimAlphaForSprintGate, 0.0f, 1.0f) : 0.0f
	);
	const float ClampedAimAlpha = FMath::Clamp(RuntimeAimAlpha, 0.0f, 1.0f);
	// 조준 복귀와 Sprint 게이트는 기존 알파를 사용하고, 재장전 진입 중 화면 자세만 인계한다.
	const float SuitAutoReloadAimAlpha = bIsReloading && CachedShooterCharacter && CachedShooterCharacter->IsAimInputHeld()
		? SuitReloadEntry.StartAutoAim * (1.0f -
			FMath::SmoothStep(0.0f, WorkwearPistolReloadEntryDuration, SuitReloadEntry.Elapsed))
		: 0.0f;
	const float ReloadEntryAimAlpha = FMath::Max(WorkwearReloadAimAlpha, SuitAutoReloadAimAlpha);
	float RenderedAimAlpha = ReloadEntryAimAlpha > RuntimeAimAlpha &&
		ResolveWallAimBreakAlpha(&WeaponValues) <= KINDA_SMALL_NUMBER
		? ReloadEntryAimAlpha : RuntimeAimAlpha;
	const bool bCanEaseReloadAimReturn = CurrentWeaponType == EWeaponType::Pistol &&
		CachedPresentation == EShooterPresentation::PreSuit && CachedShooterCharacter &&
		bEnableProceduralAim && bEnableProceduralAction && !bIsEquipping && !bIsDead;
	if (bIsReloading)
	{
		bWorkwearReloadAimReturn = bCanEaseReloadAimReturn && !bShouldMove && !bIsSprinting &&
			RawSprintAlphaForAim <= KINDA_SMALL_NUMBER && CachedShooterCharacter->WantsToAim();
	}
	else
	{
		bWorkwearReloadAimReturn = bWorkwearReloadAimReturn && bCanEaseReloadAimReturn &&
			RenderedAimAlpha > KINDA_SMALL_NUMBER && RenderedAimAlpha < ReloadAimReturnEndAlpha;
		if (bWorkwearReloadAimReturn && !bSmoothPistolAutoReloadAim)
		{
			// 조준을 유지한 재장전 직후에는 총이 움직이기 시작하는 속도를 낮추고 ADS 90%에서 기존 자세에 합류한다.
			const float Remaining = 1.0f - RenderedAimAlpha / ReloadAimReturnEndAlpha;
			RenderedAimAlpha *= 1.0f - FMath::Square(Remaining);
		}
	}
	const float AimMidpointAlpha = (bEnableProceduralLeftHandIK && ViewModelLeftHandIKAlpha > KINDA_SMALL_NUMBER)
		? 0.0f
		: FMath::Sin(FMath::Clamp(RenderedAimAlpha, 0.0f, 1.0f) * PI);
	const FVector AimMidpointOffset = bIsAiming ? WeaponValues.AimMidpointOffsetIn : WeaponValues.AimMidpointOffsetOut;
	const FVector RuntimeAimPoseLoc = ViewModelAimPoseLoc + (AimMidpointOffset * AimMidpointAlpha);
	const FRotator RuntimeAimPoseRot = ViewModelAimPoseRot;

	ViewModelProceduralRuntime.HipPoseLoc = bEnableProceduralHip ? ViewModelHipPoseLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.HipPoseRot = bEnableProceduralHip ? ViewModelHipPoseRot : FRotator::ZeroRotator;
	ViewModelProceduralRuntime.AimPoseLoc = bEnableProceduralAim ? RuntimeAimPoseLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.AimPoseRot = bEnableProceduralAim ? RuntimeAimPoseRot : FRotator::ZeroRotator;
	ViewModelProceduralRuntime.AimAlpha = RenderedAimAlpha;
	ViewModelProceduralRuntime.ReloadAimAlpha = RuntimeReloadAimAlpha;

	const bool bSuppressMeleeSlideDetail = CurrentWeaponType == EWeaponType::Melee && bIsSliding;
	ViewModelProceduralRuntime.IdleIntensity = bEnableProceduralIdle && !bSuppressMeleeSlideDetail ? ViewModelIdleIntensity : 0.0f;
	ViewModelProceduralRuntime.LeanRot = bEnableProceduralMovement ? ViewModelLeanRot : FRotator::ZeroRotator;
	ViewModelProceduralRuntime.LeanAlpha = bEnableProceduralMovement ? ViewModelLeanAlpha : 0.0f;

	const float WeaponPoseAlpha = FMath::Clamp(ViewModelWeaponPoseAlpha, 0.0f, 1.0f);
	const float WeaponDetailStart = FMath::Clamp(WeaponDetailAlphaStart, 0.0f, 1.0f);
	const float WeaponDetailEnd = FMath::Max(FMath::Clamp(WeaponDetailAlphaEnd, 0.0f, 1.0f), WeaponDetailStart + KINDA_SMALL_NUMBER);
	const float RawWeaponDetailAlpha = FMath::GetMappedRangeValueClamped(
		FVector2D(WeaponDetailStart, WeaponDetailEnd),
		FVector2D(0.0f, 1.0f),
		WeaponPoseAlpha
	);
	const float WeaponDetailAlpha = GetEasedAlpha(RawWeaponDetailAlpha, WeaponValues.WeaponDetailAlphaEaseStrength);
	const float EquipDetailAlpha = FMath::Clamp(ViewModelWeaponEquipDetailAlpha, 0.0f, 1.0f);
	const float SprintExitDetailAlpha = FMath::Clamp(ViewModelSprintExitDetailAlpha, 0.0f, 1.0f);
	const float DetailRecoveryAlpha = EquipDetailAlpha * SprintExitDetailAlpha;
	const float NonSprintProceduralAlpha = FMath::Clamp(ViewModelNonSprintProceduralAlpha, 0.0f, 1.0f) * DetailRecoveryAlpha;

	const bool bUseFirearmProcedural =
		CurrentWeaponType == EWeaponType::Rifle ||
		CurrentWeaponType == EWeaponType::Pistol;
	const bool bUseMeleeProcedural = CurrentWeaponType == EWeaponType::Melee;

	const float FirearmAlpha = bUseFirearmProcedural ? WeaponDetailAlpha : 0.0f;
	const float SharedWeaponAlpha = (bUseFirearmProcedural || bUseMeleeProcedural) ? WeaponDetailAlpha : 0.0f;
	const float FirearmMinorProceduralAlpha = FirearmAlpha * NonSprintProceduralAlpha;
	const float SharedMinorProceduralAlpha = bSuppressMeleeSlideDetail ? 0.0f : SharedWeaponAlpha * NonSprintProceduralAlpha;
	const float MeleeMinorProceduralAlpha = bUseMeleeProcedural ? SharedMinorProceduralAlpha : 0.0f;
	const float RawSprintAlpha = RawSprintAlphaForAim;
	const float ReloadPoseAlpha = bEnableProceduralAction ? FMath::Clamp(ViewModelReloadPoseAlpha, 0.0f, 1.0f) : 0.0f;
	const float ReloadCrossfadeAlpha = ReloadPoseAlpha;
	// 적용된 Sprint 자세를 기준으로 재장전 그립 가중치를 계산해 조준 해제 시 급복귀를 방지
	const float ReloadIKCrossfadeAlpha = bEnableProceduralAction
		? FMath::Clamp(ViewModelReloadIKBlendAlpha, 0.0f, 1.0f) * (1.0f - SprintReleaseWeight * SuitPistolReloadToAimGripRecoveryFraction)
		: 0.0f;
	const ARangedWeaponBase* ReloadingWeapon = WorkwearReloadAimAlpha > KINDA_SMALL_NUMBER
		? Cast<ARangedWeaponBase>(CurrentWeapon) : nullptr;
	const float EmptyReloadAimGripHold = ReloadingWeapon && ReloadingWeapon->GetCurrentAmmo() == 0
		? WorkwearReloadAimAlpha : 0.0f;
	const bool bRecoverWorkwearAimGrip = bIsPistol &&
		CachedPresentation == EShooterPresentation::PreSuit && bEnableProceduralAim &&
		!bIsReloading && !bIsEquipping && !bIsSliding && !bIsFalling && !bIsDead;
	float AppliedLeftHandReloadIKAlpha = ReloadIKCrossfadeAlpha *
		GetWorkwearEmptyReloadGripReleaseScale(EmptyReloadAimGripHold);
	const bool bSuitPistolReturningToAim = bIsPistol &&
		CachedPresentation == EShooterPresentation::Suit && bIsAiming && !bIsReloading && !bIsEquipping &&
		!bIsSprinting && !bIsFalling && !bIsSliding && !bIsDead &&
		!bSuitPistolReloadToDownAim && (bShouldMove || ViewModelSprintAlpha <= KINDA_SMALL_NUMBER) &&
		WallOffsetAlpha <= KINDA_SMALL_NUMBER;
	if (bSuitPistolReturningToAim && AppliedLeftHandReloadIKAlpha > ReloadPoseAlpha)
	{
		// ADS가 자리 잡을수록 재장전 자세와 그립의 가중치를 같은 잔여량으로 맞춤
		AppliedLeftHandReloadIKAlpha = FMath::Lerp(
			AppliedLeftHandReloadIKAlpha, ReloadPoseAlpha, ClampedAimAlpha);
	}
	if (bRecoverWorkwearAimGrip)
	{
		const float SprintAimWeight = GetWorkwearReloadSprintAimWeight(AimPitch, ViewModelSprintAlpha);
		AppliedLeftHandReloadIKAlpha = GetWorkwearAimReturnReloadIKAlpha(
			AppliedLeftHandReloadIKAlpha, ReloadIKCrossfadeAlpha, ClampedAimAlpha, SprintAimWeight);
	}
	const float WallActionAlpha = FMath::Clamp(FMath::Max(ReloadCrossfadeAlpha,
		bEnableProceduralAction && bIsEquipping ? 1.0f : 0.0f), 0.0f, 1.0f);
	const float WallActionPoseScale = FMath::Lerp(
		1.0f,
		FMath::Clamp(WeaponValues.WallActionPoseScale, 0.0f, 1.0f),
		WallActionAlpha
	);
	const float WallActionLeftHandScale = FMath::Lerp(
		1.0f,
		FMath::Clamp(WeaponValues.WallActionLeftHandScale, 0.0f, 1.0f),
		WallActionAlpha
	);
	const float SlidePoseAlpha = bEnableProceduralAction ? FMath::Clamp(ViewModelSlidePoseAlpha, 0.0f, 1.0f) : 0.0f;
	float RuntimeSprintAlpha = GetReloadAdjustedSprintAlpha(RawSprintAlpha) * FirearmAlpha * AimToSprintGateAlpha;
	if (bPistolReturningToSprint)
	{
		// 완화 곡선과 ADS 전환 조건이 같은 프레임에서 Sprint 자세를 함께 높일 수 있음
		const float SprintReturnAlpha = FMath::FInterpTo(
			PreviousRuntimeSprintAlpha, 1.0f, DeltaSeconds, WeaponValues.SprintInterpSpeedIn);
		bPistolSprintAimHandoffActive = RuntimeSprintAlpha > SprintReturnAlpha + KINDA_SMALL_NUMBER ||
			RuntimeAimAlpha > UnfilteredAimAlpha + KINDA_SMALL_NUMBER;
		RuntimeSprintAlpha = FMath::Min(RuntimeSprintAlpha, SprintReturnAlpha);
		if (bSuitPistolReversingHandoff)
		{
			RuntimeSprintAlpha = FMath::Max(RuntimeSprintAlpha, PreviousRuntimeSprintAlpha);
		}
	}
	else if (bPistolInterruptedDownAim)
	{
		// 이동 상태가 바뀌기 한 프레임 전에 조준이 풀릴 수 있음
		const float SprintReleaseAlpha = FMath::FInterpTo(
			PreviousRuntimeSprintAlpha, RuntimeSprintAlpha, DeltaSeconds, WeaponValues.SprintInterpSpeedOut);
		bPistolSprintAimHandoffActive = SprintReleaseAlpha > RuntimeSprintAlpha + KINDA_SMALL_NUMBER ||
			(bSuitPistolReversingHandoff && RuntimeAimAlpha > UnfilteredAimAlpha + KINDA_SMALL_NUMBER);
		RuntimeSprintAlpha = FMath::Max(RuntimeSprintAlpha, SprintReleaseAlpha);
	}
	else if (bPistolEnteringAim)
	{
		// 조준으로 넘어갈 때 화면에 적용된 Sprint 자세에서 이어감
		const float SprintTarget = FMath::Min(PreviousRuntimeSprintAlpha, RuntimeSprintAlpha);
		float SprintReleaseSpeed = WeaponValues.SprintInterpSpeedOut;
		if (bIsAiming && !bIsReloading && CachedPresentation == EShooterPresentation::PreSuit &&
			ViewModelReloadIKBlendAlpha > KINDA_SMALL_NUMBER &&
			WorkwearReloadStartAimAlpha <= KINDA_SMALL_NUMBER &&
			FMath::IsNearlyZero(AimPitch, PistolLevelAimToleranceDegrees))
		{
			// 수평 조준이 올라오는 중간에는 Sprint 해제까지 겹쳐 총이 화면 중앙으로 급하게 들어옴
			// 두 자세가 섞이는 구간만 늦추고 조준이 완료될수록 기존 Sprint 해제 속도로 복귀
			const float AimOverlap = 4.0f * ClampedAimAlpha * (1.0f - ClampedAimAlpha);
			SprintReleaseSpeed *= 1.0f - WorkwearReloadSprintAimMaxReleaseSlowdown * AimOverlap;
		}
		const float SprintReentryAlpha = FMath::FInterpConstantTo(
			PreviousRuntimeSprintAlpha, SprintTarget, DeltaSeconds, SprintReleaseSpeed);
		// ADS가 아직 가려진 동안에는 Sprint 목표값과 적용값이 잠시 일치해도 인계를 유지
		const bool bAimStillGated = bIsAiming && (PistolLookDownAimAlpha > KINDA_SMALL_NUMBER || bWorkwearLevelReloadAim) &&
			SprintToAimGateAlpha < 1.0f - KINDA_SMALL_NUMBER && SprintReentryAlpha > KINDA_SMALL_NUMBER;
		bPistolSprintAimHandoffActive = bAimStillGated ||
			!FMath::IsNearlyEqual(SprintReentryAlpha, RuntimeSprintAlpha, KINDA_SMALL_NUMBER);
		// 화면의 ADS 자세가 적용되기 시작하면 추가 Sprint 기여도를 줄임
		RuntimeSprintAlpha = FMath::Lerp(
			SprintReentryAlpha, RuntimeSprintAlpha, PistolLookDownAimAlpha * (1.0f - AimToSprintGateAlpha));
		if (bSuitPistolDownAimHandoff && bIsAiming && PistolLookDownAimAlpha > KINDA_SMALL_NUMBER)
		{
			// Sprint 원본 알파 감소와 ADS 전환 조건이 같은 프레임에서 Sprint 자세를 함께 줄일 수 있음
			const float AppliedSprint = FMath::FInterpConstantTo(
				PreviousRuntimeSprintAlpha, RuntimeSprintAlpha, DeltaSeconds, SuitPistolReloadToAimBlendSpeed);
			bPistolSprintAimHandoffActive |= AppliedSprint > RuntimeSprintAlpha + KINDA_SMALL_NUMBER;
			RuntimeSprintAlpha = FMath::Max(RuntimeSprintAlpha, AppliedSprint);
		}
	}
	if (bSuitPistolReloadToDownAim)
	{
		// 재장전 IK가 팔에 남아 있는 동안 Sprint 자세 변화 속도를 제한
		const float SprintTarget = RuntimeSprintAlpha;
		const float SprintBlendSpeed = !bIsAiming && SprintTarget > PreviousRuntimeSprintAlpha
			? SuitPistolReloadAimReleaseSprintBlendSpeed : SuitPistolReloadToAimBlendSpeed;
		RuntimeSprintAlpha = FMath::FInterpConstantTo(
			PreviousRuntimeSprintAlpha, SprintTarget, DeltaSeconds, SprintBlendSpeed);
		bSuitPistolReloadToDownAim = !FMath::IsNearlyEqual(RuntimeSprintAlpha, SprintTarget, KINDA_SMALL_NUMBER) ||
			!FMath::IsNearlyEqual(RuntimeAimAlpha, TargetAimAlpha, KINDA_SMALL_NUMBER) ||
			ViewModelReloadIKBlendAlpha > 0.004f;
	}
	const bool bStartSuitPistolLevelReloadAim = bSuitPistolManualReload && bCanStartReloadToAimHandoff &&
		bWasSprinting && !bIsSprinting && bIsAiming && FMath::IsNearlyZero(AimPitch, PistolLevelAimToleranceDegrees);
	bSuitPistolLevelReloadAimHandoff = bCanBlendPistolAimWithSprint && bEnableProceduralAction &&
		bEnableProceduralSprint && CachedPresentation == EShooterPresentation::Suit &&
		bIsAiming && !bIsSprinting && !bSuitPistolReloadToDownAim &&
		(bSuitPistolLevelReloadAimHandoff || bStartSuitPistolLevelReloadAim);
	if (bSuitPistolLevelReloadAimHandoff)
	{
		// ADS 게이트 계산은 유지하고, 화면에 적용된 총과 왼팔의 Sprint 자세만 이전 값에서 이어서 해제한다.
		const float SprintTarget = RuntimeSprintAlpha;
		const float SprintRelease = FMath::FInterpConstantTo(
			PreviousRuntimeSprintAlpha, SprintTarget, DeltaSeconds, WeaponValues.SprintInterpSpeedOut);
		RuntimeSprintAlpha = FMath::Max(SprintTarget, SprintRelease);
		// 첫 프레임의 감소가 작아도 다음 프레임에 ADS 게이트가 Sprint 자세를 크게 줄일 수 있음
		const bool bSprintAimOverlap = RuntimeSprintAlpha > KINDA_SMALL_NUMBER &&
			ClampedAimAlpha < ReloadAimReturnEndAlpha;
		bSuitPistolLevelReloadAimHandoff = bSprintAimOverlap || RuntimeSprintAlpha > SprintTarget + KINDA_SMALL_NUMBER;
	}
	if (!bIsReloading && (!bCanStartReloadToAimHandoff || bStartSuitPistolLevelReloadAim))
	{
		bSuitPistolManualReload = false;
	}
	if (bCanBlendPistolAimWithSprint && bEnableProceduralAction && bEnableProceduralSprint &&
		bIsAiming && !bIsSprinting && CachedPresentation == EShooterPresentation::PreSuit &&
		AimPitch > PistolLevelAimToleranceDegrees && ViewModelReloadIKBlendAlpha > KINDA_SMALL_NUMBER &&
		WorkwearReloadStartAimAlpha <= KINDA_SMALL_NUMBER && WeaponValues.SprintInterpSpeedOut > 0.0f)
	{
		// 상향 조준에서는 원본 Sprint와 ADS 게이트가 같은 프레임에 Sprint 자세를 크게 줄일 수 있음
		// 합성된 Sprint 가중치의 큰 감소만 제한해 총과 왼팔이 같은 진행률로 조준 자세에 들어감
		const float MaxReleaseStep = WeaponValues.SprintInterpSpeedOut * WorkwearReloadLookUpSprintReleaseStepSeconds;
		const float LimitedSprintAlpha = FMath::Max(RuntimeSprintAlpha, PreviousRuntimeSprintAlpha - MaxReleaseStep);
		RuntimeSprintAlpha = FMath::Lerp(RuntimeSprintAlpha, LimitedSprintAlpha, PistolLookUpAlpha);
	}
	const bool bRifleAimingFromSprint = !bIsSprinting && bRifleWantsAim;
	// 조준 해제 시 Sprint 입력이 다시 유효해지기 전에 ADS가 목표값에 도달할 수 있음
	const bool bKeepRifleSprintAimContext = bRifleAimingFromSprint && bShouldMove &&
		(bRifleSprintAimPoseHandoff || bWasSprinting || PreviousRuntimeSprintAlpha > KINDA_SMALL_NUMBER);
	const bool bBlendRifleSprintToAimArm = bCanBlendRifleSprintToAim &&
		(bRifleAimingFromSprint ||
			RifleLeftArmSprintAlpha > ViewModelProceduralRuntime.SprintAlpha + KINDA_SMALL_NUMBER);
	if (bCanBlendRifleSprintPose && (bRifleAimingFromSprint || bRifleReturningToSprint || bRifleSprintAimPoseHandoff))
	{
		// ADS가 Sprint 자세를 넘겨받기 전에 조준을 놓아도 적용 자세를 연속으로 유지
		const float SprintTarget = RuntimeSprintAlpha;
		RuntimeSprintAlpha = FMath::FInterpConstantTo(
			PreviousRuntimeSprintAlpha, SprintTarget, DeltaSeconds, RifleSprintToAimPoseBlendSpeed);
		bRifleSprintAimPoseHandoff = bKeepRifleSprintAimContext ||
			(bRifleReturningToSprint && bShouldMove && RuntimeAimAlpha > KINDA_SMALL_NUMBER) ||
			!FMath::IsNearlyEqual(RuntimeSprintAlpha, SprintTarget);
	}
	else
	{
		bRifleSprintAimPoseHandoff = false;
	}
	// 무기와 그립 IK 타깃의 전환은 유지하고 팔의 Sprint 보정이 풀리는 속도만 제한
	RifleLeftArmSprintAlpha = bBlendRifleSprintToAimArm
		? FMath::Max(RuntimeSprintAlpha, RifleLeftArmSprintAlpha - RifleSprintToAimLeftArmBlendSpeed * DeltaSeconds)
		: RuntimeSprintAlpha;
	const float LeftArmSprintAlpha = RifleLeftArmSprintAlpha;
	const float RuntimeAimSwayScale = FMath::Lerp(
		1.0f,
		FMath::Clamp(WeaponValues.AimSwayScale, 0.0f, 1.0f),
		ClampedAimAlpha
	);
	const float RuntimeAimMovementProceduralScale = FMath::Lerp(
		1.0f,
		FMath::Clamp(WeaponValues.AimMovementProceduralScale, 0.0f, 1.0f),
		bEnableProceduralAim ? FMath::Clamp(ViewModelAimAlpha, 0.0f, 1.0f) : 0.0f
	);
	const float RuntimeAimWalkAnimScale = FMath::Lerp(
		1.0f,
		FMath::Clamp(WeaponValues.AimWalkAnimScale, 0.0f, 1.0f),
		bEnableProceduralAim ? FMath::Clamp(ViewModelAimAlpha, 0.0f, 1.0f) : 0.0f
	);
	const float NonSprintMovementProceduralAlpha = FirearmMinorProceduralAlpha * RuntimeAimMovementProceduralScale + MeleeMinorProceduralAlpha;
	const float NonSprintWalkAnimProceduralAlpha = FirearmMinorProceduralAlpha * RuntimeAimWalkAnimScale + MeleeMinorProceduralAlpha;

	const FVector RuntimeSwayLoc = bEnableProceduralSway
		? ViewModelSwayLoc * SharedMinorProceduralAlpha * RuntimeAimSwayScale
		: FVector::ZeroVector;
	const FRotator RuntimeSwayRot = bEnableProceduralSway
		? ViewModelSwayRot * SharedMinorProceduralAlpha * RuntimeAimSwayScale
		: FRotator::ZeroRotator;
	const FVector RuntimeRecoilLoc = bEnableProceduralRecoil
		? ViewModelRecoilLoc * FirearmMinorProceduralAlpha
		: FVector::ZeroVector;
	const FRotator RuntimeRecoilRot = bEnableProceduralRecoil
		? ViewModelRecoilRot * FirearmMinorProceduralAlpha
		: FRotator::ZeroRotator;
	const FVector RuntimeLeftHandRecoilJointTargetLoc =
		RuntimeRecoilLoc * WeaponValues.LeftHandRecoilJointTargetLocScale;
	const FVector RuntimeLeftUpperArmRecoilLoc =
		RuntimeRecoilLoc * WeaponValues.LeftUpperArmRecoilLocScale;
	const FRotator RuntimeLeftUpperArmRecoilRot =
		RuntimeRecoilRot * WeaponValues.LeftUpperArmRecoilRotScale;
	const FVector RuntimeLeftHandSprintPitchJointTargetLoc =
		GetPitchCurveVectorValue(
			WeaponValues.LeftHandSprintPitchJointTargetLocCurve,
			FVector::ZeroVector,
			AimPitch,
			WeaponValues.PitchOffsetMin,
			WeaponValues.PitchOffsetMax
		) * LeftArmSprintAlpha;
	const FVector RuntimeLeftUpperArmSprintPitchLoc =
		GetPitchCurveVectorValue(
			WeaponValues.LeftHandSprintPitchUpperArmLocCurve,
			FVector::ZeroVector,
			AimPitch,
			WeaponValues.PitchOffsetMin,
			WeaponValues.PitchOffsetMax
		) * LeftArmSprintAlpha;
	const FRotator RuntimeLeftUpperArmSprintPitchRot =
		GetPitchCurveRotatorValue(
			WeaponValues.LeftHandSprintPitchUpperArmRotCurve,
			FRotator::ZeroRotator,
			AimPitch,
			WeaponValues.PitchOffsetMin,
			WeaponValues.PitchOffsetMax
		) * LeftArmSprintAlpha;
	const float ForwardWalkProceduralAlpha = bEnableProceduralMovement
		? (bIsSprinting ? RuntimeSprintAlpha : NonSprintMovementProceduralAlpha)
		: 0.0f;
	const float ForwardWalkAnimProceduralAlpha = bEnableProceduralMovement
		? (bIsSprinting ? RuntimeSprintAlpha : NonSprintWalkAnimProceduralAlpha)
		: 0.0f;
	const FVector RuntimeForwardWalkLoc = ViewModelForwardWalkLoc * ForwardWalkProceduralAlpha *
		(bUseMeleeProcedural ? ViewModelWalkAnimAlpha : 1.0f);
	const FRotator RuntimeForwardWalkRot = ViewModelForwardWalkRot * ViewModelWalkAnimAlpha * ForwardWalkProceduralAlpha;
	const float RuntimeForwardWalkAlpha = ViewModelWalkAnimAlpha * ForwardWalkAnimProceduralAlpha;
	const float JumpLandProceduralAlpha = FirearmMinorProceduralAlpha + MeleeMinorProceduralAlpha;
	const FVector RuntimeJumpLandLoc = bEnableProceduralMovement ? ViewModelJumpLandLoc * JumpLandProceduralAlpha : FVector::ZeroVector;
	const FRotator RuntimeJumpLandRot = bEnableProceduralMovement ? ViewModelJumpLandRot * JumpLandProceduralAlpha : FRotator::ZeroRotator;
	const float RuntimeJumpLandAlpha = bEnableProceduralMovement ? ViewModelJumpLandAlpha * JumpLandProceduralAlpha : 0.0f;

	const FVector RuntimeWeaponRootLocOffset =
		(bEnableProceduralHip ? ViewModelHipPoseLoc : FVector::ZeroVector) +
		(ViewModelMovementLoc * RuntimeSprintAlpha) +
		RuntimeRecoilLoc +
		RuntimeSwayLoc +
		(ViewModelForwardWalkLoc * ViewModelWalkAnimAlpha * ForwardWalkProceduralAlpha) +
		(ViewModelForwardWalkAnimLoc * ForwardWalkAnimProceduralAlpha) +
		(bEnableProceduralMovement ? ViewModelStartStopLoc * NonSprintMovementProceduralAlpha : FVector::ZeroVector) +
		RuntimeJumpLandLoc;
	const FRotator RuntimeWeaponRootRotOffset = (
		(bEnableProceduralHip ? ViewModelHipPoseRot : FRotator::ZeroRotator).Quaternion() *
		(ViewModelMovementRot * RuntimeSprintAlpha).Quaternion() *
		RuntimeRecoilRot.Quaternion() *
		RuntimeSwayRot.Quaternion() *
		RuntimeForwardWalkRot.Quaternion() *
		(ViewModelForwardWalkAnimRot * ForwardWalkAnimProceduralAlpha).Quaternion() *
		(bEnableProceduralMovement ? ViewModelCurrentStrafeWalkRot * NonSprintMovementProceduralAlpha : FRotator::ZeroRotator).Quaternion() *
		(bEnableProceduralMovement ? ViewModelStartStopRot * NonSprintMovementProceduralAlpha : FRotator::ZeroRotator).Quaternion() *
		RuntimeJumpLandRot.Quaternion() 
		).Rotator();

	ViewModelProceduralRuntime.WeaponPoseAlpha = WeaponPoseAlpha;
	ViewModelProceduralRuntime.WeaponRootLocOffset = RuntimeWeaponRootLocOffset;
	ViewModelProceduralRuntime.WeaponRootRotOffset = RuntimeWeaponRootRotOffset;

	ViewModelProceduralRuntime.RightHandIKLocOffset =
		WeaponValues.RightHandReloadIKLocOffset * ReloadCrossfadeAlpha;
	ViewModelProceduralRuntime.RightHandIKRotOffset =
		WeaponValues.RightHandReloadIKRotOffset * ReloadCrossfadeAlpha;
	ViewModelProceduralRuntime.SprintPoseLoc = bEnableProceduralSprint ? ViewModelSprintPoseLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.SprintPoseRot = bEnableProceduralSprint ? ViewModelSprintPoseRot : FRotator::ZeroRotator;
	ViewModelProceduralRuntime.SprintAlpha = RuntimeSprintAlpha;
	// ── 벽 단계 알파의 런타임 합성 ───────────────────────────────────────
	// 근접 단계(VeryClose/HardStop)가 강해지면 회피 포즈와 MuzzleBlock 팔
	// 보정을 억제해서, 서로 다른 벽 대응이 팔 위에 중첩되지 않게 한다
	const float ScaledWallAvoidUpAlpha = WallAvoidUpAlpha * WallActionPoseScale;
	const float ScaledWallAvoidDownAlpha = WallAvoidDownAlpha * WallActionPoseScale;
	const float ScaledWallMuzzleBlockAlpha = WallMuzzleBlockAlpha * WallActionPoseScale;
	const float ScaledWallVeryCloseAlpha = WallVeryCloseAlpha * WallActionPoseScale;
	const float ScaledWallCeilingAlpha = WallCeilingAlpha * WallActionPoseScale;
	const float WallPoseBlendAlpha = FMath::Clamp(FMath::Max3(ScaledWallAvoidUpAlpha, ScaledWallAvoidDownAlpha, ScaledWallMuzzleBlockAlpha), 0.0f, 1.0f);
	const float WallSideSuppressAlpha = FMath::Clamp(FMath::Max3(WallPoseBlendAlpha, ScaledWallVeryCloseAlpha, ScaledWallCeilingAlpha), 0.0f, 1.0f);
	const float WallSideOnlyAlpha = FMath::Clamp(WallAvoidSideAlpha * WallActionLeftHandScale * (1.0f - WallSideSuppressAlpha), 0.0f, 1.0f);
	const float WallVeryClosePoseSuppressAlpha = FMath::Clamp(
		FMath::Max(
			FMath::InterpEaseOut(0.0f, 1.0f, ScaledWallVeryCloseAlpha, 2.0f) *
			WeaponValues.WallVeryClosePoseSuppressScale,
			FMath::Max(WallHardStopAlpha, WallHardStopSafetyAlpha)
		),
		0.0f,
		1.0f
	);
	const float WallMuzzleBlockOnlyAlpha = FMath::Clamp(ScaledWallMuzzleBlockAlpha * (1.0f - WallVeryClosePoseSuppressAlpha), 0.0f, 1.0f);
	const float WallMuzzleBlockArmAlpha = FMath::Clamp(
		FMath::InterpEaseOut(0.0f, 1.0f, WallMuzzleBlockOnlyAlpha, 2.0f) *
		WallActionLeftHandScale *
		WeaponValues.LeftHandWallMuzzleBlockArmAlphaScale,
		0.0f,
		1.0f
	);
	const float WallActionHandFollowScale = FMath::Clamp(WeaponValues.WallActionHandFollowScale, 0.0f, 1.0f);
	const float WallActionArmFollowScale = FMath::Clamp(WeaponValues.WallActionArmFollowScale, 0.0f, 1.0f);
	const FVector WallActionHandFollowLoc = ViewModelWallOffsetLoc * WallActionHandFollowScale;
	const FRotator WallActionHandFollowRot = ViewModelWallOffsetRot * WallActionHandFollowScale;
	const FVector WallActionArmFollowLoc = ViewModelWallOffsetLoc * WallActionArmFollowScale;
	const FRotator WallActionArmFollowRot = ViewModelWallOffsetRot * WallActionArmFollowScale;
	const float WallCloseFollowAlpha = FMath::GetMappedRangeValueClamped(
		FVector2D(0.05f, 0.35f),
		FVector2D(0.0f, 1.0f),
		FMath::Clamp(FMath::Max3(ScaledWallVeryCloseAlpha, WallHardStopAlpha, WallHardStopSafetyAlpha), 0.0f, 1.0f)
	);
	const float WallCloseArmFollowScale = FMath::Clamp(WeaponValues.WallCloseArmFollowScale, 0.0f, 1.0f) * WallCloseFollowAlpha;
	const FVector WallCloseArmFollowLoc = ViewModelWallOffsetLoc * WallCloseArmFollowScale;
	const FRotator WallCloseArmFollowRot = ViewModelWallOffsetRot * WallCloseArmFollowScale;
	// ── 액션(재장전/장착) 중 왼손 그립과 복귀 오프셋 ─────────────────────
	if (!bEnableProceduralAction)
	{
		ViewModelLeftHandActionReturnGripOffsetLoc = FVector::ZeroVector;
		ViewModelLeftHandActionReturnGripOffsetRot = FRotator::ZeroRotator;
		LastLeftHandActionGripOffsetLoc = FVector::ZeroVector;
		LastLeftHandActionGripOffsetRot = FRotator::ZeroRotator;
		PreviousLeftHandActionIKAlpha = 0.0f;
		LeftHandActionReturnTimer = 0.0f;
	}
	const float LeftHandActionIKAlpha = ReloadIKCrossfadeAlpha;
	const FVector ReloadActionGripOffsetLoc = WeaponValues.LeftHandReloadGripOffsetLoc + WallActionHandFollowLoc;
	const FRotator ReloadActionGripOffsetRot = WeaponValues.LeftHandReloadGripOffsetRot + WallActionHandFollowRot;
	const bool bAtPistolAimGrip = CurrentWeaponType == EWeaponType::Pistol &&
		(CachedPresentation == EShooterPresentation::Suit || CachedPresentation == EShooterPresentation::PreSuit) &&
		!bIsReloading && !bIsEquipping && bIsAiming && ClampedAimAlpha >= ReloadAimReturnEndAlpha;
	if (ReloadIKCrossfadeAlpha > KINDA_SMALL_NUMBER)
	{
		LastLeftHandActionGripOffsetLoc = ReloadActionGripOffsetLoc;
		LastLeftHandActionGripOffsetRot = ReloadActionGripOffsetRot;
	}
	// 조준 그립으로 이미 복귀했으면 남은 재장전 알파가 끝날 때 보정을 다시 넣지 않음
	if (!bAtPistolAimGrip &&
		PreviousLeftHandActionIKAlpha > KINDA_SMALL_NUMBER && LeftHandActionIKAlpha <= KINDA_SMALL_NUMBER)
	{
		ViewModelLeftHandActionReturnGripOffsetLoc =
			(LastLeftHandActionGripOffsetLoc - ViewModelLeftHandGripOffsetLoc).GetClampedToMaxSize(
				FMath::Max(WeaponValues.LeftHandActionReturnMaxLocOffset, 0.0f)
			);
		const bool bAtWorkwearPistolSprintGrip = CurrentWeaponType == EWeaponType::Pistol &&
			CachedPresentation == EShooterPresentation::PreSuit && !bIsReloading && !bIsEquipping &&
			bIsSprinting && !bIsFalling && !bIsSliding && RuntimeSprintAlpha >= 0.95f;
		// 재장전 IK 가중치가 모두 줄기 전에 Sprint 그립 회전은 이미 복귀함
		ViewModelLeftHandActionReturnGripOffsetRot = bAtWorkwearPistolSprintGrip
			? FRotator::ZeroRotator
			: (LastLeftHandActionGripOffsetRot - ViewModelLeftHandGripOffsetRot).GetNormalized();
		const float MaxReturnRotOffset = FMath::Max(WeaponValues.LeftHandActionReturnMaxRotOffset, 0.0f);
		ViewModelLeftHandActionReturnGripOffsetRot.Pitch = FMath::Clamp(
			ViewModelLeftHandActionReturnGripOffsetRot.Pitch,
			-MaxReturnRotOffset,
			MaxReturnRotOffset
		);
		ViewModelLeftHandActionReturnGripOffsetRot.Yaw = FMath::Clamp(
			ViewModelLeftHandActionReturnGripOffsetRot.Yaw,
			-MaxReturnRotOffset,
			MaxReturnRotOffset
		);
		ViewModelLeftHandActionReturnGripOffsetRot.Roll = FMath::Clamp(
			ViewModelLeftHandActionReturnGripOffsetRot.Roll,
			-MaxReturnRotOffset,
			MaxReturnRotOffset
		);
	}
	else if (LeftHandActionIKAlpha > KINDA_SMALL_NUMBER)
	{
		ViewModelLeftHandActionReturnGripOffsetLoc = FVector::ZeroVector;
		ViewModelLeftHandActionReturnGripOffsetRot = FRotator::ZeroRotator;
	}
	else
	{
		const float ReturnBlendSpeed = FMath::Max(WeaponValues.LeftHandActionReturnBlendSpeed, 0.0f);
		if (ReturnBlendSpeed <= 0.0f)
		{
			ViewModelLeftHandActionReturnGripOffsetLoc = FVector::ZeroVector;
			ViewModelLeftHandActionReturnGripOffsetRot = FRotator::ZeroRotator;
		}
		else
		{
			ViewModelLeftHandActionReturnGripOffsetLoc = FMath::VInterpTo(
				ViewModelLeftHandActionReturnGripOffsetLoc,
				FVector::ZeroVector,
				DeltaSeconds,
				ReturnBlendSpeed
			);
			ViewModelLeftHandActionReturnGripOffsetRot = FMath::RInterpTo(
				ViewModelLeftHandActionReturnGripOffsetRot,
				FRotator::ZeroRotator,
				DeltaSeconds,
				ReturnBlendSpeed
			);
		}
	}
	PreviousLeftHandActionIKAlpha = LeftHandActionIKAlpha;
	ViewModelProceduralRuntime.LeftHandIKLoc = bEnableProceduralLeftHandIK ? ViewModelLeftHandIKLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.LeftHandIKRot = bEnableProceduralLeftHandIK ? ViewModelLeftHandIKRot : FRotator::ZeroRotator;
	// 그립 오프셋에 벽 당김(WallOffsetLoc)을 다시 더하지 않는다: 그래프에서
	// ik_hand_l은 벽 오프셋이 이미 적용된 ik_hand_gun에서 복사되므로 손은
	// 무기를 자동으로 따라간다. 여기서 또 더하면 이중 적용이 되어 근접
	// 단계(VeryClose/HardStop)에서 손이 그립을 벗어나 떠 보인다
	ViewModelProceduralRuntime.LeftHandGripOffsetLoc = bEnableProceduralLeftHandIK
		? ViewModelLeftHandGripOffsetLoc +
			(WeaponValues.LeftHandWallSideIKLocOffset * WallSideOnlyAlpha * WallAvoidSideSign) +
			ViewModelLeftHandActionReturnGripOffsetLoc
		: FVector::ZeroVector;
	ViewModelProceduralRuntime.LeftHandGripOffsetRot = bEnableProceduralLeftHandIK
		? ViewModelLeftHandGripOffsetRot + ViewModelLeftHandActionReturnGripOffsetRot
		: FRotator::ZeroRotator;
	ViewModelProceduralRuntime.LeftHandReloadGripOffsetLoc =
		ReloadActionGripOffsetLoc;
	ViewModelProceduralRuntime.LeftHandReloadGripOffsetRot =
		ReloadActionGripOffsetRot;
	float RuntimeLeftHandIKAlpha = bUseFirearmProcedural && bEnableProceduralLeftHandIK
		? ViewModelLeftHandIKAlpha * (1.0f - AppliedLeftHandReloadIKAlpha)
		: 0.0f;
	if (CurrentWeaponType == EWeaponType::Pistol &&
		bEnableProceduralLeftHandIK && bIsReloading && ReloadCrossfadeAlpha > KINDA_SMALL_NUMBER &&
		ViewModelReloadPoseAlpha >= ViewModelProceduralRuntime.ReloadPoseAlpha)
	{
		if (CachedPresentation == EShooterPresentation::PreSuit)
		{
			// Sprint 자세가 풀리는 동안 작업복 손목이 그립을 따라갈 시간을 확보
			const float GripReleaseSpeed = WeaponValues.ReloadBlendOutSpeed *
				FMath::Lerp(1.0f, 0.25f, ViewModelSprintAlpha);
			const UShooterCombatComponent* Combat = CachedShooterCharacter
				? CachedShooterCharacter->FindComponentByClass<UShooterCombatComponent>() : nullptr;
			if (Combat && Combat->IsAutoReloadRequestActive() && CachedShooterCharacter->IsAimInputHeld())
			{
				const float ReleaseWeight = 1.0f - FMath::Exp(
					-GripReleaseSpeed * WorkwearAutoReloadAimGripReleaseRateScale * DeltaSeconds);
				RuntimeLeftHandIKAlpha = FMath::Lerp(ViewModelProceduralRuntime.LeftHandFinalIKAlpha,
					RuntimeLeftHandIKAlpha, ReleaseWeight);
			}
			else
			{
				RuntimeLeftHandIKAlpha = FMath::FInterpTo(ViewModelProceduralRuntime.LeftHandFinalIKAlpha,
					RuntimeLeftHandIKAlpha, DeltaSeconds, GripReleaseSpeed);
			}
		}
		else if (CachedPresentation == EShooterPresentation::Suit)
		{
			// 초기 Sprint 자세를 유지한 채 재장전 자세가 적용되는 만큼 그립을 내줌
			const float EntrySprintAlpha = SuitReloadEntry.bActive ? SuitReloadEntry.StartSprint : ViewModelSprintAlpha;
			const float StationaryAlpha = 1.0f - FMath::SmoothStep(0.0f, 0.5f, EntrySprintAlpha);
			// 초기 그립 유지 종료와 해제가 한 프레임에 겹치지 않도록 재장전 자세 전반에 걸쳐 분산
			const float SprintGripRelease = 0.75f * FMath::SmoothStep(0.625f, 0.96f, ReloadCrossfadeAlpha) *
				FMath::SmoothStep(0.5f, 0.85f, EntrySprintAlpha);
			const float GripReleaseWeight = FMath::Max(StationaryAlpha, SprintGripRelease);
			RuntimeLeftHandIKAlpha *= 1.0f - ReloadCrossfadeAlpha * GripReleaseWeight;
		}
	}
	const float RuntimeLeftHandReloadIKAlpha = bUseFirearmProcedural && bEnableProceduralLeftHandIK && bEnableProceduralAction
		? FMath::Clamp(WeaponValues.LeftHandReloadIKAlpha, 0.0f, 1.0f) * AppliedLeftHandReloadIKAlpha
		: 0.0f;
	const float RuntimeLeftHandReloadArmAlpha = bUseFirearmProcedural && bEnableProceduralLeftHandIK && bEnableProceduralAction
		? FMath::Clamp(WeaponValues.LeftHandReloadArmAlpha, 0.0f, 1.0f) * ReloadCrossfadeAlpha
		: 0.0f;
	const float RuntimeLeftHandTargetIKAlpha = FMath::Clamp(
		RuntimeLeftHandIKAlpha + RuntimeLeftHandReloadIKAlpha,
		0.0f,
		1.0f
	);
	ViewModelProceduralRuntime.LeftHandIKAlpha = RuntimeLeftHandIKAlpha;
	ViewModelProceduralRuntime.LeftHandFreeAlpha = bUseFirearmProcedural && bEnableProceduralLeftHandIK
		? (1.0f - RuntimeLeftHandTargetIKAlpha)
		: 1.0f;
	ViewModelProceduralRuntime.LeftHandFinalIKAlpha = RuntimeLeftHandIKAlpha;
	const FVector RuntimeLeftHandJointTargetLoc =
		ViewModelLeftHandJointTargetLoc +
		(WeaponValues.LeftHandSprintJointTargetLoc * LeftArmSprintAlpha) +
		RuntimeLeftHandSprintPitchJointTargetLoc +
		RuntimeLeftHandRecoilJointTargetLoc +
		(WeaponValues.LeftHandWallMuzzleBlockJointTargetLoc * WallMuzzleBlockArmAlpha) +
		WallCloseArmFollowLoc;
	ViewModelProceduralRuntime.LeftHandJointTargetLoc = bEnableProceduralLeftHandIK ? RuntimeLeftHandJointTargetLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.LeftHandReloadIKLoc =
		(WeaponValues.LeftHandReloadIKLoc + WallActionHandFollowLoc) * AppliedLeftHandReloadIKAlpha;
	ViewModelProceduralRuntime.LeftHandReloadIKRot =
		(WeaponValues.LeftHandReloadIKRot + WallActionHandFollowRot) * AppliedLeftHandReloadIKAlpha;
	ViewModelProceduralRuntime.LeftHandReloadJointTargetLoc =
		ViewModelStandLeftHandJointTargetLoc +
		WallActionArmFollowLoc +
		(WeaponValues.LeftHandReloadJointTargetLoc * RuntimeLeftHandReloadArmAlpha);
	ViewModelProceduralRuntime.LeftHandReloadIKAlpha = RuntimeLeftHandReloadIKAlpha;
	const FVector PreviousLeftUpperArmPitchLoc = ViewModelProceduralRuntime.LeftUpperArmPitchLoc;
	ViewModelProceduralRuntime.LeftUpperArmPitchLoc =
		ViewModelLeftUpperArmPitchLoc +
		(WeaponValues.LeftUpperArmSprintLoc * LeftArmSprintAlpha) +
		RuntimeLeftUpperArmSprintPitchLoc +
		RuntimeLeftUpperArmRecoilLoc +
		(WeaponValues.LeftUpperArmWallMuzzleBlockLoc * WallMuzzleBlockArmAlpha) +
		WallCloseArmFollowLoc;
	if (CurrentWeaponType == EWeaponType::Pistol && AimPitch < 0.0f &&
		RuntimeLeftHandIKAlpha >= 1.0f - KINDA_SMALL_NUMBER && !bIsReloading && !bIsEquipping &&
		!bIsSliding && !bIsFalling && !bIsDead)
	{
		if (const USkeletalMeshComponent* ArmsMesh = GetOwningComponent())
		{
			// 팔 도달 길이를 계산할 때 직전 평가의 어깨 오프셋을 현재 값으로 교체
			const FVector ShoulderOffsetDelta = ViewModelProceduralRuntime.LeftUpperArmPitchLoc - PreviousLeftUpperArmPitchLoc;
			const float LookDownAlpha = FMath::SmoothStep(0.0f, 20.0f, -AimPitch);
			ViewModelProceduralRuntime.LeftUpperArmPitchLoc += GetPistolLeftArmReachOffset(*ArmsMesh, ShoulderOffsetDelta) * LookDownAlpha;
		}
	}
	ViewModelProceduralRuntime.LeftUpperArmPitchRot =
		ViewModelLeftUpperArmPitchRot +
		(WeaponValues.LeftUpperArmSprintRot * LeftArmSprintAlpha) +
		RuntimeLeftUpperArmSprintPitchRot +
		RuntimeLeftUpperArmRecoilRot +
		(WeaponValues.LeftUpperArmWallMuzzleBlockRot * WallMuzzleBlockArmAlpha) +
		WallCloseArmFollowRot;
	ViewModelProceduralRuntime.LeftUpperArmPitchAlpha = RuntimeLeftHandIKAlpha;
	ViewModelProceduralRuntime.LeftLowerArmPitchRot =
		ViewModelLeftLowerArmPitchRot +
		(WeaponValues.LeftLowerArmWallMuzzleBlockRot * WallMuzzleBlockArmAlpha);
	ViewModelProceduralRuntime.LeftLowerArmPitchAlpha = RuntimeLeftHandIKAlpha;
	ViewModelProceduralRuntime.LeftUpperArmReloadLoc =
		ViewModelStandLeftUpperArmPitchLoc +
		WallActionArmFollowLoc +
		(WeaponValues.LeftUpperArmReloadLoc * RuntimeLeftHandReloadArmAlpha);
	ViewModelProceduralRuntime.LeftUpperArmReloadRot = BlendRotatorOffset(
		ViewModelStandLeftUpperArmPitchRot + WallActionArmFollowRot,
		ViewModelStandLeftUpperArmPitchRot + WallActionArmFollowRot + WeaponValues.LeftUpperArmReloadRot,
		RuntimeLeftHandReloadArmAlpha
	);
	ViewModelProceduralRuntime.LeftLowerArmReloadRot = BlendRotatorOffset(
		ViewModelStandLeftLowerArmPitchRot,
		ViewModelStandLeftLowerArmPitchRot + WeaponValues.LeftLowerArmReloadRot,
		RuntimeLeftHandReloadArmAlpha
	);

	// 재장전 시 팔을 앞/아래로 밀어 카메라 클리핑 방지 (reload 알파로 자동 페이드인/아웃)
	ViewModelProceduralRuntime.ReloadPushLoc = bEnableProceduralAction ? WeaponValues.ReloadPushLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.ReloadPushRot = bEnableProceduralAction ? WeaponValues.ReloadPushRot : FRotator::ZeroRotator;

	ViewModelProceduralRuntime.MovementLoc = bEnableProceduralSprint ? ViewModelMovementLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.MovementRot = bEnableProceduralSprint ? ViewModelMovementRot : FRotator::ZeroRotator;
	ViewModelProceduralRuntime.FingerMovementAlpha = bEnableProceduralIdle ? FingerMovementAlpha : 0.0f;
	ViewModelProceduralRuntime.bIsForwardWalk = RuntimeForwardWalkAlpha > KINDA_SMALL_NUMBER;
	ViewModelProceduralRuntime.ForwardWalkLoc = RuntimeForwardWalkLoc;
	ViewModelProceduralRuntime.ForwardWalkRot = RuntimeForwardWalkRot;
	ViewModelProceduralRuntime.ForwardWalkAlpha = RuntimeForwardWalkAlpha;
	ViewModelProceduralRuntime.ForwardWalkAnimLoc = ViewModelForwardWalkAnimLoc * ForwardWalkAnimProceduralAlpha;
	ViewModelProceduralRuntime.ForwardWalkAnimRot = ViewModelForwardWalkAnimRot * ForwardWalkAnimProceduralAlpha;
	ViewModelProceduralRuntime.StrafeWalkAlpha = bEnableProceduralMovement ? StrafeWalkAlpha * NonSprintMovementProceduralAlpha : 0.0f;
	ViewModelProceduralRuntime.CurrentStrafeWalkRot = bEnableProceduralMovement
		? ViewModelCurrentStrafeWalkRot * NonSprintMovementProceduralAlpha
		: FRotator::ZeroRotator;
	ViewModelProceduralRuntime.ReloadPoseAlpha = FirearmAlpha * ReloadCrossfadeAlpha;
	ViewModelProceduralRuntime.SlidePoseAlpha = FirearmAlpha * SlidePoseAlpha;
	ViewModelProceduralRuntime.RecoilLoc = RuntimeRecoilLoc;
	ViewModelProceduralRuntime.RecoilRot = RuntimeRecoilRot;
	ViewModelProceduralRuntime.SwayLoc = RuntimeSwayLoc;
	ViewModelProceduralRuntime.SwayRot = RuntimeSwayRot;
	ViewModelProceduralRuntime.JumpLandLoc = RuntimeJumpLandLoc;
	ViewModelProceduralRuntime.JumpLandRot = RuntimeJumpLandRot;
	ViewModelProceduralRuntime.JumpLandAlpha = RuntimeJumpLandAlpha;
	ViewModelProceduralRuntime.WallOffsetLoc = bEnableProceduralWallOffset ? ViewModelWallOffsetLoc : FVector::ZeroVector;
	ViewModelProceduralRuntime.WallOffsetRot = bEnableProceduralWallOffset ? ViewModelWallOffsetRot : FRotator::ZeroRotator;
	ViewModelProceduralRuntime.WallOffsetAlpha = bEnableProceduralWallOffset ? WallOffsetAlpha : 0.0f;
	ViewModelProceduralRuntime.WallMuzzleBlockAlpha = bEnableProceduralWallOffset ? WallMuzzleBlockOnlyAlpha : 0.0f;
	WallAvoidUpPose = WeaponValues.WallAvoidUpPose;
	WallAvoidDownPose = WeaponValues.WallAvoidDownPose;
	WallOffsetLoc = ViewModelWallOffsetLoc;
	WallOffsetRot = ViewModelWallOffsetRot;
	ViewModelProceduralRuntime.WallAvoidUpPose = WeaponValues.WallAvoidUpPose;
	ViewModelProceduralRuntime.WallAvoidDownPose = WeaponValues.WallAvoidDownPose;
	if (bEnableProceduralWallOffset && CachedShooterCharacter)
	{
		CachedShooterCharacter->GetWeaponWallAvoidanceState().GetPoseAlphas(
			WeaponValues, WallActionPoseScale, ViewModelProceduralRuntime.WallAvoidUpAlpha,
			ViewModelProceduralRuntime.WallAvoidDownAlpha);
	}
	else
	{
		ViewModelProceduralRuntime.WallAvoidUpAlpha = 0.0f;
		ViewModelProceduralRuntime.WallAvoidDownAlpha = 0.0f;
	}
	ViewModelProceduralRuntime.WallAvoidSideAlpha = WallSideOnlyAlpha;
	ViewModelProceduralRuntime.WallAvoidSideSign = WallAvoidSideSign;
	ViewModelProceduralRuntime.StartStopLoc = bEnableProceduralMovement
		? ViewModelStartStopLoc * NonSprintMovementProceduralAlpha
		: FVector::ZeroVector;
	ViewModelProceduralRuntime.StartStopRot = bEnableProceduralMovement
		? ViewModelStartStopRot * NonSprintMovementProceduralAlpha
		: FRotator::ZeroRotator;
	ViewModelProceduralRuntime.bIsAiming = bEnableProceduralAim && bIsAiming;
	ViewModelProceduralRuntime.bIsCrouching = bEnableProceduralMovement && bIsCrouching;
	ViewModelProceduralRuntime.bIsReloading = bEnableProceduralAction && bIsReloading;
}

void UShooterFirstPersonAnimInstance::ResetWallOffsetState(bool bResetPoseAssets)
{
	WallOffsetAlpha = 0.0f;
	WallAvoidUpAlpha = 0.0f;
	WallAvoidDownAlpha = 0.0f;
	WallAvoidSideAlpha = 0.0f;
	WallAvoidSideSign = 0.0f;
	WallMuzzleBlockAlpha = 0.0f;
	WallVeryCloseAlpha = 0.0f;
	WallVeryCloseOwnTargetAlpha = 0.0f;
	WallHardStopOwnTargetAlpha = 0.0f;
	WallTopEdgeAlpha = 0.0f;
	WallCeilingAlpha = 0.0f;
	WallHardStopAlpha = 0.0f;
	WallHardStopSafetyAlpha = 0.0f;
	WallMuzzleBlockDownPreferenceAlpha = 0.0f;
	if (bResetPoseAssets)
	{
		WallAvoidUpPose = nullptr;
		WallAvoidDownPose = nullptr;
	}
	WallOffsetLoc = FVector::ZeroVector;
	WallOffsetRot = FRotator::ZeroRotator;
	ViewModelWallOffsetLoc = FVector::ZeroVector;
	ViewModelWallOffsetRot = FRotator::ZeroRotator;
}

// 공통 벽 회피 결과를 기존 AnimBP 출력으로 전달한다. 이 경로에서는 감지/보간을 수행하지 않는다.
void UShooterFirstPersonAnimInstance::UpdateWallOffset(float DeltaSeconds, const FWeaponValues* WeaponValues)
{
	if (!WeaponValues || !CachedShooterCharacter)
	{
		ResetWallOffsetState(true);
		return;
	}

	// Actor가 먼저 갱신한 공통 결과를 복사한다. AnimBP 평가/조회 횟수는 보간을 진행시키지 않는다.
	const FWeaponWallAvoidanceState& State = CachedShooterCharacter->GetWeaponWallAvoidanceState();
	WallOffsetAlpha = State.WallOffsetAlpha;
	WallMuzzleBlockAlpha = State.WallMuzzleBlockAlpha;
	ViewModelWallOffsetLoc = State.ViewModelWallOffsetLoc;
	ViewModelWallOffsetRot = State.ViewModelWallOffsetRot;
	WallOffsetLoc = State.WallOffsetLoc;
	WallOffsetRot = State.WallOffsetRot;
	WallAvoidUpAlpha = State.WallAvoidUpAlpha;
	WallAvoidDownAlpha = State.WallAvoidDownAlpha;
	WallAvoidSideAlpha = State.WallAvoidSideAlpha;
	WallAvoidSideSign = State.WallAvoidSideSign;
	WallVeryCloseOwnTargetAlpha = State.WallVeryCloseOwnTargetAlpha;
	WallVeryCloseAlpha = State.WallVeryCloseAlpha;
	WallTopEdgeAlpha = State.WallTopEdgeAlpha;
	WallCeilingAlpha = State.WallCeilingAlpha;
	WallHardStopOwnTargetAlpha = State.WallHardStopOwnTargetAlpha;
	WallHardStopAlpha = State.WallHardStopAlpha;
	WallHardStopSafetyAlpha = State.WallHardStopSafetyAlpha;
	WallMuzzleBlockDownPreferenceAlpha = State.WallMuzzleBlockDownPreferenceAlpha;
	WallAvoidUpPose = WeaponValues->WallAvoidUpPose;
	WallAvoidDownPose = WeaponValues->WallAvoidDownPose;

	// 재장전/장착의 표시용 억제는 기존 액션 보간을 유지한다. 사격은 기존 액션 게이트를 통과해야 하며,
	// 이 표시 보정이 공통 벽 상태를 되돌리거나 서버 사격 기준을 바꾸지는 않는다.
	const float ActionAlpha = FMath::Clamp(FMath::Max(ViewModelReloadPoseAlpha, bIsEquipping ? 1.0f : 0.0f), 0.0f, 1.0f);
	const float OffsetScale = FMath::Lerp(1.0f, FMath::Clamp(WeaponValues->WallActionOffsetScale, 0.0f, 1.0f), ActionAlpha);
	const float HardStopScale = FMath::Lerp(1.0f, FMath::Clamp(WeaponValues->WallActionHardStopScale, 0.0f, 1.0f), ActionAlpha);
	const float HardStopAlpha = FMath::InterpEaseOut(0.0f, 1.0f, FMath::Max(WallHardStopAlpha, WallHardStopSafetyAlpha), 2.0f);
	ViewModelWallOffsetLoc = State.ViewModelWallOffsetLoc * OffsetScale
		+ WeaponValues->WallHardStopLoc * HardStopAlpha * (HardStopScale - OffsetScale);
	ViewModelWallOffsetRot = State.ViewModelWallOffsetRot * OffsetScale
		+ WeaponValues->WallHardStopRot * HardStopAlpha * (HardStopScale - OffsetScale);
	WallOffsetLoc = ViewModelWallOffsetLoc;
	WallOffsetRot = ViewModelWallOffsetRot;
}
