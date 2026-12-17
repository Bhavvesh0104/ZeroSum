#include "AnimNotifyState_SecondMagazine.h"

#include "Components/InventoryComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "FPSCharacter.h"
#include "WeaponBase.h"

namespace
{
    AWeaponBase* ResolveMagazineWeapon(USkeletalMeshComponent* AnimatedMesh)
    {
        const UWorld* World = IsValid(AnimatedMesh) ? AnimatedMesh->GetWorld() : nullptr;
        if (!World || !World->IsGameWorld() || World->GetNetMode() == NM_DedicatedServer)
        {
            return nullptr;
        }

        AActor* Owner = AnimatedMesh->GetOwner();
        if (!IsValid(Owner))
        {
            return nullptr;
        }

        if (AWeaponBase* Weapon = Cast<AWeaponBase>(Owner))
        {
            // The same reload asset can run on the weapon's third-person mesh.
            return AnimatedMesh == Weapon->GetMainMeshComp() ? Weapon : nullptr;
        }

        const AFPSCharacter* Character = Cast<AFPSCharacter>(Owner);
        if (Character && AnimatedMesh == Character->GetHandsMesh())
        {
            const UInventoryComponent* Inventory = Character->GetInventoryComponent();
            AWeaponBase* Weapon = IsValid(Inventory) ? Inventory->GetCurrentWeapon() : nullptr;
            return IsValid(Weapon) ? Weapon : nullptr;
        }

        return nullptr;
    }
}

void UAnimNotifyState_SecondMagazine::NotifyBegin(USkeletalMeshComponent* MeshComp,
    UAnimSequenceBase* Animation, float TotalDuration, const FAnimNotifyEventReference& EventReference)
{
    Super::NotifyBegin(MeshComp, Animation, TotalDuration, EventReference);

    AWeaponBase* Weapon = ResolveMagazineWeapon(MeshComp);
    // CancelReload can leave the single-node sequence running through this window.
    if (Weapon && Weapon->IsReloading())
    {
        Weapon->SetSecondaryMagazineVisible(true);
    }
}

void UAnimNotifyState_SecondMagazine::NotifyEnd(USkeletalMeshComponent* MeshComp,
    UAnimSequenceBase* Animation, const FAnimNotifyEventReference& EventReference)
{
    Super::NotifyEnd(MeshComp, Animation, EventReference);

    if (AWeaponBase* Weapon = ResolveMagazineWeapon(MeshComp))
    {
        Weapon->SetSecondaryMagazineVisible(false);
    }
}
