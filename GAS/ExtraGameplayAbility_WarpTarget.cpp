#include "ExtraGameplayAbility.h"
#include "AbilitySystemComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/CapsuleComponent.h"
#include "ExtractGameCharacter/ExtraCharacter.h"
#include "ExtractGameCharacter/ExtraPlayerCharacter.h"
#include "GameFramework/Character.h"
#include "MotionWarpingComponent.h"
#include "RootMotionModifier.h"

void UExtraGameplayAbility::UpdateLockOnWarpTarget()
{
	AExtraPlayerCharacter* PlayerChar = GetOwningAvatarCharacter();
	if (!PlayerChar)
	{
		return;
	}

	// warp target 两端各写一份：
	// 远端玩家的服务端实例（DS 上玩家 Pawn 的 IsLocallyControlled() 为 false）也要算，
	// 因为 MW 改写的是 root motion 位移，只有两端算同一套目标，客户端预测出的位移服务端才复现得出来；
	// 否则服务端跑的是未 warp 的原始根位移，与客户端上报的位置相差上百 cm → 每帧 ClientAdjustPosition。
	// 服务端读得到目标，因为锁定检测本身就跑在服务端（ULockOnComponent），结果再复制到各端。
	const APawn* Pawn = Cast<APawn>(PlayerChar);

	// AI 只在服务端跑 GA，模拟端没有同一份 warp target；只 warp 服务端会让两端根位移不一致。
	// AI 由 AIController 负责朝向，两端都播原始根位移。
	if (Pawn && !Pawn->IsPlayerControlled())
	{
		return;
	}

	const bool bRemoteServerInstance = Pawn && !Pawn->IsLocallyControlled();

	UMotionWarpingComponent* MWC = PlayerChar->GetMotionWarpingComponent();
	if (!MWC)
	{
		return;
	}

	// 三态：有锁定目标 → 位移+旋转都 warp；无目标有输入 → 仅旋转；无目标无输入 → 都不干涉。
	const AActor* LockTarget = PlayerChar->GetLockTarget();

	FVector FaceDir = FVector::ZeroVector;
	FVector WarpLocation = PlayerChar->GetActorLocation();
	bool bWarpTranslation = false;
	bool bWarpRotation = false;

	if (LockTarget)
	{
		// 水平化：只旋转 Yaw 面向目标，不改变俯仰（角色保持水平站立）
		FVector FlatDir = LockTarget->GetActorLocation() - PlayerChar->GetActorLocation();
		FlatDir.Z = 0.f;
		if (FlatDir.IsNearlyZero())
		{
			return;
		}

		// 有限MW追踪：距离不超过上限时 warp 落点在目标身前；超出时把落点钳制到自身朝目标的MaxMoveDist
		// 沿「目标 → 自身」方向退 LockOnWarpStandoff，避免落点压在目标胶囊内。
		const FVector FlatDirNormal = FlatDir.GetSafeNormal();
		WarpLocation = LockTarget->GetActorLocation() - FlatDirNormal * LockOnWarpStandoff;

		const float DistanceToTarget = FVector::DistSquared2D(LockTarget->GetActorLocation(), PlayerChar->GetActorLocation());
		if (DistanceToTarget > MotionWarpMaxMoveDist*MotionWarpMaxMoveDist)
		{
			// 目标过远：落点钳到自身朝目标方向的上限处
			WarpLocation = PlayerChar->GetActorLocation() + FlatDirNormal * MotionWarpMaxMoveDist;
		}

		// Z 取自身高度：只做水平追击，避免被拉到目标的垂直位置
		WarpLocation.Z = PlayerChar->GetActorLocation().Z;

		FaceDir = FlatDir;
		bWarpTranslation = true;
		bWarpRotation = true;
	}
	else if (bRotateToInputWhenNoTarget && !PlayerChar->GetInputDirection().IsNearlyZero())
	{
		// 无目标但有移动输入：只把朝向拧到输入方向，位移交给动画自身的根位移
		FaceDir = PlayerChar->GetInputDirection();
		FaceDir.Z = 0.f;
		if (FaceDir.IsNearlyZero())
		{
			return;
		}

		bWarpRotation = true;
	}
	else
	{
		// 无目标且无输入
		FaceDir = PlayerChar->GetActorForwardVector();
	}

	// 服务端只复现位移：朝向已由客户端随 ServerMove 的 MoveData 上传并覆盖（Montage 期间
	// UExtraGameMovementComponent::PhysicsRotation 让位给动画），这里再 warp 旋转会和客户端朝向抢控制权
	if (bRemoteServerInstance)
	{
		bWarpRotation = false;
	}

	FMotionWarpingTarget WarpTarget;
	WarpTarget.Name = LockOnWarpTargetName;
	WarpTarget.Location = WarpLocation;
	WarpTarget.Rotation = FRotationMatrix::MakeFromX(FaceDir).Rotator();

	MWC->AddOrUpdateWarpTarget(WarpTarget);

	// 位移/旋转开关只存在于 modifier 上，且每次 NMS 区间开始都会重建 modifier、把开关拷回动画模板值，
	// 因此每帧都要同步。但只做「减法」：以 modifier 首次出现时（在 NMS 面板的勾选）为基准，
	for (auto It = WarpSwitchBaseline.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid())
		{
			It.RemoveCurrent();
		}
	}

	for (URootMotionModifier* Mod : MWC->GetModifiers())
	{
		URootMotionModifier_Warp* WarpMod = Cast<URootMotionModifier_Warp>(Mod);
		if (!WarpMod || WarpMod->WarpTargetName != LockOnWarpTargetName)
		{
			continue;
		}

		TPair<bool, bool>* Baseline = WarpSwitchBaseline.Find(WarpMod);
		if (!Baseline)
		{
			Baseline = &WarpSwitchBaseline.Add(WarpMod, TPair<bool, bool>(WarpMod->bWarpTranslation, WarpMod->bWarpRotation));
		}

		WarpMod->bWarpTranslation = Baseline->Key && bWarpTranslation;
		WarpMod->bWarpRotation = Baseline->Value && bWarpRotation;
	}

	// 穿透区间（Forward Overshoot）：独立命名的 warp target，与上面的 AttackFacing 互不影响
	if (bEnableForwardOvershoot)
	{
		UpdateForwardOvershootWarpTarget(PlayerChar, MWC, LockTarget);
	}
}

UExtraGameplayAbility::FForwardOvershootPoint UExtraGameplayAbility::ComputeForwardOvershootPoint(const AExtraPlayerCharacter* PlayerChar, const AActor* LockTarget) const
{
	FForwardOvershootPoint Point;

	if (!PlayerChar || !LockTarget)
	{
		return Point;
	}

	const FVector TargetLocation = LockTarget->GetActorLocation();
	Point.TargetLocation = TargetLocation;

	// 冲刺方向 = 角色 → 目标（水平化）
	const FVector ToTarget = TargetLocation - PlayerChar->GetActorLocation();
	const float TargetDistance2D = ToTarget.Size2D();

	Point.DashDir = ToTarget;
	Point.DashDir.Z = 0.f;
	if (!Point.DashDir.Normalize())
	{
		// 与目标几乎重合时退化为角色朝向，避免零向量
		Point.DashDir = PlayerChar->GetActorForwardVector();
		Point.DashDir.Z = 0.f;
		Point.DashDir.Normalize();
	}

	// 起手与目标几乎重合时没有可判定的「穿过」方向（退化的朝向可能和实际相对位置相反），不参与判定
	Point.bCanPassThrough = TargetDistance2D > 1.f;

	// 侧向容差取双方胶囊半径之和：只有贴着目标本体穿过去才算真正穿过
	float LateralTolerance = 0.f;
	if (const ACharacter* PlayerAsChar = Cast<ACharacter>(PlayerChar))
	{
		if (const UCapsuleComponent* Capsule = PlayerAsChar->GetCapsuleComponent())
		{
			LateralTolerance += Capsule->GetScaledCapsuleRadius();
		}
	}
	if (const ACharacter* TargetAsChar = Cast<ACharacter>(LockTarget))
	{
		if (const UCapsuleComponent* Capsule = TargetAsChar->GetCapsuleComponent())
		{
			LateralTolerance += Capsule->GetScaledCapsuleRadius();
		}
	}
	if (LateralTolerance <= 0.f)
	{
		LateralTolerance = 100.f;
	}
	Point.PassThroughLateralTolerance = LateralTolerance;

	// 落点 = 目标位置 + 冲刺方向 × OvershootDistance，即穿过目标后继续前进的距离。
	// Z 取角色自身高度而非目标高度：只做水平位移，避免空中 / 高低差场景被拉到目标的垂直位置。
	FVector WarpLocation = TargetLocation + Point.DashDir * OvershootDistance;
	WarpLocation.Z = PlayerChar->GetActorLocation().Z;

	// 位移上限：目标过远时钳到自身朝该方向的 MaxOvershootWarpDist 处
	if (FVector::Dist2D(WarpLocation, PlayerChar->GetActorLocation()) > MaxOvershootWarpDist)
	{
		WarpLocation = PlayerChar->GetActorLocation() + Point.DashDir * MaxOvershootWarpDist;
	}

	Point.WarpLocation = WarpLocation;
	return Point;
}

bool UExtraGameplayAbility::CheckForwardOvershootPassThrough(const AExtraPlayerCharacter* PlayerChar)
{
	if (!PlayerChar || !CurrentForwardOvershoot.bCanPassThrough || CurrentForwardOvershoot.bPassedThroughTarget)
	{
		return CurrentForwardOvershoot.bPassedThroughTarget;
	}

	FVector ToPlayer = PlayerChar->GetActorLocation() - CurrentForwardOvershoot.TargetLocation;
	ToPlayer.Z = 0.f;

	// 沿冲刺方向的投影 > 0 说明角色位置已越过目标平面（起手时该值为负，在目标身前）
	const float AlongDash = FVector::DotProduct(ToPlayer, CurrentForwardOvershoot.DashDir);
	if (AlongDash <= 0.f)
	{
		return false;
	}

	// 侧向偏差超过双方胶囊半径之和不算穿过（被撞偏 / 从旁边绕过去）
	const FVector Lateral = ToPlayer - CurrentForwardOvershoot.DashDir * AlongDash;
	if (Lateral.Size() > CurrentForwardOvershoot.PassThroughLateralTolerance)
	{
		return false;
	}

	CurrentForwardOvershoot.bPassedThroughTarget = true;
	SetForwardOvershootStateTag(true);
	return true;
}

void UExtraGameplayAbility::BindOvershootMovementCheck()
{
	if (OvershootMovementBoundChar.IsValid())
	{
		return;
	}

	if (AExtraPlayerCharacter* PlayerChar = GetOwningAvatarCharacter())
	{
		PlayerChar->OnCharacterMovementUpdated.AddDynamic(this, &ThisClass::OnCharacterMovementUpdatedForOvershoot);
		OvershootMovementBoundChar = PlayerChar;
	}
}

void UExtraGameplayAbility::UnbindOvershootMovementCheck()
{
	if (AExtraPlayerCharacter* PlayerChar = OvershootMovementBoundChar.Get())
	{
		PlayerChar->OnCharacterMovementUpdated.RemoveDynamic(this, &ThisClass::OnCharacterMovementUpdatedForOvershoot);
	}
	OvershootMovementBoundChar.Reset();
}

void UExtraGameplayAbility::OnCharacterMovementUpdatedForOvershoot(float DeltaSeconds, FVector OldLocation, FVector OldVelocity)
{
	AExtraPlayerCharacter* PlayerChar = GetOwningAvatarCharacter();
	if (!PlayerChar)
	{
		ForwardOvershootModifier.Reset();
		CurrentForwardOvershoot = FForwardOvershootPoint();
		UnbindOvershootMovementCheck();
		return;
	}

	const URootMotionModifier_Warp* Mod = ForwardOvershootModifier.Get();
	const ERootMotionModifierState ModState = Mod ? Mod->GetState() : ERootMotionModifierState::Disabled;
	const bool bModifierUsable = Mod && (ModState == ERootMotionModifierState::Active || ModState == ERootMotionModifierState::Waiting);

	// 蒙太奇停播 / 切段后 MW 不再收到根运动更新，残留 modifier 不会自己变成 MarkedForRemoval，
	// 这里以「modifier 状态正常 && 承载它的蒙太奇仍在播」为准收尾
	const UAnimMontage* SourceMontage = Mod ? Cast<UAnimMontage>(Mod->Animation.Get()) : nullptr;
	const UAnimInstance* AnimInst = PlayerChar->GetMesh() ? PlayerChar->GetMesh()->GetAnimInstance() : nullptr;
	const bool bMontagePlaying = SourceMontage && AnimInst && AnimInst->Montage_IsPlaying(SourceMontage);

	if (!bModifierUsable || !bMontagePlaying)
	{
		// 区间结束：停判定并解绑；穿透 Tag 保留到下一段区间开始或 GA 结束再清
		ForwardOvershootModifier.Reset();
		CurrentForwardOvershoot = FForwardOvershootPoint();
		UnbindOvershootMovementCheck();
		return;
	}

	// 本帧根运动（含 MW 修正）已落到角色位置：按真实位置判定是否越过锁定目标
	if (ModState == ERootMotionModifierState::Active)
	{
		CheckForwardOvershootPassThrough(PlayerChar);
	}
}

void UExtraGameplayAbility::SetForwardOvershootStateTag(bool bActive)
{
	if (!ForwardOvershootStateTag.IsValid())
	{
		return;
	}

	if (UAbilitySystemComponent* ASC = GetAbilitySystemComponentFromActorInfo())
	{
		// 用 count 直接置 0/1，避免 loose tag 计数累加残留
		ASC->SetLooseGameplayTagCount(ForwardOvershootStateTag, bActive ? 1 : 0);
	}
}

void UExtraGameplayAbility::UpdateForwardOvershootWarpTarget(const AExtraPlayerCharacter* PlayerChar, UMotionWarpingComponent* MWC, const AActor* LockTarget)
{
	// 找出当前在跑的穿透区间（一次激活里同一时刻只会有一段）。
	// 优先匹配当前正在播的蒙太奇，避免切段时抓到上一段残留的 modifier。
	URootMotionModifier_Warp* OvershootMod = nullptr;
	const UAnimInstance* AnimInst = (PlayerChar && PlayerChar->GetMesh()) ? PlayerChar->GetMesh()->GetAnimInstance() : nullptr;
	const UAnimMontage* ActiveMontage = AnimInst ? AnimInst->GetCurrentActiveMontage() : nullptr;

	for (URootMotionModifier* Mod : MWC->GetModifiers())
	{
		URootMotionModifier_Warp* WarpMod = Cast<URootMotionModifier_Warp>(Mod);
		if (!WarpMod || WarpMod->WarpTargetName != ForwardOvershootTargetName)
		{
			continue;
		}

		const ERootMotionModifierState ModState = WarpMod->GetState();
		if (ModState == ERootMotionModifierState::MarkedForRemoval || ModState == ERootMotionModifierState::Disabled)
		{
			continue;
		}

		if (ActiveMontage && WarpMod->Animation.Get() == ActiveMontage)
		{
			OvershootMod = WarpMod;
			break;
		}

		if (!OvershootMod)
		{
			OvershootMod = WarpMod;
		}
	}

	if (!OvershootMod)
	{
		// 区间已结束：清缓存、移除 target 与移动后判定绑定。
		// 已判定的穿透 Tag 不在这里立刻清（收尾帧的移动判定可能晚于本回调），留到下一段区间开始或 GA 结束清除。
		ForwardOvershootModifier.Reset();
		CurrentForwardOvershoot = FForwardOvershootPoint();
		UnbindOvershootMovementCheck();
		MWC->RemoveWarpTarget(ForwardOvershootTargetName);
		return;
	}

	if (!PlayerChar || !LockTarget)
	{
		return;
	}

	if (ForwardOvershootModifier.Get() != OvershootMod)
	{
		// 新区间开始：清掉上一段区间可能残留的穿透 Tag，按此刻方向与落点建立本次缓存
		ForwardOvershootModifier = OvershootMod;
		SetForwardOvershootStateTag(false);
		CurrentForwardOvershoot = ComputeForwardOvershootPoint(PlayerChar, LockTarget);
		BindOvershootMovementCheck();
	}

	// 每帧更新前用当前真实位置兜底判一次（移动完成回调漏帧时补上）
	CheckForwardOvershootPassThrough(PlayerChar);

	FMotionWarpingTarget Target;
	Target.Name = ForwardOvershootTargetName;
	Target.Location = CurrentForwardOvershoot.WarpLocation;
	Target.Rotation = FRotationMatrix::MakeFromX(CurrentForwardOvershoot.DashDir).Rotator();

	MWC->AddOrUpdateWarpTarget(Target);
}

void UExtraGameplayAbility::OnMotionWarpingPreUpdate(UMotionWarpingComponent* MotionWarpingComp)
{
	UpdateLockOnWarpTarget();
}