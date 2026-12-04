#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "AN_SprintTurnEndCheck.generated.h"

/**
 * 冲刺转身 Montage 的切换帧
 * 到达该帧时若无移动输入，则由角色切到左Walk停步
 */
UCLASS()
class UAN_SprintTurnEndCheck : public UAnimNotify
{
	GENERATED_BODY()

public:
	virtual void Notify(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference) override;

	virtual FString GetNotifyName_Implementation() const override;
};
