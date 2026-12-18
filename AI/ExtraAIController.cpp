#include "ExtraAIController.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BrainComponent.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "ExtractGameCharacter/ExtraPlayerCharacter.h"
#include "ExtractGameCharacter/GAS/ExtraAbilitySystemComponent.h"
#include "ExtractGameCharacter/UExtraAbilitySystemStatic.h"
#include "Navigation/PathFollowingComponent.h"

AExtraAIController::AExtraAIController()
{
	PrimaryActorTick.bCanEverTick = true;
}

void AExtraAIController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);

	if (AExtraCharacter* AICharacter = Cast<AExtraCharacter>(InPawn))
	{
		AICharacter->ServerSideInit();
	}

	if (!HasAuthority())
	{
		return;
	}

	if (BehaviorTreeAsset)
	{
		RunBehaviorTree(BehaviorTreeAsset);
		SyncPerceptionToBlackboard();
	}
	else
	{
		UE_LOG(LogTemp, Warning, TEXT("[ExtraAIController] 未配置 BehaviorTreeAsset，AI 不会行动"));
	}
}

void AExtraAIController::OnUnPossess()
{
	SetMoveInputActive(false);
	bPerceptionEnabled = true;

	Super::OnUnPossess();
}

void AExtraAIController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (!HasAuthority())
	{
		return;
	}

	// 行为树 MoveTo 不经过玩家输入通道，这里把寻路状态写给 ABP 驱动移动状态机
	const UBrainComponent* Brain = GetBrainComponent();
	const bool bTreeMoving = Brain && Brain->IsRunning() && bPerceptionEnabled
		&& GetMoveStatus() == EPathFollowingStatus::Moving;
	SetMoveInputActive(bTreeMoving);
}

void AExtraAIController::SetPerceptionEnabled(bool bEnabled)
{
	if (!HasAuthority() || bPerceptionEnabled == bEnabled)
	{
		return;
	}

	bPerceptionEnabled = bEnabled;
	SyncPerceptionToBlackboard();

	if (!bEnabled)
	{
		StopMovement();
		SetMoveInputActive(false);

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

void AExtraAIController::SetMoveInputActive(bool bActive)
{
	if (AExtraPlayerCharacter* PlayerChar = Cast<AExtraPlayerCharacter>(GetPawn()))
	{
		PlayerChar->SetAIControllerMoveInput(bActive);
	}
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
