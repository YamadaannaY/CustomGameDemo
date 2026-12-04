#include "AN_SprintTurnEndCheck.h"
#include "ExtractGameCharacter/ExtraPlayerCharacter.h"

void UAN_SprintTurnEndCheck::Notify(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference)
{
	Super::Notify(MeshComp, Animation, EventReference);

	if (!MeshComp)
	{
		return;
	}

	if (AExtraPlayerCharacter* PlayerChar = Cast<AExtraPlayerCharacter>(MeshComp->GetOwner()))
	{
		PlayerChar->OnSprintTurnEndFrame();
	}
}

FString UAN_SprintTurnEndCheck::GetNotifyName_Implementation() const
{
	return TEXT("SprintTurnEndCheck");
}
