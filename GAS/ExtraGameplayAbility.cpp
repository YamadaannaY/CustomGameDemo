#include "ExtraGameplayAbility.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "GameplayEffect.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "TimerManager.h"
#include "Abilities/Tasks/AbilityTask_WaitGameplayEvent.h"
#include "EngineUtils.h"
#include "DrawDebugHelpers.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MotionWarpingComponent.h"
#include "RootMotionModifier.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "ExtractGameCharacter/ExtraPlayerCharacter.h"
#include "ExtractGameCharacter/WeaponSystem/ExtraGameAttributeSet.h"
#include "ExtractGameCharacter/WeaponSystem/ExtraGameWeaponComponent.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "ExtractGameCharacter/GAS/ExtraGameplayTypes.h"
#include "ExtractGameCharacter/Camera/UCombatCameraComponent.h"

namespace
{
	// 应用一次伤害 Spec 并按「本次预期伤害」发飘字。
	// 不能读 Health/Shield 前后差：致死伤害被 clamp 到 0 时只能显示剩余血量，
	// 玩家应看到 GE 里 Data.Damage 原本的数值（护盾吸收 / 超杀都不影响显示）。
	void ApplyDamageSpecAndReportCue(UAbilitySystemComponent* SourceASC, AActor* Target,
		UAbilitySystemComponent* TargetASC, const FGameplayEffectSpec& Spec)
	{
		SourceASC->ApplyGameplayEffectSpecToTarget(Spec, TargetASC);

		const float IntendedDamage = -Spec.GetSetByCallerMagnitude(
			UUExtraAbilitySystemStatic::GetDamageSetByCallerTag(), false, 0.f);
		UUExtraAbilitySystemStatic::SendDamageNumberCue(Target, FMath::Max(0.f, IntendedDamage));
	}
}

UExtraGameplayAbility::UExtraGameplayAbility()
{
	NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::LocalPredicted;
	NetSecurityPolicy = EGameplayAbilityNetSecurityPolicy::ClientOrServer;

	ForwardOvershootStateTag = UUExtraAbilitySystemStatic::GetForwardOvershootStateTag();
}

void UExtraGameplayAbility::EndAbility(const FGameplayAbilitySpecHandle Handle,
                                       const FGameplayAbilityActorInfo* ActorInfo, const FGameplayAbilityActivationInfo ActivationInfo,
                                       bool bReplicateEndAbility, bool bWasCancelled)
{
	// 基类对「重复 EndAbility」（预测结束 + 服务端确认、取消等）的拦截在 Super::EndAbility 内部，
	// 而本函数在调 Super 之前就做了副作用（隐藏武器、清相机请求等）。不先挡一次的话，
	// 第二次 end 会把下一段 GA 刚显示出来的武器又整体隐藏掉，也就是EndGA之外的清理逻辑只做一次
	if (!IsEndAbilityValid(Handle, ActorInfo))
	{
		return;
	}

	//这一部分武器显隐逻辑一般情况下不应触发，因为这意味着两个具有武器操作能力的GA被同时激活
	AExtraPlayerCharacter* Char = Cast<AExtraPlayerCharacter>(GetAvatarActorFromActorInfo());
	if (Char && Char->GetWeaponComponent() && ClearWeaponShowOnAbilityEnd)
	{
		// 只在本 GA 仍是「当前动画持有者」时隐藏武器。
		UAbilitySystemComponent* ASC = GetAbilitySystemComponentFromActorInfo();
		const UGameplayAbility* AnimatingAbility = ASC ? ASC->GetAnimatingAbility() : nullptr;

		if (!AnimatingAbility || AnimatingAbility == this)
		{
			Char->GetWeaponComponent()->HideAllWeapon();
		}
	}

	// 兜底：异常终止未触发 ANS 的 NotifyEnd，进行一次强制关闭轨迹扫描窗口
	if (Char && Char->GetWeaponComponent())
	{
		Char->GetWeaponComponent()->EndWeaponTrace();
	}

	// 兜底：同上，清理相机请求放置滞留在栈里，
	if (Char)
	{
		if (UCombatCameraComponent* CamComp = Char->FindComponentByClass<UCombatCameraComponent>())
		{
			CamComp->ClearAllRequests();
		}
	}
	
	// 恢复重力缩放,恢复到引擎默认，而非激活前那一刻的值。
	if (bEnableGravityScale)
	{
		if (ACharacter* AvatarChar = Cast<ACharacter>(GetAvatarActorFromActorInfo()))
		{
			if (UCharacterMovementComponent* Movement = AvatarChar->GetCharacterMovement())
			{
				Movement->GravityScale = DefaultGravityScale;
			}
		}
	}

	// 兜底清理霸体 / CancelWindow 由 UExtraAbilityBase::EndAbility 统一处理

	// 解绑 MW 每帧回调并移除已注册的 warp target，避免 GA 结束后残留
	if (Char && Char->GetMotionWarpingComponent())
	{
		Char->GetMotionWarpingComponent()->OnPreUpdate.RemoveAll(this);
		Char->GetMotionWarpingComponent()->RemoveWarpTarget(LockOnWarpTargetName);
		Char->GetMotionWarpingComponent()->RemoveWarpTarget(ForwardOvershootTargetName);
	}
	
	WarpSwitchBaseline.Reset();
	UnbindOvershootMovementCheck();
	ForwardOvershootModifier.Reset();
	CurrentForwardOvershoot = FForwardOvershootPoint();

	// 多段伤害调度：GA 结束即停止剩余段，避免断招后继续掉血
	ClearDamageSequences();
	GrantedSegmentEnergyKeys.Reset();

	SetForwardOvershootStateTag(false);

	Super::EndAbility(Handle, ActorInfo, ActivationInfo, bReplicateEndAbility, bWasCancelled);
}

void UExtraGameplayAbility::PreActivate(const FGameplayAbilitySpecHandle Handle,
	const FGameplayAbilityActorInfo* ActorInfo, const FGameplayAbilityActivationInfo ActivationInfo,
	FOnGameplayAbilityEnded::FDelegate* OnGameplayAbilityEndedDelegate, const FGameplayEventData* TriggerEventData)
{
	Super::PreActivate(Handle, ActorInfo, ActivationInfo, OnGameplayAbilityEndedDelegate, TriggerEventData);

	// 新一次激活 = 新的一次攻击：能量去重标记复位
	LastEnergyGainMontage = nullptr;
	LastEnergyGainSection = NAME_None;
	bEnergyGainedForCurrentAttack = false;
	GrantedSegmentEnergyKeys.Reset();
	
	if (AExtraPlayerCharacter* PlayerChar = GetOwningAvatarCharacter())
	{
		PlayerChar->CancelStopMontageIfPlaying();
	}

	// 移动打断在此统一监听。由AN_Cancel在动画帧发送
	if (bEnableMovementCancel)
	{
		SetupMovementCancel();
	}

	// CancelWindow / 霸体窗口 / 推力监听的挂载由 UExtraAbilityBase::PreActivate 统一处理

	// 通用武器碰撞伤害：攻击 GA 开启WeaponDamage选项后，服务端监听Trace命中事件并应用DamageGE。
	if (bEnableWeaponDamage && K2_HasAuthority())
	{
		SetupDamageListener();
	}

	// 角色中心范围伤害：开启 bEnableAreaDamage 后，服务端监听范围伤害触发事件并做半径判定。
	if (bEnableAreaDamage && K2_HasAuthority())
	{
		SetupAreaDamageListener();
	}

	// 重力缩放：激活时缓存引擎默认重力（仅首次）并应用 AbilityGravityScale，EndAbility 统一恢复默认。
	if (bEnableGravityScale)
	{
		if (ACharacter* AvatarChar = Cast<ACharacter>(GetAvatarActorFromActorInfo()))
		{
			if (UCharacterMovementComponent* Movement = AvatarChar->GetCharacterMovement())
			{
				if (!bGravityDefaultCached)
				{
					if (const UCharacterMovementComponent* DefaultMovement = Movement->GetClass()->GetDefaultObject<UCharacterMovementComponent>())
					{
						DefaultGravityScale = DefaultMovement->GravityScale;
					}
					
					//全局只缓存一次
					bGravityDefaultCached = true;
				}

				Movement->GravityScale = AbilityGravityScale;
			}
		}
	}

	// MW每次激活前判定好要应用的Rot和Loc
	if (bRotateToLockTarget || bEnableForwardOvershoot)
	{
		if (AExtraPlayerCharacter* PlayerChar = GetOwningAvatarCharacter())
		{
			if (UMotionWarpingComponent* MWC = PlayerChar->GetMotionWarpingComponent())
			{
				MWC->OnPreUpdate.AddDynamic(this, &ThisClass::OnMotionWarpingPreUpdate);
			}
		}

		UpdateLockOnWarpTarget();
	}
}

void UExtraGameplayAbility::SetupMovementCancel()
{
	UAbilityTask_WaitGameplayEvent* WaitCancelTask = UAbilityTask_WaitGameplayEvent::WaitGameplayEvent(this, GetMovementCancelTag());
	WaitCancelTask->EventReceived.AddDynamic(this, &ThisClass::OnMovementCancelNotifyReceived);
	WaitCancelTask->ReadyForActivation();
}

void UExtraGameplayAbility::OnMovementCancelTriggered()
{
	const FString GAName = GetClass()->GetName();
	UE_LOG(LogTemp, Log, TEXT("[MovementCancel] %s GA 被取消"), *GAName);
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(-1, 3.0f, FColor::Yellow,
			FString::Printf(TEXT("%s GA 被取消"), *GAName));
	}
}

void UExtraGameplayAbility::SetupDamageListener()
{
	// OnlyTriggerOnce=false：一个攻击窗口命中多个目标、或一个蒙太奇含多个窗口时都要响应
	UAbilityTask_WaitGameplayEvent* WaitDamageTask = UAbilityTask_WaitGameplayEvent::WaitGameplayEvent(
		this, GetDamageEventTag(), nullptr,false,true);
	WaitDamageTask->EventReceived.AddDynamic(this, &ThisClass::OnDamageEventReceived);
	WaitDamageTask->ReadyForActivation();
}

FGameplayTag UExtraGameplayAbility::GetDamageEventTag() const
{
	return UUExtraAbilitySystemStatic::GetAbilityDamageEventTag();
}

TSubclassOf<UGameplayEffect> UExtraGameplayAbility::GetDamageEffect() const
{
	return DefaultWeaponDamageEffect;
}

void UExtraGameplayAbility::OnDamageEventReceived(FGameplayEventData Data)
{
	DoDamage(Data);
}

void UExtraGameplayAbility::DoDamage(const FGameplayEventData& Data)
{
	// 伤害判定只在服务端执行（来源：武器轨迹扫描经 GameplayEvent 发送的 TargetData）
	if (!K2_HasAuthority())
	{
		return;
	}

	const TArray<AActor*> HitActors = UAbilitySystemBlueprintLibrary::GetAllActorsFromTargetData(Data.TargetData);
	if (HitActors.Num() == 0)
	{
		return;
	}

	// 攻击段表是唯一伤害来源；未配置 = 这一段没有伤害
	const FAttackSegmentConfig* SegmentConfig = FindAttackSegmentConfig();
	if (!SegmentConfig)
	{
		return;
	}

	// 伤害窗口标识（ANS_WeaponTrace / AN_AreaCheck 附带）；为空则用通用整段配置（即所有造成伤害的部分都会应用的无Id配置部分）
	FName WindowId = NAME_None;
	if (const FDamageWindowData* WindowData = FindTargetData<FDamageWindowData>(Data.TargetData))
	{
		WindowId = WindowData->WindowId;
	}

	ApplyDamageProfile(HitActors, *SegmentConfig, WindowId);
}

const FAttackSegmentConfig* UExtraGameplayAbility::FindAttackSegmentConfig() const
{
	if (AttackSegmentConfigs.Num() == 0)
	{
		return nullptr;
	}

	UAnimMontage* Montage = nullptr;
	FName Section = NAME_None;
	ResolveEnergyGainContext(Montage, Section);

	// 1) Section 精确匹配：多 Section 的 Combo 用这个
	if (Section != NAME_None)
	{
		if (const FAttackSegmentConfig* Found = AttackSegmentConfigs.Find(Section))
		{
			return Found;
		}
	}

	// 2) Montage 名匹配：单 Section 的 GA 只配一次，不必按 "Default" 逐个配
	if (Montage)
	{
		if (const FAttackSegmentConfig* Found = AttackSegmentConfigs.Find(Montage->GetFName()))
		{
			return Found;
		}
	}

	return nullptr;
}

void UExtraGameplayAbility::ResolveEnergyGainContext(UAnimMontage*& OutMontage, FName& OutSection) const
{
	OutMontage = GetEnergyGainMontage();
	OutSection = GetEnergyGainSection();

	// 子类没覆写时，自动取当前播放的 Montage / Section
	if (!OutMontage || OutSection == NAME_None)
	{
		if (const UAnimInstance* AnimInst = GetOwnerAnimInstance())
		{
			UAnimMontage* ActiveMontage = AnimInst->GetCurrentActiveMontage();
			if (!OutMontage)
			{
				OutMontage = ActiveMontage;
			}
			if (OutSection == NAME_None && ActiveMontage)
			{
				OutSection = AnimInst->Montage_GetCurrentSection(ActiveMontage);
			}
		}
	}
}

float UExtraGameplayAbility::ClaimEnergyValue(float Value)
{
	UAnimMontage* CurrentPlayMontage = GetEnergyGainMontage();
	const FName CurrentSection = GetEnergyGainSection();

	// 换段即视为新的一次攻击
	if (CurrentPlayMontage != LastEnergyGainMontage || CurrentSection != LastEnergyGainSection)
	{
		LastEnergyGainMontage = CurrentPlayMontage;
		LastEnergyGainSection = CurrentSection;
		bEnergyGainedForCurrentAttack = false;
	}

	if (bEnergyGainedForCurrentAttack)
	{
		return 0.f;
	}

	bEnergyGainedForCurrentAttack = true;
	return Value;
}

void UExtraGameplayAbility::ApplyDamageProfile(const TArray<AActor*>& Targets, const FAttackSegmentConfig& Config, FName WindowId)
{
	if (!K2_HasAuthority() || Targets.Num() == 0)
	{
		return;
	}
	if (!GetDamageEffect())
	{
		return;
	}

	// 初始赋值为默认窗口，有伤害窗口 ID 且配置里命中时用具体ID窗口段
	const TArray<FDamageSegment>* SourceSegments = &Config.DamageSegments;
	if (WindowId != NAME_None)
	{
		for (const FDamageWindowConfig& Window : Config.DamageWindows)
		{
			if (Window.WindowId == WindowId)
			{
				SourceSegments = &Window.DamageSegments;
				break;
			}
		}
	}
	if (SourceSegments->Num() == 0)
	{
		return;
	}

	// 段级能量开关：开启后使用各 FDamageSegment.EnergyGain，在段实际结算时发放（含资格门控）；
	// 关闭时维持旧行为：使用段级 EnergyGain，同一 Montage+Section 只认领一次
	const bool bPerSegmentEnergy = Config.bUsePerSegmentEnergy && CanGainEnergy();

	// Count 展开
	TArray<FDamageSegment> Segments;
	for (const FDamageSegment& Segment : *SourceSegments)
	{
		const int32 Count = FMath::Max(1, Segment.Count);
		for (int32 i = 0; i < Count; ++i)
		{
			FDamageSegment Expanded = Segment;
			if (!bPerSegmentEnergy)
			{
				Expanded.EnergyGain = 0.f;
			}
			Segments.Add(Expanded);
		}
	}

	// 旧路径：RequiredTags 由 GetConfiguredEnergyGain 检查
	if (!Config.bUsePerSegmentEnergy)
	{
		const float EnergyGain = GetConfiguredEnergyGain();
		if (EnergyGain > 0.f)
		{
			AddEnergyValue(ClaimEnergyValue(EnergyGain));
		}
	}

	// 段级能量去重上下文：在命中帧解析并随序列保存，避免段调度期间 Section 变化影响去重键
	FName EnergyMontageName = NAME_None;
	FName EnergySection = NAME_None;
	if (bPerSegmentEnergy)
	{
		UAnimMontage* ContextMontage = nullptr;
		ResolveEnergyGainContext(ContextMontage, EnergySection);
		EnergyMontageName = ContextMontage ? ContextMontage->GetFName() : NAME_None;
	}

	for (AActor* Target : Targets)
	{
		if (!IsValid(Target))
		{
			continue;
		}

		//同一目标已在调度中则不重复开一套
		const bool bAlreadyRunning = ActiveDamageSequences.ContainsByPredicate(
			[Target](const TSharedPtr<FDamageSequence>& Sequence)
			{
				return Sequence.IsValid() && Sequence->Target.Get() == Target;
			});
		if (bAlreadyRunning)
		{
			continue;
		}

		//为每个Target配置一个Seq，这个Seq包含目标、多段同一个伤害的数组，以及激活间隔，是否触发受击
		TSharedPtr<FDamageSequence> Sequence = MakeShared<FDamageSequence>();
		Sequence->Target = Target;
		Sequence->Segments = Segments;
		Sequence->Interval = FMath::Max(0.f, Config.SegmentInterval);
		Sequence->bSendHitReact = Config.bSendHitReact;
		Sequence->WindowId = WindowId;
		Sequence->EnergyMontageName = EnergyMontageName;
		Sequence->EnergySection = EnergySection;
		ActiveDamageSequences.Add(Sequence);

		ApplyNextDamageSegment(Sequence->Target);
	}
}

void UExtraGameplayAbility::ApplyNextDamageSegment(TWeakObjectPtr<AActor> Target)
{
	const int32 SequenceIndex = ActiveDamageSequences.IndexOfByPredicate(
		[&Target](const TSharedPtr<FDamageSequence>& Sequence)
		{
			return Sequence.IsValid() && Sequence->Target == Target;
		});
	if (SequenceIndex == INDEX_NONE)
	{
		return;
	}

	const TSharedPtr<FDamageSequence> Sequence = ActiveDamageSequences[SequenceIndex];
	AActor* TargetActor = Sequence->Target.Get();
	UAbilitySystemComponent* SourceASC = GetAbilitySystemComponentFromActorInfo();
	UAbilitySystemComponent* TargetASC = IsValid(TargetActor)
		? UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(TargetActor)
		: nullptr;
	const TSubclassOf<UGameplayEffect> DamageEffect = GetDamageEffect();

	if (!Sequence->Segments.IsValidIndex(Sequence->NextIndex) || !SourceASC || !TargetASC || !DamageEffect)
	{
		ActiveDamageSequences.RemoveAt(SequenceIndex);
		return;
	}

	AActor* Avatar = GetAvatarActorFromActorInfo();
	if (!Avatar)
	{
		ActiveDamageSequences.RemoveAt(SequenceIndex);
		return;
	}

	const FDamageSegment& Segment = Sequence->Segments[Sequence->NextIndex];
	const int32 SegmentIndex = Sequence->NextIndex;
	const bool bIsFirstSegment = (Sequence->NextIndex == 0);
	++Sequence->NextIndex;

	// 一次命中序列只允许第一个击飞段生效（后续段即使勾了击飞也抑制）
	const bool bKnockDownThisSegment = Segment.bKnockDown && !Sequence->bKnockDownUsed;
	if (bKnockDownThisSegment)
	{
		Sequence->bKnockDownUsed = true;
	}

	FGameplayEffectContextHandle Context = SourceASC->MakeEffectContext();
	Context.AddInstigator(Avatar, Avatar);
	Context.AddSourceObject(Avatar);
	FGameplayEffectSpecHandle SpecHandle = SourceASC->MakeOutgoingSpec(DamageEffect, GetAbilityLevel(), Context);
	if (!SpecHandle.Data.IsValid())
	{
		ActiveDamageSequences.RemoveAt(SequenceIndex);
		return;
	}

	// 数值：攻击力 × 系数（负值扣血，伤害 GE 的 Modifier 需引用 Data.Damage）
	const float AttackPower = SourceASC->GetNumericAttribute(UExtraGameAttributeSet::GetAttackPowerAttribute());
	SpecHandle.Data->SetSetByCallerMagnitude(
		UUExtraAbilitySystemStatic::GetDamageSetByCallerTag(), -AttackPower * Segment.Coefficient);

	// 表现：第一段发受击、第一个击飞段发倒地；同一序列其余段全部抑制
	const bool bTriggerReaction = Sequence->bSendHitReact && (bIsFirstSegment || bKnockDownThisSegment);
	SpecHandle.Data->SetSetByCallerMagnitude(
		UUExtraAbilitySystemStatic::GetHitReactionTriggerTag(), bTriggerReaction ? 1.f : 0.f);

	//传递PushVel
	if (bKnockDownThisSegment)
	{
		SpecHandle.Data->SetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionLevelTag(), 1.f);
		SpecHandle.Data->SetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionKnockbackXTag(), Segment.KnockbackVelocity.X);
		SpecHandle.Data->SetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionKnockbackYTag(), Segment.KnockbackVelocity.Y);
		SpecHandle.Data->SetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionKnockbackZTag(), Segment.KnockbackVelocity.Z);
		SpecHandle.Data->SetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionOverrideXYTag(), Segment.bOverrideXY ? 1.f : 0.f);
		SpecHandle.Data->SetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionOverrideZTag(), Segment.bOverrideZ ? 1.f : 0.f);
	}

	ApplyDamageSpecAndReportCue(SourceASC, TargetActor, TargetASC, *SpecHandle.Data.Get());

	// 段级能量：本次伤害段实际结算后发放；同一激活内同一伤害窗口的同一展开段只发一次，
	// AOE / 武器轨迹多目标命中不按目标数倍增
	if (Segment.EnergyGain > 0.f)
	{
		FSegmentEnergyKey EnergyKey;
		EnergyKey.MontageName = Sequence->EnergyMontageName;
		EnergyKey.Section = Sequence->EnergySection;
		EnergyKey.WindowId = Sequence->WindowId;
		EnergyKey.SegmentIndex = SegmentIndex;
		if (TryClaimSegmentEnergy(EnergyKey))
		{
			AddEnergyValue(Segment.EnergyGain);
		}
	}

	if (!Sequence->Segments.IsValidIndex(Sequence->NextIndex))
	{
		ActiveDamageSequences.RemoveAt(SequenceIndex);
		return;
	}

	//递归，如果有间隔，则过了间隔之后再触发下一段伤害
	if (Sequence->Interval > 0.f)
	{
		if (UWorld* World = GetWorld())
		{
			FTimerDelegate Delegate;
			Delegate.BindWeakLambda(this, [this, Target]()
			{
				ApplyNextDamageSegment(Target);
			});
			World->GetTimerManager().SetTimer(Sequence->TimerHandle, Delegate, Sequence->Interval, false);
		}
	}
	else
	{
		ApplyNextDamageSegment(Target);
	}
}

void UExtraGameplayAbility::ClearDamageSequences()
{
	if (UWorld* World = GetWorld())
	{
		for (const TSharedPtr<FDamageSequence>& Sequence : ActiveDamageSequences)
		{
			if (Sequence.IsValid())
			{
				World->GetTimerManager().ClearTimer(Sequence->TimerHandle);
			}
		}
	}
	ActiveDamageSequences.Reset();
}

float UExtraGameplayAbility::GetConfiguredEnergyGain() const
{
	const FAttackSegmentConfig* Config = FindAttackSegmentConfig();
	if (!Config || Config->EnergyGain <= 0.f)
	{
		return 0.f;
	}

	if (!CanGainEnergy())
	{
		return 0.f;
	}

	return Config->EnergyGain;
}

bool UExtraGameplayAbility::CanGainEnergy() const
{
	if (EnergyGainRequiredTags.IsEmpty())
	{
		return true;
	}

	const UAbilitySystemComponent* ASC = GetAbilitySystemComponentFromActorInfo();
	return ASC && ASC->HasAllMatchingGameplayTags(EnergyGainRequiredTags);
}

bool UExtraGameplayAbility::TryClaimSegmentEnergy(const FSegmentEnergyKey& Key)
{
	if (GrantedSegmentEnergyKeys.Contains(Key))
	{
		return false;
	}

	GrantedSegmentEnergyKeys.Add(Key);
	return true;
}

UAnimMontage* UExtraGameplayAbility::GetEnergyGainMontage() const
{
	return nullptr;
}

FName UExtraGameplayAbility::GetEnergyGainSection() const
{
	return NAME_None;
}

void UExtraGameplayAbility::AddEnergyValue(float Delta)
{
	if (Delta == 0.f)
	{
		return;
	}

	if (!K2_HasAuthority())
	{
		return;
	}

	UAbilitySystemComponent* ASC = GetAbilitySystemComponentFromActorInfo();
	if (!ASC)
	{
		return;
	}

	const FGameplayAttribute EnergyAttribute = UExtraGameAttributeSet::GetEnergyValueAttribute();
	ASC->SetNumericAttributeBase(EnergyAttribute, ASC->GetNumericAttribute(EnergyAttribute) + Delta);
}

FGameplayTag UExtraGameplayAbility::GetAreaDamageTriggerTag() const
{
	return UUExtraAbilitySystemStatic::GetAreaDamageTag();
}

void UExtraGameplayAbility::SetupAreaDamageListener()
{
	// OnlyTriggerOnce=false：一段 Montage 内多个伤害帧（多个 AN）都要响应
	UAbilityTask_WaitGameplayEvent* WaitAreaTask = UAbilityTask_WaitGameplayEvent::WaitGameplayEvent(
		this, GetAreaDamageTriggerTag(), nullptr,false,true);
	WaitAreaTask->EventReceived.AddDynamic(this, &ThisClass::OnAreaDamageEventReceived);
	WaitAreaTask->ReadyForActivation();
}

void UExtraGameplayAbility::OnAreaDamageEventReceived(FGameplayEventData Payload)
{
	// 解析 AN 提供的圆心参数与半径覆写
	FVector CenterOffset = FVector::ZeroVector;
	float Radius = 0.f;
	EAreaCenterMode CenterMode = EAreaCenterMode::Inherit;
	FName WindowId = NAME_None;

	const FGameplayAbilityTargetDataHandle& Handle = Payload.TargetData;
	if (const FAreaCheckData* AreaData = FindTargetData<FAreaCheckData>(Handle))
	{
		CenterOffset = AreaData->CenterOffset;
		Radius = AreaData->Radius;
		CenterMode = AreaData->CenterMode;
	}
	if (const FDamageWindowData* WindowData = FindTargetData<FDamageWindowData>(Handle))
	{
		WindowId = WindowData->WindowId;
	}

	PerformAreaDamage(CenterOffset, Radius, CenterMode, WindowId);
}

void UExtraGameplayAbility::PerformAreaDamage(const FVector& CenterOffset, float Radius, EAreaCenterMode CenterMode, FName WindowId)
{
	// 伤害判定只在服务端执行
	if (!K2_HasAuthority())
	{
		return;
	}

	AExtraCharacter* Char = Cast<AExtraCharacter>(GetAvatarActorFromActorInfo());
	UWorld* World = GetWorld();
	if (!Char || !World)
	{
		return;
	}

	// AN 未指定半径时沿用 GA 自身配置
	if (Radius <= 0.f)
	{
		Radius = AreaDamageRadius;
	}
	if (Radius <= 0.f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[ExtraGameplayAbility] PerformAreaDamage: 半径 <= 0（AN 与 GA 均未配置），skip."));
		return;
	}

	// AN 未指定圆心来源（Inherit）时用 GA 配置解析
	if (CenterMode == EAreaCenterMode::Inherit)
	{
		CenterMode = bAreaDamageUseLockTargetAsCenter ? EAreaCenterMode::LockTarget : EAreaCenterMode::Owner;
	}

	// 圆心：LockTarget 且当前有锁定目标时取目标位置（忽略 CenterOffset）；否则角色位置 + XY 偏移（Z 沿用角色高度）
	FVector Center = Char->GetActorLocation();
	bool bCenterOnLockTarget = false;
	if (CenterMode == EAreaCenterMode::LockTarget)
	{
		if (const AExtraPlayerCharacter* PlayerChar = GetOwningAvatarCharacter())
		{
			if (const AActor* LockTarget = PlayerChar->GetLockTarget())
			{
				Center = LockTarget->GetActorLocation();
				bCenterOnLockTarget = true;
			}
		}
	}

	if (!bCenterOnLockTarget)
	{
		// CenterOffset 为角色局部空间（X=前、Y=右），按角色朝向 Yaw 旋转后叠加；Z 忽略
		const float Yaw = Char->GetActorRotation().Yaw;
		const FVector WorldOffset = FRotator(0.f, Yaw, 0.f).RotateVector(FVector(CenterOffset.X, CenterOffset.Y, 0.f));
		Center.X += WorldOffset.X;
		Center.Y += WorldOffset.Y;
	}

	// 收集半径内敌方存活单位（与 HeavyAttack 时停判定同口径：不同 Team + Health>0）
	TArray<AActor*> Targets;
	for (TActorIterator<AExtraCharacter> It(World); It; ++It)
	{
		AExtraCharacter* Enemy = *It;
		if (!Enemy || Enemy == Char)
		{
			continue;
		}
		if (Enemy->GetGenericTeamId() == Char->GetGenericTeamId())
		{
			continue;
		}

		const UAbilitySystemComponent* EnemyASC = Enemy->GetAbilitySystemComponent();
		if (!EnemyASC || EnemyASC->GetNumericAttribute(UExtraGameAttributeSet::GetHealthAttribute()) <= 0.f)
		{
			continue;
		}

		if (FVector::DistSquared(Center, Enemy->GetActorLocation()) > FMath::Square(Radius))
		{
			continue;
		}

		Targets.Add(Enemy);
	}

	if (bShouldDrawDebug)
	{
		DrawAreaDamageDebug(Center, Radius, Targets);
	}

	if (Targets.Num() == 0)
	{
		return;
	}

	// 统一结算：包成 TargetData 交给基类 DoDamage，对所有目标应用同一个伤害 GE（GetDamageEffect 可选）
	FGameplayAbilityTargetData_ActorArray* ActorArray = new FGameplayAbilityTargetData_ActorArray();
	for (AActor* Target : Targets)
	{
		ActorArray->TargetActorArray.Add(Target);
	}

	FGameplayEventData EventData;
	EventData.Instigator = Char;
	EventData.TargetData.Add(ActorArray);

	// 保留伤害窗口标识，交给 DoDamage 选择对应的伤害段
	if (!WindowId.IsNone())
	{
		FDamageWindowData* WindowData = new FDamageWindowData();
		WindowData->WindowId = WindowId;
		EventData.TargetData.Add(WindowData);
	}

	DoDamage(EventData);
}

void UExtraGameplayAbility::DrawAreaDamageDebug(const FVector& Center, float Radius, const TArray<AActor*>& Targets)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	Radius = FMath::Max(Radius, 1.f);
	const float LifeTime = 4.f;
	const FColor RangeColor = Targets.Num() > 0 ? FColor::Green : FColor::Red;

	// 地面脚印圈：与实际判定同半径，俯视/平视即可目测波及范围
	AExtraCharacter* Char = Cast<AExtraCharacter>(GetAvatarActorFromActorInfo());
	FVector GroundCenter = Center;
	if (Char && Char->GetCapsuleComponent())
	{
		GroundCenter.Z -= Char->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() - 2.f;
	}

	//绘制地面圆
	constexpr int32 Segments = 32;
	FVector Prev = GroundCenter + FVector(Radius, 0.f, 0.f);
	for (int32 i = 1; i <= Segments; ++i)
	{
		const float Angle = 2.f * PI * static_cast<float>(i) / static_cast<float>(Segments);
		const FVector Curr = GroundCenter + FVector(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius, 0.f);
		DrawDebugLine(World, Prev, Curr, RangeColor, false, LifeTime);
		Prev = Curr;
	}

	// 判定球体
	DrawDebugSphere(World, Center, Radius, 16, RangeColor, false, LifeTime);

	// 命中目标：连线 + 打点
	for (const AActor* Target : Targets)
	{
		if (!Target)
		{
			continue;
		}
		const FVector TargetLoc = Target->GetActorLocation();
		DrawDebugLine(World, Center + FVector(0.f, 0.f, 20.f), TargetLoc + FVector(0.f, 0.f, 20.f), FColor::Orange, false, LifeTime);
		DrawDebugSphere(World, TargetLoc, 25.f, 8, FColor::Orange, false, LifeTime);
	}

	if (GEngine)
	{
		const FString Msg = FString::Printf(TEXT("[AreaDamage] Radius=%.0f cm | EnemiesInRange=%d"), Radius, Targets.Num());
		GEngine->AddOnScreenDebugMessage(-1, LifeTime, RangeColor, Msg);
	}
}

FGameplayTag UExtraGameplayAbility::GetMovementCancelTag() const
{
	return UUExtraAbilitySystemStatic::GetAbilityCancelTag();
}

void UExtraGameplayAbility::OnMovementCancelNotifyReceived(FGameplayEventData Payload)
{
	// 事件由 AN_CancelWindow 在区间内、且已检测到移动输入时发送，到达即打断。
	OnMovementCancelTriggered();

	K2_CancelAbility();
}


AExtraPlayerCharacter* UExtraGameplayAbility::GetOwningAvatarCharacter()
{
	return Cast<AExtraPlayerCharacter>(GetAvatarActorFromActorInfo());
}