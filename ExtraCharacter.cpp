#include "ExtraCharacter.h"
#include "ExtractGameCharacter.h"
#include "ExtraGameMovementComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/WidgetComponent.h"
#include "Components/CapsuleComponent.h"
#include "WeaponSystem/ExtraGameWeaponComponent.h"
#include "WeaponSystem/ExtraGameAttributeSet.h"
#include "GAS/ExtraAbilitySystemComponent.h"
#include "UExtraAbilitySystemStatic.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetMathLibrary.h"
#include "Net/UnrealNetwork.h"
#include "UI/OverHeadStatsGauge.h"


AExtraCharacter::AExtraCharacter(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer.SetDefaultSubobjectClass<UExtraGameMovementComponent>(ACharacter::CharacterMovementComponentName))
{
	PrimaryActorTick.bCanEverTick = true;
	GetMesh()->SetCollisionEnabled(ECollisionEnabled::Type::NoCollision);

	// DS 专用：ACharacter 构造函数把 Mesh 设成 AlwaysTickPose，该模式下（无渲染 → bRecentlyRendered 恒为 false）
	// 只 tick 动画图、不刷新骨骼姿势。结果是服务端 AN 事件照常触发，但 GetSocketLocation 取到的是冻住的姿势
	// ——武器轨迹扫描会一直扫在错误位置（表现为零命中，socket 只随根位移平移）。
	// AlwaysTickPoseAndRefreshBones 让服务端每帧刷新骨骼变换，命中判定才拿得到真实Socket位置。
	GetMesh()->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;

	// 允许被武器轨迹扫描（SweepMultiByChannel ECC_GameTraceChannel1）命中；
	// 玩家自身由扫描代码 AddIgnoredActor(Owner) 免疫，队友命中需后续按 Team 过滤。
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_GameTraceChannel1, ECR_Block);

	// 相机臂专用通道不遮挡：紧贴敌人时臂若被胶囊挡住，臂长会被压到命中点、相机怼到角色身前
	// （下砸等前置视角镜头尤其明显）。墙地仍照常挡——该通道默认响应为 Block。
	// 玩家与 AI 都继承本类，改这一处即可覆盖全部角色。
	GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_SpringArm, ECR_Ignore);

	// ── GAS ──
	AbilitySystemComponent = CreateDefaultSubobject<UExtraAbilitySystemComponent>(TEXT("ASC"));

	// ── 武器组件 ──
	WeaponComponent = CreateDefaultSubobject<UExtraGameWeaponComponent>(TEXT("WeaponComponent"));

	// ── 头顶血条 ──
	OverHeadWidgetComponent = CreateDefaultSubobject<UWidgetComponent>(TEXT("OverHeadWidget"));
	OverHeadWidgetComponent->SetupAttachment(GetMesh());
	OverHeadWidgetComponent->SetWidgetSpace(EWidgetSpace::World);
	OverHeadWidgetComponent->SetDrawAtDesiredSize(false);
	// 世界模式默认单面材质，背对相机时会整个消失
	OverHeadWidgetComponent->SetTwoSided(true);
	// 旋转与父级 Mesh 解绑：否则世界朝向 = Mesh 朝向 × 设定值，角色转身血条跟着转
	OverHeadWidgetComponent->SetUsingAbsoluteRotation(true);
	OverHeadWidgetComponent->SetRelativeLocation(FVector(0.f, 0.f, 190.f));
	OverHeadWidgetComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	OverHeadWidgetComponent->SetHiddenInGame(true);
}

void AExtraCharacter::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	if (!OverHeadWidgetComponent) return;

	// 世界模式下 DrawSize 是世界尺寸(cm)：300x30 就是 3 米宽；它同时是 UMG 画布与渲染分辨率，
	OverHeadWidgetComponent->SetDrawSize(FVector2D(OverHeadGaugeXSize, OverHeadGaugeYSize));
	OverHeadWidgetComponent->SetRelativeScale3D(FVector(OverHeadGaugeWorldScale));
}

UAbilitySystemComponent* AExtraCharacter::GetAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

UAnimInstance* AExtraCharacter::GetOwnerAnimInstance() const
{
	const USkeletalMeshComponent* MeshComp = GetMesh();
	return MeshComp ? MeshComp->GetAnimInstance() : nullptr;
}

void AExtraCharacter::PossessedBy(AController* NewController)
{
	Super::PossessedBy(NewController);
	
	// 服务端给每个角色分配唯一团队 ID，使所有角色互为敌对（任意两个角色 TeamID 都不同）
	if (HasAuthority())
	{
		static uint8 NextTeamID = 0;
		SetGenericTeamId(FGenericTeamId(NextTeamID++));
	}
}

void AExtraCharacter::GetLifetimeReplicatedProps(TArray<class FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	
	DOREPLIFETIME(AExtraCharacter,TeamID);
	DOREPLIFETIME(AExtraCharacter,bIsDead);
}

void AExtraCharacter::SetGenericTeamId(const FGenericTeamId& NewTeamID)
{
	TeamID=NewTeamID;
}

FGenericTeamId AExtraCharacter::GetGenericTeamId() const
{
	return TeamID;
}

void AExtraCharacter::MulticastLaunchCharacter_Implementation(const FVector& LaunchVelocity, bool bOverrideXY, bool bOverrideZ)
{
	// 纯模拟代理不本地推：速度由服务端复制跟随，避免本地预测被纠正
	if (GetLocalRole() == ROLE_SimulatedProxy)
	{
		return;
	}

	LaunchCharacter(LaunchVelocity, bOverrideXY, bOverrideZ);
}

void AExtraCharacter::BeginPlay()
{
	Super::BeginPlay();

	// 记录出生点：StartSpot 缺失（手动 Spawn / 无 PlayerStart）时的复活位置兜底
	if (HasAuthority())
	{
		SpawnLocation = GetActorLocation();
		SpawnRotation = GetActorRotation();
	}
	else if (GetLocalRole() == ROLE_SimulatedProxy && AbilitySystemComponent)
	{
		// AI 没有 PlayerController 的 AcknowledgePossession，模拟端需自行初始化 ASC，
		// 才能通过 RepAnimMontageInfo 收到攻击/受击/倒地蒙太奇
		AbilitySystemComponent->InitAbilityActorInfo(this, this);
	}

	// 把目标跳跃高度换算成起跳初速度：v = sqrt(2 * g * h)
	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		const float Gravity = FMath::Abs(Movement->GetGravityZ());
		Movement->JumpZVelocity = FMath::Sqrt(2.f * Gravity * JumpHeight);
	}

	// 客户端为非本地玩家角色配置头顶血条（本地玩家自己的角色不显示）
	if (GetNetMode() != NM_DedicatedServer && !IsLocallyControlledByPlayer())
	{
		ConfigureOverHeadStatusWidget();
	}
}

void AExtraCharacter::ConfigureOverHeadStatusWidget()
{
	if (!OverHeadWidgetComponent) return ;

	//本地客户端下Character不需要OverheadUI
	if (IsLocallyControlledByPlayer())
	{
		OverHeadWidgetComponent->SetHiddenInGame(true);
		return;
	}
	
	if (OverHeadWidgetClass && OverHeadWidgetComponent->GetWidgetClass() != OverHeadWidgetClass)
	{
		OverHeadWidgetComponent->SetWidgetClass(OverHeadWidgetClass);
	}

	//非LocalPlayer
	UOverHeadStatsGauge* OverHeadStatsGauge=Cast<UOverHeadStatsGauge>(OverHeadWidgetComponent->GetUserWidgetObject());
	if (OverHeadStatsGauge)
	{
		//监听Health/Mana
		OverHeadStatsGauge->ConfigureWithASC(GetAbilitySystemComponent());
		OverHeadWidgetComponent->SetHiddenInGame(false);

		UpdateHeadGaugeVisibility();
		UpdateHeadGaugeRotation();

		//每次配置重置UpdateTime
		GetWorldTimerManager().ClearTimer(HeadStatGaugeVisibilityUpdateTimerHandle);
		GetWorldTimerManager().ClearTimer(HeadStatGaugeRotTimerHandle);
		GetWorldTimerManager().SetTimer(HeadStatGaugeVisibilityUpdateTimerHandle,this,&AExtraCharacter::UpdateHeadGaugeVisibility,HeadStatGaugeVisibilityUpdateGap,true);
		GetWorldTimerManager().SetTimer(HeadStatGaugeRotTimerHandle,this,&AExtraCharacter::UpdateHeadGaugeRotation,HeadStatGaugeRotationUpdateGap,true);
	}
}

void AExtraCharacter::UpdateHeadGaugeVisibility() const
{
	APawn* LocalPlayerPawn=UGameplayStatics::GetPlayerPawn(this,0);

	if(LocalPlayerPawn)
	{
		//当前Character与本地Pawn的距离差值平方
		float DistSquared=FVector::DistSquared(GetActorLocation(),LocalPlayerPawn->GetActorLocation());

		//太远则隐藏；由 Timer 按 HeadStatGaugeVisibilityUpdateGap 周期调用
		OverHeadWidgetComponent->SetHiddenInGame(DistSquared>HeadStatGaugeVisibilityRangeSquared);
	}
}

void AExtraCharacter::UpdateHeadGaugeRotation() const
{
	if (!OverHeadWidgetComponent) return;

	//血条挂在别人身上，本地相机只能现取：缓存到本Actor成员上的话，非本地角色永远拿不到值
	const APlayerCameraManager* CameraManager = UGameplayStatics::GetPlayerCameraManager(this, 0);
	if (!CameraManager) return;

	const FVector GaugeLocation = OverHeadWidgetComponent->GetComponentLocation();
	FRotator LookAtRot = UKismetMathLibrary::FindLookAtRotation(GaugeLocation, CameraManager->GetCameraLocation());

	LookAtRot.Roll = 0.f;

	//组件是绝对旋转这里设的就是世界朝向而非Relative
	OverHeadWidgetComponent->SetWorldRotation(LookAtRot);
}

void AExtraCharacter::SetStatusGaugeEnabled(bool bEnabled)
{
	if (!OverHeadWidgetComponent)
	{
		return;
	}

	if (bEnabled)
	{
		ConfigureOverHeadStatusWidget();
		OverHeadWidgetComponent->SetVisibility(true);
	}
	else
	{
		// 隐藏时停止头顶血条的可见性/朝向轮询，复活启用时由 ConfigureOverHeadStatusWidget 重建
		GetWorldTimerManager().ClearTimer(HeadStatGaugeVisibilityUpdateTimerHandle);
		GetWorldTimerManager().ClearTimer(HeadStatGaugeRotTimerHandle);
		OverHeadWidgetComponent->SetHiddenInGame(true);
		OverHeadWidgetComponent->SetVisibility(false);
	}
}

void AExtraCharacter::ServerSideInit()
{
	if (bGASInitialized)
	{
		UE_LOG(LogTemp, Warning, TEXT("[ExtraCharacter] ServerSideInit: GAS already initialized. Skipping duplicate call."));
		return;
	}

	if (AbilitySystemComponent)
	{
		AbilitySystemComponent->InitAbilityActorInfo(this, this);
		AbilitySystemComponent->ServerSideInit();
	}

	// ASC 初始化完毕后，通知武器组件装备默认武器组
	if (WeaponComponent && ShouldInitDefaultWeaponOnASCInit())
	{
		WeaponComponent->OnASCInitialized();
	}

	bGASInitialized = true;
}

// ── 死亡 / 复活 ──────

void AExtraCharacter::SetDead(bool bDead)
{
	if (!HasAuthority() || bIsDead == bDead)
	{
		return;
	}

	bIsDead = bDead;
	ApplyDeadState(bDead);
}

void AExtraCharacter::OnRep_bIsDead()
{
	ApplyDeadState(bIsDead);
}

void AExtraCharacter::ApplyDeadState(bool bDead)
{
	// Mesh消失由 DeathMontage 里的 AN_MeshHide 在指定帧直接隐藏；
	// 死亡进入时确保可见（清残留），复活时恢复显示
	if (USkeletalMeshComponent* OwnMesh = GetMesh())
	{
		OwnMesh->SetVisibility(true);
	}

	// loose tag 不随 Actor 复制：服务端与各客户端都在这里各自挂/摘
	if (AbilitySystemComponent)
	{
		if (bDead)
		{
			AbilitySystemComponent->AddLooseGameplayTag(UUExtraAbilitySystemStatic::GetDeadStateTag());
		}
		else
		{
			AbilitySystemComponent->RemoveLooseGameplayTag(UUExtraAbilitySystemStatic::GetDeadStateTag());
		}
	}

	if (UCapsuleComponent* Capsule = GetCapsuleComponent())
	{
		if (bDead)
		{
			CachedPawnCollisionResponse = Capsule->GetCollisionResponseToChannel(ECC_Pawn);
			CachedWeaponTraceCollisionResponse = Capsule->GetCollisionResponseToChannel(ECC_GameTraceChannel1);

			// 玩家之间可穿过死亡胶囊体，其也不再被武器扫描命中/锁定
			Capsule->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
			Capsule->SetCollisionResponseToChannel(ECC_GameTraceChannel1, ECR_Ignore);
		}
		else
		{
			Capsule->SetCollisionResponseToChannel(ECC_Pawn, CachedPawnCollisionResponse);
			Capsule->SetCollisionResponseToChannel(ECC_GameTraceChannel1, CachedWeaponTraceCollisionResponse);
		}
	}

	if (bDead)
	{
		if (UCharacterMovementComponent* Movement = GetCharacterMovement())
		{
			Movement->StopMovementImmediately();
		}
	}
	
	if (APlayerController* PC = Cast<APlayerController>(GetController()); PC && PC->IsLocalController())
	{
		if (bDead)
		{
			DisableInput(PC);
		}
		else
		{
			EnableInput(PC);
		}
	}

	// 头顶血条：死亡隐藏，复活恢复
	if (GetNetMode() != NM_DedicatedServer && !IsLocallyControlledByPlayer())
	{
		SetStatusGaugeEnabled(!bDead);
	}

	OnDeathStateChanged(bDead);
}

void AExtraCharacter::ResolveRespawnTransform(FVector& OutLocation, FRotator& OutRotation) const
{
	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (const AActor* StartSpot = PC->StartSpot.Get())
		{
			OutLocation = StartSpot->GetActorLocation();
			OutRotation = StartSpot->GetActorRotation();
			return;
		}
	}
	
	OutLocation = SpawnLocation;
	OutRotation = SpawnRotation;
}

void AExtraCharacter::RespawnReset(const FVector& Location, const FRotator& Rotation)
{
	if (!HasAuthority())
	{
		return;
	}

	if (UCharacterMovementComponent* Movement = GetCharacterMovement())
	{
		Movement->StopMovementImmediately();
		Movement->SetMovementMode(MOVE_Walking);
	}

	SetActorLocationAndRotation(Location, Rotation, false, nullptr, ETeleportType::TeleportPhysics);

	// 战斗属性全重置：生命/耐力回满，护盾/能量清零
	if (AbilitySystemComponent)
	{
		if (const UExtraGameAttributeSet* AttrSet = AbilitySystemComponent->GetSet<UExtraGameAttributeSet>())
		{
			AbilitySystemComponent->SetNumericAttributeBase(
				UExtraGameAttributeSet::GetHealthAttribute(), AttrSet->GetMaxHealth());
			AbilitySystemComponent->SetNumericAttributeBase(
				UExtraGameAttributeSet::GetStaminaAttribute(), AttrSet->GetMaxStamina());
			AbilitySystemComponent->SetNumericAttributeBase(
				UExtraGameAttributeSet::GetShieldAttribute(), 0.f);
			AbilitySystemComponent->SetNumericAttributeBase(
				UExtraGameAttributeSet::GetEnergyValueAttribute(), 0.f);
		}
	}

	SetDead(false);
}
