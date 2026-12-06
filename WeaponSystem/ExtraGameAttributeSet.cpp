// Copyright Yu. All Rights Reserved.

#include "ExtraGameAttributeSet.h"
#include "ExtractGameCharacter/AI/ExtraAICharacter.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "ExtractGameCharacter/GAS/ExtraGameplayTypes.h"
#include "GameplayEffect.h"
#include "GameplayEffectTypes.h"
#include "GameplayEffectExtension.h"
#include "Net/UnrealNetwork.h"

UExtraGameAttributeSet::UExtraGameAttributeSet()
{
	// 默认值（可被 GE 覆盖）
	Health = 100.f;
	MaxHealth = 100.f;
	AttackPower = 10.f;
	Stamina = 100.f;
	MaxStamina = 100.f;
	Shield = 0.f;
	EnergyValue = 0.f;
	EnergyMaxValue = 300.f;
}

void UExtraGameAttributeSet::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet, Health, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet, MaxHealth, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet, AttackPower, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet, Stamina, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet, MaxStamina, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet, Shield, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet, EnergyMaxValue, COND_None, REPNOTIFY_Always);
	DOREPLIFETIME_CONDITION_NOTIFY(UExtraGameAttributeSet,EnergyValue,COND_None,REPNOTIFY_Always);
}

void UExtraGameAttributeSet::PreAttributeChange(const FGameplayAttribute& Attribute, float& NewValue)
{
	Super::PreAttributeChange(Attribute, NewValue);
	
	if (bProcessingShieldAbsorption)
	{
		if (Attribute == GetHealthAttribute())
		{
			NewValue = FMath::Clamp(NewValue, 0.f, GetMaxHealth());
		}
		if (Attribute == GetShieldAttribute())
		{
			NewValue = FMath::Max(NewValue, 0.f);
		}
		return;
	}

	if (Attribute == GetHealthAttribute())
	{
		const float OldHealth = GetHealth();
		const float CurrentShield = GetShield();

		if (NewValue < OldHealth && CurrentShield > 0.f)
		{
			const float DamageTaken = OldHealth - NewValue;
			const float Absorbed = FMath::Min(DamageTaken, CurrentShield);
			// 活跃 GE 对 Shield 的 Modifier = CurrentValue - BaseValue
			// SetShield() 会设 BaseValue=入参，导致 CurrentValue=BaseValue+GEModifier（叠加而非减少）
			// 正确做法：直接扣减 BaseValue
			const float ActiveGEModifier = CurrentShield - Shield.GetBaseValue();
			const float NewBaseValue = Shield.GetBaseValue() - Absorbed;

			Shield.SetBaseValue(NewBaseValue);
			Shield.SetCurrentValue(FMath::Max(0.f, NewBaseValue + ActiveGEModifier));

			NewValue = OldHealth - (DamageTaken - Absorbed);
		}

		NewValue = FMath::Clamp(NewValue, 0.f, GetMaxHealth());
	}

	if (Attribute == GetEnergyValueAttribute())
	{
		NewValue = FMath::Clamp(NewValue, 0.f, GetEnergyMaxValue());
	}
}

void UExtraGameAttributeSet::PreAttributeBaseChange(const FGameplayAttribute& Attribute, float& NewValue) const
{
	Super::PreAttributeBaseChange(Attribute, NewValue);

	// 能量的一切写入（GA 累计 / 重击清零）都走 SetNumericAttributeBase，封顶必须在此兜住
	if (Attribute == GetEnergyValueAttribute())
	{
		NewValue = FMath::Clamp(NewValue, 0.f, GetEnergyMaxValue());
	}
}

void UExtraGameAttributeSet::PostGameplayEffectExecute(const FGameplayEffectModCallbackData& Data)
{
	Super::PostGameplayEffectExecute(Data);

	// GE 执行后再次 Clamp
	if (Data.EvaluatedData.Attribute == GetHealthAttribute())
	{
		UAbilitySystemComponent* ASC = GetOwningAbilitySystemComponent();
		AActor* Victim = Data.Target.GetOwnerActor();

		// PreAttributeChange 已按护盾吸收与上限 clamp，这里 GetHealth() 即本次结算后的值
		const bool bLethal = GetHealth() <= 0.f;
		const bool bAIWillRefill = [ASC]()
		{
			const AExtraAICharacter* AIChar = ASC ? Cast<AExtraAICharacter>(ASC->GetOwnerActor()) : nullptr;
			return AIChar && AIChar->bRefillHealthOnZero;
		}();

		// 致死且不会回满：不播受击/倒地，交给死亡 GA。
		// 已死亡目标再次受击（Health 已是 0）同样被 bLethal 拦住，不会反复触发倒地动画
		if (Data.EvaluatedData.Magnitude < 0.f && !(bLethal && !bAIWillRefill))
		{
			HandleHitReaction(Data);
		}

		SetHealth(FMath::Clamp(GetHealth(), 0.f, GetMaxHealth()));

		if (GetHealth() == 0.f)
		{
			if (bAIWillRefill)
			{
				// AI 不死开关：训练/调试用，保留原行为
				SetHealth(GetMaxHealth());
			}
			else if (ASC && IsValid(Victim) && Victim->HasAuthority()
				&& !ASC->HasMatchingGameplayTag(UUExtraAbilitySystemStatic::GetDeadStateTag()))
			{
				// 服务端属性结算后发送死亡事件；State.Dead 已存在说明已死，避免重复触发
				UUExtraAbilitySystemStatic::SendDeathEvent(
					Victim, Data.EffectSpec.GetEffectContext().GetInstigator());
			}
		}
	}
	else if (Data.EvaluatedData.Attribute == GetStaminaAttribute())
	{
		SetStamina(FMath::Clamp(GetStamina(), 0.f, GetMaxStamina()));
	}
	else if (Data.EvaluatedData.Attribute == GetEnergyValueAttribute())
	{
		SetEnergyValue(FMath::Clamp(GetEnergyValue(), 0.f, GetEnergyMaxValue()));
	}
}

void UExtraGameAttributeSet::HandleHitReaction(const FGameplayEffectModCallbackData& Data) const
{
	AActor* Victim = Data.Target.GetOwnerActor();
	if (!IsValid(Victim))
	{
		return;
	}

	const FGameplayEffectSpec& Spec = Data.EffectSpec;
	AActor* Instigator = Spec.GetEffectContext().GetInstigator();

	// 多段伤害只在需要表现的段发事件：后续段显式写 0 抑制；未写参数（环境伤害等）按默认触发
	const float Trigger = Spec.GetSetByCallerMagnitude(
		UUExtraAbilitySystemStatic::GetHitReactionTriggerTag(), false, 1.f);
	if (Trigger <= 0.f)
	{
		return;
	}

	//0受击 1击倒
	const float Level = Spec.GetSetByCallerMagnitude(
		UUExtraAbilitySystemStatic::GetHitReactionLevelTag(), false, 0.f);
	if (Level < 1.f)
	{
		UUExtraAbilitySystemStatic::SendHitReactEvent(Victim, Instigator);
		return;
	}

	// 击飞向量在 GE 里是攻击者本地空间（X 前 / Y 右 / Z 上），这里转成世界空间交给倒地 GA
	const FVector LocalKnockback(
		Spec.GetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionKnockbackXTag(), false, 0.f),
		Spec.GetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionKnockbackYTag(), false, 0.f),
		Spec.GetSetByCallerMagnitude(UUExtraAbilitySystemStatic::GetHitReactionKnockbackZTag(), false, 0.f));

	FPushTargetData PushData;
	PushData.PushVelocity = (Instigator && !LocalKnockback.IsNearlyZero())
		? FRotator(0.f, Instigator->GetActorRotation().Yaw, 0.f).RotateVector(LocalKnockback)
		: LocalKnockback;
	PushData.bOverrideXY = Spec.GetSetByCallerMagnitude(
		UUExtraAbilitySystemStatic::GetHitReactionOverrideXYTag(), false, 0.f) > 0.5f;
	PushData.bOverrideZ = Spec.GetSetByCallerMagnitude(
		UUExtraAbilitySystemStatic::GetHitReactionOverrideZTag(), false, 1.f) > 0.5f;

	UUExtraAbilitySystemStatic::SendKnockDownEvent(Victim, Instigator, PushData);
}

void UExtraGameAttributeSet::OnRep_Health(const FGameplayAttributeData& OldHealth)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, Health, OldHealth);
}

void UExtraGameAttributeSet::OnRep_MaxHealth(const FGameplayAttributeData& OldMaxHealth)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, MaxHealth, OldMaxHealth);
}

void UExtraGameAttributeSet::OnRep_AttackPower(const FGameplayAttributeData& OldAttackPower)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, AttackPower, OldAttackPower);
}

void UExtraGameAttributeSet::OnRep_Stamina(const FGameplayAttributeData& OldStamina)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, Stamina, OldStamina);
}

void UExtraGameAttributeSet::OnRep_MaxStamina(const FGameplayAttributeData& OldMaxStamina)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, MaxStamina, OldMaxStamina);
}

void UExtraGameAttributeSet::OnRep_Shield(const FGameplayAttributeData& OldShield)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, Shield, OldShield);
}

void UExtraGameAttributeSet::OnRep_EnergyMaxValue(const FGameplayAttributeData& OldEnergyMaxValue)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, EnergyMaxValue, OldEnergyMaxValue);
}

void UExtraGameAttributeSet::OnRep_EnergyValue(const FGameplayAttributeData& OldEnergyValue)
{
	GAMEPLAYATTRIBUTE_REPNOTIFY(UExtraGameAttributeSet, EnergyValue, OldEnergyValue);
}
