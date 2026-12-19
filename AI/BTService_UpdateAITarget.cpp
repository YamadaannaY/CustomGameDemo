#include "BTService_UpdateAITarget.h"
#include "AIController.h"
#include "BehaviorTree/BehaviorTreeComponent.h"
#include "BehaviorTree/BlackboardComponent.h"
#include "BehaviorTree/BlackboardData.h"
#include "Engine/World.h"
#include "ExtractGameCharacter/AI/ExtraAIController.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "GameFramework/PlayerController.h"

namespace
{
	const FName DefaultTargetKey(TEXT("TargetActor"));
}

UBTService_UpdateAITarget::UBTService_UpdateAITarget()
{
	NodeName = TEXT("Update AI Target");
	INIT_SERVICE_NODE_NOTIFY_FLAGS();

	Interval = 0.2f;
	RandomDeviation = 0.f;
	bCallTickOnSearchStart = true;

	TargetActorKey.AddObjectFilter(this, GET_MEMBER_NAME_CHECKED(UBTService_UpdateAITarget, TargetActorKey), AActor::StaticClass());
	TargetActorKey.SelectedKeyName = DefaultTargetKey;
}

void UBTService_UpdateAITarget::InitializeFromAsset(UBehaviorTree& Asset)
{
	Super::InitializeFromAsset(Asset);

	if (const UBlackboardData* BlackboardAsset = GetBlackboardAsset())
	{
		TargetActorKey.ResolveSelectedKey(*BlackboardAsset);
	}
}

void UBTService_UpdateAITarget::TickNode(UBehaviorTreeComponent& OwnerComp, uint8* NodeMemory, float DeltaSeconds)
{
	Super::TickNode(OwnerComp, NodeMemory, DeltaSeconds);

	UBlackboardComponent* BlackboardComp = OwnerComp.GetBlackboardComponent();
	const AExtraAIController* AIController = Cast<AExtraAIController>(OwnerComp.GetAIOwner());
	const AExtraCharacter* SelfCharacter = AIController ? Cast<AExtraCharacter>(AIController->GetPawn()) : nullptr;
	UWorld* World = OwnerComp.GetWorld();
	const FName KeyName = TargetActorKey.SelectedKeyName.IsNone() ? DefaultTargetKey : TargetActorKey.SelectedKeyName;
	if (!BlackboardComp || !AIController || !SelfCharacter || !World)
	{
		return;
	}

	if (!SelfCharacter->HasAuthority())
	{
		return;
	}

	if (!AIController->IsPerceptionEnabled())
	{
		BlackboardComp->SetValueAsObject(KeyName, nullptr);
		return;
	}

	AActor* CurrentTarget = Cast<AActor>(BlackboardComp->GetValueAsObject(KeyName));
	if (const AExtraCharacter* CurrentCharacter = Cast<AExtraCharacter>(CurrentTarget))
	{
		const bool bStillValid = IsValid(CurrentCharacter)
			&& !CurrentCharacter->IsDead()
			&& FVector::Dist2D(SelfCharacter->GetActorLocation(), CurrentCharacter->GetActorLocation()) <= DetectRange;
		if (bStillValid)
		{
			return;
		}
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

		const float DistanceSquared = FVector::DistSquared2D(SelfCharacter->GetActorLocation(), Candidate->GetActorLocation());
		if (DistanceSquared <= BestDistanceSquared)
		{
			BestDistanceSquared = DistanceSquared;
			BestTarget = Candidate;
		}
	}

	BlackboardComp->SetValueAsObject(KeyName, BestTarget);
}
