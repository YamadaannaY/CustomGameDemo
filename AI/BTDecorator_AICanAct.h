#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BTDecorator.h"
#include "BTDecorator_AICanAct.generated.h"

/**
 * AI 是否可行动：存活且当前没有激活受击/倒地 GA。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API UBTDecorator_AICanAct : public UBTDecorator
{
	GENERATED_BODY()

public:
	UBTDecorator_AICanAct();

	virtual bool CalculateRawConditionValue(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) const override;

protected:
	virtual void TickNode(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds) override;
};
