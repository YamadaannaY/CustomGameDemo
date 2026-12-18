#include "BTDecorator_IsAbilityActive.h"
#include "AbilitySystemComponent.h"
#include "AbilitySystemInterface.h"
#include "AIController.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "GameFramework/Pawn.h"

UBTDecorator_IsAbilityActive::UBTDecorator_IsAbilityActive()
{
	NodeName = TEXT("Is Input Ability Active");
	INIT_DECORATOR_NODE_NOTIFY_FLAGS();
	FlowAbortMode = EBTFlowAbortMode::Both;
	InputTag = UUExtraAbilitySystemStatic::GetLightAttackInputTag();
}

bool UBTDecorator_IsAbilityActive::CalculateRawConditionValue(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) const
{
	bool bActive = false;

	const AAIController* AIController = OwnerComp.GetAIOwner();
	const APawn* ControlledPawn = AIController ? AIController->GetPawn() : nullptr;
	const IAbilitySystemInterface* AbilitySystemInterface = Cast<IAbilitySystemInterface>(ControlledPawn);
	const UAbilitySystemComponent* ASC = AbilitySystemInterface ? AbilitySystemInterface->GetAbilitySystemComponent() : nullptr;

	const FGameplayTag EffectiveInputTag = InputTag.IsValid()
		? InputTag
		: UUExtraAbilitySystemStatic::GetLightAttackInputTag();
	if (ASC && EffectiveInputTag.IsValid())
	{
		for (const FGameplayAbilitySpec& Spec : ASC->GetActivatableAbilities())
		{
			if (Spec.IsActive() && Spec.Ability && Spec.GetDynamicSpecSourceTags().HasTagExact(EffectiveInputTag))
			{
				bActive = true;
				break;
			}
		}
	}

	return bInvert ? !bActive : bActive;
}

void UBTDecorator_IsAbilityActive::TickNode(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds)
{
	Super::TickNode(OwnerComp, NodeMemory, DeltaSeconds);
	ConditionalFlowAbort(OwnerComp, EBTDecoratorAbortRequest::ConditionResultChanged);
}
