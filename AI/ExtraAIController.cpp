#include "ExtraAIController.h"
#include "Abilities/GameplayAbility.h"
#include "Engine/World.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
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

	if (AExtraCharacter* Character = Cast<AExtraCharacter>(InPawn))
	{
		Character->ServerSideInit();
	}

	Target.Reset();
	MoveGoal.Reset();
	LastTargetRefreshTime = -1000.f;
	LastPathRequestTime = -1000.f;
	LastAttackPressTime = -1000.f;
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
	const AExtraCharacter* Character = GetControlledCharacter();
	return Character ? Cast<UExtraAbilitySystemComponent>(Character->GetAbilitySystemComponent()) : nullptr;
}

bool AExtraAIController::IsControlledCharacterDead() const
{
	const AExtraCharacter* Character = GetControlledCharacter();
	return !Character || Character->IsDead();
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

		const FGameplayTagContainer& Tags = Spec.Ability->GetAssetTags();
		if (Tags.HasTagExact(HitReactTag) || Tags.HasTagExact(KnockDownTag))
		{
			return true;
		}
	}

	return false;
}

void AExtraAIController::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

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
	if (Distance2D > DetectRange)
	{
		Target.Reset();
		StopChase();
		return;
	}

	if (Distance2D <= AttackRange)
	{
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
		const AExtraCharacter* Character = Cast<AExtraCharacter>(CurrentTarget);
		if (IsValid(CurrentTarget) && Character && !Character->IsDead())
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
	if (bAlreadyChasingTarget || Now - LastPathRequestTime < RepathInterval)
	{
		return;
	}

	LastPathRequestTime = Now;
	MoveGoal = TargetActor;
	MoveToActor(TargetActor, AttackRange * 0.8f);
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
