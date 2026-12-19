#include "CountGauge.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "Components/Image.h"
#include "ExtractGameCharacter/WeaponSystem/ExtraGameAttributeSet.h"

void UCountGauge::NativeConstruct()
{
	Super::NativeConstruct();

	APawn* OwnerPawn = GetOwningPlayerPawn();
	if (!OwnerPawn) return;

	UAbilitySystemComponent* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(OwnerPawn);
	if (!ASC) return;

	SetAndBoundToEnergyValue(ASC);
}

void UCountGauge::SetAndBoundToEnergyValue(UAbilitySystemComponent* AbilitySystemComponent)
{
	if (!AbilitySystemComponent) return;

	OwnerASC = AbilitySystemComponent;

	// 初始化一次当前值
	const UExtraGameAttributeSet* AttrSet = OwnerASC->GetSet<UExtraGameAttributeSet>();
	const float InitialValue = AttrSet ? AttrSet->GetEnergyValue() : 0.f;
	if (ProgressImage)
	{
		ProgressImage->GetDynamicMaterial()->SetScalarParameterValue(PercentMaterialParamName, InitialValue);
	}
	RefreshIcons(InitialValue);

	OwnerASC->GetGameplayAttributeValueChangeDelegate(UExtraGameAttributeSet::GetEnergyValueAttribute())
		.AddUObject(this, &UCountGauge::UpdateGauge);
}

void UCountGauge::UpdateGauge(const FOnAttributeChangeData& Data)
{
	if (ProgressImage)
	{
		ProgressImage->GetDynamicMaterial()->SetScalarParameterValue(PercentMaterialParamName, Data.NewValue);
	}

	RefreshIcons(Data.NewValue);
}

void UCountGauge::RefreshIcons(float Energy)
{
	// 满一格亮一个：100 / 200 / 300
	UImage* Icons[3] = { Icon1, Icon2, Icon3 };
	for (int32 i = 0; i < 3; ++i)
	{
		if (Icons[i])
		{
			Icons[i]->SetVisibility(Energy >= IconUnlockStep * static_cast<float>(i + 1)
				? ESlateVisibility::HitTestInvisible
				: ESlateVisibility::Hidden);
		}
	}
}
