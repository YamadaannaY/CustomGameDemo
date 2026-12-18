#include "AfterimageActor.h"

#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"

AAfterimageActor::AAfterimageActor()
{
	PrimaryActorTick.bCanEverTick = false;

	GhostMesh = CreateDefaultSubobject<UPoseableMeshComponent>(TEXT("GhostMesh"));
	SetRootComponent(GhostMesh);

	// 姿势只在生成时拷贝一次，之后不再 tick；拷贝后手动 RefreshBoneTransforms 刷新渲染数据
	GhostMesh->PrimaryComponentTick.bCanEverTick = false;
	GhostMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	GhostMesh->SetGenerateOverlapEvents(false);
	GhostMesh->SetCastShadow(false);
	GhostMesh->SetReceivesDecals(false);
	GhostMesh->SetCanEverAffectNavigation(false);
}

void AAfterimageActor::InitAfterimage(USkeletalMeshComponent* SourceMesh, UMaterialInterface* OverrideMaterial, float Lifetime, bool bIncludeAttachedMesh)
{
	USkeletalMesh* SourceAsset = SourceMesh ? SourceMesh->GetSkeletalMeshAsset() : nullptr;
	if (!SourceMesh || !GhostMesh || !SourceAsset)
	{
		Destroy();
		return;
	}

	GhostMesh->SetSkinnedAssetAndUpdate(SourceAsset);

	// 材质：配置了 GhostMaterial 则全部槽统一覆盖；否则复制源 Mesh 当前材质（原样分身）
	const int32 NumMaterials = GhostMesh->GetNumMaterials();
	for (int32 Slot = 0; Slot < NumMaterials; ++Slot)
	{
		UMaterialInterface* Material = OverrideMaterial ? OverrideMaterial : SourceMesh->GetMaterial(Slot);
		if (Material)
		{
			GhostMesh->SetMaterial(Slot, Material);
		}
	}

	// 拷贝当前帧骨骼姿势并立即刷新：填组件空间变换、Socket、子组件变换，保证首帧就显示定住的姿势
	GhostMesh->CopyPoseFromSkeletalComponent(SourceMesh);
	GhostMesh->RefreshBoneTransforms();

	if (bIncludeAttachedMesh)
	{
		CopyAttachedStaticMeshes(SourceMesh, OverrideMaterial);
	}

	SetLifeSpan(FMath::Max(Lifetime, 0.01f));
}

void AAfterimageActor::CopyAttachedStaticMeshes(USkeletalMeshComponent* SourceMesh, UMaterialInterface* OverrideMaterial)
{
	TArray<USceneComponent*> Childs;
	SourceMesh->GetChildrenComponents(/*bIncludeAllDescendants=*/false, Childs);

	for (USceneComponent* Child : Childs)
	{
		UStaticMeshComponent* SourceWeapon = Cast<UStaticMeshComponent>(Child);
		if (!SourceWeapon || !SourceWeapon->IsVisible() || !SourceWeapon->GetStaticMesh())
		{
			continue;
		}

		UStaticMeshComponent* GhostWeapon = NewObject<UStaticMeshComponent>(this);
		GhostWeapon->SetStaticMesh(SourceWeapon->GetStaticMesh());
		GhostWeapon->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		GhostWeapon->SetGenerateOverlapEvents(false);
		GhostWeapon->SetCastShadow(false);
		GhostWeapon->RegisterComponent();

		// 挂到残影 Mesh 的同名 Socket（残影姿势已定住，Socket 位置即生成当帧的位置），相对变换照搬
		GhostWeapon->AttachToComponent(GhostMesh, FAttachmentTransformRules::KeepRelativeTransform, SourceWeapon->GetAttachSocketName());
		GhostWeapon->SetRelativeTransform(SourceWeapon->GetRelativeTransform());

		const int32 NumMaterials = GhostWeapon->GetNumMaterials();
		for (int32 Slot = 0; Slot < NumMaterials; ++Slot)
		{
			UMaterialInterface* Material = OverrideMaterial ? OverrideMaterial : SourceWeapon->GetMaterial(Slot);
			if (Material)
			{
				GhostWeapon->SetMaterial(Slot, Material);
			}
		}
	}
}