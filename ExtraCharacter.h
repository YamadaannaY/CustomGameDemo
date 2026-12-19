#pragma once

#include "CoreMinimal.h"
#include "AbilitySystemInterface.h"
#include "GenericTeamAgentInterface.h"
#include "GameFramework/Character.h"
#include "ExtraCharacter.generated.h"

class UExtraAbilitySystemComponent;
class UExtraGameWeaponComponent;
class UExtraGameAttributeSet;
class UOverHeadStatsGauge;
class UAnimInstance;

UCLASS()
class EXTRACTGAMECHARACTER_API AExtraCharacter : public ACharacter, public IAbilitySystemInterface, public IGenericTeamAgentInterface
{
	GENERATED_BODY()

public:
	AExtraCharacter(const FObjectInitializer& ObjectInitializer);

	virtual UAbilitySystemComponent* GetAbilitySystemComponent() const override;

	// 获取 Owner 骨骼网格的动画实例
	UAnimInstance* GetOwnerAnimInstance() const;

	virtual void PossessedBy(AController* NewController) override;
	
	virtual void GetLifetimeReplicatedProps(TArray<class FLifetimeProperty>& OutLifetimeProps) const override;
	
	// ── GAS 初始化（由 Controller OnPossess 调用）─────────────
	virtual void ServerSideInit();

	// ── 死亡 / 复活 ─────────────────────────────────────────────
	// 死亡状态：服务端 SetDead 权威置位，复制到各端驱动输入/碰撞/State.Dead 表现
	bool IsDead() const { return bIsDead; }

	// 服务端权威：进入/退出死亡
	void SetDead(bool bDead);

	// 复活点：优先 PC::StartSpot，缺失回落到 BeginPlay 记录的出生点
	void ResolveRespawnTransform(FVector& OutLocation, FRotator& OutRotation) const;

	// 服务端复活处理：停移动、传送、战斗属性全重置（生命/耐力满，护盾/能量 0）
	void RespawnReset(const FVector& Location, const FRotator& Rotation);

	// ── 组件访问器 ─────────────────────────────────────────────
	UFUNCTION(BlueprintPure, Category = "Weapon")
	UExtraGameWeaponComponent* GetWeaponComponent() const { return WeaponComponent; }

	// GAS 是否已初始化（防止 OnPossess 重复调用）
	bool bGASInitialized = false;

	// 跳跃高度（cm）。BeginPlay 时按当前重力换算成 JumpZVelocity 写入移动组件，
	// 便于在编辑器里直接填目标高度而非初速度。默认 90 与引擎默认 JumpZVelocity=420 一致。
	UPROPERTY(EditDefaultsOnly, Category = "Character Movement (Jumping)", meta = (ClampMin = "0.0"))
	float JumpHeight = 90.f;
	

	virtual void SetGenericTeamId(const FGenericTeamId& NewTeamID) override;

	/** Retrieve team identifier in form of FGenericTeamId */
	virtual FGenericTeamId GetGenericTeamId() const override;

	// 击飞推力：各端本地执行 LaunchCharacter。本地控制角色若只在服务端推，
	UFUNCTION(NetMulticast, Reliable)
	void MulticastLaunchCharacter(const FVector& LaunchVelocity, bool bOverrideXY, bool bOverrideZ);

protected:
	virtual void BeginPlay() override;

	// 子类覆写：ASC 初始化后是否装备默认武器组（AI 无武器数据时跳过）
	virtual bool ShouldInitDefaultWeaponOnASCInit() const { return true; }

	// 各端本地表现：State.Dead loose tag、碰撞、本地输入、子类回调
	void ApplyDeadState(bool bDead);

	// 子类覆写：清/恢复自己的输入状态与计时器
	virtual void OnDeathStateChanged(bool bDead) {}

	UFUNCTION()
	void OnRep_bIsDead();

	// 这里处理WidgetComp尺寸配置，构造函数中无法实时读取BP中配置的新值
	virtual void OnConstruction(const FTransform& Transform) override;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "UI")
	float OverHeadGaugeXSize = 300.f;
	
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "UI")
	float OverHeadGaugeYSize = 30.f;

	//世界模式下 DrawSize 是 cm（300x30 就是 3 米宽），所以整体靠缩放收到合适大小
	//（DrawSize 同时是 UMG 画布，不能直接改小，见 ExtraCharacter.cpp 的 OnConstruction）
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "UI")
	float OverHeadGaugeWorldScale = 0.5f;

	// ── GAS ────────────────────────────────────────────────────
	UPROPERTY(VisibleDefaultsOnly, BlueprintReadOnly, Category = "GAS")
	TObjectPtr<UExtraAbilitySystemComponent> AbilitySystemComponent;

	// ── 武器系统 ───────────────────────────────────────────────
	UPROPERTY(VisibleDefaultsOnly, BlueprintReadOnly, Category = "Weapon")
	TObjectPtr<UExtraGameWeaponComponent> WeaponComponent;
	
	/***********UI************/

	FTimerHandle HeadStatGaugeVisibilityUpdateTimerHandle;
	FTimerHandle HeadStatGaugeRotTimerHandle;
	
	//Gauge可视组件
	UPROPERTY(VisibleAnywhere, Category="UI")
	class UWidgetComponent*OverHeadWidgetComponent;

	//头顶血条 Widget 类（蓝图里配置为 OverHeadStatsGauge 的蓝图子类）
	UPROPERTY(EditDefaultsOnly, Category="UI")
	TSubclassOf<UOverHeadStatsGauge> OverHeadWidgetClass;

	//判断距离是否隐藏组件Timer的更新间隔
	UPROPERTY(EditDefaultsOnly, Category="UI")
	float HeadStatGaugeVisibilityUpdateGap = 0.02f;

	//血条朝向相机的更新间隔
	UPROPERTY(EditDefaultsOnly, Category="UI")
	float HeadStatGaugeRotationUpdateGap = 0.02f;

	//要判断距离的平方（以节省开方计算性能为目的）
	UPROPERTY(EditDefaultsOnly, Category="UI")
	float HeadStatGaugeVisibilityRangeSquared = 10000000.f;
	
	
	//配置Gauge可视组件，将Component转为配置好的GaugeWidget类，并为其绑定委托
	void ConfigureOverHeadStatusWidget();

	//客户端调用，Timer绑定的回调，对客户端的本地Actor调用，根据与本地客户端角色实例的距离判断是否要显示自己的OverheadUI
	void UpdateHeadGaugeVisibility() const ;
	
	void UpdateHeadGaugeRotation() const ;

	//Death状态下在客户端调用，判断是否显示OverHeadWidget
	void SetStatusGaugeEnabled(bool bEnabled);
	
	bool IsLocallyControlledByPlayer() const 
	{
		//本地Controller
		return GetController() && GetController()->IsLocalPlayerController();
	}
	
	
private:
	UPROPERTY(Replicated)
	FGenericTeamId TeamID;

	// 死亡状态：服务端置位后复制到各端，OnRep 在本地挂 State.Dead 并做表现
	UPROPERTY(ReplicatedUsing = OnRep_bIsDead)
	bool bIsDead = false;

	// 服务端 BeginPlay 记录的出生 Transform（StartSpot 缺失时兜底）
	FVector SpawnLocation = FVector::ZeroVector;
	FRotator SpawnRotation = FRotator::ZeroRotator;

	// 死亡时缓存的胶囊响应，复活时还原
	ECollisionResponse CachedPawnCollisionResponse = ECR_Block;
	ECollisionResponse CachedWeaponTraceCollisionResponse = ECR_Block;
};
