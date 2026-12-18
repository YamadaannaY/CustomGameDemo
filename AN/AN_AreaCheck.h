
#pragma once

#include "CoreMinimal.h"
#include "AN_SendGameplayEvent.h"
#include "ExtractGameCharacter/GAS/ExtraGameplayTypes.h"
#include "AN_AreaCheck.generated.h"

/**
 * 范围伤害 AN：在动画帧上发送「范围伤害」事件
 */
UCLASS()
class EXTRACTGAMECHARACTER_API UAN_AreaCheck : public UAN_SendGameplayEvent
{
	GENERATED_BODY()

public:
	// 固定发送 ability.area.damage
	virtual FGameplayTag GetEventTag() const override;

	// 圆心来源。默认 Inherit：跟随 GA 配置
	UPROPERTY(EditAnywhere, Category = "Area Check")
	EAreaCenterMode CenterMode = EAreaCenterMode::Inherit;

	// 圆心相对角色位置的偏移（角色局部空间：X=前、Y=右，按角色朝向旋转；Z 忽略）。仅 CenterMode=Owner 时可配置
	UPROPERTY(EditAnywhere, Category = "Area Check", meta = (EditCondition = "CenterMode == EAreaCenterMode::Owner"))
	FVector CenterOffset = FVector::ZeroVector;

	// 检测半径（cm）。<=0 表示沿用 GA 自身配置的 AreaDamageRadius
	UPROPERTY(EditAnywhere, Category = "Area Check")
	float Radius = 0.f;

	// 伤害窗口标识：与 GA 攻击段表 DamageWindows 里的 WindowId 对应，使用对应Id下的伤害Segment，默认为空，即应用保底伤害配置；
	UPROPERTY(EditAnywhere, Category = "Area Check")
	FName DamageWindowId = NAME_None;

protected:
	virtual void BuildEventData(FGameplayEventData& OutEventData, USkeletalMeshComponent* MeshComp) override;
};
