#include "ExtraAIController.h"
#include "Abilities/GameplayAbility.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BrainComponent.h"
#include "Engine/World.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "ExtractGameCharacter/ExtraPlayerCharacter.h"
#include "ExtractGameCharacter/GAS/ExtraAbilitySystemComponent.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "GameFramework/PlayerController.h"
#include "Navigation/PathFollowingComponent.h"

AExtraAIController::AExtraAIController()
{
	PrimaryActorTick.bCanEverTick = true;
	AttackInputTag = UUExtraAbilitySystemStatic::GetLightAttackInputTag();
}

void AExtraAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);

	if (AExtraCharacter* AICharacter = Cast<AExtraCharacter>(InPawn))
	{
		AICharacter->ServerSideInit();
	}

	Target.Reset();
	MoveGoal.Reset();
	LastTargetRefreshTime = -1000.f;
	LastPathRequestTime = -1000.f;
	LastAttackPressTime = -1000.f;

	if (BehaviorTreeAsset && HasAuthority())
	{
		RunBehaviorTree(BehaviorTreeAsset);
		SyncPerceptionToBlackboard();
	}
	else if (HasAuthority() && !bUseLegacyControllerLogic)
	{
		UE_LOG(LogTemp, Warning, TEXT("[ExtraAIController] 未配置 BehaviorTreeAsset 且旧 C++ 逻辑已关闭，AI 不会行动"));
	}
}

void AExtraAIController::OnUnPossess()
{
	StopChase();
	Target.Reset();
	bPerceptionEnabled = true;

	Super::OnUnPossess();
}

AExtraCharacter* AExtraAIController::GetControlledCharacter() const
{
	return Cast<AExtraCharacter>(GetPawn());
}

UExtraAbilitySystemComponent* AExtraAIController::GetControlledASC() const
{
	const AExtraCharacter* AICharacter = GetControlledCharacter();
	return AICharacter ? Cast<UExtraAbilitySystemComponent>(AICharacter->GetAbilitySystemComponent()) : nullptr;
}

bool AExtraAIController::IsControlledCharacterDead() const
{
	const AExtraCharacter* AICharacter = GetControlledCharacter();
	return !AICharacter || AICharacter->IsDead();
}

bool AExtraAIController::IsReactionActive() const
{
	const UExtraAbilitySystemComponent* ASC = GetControlledASC();
	if (!ASC)
	{
		return false;
	}

	const FGameplayTag HitReactTag = UUExtraAbilitySystemStatic::GetHitReactEventTag();
	const FGameplayTag KnockDownTag = UUExtraAbilitySystemStatic::GetKnockDownEventTag();

	for (const FGameplayAbilitySpec& Spec : ASC->GetActivatableAbilities())
	{
		if (!Spec.IsActive() || !Spec.Ability)
		{
			continue;
		}

		const FGameplayTagContainer& _Tags = Spec.Ability->GetAssetTags();
		if (_Tags.HasTagExact(HitReactTag) || _Tags.HasTagExact(KnockDownTag))
		{
			return true;
		}
	}

	return false;
}

bool AExtraAIController::IsBasicAttackActive() const
{
	const UExtraAbilitySystemComponent* ASC = GetControlledASC();
	if (!ASC)
	{
		return false;
	}

	const FGameplayTag BasicAttackTag = UUExtraAbilitySystemStatic::GetBasicAttackAbilityTag();
	for (const FGameplayAbilitySpec& Spec : ASC->GetActivatableAbilities())
	{
		if (Spec.IsActive() && Spec.Ability && Spec.Ability->GetAssetTags().HasTagExact(BasicAttackTag))
		{
			return true;
		}
	}

	return false;
}

void AExtraAIController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// 行为树接管后只同步寻路状态给 ABP，不再运行旧的 C++ 决策逻辑
	const UBrainComponent* Brain = GetBrainComponent();
	const bool bTreeRunning = Brain && Brain->IsRunning();
	if (bTreeRunning)
	{
		SetMoveInputActive(GetMoveStatus() == EPathFollowingStatus::Moving);
	}

	if (!bUseLegacyControllerLogic || bTreeRunning)
	{
		return;
	}

	if (!HasAuthority() || !bPerceptionEnabled || IsControlledCharacterDead() || IsReactionActive())
	{
		StopChase();
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	const float Now = World->GetTimeSeconds();
	RefreshTarget(Now);

	AActor* const TargetActor = Target.Get();
	if (!TargetActor || !GetControlledCharacter())
	{
		StopChase();
		return;
	}

	const float Distance2D = FVector::Dist2D(GetPawn()->GetActorLocation(), TargetActor->GetActorLocation());
	const bool bAttackActive = IsBasicAttackActive();
	if (!bAttackActive && Distance2D > DetectRange)
	{
		Target.Reset();
		StopChase();
		return;
	}

	if (bAttackActive || Distance2D <= AttackRange)
	{
		// 连招一旦开始就停留在原地直到 GA 结束：追击会写入移动状态，
		// 触发 AN_CancelWindow 的移动打断，把后续连段取消掉
		StopChase();
		FaceTarget(TargetActor);
		UpdateAttack(Now);
		return;
	}

	UpdateChase(TargetActor, Now);
}

void AExtraAIController::RefreshTarget(float Now)
{
	if (AActor* const CurrentTarget = Target.Get())
	{
		const AExtraCharacter* AICharacter = Cast<AExtraCharacter>(CurrentTarget);
		if (IsValid(CurrentTarget) && AICharacter && !AICharacter->IsDead())
		{
			return;
		}
		Target.Reset();
	}

	if (Now - LastTargetRefreshTime < TargetRefreshInterval)
	{
		return;
	}
	LastTargetRefreshTime = Now;
	Target = FindTarget();
}

AActor* AExtraAIController::FindTarget() const
{
	const AExtraCharacter* Self = GetControlledCharacter();
	UWorld* World = GetWorld();
	if (!Self || !World)
	{
		return nullptr;
	}

	float BestDistanceSquared = FMath::Square(DetectRange);
	AActor* BestTarget = nullptr;

	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		const APlayerController* PlayerController = It->Get();
		AExtraCharacter* Candidate = PlayerController ? Cast<AExtraCharacter>(PlayerController->GetPawn()) : nullptr;
		if (!Candidate || Candidate->IsDead())
		{
			continue;
		}

		const float DistanceSquared = FVector::DistSquared2D(Self->GetActorLocation(), Candidate->GetActorLocation());
		if (DistanceSquared <= BestDistanceSquared)
		{
			BestDistanceSquared = DistanceSquared;
			BestTarget = Candidate;
		}
	}

	return BestTarget;
}

void AExtraAIController::UpdateChase(AActor* TargetActor, float Now)
{
	const bool bAlreadyChasingTarget = MoveGoal.Get() == TargetActor && GetMoveStatus() == EPathFollowingStatus::Moving;
	if (!bAlreadyChasingTarget && Now - LastPathRequestTime >= RepathInterval)
	{
		LastPathRequestTime = Now;
		MoveGoal = TargetActor;
		MoveToActor(TargetActor, AttackRange * 0.8f);
	}

	// 寻路移动不经过玩家输入通道，需手动写入“移动中”状态，ABP 才会进入移动状态机
	SetMoveInputActive(GetMoveStatus() == EPathFollowingStatus::Moving);
}

void AExtraAIController::SetMoveInputActive(bool bActive)
{
	if (AExtraPlayerCharacter* PlayerChar = Cast<AExtraPlayerCharacter>(GetPawn()))
	{
		PlayerChar->SetAIControllerMoveInput(bActive);
	}
}

void AExtraAIController::UpdateAttack(float Now)
{
	if (Now - LastAttackPressTime < AttackPressInterval)
	{
		return;
	}

	LastAttackPressTime = Now;
	PressAttackInput();
}

void AExtraAIController::FaceTarget(const AActor* TargetActor)
{
	APawn* ControlledPawn = GetPawn();
	if (!ControlledPawn || !TargetActor)
	{
		return;
	}

	FVector Direction = TargetActor->GetActorLocation() - ControlledPawn->GetActorLocation();
	Direction.Z = 0.f;
	if (Direction.IsNearlyZero())
	{
		return;
	}

	ControlledPawn->SetActorRotation(FRotator(0.f, Direction.Rotation().Yaw, 0.f));
}

void AExtraAIController::PressAttackInput()
{
	if (UExtraAbilitySystemComponent* ASC = GetControlledASC())
	{
		ASC->AbilityInputTagPressed(AttackInputTag);
		ASC->ProcessAbilityInput();
	}
}

void AExtraAIController::StopChase()
{
	if (MoveGoal.IsValid() || GetMoveStatus() != EPathFollowingStatus::Idle)
	{
		StopMovement();
	}
	MoveGoal.Reset();
	SetMoveInputActive(false);
}

void AExtraAIController::SetPerceptionEnabled(bool bEnabled)
{
	if (!HasAuthority() || bPerceptionEnabled == bEnabled)
	{
		return;
	}

	bPerceptionEnabled = bEnabled;
	Target.Reset();
	StopChase();
	SyncPerceptionToBlackboard();

	if (!bEnabled)
	{
		if (UExtraAbilitySystemComponent* ASC = GetControlledASC())
		{
			FGameplayTagContainer CancelTags;
			CancelTags.AddTag(UUExtraAbilitySystemStatic::GetBasicAttackAbilityTag());
			ASC->CancelAbilities(&CancelTags);
		}
	}
}

void AExtraAIController::SyncPerceptionToBlackboard()
{
	if (UBlackboardComponent* BlackboardComp = GetBlackboardComponent())
	{
		BlackboardComp->SetValueAsBool(PerceptionEnabledBlackboardKey, bPerceptionEnabled);
	}
}
