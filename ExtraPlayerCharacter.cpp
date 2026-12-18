#include "ExtraPlayerCharacter.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AI/ExtraAIController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Camera/CameraComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedInputComponent.h"
#include "ExtractGameCharacter.h"
#include "ExtraGameAnimInstance.h"
#include "ExtraGameMovementComponent.h"
#include "ExtractGameCharacter/GAS/ExtraAbilitySystemComponent.h"
#include "ExtractGameCharacter/GAS/ExtraGameplayAbility.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "ExtractGameCharacter/Camera/UCombatCameraComponent.h"
#include "ExtractGameCharacter/LockOn/ULockOnComponent.h"
#include "ExtractGameCharacter/WeaponSystem/ExtraGameAttributeSet.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "EngineUtils.h"
#include "Net/UnrealNetwork.h"

AExtraPlayerCharacter::AExtraPlayerCharacter(const FObjectInitializer& ObjectInitializer): Super(ObjectInitializer)
{
	CamBoom=CreateDefaultSubobject<USpringArmComponent>("Cam Boom");
	CamBoom->SetupAttachment(GetRootComponent());
	CamBoom->bUsePawnControlRotation=true;
	CamBoom->ProbeChannel=ECC_SpringArm;

	ViewCam=CreateDefaultSubobject<UCameraComponent>("View Cam");
	ViewCam->SetupAttachment(CamBoom,USpringArmComponent::SocketName);
	
	ViewCam->bUsePawnControlRotation=false;

	bUseControllerRotationYaw=false;

	GetCharacterMovement()->bOrientRotationToMovement = true;
	GetCharacterMovement()->RotationRate = FRotator(0.f, 540.f, 0.f);

	// 空中水平控制：默认 0.05 时跳跃中按方向几乎不改轨迹，表现为转向迟滞
	GetCharacterMovement()->AirControl = 0.4f;

	TargetArmLength=CamBoom->TargetArmLength;

	MotionWarpingComp = CreateDefaultSubobject<UMotionWarpingComponent>(TEXT("MotionWarping"));

	CombatCameraComp = CreateDefaultSubobject<UCombatCameraComponent>(TEXT("CombatCamera"));

	LockOnComponent = CreateDefaultSubobject<ULockOnComponent>(TEXT("LockOn"));
}

AActor* AExtraPlayerCharacter::GetLockTarget() const
{
	return LockOnComponent ? LockOnComponent->GetLockTarget() : nullptr;
}

void AExtraPlayerCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	
	DOREPLIFETIME_CONDITION(AExtraPlayerCharacter, bHasMoveInput, COND_SkipOwner);
	DOREPLIFETIME_CONDITION(AExtraPlayerCharacter, bWalkMode, COND_SkipOwner);
	DOREPLIFETIME_CONDITION(AExtraPlayerCharacter, RepPendingAction, COND_SkipOwner);
	DOREPLIFETIME_CONDITION(AExtraPlayerCharacter, RepActionSerial, COND_SkipOwner);
	DOREPLIFETIME_CONDITION(AExtraPlayerCharacter, bIsJumping, COND_SkipOwner);
	DOREPLIFETIME(AExtraPlayerCharacter, bIsSprinting);
	DOREPLIFETIME_CONDITION(AExtraPlayerCharacter, TargetYaw, COND_SkipOwner);
	DOREPLIFETIME_CONDITION(AExtraPlayerCharacter,InputDirection,COND_SkipOwner);
}

void AExtraPlayerCharacter::SetAIControllerMoveInput(bool bHasInput)
{
	if (!HasAuthority() || bHasMoveInput == bHasInput)
	{
		return;
	}

	bHasMoveInput = bHasInput;
}

void AExtraPlayerCharacter::Server_SetMoveInputState_Implementation(bool bNewHasMoveInput, EMoveReleaseAction ReleaseAction, float InTargetYaw)
{
	/**	本地输入算出来的值，抄写到服务端	**/
	bHasMoveInput = bNewHasMoveInput;
	TargetYaw = InTargetYaw;
	
	UExtraGameAnimInstance* AI = GetMesh() ? Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()) : nullptr;

	if (!bNewHasMoveInput)
	{
		// 服务端不经过 StopMoveInput：松手时在这里复位冲刺并清确认窗口，随复制带给模拟端
		EndSprint();
	}

	if (bNewHasMoveInput)
	{
		// 移动：撤销残留的停步请求
		if (AI)
		{
			AI->ClearStopRequest();
		}

		// 打断停步 Montage
		CancelStopMontageIfPlaying();

		// 重新移动：本轮松手动作全部作废，模拟代理据此复位它的"已消费"标记
		RepPendingAction = EMoveReleaseAction::None;
		return;
	}

	UExtraGameMovementComponent* MoveComp = Cast<UExtraGameMovementComponent>(GetCharacterMovement());
	//无移动
	if (!MoveComp->IsFalling())
	{
		switch (ReleaseAction)
		{
		case EMoveReleaseAction::RequestStop:
			// 服务器只为减速开停步刹车。本地控制端（Standalone / ListenServer 的本地玩家）上
			// 客户端与服务端是同一实例，这里清请求会把 StopMoveInput 刚设置的停步请求一并清掉，
			// 这个判断使得清理请求兼容单机/联机
			if (AI && !IsLocallyControlled())
			{
				AI->ClearStopRequest();
			}
			//换到专用减速度
			if (MoveComp)
			{
				MoveComp->SetStopRequested(true);
			}    

			RepPendingAction = EMoveReleaseAction::None;
			break;

			// 轻触的急停/转身不需要等落脚点：立即播放
		case EMoveReleaseAction::QuickStopLeft:
			if (MoveComp)
			{
				MoveComp->SetStopRequested(false);
			}
			PlayQuickStopMontage(true);
			RepPendingAction = ReleaseAction;
			++RepActionSerial;
			break;

		case EMoveReleaseAction::QuickStopRight:
			if (MoveComp)
			{
				MoveComp->SetStopRequested(false);
			}
			PlayQuickStopMontage(false);
			RepPendingAction = ReleaseAction;
			++RepActionSerial;
			break;

		// 冲刺急停：按客户端上传的左右脚直接播 Sprint 停步，不等落脚点
		case EMoveReleaseAction::StopSprintLeft:
		case EMoveReleaseAction::StopSprintRight:
			if (MoveComp)
			{
				MoveComp->SetStopRequested(false);
			}
			PlayStopMontageForMode(ReleaseAction == EMoveReleaseAction::StopSprintLeft, EStopMontageGait::Sprint);
			RepPendingAction = ReleaseAction;
			++RepActionSerial;
			break;

		// 冲刺大角度转身改由 Server_NotifySprintTurn 直接处理，这里不再走松手动作通道

		default:
			if (AI)
			{
				AI->ClearStopRequest();
			}
			RepPendingAction = EMoveReleaseAction::None;
			break;
		}
	}
}

void AExtraPlayerCharacter::Server_NotifyStopMontagePlayed_Implementation(bool bLeft, EStopMontageGait Gait)
{
	if (IsLocallyControlled())
	{
		return;
	}

	PlayStopMontageForMode(bLeft, Gait);

	// 模拟代理据此立即播放，Tick中每帧等待这个Rep值。
	switch (Gait)
	{
	case EStopMontageGait::Walk:
		RepPendingAction = bLeft ? EMoveReleaseAction::StopWalkLeft : EMoveReleaseAction::StopWalkRight;
		break;
	case EStopMontageGait::Sprint:
		RepPendingAction = bLeft ? EMoveReleaseAction::StopSprintLeft : EMoveReleaseAction::StopSprintRight;
		break;
	case EStopMontageGait::Run:
	default:
		RepPendingAction = bLeft ? EMoveReleaseAction::StopLeft : EMoveReleaseAction::StopRight;
		break;
	}
	++RepActionSerial;

	// 停步 Montage 接管位移，CMC 不必再走停步减速度
	if (UExtraGameMovementComponent* MoveComp = Cast<UExtraGameMovementComponent>(GetCharacterMovement()))
	{
		MoveComp->SetStopRequested(false);
	}
}

void AExtraPlayerCharacter::Server_NotifyJumpMontagePlayed_Implementation(bool bLeft)
{
	if (IsLocallyControlled())
	{
		return;
	}

	PlayJumpMontage(bLeft);

	// 模拟端按同一选段起播
	RepPendingAction = bLeft ? EMoveReleaseAction::JumpLeft : EMoveReleaseAction::JumpRight;
	++RepActionSerial;
}

void AExtraPlayerCharacter::OnRep_RepActionSerial()
{
	if (GetLocalRole() != ROLE_SimulatedProxy)
	{
		return;
	}

	// 起播前清掉上一轮留下的服务器根运动采样：RepRootMotion 只要还是 active 就不会清这个数组，
	// 同一段蒙太奇在 0.5 秒内重播时，FindRootMotionRepMove 会匹配到上一次的旧记录（差值可能超过 1 秒）
	RootMotionRepMoves.Empty();

	// 收到就播：和服务器只差一个 RTT 的进度，引擎的位置修正量很小，不会触发误差修正
	PlayProxyAction(RepPendingAction);
}

void AExtraPlayerCharacter::Server_BeginSprint_Implementation()
{
	BeginSprint();
}

void AExtraPlayerCharacter::BeginSprint()
{
	if (!HasAuthority())
	{
		return;
	}

	SetSprinting(true);
	if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh() ? GetMesh()->GetAnimInstance() : nullptr))
	{
		AI->bEvadeToSprint = true;
	}

	// 冲刺确认窗口：进入瞬间没按住闪避触发键（点按闪避）也视为未确认，
	// 到点时仍持续按住才保留冲刺。
	bSprintConfirmFailed = !bDodgeKeyHeld;
	GetWorldTimerManager().SetTimer(SprintConfirmTimerHandle, this, &ThisClass::OnSprintConfirmExpired, SprintHoldWindow, false);
}

void AExtraPlayerCharacter::EndSprint()
{
	GetWorldTimerManager().ClearTimer(SprintConfirmTimerHandle);
	SetSprinting(false);

	// 闸门各端都要清：客户端本地立即放行 ABP，不必等 bIsSprinting 复制
	if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh() ? GetMesh()->GetAnimInstance() : nullptr))
	{
		AI->bEvadeToSprint = false;
	}
}

void AExtraPlayerCharacter::OnSprintConfirmExpired()
{
	// 未确认（进入时没按住，或窗口内松开过）→ 回到 jogging；确认成功则保留冲刺
	if (bSprintConfirmFailed)
	{
		EndSprint();
	}
}

void AExtraPlayerCharacter::Server_SetDodgeKeyHeld_Implementation(bool bHeld)
{
	bDodgeKeyHeld = bHeld;

	// 冲刺确认窗口内（含已进入冲刺）松开 → 本轮不进入永久冲刺
	if (!bHeld && (bIsSprinting || GetWorldTimerManager().IsTimerActive(SprintConfirmTimerHandle)))
	{
		bSprintConfirmFailed = true;
	}
}

void AExtraPlayerCharacter::Multicast_JumpComboSection_Implementation(UAnimMontage* ComboMontage, FName SectionName)
{
	// 服务端本地的 GA 已经跳过了
	if (HasAuthority() || !ComboMontage || SectionName == NAME_None || !GetMesh())
	{
		return;
	}

	UAnimInstance* AnimInstance = GetMesh()->GetAnimInstance();
	if (!AnimInstance)
	{
		return;
	}

	const FName CurrentSection = AnimInstance->Montage_GetCurrentSection(ComboMontage);
	AnimInstance->Montage_SetNextSection(CurrentSection, SectionName, ComboMontage);
	AnimInstance->Montage_JumpToSection(SectionName, ComboMontage);
}

void AExtraPlayerCharacter::Server_ToggleAIPerception_Implementation()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	TArray<AExtraAIController*> AIControllers;
	bool bAnyEnabled = false;
	for (TActorIterator<AExtraAIController> It(World); It; ++It)
	{
		AIControllers.Add(*It);
		bAnyEnabled |= It->IsPerceptionEnabled();
	}

	// 只要还有开启的就统一关闭，否则统一重新开启
	const bool bNewEnabled = !bAnyEnabled;
	for (AExtraAIController* AIController : AIControllers)
	{
		AIController->SetPerceptionEnabled(bNewEnabled);
	}
}

void AExtraPlayerCharacter::Server_NotifySprintTurn_Implementation(float InTargetYaw)
{
	// 本地控制端已在 Move() 里起播，同实例 RPC 不再重复
	if (IsLocallyControlled())
	{
		return;
	}

	TargetYaw = InTargetYaw;
	PlaySprintTurnMontage();

	RepPendingAction = EMoveReleaseAction::Turn;
	++RepActionSerial;
}

void AExtraPlayerCharacter::OnRep_IsSprinting() const
{
	if (UExtraGameAnimInstance* AI = GetMesh() ? Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()) : nullptr)
	{
		AI->bEvadeToSprint = bIsSprinting;
	}
}

void AExtraPlayerCharacter::UpdateProxyRootMotionEdge()
{
	const bool bRepRootMotionActive = GetRepRootMotion().bIsActive;
	if (bWasRepRootMotionActive && !bRepRootMotionActive)
	{
		CancelStopMontageIfPlaying();
	}
	bWasRepRootMotionActive = bRepRootMotionActive;
}

void AExtraPlayerCharacter::Server_SetHoldingAttack_Implementation(bool bHolding)
{
	bHoldingAttack = bHolding;
}
 
void AExtraPlayerCharacter::BeginPlay()
{
	Super::BeginPlay();

	// 三档速度是移动曲线横轴（0停/1走/2跑/3冲刺）的锚点，统一从这里同步给移动组件
	if (UExtraGameMovementComponent* MoveComp = Cast<UExtraGameMovementComponent>(GetCharacterMovement()))
	{
		MoveComp->SetGaitSpeeds(WalkSpeed, RunSpeed, SprintSpeed);
	}
}

void AExtraPlayerCharacter::OnDeathStateChanged(bool bDead)
{
	Super::OnDeathStateChanged(bDead);

	SetMovementInputLocked(bDead);
	//重置
	if (bDead)
	{
		// 清战斗输入状态与长按计时器，避免复活后被残留状态带着自动续段
		GetWorldTimerManager().ClearTimer(HeavyAttackHoldTimerHandle);
		bHoldingAttack = false;
		bLongPressed = false;
		bHoldingSkill = false;

		// 复位移动输入状态：输入已禁用，残留的“正在移动”会让服务端继续按移动处理
		bHasMoveInput = false;
		bResumedFromStop = false;
		ForwardDirectionInput = 0.f;
		RightDirectionInput = 0.f;
		InputDirection = FVector::ZeroVector;

		if (HasAuthority())
		{
			EndSprint();
		}

		CancelStopMontageIfPlaying();
	}
	else
	{
		ResetAirEvadeCharges();
	}
}

void AExtraPlayerCharacter::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	
	if (HasAuthority() || IsLocallyControlled())
	{
		bIsJumping = JumpCurrentCount > 0;
	}

	// 模拟代理：跟随服务器播急停/转身 Montage
	if (GetLocalRole() == ROLE_SimulatedProxy)
	{
		// 服务器停播根运动的下降沿：重新移动打断停步、GA 激活打断停步、停步蒙太奇自然播完等情况下将停步相关Montage打断
		UpdateProxyRootMotionEdge();
	}

	const float TargetMaxSpeed = bIsSprinting
		? SprintSpeed
		: (bWalkMode ? WalkSpeed : RunSpeed);
	GetCharacterMovement()->MaxWalkSpeed = FMath::FInterpTo(GetCharacterMovement()->MaxWalkSpeed, TargetMaxSpeed, DeltaTime, 5.f);

	// 维护空中状态的 GameplayTag
	if (AbilitySystemComponent)
	{
		const bool bAirborne = GetCharacterMovement()->IsFalling();
		const FGameplayTag AirborneTag = UUExtraAbilitySystemStatic::GetAirborneTag();
		if (bAirborne && !AbilitySystemComponent->HasMatchingGameplayTag(AirborneTag))
		{
			AbilitySystemComponent->AddLooseGameplayTag(AirborneTag);
		}
		else if (!bAirborne && AbilitySystemComponent->HasMatchingGameplayTag(AirborneTag))
		{
			AbilitySystemComponent->RemoveLooseGameplayTag(AirborneTag);
		
			// 落地瞬间重置本次浮空的空中闪避预算
			ResetAirEvadeCharges();

			// 同时清空空中普攻段数：段数只在同一次腾空内记，落地后重新从 段1 打起
			AbilitySystemComponent->SetLooseGameplayTagCount(UUExtraAbilitySystemStatic::GetAirAttackStageTag(), 0);
		}

		// 离开二阶段：清空ProTag,回一阶段后再进二阶段，要从头重新打满三次居合）。
		if (!AbilitySystemComponent->HasMatchingGameplayTag(UUExtraAbilitySystemStatic::GetPhase2StateTag()))
		{
			const FGameplayTag JuheCountTag = UUExtraAbilitySystemStatic::GetProJuheCountTag();
			if (AbilitySystemComponent->GetTagCount(JuheCountTag) > 0)
			{
				AbilitySystemComponent->SetLooseGameplayTagCount(JuheCountTag, 0);
			}

			const FGameplayTag ProReadyTag = UUExtraAbilitySystemStatic::GetProReadyTag();
			if (AbilitySystemComponent->HasMatchingGameplayTag(ProReadyTag))
			{
				AbilitySystemComponent->SetLooseGameplayTagCount(ProReadyTag, 0);
			}
		}
	}
}

void AExtraPlayerCharacter::ConsumeAirEvade()
{
	if (AirEvadeCharges > 0)
	{
		--AirEvadeCharges;
	}
}

void AExtraPlayerCharacter::GrantAirEvadeCharge()
{
	// 每浮空仅首次恢复有效：保证总空中闪避不超过 MaxAirEvadeCharges 次
	if (bAirEvadeBonusGranted)
	{
		return;
	}
	bAirEvadeBonusGranted = true;
	AirEvadeCharges = FMath::Min(AirEvadeCharges + 1, MaxAirEvadeCharges);
}

void AExtraPlayerCharacter::ResetAirEvadeCharges()
{
	AirEvadeCharges = FMath::Min(InitialAirEvadeCharges, MaxAirEvadeCharges);
	bAirEvadeBonusGranted = false;
}

void AExtraPlayerCharacter::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);


	if (UEnhancedInputComponent* InputComp = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		InputComp->BindAction(JumpAction,ETriggerEvent::Started,this,&ThisClass::Jump);
		InputComp->BindAction(JumpAction,ETriggerEvent::Completed,this,&ThisClass::StopJumping);
		InputComp->BindAction(MoveAction,ETriggerEvent::Triggered,this,&ThisClass::Move);
		InputComp->BindAction(MoveAction,ETriggerEvent::Completed,this,&ThisClass::StopMoveInput);
		InputComp->BindAction(LookAction,ETriggerEvent::Triggered,this,&ThisClass::Look);
		InputComp->BindAction(CameraZoomInputAction,ETriggerEvent::Triggered,this,&ThisClass::HandleCameraZoomInput);
		InputComp->BindAction(WalkRunSwitchInputAction, ETriggerEvent::Started, this, &ThisClass::ChangeWalkMode);

		// -- 武器输入绑定 --
		InputComp->BindAction(NormalAttackAction, ETriggerEvent::Started, this, &ThisClass::OnNormalAttackStarted);
		InputComp->BindAction(NormalAttackAction, ETriggerEvent::Completed, this, &ThisClass::OnNormalAttackCompleted);
		InputComp->BindAction(SkillAction, ETriggerEvent::Started, this, &ThisClass::OnSkillStarted);
		InputComp->BindAction(SkillAction, ETriggerEvent::Completed, this, &ThisClass::OnSkillCompleted);
		InputComp->BindAction(UltimateAction, ETriggerEvent::Started, this, &ThisClass::OnUltimateStarted);
		InputComp->BindAction(DodgeAction, ETriggerEvent::Started, this, &ThisClass::OnDodgeStarted);
		InputComp->BindAction(DodgeAction, ETriggerEvent::Completed, this, &ThisClass::OnDodgeCompleted);
		if (ToggleAIPerceptionAction)
		{
			InputComp->BindAction(ToggleAIPerceptionAction, ETriggerEvent::Started, this, &ThisClass::OnToggleAIPerception);
		}
	}

}

void AExtraPlayerCharacter::PawnClientRestart()
{
	Super::PawnClientRestart();

	if (APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (UEnhancedInputLocalPlayerSubsystem* InputSystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			if (GameplayInputMappingContext)
			{
				InputSystem->AddMappingContext(GameplayInputMappingContext, 0);
			}
		}
	}
}

void AExtraPlayerCharacter::Server_ChangeWalkMode_Implementation(bool WalkMode)
{
	bWalkMode = WalkMode ;  
}

void AExtraPlayerCharacter::Move(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	FVector2D InputVal=InputActionValue.Get<FVector2d>();

	// 检测 无输入→有输入 的跳变，记录按键开始时间
	if (!bHasMoveInput && !InputVal.IsNearlyZero())
	{
		MoveInputStartTime = GetWorld()->GetTimeSeconds();

		const bool bInStopPipeline = IsStopPipelineActive();
		bResumedFromStop = bInStopPipeline;
		
		// 按下即结束停步：清停步请求、停掉停步/转身 Montage，并通知服务端恢复移动。
		// 后续 AddMovementInput 当帧生效，由 CMC 接管移动与旋转（RootMotion Montage 不再挡路）。
		if (UExtraGameAnimInstance* GameAI = Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()))
		{
			GameAI->ClearStopRequest();
		}

		CancelStopMontageIfPlaying();

		Server_SetMoveInputState(true, EMoveReleaseAction::None, 0.f);
	}

	bHasMoveInput = !InputVal.IsNearlyZero();

	// 锁定移动输入判断
	if (bMovementInputLocked)
	{
		return;
	}

	if (Controller != nullptr)
	{
		//以摄像机旋转为前方向
		const FRotator YawRot(0.f, Controller->GetControlRotation().Yaw, 0.f);

		//EAxis中X为前Y为右Z为上，是世界坐标轴
		const FVector Forward = FRotationMatrix(YawRot).GetUnitAxis(EAxis::X);
		const FVector Right = FRotationMatrix(YawRot).GetUnitAxis(EAxis::Y);

		//获得输入向量及其数值
		const FVector RawInputWorld = (Forward * InputVal.Y + Right * InputVal.X);
		const float InputMagnitude = RawInputWorld.Size();

		if (InputMagnitude < KINDA_SMALL_NUMBER)
		{
			InputDirection = FVector::ZeroVector;
			return;
		}

		//获取输入方向单位向量
		const FVector RawInputDir = RawInputWorld / InputMagnitude;

		//Vector2D中Y为前后，X为右左，是平面坐标系
		ForwardDirectionInput = InputVal.Y;
		RightDirectionInput = InputVal.X;

		// 每帧用「当前输入方向」更新目标朝向，供松手瞬间判断急停(QuickStop)还是转身(Turn) montage。
		CalculateTargetDelta(ForwardDirectionInput, RightDirectionInput);

		InputDirection = RawInputDir;

		Server_SendInputDirection(InputDirection);

		// 转身播放期间每帧刷新 MW 目标：镜头/输入方向在转身中仍可能变化，每帧刷新保证跟随
		if (IsSprintTurnPlaying())
		{
			UpdateSprintTurnWarpTarget();
		}

		// 冲刺中移动方向突变：播放冲刺转身，MW 把朝向扭到新方向。
		// 转身播放期间不重复触发；服务端按同一目标朝向播放，模拟端走 Rep 通道
		if (IsSprinting() && !IsSprintTurnPlaying()
			&& FMath::Abs(GetTargetDelta()) > TurnSharpAngel)
		{
			PlaySprintTurnMontage();
			Server_NotifySprintTurn(TargetYaw);
		}

		AddMovementInput(RawInputDir, FMath::Min(InputMagnitude, 1.0f));
	}
}

void AExtraPlayerCharacter::StopMoveInput(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	LastMoveInputDuration = GetWorld()->GetTimeSeconds() - MoveInputStartTime;

	const bool bResumed = bResumedFromStop;
	bResumedFromStop = false;

	// 松手瞬间锁定步态：长按停步要等下一个 FootPlant 才起播，届时冲刺状态已被清掉，
	// 只能用这里的快照在 PlayStopMontageForMode 里选 Sprint/Walk/Run 停步资产。
	// 冲刺优先级高于走路模式（走路模式下也可能处于冲刺）。
	PendingStopGait = IsSprinting()
		? EStopMontageGait::Sprint
		: (bWalkMode ? EStopMontageGait::Walk : EStopMontageGait::Run);

	bHasMoveInput = false;

	// 撤销 Sprint 进入闸门，防止「截断瞬间松手 → 之后普通跑动误进 Sprint」；
	// 冲刺速度只由权威端清（Server_SetMoveInputState → 复制），客户端的 SetSprinting 是 no-op
	EndSprint();

	ForwardDirectionInput = 0.f;
	RightDirectionInput = 0.f;
	InputDirection = FVector::ZeroVector;

	// 仅在仍有非停步类 Montage（Evade / 攻击等）播放时才跳过松手停步，避免松手去打断战斗动作。
	// 不能用 IsAnyMontagePlaying() 判断：它等价于 MontageInstances.Num()>0，
	// 被本次按下打断、正处 BlendOut 的停步 Montage 仍留在实例数组中会使其返回 true，
	// 导致快速连点变向时松手若落在此BlendOut窗口内会被直接吞掉，无法重新触发快速停步。
	if (UAnimInstance* AnimInst = GetMesh()->GetAnimInstance())
	{
		if (UAnimMontage* ActiveMontage = AnimInst->GetCurrentActiveMontage())
		{
			if (ActiveMontage != LeftRunStopMontage &&
				ActiveMontage != RightRunStopMontage &&
				ActiveMontage != LeftWalkStopMontage &&
				ActiveMontage != RightWalkStopMontage &&
				ActiveMontage != LeftSprintStopMontage &&
				ActiveMontage != RightSprintStopMontage &&
				ActiveMontage != LeftQuickStopRunMontage &&
				ActiveMontage != RightQuickStopRunMontage &&
				ActiveMontage != SprintTurnMontage)
			{
				// 输入状态仍要同步给服务器，但不触发停步（本次松手被战斗动作接管）
				Server_SetMoveInputState(false, EMoveReleaseAction::None, TargetYaw);
				return;
			}
		}
	}

	// 空中松手不进入停步/急停/转身：跳跃中短按/松开只同步输入状态。
	// 急停/转身 Montage 是本端直接播的，只在 Server_SetMoveInputState 里挡不够
	if (const UCharacterMovementComponent* MoveComp = GetCharacterMovement(); MoveComp && MoveComp->IsFalling())
	{
		if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh() ? GetMesh()->GetAnimInstance() : nullptr))
		{
			AI->ClearStopRequest();
		}
		Server_SetMoveInputState(false, EMoveReleaseAction::None, TargetYaw);
		return;
	}

	// 本次按下是从停步管线里“抢回来”的：按下已取消停步并恢复输入。
	// 短按松手回到“对应方向的急停”；按住松手走正常停步。
	if (bResumed)
	{
		if (LastMoveInputDuration < MoveHoldResumeTime)
		{
			// 短按：直接播两个配置急停 Montage 中的对应侧，不等落脚点。
			// 左右选择沿用急停逻辑：TargetDelta <= 0 取左。
			const float TargetDelta = GetTargetDelta();
			const bool bLeft = (TargetDelta <= 0.f);
			PlayQuickStopMontage(bLeft);

			const EMoveReleaseAction Action = bLeft
				? EMoveReleaseAction::QuickStopLeft
				: EMoveReleaseAction::QuickStopRight;
			
			Server_SetMoveInputState(false, Action, TargetYaw);
			return;
		}

		// 按住：正常停步
		if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()))
		{
			AI->ClearStopRequest();
			AI->RequestStop();
		}
		
		Server_SetMoveInputState(false, EMoveReleaseAction::RequestStop, TargetYaw);
		return;
	}

	// 正常松手：直接结算，由对应分支自己发 RPC。
	// 不要在这之前先发一次 (false, None)：它会把 RepPendingAction 立刻压成 None，
	// 紧接着的动作值会被代理漏掉（重构前就是这个行为，代理能正常播）
	ResolveStopDecision(LastMoveInputDuration);
}

bool AExtraPlayerCharacter::IsStopPipelineActive() const
{
	const UExtraGameAnimInstance* AI = GetMesh() ? Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()) : nullptr;
	if (AI && AI->bRequestStop)
	{
		return true;
	}

	return IsStopMontagePlaying();
}

bool AExtraPlayerCharacter::IsStopMontagePlaying() const
{
	UAnimInstance* AnimInst = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	if (!AnimInst)
	{
		return false;
	}

	// 停步/急停/转身都要认，缺一组就会把正在播的停步当成"没有停步"，后续判定全错
	const UAnimMontage* ActiveMontage = AnimInst->GetCurrentActiveMontage();
	return ActiveMontage == LeftRunStopMontage
		|| ActiveMontage == RightRunStopMontage
		|| ActiveMontage == LeftWalkStopMontage
		|| ActiveMontage == RightWalkStopMontage
		|| ActiveMontage == LeftSprintStopMontage
		|| ActiveMontage == RightSprintStopMontage
		|| ActiveMontage == LeftQuickStopRunMontage
		|| ActiveMontage == RightQuickStopRunMontage
		|| ActiveMontage == SprintTurnMontage;
}

void AExtraPlayerCharacter::ResolveStopDecision(float HoldDuration)
{
	const float TargetDelta = GetTargetDelta();
	
	// 挂起期间可能已经进了战斗动作：这时放弃本次停步，别把停步/急停压在攻击 Montage 上
	if (UAnimInstance* AnimInst = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		if (UAnimMontage* ActiveMontage = AnimInst->GetCurrentActiveMontage())
		{
			if (ActiveMontage != LeftRunStopMontage &&
				ActiveMontage != RightRunStopMontage &&
				ActiveMontage != LeftWalkStopMontage &&
				ActiveMontage != RightWalkStopMontage &&
				ActiveMontage != LeftSprintStopMontage &&
				ActiveMontage != RightSprintStopMontage &&
				ActiveMontage != LeftQuickStopRunMontage &&
				ActiveMontage != RightQuickStopRunMontage &&
				ActiveMontage != SprintTurnMontage)
			{
				return;
			}
		}
	}


	// 冲刺松手：冲刺本身依赖长按移动，不能按“按住时长”分流，直接按当前落脚脚停步
	if (PendingStopGait == EStopMontageGait::Sprint)
	{
		// 转身进行中：松手不立即停步，等 Montage 指定帧上的 AN_SprintTurnEndCheck 决定
		if (IsSprintTurnPlaying())
		{
			Server_SetMoveInputState(false, EMoveReleaseAction::None, TargetYaw);
			return;
		}

		const UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh() ? GetMesh()->GetAnimInstance() : nullptr);
		const bool bLeft = AI ? AI->WasLeftFootPlanted() : true;

		PlayStopMontageForMode(bLeft, EStopMontageGait::Sprint);
		Server_SetMoveInputState(false,
			bLeft ? EMoveReleaseAction::StopSprintLeft : EMoveReleaseAction::StopSprintRight, TargetYaw);
		return;
	}

	// 松手只按时长分流，不看速度：
	// - 短于 MoveHoldResumeTime 是点按：急停
	// - 其余是停步，锁速等落脚点，由 AnimInstance 在 FootPlant 起播
	if (HoldDuration > 0.f && HoldDuration < MoveHoldResumeTime)
	{
		// 非冲刺：短按统一急停（急停 Montage 自带 MW，可对齐任意角度）
		const bool bLeft = (TargetDelta <= 0.f);
		PlayQuickStopMontage(bLeft);
		Server_SetMoveInputState(false, bLeft ? EMoveReleaseAction::QuickStopLeft : EMoveReleaseAction::QuickStopRight, TargetYaw);
	}
	// 按住达到/超过 MoveHoldResumeTime：正常停步
	else
	{
		// 停步：锁速等待落脚点，由 AnimInstance 在落脚点起播，并通知服务器同一瞬间起播
		if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()))
		{
			AI->ClearStopRequest();
			AI->RequestStop();
		}
		
		Server_SetMoveInputState(false, EMoveReleaseAction::RequestStop, TargetYaw);
	}
}

void AExtraPlayerCharacter::Jump()
{
	if (IsDead())
	{
		return;
	}

	Super::Jump();

	// 跳跃打断所有正在激活的GA（走各GA的EndAbility收尾：停Montage、恢复RootMotion、清状态tag等）
	if (UAbilitySystemComponent* ASC = GetAbilitySystemComponent())
	{
		ASC->CancelAllAbilities(nullptr);
	}

	CancelStopMontageIfPlaying();
	bResumedFromStop = false;	// 起跳打断本次按下/松手判定，落地后重新按过才算
	// RootMotion 驱动的前冲（Evade 等）会在 Velocity 上算出一个非常快的速度：
	// Jump 只设置 Z 分量，空中无水平阻尼，残速在整段滞空生效导致跳得极远。此处收拢到地面速度上限。
	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		const FVector HorizontalVelocity(Movement->Velocity.X, Movement->Velocity.Y, 0.f);
		const float MaxHorizontalSpeed = Movement->MaxWalkSpeed;
		if (HorizontalVelocity.SizeSquared() > FMath::Square(MaxHorizontalSpeed))
		{
			const FVector ClampedVelocity = HorizontalVelocity.GetSafeNormal() * MaxHorizontalSpeed;
			Movement->Velocity.X = ClampedVelocity.X;
			Movement->Velocity.Y = ClampedVelocity.Y;
		}
	}

	// 跳跃时清除停步请求，防止落地后误触发 Stop
	if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh() ? GetMesh()->GetAnimInstance() : nullptr))
	{
		AI->ClearStopRequest();

		// 移动中起跳才播四选一的起跳 Montage：不等下一个 FootPlant，按最近落地的脚 + 当前步态立即选段。
		// 原地起跳不播 Montage，交给 ABP 的 Jump 状态机（isJumping）。
		// 只在本地输入端选段，服务端与模拟端走 RPC / Rep 通道，保证两端资产一致
		if (IsLocallyControlled() && HasMoveInput())
		{
			const bool bLeft = AI->WasLeftFootPlanted();
			PlayJumpMontage(bLeft);
			Server_NotifyJumpMontagePlayed(bLeft);
		}
	}
}

void AExtraPlayerCharacter::Look(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	if (Controller != nullptr)
	{
		FVector2D LookAxisVector = InputActionValue.Get<FVector2D>();
		
		const float MaxDegreesPerSecond = 360.f;

		const float DelatTime = GetWorld()->GetDeltaSeconds();
		const float MaxDegreesPerFrame = MaxDegreesPerSecond*DelatTime;

		float DesiredYawInput = LookAxisVector.X;
		float DesiredPitchInput = LookAxisVector.Y;

		DesiredYawInput = FMath::Clamp(DesiredYawInput,-MaxDegreesPerFrame,MaxDegreesPerFrame);
		DesiredPitchInput = FMath::Clamp(DesiredPitchInput,-MaxDegreesPerFrame,MaxDegreesPerFrame);

		AddControllerYawInput(DesiredYawInput);
		AddControllerPitchInput(-DesiredPitchInput);
	}
}

void AExtraPlayerCharacter::HandleCameraZoomInput(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	// 战斗镜头正在接管臂长时整体忽略输入：两边逐帧写同一个 TargetArmLength 会互相覆盖，臂长抖。
	// 这里不动 TargetArmLength，镜头组件在不接管时会把自己的基准同步到 SpringArm 实际长度，
	// 所以退出战斗后滚轮仍然从可见的长度继续。
	if (CombatCameraComp && CombatCameraComp->IsManagingArmLength())
	{
		return;
	}

	const float ZoomValue=InputActionValue.Get<float>();
	TargetArmLength=FMath::Clamp(TargetArmLength + ZoomValue * ZoomStepSize, MinArmLength, MaxArmLength);

	LerpArmLength(TargetArmLength);
}

void AExtraPlayerCharacter::ChangeWalkMode(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	bWalkMode = !bWalkMode ;
	Server_ChangeWalkMode(bWalkMode);
}

void AExtraPlayerCharacter::CalculateTargetDelta(float ForwardInput,float RightInput)
{
	FRotator ControlRot = GetControlRotation();
	ControlRot.Roll = 0.0f;
	ControlRot.Pitch = 0.0f;

	FVector ForwardVector = ControlRot.Vector();
	FVector RightVector = FRotationMatrix(ControlRot).GetScaledAxis(EAxis::Y);

	FVector DesiredDirection = (ForwardVector * ForwardInput) + (RightVector * RightInput);
	if (DesiredDirection.IsNearlyZero())
	{
		// 无明确输入方向则保留上一次的目标朝向
		return;
	}
	
	TargetYaw = DesiredDirection.Rotation().Yaw;
}

float AExtraPlayerCharacter::GetTargetDelta() const
{
	return FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, TargetYaw);
}

void AExtraPlayerCharacter::LerpArmLength(float Goal)
{
	GetWorldTimerManager().ClearTimer(ArmLengthLerpTimerHandle);
	ArmLengthLerpTimerHandle=GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this,&ThisClass::TickArmLengthLerp,Goal));
}

void AExtraPlayerCharacter::TickArmLengthLerp(float Goal)
{
	// 战斗镜头在战斗开始会接管臂长；此时中断已在途的 Zoom 插值，把写入权让出去
	if (CombatCameraComp && CombatCameraComp->IsManagingArmLength())
	{
		return;
	}

	const float CurrentArmLength=CamBoom->TargetArmLength;

	if (FMath::Abs(CurrentArmLength - Goal) < 1.f)
	{
		CamBoom->TargetArmLength=Goal;
		return;
	}

	//递归核心
	const float LerpAlpha=FMath::Clamp(GetWorld()->GetDeltaSeconds() * ZoomLerpSpeed, 0.f, 1.f);
	const float NewArmLength=FMath::Lerp(CurrentArmLength, Goal, LerpAlpha);

	CamBoom->TargetArmLength=NewArmLength;

	ArmLengthLerpTimerHandle=GetWorldTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this,&ThisClass::TickArmLengthLerp,Goal));
}


void AExtraPlayerCharacter::PlayProxyAction(EMoveReleaseAction Action)
{
	switch (Action)
	{
	case EMoveReleaseAction::QuickStopLeft:  PlayQuickStopMontage(true);   break;
	case EMoveReleaseAction::QuickStopRight: PlayQuickStopMontage(false);  break;
	case EMoveReleaseAction::Turn:           PlaySprintTurnMontage();     break;
	case EMoveReleaseAction::StopLeft:       PlayStopMontageForMode(true, EStopMontageGait::Run);    break;
	case EMoveReleaseAction::StopRight:      PlayStopMontageForMode(false, EStopMontageGait::Run);   break;
	case EMoveReleaseAction::StopWalkLeft:   PlayStopMontageForMode(true, EStopMontageGait::Walk);  break;
	case EMoveReleaseAction::StopWalkRight:  PlayStopMontageForMode(false, EStopMontageGait::Walk); break;
	case EMoveReleaseAction::StopSprintLeft: PlayStopMontageForMode(true, EStopMontageGait::Sprint);  break;
	case EMoveReleaseAction::StopSprintRight:PlayStopMontageForMode(false, EStopMontageGait::Sprint); break;
	case EMoveReleaseAction::JumpLeft:       PlayJumpMontage(true);   break;
	case EMoveReleaseAction::JumpRight:      PlayJumpMontage(false);  break;
	default: break;
	}
}

void AExtraPlayerCharacter::PlayQuickStopMontage(bool bLeft)
{
	UAnimMontage* MontageToPlay = bLeft ? LeftQuickStopRunMontage : RightQuickStopRunMontage;
	if (!MontageToPlay)
	{
		return;
	}

	// 目标直接用缓存的绝对朝向 TargetYaw，而不是「当前朝向 + 剩余角差」：
	// 后者会把角色在按键期间已经转掉的角度重复计入，急停会停在偏过的朝向
	const FRotator CurrentRot = GetActorRotation();
	const FRotator TargetRot(CurrentRot.Pitch, TargetYaw, CurrentRot.Roll);

	if (MotionWarpingComp)
	{
		FMotionWarpingTarget WarpTarget;
		WarpTarget.Name = FName("QuickStopTarget");
		WarpTarget.Location = GetActorLocation();
		WarpTarget.Rotation = TargetRot;
		MotionWarpingComp->AddOrUpdateWarpTarget(WarpTarget);
	}

	// 模拟代理从 0 起播：和服务器只差一个 RTT 的进度，引擎的位置修正量很小
	if (UAnimInstance* AnimInst = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		AnimInst->Montage_Play(MontageToPlay, 1.f, EMontagePlayReturnType::MontageLength, 0.f, true);
		AnimInst->OnMontageEnded.RemoveAll(this);
		AnimInst->OnMontageEnded.AddDynamic(this, &AExtraPlayerCharacter::OnStopMontageEnded);
	}
}

void AExtraPlayerCharacter::UpdateSprintTurnWarpTarget()
{
	if (!MotionWarpingComp)
	{
		return;
	}

	const FRotator CurrentRot = GetActorRotation();

	FMotionWarpingTarget WarpTarget;
	WarpTarget.Name = FName("TurnTarget");
	WarpTarget.Location = GetActorLocation();
	WarpTarget.Rotation = FRotator(CurrentRot.Pitch, TargetYaw, CurrentRot.Roll);
	MotionWarpingComp->AddOrUpdateWarpTarget(WarpTarget);
}

void AExtraPlayerCharacter::PlaySprintTurnMontage()
{
	UE_LOG(LogTemp, Warning, TEXT("[SprintTurn] 冲刺转身 Montage 起播"));

	if (!SprintTurnMontage)
	{
		UE_LOG(LogTemp, Warning, TEXT("[SprintTurn] 冲刺转身 Montage 未配置"));
		return;
	}

	// 用 MotionWarp 把角色从当前朝向扭转至目标朝向（TargetYaw 两端一致）
	UpdateSprintTurnWarpTarget();

	// 转身 montage 结束（播完/被打断）时清零停步请求与残留速度，
	if (UAnimInstance* AnimInst = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		AnimInst->Montage_Play(SprintTurnMontage, 1.f, EMontagePlayReturnType::MontageLength, 0.f, true);
		AnimInst->OnMontageEnded.RemoveAll(this);
		AnimInst->OnMontageEnded.AddDynamic(this, &AExtraPlayerCharacter::OnStopMontageEnded);
	}
}

bool AExtraPlayerCharacter::IsSprintTurnPlaying() const
{
	UAnimInstance* AnimInst = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr;
	return AnimInst && SprintTurnMontage && AnimInst->Montage_IsPlaying(SprintTurnMontage);
}

void AExtraPlayerCharacter::OnSprintTurnEndFrame()
{
	// 只在本地控制端决策；服务端与模拟端通过 Server_NotifyStopMontagePlayed / Rep 通道同步
	if (!IsLocallyControlled() || !IsSprintTurnPlaying())
	{
		return;
	}

	// 有输入：保持现有行为（移动会打断转身），这里不处理
	if (HasMoveInput())
	{
		return;
	}

	// 无输入：到指定帧切到左侧 Walk 停步
	PlayStopMontageForMode(true, EStopMontageGait::Walk);
	Server_NotifyStopMontagePlayed(true, EStopMontageGait::Walk);
}

void AExtraPlayerCharacter::PlayStopMontageForMode(bool bLeft, EStopMontageGait Gait)
{
	UAnimMontage* MontageToPlay ;
	
	switch (Gait)
	{
	case EStopMontageGait::Walk:
		MontageToPlay = bLeft ? LeftWalkStopMontage : RightWalkStopMontage;
		break;
	case EStopMontageGait::Sprint:
		MontageToPlay = bLeft ? LeftSprintStopMontage : RightSprintStopMontage;
		break;
	case EStopMontageGait::Run:
	default:
		MontageToPlay = bLeft ? LeftRunStopMontage : RightRunStopMontage;
		break;
	}

	// 对应步态资产还没配时回退到 RunStop，至少保证停步 Montage 能起播
	if (!MontageToPlay && Gait != EStopMontageGait::Run)
	{
		UE_LOG(LogTemp, Warning, TEXT("[StopMontage] %s 停步 Montage 未配置，回退 RunStop"),
			Gait == EStopMontageGait::Sprint ? TEXT("Sprint") : TEXT("Walk"));
		MontageToPlay = bLeft ? LeftRunStopMontage : RightRunStopMontage;
	}

	if (!MontageToPlay)
	{
		return;
	}

	if (UAnimInstance* AnimInst = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		AnimInst->Montage_Play(MontageToPlay, 1.f, EMontagePlayReturnType::MontageLength, 0.f, true);
		AnimInst->OnMontageEnded.RemoveAll(this);
		AnimInst->OnMontageEnded.AddDynamic(this, &AExtraPlayerCharacter::OnStopMontageEnded);
	}
}

void AExtraPlayerCharacter::PlayJumpMontage(bool bLeft)
{
	UAnimMontage* MontageToPlay = bLeft ? LeftJumpMontage : RightJumpMontage;

	if (!MontageToPlay)
	{
		UE_LOG(LogTemp, Warning, TEXT("[JumpMontage] %s起跳 Montage 未配置"), bLeft ? TEXT("左") : TEXT("右"));
		return;
	}

	// 起跳是瞬时动作，不参与停步的 OnMontageEnded 收尾
	if (UAnimInstance* AnimInst = GetMesh() ? GetMesh()->GetAnimInstance() : nullptr)
	{
		AnimInst->Montage_Play(MontageToPlay, 1.f, EMontagePlayReturnType::MontageLength, 0.f, true);
	}
}

void AExtraPlayerCharacter::OnStopMontageEnded(UAnimMontage* Montage, bool bInterrupted)
{
	if (Montage != LeftQuickStopRunMontage &&
		Montage != RightQuickStopRunMontage &&
		Montage != SprintTurnMontage &&
		Montage != LeftRunStopMontage &&
		Montage != RightRunStopMontage &&
		Montage != LeftWalkStopMontage &&
		Montage != RightWalkStopMontage &&
		Montage != LeftSprintStopMontage &&
		Montage != RightSprintStopMontage)
	{
		return;
	}

	// 冲刺转身不是停步：保留冲刺速度与冲刺状态，只清停步请求。
	// 否则正常播完会走下面的清零速度分支，冲刺被打断、动画状态回退，结束瞬间出现朝向/姿态跳变
	if (Montage == SprintTurnMontage)
	{
		if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()))
		{
			AI->ClearStopRequest();
		}

		// MW 的最终旋转可能在本帧缓存同步之后才生效，把旋转缓存对齐到当前朝向，
		if (UExtraGameMovementComponent* MoveComp = Cast<UExtraGameMovementComponent>(GetCharacterMovement()))
		{
			MoveComp->SyncRotationCache();
		}

		UE_LOG(LogTemp, Warning, TEXT("[SprintTurn] End  CapsuleYaw=%.1f TargetYaw=%.1f VelYaw=%.1f Interrupted=%d"),
			GetActorRotation().Yaw, TargetYaw, GetVelocity().Rotation().Yaw, bInterrupted ? 1 : 0);
		return;
	}

	UCharacterMovementComponent* CMC = GetCharacterMovement();
	
	if (UExtraGameAnimInstance* AI = Cast<UExtraGameAnimInstance>(GetMesh()->GetAnimInstance()))
	{
		AI->ClearStopRequest();

		// 只在正常播完时清零残留速度。
		// 重新移动时保持当前残余速度并叠加新输入的速度
		if (!bInterrupted)
		{
			if (CMC)
			{
				CMC->Velocity = FVector::ZeroVector;
			}
		}
	}
}

void AExtraPlayerCharacter::Server_SendInputDirection_Implementation(FVector InputDir)
{
	InputDirection = InputDir;
}

void AExtraPlayerCharacter::CancelStopMontageIfPlaying() const 
{
	UAnimInstance* AnimInst = GetMesh()->GetAnimInstance();
	if (!AnimInst)
	{
		return;
	}

	// 清掉停步请求。
	if (UExtraGameAnimInstance* GameAI = Cast<UExtraGameAnimInstance>(AnimInst))
	{
		GameAI->ClearStopRequest();
	}
	
	const UAnimMontage* StopMontages[] = {
		LeftQuickStopRunMontage, RightQuickStopRunMontage,
		SprintTurnMontage,
		LeftRunStopMontage, RightRunStopMontage,
		LeftWalkStopMontage, RightWalkStopMontage,
		LeftSprintStopMontage, RightSprintStopMontage };

	FString StoppedNames;
	for (const UAnimMontage* StopMontage : StopMontages)
	{
		if (StopMontage && AnimInst->Montage_IsPlaying(StopMontage))
		{
			if (!StoppedNames.IsEmpty())
			{
				StoppedNames += TEXT(",");
			}
			StoppedNames += StopMontage->GetName();

			AnimInst->Montage_StopWithBlendOut(StopMontage->BlendOut, StopMontage);
			
			UE_LOG(LogTemp, Warning, TEXT("Stopped StopMontage: %s"), *StoppedNames);
		}
	}
}

void AExtraPlayerCharacter::OnNormalAttackStarted(const FInputActionValue& InputActionValue)
{
	if (IsDead() || !AbilitySystemComponent)
	{
		return;
	}

	bHoldingAttack = true;
	Server_SetHoldingAttack(true);
	
	bLongPressed = false;

	// 启动重击长按阈值定时器：按住达到 HeavyAttackHoldTime 才进入「长按重击」判定
	GetWorldTimerManager().SetTimer(
		HeavyAttackHoldTimerHandle,
		this,
		&ThisClass::OnReachHeavyThreshold,
		HeavyAttackHoldTime,
		false);

	// 按下即发送轻击输入。
	// 空中按形态分派：一阶段直接打空中攻击，二阶段交给二阶段空中连段GA，
	FGameplayTag AttackTag = UUExtraAbilitySystemStatic::GetLightAttackInputTag();
	if (GetCharacterMovement() && GetCharacterMovement()->IsFalling()
		&& !AbilitySystemComponent->HasMatchingGameplayTag(UUExtraAbilitySystemStatic::GetPhase2StateTag()))
	{
		AttackTag = UUExtraAbilitySystemStatic::GetAirDiveInputTag();
	}

	AbilitySystemComponent->AbilityInputTagPressed(AttackTag);
}

void AExtraPlayerCharacter::OnNormalAttackCompleted(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	bHoldingAttack = false;
	bLongPressed = false;

	// 与按下时对称：松开同样要上行，否则服务端会一直以为按着，自动续段停不下来
	Server_SetHoldingAttack(false);
	
	if (GetWorldTimerManager().IsTimerActive(HeavyAttackHoldTimerHandle))
	{
		GetWorldTimerManager().ClearTimer(HeavyAttackHoldTimerHandle);
	}

	// 松手：让监听输入松开的能力收到 release（蓄力重击靠它打出结束段）。
	// 轻击与重击共用同一个物理键，两个都松开
	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->AbilityInputTagReleased(UUExtraAbilitySystemStatic::GetHeavyAttackInputTag());
		AbilitySystemComponent->AbilityInputTagReleased(UUExtraAbilitySystemStatic::GetLightAttackInputTag());
	}
}

void AExtraPlayerCharacter::OnReachHeavyThreshold()
{
	if (IsDead())
	{
		return;
	}

	bLongPressed = true;

	if (!AbilitySystemComponent)
	{
		return;
	}

	// 二阶段：纯长按达阈值即触发重击，是否真正激活由 GA 的 State.Phase2 门控裁决
	if (AbilitySystemComponent->HasMatchingGameplayTag(UUExtraAbilitySystemStatic::GetPhase2StateTag()))
	{
		// 攻击强化就绪时改触发 GA_AttackPro_Phase_2。走专属 Tag 分流：
		const bool bAttackProReady =
			AbilitySystemComponent->HasMatchingGameplayTag(UUExtraAbilitySystemStatic::GetProReadyTag());

		// 长按达阈值：等同一次重击输入。这里在定时器回调里，已错过本帧的 ProcessAbilityInput，手动补一次
		AbilitySystemComponent->AbilityInputTagPressed(
			bAttackProReady
				? UUExtraAbilitySystemStatic::GetAttackProInputTag()
				: UUExtraAbilitySystemStatic::GetHeavyAttackInputTag());
		AbilitySystemComponent->ProcessAbilityInput();
		return;
	}

	// 一阶段：需打满能量才触发重击
	if (AbilitySystemComponent->HasMatchingGameplayTag(UUExtraAbilitySystemStatic::GetPhase1StateTag()))
	{
		const float EnergyValue = AbilitySystemComponent->GetNumericAttribute(UExtraGameAttributeSet::GetEnergyValueAttribute());
		if (EnergyValue >= GetHeavyComboEnergyNeed())
		{
			AbilitySystemComponent->AbilityInputTagPressed(UUExtraAbilitySystemStatic::GetHeavyAttackInputTag());
			AbilitySystemComponent->ProcessAbilityInput();
		}
	}
}

float AExtraPlayerCharacter::GetHeavyComboEnergyNeed() const
{
	if (AbilitySystemComponent)
	{
		return AbilitySystemComponent->GetNumericAttribute(UExtraGameAttributeSet::GetEnergyMaxValueAttribute());
	}
	return 0.f;
}

bool AExtraPlayerCharacter::ConsumeSkill01ComboBoost()
{
	const bool bPending = bSkill01ComboBoost;
	bSkill01ComboBoost = false;
	return bPending;
}

void AExtraPlayerCharacter::OnSkillStarted(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	// 按住状态：长按到技能 Montage 的居合检测帧有条件进入居合
	bHoldingSkill = true;

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->AbilityInputTagPressed(UUExtraAbilitySystemStatic::GetSkillInputTag());
	}
}

void AExtraPlayerCharacter::OnSkillCompleted(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	bHoldingSkill = false;
}

void AExtraPlayerCharacter::OnUltimateStarted(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->AbilityInputTagPressed(UUExtraAbilitySystemStatic::GetUltimateInputTag());
	}
}

void AExtraPlayerCharacter::OnDodgeStarted(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	// 记录闪避触发键按下：进入冲刺后需持续按住才算确认
	Server_SetDodgeKeyHeld(true);

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->AbilityInputTagPressed(UUExtraAbilitySystemStatic::GetDodgeInputTag());
	}
}

void AExtraPlayerCharacter::OnDodgeCompleted(const FInputActionValue& InputActionValue)
{
	if (IsDead())
	{
		return;
	}

	Server_SetDodgeKeyHeld(false);
}

void AExtraPlayerCharacter::OnToggleAIPerception(const FInputActionValue& InputActionValue)
{
	Server_ToggleAIPerception();
}