#include "ExtraArrow.h"

#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "Net/UnrealNetwork.h"

AExtraArrow::AExtraArrow()
{
	// 碰撞球负责「飞行 + 命中」：投射物按它做扫描，撞停时由基类回调收尾
	USphereComponent* Sphere = CreateDefaultSubobject<USphereComponent>(TEXT("ArrowCollision"));
	Sphere->InitSphereRadius(10.f);

	UProjectileMovementComponent* Movement = CreateProjectileMovement(Sphere, /*bRotationFollowsVelocity=*/true);

	// 箭矢命中即停、随即销毁
	HitMode = EProjectileHitMode::BlockStop;
	
	// 配置碰撞通道，绑定碰撞回调
	SetupProjectileCollision(Sphere, Movement);

	// 箭身纯视觉，不参与碰撞（避免 StaticMesh 复杂碰撞干扰命中判定）
	ArrowMeshComponent = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ArrowMesh"));
	ArrowMeshComponent->SetupAttachment(Sphere);
	ArrowMeshComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void AExtraArrow::SetArrowMesh(UStaticMesh* InMesh)
{
	if (!InMesh)
	{
		return;
	}

	ArrowMesh = InMesh;
	ApplyArrowMesh();
}

void AExtraArrow::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AExtraArrow, ArrowMesh);
}

void AExtraArrow::OnRep_ArrowMesh()
{
	ApplyArrowMesh();
}

void AExtraArrow::ApplyArrowMesh()
{
	if (ArrowMeshComponent && ArrowMesh)
	{
		ArrowMeshComponent->SetStaticMesh(ArrowMesh);
	}
}
