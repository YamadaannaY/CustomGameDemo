#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "ANS_Afterimage.generated.h"

class UMaterialInterface;
class USkeletalMeshComponent;

/**
 * 残影 Notify State：在区间内按配置间隔生成与角色当前姿势一致的静态残影。
 *
 * NotifyBegin → 立即生成第一个残影
 * NotifyTick  → 累计时间，每达到 SpawnInterval 生成一个
 * NotifyEnd   → 清掉该 Mesh 的计时状态（已生成的残影各自按 GhostLifetime 到点销毁）
 *
 * 只在有渲染的一端生成（DS 跳过）；计时按 Mesh 分桶（NotifyState 是共享实例）。
 * GhostMaterial 留空时复制角色当前材质（看起来是原样分身）；配置半透明/发光材质得到传统残影。
 */
UCLASS(meta = (DisplayName = "Afterimage"))
class EXTRACTGAMECHARACTER_API UANS_Afterimage : public UAnimNotifyState
{
	GENERATED_BODY()

public:
	// 单个残影的存在时长（秒）
	UPROPERTY(EditAnywhere, Category = "Afterimage", meta = (ClampMin = "0.01", Units = "s"))
	float GhostLifetime = 0.3f;

	// 残影生成间隔（秒）；0 = 只在区间开始时生成一个
	UPROPERTY(EditAnywhere, Category = "Afterimage", meta = (ClampMin = "0.0", Units = "s"))
	float SpawnInterval = 0.05f;

	// 残影材质：覆盖残影全部材质槽；留空 = 复制角色当前材质
	UPROPERTY(EditAnywhere, Category = "Afterimage")
	TObjectPtr<UMaterialInterface> GhostMaterial;

	// 是否连带复制挂在角色 Mesh 上的可见 StaticMesh（武器）
	UPROPERTY(EditAnywhere, Category = "Afterimage")
	bool bIncludeAttachedMesh = true;

	virtual void NotifyBegin(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, float TotalDuration, const FAnimNotifyEventReference& EventReference) override;
	virtual void NotifyTick(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, float FrameDeltaTime, const FAnimNotifyEventReference& EventReference) override;
	virtual void NotifyEnd(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference) override;
	virtual FString GetNotifyName_Implementation() const override;

private:
	struct FMeshState
	{
		float Elapsed = 0.f;
	};

	void SpawnGhost(USkeletalMeshComponent* MeshComp) const;
	void PruneStaleStates();

	// 按 Mesh 分桶：UAnimNotifyState 是共享实例，同一动画被多个 Mesh 播放时不能共用一份计时
	TMap<TWeakObjectPtr<USkeletalMeshComponent>, FMeshState> ActiveStates;
};