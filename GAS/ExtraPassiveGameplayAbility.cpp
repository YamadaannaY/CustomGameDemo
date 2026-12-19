#include "ExtraPassiveGameplayAbility.h"

UExtraPassiveGameplayAbility::UExtraPassiveGameplayAbility()
{
	NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::ServerInitiated;
}

void UExtraPassiveGameplayAbility::ActivateAbility(const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo, const FGameplayAbilityActivationInfo ActivationInfo,
	const FGameplayEventData* TriggerEventData)
{
	// 门控交给 ActivationBlockedTags（霸体等 tag 在激活前就被拒），这里只做转发
	OnReactActivated(TriggerEventData);
}
