#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimNotifies/AnimNotify.h"
#include "AN_MeshHide.generated.h"

/**
 * 在 Montage 的指定帧把 Mesh 直接隐藏（无渐隐）。
 *
 * 死亡用法：放在 DeathMontage 尾段，尸体从该帧起不可见；复活时由
 * AExtraCharacter::ApplyDeadState 恢复 Mesh 可见。
 *
 * 注意：若死亡 Montage 关闭了 Auto Blend Out 并停在最后一帧，Notify 帧要放在
 * 结尾前一点（约一帧），避免恰好落在段尾偏移之外而不触发。
 */
UCLASS(meta = (DisplayName = "Mesh Hide"))
class UAN_MeshHide : public UAnimNotify
{
	GENERATED_BODY()

public:
	virtual void Notify(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference) override;

	virtual FString GetNotifyName_Implementation() const override;
};
