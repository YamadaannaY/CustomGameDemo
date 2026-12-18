#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "ExtraAIController.generated.h"

class AExtraCharacter;
class UBehaviorTree;
class UExtraAbilitySystemComponent;

/**
 * FeiXue AI 控制器：只负责行为树启动、感知开关同步与 ABP 寻路状态写入。
 * 追踪、攻击、受击停手等决策全部由 BehaviorTreeAsset 驱动。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API AExtraAIController : public AAIController
{
	GENERATED_BODY()

public:
	AExtraAIController();

	virtual void Tick(float DeltaSeconds) override;
	virtual void OnPossess(APawn* InPawn) override;
	virtual void OnUnPossess() override;

	// 权威端开关感知：关闭后立即停手变成木桩，受击 GA 不受影响
	void SetPerceptionEnabled(bool bEnabled);

	UFUNCTION(BlueprintPure, Category = "AI")
	bool IsPerceptionEnabled() const { return bPerceptionEnabled; }

protected:
	// 行为树资产，在控制器蓝图 Class Defaults 中配置
	UPROPERTY(EditDefaultsOnly, Category = "AI|BehaviorTree")
	TObjectPtr<UBehaviorTree> BehaviorTreeAsset;

	// 黑板中同步感知开关的 Bool Key 名称
	UPROPERTY(EditDefaultsOnly, Category = "AI|BehaviorTree")
	FName PerceptionEnabledBlackboardKey = TEXT("bPerceptionEnabled");

private:
	void SyncPerceptionToBlackboard();
	void SetMoveInputActive(bool bActive);
	AExtraCharacter* GetControlledCharacter() const;
	UExtraAbilitySystemComponent* GetControlledASC() const;

	bool bPerceptionEnabled = true;
};
