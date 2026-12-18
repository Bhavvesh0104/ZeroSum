#include "Components/FPSMovementComponent.h"

#include "FPSCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Serialization/Archive.h"

namespace
{
bool IsReloading(const AFPSCharacter& Character)
{
    const UInventoryComponent* Inventory = Character.GetInventoryComponent();
    const AWeaponBase* Weapon = Inventory ? Inventory->GetCurrentWeapon() : nullptr;
    return Weapon && Weapon->IsReloading();
}

class FFPSSavedMove final : public FSavedMove_Character
{
public:
    uint8 IntentFlags = 0;
    uint32 ProfileRevision = 0;
    TWeakObjectPtr<AWeaponBase> Weapon;
    EMovementState StartState = EMovementState::State_Idle;
    float InitialCapsuleHalfHeight = 0.0f;
    bool bWasAiming = false;
    bool bWasReloading = false;

    virtual void Clear() override
    {
        FSavedMove_Character::Clear();
        IntentFlags = 0;
        ProfileRevision = 0;
        Weapon.Reset();
        StartState = EMovementState::State_Idle;
        InitialCapsuleHalfHeight = 0.0f;
        bWasAiming = false;
        bWasReloading = false;
    }

    virtual uint8 GetCompressedFlags() const override
    {
        return FSavedMove_Character::GetCompressedFlags() | IntentFlags;
    }

    virtual bool CanCombineWith(const FSavedMovePtr& NewMove, ACharacter* Character, float MaxDelta) const override
    {
        const FFPSSavedMove& Next = static_cast<const FFPSSavedMove&>(*NewMove.Get());
        return IntentFlags == Next.IntentFlags && ProfileRevision == Next.ProfileRevision &&
            Weapon == Next.Weapon && StartState == Next.StartState &&
            bWasAiming == Next.bWasAiming && bWasReloading == Next.bWasReloading &&
            FMath::IsNearlyEqual(InitialCapsuleHalfHeight, Next.InitialCapsuleHalfHeight) &&
            FSavedMove_Character::CanCombineWith(NewMove, Character, MaxDelta);
    }

    virtual void SetMoveFor(ACharacter* Character, float InDeltaTime, const FVector& NewAccel,
        FNetworkPredictionData_Client_Character& ClientData) override
    {
        FSavedMove_Character::SetMoveFor(Character, InDeltaTime, NewAccel, ClientData);
        CastChecked<UFPSMovementComponent>(Character->GetCharacterMovement())->CaptureMove(
            IntentFlags, ProfileRevision, Weapon, StartState);
        InitialCapsuleHalfHeight = Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
        const AFPSCharacter& FPSCharacter = *CastChecked<AFPSCharacter>(Character);
        bWasAiming = FPSCharacter.IsPlayerAiming();
        bWasReloading = IsReloading(FPSCharacter);
    }

    virtual void PrepMoveFor(ACharacter* Character) override
    {
        FSavedMove_Character::PrepMoveFor(Character);
        Character->GetCapsuleComponent()->SetCapsuleHalfHeight(InitialCapsuleHalfHeight, false);
        CastChecked<UFPSMovementComponent>(Character->GetCharacterMovement())->PrepReplay(Weapon.Get(), StartState, bWasAiming, bWasReloading);
    }
};

class FFPSClientPredictionData final : public FNetworkPredictionData_Client_Character
{
public:
    explicit FFPSClientPredictionData(const UCharacterMovementComponent& Movement)
        : FNetworkPredictionData_Client_Character(Movement)
    {
    }

    virtual FSavedMovePtr AllocateNewMove() override
    {
        return FSavedMovePtr(new FFPSSavedMove);
    }
};
}

void FFPSNetworkMoveData::ClientFillNetworkMoveData(const FSavedMove_Character& ClientMove, ENetworkMoveType MoveType)
{
    FCharacterNetworkMoveData::ClientFillNetworkMoveData(ClientMove, MoveType);
    ProfileRevision = static_cast<const FFPSSavedMove&>(ClientMove).ProfileRevision;
}

bool FFPSNetworkMoveData::Serialize(UCharacterMovementComponent& Movement, FArchive& Ar,
    UPackageMap* PackageMap, ENetworkMoveType MoveType)
{
    if (!FCharacterNetworkMoveData::Serialize(Movement, Ar, PackageMap, MoveType))
    {
        return false;
    }

    Ar.SerializeIntPacked(ProfileRevision);
    return !Ar.IsError();
}

FFPSNetworkMoveDataContainer::FFPSNetworkMoveDataContainer()
{
    NewMoveData = &Moves[0];
    PendingMoveData = &Moves[1];
    OldMoveData = &Moves[2];
}

UFPSMovementComponent::UFPSMovementComponent(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
    SetNetworkMoveDataContainer(MoveDataContainer);
}

float UFPSMovementComponent::GetMaxSpeed() const
{
    const float DefaultSpeed = Super::GetMaxSpeed();
    const AFPSCharacter* Character = Cast<AFPSCharacter>(CharacterOwner);
    if (!Character || (MovementMode != MOVE_Walking && MovementMode != MOVE_NavWalking &&
            MovementMode != MOVE_Falling))
    {
        return DefaultSpeed;
    }

    const EMovementState State = MoveState.IsSet() ? MoveState.GetValue() : Character->GetMovementState();
    bool bAim = Character->IsPlayerAiming();
    if (bReplayingMove && ReplayState.IsSet())
    {
        bAim = bReplayAiming;
    }
    else if (bProcessingNetworkMove)
    {
        bAim = (MoveFlags & FSavedMove_Character::FLAG_Custom_0) != 0 &&
            State != EMovementState::State_Slide && State != EMovementState::State_Vault &&
            (!Character->InventoryComponent || !Character->InventoryComponent->IsPerformingWeaponSwap());
    }
    const AWeaponBase* Weapon = bProcessingNetworkMove ? MoveWeapon.Get() : Character->MovementProfile.Weapon.Get();
    return Character->GetWeaponMovementSpeed(State, bAim, Weapon, DefaultSpeed);
}

FNetworkPredictionData_Client* UFPSMovementComponent::GetPredictionData_Client() const
{
    if (!ClientPredictionData)
    {
        UFPSMovementComponent* MutableThis = const_cast<UFPSMovementComponent*>(this);
        MutableThis->ClientPredictionData = new FFPSClientPredictionData(*this);
    }
    return ClientPredictionData;
}

void UFPSMovementComponent::CaptureMove(uint8& OutFlags, uint32& OutRevision,
    TWeakObjectPtr<AWeaponBase>& OutWeapon, EMovementState& OutState) const
{
    const AFPSCharacter* Character = CastChecked<AFPSCharacter>(CharacterOwner);
    OutFlags = Character->GetMovementInputFlags();
    OutRevision = Character->MovementProfile.Revision;
    OutWeapon = Character->MovementProfile.Weapon.Get();
    OutState = Character->GetMovementState();
}

void UFPSMovementComponent::PrepReplay(AWeaponBase* Weapon, EMovementState State,
    bool bWasAiming, bool bWasReloading)
{
    ReplayWeapon = Weapon;
    ReplayState = State;
    bReplayAiming = bWasAiming;
    bReplayReloading = bWasReloading;
}

void UFPSMovementComponent::MoveAutonomous(float ClientTimeStamp, float DeltaTime, uint8 CompressedFlags,
    const FVector& NewAccel)
{
    AFPSCharacter* Character = Cast<AFPSCharacter>(CharacterOwner);
    if (!Character)
    {
        Super::MoveAutonomous(ClientTimeStamp, DeltaTime, CompressedFlags, NewAccel);
        return;
    }

    bProcessingNetworkMove = true;
    bReplayingMove = !Character->HasAuthority();
    MoveFlags = CompressedFlags;
    if (bReplayingMove)
    {
        MoveWeapon = ReplayState.IsSet() ? ReplayWeapon.Get() : Character->MovementProfile.Weapon.Get();
    }
    else if (const FCharacterNetworkMoveData* Move = GetCurrentNetworkMoveData())
    {
        MoveWeapon = Character->SelectServerMovementProfile(static_cast<const FFPSNetworkMoveData*>(Move)->ProfileRevision);
    }
    else
    {
        MoveWeapon = Character->MovementProfile.Weapon.Get();
    }

    Super::MoveAutonomous(ClientTimeStamp, DeltaTime, CompressedFlags, NewAccel);
    if (bReplayingMove)
    {
        Character->ApplyMovementTuning(Character->GetMovementState());
    }
    bProcessingNetworkMove = false;
    bReplayingMove = false;
    MoveState.Reset();
    ReplayState.Reset();
    ReplayWeapon.Reset();
    MoveWeapon.Reset();
}

void UFPSMovementComponent::UpdateFromCompressedFlags(uint8 Flags)
{
    Super::UpdateFromCompressedFlags(Flags);
    if (AFPSCharacter* Character = Cast<AFPSCharacter>(CharacterOwner);
        Character && Character->HasAuthority() && !Character->IsLocallyControlled())
    {
        Character->ApplyServerMovementIntent(Flags);
    }
}

void UFPSMovementComponent::UpdateCharacterStateBeforeMovement(float DeltaSeconds)
{
    Super::UpdateCharacterStateBeforeMovement(DeltaSeconds);
    AFPSCharacter* Character = Cast<AFPSCharacter>(CharacterOwner);
    if (!Character || (!Character->HasAuthority() && !Character->IsLocallyControlled()))
    {
        return;
    }

    const uint8 Flags = bProcessingNetworkMove ? MoveFlags : Character->GetMovementInputFlags();
    const EMovementState PriorState = bReplayingMove && ReplayState.IsSet()
        ? ReplayState.GetValue() : Character->GetMovementState();
    const bool bReloading = bReplayingMove && ReplayState.IsSet() ? bReplayReloading : IsReloading(*Character);
    const EMovementState State = Character->ResolveMovementState(Flags, Acceleration, PriorState, bReloading);
    if (bProcessingNetworkMove)
    {
        MoveState = State;
    }

    if (bReplayingMove)
    {
        Character->ApplyMovementTuning(State);
    }
    else
    {
        Character->UpdateMovementState(State);
    }
    Character->UpdateMovementCapsule(State, DeltaSeconds);
}
