#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BTTaskNode.h"
#include "GameplayTagContainer.h"
#include "BTTask_TriggerAbility.generated.h"

/**
 * 向受控 AI 的 ASC 发送一次输入 Tag。
 * 不指定具体 GA：由当前武器组/形态已授予且绑定该 InputTag 的能力自行响应，
 * 同一棵树可同时服务一阶段与二阶段的不同 GA。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API UBTTask_TriggerAbility : public UBTTaskNode
{
	GENERATED_BODY()

public:
	UBTTask_TriggerAbility();

	virtual EBTNodeResult::Type ExecuteTask(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory) override;

protected:
	// 要发送的 GameplayTag，例如 InputTag.LightAttack；由当前形态绑定了该 Tag 的 GA 响应
	UPROPERTY(EditAnywhere, Category = "Input")
	FGameplayTag InputTag;

	UPROPERTY(EditAnywhere, Category = "Input")
	bool bLogFailure = true;

private:
	void LogFailure(const FString& Reason) const;
};
