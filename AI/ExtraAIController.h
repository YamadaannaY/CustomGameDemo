#pragma once

#include "CoreMinimal.h"
#include "AIController.h"
#include "GameplayTagContainer.h"
#include "ExtraAIController.generated.h"

class AExtraCharacter;
class UExtraAbilitySystemComponent;

/**
 * FeiXue AI 控制器：距离感知 + NavMesh 追击 + 自动普攻连段。
 * 只在服务端决策；受击/倒地由 ASC 的被动 GA 处理，本控制器只做停手门控。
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
	// 检测到玩家的最大距离（cm）
	UPROPERTY(EditDefaultsOnly, Category = "AI|Perception", meta = (ClampMin = "0.0"))
	float DetectRange = 1500.f;

	// 进入该水平距离后停止追击并开始攻击（cm）
	UPROPERTY(EditDefaultsOnly, Category = "AI|Perception", meta = (ClampMin = "0.0"))
	float AttackRange = 200.f;

	// 重新扫描玩家的间隔（秒）
	UPROPERTY(EditDefaultsOnly, Category = "AI|Perception", meta = (ClampMin = "0.01"))
	float TargetRefreshInterval = 0.2f;

	// 追击时重新发起寻路请求的最小间隔（秒）
	UPROPERTY(EditDefaultsOnly, Category = "AI|Movement", meta = (ClampMin = "0.01"))
	float RepathInterval = 0.5f;

	// 攻击范围内发送轻击输入的间隔（秒），连续按下会推进连段
	UPROPERTY(EditDefaultsOnly, Category = "AI|Attack", meta = (ClampMin = "0.01"))
	float AttackPressInterval = 0.2f;

	// 触发普攻 GA 的输入 Tag
	UPROPERTY(EditDefaultsOnly, Category = "AI|Attack")
	FGameplayTag AttackInputTag;

private:
	void RefreshTarget(float Now);
	AActor* FindTarget() const;
	void UpdateChase(AActor* TargetActor, float Now);
	void UpdateAttack(float Now);
	void FaceTarget(const AActor* TargetActor);
	void PressAttackInput();
	void StopChase();

	// 受击 / 倒地 GA 是否正在激活
	bool IsReactionActive() const;

	// 当前操控角色是否已死亡
	bool IsControlledCharacterDead() const;

	AExtraCharacter* GetControlledCharacter() const;
	UExtraAbilitySystemComponent* GetControlledASC() const;

	TWeakObjectPtr<AActor> Target;
	TWeakObjectPtr<AActor> MoveGoal;

	bool bPerceptionEnabled = true;

	float LastTargetRefreshTime = -1000.f;
	float LastPathRequestTime = -1000.f;
	float LastAttackPressTime = -1000.f;
};
