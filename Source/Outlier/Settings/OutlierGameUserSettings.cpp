#include "Settings/OutlierGameUserSettings.h"

#include "Engine/Engine.h"

UOutlierGameUserSettings* UOutlierGameUserSettings::Get()
{
	return GEngine ? Cast<UOutlierGameUserSettings>(GEngine->GetGameUserSettings()) : nullptr;
}

const float* UOutlierGameUserSettings::FindSoundVolume(EOutlierAudioVolumeType VolumeType) const
{
	switch (VolumeType)
	{
	case EOutlierAudioVolumeType::Master: return &MasterVolume;
	case EOutlierAudioVolumeType::BGM: return &BGMVolume;
	case EOutlierAudioVolumeType::SFX: return &SFXVolume;
	case EOutlierAudioVolumeType::Voice: return &VoiceVolume;
	default: return nullptr;
	}
}

float UOutlierGameUserSettings::GetSoundVolume(EOutlierAudioVolumeType VolumeType) const
{
	const float* Value = FindSoundVolume(VolumeType);
	// ini를 손으로 고친 값도 범위 안으로 되돌린다.
	return Value ? FMath::Clamp(*Value, 0.0f, 1.0f) : 1.0f;
}

void UOutlierGameUserSettings::SetSoundVolume(EOutlierAudioVolumeType VolumeType, float Value)
{
	const float Clamped = FMath::Clamp(Value, 0.0f, 1.0f);
	switch (VolumeType)
	{
	case EOutlierAudioVolumeType::Master: MasterVolume = Clamped; break;
	case EOutlierAudioVolumeType::BGM: BGMVolume = Clamped; break;
	case EOutlierAudioVolumeType::SFX: SFXVolume = Clamped; break;
	case EOutlierAudioVolumeType::Voice: VoiceVolume = Clamped; break;
	default: break;
	}
}
