#include "AN_MeshHide.h"
#include "Components/SkeletalMeshComponent.h"

void UAN_MeshHide::Notify(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference)
{
	Super::Notify(MeshComp, Animation, EventReference);

	if (!MeshComp)
	{
		return;
	}

	MeshComp->SetVisibility(false);
}

FString UAN_MeshHide::GetNotifyName_Implementation() const
{
	return TEXT("MeshHide");
}
