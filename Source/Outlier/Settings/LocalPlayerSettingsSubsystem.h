#pragma once

#include "CoreMinimal.h"
#include "Audio/OutlierAudioTypes.h"
#include "InputCoreTypes.h"
#include "Subsystems/LocalPlayerSubsystem.h"
#include "Settings/OutlierInputUserSettings.h"
#include "LocalPlayerSettingsSubsystem.generated.h"

class AController;
class UInputAction;
class AOutlierPlayerState;
class UOutlierInputBindingTable;
class UInputMappingContext;
struct FOutlierInputBindingTableRow;

DECLARE_MULTICAST_DELEGATE_OneParam(FOnOutlierInputSettingsContextChanged, EOutlierPlayerRole);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnPartnerFlightModeChanged, EOutlierPartnerFlightMode);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnOutlierSprintInputModeChanged,
	EOutlierPlayerRole, Role, EOutlierSprintInputMode, Mode);

UENUM(BlueprintType)
enum class EOutlierResolutionPreset : uint8
{
	FHD UMETA(DisplayName = "FHD"),
	QHD UMETA(DisplayName = "QHD")
};

USTRUCT(BlueprintType)
struct FOutlierResolutionOption
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Settings")
	EOutlierResolutionPreset Preset = EOutlierResolutionPreset::FHD;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Settings")
	FText DisplayName;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Settings")
	FIntPoint Resolution = FIntPoint(1920, 1080);
};

USTRUCT(BlueprintType)
struct FOutlierSoundVolumeOption
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Settings")
	EOutlierAudioVolumeType VolumeType = EOutlierAudioVolumeType::Master;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Settings")
	FText DisplayName;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Settings", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Value = 1.0f;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
	FOnOutlierResolutionPresetChanged,
	EOutlierResolutionPreset,
	NewPreset);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(
	FOnOutlierSoundVolumeChanged,
	EOutlierAudioVolumeType,
	VolumeType,
	float,
	NewValue);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
	FOnOutlierMouseSensitivityChanged,
	float,
	NewValue);

// Setting 화면에서 특정 Input Action의 바인딩 키가 바뀌었을 때 브로드캐스트된다.
// SettingWidget 인스턴스가 살아있지 않아도(예: HintKey류 위젯) 구독할 수 있도록
// SettingWidget이 아니라 이 LocalPlayer 상시 Subsystem에서 쏜다.
DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(
	FOnOutlierInputActionKeyChanged,
	UInputAction*,
	InputAction,
	FKey,
	NewKey);

UCLASS()
class OUTLIER_API ULocalPlayerSettingsSubsystem : public ULocalPlayerSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void PlayerControllerChanged(APlayerController* NewPlayerController) override;

	void RefreshInputSettingsContext();
	EOutlierPlayerRole GetInputSettingsRole() const { return InputSettingsRole; }
	uint32 GetInputSettingsContextRevision() const { return InputSettingsContextRevision; }
	FOnOutlierInputSettingsContextChanged OnInputSettingsContextChanged;

	EOutlierLinkedBindingResult ChangeLinkedInputBinding(const UOutlierInputBindingTable* Table,
		const FOutlierInputBindingTableRow& Row, FKey NewKey, FString& OutError);
	FString GetLinkedInputBindingError(const FOutlierInputBindingTableRow& Row) const;
	// Role에서 보이는 행(및 연결된 숨김 행)을 IMC 기본 키로 한 번에 되돌린다. 행 단위 충돌 검사를 거치지 않는다.
	EOutlierLinkedBindingResult ResetInputBindingsToDefault(const UOutlierInputBindingTable* Table,
		EOutlierPlayerRole Role, FString& OutError);
	FSimpleMulticastDelegate OnLinkedInputBindingsChanged;

	// --- 설정 초기화(SettingBackup)용 게임 초기값. 현재 값과 분리해서 보관한다. ---
	EOutlierResolutionPreset GetDefaultResolutionPreset() const { return DefaultResolutionPreset; }
	float GetDefaultSoundVolume(EOutlierAudioVolumeType VolumeType) const;
	float GetDefaultMouseSensitivity() const;
	EOutlierSprintInputMode GetDefaultSprintInputMode(EOutlierPlayerRole Role) const;

	UFUNCTION(BlueprintPure, Category = "Settings|Input")
	EOutlierSprintInputMode GetSprintInputMode(EOutlierPlayerRole Role) const;

	UFUNCTION(BlueprintCallable, Category = "Settings|Input")
	bool SetSprintInputMode(EOutlierPlayerRole Role, EOutlierSprintInputMode Mode);

	UPROPERTY(BlueprintAssignable, Category = "Settings|Input")
	FOnOutlierSprintInputModeChanged OnSprintInputModeChanged;

	EOutlierPartnerFlightMode GetPartnerFlightMode() const;
	bool SetPartnerFlightMode(EOutlierPartnerFlightMode Mode);
	FOnPartnerFlightModeChanged OnPartnerFlightModeChanged;

	UFUNCTION(BlueprintPure, Category = "Settings|Graphics")
	EOutlierResolutionPreset GetResolutionPreset() const;

	UFUNCTION(BlueprintPure, Category = "Settings|Graphics")
	int32 GetResolutionPresetIndex() const;

	UFUNCTION(BlueprintCallable, Category = "Settings|Graphics")
	bool SetResolutionPreset(EOutlierResolutionPreset NewPreset, bool bApplyImmediately = true);

	UFUNCTION(BlueprintCallable, Category = "Settings|Graphics")
	bool SetResolutionPresetByIndex(int32 NewIndex, bool bApplyImmediately = true);

	UFUNCTION(BlueprintPure, Category = "Settings|Graphics")
	const TArray<FOutlierResolutionOption>& GetResolutionOptions() const;

	UFUNCTION(BlueprintPure, Category = "Settings|Sound")
	const TArray<FOutlierSoundVolumeOption>& GetSoundVolumeOptions() const;

	UFUNCTION(BlueprintPure, Category = "Settings|Sound")
	float GetSoundVolume(EOutlierAudioVolumeType VolumeType) const;

	UFUNCTION(BlueprintCallable, Category = "Settings|Sound")
	bool SetSoundVolume(EOutlierAudioVolumeType VolumeType, float NewValue, bool bApplyImmediately = true);

	UFUNCTION(BlueprintCallable, Category = "Settings|Sound")
	bool SetSoundVolumeByIndex(int32 VolumeIndex, float NewValue, bool bApplyImmediately = true);

	UFUNCTION(BlueprintPure, Category = "Settings|Input")
	float GetMouseSensitivity() const;
	static float GetMouseSensitivityForController(const AController* Controller);

	UFUNCTION(BlueprintCallable, Category = "Settings|Input")
	bool SetMouseSensitivity(float NewValue);

	// 사운드·감도는 바뀔 때 dirty만 표시하고, 설정 화면의 탭 전환·닫기 때 이 함수로 한 번에 저장한다.
	// 해상도·키 바인딩·달리기 모드는 기존대로 변경 즉시 저장한다.
	UFUNCTION(BlueprintCallable, Category = "Settings")
	void FlushPendingSettings();

	// SettingWidget이 리바인드를 커밋한 뒤 호출해서, 같은 IA를 보고 있는 모든
	// 키 표시 위젯(UInputActionKeyDisplayWidget 등)에게 갱신하라고 알린다.
	UFUNCTION(BlueprintCallable, Category = "Settings|Input")
	void NotifyInputActionKeyChanged(UInputAction* InputAction, FKey NewKey);

	UPROPERTY(BlueprintAssignable, Category = "Settings|Graphics")
	FOnOutlierResolutionPresetChanged OnResolutionPresetChanged;

	UPROPERTY(BlueprintAssignable, Category = "Settings|Sound")
	FOnOutlierSoundVolumeChanged OnSoundVolumeChanged;

	UPROPERTY(BlueprintAssignable, Category = "Settings|Input")
	FOnOutlierMouseSensitivityChanged OnMouseSensitivityChanged;

	UPROPERTY(BlueprintAssignable, Category = "Settings|Input")
	FOnOutlierInputActionKeyChanged OnInputActionKeyChanged;

private:
	friend class FShooterSprintInputModeTest;
	friend struct FInputSettingsPresentationTestAccess;
	friend struct FLinkedInputBindingSettingsTestAccess;
	void HandleInputSettingsRoleChanged(AOutlierPlayerState* PlayerState);
	void UnbindInputSettingsPlayerState();
	TWeakObjectPtr<AOutlierPlayerState> InputSettingsPlayerState;
	TWeakObjectPtr<APlayerController> InputSettingsController;
	EOutlierPlayerRole InputSettingsRole = static_cast<EOutlierPlayerRole>(0);
	uint32 InputSettingsContextRevision = 0;

	UFUNCTION()
	void HandleInputUserSettingsInitialized(const UEnhancedInputUserSettings* Settings);
	UFUNCTION()
	void HandleInputKeyProfileChanged(const UEnhancedPlayerMappableKeyProfile* Profile);
	UFUNCTION()
	void HandleInputMappingContextRegistered(const UInputMappingContext* Context);
	void SynchronizeLinkedInputBindings();
	void UnbindInputUserSettings();
	void NotifyLinkedInputBindingChanged(const FOutlierInputBindingTableRow& Row, FKey Key);
	void ApplyLinkedInputBindings(bool bSave);

	UPROPERTY(Transient)
	TObjectPtr<UOutlierInputBindingTable> InputBindingDefinitions;
	TMap<FString, FString> LinkedInputBindingErrors;
	bool bSynchronizingLinkedBindings = false;

	UPROPERTY(Transient)
	TObjectPtr<UOutlierInputUserSettings> InputUserSettings;

	void InitializeResolutionOptions();
	void InitializeSoundVolumeOptions();
	void SyncResolutionPresetFromGameUserSettings();
	bool ApplyResolutionPreset();
	bool ApplySoundVolume(EOutlierAudioVolumeType VolumeType);
	void ApplySoundVolumeOptions();
	void LoadSavedSoundVolumes();
	void LoadSavedMouseSensitivity();
	int32 FindResolutionPresetIndex(EOutlierResolutionPreset Preset) const;
	int32 FindResolutionIndexBySize(FIntPoint Resolution) const;
	int32 FindSoundVolumeIndex(EOutlierAudioVolumeType VolumeType) const;

	UPROPERTY(Transient)
	TArray<FOutlierResolutionOption> ResolutionOptions;

	UPROPERTY(Transient)
	TArray<FOutlierSoundVolumeOption> SoundVolumeOptions;

	UPROPERTY(Transient)
	TArray<FOutlierSoundVolumeOption> DefaultSoundVolumeOptions;

	static constexpr EOutlierResolutionPreset DefaultResolutionPreset = EOutlierResolutionPreset::FHD;
	static constexpr float DefaultMouseSensitivity = 1.0f;

	UPROPERTY(Transient)
	EOutlierResolutionPreset CurrentResolutionPreset = DefaultResolutionPreset;

	UPROPERTY(Transient)
	float MouseSensitivity = DefaultMouseSensitivity;

	// 아직 디스크에 쓰지 않은 변경. 저장은 한 번에 하되, 바뀐 쪽 파일만 쓴다.
	bool bSoundSettingsDirty = false;
	bool bMouseSensitivityDirty = false;
};
