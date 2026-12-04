#pragma once

#include "CoreMinimal.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "ExtraCharacterNetworkMoveData.h"
#include "ExtraGameMovementComponent.generated.h"

class UCurveFloat;
class UCurveVector;

/*
 *  项目用CMC
 * -地面旋转：双层插值（目标朝向匀速逼近最后一次有效速度朝向+角色朝向指数逼近目标朝向） + 转向速率曲线（按速度档位读取）+ 相机转速放大（相机速度越大，转向速度越快以实现跟手效果）
 *  + 总角差增幅（离最终意图越远，第二层收敛越快；只减小跟踪滞后，不改变第一段匀速斜坡的峰值转速）
 *  （由 bUseCustomPhysicsRotation 控制，关闭后完全交回基类 PhysicsRotation）
 * -空中 / 游泳 / 飞行等其余模式：仍由基类 UCharacterMovementComponent::PhysicsRotation 处理
 * -MovementCurve 按速度档位驱动最大加速度/刹车减速度/地面摩擦
 */
UCLASS(ClassGroup=(Custom), meta=(BlueprintSpawnableComponent))
class EXTRACTGAMECHARACTER_API UExtraGameMovementComponent : public UCharacterMovementComponent
{
	GENERATED_BODY()

public:
	UExtraGameMovementComponent();

	virtual void BeginPlay() override;

	// 把旋转缓存同步到当前组件朝向：Montage 结束（MW 最终旋转生效）时调用，
	// 避免缓存最后一次有效旋转朝向停在转身前的朝向、结束后把角色往回带一帧
	void SyncRotationCache();

	// 自定义转向实现开关
	// true  = 使用本项目的完整转向逻辑（地面双层插值 + 速率曲线 + 相机转速放大）
	// false = 完全交回基类 UCharacterMovementComponent::PhysicsRotation，
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Character Movement (Rotation)")
	bool bUseCustomPhysicsRotation = true;

	// 空中（跳跃/下落）时转向的削弱系数：乘在地面转向速率上，越小空中越难转向。
	// 经验值：0.3 时 λ≈3.75，反向切换明显迟滞；0.6 左右响应接近地面
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="0.01", ClampMax="1.0"))
	float AirRotationScale = 0.6f;

	// 第一层插值速率（deg/s）：把缓存的 TargetRotation 匀速推向「速度方向」。越大目标跟得越紧
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="0.0"))
	float TargetRotationInterpSpeed = 800.f;

	// 第二层插值用的转向速率曲线：横轴 = 映射速度（0 停 / 1 走 / 2 跑 / 3 冲刺）
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)")
	TObjectPtr<UCurveFloat> RotationRateCurve;

	// 相机转速放大：相机 yaw 变化率达到 MaxCameraYawRate 时，转向速率放大到 MaxCameraYawRateMultiplier 倍。
	// 甩镜头越快角色跟得越紧，是「跟手」的来源
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="0.0"))
	float MaxCameraYawRate = 300.f;

	//将相机转速放大区间落到1-3之间
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="1.0"))
	float MaxCameraYawRateMultiplier = 3.f;
	
	// 第二层 λ 的最终上限（1/秒）
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="0.0"))
	float MaxGroundedRotationRate = 45.f;

	// 服务端朝向校验：单个 move 允许的最大角速度（度/秒）。
	// 取正常玩法的上限（第一段插值速率 × 相机倍率上限），正常操作不会触发，只有异常/作弊数据会被钳
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="0.0"))
	float MaxYawRateForValidation = 2500.f;

	// 校验容差：预算再放宽这个比例，避免正常的急停/转身被误伤
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="0.0"))
	float YawValidationTolerance = 0.2f;

	// 位移方向跟随输入：部分松手变向（如先松 D 再松 W）时，输入方向瞬时跳到新方向，
	// 但速度方向要慢得多才收敛，表现为「朝向已转正、脚下还在斜滑」。
	// 开启后每帧把水平速度方向按 VelocitySteerRate 旋转向当前输入方向（保持速度大小）。
	// 只修正前半球（夹角 < 90°）；反向/急变向仍交给原有的制动-调头逻辑。
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)")
	bool bSteerVelocityToInput = true;

	// 速度方向旋转限速（deg/s）。建议与第一层时间轴同量级（TargetRotationInterpSpeed）
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Rotation)", meta=(ClampMin="0.0"))
	float VelocitySteerRate = 720.f;

	// ── 移动曲线（MovementCurve）────────────────────────
	// 横轴 = 映射速度（0..3），根据Mapped后的速度区间值读其纵轴，其中：X = 加速度，Y = 减速度，Z = 地面摩擦
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Movement Curve)")
	TObjectPtr<UCurveVector> MovementCurve;

	// 三档移动模式的速度值获取，用于把当前速度映射到 0..3 的曲线横轴，在角色类BeginPlay中调用填入配置好的速度
	void SetGaitSpeeds(float InWalk, float InRun, float InSprint);

	// 停步请求（松手后、等落脚点进入停步动画的窗口）开关，由 AnimInstance 在停步状态变化时同步。
	void SetStopRequested(bool bRequested) { bStopRequested = bRequested; }

	// 停步窗口内的刹车减速度（cm/s²）。值越小滑得越远：松手速度 v 的滑行距离约为 v²/(2*该值)
	UPROPERTY(EditDefaultsOnly, Category="Character Movement (Stop)", meta=(ClampMin="0.0"))
	float StopBrakingDeceleration = 500.f;

	// 把当前速度映射到 0..3的区间内：0 = 停，1 = 走，2 = 跑，3 = 冲刺
	// 这样做的意义是为了换速度数据时曲线不用重画
	float GetMappedSpeed() const;

	/*根据当前速度被Mapped后的值作为曲线横轴值，读出对应纵轴值值*/
	
	virtual float GetMaxAcceleration() const override;
	virtual float GetMaxBrakingDeceleration() const override;
	virtual void PhysWalking(float DeltaTime, int32 Iterations) override;
	
	virtual void PhysicsRotation(float DeltaTime) override;

	// 服务端处理一次客户端移动：期间抑制本项目/原生的旋转计算，
	// Super 完成后用客户端这次移动的结束朝向覆盖胶囊朝向。
	virtual void ServerMove_PerformMovement(const FCharacterNetworkMoveData& MoveData) override;

private:
	// 已松手、但速度仍高于此值时也继续回正朝向
	UPROPERTY(EditDefaultsOnly,Category="Character Movement (Rotation)",meta=(ClampMin="0.0"))
	float FallbackRotationSpeed = 30.f;
	
	//地面转向主体核心
	void CustomPhysicsRotation(float DeltaTime);

	//空中转向：与地面同一套双层插值，速率乘 AirRotationScale
	void CustomAirRotation(float DeltaTime);

	// 临时调试用：空中转向日志节流时间，排查完成后删除
	float DebugAirRotLogTime = 0.f;
	
	/* 双层插值：TargetRotation 匀速逼近目标，角色再指数逼近 TargetRotation
	 * 原生PhysicsRot目标朝向为加速度方向，用RotationRate单层插值逼近，这导致切换输入时方向跳变，插值会在旋转最开始速度很快，然后指数衰减
	 * 而且只有一个Rate参数，同时决定了起手跳变速度和收敛速度
	 * 双层插值将输入跳变这个过程也进行常数插值，用一个专门的输入方向插值速度，获得这个过程中的加速度方向值，而角色CompRot指数逼近此方向值
	 */
	void SmoothCharacterRotation(const FRotator& Target, float TargetInterpSpeed, float ActorInterpSpeed, float DeltaTime);

	// 本帧第二层插值速率（deg/s）= 速率曲线(映射速度) × 相机转速放大
	float CalculateGroundedRotationRate() const;

	// 把水平速度方向按限速旋转向当前输入方向（见 bSteerVelocityToInput）
	void SteerVelocityTowardsInput(float DeltaTime);
	
	// 本帧相机 yaw 变化率（deg/s）
	float GetCameraYawRate() const { return CachedCameraYawRate; }

	float GaitWalkSpeed = 250.f;
	float GaitRunSpeed = 600.f;
	float GaitSprintSpeed = 800.f;

	// 两层插值里被平滑的「中间目标」朝向
	FRotator TargetRotation = FRotator::ZeroRotator;

	// 最后一次有效输入方向：无输入 / 速度过低时沿用，避免松手瞬间目标方向乱飘
	FRotator LastRotationTarget = FRotator::ZeroRotator;

	float LastCameraYaw = 0.f;
	float CachedCameraYawRate = 0.f;

	// 停步窗口标记，见 SetStopRequested
	bool bStopRequested = false;

	// 仅在 ServerMove_PerformMovement 调用 Super 期间为 true：
	// 用于抑制服务端自己的 PhysicsRotation，避免覆盖客户端朝向。
	bool bSuppressServerRotation = false;

	// 自定义 MoveData 容器，必须在组件生命周期内持久存在
	FExtraCharacterNetworkMoveDataContainer CustomNetworkMoveDataContainer;
};
