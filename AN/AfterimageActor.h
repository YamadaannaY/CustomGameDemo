#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AfterimageActor.generated.h"

class UPoseableMeshComponent;
class USkeletalMeshComponent;
class UMaterialInterface;

/**
 * 单个残影：把源 Mesh 当前帧的骨骼姿势拷进 UPoseableMeshComponent 后定住，不随角色继续运动。
 * 存在时长到点后自销毁（SetLifeSpan）。由 UANS_Afterimage 生成，仅本端表现，不复制。
 */
UCLASS()
class EXTRACTGAMECHARACTER_API AAfterimageActor : public AActor
{
	GENERATED_BODY()

public:
	AAfterimageActor();

	// 生成后立即调用：拷贝源 Mesh 的网格/姿势/可见挂载武器，并按 Lifetime 设置存在时长
	void InitAfterimage(USkeletalMeshComponent* SourceMesh, UMaterialInterface* OverrideMaterial, float Lifetime, bool bIncludeAttachedMesh);

private:
	void CopyAttachedStaticMeshes(USkeletalMeshComponent* SourceMesh, UMaterialInterface* OverrideMaterial);

	UPROPERTY(VisibleAnywhere, Category = "Afterimage")
	TObjectPtr<UPoseableMeshComponent> GhostMesh;
};