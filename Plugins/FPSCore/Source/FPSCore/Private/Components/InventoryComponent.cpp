// Copyright 2022 Ellie Kelemen. All Rights Reserved.

#include "Components/InventoryComponent.h"
#include "EnhancedInputComponent.h"
#include "FPSCharacter.h"
#include "FPSCharacterController.h"
#include "WeaponBase.h"
#include "GameFramework/Actor.h"
#include "TimerManager.h"
#include "Animation/AnimInstance.h"
#include "Camera/CameraComponent.h"
#include "EngineUtils.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"

// Sets default values for this component's properties
UInventoryComponent::UInventoryComponent()
{
	SetIsReplicatedByDefault(true);
	
	CurrentWeaponSlot = 0;
	TargetWeaponSlot = 0;
	bPerformingWeaponSwap = false;
}

void UInventoryComponent::ForceCurrentWeapon(AWeaponBase* NewWeapon)
{
    GetWorld()->GetTimerManager().ClearTimer(WeaponSwapTimerHandle);
    PredictedEquipWeapon.Reset();
    if (IsValid(CurrentWeapon) && CurrentWeapon != NewWeapon)
    {
        CurrentWeapon->ResetWeaponMeshPoseToIdle();
    }
    CurrentWeapon = NewWeapon;
}

// Swapping weapons with the scroll wheel
void UInventoryComponent::SwapToPrimary() { LocalSwap(0); }
void UInventoryComponent::SwapToSecondary() { LocalSwap(1); }

void UInventoryComponent::LocalSwap(int SlotId)
{
    AFPSCharacter* Player = Cast<AFPSCharacter>(GetOwner());
    if ((Player && Player->IsTraversalLocked()) || CurrentWeaponSlot == SlotId || bPerformingWeaponSwap ||
        SlotId < 0 || SlotId >= NumberOfWeaponSlots)
    {
        return;
    }
    if (GetOwner()->HasAuthority())
    {
        SwapWeapon(SlotId);
        return;
    }

    bPerformingWeaponSwap = true;
    TargetWeaponSlot = SlotId;
    float UnequipTime = 0.2f;
    if (Player)
    {
        Player->CancelWeaponActionsForSwap(CurrentWeapon);
        if (CurrentWeapon)
        {
            UAnimInstance* AnimInstance = Player->GetHandsMesh()->GetAnimInstance();
            UAnimMontage* Montage = CurrentWeapon->GetStaticWeaponData()->FP_WeaponUnequip;
            if (AnimInstance && Montage)
            {
                AnimInstance->Montage_Play(Montage);
                UnequipTime = FMath::Max(0.1f, Montage->GetPlayLength() - (Montage->BlendOut.GetBlendTime() + 0.08f));
            }
        }
    }

    Server_SwapWeapon(SlotId);
    GetWorld()->GetTimerManager().SetTimer(WeaponSwapTimerHandle, this, &UInventoryComponent::UnequipReturn,
        UnequipTime, false);
}

void UInventoryComponent::Server_UpdateTargetWeaponSlot_Implementation(const int SlotId)
{
    if (bPerformingWeaponSwap && !bEquippingWeapon && EquippedWeapons.Contains(SlotId))
    {
        TargetWeaponSlot = SlotId;
    }
}

void UInventoryComponent::ScrollWeapon(const FInputActionValue &Value)
{
	int NewID;

	if (Value[0] < 0)
	{
		NewID = FMath::Clamp(CurrentWeaponSlot + 1, 0, NumberOfWeaponSlots - 1);
		if (CurrentWeaponSlot == NumberOfWeaponSlots - 1) NewID = 0;
	}
	else
	{
		NewID = FMath::Clamp(CurrentWeaponSlot - 1, 0, NumberOfWeaponSlots - 1);
		if (CurrentWeaponSlot == 0) NewID = NumberOfWeaponSlots - 1;
	}

	if (bPerformingWeaponSwap && !bEquippingWeapon && WeaponSwapBehaviour == EWeaponSwapBehaviour::UseNewValue)
	{
		TargetWeaponSlot = NewID;
		if (!GetOwner()->HasAuthority()) Server_UpdateTargetWeaponSlot(NewID);
	}
	else if (!bPerformingWeaponSwap)
	{
		LocalSwap(NewID);
	}
}

void UInventoryComponent::BeginPlay()
{
	Super::BeginPlay();
}

void UInventoryComponent::InitializeLoadout(TSubclassOf<AWeaponBase> PrimaryClass, TSubclassOf<AWeaponBase> SecondaryClass)
{
	if (!GetOwner()->HasAuthority()) return;

	if (PrimaryClass)
	{
		SpawnWeapon(PrimaryClass, 0);
	}
	if (SecondaryClass)
	{
		SpawnWeapon(SecondaryClass, 1);
	}

	// Force the primary weapon to be actively equipped after both are spawned
	if (EquippedWeapons.Contains(0))
	{
		// Explicitly disable the equip animation boolean to prevent AnimBP initialization errors on spawn
		UpdateWeapon(EquippedWeapons[0], 0, false);
	}
}

void UInventoryComponent::Server_SwapWeapon_Implementation(const int SlotId)
{
	SwapWeapon(SlotId);
}

void UInventoryComponent::SwapWeapon(const int SlotId)
{
    AFPSCharacter* Player = Cast<AFPSCharacter>(GetOwner());
    if (!Player || !Player->HasAuthority() || bPerformingWeaponSwap)
    {
        return;
    }
    if (Player->IsTraversalLocked() || !IsValid(EquippedWeapons.FindRef(SlotId)) || CurrentWeaponSlot == SlotId)
    {
        if (!Player->IsLocallyControlled())
        {
            Player->Client_CompleteWeaponSwap(CurrentWeaponSlot, CurrentWeapon);
            Player->Client_FinishWeaponSwap(CurrentWeapon);
        }
        return;
    }

    bPerformingWeaponSwap = true;
    TargetWeaponSlot = SlotId;
    float UnequipTime = 0.2f;
    Player->CancelWeaponActionsForSwap(CurrentWeapon);

    if (CurrentWeapon)
    {
        CurrentWeapon->Multi_UnequipWeaponAnim();
        if (UAnimMontage* Montage = CurrentWeapon->GetStaticWeaponData()->FP_WeaponUnequip)
        {
            if (UAnimInstance* AnimInstance = Player->GetHandsMesh()->GetAnimInstance();
                Player->IsLocallyControlled() && AnimInstance)
            {
                AnimInstance->Montage_Play(Montage);
            }
            UnequipTime = FMath::Max(0.1f, Montage->GetPlayLength() - (Montage->BlendOut.GetBlendTime() + 0.08f));
        }
    }

    GetWorld()->GetTimerManager().SetTimer(WeaponSwapTimerHandle, this, &UInventoryComponent::UnequipReturn,
        UnequipTime, false);
}

void UInventoryComponent::SpawnWeapon(TSubclassOf<AWeaponBase> NewWeapon, const int InventoryPosition)
{
	AFPSCharacter* CurrentPlayer = Cast<AFPSCharacter>(GetOwner());
	if (!CurrentPlayer || !CurrentPlayer->HasAuthority()) return;

	if (EquippedWeapons.Contains(InventoryPosition) && EquippedWeapons[InventoryPosition])
	{
		if (CurrentWeapon == EquippedWeapons[InventoryPosition])
		{
			CurrentPlayer->CancelWeaponActionsForSwap(CurrentWeapon);
			CurrentWeapon = nullptr;
			CurrentWeaponSlot = -1;
			CurrentPlayer->RefreshWeaponMovementProfile();
		}
		
		EquippedWeapons[InventoryPosition]->Destroy();
		EquippedWeapons.Remove(InventoryPosition);
	}

	AWeaponBase* SpawnedWeapon = GetWorld()->SpawnActorDeferred<AWeaponBase>(NewWeapon, FTransform::Identity, CurrentPlayer, CurrentPlayer, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (SpawnedWeapon)
	{
		SpawnedWeapon->FinishSpawning(FTransform::Identity);
		EquippedWeapons.Add(InventoryPosition, SpawnedWeapon);
		
		// Explicitly hide secondary weapons on spawn so they do not ghost in the Host's hands
		if (CurrentWeaponSlot != InventoryPosition)
		{
			SpawnedWeapon->PrimaryActorTick.bCanEverTick = false;
			SpawnedWeapon->SetActorHiddenInGame(true);
		}
	}
}

// Spawns a new weapon 
void UInventoryComponent::UpdateWeapon(AWeaponBase *SpawnedWeapon, const int InventoryPosition, bool bPlayAnim)
{
	AFPSCharacter *CurrentPlayer = Cast<AFPSCharacter>(GetOwner());
	if (CurrentPlayer)
	{
		if (CurrentWeapon)
		{
			CurrentWeapon->PrimaryActorTick.bCanEverTick = false;
			CurrentWeapon->SetActorHiddenInGame(true);
			CurrentPlayer->CancelWeaponActionsForSwap(CurrentWeapon);
			CurrentWeapon->ResetWeaponMeshPoseToIdle();
		}

		CurrentWeapon = SpawnedWeapon;
		CurrentWeaponSlot = InventoryPosition;
		CurrentPlayer->RefreshWeaponMovementProfile();

		if (CurrentWeapon)
		{
			CurrentWeapon->ResetWeaponMeshPoseToIdle();
			CurrentWeapon->PrimaryActorTick.bCanEverTick = true;
			CurrentWeapon->SetActorHiddenInGame(false);

			if (CurrentPlayer && bPlayAnim)
			{
				if (CurrentPlayer->IsLocallyControlled() && CurrentWeapon->GetStaticWeaponData()->FP_WeaponEquip)
				{
					CurrentPlayer->GetHandsMesh()->GetAnimInstance()->Montage_Play(CurrentWeapon->GetStaticWeaponData()->FP_WeaponEquip, 1.0f);
				}
				else if (!CurrentPlayer->IsLocallyControlled() && CurrentWeapon->GetStaticWeaponData()->TP_WeaponEquip)
				{
					CurrentPlayer->GetThirdPersonMesh()->GetAnimInstance()->Montage_Play(CurrentWeapon->GetStaticWeaponData()->TP_WeaponEquip, 1.0f);
				}
			}
		}
	}
}

FText UInventoryComponent::GetCurrentWeaponRemainingAmmo() const
{
	if (CurrentWeapon != nullptr)
	{
		return FText::AsNumber(CurrentWeapon->GetRuntimeWeaponData()->ClipCapacity);
	}
	return FText::AsNumber(0);
}

void UInventoryComponent::Inspect()
{
	if (CurrentWeapon)
	{
		if (const AFPSCharacter* FPSCharacter = Cast<AFPSCharacter>(GetOwner()); FPSCharacter && !FPSCharacter->IsTraversalLocked())
		{
			if (CurrentWeapon->GetStaticWeaponData()->HandsInspect)
			{
				FPSCharacter->GetHandsMesh()->GetAnimInstance()->Montage_Play(CurrentWeapon->GetStaticWeaponData()->HandsInspect, 1.0f);
			}
			if (CurrentWeapon->GetStaticWeaponData()->WeaponInspect)
			{
				CurrentWeapon->GetMainMeshComp()->PlayAnimation(CurrentWeapon->GetStaticWeaponData()->WeaponInspect, false);
			}
		}
	}
}

void UInventoryComponent::UnequipReturn()
{
    bEquippingWeapon = true;
    if (CurrentWeapon)
    {
        CurrentWeapon->ResetWeaponMeshPoseToIdle();
        CurrentWeapon->SetActorHiddenInGame(true);
    }

    CurrentWeaponSlot = TargetWeaponSlot;
    CurrentWeapon = EquippedWeapons.FindRef(TargetWeaponSlot);
    float EquipTime = 0.2f;

    if (AFPSCharacter* Player = Cast<AFPSCharacter>(GetOwner()))
    {
        if (CurrentWeapon)
        {
            CurrentWeapon->ResetWeaponMeshPoseToIdle();
            CurrentWeapon->SetActorHiddenInGame(false);
            CurrentWeapon->SetTPAttachment();
            if (UAnimMontage* EquipMontage = CurrentWeapon->GetStaticWeaponData()->FP_WeaponEquip)
            {
                EquipTime = EquipMontage->GetPlayLength();
                if (Player->IsLocallyControlled() && !Player->HasAuthority())
                {
                    if (UAnimInstance* AnimInstance = Player->GetHandsMesh()->GetAnimInstance())
                    {
                        AnimInstance->Montage_Play(EquipMontage);
                        PredictedEquipWeapon = CurrentWeapon;
                    }
                }
            }

            if (Player->HasAuthority())
            {
                CurrentWeapon->Multi_SwapWeaponAnim();
            }
        }

        if (Player->HasAuthority())
        {
            Player->RefreshWeaponMovementProfile();
            if (!Player->IsLocallyControlled())
            {
                Player->Client_CompleteWeaponSwap(CurrentWeaponSlot, CurrentWeapon);
            }
        }
    }

    if (GetOwner()->HasAuthority())
    {
        GetWorld()->GetTimerManager().SetTimer(WeaponSwapTimerHandle, this, &UInventoryComponent::EquipReturn,
            FMath::Max(0.01f, EquipTime), false);
    }
}

void UInventoryComponent::EquipReturn()
{
    if (!GetOwner()->HasAuthority())
    {
        return;
    }

    SetPerformingWeaponSwap(false);
    if (AFPSCharacter* Player = Cast<AFPSCharacter>(GetOwner()))
    {
        Player->RefreshWeaponMovementProfile();
        if (!Player->IsLocallyControlled())
        {
            Player->Client_FinishWeaponSwap(CurrentWeapon);
        }
        if (IsValid(CurrentWeapon) && CurrentWeapon->GetLoadedAmmo() == 0)
        {
            Player->TryBeginReload(CurrentWeapon, EReloadReason::AutomaticEmpty);
        }
        if (Player->IsLocallyControlled())
        {
            Player->ResumeFireInput();
        }
    }
}

void UInventoryComponent::SetupInputComponent(UEnhancedInputComponent *PlayerInputComponent)
{
	if (PrimaryWeaponAction)
	{
		PlayerInputComponent->BindAction(PrimaryWeaponAction, ETriggerEvent::Started, this, &UInventoryComponent::SwapToPrimary);
	}

	if (SecondaryWeaponAction)
	{
		PlayerInputComponent->BindAction(SecondaryWeaponAction, ETriggerEvent::Started, this, &UInventoryComponent::SwapToSecondary);
	}

	if (ScrollAction)
	{
		// Scrolling through weapons
		PlayerInputComponent->BindAction(ScrollAction, ETriggerEvent::Started, this, &UInventoryComponent::ScrollWeapon);
	}

	if (InspectWeaponAction)
	{
		// Playing the inspect animation
		PlayerInputComponent->BindAction(InspectWeaponAction, ETriggerEvent::Started, this, &UInventoryComponent::Inspect);
	}
}

void UInventoryComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    
    // Register the variable to sync from Server to Client
    DOREPLIFETIME(UInventoryComponent, CurrentWeapon);
}

void UInventoryComponent::OnRep_CurrentWeapon(AWeaponBase* PreviousWeapon)
{
    if (IsValid(PreviousWeapon) && PreviousWeapon != CurrentWeapon)
    {
        PreviousWeapon->ResetWeaponMeshPoseToIdle();
        PreviousWeapon->SetActorHiddenInGame(true);
    }

    AFPSCharacter* Player = Cast<AFPSCharacter>(GetOwner());
    if (!Player)
    {
        return;
    }

    if (CurrentWeapon)
    {
        if (!CurrentWeapon->IsReloading())
        {
            CurrentWeapon->ResetWeaponMeshPoseToIdle();
        }
        CurrentWeapon->SetActorHiddenInGame(false);
        CurrentWeapon->SetTPAttachment();
        if (Player->IsLocallyControlled() && !bPerformingWeaponSwap)
        {
            EquippedWeapons.Add(CurrentWeaponSlot, CurrentWeapon);
        }
    }

    Player->RefreshWeaponMovementProfile();
}
