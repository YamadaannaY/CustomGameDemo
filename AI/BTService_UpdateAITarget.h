#pragma once

#include "CoreMinimal.h"
#include "BehaviorTree/BTService.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "BTService_UpdateAITarget.generated.h"

/**
 * 周期寻找检测范围内最近的存活玩家，写入黑板对象 Key（通常为 TargetActor）。
 * 感知关闭时清空目标；当前目标仍有效且在范围内则保持。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API UBTService_UpdateAITarget : public UBTService
{
	GENERATED_BODY()

public:
	UBTService_UpdateAITarget();

	virtual void InitializeFromAsset(UBehaviorTree& Asset) override;

protected:
	virtual void TickNode(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds) override;

	UPROPERTY(EditAnywhere, Category = "AI|Target", meta = (ClampMin = "0.0"))
	float DetectRange = 1500.f;

	UPROPERTY(EditAnywhere, Category = "AI|Target")
	FBlackboardKeySelector TargetActorKey;
};
