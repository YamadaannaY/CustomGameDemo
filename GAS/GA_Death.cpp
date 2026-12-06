// Copyright Yu. All Rights Reserved.

#include "GA_Death.h"
#include "AbilitySystemComponent.h"
#include "Abilities/Tasks/AbilityTask_PlayMontageAndWait.h"
#include "Animation/AnimMontage.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"

UGA_Death::UGA_Death()
{
	FGameplayTagContainer AssetTags;
	AssetTags.AddTag(UUExtraAbilitySystemStatic::GetDeathEventTag());
	SetAssetTags(AssetTags);
	
	FAbilityTriggerData TriggerData;
	TriggerData.TriggerTag = UUExtraAbilitySystemStatic::GetDeathEventTag();
	TriggerData.TriggerSource = EGameplayAbilityTriggerSource::GameplayEvent;
	AbilityTriggers.Add(TriggerData);

	// 死亡瞬间打断正在进行的主动能力
	CancelAbilitiesWithTag.AddTag(UUExtraAbilitySystemStatic::GetAbilityTag());

	// 死亡必须能穿透激活阶段的全部封锁：
	// 基类默认把 State.Uninterruptible 加进所有GA的 ActivationBlockedTags
	ActivationBlockedTags.Reset();

	bRetriggerInstancedAbility = false;
}

void UGA_Death::OnReactActivated(const FGameplayEventData* TriggerEventData)
{
	AExtraCharacter* Char = Cast<AExtraCharacter>(GetAvatarActorFromActorInfo());
	if (!Char)
	{
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return;
	}

	if (!CommitAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo))
	{
		EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
		return;
	}

	// 服务端权威：死亡状态（bIsDead 复制到各端驱动输入/碰撞/State.Dead）与复活计时
	if (K2_HasAuthority())
	{
		Char->SetDead(true);

		if (bAutoRespawn)
		{
			if (UWorld* World = GetWorld())
			{
				World->GetTimerManager().SetTimer(
					RespawnTimerHandle, this, &UGA_Death::OnRespawnTimer, FMath::Max(RespawnTime, 0.f), false);
			}
		}
	}
	
	PlayDeathMontage();
}

void UGA_Death::PlayDeathMontage()
{
	if (!DeathMontage)
	{
		UE_LOG(LogTemp, Warning, TEXT("[Death] 未配置死亡 Montage，检查 BP_GA_Death 的 Death|Montage"));
		return;
	}

	// bStopWhenAbilityEnds = true：GA 结束时由任务停播（TaskOwnerEnded -> OnDestroy(true)
	// -> StopPlayingMontage -> ASC->CurrentMontageStop）。不要再在 EndAbility 里手动 EndTask，
	// 那会走 OnDestroy(false)、跳过停播，并把任务标成 Finished 让后面的 TaskOwnerEnded 空转。
	UAbilityTask_PlayMontageAndWait* Task = UAbilityTask_PlayMontageAndWait::CreatePlayMontageAndWaitProxy(
		this, NAME_None, DeathMontage);
	Task->ReadyForActivation();
}

void UGA_Death::OnRespawnTimer()
{
	RespawnIfDead();
	K2_EndAbility();
}

void UGA_Death::RespawnIfDead()
{
	if (!K2_HasAuthority())
	{
		return;
	}

	AExtraCharacter* Char = Cast<AExtraCharacter>(GetAvatarActorFromActorInfo());
	if (!Char || !Char->IsDead())
	{
		return;
	}

	FVector Location;
	FRotator Rotation;
	Char->ResolveRespawnTransform(Location, Rotation);
	Char->RespawnReset(Location, Rotation);
}

void UGA_Death::EndAbility(const FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* ActorInfo,
	const FGameplayAbilityActivationInfo ActivationInfo, bool bReplicateEndAbility, bool bWasCancelled)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(RespawnTimerHandle);
	}

	// 兜底：GA 被外部取消导致复活计时没跑到时立即复活，避免角色永久卡在死亡态。
	RespawnIfDead();

	Super::EndAbility(Handle, ActorInfo, ActivationInfo, bReplicateEndAbility, bWasCancelled);
}
