#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BTDecorator.h"
#include "GameplayTagContainer.h"
#include "BTDecorator_IsAbilityActive.generated.h"

/**
 * 判断当前形态下绑定指定 InputTag 的 GA 是否正在激活；可按需取反。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API UBTDecorator_IsAbilityActive : public UBTDecorator
{
	GENERATED_BODY()

public:
	UBTDecorator_IsAbilityActive();

	virtual bool CalculateRawConditionValue(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) const override;

protected:
	virtual void TickNode(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds) override;

	UPROPERTY(EditAnywhere, Category = "Input")
	FGameplayTag InputTag;

	UPROPERTY(EditAnywhere, Category = "Input")
	bool bInvert = false;
};
