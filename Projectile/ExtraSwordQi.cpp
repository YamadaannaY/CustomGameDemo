#include "ExtraSwordQi.h"

#include "Components/BoxComponent.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "NiagaraComponent.h"

AExtraSwordQi::AExtraSwordQi()
{
	// 判定盒：X 沿飞行方向（薄），Y 是剑气的横向宽度——尺寸在蓝图子类里按特效宽度调
	CollisionBox = CreateDefaultSubobject<UBoxComponent>(TEXT("SwordQiCollision"));
	CollisionBox->SetBoxExtent(FVector(25.f, 90.f, 30.f));

	// 关掉速度跟随：开着的话它每帧按 velocity 重设 actor 旋转，会把 InitProjectile 设好的 Roll 倾斜冲掉；
	UProjectileMovementComponent* Movement = CreateProjectileMovement(CollisionBox, /*bRotationFollowsVelocity=*/false);

	// 穿透：命中敌人只结算，撞到静态几何才停
	HitMode = EProjectileHitMode::PassThrough;
	SetupProjectileCollision(CollisionBox, Movement);

	SlashNiagaraEffect = CreateDefaultSubobject<UNiagaraComponent>(TEXT("Slash Niagara Effect"));
	SlashNiagaraEffect->SetupAttachment(CollisionBox);
}
