#pragma once

#include "CoreMinimal.h"
#include "ExtraCharacter.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "MotionWarpingComponent.h"
#include "ExtraPlayerCharacter.generated.h"

class UAnimMontage;
class UExtraGameAnimInstance;
class UExtraGameMovementComponent;

// 松手时客户端判定出的动作意图。判定依赖客户端的输入时长与 TargetYaw，服务器算不出来，
// 因此随 Server_SetMoveInputState 一并上传，由服务器执行与客户端相同的分支，各模拟端也使用服务端的权威值播对应动画。
UENUM()
enum class EMoveReleaseAction : uint8
{
	None,           // 不触发停步
	RequestStop,    // 长按
	QuickStopLeft,  // 轻触 + 小角差：左急停 Montage
	QuickStopRight, // 轻触 + 小角差：右急停 Montage
	Turn,           // 冲刺中轻触 + 大角差：专属转身 Montage（MW 扭转朝向）
	StopLeft,       // 跑步停步（左脚）
	StopRight,      // 跑步停步（右脚）
	StopWalkLeft,   // 走路停步（左脚）
	StopWalkRight,  // 走路停步（右脚）
	StopSprintLeft, // 冲刺停步（左脚）
	StopSprintRight,// 冲刺停步（右脚）

	// 起跳选段：经 RepPendingAction 通道同步给模拟端（与停步动作共用一条复制通道）
	JumpLeft,
	JumpRight,
};

// 停步 Montage 所属步态。松手瞬间锁定：长按停步要等下一个 FootPlant 才起播，
// 那时 bIsSprinting 已被清掉，无法再用当前状态反推。
UENUM()
enum class EStopMontageGait : uint8
{
	Run,
	Walk,
	Sprint
};

UCLASS()
class EXTRACTGAMECHARACTER_API AExtraPlayerCharacter : public AExtraCharacter
{
	GENERATED_BODY()

public:
	AExtraPlayerCharacter(const FObjectInitializer& ObjectInitializer);

protected:
	virtual void BeginPlay() override;

	// 死亡/复活：清空战斗输入状态与计时器，复活时恢复移动输入与空中闪避
	virtual void OnDeathStateChanged(bool bDead) override;

public:
	virtual void Tick(float DeltaTime) override;

	virtual void GetLifetimeReplicatedProps(TArray<class FLifetimeProperty>& OutLifetimeProps) const override;
	
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	virtual void PawnClientRestart() override;

	virtual void Jump() override;

	FORCEINLINE UMotionWarpingComponent* GetMotionWarpingComponent() const { return MotionWarpingComp; }

	bool GetWalkMode() const { return  bWalkMode; }

	// 是否处于冲刺
	FORCEINLINE bool IsSprinting() const { return bIsSprinting; }

	// 松手瞬间锁定的停步步态，AnimInstance 在 FootPlant 时取用
	FORCEINLINE EStopMontageGait GetPendingStopGait() const { return PendingStopGait; }

	// 冲刺模式开关：权威端部分GA_Evade进入冲刺时置 true，
	// 松手瞬间 Server_SetMoveInputState 置 false；客户端/模拟端不做本地写入。
	// bIsSprinting 复制到所有端，OnRep 里同步 AnimInstance 的 Sprint 闸门
	void SetSprinting(bool bSprinting)
	{
		if (!HasAuthority())
		{
			return;
		}
		bIsSprinting = bSprinting;
	}

	// 进入冲刺（权威端）：置位并开启确认窗口计时。
	// 窗口内闪避触发键松开，到时自动退出冲刺回 jogging；持续按住则保留冲刺。
	void BeginSprint();

	// 退出冲刺（权威端清计时与复制值，各端清 AnimInstance 闸门）
	void EndSprint();

	FORCEINLINE bool HasMoveInput() const { return bHasMoveInput; }

	// AI 没有输入组件，由 AIController 在权威端写入“移动中”状态；复制到模拟端驱动 ABP 的移动状态机
	void SetAIControllerMoveInput(bool bHasInput);

	// 是否处于跳跃滞空（动画层区分「起跳」与「掉落」用；各端均可读的复制值）
	FORCEINLINE bool IsJumping() const { return bIsJumping; }

	//获取当前输入相对于摄像机视角的方向
	FORCEINLINE const FVector& GetInputDirection() const { return InputDirection; }

	// 短按/长按分界（秒）：idle 松手结算时，短于它走急停/转身，长于它走停步。
	// 停步管线中的新按下会立即取消停步、恢复输入，不受这个阈值限制
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Movement|Stop", meta=(ClampMin="0.0"))
	float MoveHoldResumeTime = 0.2f;

	// 锁定/解锁移动输入
	void SetMovementInputLocked(bool bLocked) { bMovementInputLocked = bLocked; }
	
	// 普攻键是否处于按住状态
	FORCEINLINE bool IsHoldingAttack() const { return bHoldingAttack; }

	// 本次按下是否已长按达到重击判定阈值
	FORCEINLINE bool IsLongPressed() const { return bLongPressed; }

	// 技能键（E）是否仍被按住：长按到居合检测帧才允许交接进居合
	FORCEINLINE bool IsHoldingSkill() const { return bHoldingSkill; }

	// Skill01 释放后置位：下一次普攻连段直接从最后一段起（该段额外充能）
	void MarkSkill01ComboBoost() { bSkill01ComboBoost = true; }

	// 读取并清位E技能后的强化攻击
	bool ConsumeSkill01ComboBoost();

	// 从DT中获取重击所需的能量值
	float GetHeavyComboEnergyNeed() const;
	
	// 相机组件访问器（供 UCombatCameraComponent 解析）
	FORCEINLINE class USpringArmComponent* GetCameraBoom() const { return CamBoom; }
	FORCEINLINE class UCameraComponent* GetFollowCamera() const { return ViewCam; }

	// 锁定组件访问器（攻击 GA 经此读取锁定目标）
	FORCEINLINE class ULockOnComponent* GetLockOnComponent() const { return LockOnComponent; }

	// 当前锁定目标（转发到锁定组件，无组件/无目标时为空）
	AActor* GetLockTarget() const;

	// ── 空中闪避次数（本次浮空的空中 Evade 预算）─────────────────────
	// 空中 Evade 激活消耗 1 次；空中攻击恢复 1 次（每浮空仅首次生效）；
	// 预算耗尽后空中 Evade 无法再激活，落地时重置。保证每次浮空最多 MaxAirEvadeCharges 次空中闪避。
	FORCEINLINE bool CanUseAirEvade() const { return AirEvadeCharges > 0; }
	void ConsumeAirEvade();
	// 空中攻击恢复一次空中闪避（每浮空仅首次生效，最高恢复到上限）
	void GrantAirEvadeCharge();
	// 落地时重置本次浮空的空中闪避预算
	void ResetAirEvadeCharges();

	
	//Walk模式最大速度
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Movement", meta=(ClampMin="0.0"))
	float WalkSpeed = 250.f;

	//Run模式最大速度
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Movement", meta=(ClampMin="0.0"))
	float RunSpeed = 600.f;
	
	//Sprint（冲刺）最高速度，物理 MaxWalkSpeed 与动画 PlayRate 归一统一引用此值
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Movement|Sprint", meta=(ClampMin="0.0"))
	float SprintSpeed = 800.f;
	
	// 停步起播入口：按松手瞬间锁定的步态选对应资产，客户端在 FootPlant 时把步态一并告诉服务器
	// bLeft : 左右停步
	// Gait : 哪个步态的停步动画
	void PlayStopMontageForMode(bool bLeft, EStopMontageGait Gait);

	//RPC发给服务端让它也播相同的停步动画，只慢一个发送时间
	UFUNCTION(Server, Reliable)
	void Server_NotifyStopMontagePlayed(bool bLeft, EStopMontageGait Gait);

	// 起跳起播入口：按最近落地的脚选段，不等下一个 FootPlant
	void PlayJumpMontage(bool bLeft);

	// 是否为起跳 Montage：移动组件据此在跳跃期间放行移动输入转向
	FORCEINLINE bool IsJumpTakeoffMontage(const UAnimMontage* Montage) const
	{
		return Montage && (Montage == LeftJumpMontage || Montage == RightJumpMontage);
	}

	// 起跳选段同步给服务端与模拟端（与停步共用 RepPendingAction 通道）
	UFUNCTION(Server, Reliable)
	void Server_NotifyJumpMontagePlayed(bool bLeft);

	// 冲刺中方向突变：本地起播转身 Montage 后上行，服务端按同一目标朝向播放并同步模拟端
	UFUNCTION(Server, Reliable)
	void Server_NotifySprintTurn(float InTargetYaw);

	// 冲刺转身 Montage 的指定帧回调（AN_SprintTurnEndCheck）：无输入时切到左侧停步
	void OnSprintTurnEndFrame();

	// 客户端确认可进入冲刺时上行：服务端权威置位并开启确认窗口，再复制给所有端。
	// 不能只依赖服务端自己的闪避转冲刺动画事件：客户端先触发并截断蒙太奇，
	// 停止会先复制到服务端，服务端 GA 与其事件监听已结束，事件到时无人接收。
	UFUNCTION(Server, Reliable)
	void Server_BeginSprint();

	// 闪避触发键按下/松开上行：权威端据此判断冲刺确认窗口内是否持续按住
	UFUNCTION(Server, Reliable)
	void Server_SetDodgeKeyHeld(bool bHeld);

	// AI 的连招段跳通知：模拟端不执行 GA，需由权威端广播目标 Section
	UFUNCTION(NetMulticast, Reliable)
	void Multicast_JumpComboSection(UAnimMontage* ComboMontage, FName SectionName);

	// 切换所有 AI 的感知开关（权威端执行）
	UFUNCTION(Server, Reliable)
	void Server_ToggleAIPerception();

	// 持续按住攻击键的标记RPC发送
	UFUNCTION(Server, Reliable)
	void Server_SetHoldingAttack(bool bHolding);

	// 停步 Montage 正在播放时，收到移动输入即打断
	void CancelStopMontageIfPlaying() const;

	// 松手结算：按松手时记下的按住时长决定播急停/转身，还是走等落脚点的停步流程。
	// 停步管线中的按下已在 Move 里取消停步并恢复输入，松手走的是 StopMoveInput 的 bResumedFromStop 分支。
	void ResolveStopDecision(float HoldDuration);

	// 停步管线是否在进行：等落脚点的停步请求中，或停步/转身 Montage 正在播
	bool IsStopPipelineActive() const;

	// 停步/转身 Montage 是否正在播
	bool IsStopMontagePlaying() const;
private:
	// 取本角色的项目动画实例
	UExtraGameAnimInstance* GetGameAnimInstance() const;

	// 取本角色的自定义移动组件
	UExtraGameMovementComponent* GetGameMovementComponent() const;

	// 是否为停步/急停/转身 Montage 资产（统一 9 个停步类资产的判定）
	bool IsStopMontage(const UAnimMontage* Montage) const;

	// 收集全部停步类 Montage 资产（单一来源，供判定/打断复用）
	void GetStopMontages(TArray<const UAnimMontage*>& Out) const;

	// 播放停步类 Montage 并绑定 OnMontageEnded 收尾
	void PlayStopMontageWithEndDelegate(UAnimMontage* MontageToPlay);

	// 写入复制动作并递增序号，通知模拟代理播放
	void SetReplicatedAction(EMoveReleaseAction Action);

	UPROPERTY(VisibleDefaultsOnly,Category="Project Custom|View")
	USpringArmComponent* CamBoom;

	UPROPERTY(VisibleDefaultsOnly,Category="Project Custom|View")
	UCameraComponent* ViewCam;

	// 战斗相机组件：接收 Montage 相机请求，逐帧解算写入 SpringArm/Camera 进行摄像机更新
	UPROPERTY(VisibleDefaultsOnly,Category="Project Custom|View")
	class UCombatCameraComponent* CombatCameraComp;

	// 自动锁定最近敌方单位组件（本地检测）
	UPROPERTY(VisibleDefaultsOnly, Category = "Project Custom|LockOn")
	class ULockOnComponent* LockOnComponent;

	UPROPERTY(EditDefaultsOnly,Category="Project Custom|Input")
	UInputMappingContext* GameplayInputMappingContext;

	UPROPERTY(EditDefaultsOnly,Category="Project Custom|Input")
	UInputAction* JumpAction ;

	UPROPERTY(EditDefaultsOnly,Category="Project Custom|Input")
	UInputAction* MoveAction ;

	UPROPERTY(EditDefaultsOnly,Category="Project Custom|Input")
	UInputAction* LookAction ;

	UPROPERTY(EditDefaultsOnly,Category="Project Custom|Input")
	UInputAction* CameraZoomInputAction;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Input")
	UInputAction* WalkRunSwitchInputAction;

	// -- 武器输入普攻点按=轻击，长按=重击/连续轻击；两个技能：E=技能(Skill)，R=大招(Ult)--
	
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Input|Weapon")
	UInputAction* NormalAttackAction;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Input|Weapon")
	UInputAction* SkillAction;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Input|Weapon")
	UInputAction* UltimateAction;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Input|Weapon")
	UInputAction* DodgeAction;

	// AI 感知开关按键（在 IMC 中映射具体按键）
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Input")
	UInputAction* ToggleAIPerceptionAction;

	// 长按判定阈值（秒），超过此时间为重击，低于为轻击
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Input|Weapon", meta=(ClampMin="0.1"))
	float HeavyAttackHoldTime = 0.2f;
	
	UPROPERTY(VisibleDefaultsOnly, Category="Project Custom|MotionWarping")
	UMotionWarpingComponent* MotionWarpingComp;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* LeftQuickStopRunMontage;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* RightQuickStopRunMontage;
	
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* LeftRunStopMontage;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* RightRunStopMontage;

	// 走路长按停步：与 RunStop 走同一条 RequestStop → FootPlant → PlayStopMontageForMode 路径
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* LeftWalkStopMontage;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* RightWalkStopMontage;

	// 冲刺长按停步：与 Run/Walk 走同一条 RequestStop → FootPlant → PlayStopMontageForMode 路径
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* LeftSprintStopMontage;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Stop")
	UAnimMontage* RightSprintStopMontage;

	// 起跳动画：Walk/Run 共用左右脚两套，按起跳瞬间最近落地的脚选段（仅移动中起跳使用）
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Jump")
	UAnimMontage* LeftJumpMontage;

	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Jump")
	UAnimMontage* RightJumpMontage;

	// 松手瞬间锁定的停步步态（仅本地用，不复制；服务器通过 Server_NotifyStopMontagePlayed 收到同一值）
	EStopMontageGait PendingStopGait = EStopMontageGait::Run;

	// 冲刺中方向突变的专属转身 Montage
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Animation|Turn")
	UAnimMontage* SprintTurnMontage;

	// 冲刺中移动方向突变触发转身的角度阈值
	UPROPERTY(EditDefaultsOnly,Category="Project Custom|Animation|Turn")
	float TurnSharpAngel=110.f;
	
	//弹簧臂最小长度
	UPROPERTY(EditDefaultsOnly,Category="Project Custom|View|Zoom")
	float MinArmLength=20.f;

	//弹簧臂最大长度
	UPROPERTY(EditDefaultsOnly,Category="Project Custom|View|Zoom")
	float MaxArmLength=400.f;

	//鼠标滚轮每格的缩放步长
	UPROPERTY(EditDefaultsOnly,Category="Project Custom|View|Zoom")
	float ZoomStepSize=50.f;

	//缩放的Lerp速度
	UPROPERTY(EditDefaultsOnly,Category="Project Custom|View|Zoom")
	float ZoomLerpSpeed=10.f;
	
	FTimerHandle ArmLengthLerpTimerHandle;

	float TargetArmLength = 0.f;

	// 客户端 → 服务器：上传移动输入状态与松手动作意图，用Reliable保证输入状态准确
	UFUNCTION(Server, Reliable)
	void Server_SetMoveInputState(bool bNewHasMoveInput, EMoveReleaseAction ReleaseAction, float InTargetYaw);

	//客户端输入层触发Ctrl，切换WalkMode，服务端抄写这个值
	UFUNCTION(Server, Reliable)
	void Server_ChangeWalkMode(bool WalkMode);

	void Move(const FInputActionValue& InputActionValue);
	void StopMoveInput(const FInputActionValue& InputActionValue);
	void Look(const FInputActionValue& InputActionValue);

	friend class UGA_Evade;

	void CalculateTargetDelta(float ForwardInput,float RightInput);

	// 当前朝向 → 目标朝向（TargetYaw）的最短角差（度），左负右正。
	float GetTargetDelta() const;
	
	void HandleCameraZoomInput(const FInputActionValue& InputActionValue);
	void ChangeWalkMode(const FInputActionValue& InputActionValue);

	// -- 武器输入处理 --
	
	void OnNormalAttackStarted(const FInputActionValue& InputActionValue);
	void OnNormalAttackCompleted(const FInputActionValue& InputActionValue);
	void OnSkillStarted(const FInputActionValue& InputActionValue);

	// 技能键松手：清按住标志（长按到检测帧才进居合，中途松开即放弃）
	void OnSkillCompleted(const FInputActionValue& InputActionValue);
	void OnUltimateStarted(const FInputActionValue& InputActionValue);
	void OnDodgeStarted(const FInputActionValue& InputActionValue);
	void OnDodgeCompleted(const FInputActionValue& InputActionValue);
	void OnToggleAIPerception(const FInputActionValue& InputActionValue);

	// 按住达到重击阈值时回调：进入长按状态，若段数已满则立即触发重击
	void OnReachHeavyThreshold();

	void LerpArmLength(float Goal);
	void TickArmLengthLerp(float Goal);

	// bLeft 由客户端按 TargetDelta 判定后传入，服务端复用这个结果
	void PlayQuickStopMontage(bool bLeft);

	void PlaySprintTurnMontage();

	// 转身播放期间每帧刷新 MW 目标朝向，跟随最新的输入/镜头方向
	void UpdateSprintTurnWarpTarget();

	// 冲刺转身 Montage 是否正在播放
	bool IsSprintTurnPlaying() const;
	
	// 停步/转身 montage 结束（正常播完或被打断）回调
	UFUNCTION()
	void OnStopMontageEnded(UAnimMontage* Montage, bool bInterrupted);

	UPROPERTY(Replicated)
	FVector InputDirection;

	UFUNCTION(Server, Reliable)
	void Server_SendInputDirection(FVector InputDir);

	// 上一帧 RepRootMotion 是否处于播放中：模拟代理用它检测服务器是否执行了对停步动画的停播操作
	bool bWasRepRootMotionActive = false;

	// 是否持有移动输入,用来做服务端的加速度判断（客户端CMC的Acc是不会复制的）
	UPROPERTY(Replicated)
	bool bHasMoveInput=false;

	// 是否处于跳跃滞空。JumpCurrentCount 是 ACharacter 的非复制成员（VisibleInstanceOnly，
	// 不带 Replicated），模拟代理上恒为 0，动画层无法据它区分「起跳」与「掉落」；
	// 这里由权威端与 owner 端每帧镜像一份可复制状态（同 bHasMoveInput 的做法）
	UPROPERTY(Replicated)
	bool bIsJumping = false;

	// 服务器权威的「本轮松手要播的急停/转身动作」，复制给模拟代理
	UPROPERTY(Replicated)
	EMoveReleaseAction RepPendingAction = EMoveReleaseAction::None;

	// 服务器每播一次动作就自增，复制给模拟代理。
	// 代理按序号变化来播，而不是依赖"观察到 None 再复位"——后者在
	// None 与动作值落在同一次网络更新里时会漏掉，导致后续动作都不播。
	// 用 RepNotify 触发而不是每帧 Tick 比较：代理在帧首网络分发时就收到，少一帧延迟
	UPROPERTY(ReplicatedUsing = OnRep_RepActionSerial)
	uint8 RepActionSerial = 0;

	UFUNCTION()
	void OnRep_RepActionSerial();

	// RepRootMotion 由播放中变停止的下降沿：收尾掉上一段停步/转身蒙太奇。
	void UpdateProxyRootMotionEdge();

	// 代理按动作播蒙太奇
	void PlayProxyAction(EMoveReleaseAction Action);

	// 目标朝向的世界 Yaw：由最后一次有效移动输入方向算出，与角色当前朝向无关。
	// 存绝对方向而不是相对角差，是为了让转身/急停的目标不受按下到松手期间CMC转过的角度的影响
	UPROPERTY(Replicated)
	float TargetYaw = 0.f;

	UPROPERTY(Replicated)
	bool bWalkMode = false;
	
	float MoveInputStartTime = 0.f;

	// 冲刺状态：由权威端置位，复制到所有端驱动 ABP 的 Sprint；OnRep 同步 AnimInstance 的 bEvadeToSprint
	UPROPERTY(ReplicatedUsing = OnRep_IsSprinting)
	bool bIsSprinting = false;

	UFUNCTION()
	void OnRep_IsSprinting() const;

	// 冲刺确认窗口（秒）：进入冲刺后需持续按住闪避触发键，否则到点退出冲刺
	UPROPERTY(EditDefaultsOnly, Category="Project Custom|Movement|Sprint", meta=(ClampMin="0.0"))
	float SprintHoldWindow = 1.5f;

	// 闪避触发键是否仍按住（权威端状态，由 Server_SetDodgeKeyHeld 更新）
	bool bDodgeKeyHeld = false;

	// 本轮冲刺确认失败：进入时没按住，或窗口内松开过 → 到点退出冲刺
	bool bSprintConfirmFailed = false;

	FTimerHandle SprintConfirmTimerHandle;

	void OnSprintConfirmExpired();
	
	// 本次按下发生在停步管线中：按下时立即取消停步并恢复输入
	bool bResumedFromStop = false;

	// 移动输入锁定标志（空中攻击期间为 true，忽略移动输入）
	bool bMovementInputLocked = false;

	// 攻击键按住状态（按住时连续轻击连段，直到满足重击条件）。
	// 客户端输入回调置位，并经 Server_SetHoldingAttack 上行，两端都据此判定自动续段
	bool bHoldingAttack = false;

	// 本次按下是否已长按达到重击阈值（区分「长按重击」与「高频点按轻击」）
	bool bLongPressed = false;

	// Skill键按住状态（长按到居合检测帧才进居合）
	bool bHoldingSkill = false;

	// Skill01 释放后的下一次普攻强化待消费标记（跳第三段 + 额外充能）
	bool bSkill01ComboBoost = false;

	// 重击长按阈值定时器
	FTimerHandle HeavyAttackHoldTimerHandle;

	// ── 空中闪避次数 ──
	// 每次浮空初始可用的空中闪避次数
	UPROPERTY(EditDefaultsOnly, Category = "Project Custom|Evade|Air", meta = (ClampMin = "1"))
	int32 InitialAirEvadeCharges = 1;

	// 每浮空允许的空中闪避次数上限
	UPROPERTY(EditDefaultsOnly, Category = "Project Custom|Evade|Air", meta = (ClampMin = "1"))
	int32 MaxAirEvadeCharges = 2;

	// 本次浮空剩余的空中闪避次数
	int32 AirEvadeCharges = 1;

	// 本次浮空是否已用过空中攻击的恢复机会
	bool bAirEvadeBonusGranted = false;
};