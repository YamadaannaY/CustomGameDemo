#include "BTDecorator_AICanAct.h"
#include "Abilities/GameplayAbility.h"
#include "AbilitySystemComponent.h"
#include "AbilitySystemInterface.h"
#include "AIController.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"

UBTDecorator_AICanAct::UBTDecorator_AICanAct()
{
	NodeName = TEXT("AI Can Act");
	INIT_DECORATOR_NODE_NOTIFY_FLAGS();
	FlowAbortMode = EBTFlowAbortMode::Both;
}

bool UBTDecorator_AICanAct::CalculateRawConditionValue(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) const
{
	const AAIController* AIController = OwnerComp.GetAIOwner();
	const AExtraCharacter* SelfCharacter = AIController ? Cast<AExtraCharacter>(AIController->GetPawn()) : nullptr;
	if (!SelfCharacter || SelfCharacter->IsDead())
	{
		return false;
	}

	const IAbilitySystemInterface* AbilitySystemInterface = Cast<IAbilitySystemInterface>(SelfCharacter);
	const UAbilitySystemComponent* ASC = AbilitySystemInterface ? AbilitySystemInterface->GetAbilitySystemComponent() : nullptr;
	if (!ASC)
	{
		return true;
	}

	const FGameplayTag HitReactTag = UUExtraAbilitySystemStatic::GetHitReactEventTag();
	const FGameplayTag KnockDownTag = UUExtraAbilitySystemStatic::GetKnockDownEventTag();

	for (const FGameplayAbilitySpec& Spec : ASC->GetActivatableAbilities())
	{
		if (!Spec.IsActive() || !Spec.Ability)
		{
			continue;
		}

		const FGameplayTagContainer& AssetTags = Spec.Ability->GetAssetTags();
		if (AssetTags.HasTagExact(HitReactTag) || AssetTags.HasTagExact(KnockDownTag))
		{
			return false;
		}
	}

	return true;
}

void UBTDecorator_AICanAct::TickNode(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds)
{
	Super::TickNode(OwnerComp, NodeMemory, DeltaSeconds);
	ConditionalFlowAbort(OwnerComp, EBTDecoratorAbortRequest::ConditionResultChanged);
}
