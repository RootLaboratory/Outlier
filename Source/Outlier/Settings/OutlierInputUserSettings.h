#pragma once

#include "CoreMinimal.h"
#include "UserSettings/EnhancedInputUserSettings.h"
#include "OutlierInputUserSettings.generated.h"

enum class EOutlierPlayerRole : uint8;
class UOutlierInputBindingTable;
struct FOutlierInputBindingTableRow;

enum class EOutlierLinkedBindingResult : uint8
{
	Success,
	InvalidData,
	InputRequired,
	AxisInputRequired,
	Conflict,
	Unavailable,
	Failed
};

UENUM(BlueprintType)
enum class EOutlierSprintInputMode : uint8
{
	Toggle,
	Hold
};

UENUM(BlueprintType)
enum class EOutlierPartnerFlightMode : uint8
{
	AltitudeHold,
	FreeMove
};

// 키 프로필과 같은 로컬 사용자 파일에 역할별 선호도만 저장한다.
UCLASS()
class OUTLIER_API UOutlierInputUserSettings : public UEnhancedInputUserSettings
{
	GENERATED_BODY()

public:
	EOutlierPartnerFlightMode GetPartnerFlightMode() const;
	bool SetPartnerFlightMode(EOutlierPartnerFlightMode Mode);

	virtual void Serialize(FArchive& Ar) override;

	EOutlierSprintInputMode GetSprintInputMode(EOutlierPlayerRole Role) const;
	bool SetSprintInputMode(EOutlierPlayerRole Role, EOutlierSprintInputMode Mode);

	// 마우스 감도도 키 프로필과 같은 파일에 저장한다. 범위는 0.05~2.0.
	static constexpr float MinMouseSensitivity = 0.05f;
	static constexpr float MaxMouseSensitivity = 2.0f;
	float GetMouseSensitivity() const { return MouseSensitivity; }
	void SetMouseSensitivity(float Value);

	// 프로필만 변경한다. 성공 이후의 Apply/Save와 UI 통지는 소유 Subsystem이 한 번 수행한다.
	EOutlierLinkedBindingResult ChangeLinkedBinding(const UOutlierInputBindingTable* Table,
		const FOutlierInputBindingTableRow& Row, FKey NewKey, FString& OutError);
	// 주어진 행과 연결된 모든 슬롯을 IMC 기본 키로 되돌린다. 기본 키 조합은 서로 충돌하지 않으므로
	// 행 단위 검증 없이 한 번에 적용한다. Apply/Save와 UI 통지는 소유 Subsystem이 수행한다.
	EOutlierLinkedBindingResult ResetBindingsToDefault(const UOutlierInputBindingTable* Table,
		const TArray<FOutlierInputBindingTableRow>& Rows, FString& OutError);
	bool GetBindingKey(const FOutlierInputBindingTableRow& Row, FKey& OutKey) const;
	bool ChooseLinkedBindingKey(const UOutlierInputBindingTable* Table,
		const FOutlierInputBindingTableRow& Row, FKey& OutKey, bool& bOutNeedsSync, FString& OutError) const;
	bool RegisterBindingContexts(const UOutlierInputBindingTable* Table);
	EOutlierLinkedBindingResult ValidateLinkedBinding(const UOutlierInputBindingTable* Table,
		const FOutlierInputBindingTableRow& Row, FKey NewKey, FString& OutError) const;

protected:
	virtual void HandleSettingsClassChangedOnLoad_Impl(UEnhancedInputUserSettings* OldSettingsObject) override;

private:
	friend struct FOutlierSprintInputSettingsTestAccess;
	bool bChangingLinkedBinding = false;

	UPROPERTY(SaveGame)
	EOutlierSprintInputMode ShooterSprintInputMode = EOutlierSprintInputMode::Hold;

	UPROPERTY(SaveGame)
	EOutlierSprintInputMode PartnerSprintInputMode = EOutlierSprintInputMode::Toggle;

	UPROPERTY(SaveGame)
	EOutlierPartnerFlightMode PartnerFlightMode = EOutlierPartnerFlightMode::AltitudeHold;

	// 저장 파일이 없을 때의 값이 곧 SettingBackup 초기값이다.
	UPROPERTY(SaveGame)
	float MouseSensitivity = 1.0f;
};
