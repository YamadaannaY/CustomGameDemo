#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "AN_MeshHide.generated.h"

/**
 * 在 Montage 的指定帧把 Mesh 直接隐藏（无渐隐）。
 *
 * 用法：放在 DeathMontage 尾段，Mesh从该帧起不可见；复活时由
 * AExtraCharacter::ApplyDeadState 恢复 Mesh 可见。
 */
UCLASS(meta = (DisplayName = "Mesh Hide"))
class UAN_MeshHide : public UAnimNotify
{
	GENERATED_BODY()

public:
	virtual void Notify(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference) override;

	virtual FString GetNotifyName_Implementation() const override;
};
