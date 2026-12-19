#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "GameFramework/Actor.h"
#include "ExtractGameCharacter/GAS/ExtraGameplayTypes.h"
#include "ExtraProjectile.generated.h"

class UGameplayEffect;
class UAbilitySystemComponent;
class UPrimitiveComponent;
class UProjectileMovementComponent;

/** 命中判定模式：决定碰撞通道怎么配、命中后投射物是否继续飞 */
UENUM()
enum class EProjectileHitMode : uint8
{
	// 撞击即停：命中任何阻挡物都停下并销毁（箭矢）
	BlockStop,
	// 穿透：命中 Pawn 只结算不停止，撞到静态几何才停下销毁（剑气）
	PassThrough,
};

/**
 * 投射物基类：飞行、命中结算、生命周期。
 *
 * 派生类在构造函数里自定义碰撞体（球 / 盒）与视觉以匹配不同类型投射物需求。
 * 再调 SetupProjectileCollision完成公共配置
 * 生成时由 GA 调 InitProjectile 注入方向、速度与伤害 GE。
 */
UCLASS(Abstract)
class EXTRACTGAMECHARACTER_API AExtraProjectile : public AActor
{
	GENERATED_BODY()

public:
	AExtraProjectile();

	virtual void BeginPlay() override;
	// 生成后注入具体飞行与伤害参数，公共函数由GA具体配置
	// InRollOffset：绕飞行轴的滚转偏移（度），只改投射物朝向、不改飞行方向；0 = 不倾斜，AN可编辑
	void InitProjectile(AActor* InSource, TSubclassOf<UGameplayEffect> InDamageEffect, int32 InAbilityLevel,
	                    const FVector& InDir, float InSpeed, float InLifeTime, float InRollOffset = 0.f);

	// 命中时给来源加的能量
	void SetEnergyOnHit(float InEnergyOnHit) { EnergyOnHit = InEnergyOnHit; }

	// 命中时使用的伤害段（不同箭矢/剑气可以有不同系数）；空 = 100% 攻击力单段
	void SetDamageSegments(const TArray<FDamageSegment>& InSegments) { DamageSegments = InSegments; }

protected:
	//由各个子类决定碰撞形状和Move配置，并按 HitMode 配好碰撞通道与命中回调
	void SetupProjectileCollision(UPrimitiveComponent* InCollision, UProjectileMovementComponent* InMovement);

	// 创建并配置通用的 ProjectileMovement 子对象（子类在构造函数中调用）
	UProjectileMovementComponent* CreateProjectileMovement(UPrimitiveComponent* UpdatedComponent, bool bRotationFollowsVelocity);

	// 命中一个 Actor：可伤害的敌方且权威端则结算 GE；同一目标只结算一次
	void ProcessHit(AActor* HitActor);

	//TeamID判断
	bool IsDamageableEnemy(AActor* Victim) const;

	//应用伤害
	void ApplyProjectileDamage(AActor* Victim) const;

	// 命中时按 EnergyOnHit 给来源累积能量（封顶由属性集处理）
	void ApplySourceEnergy(float Amount) const;

	void DestroyProjectile();

	// 撞击停止：撞到墙，或非穿透模式下命中目标
	UFUNCTION()
	void HandleProjectileStopped(const FHitResult& ImpactResult);

	// 穿透模式的命中回调，结算伤害+获取能量
	UFUNCTION()
	void HandleBeginOverlap(UPrimitiveComponent* OverlappedComp, AActor* OtherActor, UPrimitiveComponent* OtherComp,
	                        int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	// 命中判定模式，派生类构造函数中显式指定
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Projectile")
	EProjectileHitMode HitMode = EProjectileHitMode::BlockStop;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Projectile")
	TObjectPtr<UPrimitiveComponent> CollisionComponent;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Projectile")
	TObjectPtr<UProjectileMovementComponent> ProjectileMovement;

	// 命中后应用的伤害 GE（由 InitProjectile 注入，留空 = 命中不造成伤害只销毁）
	UPROPERTY(EditDefaultsOnly, Category = "Projectile|Damage")
	TSubclassOf<UGameplayEffect> DamageEffectClass;

private:
	// 获取伤害来源的 ASC；源无效/无 ASC 返回 nullptr
	UAbilitySystemComponent* GetSourceAbilitySystemComponent() const;

	// 伤害源，弱引用：源死亡/销毁后已射出的投射物仍安全飞行
	TWeakObjectPtr<AActor> SourceActor;

	// 穿透型已结算过的目标，避免同一目标被反复结算
	TSet<TWeakObjectPtr<AActor>> HitActors;

	int32 AbilityLevel = 1;

	// 命中时给来源加的能量（由发射 GA 认领后注入）
	float EnergyOnHit = 0.f;

	// 命中伤害段（由发射 GA 按发射顺序注入）；空 = 100% 攻击力单段
	TArray<FDamageSegment> DamageSegments;

	// 本投射物是否已结算过能量：穿透型剑气命中多个目标时只加一次
	bool bEnergyGranted = false;

	// 超时销毁定时器
	FTimerHandle LifeTimerHandle;
};
