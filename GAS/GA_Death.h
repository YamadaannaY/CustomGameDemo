// Copyright Yu. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ExtraPassiveGameplayAbility.h"
#include "Engine/EngineTypes.h"
#include "GA_Death.generated.h"

class UAnimMontage;

/**
 * 死亡（被动 GA）。
 * 触发：AttributeSet 检测到生命值归零时发 ability.death，
 *       由 AbilityTriggers 收到并激活本 GA。
 * 流程：播死亡动画 → 角色死亡状态复制到各端（禁输入 / 关玩家碰撞 / 不可命中）
 *       → RespawnDelay 后在 StartSpot（缺失回落出生点）复活并重置战斗属性。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API UGA_Death : public UExtraPassiveGameplayAbility
{
	GENERATED_BODY()

public:
	UGA_Death();

	virtual void EndAbility(const FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* ActorInfo,
		const FGameplayAbilityActivationInfo ActivationInfo, bool bReplicateEndAbility, bool bWasCancelled) override;

protected:
	virtual void OnReactActivated(const FGameplayEventData* TriggerEventData) override;

	// 死亡动画。
	UPROPERTY(EditDefaultsOnly, Category = "Death|Montage")
	TObjectPtr<UAnimMontage> DeathMontage;

	// 复活时间（秒）
	UPROPERTY(EditDefaultsOnly, Category = "Death", meta = (ClampMin = "0.0"))
	float RespawnTime = 10.f;

	// 关闭则死亡后不自动复活
	UPROPERTY(EditDefaultsOnly, Category = "Death")
	bool bAutoRespawn = true;

private:
	UFUNCTION()
	void OnRespawnTimer();

	void PlayDeathMontage();

	// 服务端执行一次复活收尾：正常计时到期与 EndAbility 兜底共用
	void RespawnIfDead();

	FTimerHandle RespawnTimerHandle;
};
