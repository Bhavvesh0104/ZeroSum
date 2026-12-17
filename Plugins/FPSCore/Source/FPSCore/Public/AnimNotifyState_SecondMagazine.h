#pragma once

#include "Animation/AnimNotifies/AnimNotifyState.h"
#include "AnimNotifyState_SecondMagazine.generated.h"

UCLASS(meta = (DisplayName = "Second Magazine"))
class FPSCORE_API UAnimNotifyState_SecondMagazine : public UAnimNotifyState
{
    GENERATED_BODY()

public:
#if WITH_EDITOR
    virtual bool ShouldFireInEditor() override { return false; }
#endif

    virtual void NotifyBegin(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation,
        float TotalDuration, const FAnimNotifyEventReference& EventReference) override;
    virtual void NotifyEnd(USkeletalMeshComponent* MeshComp, UAnimSequenceBase* Animation,
        const FAnimNotifyEventReference& EventReference) override;
};
