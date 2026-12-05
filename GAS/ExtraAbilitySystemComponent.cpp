#include "ExtraAbilitySystemComponent.h"
#include "ExtraGameplayAbility.h"
#include "Abilities/GameplayAbility.h"
#include "Animation/AnimMontage.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "ExtractGameCharacter/WeaponSystem/ExtraGameAttributeSet.h"
#include "Engine/Engine.h"
#include "GameplayEffect.h"
#include "GameplayEffectTypes.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "TimerManager.h"

namespace
{
	// Skill_02 充能调试的固定屏幕 Key（同 Key 覆盖上一条，不刷屏）
	constexpr uint64 Skill02ChargeDebugKey = 0x5A120001;
	constexpr uint64 Skill02RecoverDebugKey = 0x5A120002;

	// 信息留存时长：靠这个时长常驻，而不是每帧重画
	constexpr float Skill02DebugDuration = 600.f;

	// 未回满时的刷新间隔（只在有层正在回充时运行，回满即停）
	constexpr float Skill02DebugRefreshInterval = 0.1f;

	// GAS 输入事件（InputPressed / InputReleased）按 (Handle, PredictionKey) 复合键查表，
	// 这里的 key 必须与 WaitInputPress / WaitInputRelease 绑定时用的一致，即
	// GA 实例的 CurrentActivationInfo对应的Key
	// 引擎原生的 AbilityLocalInputPressed 就是这么取的。
	FPredictionKey GetAbilityInputEventPredictionKey(const FGameplayAbilitySpec& Spec)
	{
		const TArray<UGameplayAbility*> Instances = Spec.GetAbilityInstances();
		return Instances.IsEmpty()
			? Spec.Ability->GetCurrentActivationInfo().GetActivationPredictionKey()
			: Instances.Last()->GetCurrentActivationInfoRef().GetActivationPredictionKey();
	}
}

void UExtraAbilitySystemComponent::CurrentMontageStop(float OverrideBlendOutTime)
{
	if (const UAnimMontage* MontageToStop = LocalAnimMontageInfo.AnimMontage)
	{
		if (OverrideBlendOutTime == 0.f && MontageToStop->BlendModeOut == EMontageBlendMode::Inertialization)
		{
			OverrideBlendOutTime = MontageToStop->GetDefaultBlendOutTime();
		}
	}

	Super::CurrentMontageStop(OverrideBlendOutTime);
}

void UExtraAbilitySystemComponent::AbilityInputTagPressed(const FGameplayTag& InputTag)
{
	if (!InputTag.IsValid())
	{
		return;
	}

	// 先广播：让「已激活」的 GA 有机会接管这次输入。此时本次输入对应的GA还没有开始激，不会收到触发自己的那一下输入委托。
	OnAbilityInputTagPressed.Broadcast(InputTag);

	// 客户端：把输入同步给服务端，服务端的 GA 实例也收到同一输入
	// （与 WaitInputPress 里 ServerSetReplicatedEvent 的作用相同）；服务端 / 单机自己即权威，不重复回发
	if (!IsOwnerActorAuthoritative())
	{
		ServerNotifyInputTagPressed(InputTag);
	}

	for (const FGameplayAbilitySpec& Spec : ActivatableAbilities.Items)
	{
		if (Spec.Ability && Spec.GetDynamicSpecSourceTags().HasTagExact(InputTag))
		{
			InputPressedSpecHandles.AddUnique(Spec.Handle);
			InputHeldSpecHandles.AddUnique(Spec.Handle);
		}
	}
}

void UExtraAbilitySystemComponent::ServerNotifyInputTagPressed_Implementation(const FGameplayTag& InputTag)
{
	OnAbilityInputTagPressed.Broadcast(InputTag);
}

void UExtraAbilitySystemComponent::AbilityInputTagReleased(const FGameplayTag& InputTag)
{
	if (!InputTag.IsValid())
	{
		return;
	}

	for (const FGameplayAbilitySpec& Spec : ActivatableAbilities.Items)
	{
		if (Spec.Ability && Spec.GetDynamicSpecSourceTags().HasTagExact(InputTag))
		{
			InputReleasedSpecHandles.AddUnique(Spec.Handle);
			InputHeldSpecHandles.Remove(Spec.Handle);
		}
	}
}

void UExtraAbilitySystemComponent::ProcessAbilityInput()
{
	// 先处理松开：按住类能力可能因此结束
	for (const FGameplayAbilitySpecHandle& Handle : InputReleasedSpecHandles)
	{
		if (FGameplayAbilitySpec* Spec = FindAbilitySpecFromHandle(Handle))
		{
			if (Spec->Ability)
			{
				Spec->InputPressed = false;

				if (Spec->IsActive())
				{
					AbilitySpecInputReleased(*Spec);

					// 上面那个只把输入 pipe 给 GA 的 InputReleased 虚函数、不广播 GAS 的输入事件；
					// 而 WaitInputRelease 监听的正是那个事件，这里补一次广播
					InvokeReplicatedEvent(EAbilityGenericReplicatedEvent::InputReleased, Spec->Handle,
						GetAbilityInputEventPredictionKey(*Spec));
				}
			}
		}
	}
	InputReleasedSpecHandles.Reset();

	for (const FGameplayAbilitySpecHandle& Handle : InputPressedSpecHandles)
	{
		FGameplayAbilitySpec* Spec = FindAbilitySpecFromHandle(Handle);
		if (!Spec || !Spec->Ability)
		{
			continue;
		}

		Spec->InputPressed = true;

		if (Spec->IsActive())
		{
			// 已激活：把这次输入喂给它
			AbilitySpecInputPressed(*Spec);

			if (!InvokeReplicatedEvent(EAbilityGenericReplicatedEvent::InputPressed, Spec->Handle,
				GetAbilityInputEventPredictionKey(*Spec)))
			{
				// 没有监听者 = key 与 WaitInputPress 绑定时用的不一致（诊断用，定位后可删）
				UE_LOG(LogTemp, Warning,
					TEXT("[InputChannel] InputPressed 没有监听者，PredictionKey 可能不匹配：%s"),
					*GetNameSafe(Spec->Ability));
			}
		}
		else
		{
			// 未激活：尝试激活。LocalPredicted 下会连带 ServerTryActivateAbility 让服务端也激活
			TryActivateAbility(Handle);
		}
	}
	InputPressedSpecHandles.Reset();
}

void UExtraAbilitySystemComponent::ApplyAbilityInputTag(FGameplayAbilitySpec& Spec)
{
	const UExtraGameplayAbility* AbilityCDO = Cast<UExtraGameplayAbility>(Spec.Ability);
	if (!AbilityCDO || !AbilityCDO->GetInputTag().IsValid())
	{
		return;
	}

	Spec.GetDynamicSpecSourceTags().AddTag(AbilityCDO->GetInputTag());
}

void UExtraAbilitySystemComponent::BeginPlay()
{
	Super::BeginPlay();

	SetupSkill02ChargeDebug();
}

void UExtraAbilitySystemComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (Skill02ChargeTagEventHandle.IsValid())
	{
		RegisterGameplayTagEvent
		(UUExtraAbilitySystemStatic::GetSkill02CooldownTag(), EGameplayTagEventType::AnyCountChange)
			.Remove(Skill02ChargeTagEventHandle);
		Skill02ChargeTagEventHandle.Reset();
	}

	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(Skill02ChargeRefreshTimer);
	}

	Super::EndPlay(EndPlayReason);
}

void UExtraAbilitySystemComponent::SetupSkill02ChargeDebug()
{
	if (!bShowSkill02ChargeDebug)
	{
		return;
	}
	
	const APawn* OwnerPawn = Cast<APawn>(GetOwner());
	if (!OwnerPawn || !OwnerPawn->IsLocallyControlled())
	{
		return;
	}
	
	// 注册即回调一次，顺带完成初始显示
	Skill02ChargeTagEventHandle = RegisterAndCallGameplayTagEvent(
		UUExtraAbilitySystemStatic::GetSkill02CooldownTag(),
		FOnGameplayEffectTagCountChanged::FDelegate::CreateUObject(this, &UExtraAbilitySystemComponent::OnSkill02ChargeTagChanged),
		EGameplayTagEventType::AnyCountChange);
}

void UExtraAbilitySystemComponent::OpenJuheReadyWindow(float Seconds)
{
	SetLooseGameplayTagCount(UUExtraAbilitySystemStatic::GetJuheReadyStateTag(), 1);

	UWorld* World = GetWorld();
	if (!World || Seconds <= 0.f)
	{
		return;
	}

	// 同一 handle 再次 SetTimer 即刷新计时；到期未被居合消费就自动清 tag
	World->GetTimerManager().SetTimer(JuheReadyWindowTimer, this,
		&UExtraAbilitySystemComponent::ClearJuheReadyWindow, Seconds, false);
}

void UExtraAbilitySystemComponent::CloseJuheReadyWindow()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(JuheReadyWindowTimer);
	}

	SetLooseGameplayTagCount(UUExtraAbilitySystemStatic::GetJuheReadyStateTag(), 0);
}

void UExtraAbilitySystemComponent::Server_OpenJuheReadyWindow_Implementation(float Seconds)
{
	OpenJuheReadyWindow(Seconds);
}

void UExtraAbilitySystemComponent::ClearJuheReadyWindow()
{
	SetLooseGameplayTagCount(UUExtraAbilitySystemStatic::GetJuheReadyStateTag(), 0);
}

void UExtraAbilitySystemComponent::OnSkill02ChargeTagChanged(FGameplayTag Tag, int32 NewCount)
{
	RefreshSkill02ChargeDebug();

	// 有层正在回充 → 保持刷新（倒计时递减）；回满 → 停掉，最后一条靠 600s 时长留存。
	// 注意 Cooldown GE 存在期间它的 granted tag 计数恒为 1，所以 1→2 层这种计数不变的
	// 变化只能靠这个计时器兜住。
	if (NewCount > 0)
	{
		if (GetWorld() && !GetWorld()->GetTimerManager().IsTimerActive(Skill02ChargeRefreshTimer))
		{
			GetWorld()->GetTimerManager().SetTimer(Skill02ChargeRefreshTimer, this,
				&UExtraAbilitySystemComponent::RefreshSkill02ChargeDebug, Skill02DebugRefreshInterval, true);
		}
	}
	else if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(Skill02ChargeRefreshTimer);
	}
}

void UExtraAbilitySystemComponent::RefreshSkill02ChargeDebug()
{
	if (!GEngine)
	{
		return;
	}

	const int32 MaxCharges = 2;
	const FGameplayTagContainer CooldownTags(UUExtraAbilitySystemStatic::GetSkill02CooldownTag());
	const FGameplayEffectQuery CooldownQuery = FGameplayEffectQuery::MakeQuery_MatchAnyOwningTags(CooldownTags);

	// Cooldown GE 的 stack 数 = 已消耗、正在回充的层数
	int32 UsedCharges = 0;
	for (const FActiveGameplayEffectHandle& CooldownHandle : GetActiveEffects(CooldownQuery))
	{
		if (const FActiveGameplayEffect* ActiveCooldown = GetActiveGameplayEffect(CooldownHandle))
		{
			UsedCharges = FMath::Max(UsedCharges, ActiveCooldown->Spec.GetStackCount());
		}
	}
	const int32 Charges = FMath::Clamp(MaxCharges - UsedCharges, 0, MaxCharges);

	GEngine->AddOnScreenDebugMessage(Skill02ChargeDebugKey, Skill02DebugDuration, FColor::Cyan,
		FString::Printf(TEXT("E技能充能：%d/%d"), Charges, MaxCharges));

	if (Charges >= MaxCharges)
	{
		GEngine->RemoveOnScreenDebugMessage(Skill02RecoverDebugKey);
		return;
	}

	float RecoverRemaining = 0.f;
	for (const float Remaining : GetActiveEffectsTimeRemaining(CooldownQuery))
	{
		RecoverRemaining = FMath::Max(RecoverRemaining, Remaining);
	}

	// 测试期 Cooldown GE 的 Duration 填的是极大值（等价于「先不回充」），
	// 那种情况不显示无意义的大数；改回 7s 后这里会自动显示真实倒计时
	const FString RecoverText = RecoverRemaining > 3600.f
		? TEXT("回充已停用（∞）")
		: FString::Printf(TEXT("下次回充：%.1fs"), RecoverRemaining);

	GEngine->AddOnScreenDebugMessage(Skill02RecoverDebugKey, Skill02DebugDuration, FColor::Yellow, RecoverText);
}

void UExtraAbilitySystemComponent::ServerSideInit()
{
	InitializeBaseAttribute();
	ApplyInitialEffects();
	GiveInitialAbilities();
}

void UExtraAbilitySystemComponent::RemoveInnateAbilities()
{
	for (const FGameplayAbilitySpecHandle& Handle : InnateAbilityHandles)
	{
		if (Handle.IsValid())
		{
			ClearAbility(Handle);
		}
	}
	InnateAbilityHandles.Empty();

	for (const FActiveGameplayEffectHandle& Handle : InnateEffectHandles)
	{
		if (Handle.IsValid())
		{
			RemoveActiveGameplayEffect(Handle);
		}
	}
	InnateEffectHandles.Empty();
}

void UExtraAbilitySystemComponent::ClearCancelWindowHolder(const FGameplayAbilitySpecHandle& InHandle)
{
	if (CancellingGASpecHandle == InHandle)
	{
		CancellingGASpecHandle = FGameplayAbilitySpecHandle();
	}
}

void UExtraAbilitySystemComponent::InitializeBaseAttribute()
{
	UExtraGameAttributeSet* AttrSet = NewObject<UExtraGameAttributeSet>(GetOwner());
	if (AttrSet)
	{
		AddAttributeSetSubobject<UExtraGameAttributeSet>(AttrSet);
		InitializeAttributeFromDataTable(AttrSet);
	}
}

void UExtraAbilitySystemComponent::InitializeAttributeFromDataTable(UExtraGameAttributeSet* AttrSet)
{
	if (!AttributeDataTable || !AttrSet)
	{
		return;
	}

	const FExtraCharacterAttributeRow* BestRow = nullptr;

	const UClass* OwnerClass = GetOwner()->GetClass();

	for (const FName& RowName : AttributeDataTable->GetRowNames())
	{
		const FExtraCharacterAttributeRow* Row = AttributeDataTable->FindRow<FExtraCharacterAttributeRow>(RowName, TEXT("AttributeInit"));
		if (!Row || !Row->CharacterClass)
		{
			continue;
		}
		
		const UClass* Cur = OwnerClass;
		if(Cur && Cur != Row->CharacterClass)
		{
			continue;
		}
		
		if(Cur == Row->CharacterClass)
		{
			BestRow = Row;	
		}
	}

	if (!BestRow)
	{
		return;
	}

	AttrSet->SetHealth(BestRow->Health);
	AttrSet->SetMaxHealth(BestRow->MaxHealth);
	AttrSet->SetAttackPower(BestRow->AttackPower);
	AttrSet->SetStamina(BestRow->Stamina);
	AttrSet->SetMaxStamina(BestRow->MaxStamina);
	AttrSet->SetShield(BestRow->Shield);
	AttrSet->SetEnergyMaxValue(BestRow->EnergyMaxValue);
	AttrSet->SetEnergyValue(BestRow->EnergyValue);
}

void UExtraAbilitySystemComponent::ApplyInitialEffects()
{
	FGameplayEffectContextHandle ContextHandle = MakeEffectContext();
	ContextHandle.AddSourceObject(this);

	for (const TSubclassOf<UGameplayEffect>& EffectClass : InitEffects)
	{
		if (!EffectClass)
		{
			continue;
		}
		FGameplayEffectSpecHandle SpecHandle = MakeOutgoingSpec(EffectClass, 1, ContextHandle);
		if (SpecHandle.IsValid())
		{
			FActiveGameplayEffectHandle ActiveHandle = ApplyGameplayEffectSpecToSelf(*SpecHandle.Data.Get());
			if (ActiveHandle.IsValid())
			{
				InnateEffectHandles.Add(ActiveHandle);
			}
		}
	}
}

void UExtraAbilitySystemComponent::GiveInitialAbilities()
{
	//初始能力
	for (const TSubclassOf<UExtraGameplayAbility>& AbilityClass : InnateAbilities)
	{
		if (!AbilityClass)
		{
			continue;
		}
		FGameplayAbilitySpec Spec(AbilityClass, 1, INDEX_NONE, this);
		ApplyAbilityInputTag(Spec);
		FGameplayAbilitySpecHandle Handle = GiveAbility(Spec);
		InnateAbilityHandles.Add(Handle);
	}

	// 被动能力
	for (const TSubclassOf<UGameplayAbility>& AbilityClass : PassiveAbilities)
	{
		if (!AbilityClass)
		{
			continue;
		}
		FGameplayAbilitySpec Spec(AbilityClass, 1, INDEX_NONE, this);
		InnateAbilityHandles.Add(GiveAbility(Spec));
	}
}
