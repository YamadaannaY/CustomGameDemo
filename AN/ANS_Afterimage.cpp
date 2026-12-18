#include "ANS_Afterimage.h"

#include "ExtractGameCharacter/AN/AfterimageActor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"

namespace
{
	bool IsDedicatedServer(const USkeletalMeshComponent* MeshComp)
	{
		const UWorld* World = MeshComp ? MeshComp->GetWorld() : nullptr;
		return World && World->GetNetMode() == NM_DedicatedServer;
	}
}

void UANS_Afterimage::PruneStaleStates()
{
	for (auto It = ActiveStates.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid())
		{
			It.RemoveCurrent();
		}
	}
}

void UANS_Afterimage::SpawnGhost(USkeletalMeshComponent* MeshComp) const
{
	UWorld* World = MeshComp ? MeshComp->GetWorld() : nullptr;
	if (!World || !MeshComp->GetSkeletalMeshAsset())
	{
		return;
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.Owner = MeshComp->GetOwner();
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	AAfterimageActor* Ghost = World->SpawnActor<AAfterimageActor>(
		AAfterimageActor::StaticClass(), MeshComp->GetComponentTransform(), SpawnParams);
	if (Ghost)
	{
		Ghost->InitAfterimage(MeshComp, GhostMaterial, GhostLifetime, bIncludeAttachedMesh);
	}
}

void UANS_Afterimage::NotifyBegin(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, float TotalDuration, const FAnimNotifyEventReference& EventReference)
{
	Super::NotifyBegin(MeshComp, Animation, TotalDuration, EventReference);

	if (!MeshComp || IsDedicatedServer(MeshComp))
	{
		return;
	}

	PruneStaleStates();

	// 区间重启（上一次未正常 End 就被打断）时从 0 重新计时
	TWeakObjectPtr<USkeletalMeshComponent> Key(MeshComp);
	ActiveStates.Add(Key, FMeshState());

	// 区间起点先落一个残影
	SpawnGhost(MeshComp);
}

void UANS_Afterimage::NotifyTick(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, float FrameDeltaTime, const FAnimNotifyEventReference& EventReference)
{
	Super::NotifyTick(MeshComp, Animation, FrameDeltaTime, EventReference);

	if (!MeshComp || IsDedicatedServer(MeshComp) || SpawnInterval <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	TWeakObjectPtr<USkeletalMeshComponent> Key(MeshComp);
	FMeshState* State = ActiveStates.Find(Key);
	if (!State)
	{
		return;
	}

	State->Elapsed += FMath::Max(0.f, FrameDeltaTime);

	// 单帧最多补生成若干个，防止卡顿大帧一次生成海量 Actor
	constexpr int32 MaxSpawnsPerTick = 8;
	int32 SpawnCount = 0;
	while (State->Elapsed >= SpawnInterval && SpawnCount < MaxSpawnsPerTick)
	{
		State->Elapsed -= SpawnInterval;
		SpawnGhost(MeshComp);
		++SpawnCount;
	}
	if (State->Elapsed >= SpawnInterval)
	{
		// 超出上限的部分丢弃，只保留一个间隔内的余量
		State->Elapsed = FMath::Fmod(State->Elapsed, SpawnInterval);
	}
}

void UANS_Afterimage::NotifyEnd(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference)
{
	Super::NotifyEnd(MeshComp, Animation, EventReference);

	if (MeshComp)
	{
		ActiveStates.Remove(TWeakObjectPtr<USkeletalMeshComponent>(MeshComp));
	}
}

FString UANS_Afterimage::GetNotifyName_Implementation() const
{
	return TEXT("Afterimage");
}