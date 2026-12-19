#include "Components/FPSMovementComponent.h"

#include "FPSCharacter.h"
#include "CollisionQueryParams.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "Serialization/Archive.h"

namespace
{
constexpr uint8 TraversalMode = 1;
constexpr uint8 JumpHeldIntent = 1 << 0;
constexpr uint8 ForwardIntent = 1 << 1;
constexpr float AirborneCatchWindow = 0.28f;
constexpr float RiseEnd = 0.32f;
constexpr float CrossEnd = 0.76f;
constexpr double FloorClearance = 2.2;

FVector TraversalForward(uint16 Yaw)
{
    return FRotator(0.0, FRotator::DecompressAxisFromShort(Yaw), 0.0).Vector();
}

void SerializeJumpState(FArchive& Ar, FFPSTraversalJumpState& JumpState)
{
    uint8 bActive = JumpState.IsActive();
    Ar.SerializeBits(&bActive, 1);
    if (bActive)
    {
        Ar << JumpState.JumpStartZ << JumpState.TimeSinceJumpPressed;
    }
    else if (Ar.IsLoading())
    {
        JumpState = {};
    }
}

bool IsVault(ETraversalType Type)
{
    return Type == ETraversalType::LowVault || Type == ETraversalType::MidVault;
}

FVector EvaluateTraversal(const FFPSTraversalPath& Path, float Alpha)
{
    const float Rise = FMath::SmoothStep(0.0f, RiseEnd, Alpha);
    const bool bVault = IsVault(Path.Type);
    const float Settle = FMath::SmoothStep(bVault ? CrossEnd : RiseEnd, 1.0f, Alpha);
    double Forward = Settle;
    if (bVault)
    {
        // Keep forward travel within capsule clearance until the feet are above the obstacle.
        Forward = Path.VaultLeadFraction * FMath::SmoothStep(0.0f, CrossEnd, Alpha)
            + (1.0 - Path.VaultLeadFraction - Path.VaultTailFraction) * FMath::SmoothStep(RiseEnd, CrossEnd, Alpha)
            + Path.VaultTailFraction * FMath::SmoothStep(RiseEnd, 1.0f, Alpha);
    }
    FVector Location = FMath::Lerp(Path.Start, Path.Target, Forward);
    Location.Z = FMath::Lerp(Path.Start.Z, Path.ApexZ, Rise) + (Path.Target.Z - Path.ApexZ) * Settle;
    return Location;
}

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
    uint8 TraversalIntent = 0;
    FFPSTraversalRequest TraversalRequest;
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
        TraversalIntent = 0;
        TraversalRequest = {};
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

    virtual bool IsImportantMove(const FSavedMovePtr& LastAckedMove) const override
    {
        const FFPSSavedMove* LastAcked = static_cast<const FFPSSavedMove*>(LastAckedMove.Get());
        return TraversalRequest.Id != 0 || (LastAcked && TraversalIntent != LastAcked->TraversalIntent) ||
            FSavedMove_Character::IsImportantMove(LastAckedMove);
    }

    virtual bool CanCombineWith(const FSavedMovePtr& NewMove, ACharacter* Character, float MaxDelta) const override
    {
        const FFPSSavedMove& Next = static_cast<const FFPSSavedMove&>(*NewMove.Get());
        // Preserve the simulation steps that establish and age a held jump.
        return TraversalRequest.Id == 0 && Next.TraversalRequest.Id == 0 &&
            TraversalIntent == Next.TraversalIntent && !(TraversalIntent & JumpHeldIntent) &&
            StartState != EMovementState::State_Vault && Next.StartState != EMovementState::State_Vault &&
            IntentFlags == Next.IntentFlags && ProfileRevision == Next.ProfileRevision &&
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
            NewAccel, IntentFlags, ProfileRevision, Weapon, StartState, TraversalIntent, TraversalRequest);
        InitialCapsuleHalfHeight = Character->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
        const AFPSCharacter& FPSCharacter = *CastChecked<AFPSCharacter>(Character);
        bWasAiming = FPSCharacter.IsPlayerAiming();
        bWasReloading = IsReloading(FPSCharacter);
    }

    virtual void PrepMoveFor(ACharacter* Character) override
    {
        FSavedMove_Character::PrepMoveFor(Character);
        CastChecked<UFPSMovementComponent>(Character->GetCharacterMovement())->PrepReplay(
            Weapon.Get(), StartState, bWasAiming, bWasReloading, TraversalIntent, TraversalRequest,
            InitialCapsuleHalfHeight);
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
    const FFPSSavedMove& Move = static_cast<const FFPSSavedMove&>(ClientMove);
    ProfileRevision = Move.ProfileRevision;
    TraversalIntent = Move.TraversalIntent;
    TraversalRequest = Move.TraversalRequest;
}

bool FFPSNetworkMoveData::Serialize(UCharacterMovementComponent& Movement, FArchive& Ar,
    UPackageMap* PackageMap, ENetworkMoveType MoveType)
{
    if (!FCharacterNetworkMoveData::Serialize(Movement, Ar, PackageMap, MoveType))
    {
        return false;
    }

    Ar.SerializeIntPacked(ProfileRevision);
    Ar.SerializeBits(&TraversalIntent, 2);
    Ar.SerializeIntPacked(TraversalRequest.Id);
    if (TraversalRequest.Id != 0)
    {
        Ar << TraversalRequest.Yaw << TraversalRequest.EntryHorizontalSpeed << TraversalRequest.EntryForwardSpeed;
        SerializeJumpState(Ar, TraversalRequest.AirborneCatch);
    }
    else if (Ar.IsLoading())
    {
        TraversalRequest = {};
    }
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
    SetMoveResponseDataContainer(MoveResponse);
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

void UFPSMovementComponent::CaptureMove(const FVector& NewAccel, uint8& OutFlags, uint32& OutRevision,
    TWeakObjectPtr<AWeaponBase>& OutWeapon, EMovementState& OutState, uint8& OutTraversalIntent,
    FFPSTraversalRequest& OutTraversalRequest)
{
    const AFPSCharacter* Character = CastChecked<AFPSCharacter>(CharacterOwner);
    MoveTraversalIntent = GetLocalTraversalIntent(NewAccel);
    if (IsFalling() && JumpState.TimeSinceJumpPressed > 0.0f && !HasTraversalLock())
    {
        TryQueueTraversal(NewAccel);
    }
    OutFlags = Character->GetMovementInputFlags();
    OutRevision = Character->MovementProfile.Revision;
    OutWeapon = Character->MovementProfile.Weapon.Get();
    OutState = Character->GetMovementState();
    OutTraversalIntent = MoveTraversalIntent;
    OutTraversalRequest = QueuedTraversal;
}

void UFPSMovementComponent::PrepReplay(AWeaponBase* Weapon, EMovementState State,
    bool bWasAiming, bool bWasReloading, uint8 TraversalIntent, const FFPSTraversalRequest& TraversalRequest,
    float SavedCapsuleHalfHeight)
{
    MoveTraversalIntent = TraversalIntent;
    MoveTraversalRequest = TraversalRequest;
    // A corrected traversal owns its capsule and progress across the replay.
    if (!Path.IsActive() && State != EMovementState::State_Vault)
    {
        CharacterOwner->GetCapsuleComponent()->SetCapsuleHalfHeight(SavedCapsuleHalfHeight, false);
    }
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
        const FFPSNetworkMoveData& FPSMove = *static_cast<const FFPSNetworkMoveData*>(Move);
        MoveWeapon = Character->SelectServerMovementProfile(FPSMove.ProfileRevision);
        MoveTraversalIntent = FPSMove.TraversalIntent;
        MoveTraversalRequest = FPSMove.TraversalRequest;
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
    MoveTraversalIntent = 0;
    MoveTraversalRequest = {};
    MoveState.Reset();
    ReplayState.Reset();
    ReplayWeapon.Reset();
    MoveWeapon.Reset();
}

void UFPSMovementComponent::ControlledCharacterMove(const FVector& InputVector, float DeltaSeconds)
{
    if (Cast<AFPSCharacter>(CharacterOwner))
    {
        MoveTraversalIntent = GetLocalTraversalIntent(InputVector);
        if (CharacterOwner->HasAuthority() && IsFalling() && JumpState.IsActive() && !HasTraversalLock())
        {
            TryQueueTraversal(InputVector);
        }
    }
    Super::ControlledCharacterMove(InputVector, DeltaSeconds);
}

bool UFPSMovementComponent::DoJump(bool bReplayingMoves, float DeltaTime)
{
    const AFPSCharacter* Character = Cast<AFPSCharacter>(CharacterOwner);
    const bool bHeld = bProcessingNetworkMove ? (MoveTraversalIntent & JumpHeldIntent) != 0
        : Character && Character->bJumpHeld;
    const bool bGrounded = bHeld && IsMovingOnGround();
    const double StartZ = bGrounded ? GetGroundReferenceZ(GetActorFeetLocation().Z) : 0.0;
    if (!Super::DoJump(bReplayingMoves, DeltaTime))
    {
        return false;
    }
    if (bGrounded)
    {
        JumpState = {StartZ, 0.0f};
    }
    return true;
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

    if (!(MoveTraversalIntent & JumpHeldIntent) || !IsFalling())
    {
        JumpState = {};
    }

    if (bProcessingNetworkMove)
    {
        ConsumeTraversalRequest(MoveTraversalRequest);
    }
    else if (QueuedTraversal.Id != 0)
    {
        const FFPSTraversalRequest Request = QueuedTraversal;
        QueuedTraversal = {};
        ConsumeTraversalRequest(Request);
    }

    if (JumpState.IsActive())
    {
        JumpState.TimeSinceJumpPressed += DeltaSeconds;
        if (JumpState.TimeSinceJumpPressed > AirborneCatchWindow)
        {
            JumpState = {};
        }
    }

    if (Path.IsActive())
    {
        MoveState = EMovementState::State_Vault;
        Character->ApplyMovementTuning(EMovementState::State_Vault);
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

uint8 UFPSMovementComponent::GetLocalTraversalIntent(const FVector& Input) const
{
    const AFPSCharacter* Character = CastChecked<AFPSCharacter>(CharacterOwner);
    return (Character->bJumpHeld ? JumpHeldIntent : 0) |
        (Character->GetTraversalForwardInput(Input) > 0.1f ? ForwardIntent : 0);
}

double UFPSMovementComponent::GetGroundReferenceZ(double CapsuleBottomZ) const
{
    return CurrentFloor.IsWalkableFloor() ? CapsuleBottomZ - CurrentFloor.GetDistanceToFloor() : CapsuleBottomZ;
}

bool UFPSMovementComponent::TryQueueTraversal(const FVector& Input)
{
    if (HasTraversalLock())
    {
        return true;
    }
    constexpr uint8 TraversalIntent = JumpHeldIntent | ForwardIntent;
    if ((GetLocalTraversalIntent(Input) & TraversalIntent) != TraversalIntent)
    {
        return false;
    }

    FFPSTraversalRequest Request;
    Request.Yaw = FRotator::CompressAxisToShort(CharacterOwner->GetBaseAimRotation().Yaw);
    Request.EntryHorizontalSpeed = Velocity.Size2D();
    Request.EntryForwardSpeed = FVector::DotProduct(Velocity, TraversalForward(Request.Yaw));
    if (IsFalling())
    {
        Request.AirborneCatch = JumpState;
    }

    FFPSTraversalPath Candidate;
    if (!FindTraversalPath(Request, Candidate))
    {
        return false;
    }

    Request.Id = ++NextRequestId;
    QueuedTraversal = Request;
    return true;
}

bool UFPSMovementComponent::FindTraversalPath(const FFPSTraversalRequest& Request, FFPSTraversalPath& OutPath) const
{
    const AFPSCharacter* Character = CastChecked<AFPSCharacter>(CharacterOwner);
    const bool bAirborne = IsFalling();
    if (!UpdatedComponent || !Character->bCanVault || (!IsMovingOnGround() && !bAirborne) ||
        (Character->HealthComponent && Character->HealthComponent->GetHealth() <= 0.0f) ||
        (Character->InventoryComponent && Character->InventoryComponent->IsPerformingWeaponSwap()) ||
        bAirborne != Request.AirborneCatch.IsActive() ||
        (bAirborne && (!JumpState.IsActive() || JumpState.TimeSinceJumpPressed > AirborneCatchWindow ||
            Request.AirborneCatch.TimeSinceJumpPressed > AirborneCatchWindow ||
            !FMath::IsFinite(Request.AirborneCatch.JumpStartZ) || Velocity.Z <= -100.0f)))
    {
        return false;
    }

    const FVector Forward = TraversalForward(Request.Yaw);
    const UCapsuleComponent* Capsule = Character->GetCapsuleComponent();
    const FVector Center = Capsule->GetComponentLocation();
    const double Radius = Capsule->GetScaledCapsuleRadius();
    const double HalfHeight = Character->DefaultCapsuleHalfHeight * Capsule->GetShapeScale();
    const double CapsuleBottomZ = Center.Z - Capsule->GetScaledCapsuleHalfHeight();
    const FVector Start(Center.X, Center.Y, CapsuleBottomZ + HalfHeight);
    const ECollisionChannel Channel = Capsule->GetCollisionObjectType();
    const FCollisionResponseParams Responses(Capsule->GetCollisionResponseToChannels());
    const FCollisionQueryParams Query(SCENE_QUERY_STAT(FPSTraversal), false, Character);
    UWorld* World = GetWorld();

    const double MinGroundedHeight = FMath::Max(60.0f, MinTraversalHeight);
    const double ReferenceZ = bAirborne ? JumpState.JumpStartZ : GetGroundReferenceZ(CapsuleBottomZ);
    const double ProbeReferenceZ = bAirborne ? CapsuleBottomZ : ReferenceZ;
    const double MinHeight = bAirborne ? FMath::Max(25.0f, MinAirborneTraversalHeight) : MinGroundedHeight;
    const double MaxHeight = FMath::Min(135.0f, MaxTraversalHeight);
    const float Reach = TraversalReach + FMath::Clamp(Request.EntryForwardSpeed * 0.06f, 0.0f,
        FMath::Max(0.0f, MaxTraversalReach - TraversalReach));
    // Keep the probe on the capsule centerline so it starts clear at wall contact.
    const FVector FaceStart(Center.X, Center.Y, CapsuleBottomZ + MinHeight * 0.5);
    const FCollisionShape FaceShape = FCollisionShape::MakeSphere(static_cast<float>(FMath::Min(3.0, MinHeight * 0.25)));
    FHitResult Face;
    if (!World->SweepSingleByChannel(Face, FaceStart, FaceStart + Forward * (Radius + Reach),
            FQuat::Identity, Channel, FaceShape, Query, Responses) || !Face.IsValidBlockingHit() ||
        FVector::DotProduct(-Face.ImpactNormal.GetSafeNormal2D(), Forward) < 0.55f ||
        FMath::Abs(Face.ImpactNormal.Z) > 0.5 ||
        Cast<APawn>(Face.GetActor()))
    {
        return false;
    }

    const FVector Edge = Face.ImpactPoint;
    const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
    auto ProbeDown = [&](FVector Point, double FromZ, double ToZ, FHitResult& Hit)
    {
        Point.Z = FromZ;
        return World->LineTraceSingleByChannel(Hit, Point, FVector(Point.X, Point.Y, ToZ), Channel, Query, Responses) &&
            IsWalkable(Hit) && !Cast<APawn>(Hit.GetActor());
    };

    constexpr double EdgeInset = 1.0;
    constexpr double TopTolerance = 4.0;
    FHitResult Top;
    if (!ProbeDown(Edge + Forward * EdgeInset, ProbeReferenceZ + MaxHeight + TopTolerance,
            ProbeReferenceZ + MinHeight - TopTolerance, Top))
    {
        return false;
    }
    const double TopZ = Top.ImpactPoint.Z;
    const double Height = TopZ - ProbeReferenceZ;
    const double TakeoffHeight = TopZ - ReferenceZ;
    if (Height < MinHeight || Height > MaxHeight || TakeoffHeight < MinGroundedHeight ||
        (bAirborne && TopZ - Request.AirborneCatch.JumpStartZ < MinGroundedHeight))
    {
        return false;
    }
    const bool bLow = TakeoffHeight <= MaxLowTraversalHeight;
    if (!bLow && TakeoffHeight < MinMidTraversalHeight)
    {
        return false;
    }

    auto HasTop = [&](double Depth)
    {
        FHitResult Hit;
        return ProbeDown(Edge + Forward * Depth, TopZ + TopTolerance, TopZ - TopTolerance, Hit);
    };

    // Sample continuous support along the direction of travel, then refine the
    // first edge so the thin-obstacle cutoff and landing offset use the same depth.
    double SupportedDepth = EdgeInset;
    double FirstGap = 0.0;
    const double ScanLimit = FMath::Max<double>(MinMantleDepth, MaxVaultDepth) + EdgeInset;
    const int32 ProbeCount = FMath::Clamp(FMath::CeilToInt((ScanLimit - EdgeInset) / 5.0), 1, 128);
    for (int32 Index = 1; Index <= ProbeCount; ++Index)
    {
        const double Depth = FMath::Lerp(EdgeInset, ScanLimit, static_cast<double>(Index) / ProbeCount);
        if (!HasTop(Depth))
        {
            FirstGap = Depth;
            break;
        }
        SupportedDepth = Depth;
    }
    if (FirstGap > 0.0)
    {
        for (int32 Index = 0; Index < 8; ++Index)
        {
            const double Midpoint = (SupportedDepth + FirstGap) * 0.5;
            if (HasTop(Midpoint))
            {
                SupportedDepth = Midpoint;
            }
            else
            {
                FirstGap = Midpoint;
            }
        }
    }

    const FCollisionShape StandingShape = FCollisionShape::MakeCapsule(Radius, HalfHeight);
    const FQuat Rotation = Capsule->GetComponentQuat();
    const double ApexZ = TopZ + HalfHeight + TopTolerance;
    const FVector AboveStart(Start.X, Start.Y, ApexZ);
    FHitResult Block;
    if (World->OverlapBlockingTestByChannel(Start, Rotation, Channel, StandingShape, Query, Responses) ||
        World->SweepSingleByChannel(Block, Start, AboveStart, Rotation, Channel, StandingShape, Query, Responses))
    {
        return false;
    }

    auto TryLanding = [&](const FHitResult& Floor, ETraversalType Type, float Duration)
    {
        const FVector Ground = Floor.ImpactPoint;
        FHitResult Support;
        const FVector SupportOffsets[] = {Right * (Radius * 0.4), -Right * (Radius * 0.4),
            Forward * FMath::Min(Radius * 0.4, MinMantleDepth * 0.25),
            -Forward * FMath::Min(Radius * 0.4, MinMantleDepth * 0.25)};
        for (const FVector& Offset : SupportOffsets)
        {
            if (!ProbeDown(Ground + Offset, Ground.Z + TopTolerance, Ground.Z - TopTolerance, Support))
            {
                return false;
            }
        }

        const FVector Target = Ground + FVector(0.0, 0.0, HalfHeight + FloorClearance);
        const FVector AboveTarget(Target.X, Target.Y, ApexZ);
        if (World->OverlapBlockingTestByChannel(Target, Rotation, Channel, StandingShape, Query, Responses) ||
            World->SweepSingleByChannel(Block, AboveStart, AboveTarget, Rotation, Channel, StandingShape, Query, Responses) ||
            World->SweepSingleByChannel(Block, AboveTarget, Target, Rotation, Channel, StandingShape, Query, Responses))
        {
            return false;
        }

        OutPath.Type = Type;
        OutPath.Start = Start;
        OutPath.Target = Target;
        OutPath.ApexZ = ApexZ;
        if (IsVault(Type))
        {
            const double Distance = FVector::DotProduct(Target - Start, Forward);
            const double Lead = FMath::Max(0.0, FVector::DotProduct(Edge - Start, Forward) - Radius - EdgeInset);
            const double Tail = FMath::Max(0.0, FVector::DotProduct(Target - Edge, Forward) - FirstGap - Radius);
            OutPath.VaultLeadFraction = Lead / Distance;
            OutPath.VaultTailFraction = Tail / Distance;
        }
        OutPath.Duration = FMath::Clamp(Duration, 0.05f, 2.0f);
        return true;
    };

    FHitResult Floor;
    constexpr double MinVaultDrop = 12.0;
    if (FirstGap > 0.0 && SupportedDepth <= MaxVaultDepth && !HasTop(MaxVaultDepth + UE_KINDA_SMALL_NUMBER))
    {
        // The extra landing clearance lets the capsule keep moving forward as it descends.
        const double LandingClearances[] = {14.0, EdgeInset};
        for (const double Clearance : LandingClearances)
        {
            if (ProbeDown(Edge + Forward * (FirstGap + Radius + Clearance), TopZ + TopTolerance,
                    TopZ - MaxVaultDrop, Floor) && TopZ - Floor.ImpactPoint.Z >= MinVaultDrop &&
                TryLanding(Floor, bLow ? ETraversalType::LowVault : ETraversalType::MidVault,
                    bLow ? LowVaultDuration : MidVaultDuration))
            {
                return true;
            }
        }
    }

    return (FirstGap == 0.0 || FirstGap >= MinMantleDepth) && HasTop(MinMantleDepth) &&
        ProbeDown(Edge + Forward * (MinMantleDepth * 0.5), TopZ + TopTolerance, TopZ - TopTolerance, Floor) &&
        TryLanding(Floor, bLow ? ETraversalType::LowMantle : ETraversalType::MidMantle,
            bLow ? LowMantleDuration : MidMantleDuration);
}

void UFPSMovementComponent::ConsumeTraversalRequest(const FFPSTraversalRequest& Request)
{
    if (Request.Id == 0 || Request.Id <= LastRequestId)
    {
        return;
    }
    LastRequestId = Request.Id;

    const bool bRemoteAuthority = CharacterOwner->HasAuthority() && !CharacterOwner->IsLocallyControlled();
    const double AimYaw = CharacterOwner->GetBaseAimRotation().Yaw;
    constexpr uint8 RequiredIntent = JumpHeldIntent | ForwardIntent;
    constexpr float EntrySpeedTolerance = 30.0f;
    const float ObservedEntrySpeed = Velocity.Size2D();
    const float ObservedForwardSpeed = FVector::DotProduct(Velocity, TraversalForward(Request.Yaw));
    const bool bValidRemoteRequest =
        FMath::Abs(FMath::FindDeltaAngleDegrees(AimYaw, FRotator::DecompressAxisFromShort(Request.Yaw))) <= 45.0f &&
        FMath::IsNearlyEqual(Request.EntryHorizontalSpeed, ObservedEntrySpeed, EntrySpeedTolerance) &&
        FMath::IsNearlyEqual(Request.EntryForwardSpeed, ObservedForwardSpeed, EntrySpeedTolerance);
    FFPSTraversalPath Candidate;
    if (Path.IsActive() || (MoveTraversalIntent & RequiredIntent) != RequiredIntent ||
        !FMath::IsFinite(Request.EntryHorizontalSpeed) || Request.EntryHorizontalSpeed < 0.0f ||
        !FMath::IsFinite(Request.EntryForwardSpeed) ||
        (bRemoteAuthority && !bValidRemoteRequest) || !FindTraversalPath(Request, Candidate))
    {
        if (bRemoteAuthority)
        {
            GetPredictionData_Server_Character()->bForceClientUpdate = true;
        }
        else if (!bReplayingMove && !Path.IsActive() && IsMovingOnGround() && (MoveTraversalIntent & JumpHeldIntent))
        {
            CharacterOwner->ACharacter::Jump();
        }
        return;
    }

    AFPSCharacter* Character = CastChecked<AFPSCharacter>(CharacterOwner);
    FHitResult Hit;
    const FVector StandDelta = Candidate.Start - UpdatedComponent->GetComponentLocation();
    if (!StandDelta.IsNearlyZero())
    {
        SafeMoveUpdatedComponent(StandDelta, UpdatedComponent->GetComponentQuat(), true, Hit);
        if (Hit.bBlockingHit)
        {
            if (bRemoteAuthority)
            {
                GetPredictionData_Server_Character()->bForceClientUpdate = true;
            }
            return;
        }
    }
    Character->GetCapsuleComponent()->SetCapsuleHalfHeight(Character->DefaultCapsuleHalfHeight, true);
    Character->ACharacter::StopJumping();
    JumpState = {};
    Velocity = FVector::ZeroVector;
    Candidate.RequestId = Request.Id;
    Candidate.EntryHorizontalSpeed = Request.EntryHorizontalSpeed;
    Candidate.Yaw = Request.Yaw;
    Path = Candidate;
    SetMovementMode(MOVE_Custom, TraversalMode);
    if (Character->HasAuthority() && Path.IsActive())
    {
        // A server-side watchdog also releases the lock if client moves stop arriving.
        GetWorld()->GetTimerManager().SetTimer(TraversalTimeout, this, &UFPSMovementComponent::AbortTraversal,
            Path.Duration + 0.5f, false);
    }
    if (!bReplayInProgress)
    {
        SyncTraversalState();
    }
}

void UFPSMovementComponent::PhysCustom(float DeltaTime, int32 Iterations)
{
    if (CustomMovementMode != TraversalMode)
    {
        Super::PhysCustom(DeltaTime, Iterations);
        return;
    }
    if (CharacterOwner->GetLocalRole() == ROLE_SimulatedProxy || DeltaTime < MIN_TICK_TIME)
    {
        return;
    }
    if (!Path.IsActive())
    {
        SetMovementMode(MOVE_Falling);
        StartNewPhysics(DeltaTime, Iterations);
        return;
    }

    const float EndTime = FMath::Min(Path.Elapsed + DeltaTime, Path.Duration);
    const float Times[] = {Path.Duration * RiseEnd, Path.Duration * CrossEnd, Path.Duration};
    const float MaxSweepTime = Path.Duration / 16.0f;

    const FVector OldLocation = UpdatedComponent->GetComponentLocation();
    float SimulatedTime = 0.0f;
    for (const float PhaseEnd : Times)
    {
        const float PhaseLimit = FMath::Min(PhaseEnd, EndTime);
        while (Path.Elapsed < PhaseLimit)
        {
            const float StepEnd = FMath::Min(Path.Elapsed + MaxSweepTime, PhaseLimit);
            const FVector Goal = EvaluateTraversal(Path, StepEnd / Path.Duration);
            const float StepTime = StepEnd - Path.Elapsed;
            FHitResult Hit;
            SafeMoveUpdatedComponent(Goal - UpdatedComponent->GetComponentLocation(),
                UpdatedComponent->GetComponentQuat(), true, Hit);
            if (!Path.IsActive() || !HasValidData())
            {
                return;
            }
            if (Hit.bBlockingHit)
            {
                Velocity = FVector::ZeroVector;
                SetMovementMode(MOVE_Falling);
                StartNewPhysics(DeltaTime - SimulatedTime - StepTime * Hit.Time, Iterations + 1);
                return;
            }
            SimulatedTime += StepTime;
            Path.Elapsed = StepEnd;
        }
    }

    if (Path.Elapsed >= Path.Duration)
    {
        FinishTraversal();
        StartNewPhysics(DeltaTime - SimulatedTime, Iterations + 1);
    }
    else
    {
        Velocity = (UpdatedComponent->GetComponentLocation() - OldLocation) / DeltaTime;
    }
}

void UFPSMovementComponent::FinishTraversal()
{
    const AFPSCharacter* Character = CastChecked<AFPSCharacter>(CharacterOwner);
    const AWeaponBase* Weapon = bProcessingNetworkMove ? MoveWeapon.Get() : Character->MovementProfile.Weapon.Get();
    const float WalkSpeed = Character->GetWeaponMovementSpeed(EMovementState::State_Walk, false, Weapon, MaxWalkSpeed);
    const float SprintSpeed = Character->GetWeaponMovementSpeed(EMovementState::State_Sprint, false, Weapon, WalkSpeed);
    const float MinExitSpeed = WalkSpeed * 0.70f;
    const float MaxExitSpeed = FMath::Max(MinExitSpeed, SprintSpeed);
    const float ExitSpeed = (MoveTraversalIntent & ForwardIntent)
        ? FMath::Clamp(Path.EntryHorizontalSpeed * 0.85f, MinExitSpeed, MaxExitSpeed)
        : FMath::Min(Path.EntryHorizontalSpeed * 0.35f, MaxExitSpeed * 0.5f);

    FFindFloorResult Floor;
    FindFloor(UpdatedComponent->GetComponentLocation(), Floor, false, nullptr);
    const bool bGrounded = Floor.IsWalkableFloor() && Floor.GetDistanceToFloor() <= MAX_FLOOR_DIST;
    Velocity = TraversalForward(Path.Yaw) * ExitSpeed;
    if (!bGrounded && IsVault(Path.Type))
    {
        Velocity.Z = -45.0f;
    }
    SetMovementMode(bGrounded ? MOVE_Walking : MOVE_Falling);
}

void UFPSMovementComponent::OnMovementModeChanged(EMovementMode PreviousMode, uint8 PreviousCustomMode)
{
    Super::OnMovementModeChanged(PreviousMode, PreviousCustomMode);
    if (!bApplyingCorrection && !IsFalling())
    {
        JumpState = {};
    }
    if (!bApplyingCorrection && PreviousMode == MOVE_Custom && PreviousCustomMode == TraversalMode &&
        (MovementMode != MOVE_Custom || CustomMovementMode != TraversalMode))
    {
        if (TraversalTimeout.IsValid())
        {
            GetWorld()->GetTimerManager().ClearTimer(TraversalTimeout);
        }
        Path = {};
        MoveState.Reset();
        if (!bReplayInProgress && CharacterOwner && CharacterOwner->GetLocalRole() != ROLE_SimulatedProxy)
        {
            SyncTraversalState();
        }
    }
}

void UFPSMovementComponent::AbortTraversal()
{
    if (Path.IsActive())
    {
        Velocity = FVector::ZeroVector;
        SetMovementMode(MOVE_Falling);
        if (!CharacterOwner->IsLocallyControlled())
        {
            GetPredictionData_Server_Character()->bForceClientUpdate = true;
        }
    }
}

void UFPSMovementComponent::SyncTraversalState()
{
    AFPSCharacter* Character = CastChecked<AFPSCharacter>(CharacterOwner);
    Character->ApplyTraversalState(Path);
}

void UFPSMovementComponent::ServerMoveHandleClientError(float ClientTimeStamp, float DeltaTime,
    const FVector& Accel, const FVector& RelativeClientLocation, UPrimitiveComponent* ClientMovementBase,
    FName ClientBaseBoneName, uint8 ClientMovementMode)
{
    Super::ServerMoveHandleClientError(ClientTimeStamp, DeltaTime, Accel, RelativeClientLocation,
        ClientMovementBase, ClientBaseBoneName, ClientMovementMode);
    const FClientAdjustment& Adjustment = GetPredictionData_Server_Character()->PendingAdjustment;
    if (!Adjustment.bAckGoodMove && Adjustment.TimeStamp == ClientTimeStamp)
    {
        ServerCorrection.Path = Path;
        ServerCorrection.JumpState = JumpState;
        ServerCorrection.LastRequestId = LastRequestId;
        ServerCorrection.CapsuleHalfHeight = CharacterOwner->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
    }
}

void FFPSMoveResponseData::ServerFillResponseData(const UCharacterMovementComponent& Movement,
    const FClientAdjustment& PendingAdjustment)
{
    FCharacterMoveResponseDataContainer::ServerFillResponseData(Movement, PendingAdjustment);
    const FFPSMoveResponseData& Correction = CastChecked<UFPSMovementComponent>(&Movement)->ServerCorrection;
    Path = Correction.Path;
    JumpState = Correction.JumpState;
    LastRequestId = Correction.LastRequestId;
    CapsuleHalfHeight = Correction.CapsuleHalfHeight;
}

bool FFPSMoveResponseData::Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* PackageMap)
{
    if (!FCharacterMoveResponseDataContainer::Serialize(Movement, Ar, PackageMap))
    {
        return false;
    }
    if (IsCorrection())
    {
        Ar.SerializeIntPacked(LastRequestId);
        Ar << CapsuleHalfHeight;
        SerializeJumpState(Ar, JumpState);
        uint8 Type = static_cast<uint8>(Path.Type);
        Ar.SerializeBits(&Type, 3);
        if (Ar.IsLoading())
        {
            Path = {};
            Path.Type = static_cast<ETraversalType>(Type);
        }
        if (Path.IsActive())
        {
            Ar.SerializeIntPacked(Path.RequestId);
            Ar << Path.Start << Path.Target << Path.ApexZ << Path.VaultLeadFraction << Path.VaultTailFraction
                << Path.EntryHorizontalSpeed << Path.Yaw << Path.Duration << Path.Elapsed;
        }
    }
    return !Ar.IsError();
}

void UFPSMovementComponent::ClientHandleMoveResponse(const FCharacterMoveResponseDataContainer& Response)
{
    TGuardValue<bool> ApplyingCorrection(bApplyingCorrection, Response.IsCorrection());
    TGuardValue<const FFPSMoveResponseData*> ResponseScope(IncomingResponse,
        static_cast<const FFPSMoveResponseData*>(&Response));
    Super::ClientHandleMoveResponse(Response);
}

void UFPSMovementComponent::OnClientCorrectionReceived(FNetworkPredictionData_Client_Character& ClientData,
    float TimeStamp, FVector NewLocation, FVector NewVelocity, UPrimitiveComponent* NewBase,
    FName NewBaseBoneName, bool bHasBase, bool bBaseRelativePosition, uint8 ServerMovementMode,
    FVector ServerGravityDirection)
{
    Super::OnClientCorrectionReceived(ClientData, TimeStamp, NewLocation, NewVelocity, NewBase,
        NewBaseBoneName, bHasBase, bBaseRelativePosition, ServerMovementMode, ServerGravityDirection);
    if (IncomingResponse)
    {
        Path = IncomingResponse->Path;
        JumpState = IncomingResponse->JumpState;
        LastRequestId = IncomingResponse->LastRequestId;
        CharacterOwner->GetCapsuleComponent()->SetCapsuleHalfHeight(IncomingResponse->CapsuleHalfHeight, false);
    }
}

bool UFPSMovementComponent::ClientUpdatePositionAfterServerUpdate()
{
    const bool bWasCorrected = GetPredictionData_Client_Character()->bUpdatePosition;
    TGuardValue<bool> ReplayScope(bReplayInProgress, true);
    const bool bReplayed = Super::ClientUpdatePositionAfterServerUpdate();
    if (bWasCorrected)
    {
        SyncTraversalState();
    }
    return bReplayed;
}
