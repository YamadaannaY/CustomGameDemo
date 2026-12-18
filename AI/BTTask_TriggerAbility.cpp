#include "BTTask_TriggerAbility.h"
#include "AbilitySystemComponent.h"
#include "AbilitySystemInterface.h"
#include "AIController.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "ExtractGameCharacter/GAS/ExtraAbilitySystemComponent.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "GameFramework/Pawn.h"

UBTTask_TriggerAbility::UBTTask_TriggerAbility()
{
	NodeName = TEXT("Trigger Input");
	InputTag = UUExtraAbilitySystemStatic::GetLightAttackInputTag();
}

void UBTTask_TriggerAbility::LogFailure(const FString& Reason) const
{
	if (bLogFailure)
	{
		UE_LOG(LogTemp, Warning, TEXT("[BTTask_TriggerAbility] %s"), *Reason);
	}
}

EBTNodeResult::Type UBTTask_TriggerAbility::ExecuteTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory)
{
	AAIController* AIController = OwnerComp.GetAIOwner();
	APawn* ControlledPawn = AIController ? AIController->GetPawn() : nullptr;
	if (!ControlledPawn || !ControlledPawn->HasAuthority())
	{
		LogFailure(TEXT("没有权威端的受控 Pawn"));
		return EBTNodeResult::Failed;
	}

	const FGameplayTag EffectiveInputTag = InputTag.IsValid()
		? InputTag
		: UUExtraAbilitySystemStatic::GetLightAttackInputTag();

	const IAbilitySystemInterface* AbilitySystemInterface = Cast<IAbilitySystemInterface>(ControlledPawn);
	UExtraAbilitySystemComponent* ExtraASC = AbilitySystemInterface
		? Cast<UExtraAbilitySystemComponent>(AbilitySystemInterface->GetAbilitySystemComponent())
		: nullptr;
	if (!ExtraASC)
	{
		LogFailure(TEXT("受控 Pawn 没有 UExtraAbilitySystemComponent"));
		return EBTNodeResult::Failed;
	}

	// 当前形态可能没有授予绑定该输入的能力（例如未持有对应武器组），此时不发送输入
	bool bHasBoundAbility = false;
	for (const FGameplayAbilitySpec& Spec : ExtraASC->GetActivatableAbilities())
	{
		if (Spec.Ability && Spec.GetDynamicSpecSourceTags().HasTagExact(EffectiveInputTag))
		{
			bHasBoundAbility = true;
			break;
		}
	}
	if (!bHasBoundAbility)
	{
		LogFailure(FString::Printf(TEXT("当前形态没有绑定输入 %s 的能力"), *EffectiveInputTag.ToString()));
		return EBTNodeResult::Failed;
	}

	// 未激活时激活对应 GA；已激活时把输入交给 WaitInputPress 推进连段
	ExtraASC->AbilityInputTagPressed(EffectiveInputTag);
	ExtraASC->ProcessAbilityInput();

	return EBTNodeResult::Succeeded;
}
