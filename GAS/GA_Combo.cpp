#include "GA_Combo.h"
#include "GameplayTagsManager.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "Abilities/Tasks/AbilityTask_PlayMontageAndWait.h"
#include "Abilities/Tasks/AbilityTask_WaitGameplayEvent.h"
#include "Abilities/Tasks/AbilityTask_WaitInputPress.h"
#include "Animation/AnimMontage.h"
#include "ExtractGameCharacter/ExtraPlayerCharacter.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"

UGA_Combo::UGA_Combo() : ComboMontage(nullptr)
{
	//为了在GA内不重复触发GA，且在空中时不激活地面 Combo
	FGameplayTagContainer AssetTags;
	AssetTags.AddTag(UUExtraAbilitySystemStatic::GetBasicAttackAbilityTag());
	SetAssetTags(AssetTags);
	BlockAbilitiesWithTag.AddTag(UUExtraAbilitySystemStatic::GetBasicAttackAbilityTag());
	ActivationBlockedTags.AddTag(UUExtraAbilitySystemStatic::GetAirborneTag());
	
	// 霸体期间（SkillGA 表现段）不可激活；后摇段放开后，激活时取消 SkillGA 打断其后摇。
	CancelAbilitiesWithTag.AddTag(UUExtraAbilitySystemStatic::GetSkill01Tag());
	CancelAbilitiesWithTag.AddTag(UUExtraAbilitySystemStatic::GetHeavyAttackAbilityTag());
	
	// 启用移动打断（基类机制）
	bEnableMovementCancel = true;

	// 启用后摇可打断窗口（基类机制）：AN_CancelWindow 进窗后视为本 GA 已取消，
	// 任何 GA 激活或移动输入都能打断；出窗恢复封锁
	bEnableCancelWindow = true;

	// 启用通用武器碰撞伤害（基类机制）：服务端监听命中事件并按 Section 应用 GE
	bEnableWeaponDamage = true;

	// 启用锁定目标转向（MR）：攻击朝向锁定目标释放
	bRotateToLockTarget = true;
	
	bRotateToInputWhenNoTarget = true ; 

	InputTag = UUExtraAbilitySystemStatic::GetLightAttackInputTag();
}

void UGA_Combo::ActivateAbility(const FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* ActorInfo,
                                const FGameplayAbilityActivationInfo ActivationInfo, const FGameplayEventData* TriggerEventData)
{
	if (! K2_CommitAbility())
	{
		K2_EndAbility();
		return ;
	}

	// 重置跨激活状态（InstancedPerActor 实例复用，避免残留到下一次激活）
	NextComboName = NAME_None;

	if (HasAuthorityOrPredictionKey(ActorInfo,&ActivationInfo))
	{
		UAbilityTask_PlayMontageAndWait* PlayComboMontageTask=UAbilityTask_PlayMontageAndWait::CreatePlayMontageAndWaitProxy(this,NAME_None,ComboMontage,1.f,GetComboStartSectionName());
		PlayComboMontageTask->OnBlendOut.AddDynamic(this,&ThisClass::K2_EndAbility);
		PlayComboMontageTask->OnCancelled.AddDynamic(this,&ThisClass::K2_EndAbility);
		PlayComboMontageTask->OnCompleted.AddDynamic(this,&ThisClass::K2_EndAbility);
		PlayComboMontageTask->OnInterrupted.AddDynamic(this,&ThisClass::K2_EndAbility);
		PlayComboMontageTask->ReadyForActivation();

		//接收Notify的EventTag
		UAbilityTask_WaitGameplayEvent* WaitComboChangeEventTask=UAbilityTask_WaitGameplayEvent::WaitGameplayEvent(this,GetComboChangedEventTag(),nullptr,false,false);
		WaitComboChangeEventTask->EventReceived.AddDynamic(this,&ThisClass::ComboChangedEventReceived);
		WaitComboChangeEventTask->ReadyForActivation();

		//派生类可在此追加注册 Montage 额外事件监听（形态一重击：末段累计 / 重击切入帧判定）
		SetupComboMontageListeners();
	}

	//处理第一次输入
	SetupWaitComboInputPress();
}

FGameplayTag UGA_Combo::GetComboChangedEventTag()
{
	return UUExtraAbilitySystemStatic::GetComboChangedEventTag();
}

FGameplayTag UGA_Combo::GetComboChangedEventEndTag()
{
	return UUExtraAbilitySystemStatic::GetComboChangedEventEndTag();
}

FName UGA_Combo::GetComboStartSectionName()
{
	// 基类：从蒙太奇首段起播
	return NAME_None;
}

FName UGA_Combo::GetLastComboSectionName() const
{
	return ComboMontage && ComboMontage->GetNumSections() > 0
		? ComboMontage->GetSectionName(ComboMontage->GetNumSections() - 1)
		: NAME_None;
}

void UGA_Combo::HandleInputPress(float TimeWaited)
{
	SetupWaitComboInputPress();
	TryCommitCombo();
}

void UGA_Combo::SetupWaitComboInputPress()
{
	// 监听本 GA 自己的输入按下事件：这份输入经 ASC 的输入复制通道同步（见
	// UExtraAbilitySystemComponent::ProcessAbilityInput），两端都会触发，各端各自推进本端 Montage
	UAbilityTask_WaitInputPress* WaitComboInputTag = UAbilityTask_WaitInputPress::WaitInputPress(this);
	WaitComboInputTag->OnPress.AddDynamic(this, &ThisClass::HandleInputPress);
	WaitComboInputTag->ReadyForActivation();
}

void UGA_Combo::TryCommitCombo()
{
	if (NextComboName==NAME_None) return;

	UAnimInstance* OwnerAnimInst=GetOwnerAnimInstance();
	if (!OwnerAnimInst) return;

	//设置当前Montage Section的NextSection
	const FName SectionToJump = NextComboName;
	OwnerAnimInst->Montage_SetNextSection(OwnerAnimInst->Montage_GetCurrentSection(ComboMontage),SectionToJump,ComboMontage);
	OwnerAnimInst->Montage_JumpToSection(SectionToJump, ComboMontage);

	NextComboName=NAME_None;

	// 模拟端不执行 GA，AI 的段跳要单独广播；玩家仍由输入复制在各端各自推进
	if (AExtraPlayerCharacter* PlayerChar = GetOwningAvatarCharacter())
	{
		if (PlayerChar->HasAuthority() && !PlayerChar->IsPlayerControlled())
		{
			PlayerChar->Multicast_JumpComboSection(ComboMontage, SectionToJump);
		}
	}
}

FName UGA_Combo::GetCurrentComboSectionName() const
{
	if (UAnimInstance* OwnerAnimInst = GetOwnerAnimInstance())
	{
		return OwnerAnimInst->Montage_GetCurrentSection(ComboMontage);
	}
	return NAME_None;
}

UAnimMontage* UGA_Combo::GetEnergyGainMontage() const
{
	return ComboMontage;
}

FName UGA_Combo::GetEnergyGainSection() const
{
	return GetCurrentComboSectionName();
}

void UGA_Combo::ComboChangedEventReceived(FGameplayEventData InPayLoad)
{
	const FGameplayTag EventTag=InPayLoad.EventTag;

	if (EventTag==GetComboChangedEventEndTag())
	{
		//此时到Section末尾，需要重置NextComboName
		NextComboName=NAME_None;
		return;
	}

	TArray<FName> TagNames;
	UGameplayTagsManager::Get().SplitGameplayTagFName(EventTag, TagNames);
	NextComboName=TagNames.Last();

	// 仅通知派生类已进入下一段：父类默认手动等下次输入推进；按住自动续段由派生类覆写实现
	OnComboSectionChanged();
}

void UGA_Combo::OnComboSectionChanged()
{
	// 父类默认手动节奏：进入下一段后不自动推进，等下一次攻击输入触发 TryCommitCombo
}

void UGA_Combo::SetupComboMontageListeners()
{
	// 基类纯连段不注册额外监听；派生类（UGA_ComboHeavy）在此覆写注册末段累计 / 重击切入帧判定
}