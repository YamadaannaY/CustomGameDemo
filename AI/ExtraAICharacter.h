#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "ExtraAICharacter.generated.h"

/**
 * AI 怪物基类
 *
 * 胶囊显式 Block 武器扫描通道，使玩家攻击的轨迹扫描能命中本 Actor。
 * 后续真实怪物（会移动/攻击）直接继承本类即可。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API AExtraAICharacter : public AExtraCharacter
{
	GENERATED_BODY()

public:
	AExtraAICharacter(const FObjectInitializer& ObjectInitializer);

	// 血量归零时是否立即回满。训练/调试用「不死」开关。
	UPROPERTY(EditAnywhere,Category = "AI|Combat")
	bool bRefillHealthOnZero = false;

protected:
	virtual void BeginPlay() override;

	// 木桩不配 WeaponDataAsset，GAS 初始化后跳过默认武器装备
	virtual bool ShouldInitDefaultWeaponOnASCInit() const override { return false; }

	// 武器扫描通道：胶囊需 Block 该通道才会被 SweepMultiByChannel 命中
	// （与武器组件 WeaponTraceChannel 默认值一致，可在 BP 中联动配置）
	UPROPERTY(EditDefaultsOnly, Category = "AI|Collision")
	TEnumAsByte<ECollisionChannel> WeaponTraceChannel = ECC_GameTraceChannel1;
};
