#pragma once

#include "CoreMinimal.h"
#include "Audio/OutlierAudioTypes.h"
#include "GameFramework/GameUserSettings.h"
#include "OutlierGameUserSettings.generated.h"

// 해상도와 같은 GameUserSettings.ini에 사운드 볼륨을 저장한다.
// 에디터는 <Project>/Saved/Config/WindowsEditor, 패키징 빌드는 %LOCALAPPDATA%/Outlier/Saved/Config/Windows에 남는다.
// DefaultEngine.ini의 GameUserSettingsClassName으로 등록한다.
UCLASS(config = GameUserSettings, configdonotcheckdefaults)
class OUTLIER_API UOutlierGameUserSettings : public UGameUserSettings
{
	GENERATED_BODY()

public:
	static UOutlierGameUserSettings* Get();

	// 저장값이 없으면 1.0. 0~1로 보정해서 돌려준다.
	float GetSoundVolume(EOutlierAudioVolumeType VolumeType) const;
	void SetSoundVolume(EOutlierAudioVolumeType VolumeType, float Value);

private:
	const float* FindSoundVolume(EOutlierAudioVolumeType VolumeType) const;

	UPROPERTY(config)
	float MasterVolume = 1.0f;

	UPROPERTY(config)
	float BGMVolume = 1.0f;

	UPROPERTY(config)
	float SFXVolume = 1.0f;

	UPROPERTY(config)
	float VoiceVolume = 1.0f;
};
