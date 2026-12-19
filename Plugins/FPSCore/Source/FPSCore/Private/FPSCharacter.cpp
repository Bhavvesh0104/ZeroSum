// Copyright 2022 Ellie Kelemen. All Rights Reserved.

#include "FPSCharacter.h"
#include "DrawDebugHelpers.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "EnhancedPlayerInput.h"
#include "FPSCharacterController.h"
#include "WeaponBase.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InventoryComponent.h"
#include "Components/FPSMovementComponent.h"
#include "Net/UnrealNetwork.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/Engine.h"
#include "TimerManager.h"
#include "Engine/LocalPlayer.h"
#include "Math/UnrealMathUtility.h"
// ReSharper disable once CppUnusedIncludeDirective
#include "EnhancedInputSubsystems.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/GameStateBase.h"
#include "Engine/World.h"
#include "GameFramework/InputSettings.h"
#include "Kismet/KismetMathLibrary.h"

// Sets default values
AFPSCharacter::AFPSCharacter(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer.SetDefaultSubobjectClass<UFPSMovementComponent>(ACharacter::CharacterMovementComponentName))
{
    // Set this character to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
    PrimaryActorTick.bCanEverTick = true;

    // Spawn Pivot and attach to Capsule
    PivotComponent = CreateDefaultSubobject<USceneComponent>(TEXT("PivotComp"));
    PivotComponent->SetupAttachment(GetCapsuleComponent());

    // Spawn Hands and attach to Pivot (Restored original identifier)
    HandsMeshComp = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MeshComp"));
    HandsMeshComp->CastShadow = false;
    HandsMeshComp->bOnlyOwnerSee = true;
    HandsMeshComp->SetupAttachment(PivotComponent);

    // Spawn Camera and attach to the "head" bone of the Hands (Restored original identifier)
    CameraComponent = CreateDefaultSubobject<UCameraComponent>(TEXT("CameraComp"));
    CameraComponent->SetupAttachment(HandsMeshComp, FName("head"));
    CameraComponent->bUsePawnControlRotation = false;

    // Spawning the FPS third person mesh component and attaching it to the capsule component
    ThirdPersonMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("ThirdPersonMesh"));
    ThirdPersonMesh->CastShadow = true;
    ThirdPersonMesh->bOwnerNoSee = true;
    ThirdPersonMesh->AttachToComponent(GetCapsuleComponent(), FAttachmentTransformRules::KeepRelativeTransform);

    // FORCE COLLISION OVERRIDE
    ThirdPersonMesh->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    ThirdPersonMesh->SetCollisionResponseToChannel(ECC_GameTraceChannel1, ECR_Block);
    
    // FORCE CAPSULE PASS-THROUGH
    GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_GameTraceChannel1, ECR_Ignore);

    // Spawning the FPS shadow mesh component and attaching it to the capsule component
    ShadowMesh = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("ShadowMesh"));
    ShadowMesh->CastShadow = true;
    ShadowMesh->bOnlyOwnerSee = true;
    ShadowMesh->bRenderInMainPass = false;
    ShadowMesh->bRenderInDepthPass = true;
    ShadowMesh->AttachToComponent(GetCapsuleComponent(), FAttachmentTransformRules::KeepRelativeTransform);

}

// Called when the game starts or when spawned
void AFPSCharacter::BeginPlay()
{
    Super::BeginPlay();

    if (AFPSCharacterController *PlayerController = Cast<AFPSCharacterController>(GetController()))
    {
        SetOwner(PlayerController);
    }

    ApplyMovementTuning(MovementState);

    // Capture the starting Z-height of the Pivot (e.g. 64.0) 
    DefaultCameraOffset = PivotComponent->GetRelativeLocation().Z;
    CurrentCameraOffset = DefaultCameraOffset;

    // Obtaining our health component
    if (UHealthComponent *HealthComp = FindComponentByClass<UHealthComponent>())
    {
        HealthComponent = HealthComp;
    }

    DefaultCapsuleHalfHeight = GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight();
    CrouchedCameraHeightDelta = CrouchedCapsuleHalfHeight - DefaultCapsuleHalfHeight;

    if (UInventoryComponent *InventoryComp = FindComponentByClass<UInventoryComponent>())
    {
        InventoryComponent = InventoryComp;
        if (AWeaponBase *CurrentWeapon = InventoryComponent->GetCurrentWeapon())
        {
            CurrentWeapon->SetTPAttachment();
            RefreshWeaponMovementProfile();
        }
    }

    bTraversalPresentationReady = true;
    OnRep_TraversalState();
}

void AFPSCharacter::PawnClientRestart()
{
    Super::PawnClientRestart();

    // Make sure that we have a valid PlayerController.
    if (const AFPSCharacterController *PlayerController = Cast<AFPSCharacterController>(GetController()))
    {
        // Get the Enhanced Input Local Player Subsystem from the Local Player related to our Player Controller.
        if (UEnhancedInputLocalPlayerSubsystem *Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PlayerController->GetLocalPlayer()))
        {
            // PawnClientRestart can run more than once in an Actor's lifetime, so start by clearing out any leftover mappings.
            Subsystem->ClearAllMappings();

            // Add each mapping context, along with their priority values. Higher values outprioritize lower values.
            Subsystem->AddMappingContext(BaseMappingContext, BaseMappingPriority);
        }
    }
}

float AFPSCharacter::GetTraversalForwardInput(const FVector& Input) const
{
    // Jump and Move actions can be dispatched in either order.
    if (const APlayerController* PC = Cast<APlayerController>(GetController()))
    {
        if (const UEnhancedPlayerInput* PlayerInput = Cast<UEnhancedPlayerInput>(PC->PlayerInput.Get());
            PlayerInput && MovementAction)
        {
            return PlayerInput->GetActionValue(MovementAction)[1];
        }
    }
    return FVector::DotProduct(Input.GetClampedToMaxSize(1.0), GetActorForwardVector());
}

void AFPSCharacter::Jump()
{
    if (bJumpHeld)
    {
        return;
    }
    bJumpHeld = true;
    UFPSMovementComponent* Movement = CastChecked<UFPSMovementComponent>(GetCharacterMovement());
    if (Movement->TryQueueTraversal(Movement->GetPendingInputVector()))
    {
        return;
    }
    Super::Jump();

    // Strip the sprint state so the Animation Blueprint falls back to standard air logic
    if (MovementState == EMovementState::State_Sprint)
    {
        UpdateMovementState(EMovementState::State_Walk);
    }
}

void AFPSCharacter::StopJumping()
{
    bJumpHeld = false;
    Super::StopJumping();
}

void AFPSCharacter::Move(const FInputActionValue& Value)
{
    ForwardMovement = Value[1];
    RightMovement = Value[0];
    AddMovementInput(GetActorForwardVector(), ForwardMovement);
    AddMovementInput(GetActorRightVector(), RightMovement);
}

void AFPSCharacter::Look(const FInputActionValue &Value)
{
    // Storing look vectors for animation manipulation
    MouseX = Value[1];
    MouseY = Value[0];

    // Looking around
    AddControllerPitchInput(Value[1] * -1);
    AddControllerYawInput(Value[0]);

    if (InventoryComponent)
    {
        if (Value.GetMagnitude() != 0.0f && InventoryComponent->GetCurrentWeapon())
        {
            InventoryComponent->GetCurrentWeapon()->CancelRecoilRecovery();
        }
    }
}

void AFPSCharacter::ToggleCrouch()
{
    bHoldingCrouch = true;
    if (MovementState == EMovementState::State_Crouch && bCrouchIsToggle)
    {
        StopCrouch();
        return;
    }

    bWantsCrouchedMovement = true;
    if (GetCharacterMovement()->IsMovingOnGround())
    {
        const float ForwardSpeed = FVector::DotProduct(GetVelocity(), GetActorForwardVector());
        const float WalkSpeed = GetWeaponMovementSpeed(EMovementState::State_Walk, false,
            MovementProfile.Weapon.Get(), GetCharacterMovement()->MaxWalkSpeed);
        if (MovementState == EMovementState::State_Sprint && !bPerformedSlide &&
            bCanSlide && ForwardSpeed > WalkSpeed * 0.8f)
        {
            StartSlide();
        }
    }
    else if (!bPerformedSlide)
    {
        bWantsToSlide = true;
    }
}

void AFPSCharacter::ReleaseCrouch()
{
    const bool bHadSlide = bPerformedSlide || MovementState == EMovementState::State_Slide;
    bHoldingCrouch = false;
    bPerformedSlide = false;
    bWantsToSlide = false;
    if (bHadSlide && !HasAuthority())
    {
        Server_RequestSlide(false);
    }
    if (MovementState == EMovementState::State_Slide)
    {
        bWantsCrouchedMovement = false;
        StopSlide();
    }
    else if (!bCrouchIsToggle)
    {
        StopCrouch();
    }
}

void AFPSCharacter::StopCrouch()
{
    bWantsCrouchedMovement = false;
}

void AFPSCharacter::StartSprint()
{
    bHoldingSprint = true;
}

void AFPSCharacter::StopSprint()
{
    bHoldingSprint = false;
}

void AFPSCharacter::StartSlide()
{
    if (IsTraversalLocked() || MovementState == EMovementState::State_Slide)
    {
        return;
    }

    bPerformedSlide = true;
    bCanSlide = false;
    UpdateMovementState(EMovementState::State_Slide);

    if (HasAuthority())
    {
        Multi_SlideAnim();
    }
    else
    {
        Multi_SlideAnim_Implementation();
        Server_RequestSlide(true);
    }

    GetWorldTimerManager().SetTimer(SlideStop, this, &AFPSCharacter::StopSlide, SlideTime, false);
    GetWorldTimerManager().SetTimer(SlideTimeOutHandler, this, &AFPSCharacter::TimeOutSlide, SlideTimeOut, false);
}

void AFPSCharacter::Server_RequestSlide_Implementation(bool bStart)
{
    if (!bStart)
    {
        bHoldingCrouch = false;
        bWantsCrouchedMovement = false;
        bPerformedSlide = false;
        AirSlideIntentDeadline = 0.0;
        StopSlide();
        return;
    }

    const float WalkSpeed = GetWeaponMovementSpeed(EMovementState::State_Walk, false,
        MovementProfile.Weapon.Get(), GetCharacterMovement()->MaxWalkSpeed);
    const float ForwardSpeed = FVector::DotProduct(GetVelocity(), GetActorForwardVector());
    const bool bAirSlideQueued = AirSlideIntentDeadline > GetWorld()->GetTimeSeconds();
    if (bCanSlide && !bPerformedSlide && (!HealthComponent || HealthComponent->GetHealth() > 0.0f) &&
        GetCharacterMovement()->IsMovingOnGround() && !IsTraversalLocked() &&
        (bAirSlideQueued || bHoldingSprint || MovementState == EMovementState::State_Sprint) &&
        ForwardSpeed > WalkSpeed * 0.8f)
    {
        AirSlideIntentDeadline = 0.0;
        bHoldingCrouch = true;
        StartSlide();
    }
    else
    {
        Client_RejectSlide();
    }
}

void AFPSCharacter::Client_RejectSlide_Implementation()
{
    if (MovementState == EMovementState::State_Slide)
    {
        GetWorldTimerManager().ClearTimer(SlideStop);
        GetWorldTimerManager().ClearTimer(SlideTimeOutHandler);
        bPerformedSlide = false;
        bCanSlide = true;
        UpdateMovementState(bWantsCrouchedMovement ? EMovementState::State_Crouch : EMovementState::State_Walk);
    }
}

void AFPSCharacter::Multi_SlideAnim_Implementation()
{
    if (IsLocallyControlled() && !HasAuthority() && MovementState == EMovementState::State_Slide &&
        GetWorldTimerManager().IsTimerActive(SlideStop))
    {
        return;
    }

    if (FP_SlideMontage && HandsMeshComp->GetAnimInstance())
    {
        HandsMeshComp->GetAnimInstance()->Montage_Play(FP_SlideMontage, 1.0f);
    }
    
    if (TP_SlideMontage && ThirdPersonMesh->GetAnimInstance())
    {
        ThirdPersonMesh->GetAnimInstance()->Montage_Play(TP_SlideMontage, 1.0f);
    }
    
    // Play on the ShadowMesh to ensure the local dynamic shadow also slides
    if (TP_SlideMontage && ShadowMesh->GetAnimInstance())
    {
        ShadowMesh->GetAnimInstance()->Montage_Play(TP_SlideMontage, 1.0f);
    }
}

void AFPSCharacter::TimeOutSlide()
{
    bCanSlide = true;
    GetWorldTimerManager().ClearTimer(SlideTimeOutHandler);
}

void AFPSCharacter::StopSlide()
{
    if (MovementState != EMovementState::State_Slide)
    {
        return;
    }
    if (FloorAngle <= SlideContinueAngle)
    {
        GetWorldTimerManager().SetTimer(SlideStop, this, &AFPSCharacter::StopSlide, 0.1f, false);
        return;
    }

    GetWorldTimerManager().ClearTimer(SlideStop);
    UpdateMovementState(HasSpaceToStandUp() && !bHoldingCrouch && !bWantsCrouchedMovement
        ? EMovementState::State_Walk : EMovementState::State_Crouch);
}

void AFPSCharacter::StartAds()
{
    bWantsToAim = true;
    if (MovementState == EMovementState::State_Sprint)
    {
        UpdateMovementState(EMovementState::State_Walk);
    }
    RefreshAimState();
}

void AFPSCharacter::StopAds()
{
    bWantsToAim = false;
    RefreshAimState();
    if (const AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr)
    {
        UAnimMontage* Montage = Weapon->GetStaticWeaponData()->FP_Player_ADS_Shot;
        if (UAnimInstance* AnimInstance = HandsMeshComp->GetAnimInstance(); AnimInstance && Montage)
        {
            AnimInstance->Montage_Stop(0.2f, Montage);
        }
    }
}

bool AFPSCharacter::IsPlayerAiming() const
{
    if (IsTraversalLocked())
    {
        return false;
    }
    if (!HasAuthority() && !IsLocallyControlled())
    {
        return bIsAiming;
    }

    return bWantsToAim && MovementState != EMovementState::State_Slide &&
        (!InventoryComponent || !InventoryComponent->IsPerformingWeaponSwap());
}

void AFPSCharacter::RefreshAimState()
{
    if (HasAuthority())
    {
        bIsAiming = IsPlayerAiming();
    }
}

void AFPSCharacter::CheckGroundAngle(float DeltaTime)
{
    FCollisionQueryParams TraceParams;
    TraceParams.bTraceComplex = true;
    TraceParams.AddIgnoredActor(this);

    // Determines the angle of the floor from the vector of a hit line trace
    FVector CapsuleHeight = GetCapsuleComponent()->GetComponentLocation();
    CapsuleHeight.Z -= GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    const FVector AngleStartTrace = CapsuleHeight;
    FVector AngleEndTrace = AngleStartTrace;
    AngleEndTrace.Z -= 50;
    if (GetWorld()->LineTraceSingleByChannel(AngleHit, AngleStartTrace, AngleEndTrace, ECC_WorldStatic, TraceParams))
    {
        const FVector FloorVector = AngleHit.ImpactNormal;
        const FRotator FinalRotation = UKismetMathLibrary::MakeRotFromZX(FloorVector, GetActorForwardVector());
        FloorAngle = FinalRotation.Pitch;
        if (bDrawDebug)
        {
            GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, FString::Printf(TEXT("Current floor angle = %f"), FloorAngle), true);
        }
    }
}

bool AFPSCharacter::HasSpaceToStandUp() const
{
    FHitResult StandUpHit;
    FVector CenterVector = GetActorLocation();
    CenterVector.Z += 44;

    const float CollisionCapsuleHeight = DefaultCapsuleHalfHeight - 17.0f;

    // Check to see if a capsule collision collides with the environment, if yes, we don't have space to stand up
    const FCollisionShape CollisionCapsule = FCollisionShape::MakeCapsule(30.0f, CollisionCapsuleHeight);

    if (bDrawDebug)
    {
        DrawDebugCapsule(GetWorld(), CenterVector, CollisionCapsuleHeight, 30.0f, FQuat::Identity, FColor::Red, false, 5.0f, 0, 3);
    }

    FCollisionQueryParams QueryParams;
    QueryParams.AddIgnoredActor(this);

    if (GetWorld()->SweepSingleByChannel(StandUpHit, CenterVector, CenterVector, FQuat::Identity, ECC_WorldStatic, CollisionCapsule, QueryParams))
    {
        /* confetti or smth idk */
        if (bDrawDebug)
        {
            GEngine->AddOnScreenDebugMessage(-1, 2.0f, FColor::Red, "Stand up trace returned hit", true);
        }
        return false;
    }

    return true;
}

bool AFPSCharacter::IsTraversalLocked() const
{
    if (GetLocalRole() == ROLE_SimulatedProxy)
    {
        return TraversalState.Type != ETraversalType::None;
    }
    return CastChecked<UFPSMovementComponent>(GetCharacterMovement())->HasTraversalLock();
}

namespace
{
float TraversalServerTime(const UWorld& World)
{
    const AGameStateBase* GameState = World.GetGameState();
    return GameState ? GameState->GetServerWorldTimeSeconds() : World.GetTimeSeconds();
}

void UpdateTraversalMontage(USkeletalMeshComponent* Mesh, UAnimMontage* Previous, UAnimMontage* Next,
    float Duration, float Elapsed)
{
    if (UAnimInstance* Anim = Mesh->GetAnimInstance())
    {
        if (Previous)
        {
            Anim->Montage_Stop(0.08f, Previous);
        }
        if (Next && Duration > 0.0f && Next->RateScale > 0.0f)
        {
            // Use the shared movement window even when the source clips have different lengths.
            const float EffectiveRate = FMath::Clamp(Next->GetPlayLength() / Duration, 0.1f, 8.0f);
            const float Position = Elapsed * EffectiveRate;
            if (Position < Next->GetPlayLength())
            {
                Anim->Montage_Play(Next, EffectiveRate / Next->RateScale,
                    EMontagePlayReturnType::MontageLength, Position, false);
            }
        }
    }
}
}

UAnimMontage* AFPSCharacter::GetThirdPersonTraversalMontage(ETraversalType Type) const
{
    UAnimMontage* Montage = nullptr;
    switch (Type)
    {
    case ETraversalType::LowVault: Montage = TP_LowVaultMontage; break;
    case ETraversalType::LowMantle: Montage = TP_LowMantleMontage; break;
    case ETraversalType::MidVault: Montage = TP_MidVaultMontage; break;
    case ETraversalType::MidMantle: Montage = TP_MidMantleMontage; break;
    default: return nullptr;
    }
    return Montage ? Montage : TPTraversalFallbackMontage.Get();
}

void AFPSCharacter::ApplyTraversalState(const FFPSTraversalPath& Path)
{
    if (!Path.IsActive())
    {
        if (TraversalState.Type == ETraversalType::None)
        {
            return;
        }

        TraversalState.Type = ETraversalType::None;
        OnRep_TraversalState();
        UpdateMovementState(ResolveMovementState(GetMovementInputFlags(), GetCharacterMovement()->GetCurrentAcceleration(),
            EMovementState::State_Walk, false));
        if (HasAuthority())
        {
            RetryEmptyReload();
            ForceNetUpdate();
        }
        else if (AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr)
        {
            Weapon->PlayDeferredReloadAnimations(*this);
        }
        if (IsLocallyControlled() && bWantsToFire && !PendingEmptyReload)
        {
            if (HasAuthority())
            {
                ResumeFireInput();
            }
            else
            {
                // Finish recording the exit move before the fire RPC flushes server moves.
                GetWorldTimerManager().SetTimerForNextTick(this, &AFPSCharacter::ResumeFireInput);
            }
        }
        return;
    }

    if (TraversalState.TraversalId == Path.RequestId && TraversalState.Type == Path.Type)
    {
        return;
    }

    const bool bEntering = TraversalState.Type == ETraversalType::None;
    TraversalState.TraversalId = Path.RequestId;
    TraversalState.Type = Path.Type;
    TraversalState.Duration = Path.Duration;
    TraversalState.ServerStartTime = TraversalServerTime(*GetWorld()) - Path.Elapsed;
    UpdateMovementState(EMovementState::State_Vault);

    if (bEntering)
    {
        GetWorldTimerManager().ClearTimer(SlideStop);
        bPerformedSlide = false;
        bWantsToSlide = false;
        AirSlideIntentDeadline = 0.0;
        if (AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr)
        {
            if (HasAuthority())
            {
                const bool bResumeEmpty = PendingEmptyReload == Weapon ||
                    (Weapon->IsReloading() && Weapon->bReloadStartedEmpty);
                CancelWeaponActionsForSwap(Weapon);
                if (bResumeEmpty)
                {
                    PendingEmptyReload = Weapon;
                }
            }
            else
            {
                Weapon->StopFire();
                Weapon->CancelRecoilRecovery();
                if (Weapon->IsReloading() && !Weapon->bReloadAnimationsDeferred)
                {
                    Weapon->StopReloadAnimations(*this);
                    Weapon->bReloadAnimationsDeferred = true;
                    Weapon->bReloadInterruptedByTraversal = true;
                }
            }
        }
    }

    OnRep_TraversalState();
    if (HasAuthority())
    {
        ForceNetUpdate();
    }
}

void AFPSCharacter::OnRep_TraversalState()
{
    if (!bTraversalPresentationReady ||
        (PresentedTraversalId == TraversalState.TraversalId && PresentedTraversalType == TraversalState.Type))
    {
        return;
    }

    const ETraversalType PreviousType = PresentedTraversalType;
    const float Elapsed = FMath::Max(0.0f, TraversalServerTime(*GetWorld()) - TraversalState.ServerStartTime);
    const ETraversalType NextType = Elapsed < TraversalState.Duration ? TraversalState.Type : ETraversalType::None;
    PresentedTraversalId = TraversalState.TraversalId;
    PresentedTraversalType = NextType;

    if (IsLocallyControlled())
    {
        UpdateTraversalMontage(HandsMeshComp, PreviousType != ETraversalType::None ? FPTraversalMontage.Get() : nullptr,
            NextType != ETraversalType::None ? FPTraversalMontage.Get() : nullptr,
            TraversalState.Duration, Elapsed);
    }
    UAnimMontage* Previous = GetThirdPersonTraversalMontage(PreviousType);
    UAnimMontage* Next = GetThirdPersonTraversalMontage(NextType);
    UpdateTraversalMontage(ThirdPersonMesh, Previous, Next, TraversalState.Duration, Elapsed);
    UpdateTraversalMontage(ShadowMesh, Previous, Next, TraversalState.Duration, Elapsed);
}

void AFPSCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME_CONDITION(AFPSCharacter, MovementState, COND_SkipOwner);
    DOREPLIFETIME_CONDITION(AFPSCharacter, TraversalState, COND_SimulatedOnly);
    DOREPLIFETIME_CONDITION(AFPSCharacter, bIsAiming, COND_SkipOwner);
    DOREPLIFETIME(AFPSCharacter, MovementProfile);
}

void AFPSCharacter::OnRep_MovementState()
{
    bIsSprinting = MovementState == EMovementState::State_Sprint;
    bIsCrouching = MovementState == EMovementState::State_Crouch;
    bIsWalking = MovementState == EMovementState::State_Walk;
    bIsSliding = MovementState == EMovementState::State_Slide;
    ApplyMovementTuning(MovementState);
}

void AFPSCharacter::UpdateMovementState(EMovementState NewState)
{
    if (MovementState == NewState)
    {
        return;
    }

    const EMovementState PreviousState = MovementState;
    MovementState = NewState;
    OnRep_MovementState();
    RefreshAimState();

    AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr;
    if (NewState == EMovementState::State_Slide && Weapon)
    {
        Weapon->StopFire();
        if (HasAuthority() && Weapon->IsReloading())
        {
            if (Weapon->GetLoadedAmmo() <= 0 && IsCurrentWeaponReady(Weapon))
            {
                PendingEmptyReload = Weapon;
            }
            Weapon->CancelReload();
        }
    }
    else if (HasAuthority() && PreviousState == EMovementState::State_Slide &&
        NewState != EMovementState::State_Vault && PendingEmptyReload)
    {
        RetryEmptyReload();
    }
}

void AFPSCharacter::ApplyMovementTuning(EMovementState State)
{
    if (const FMovementVariables* Movement = MovementDataMap.Find(State))
    {
        UCharacterMovementComponent* Component = GetCharacterMovement();
        Component->MaxAcceleration = Movement->MaxAcceleration;
        Component->BrakingDecelerationWalking = Movement->BreakingDecelerationWalking;
        Component->GroundFriction = Movement->GroundFriction;
    }
}

void AFPSCharacter::UpdateMovementCapsule(EMovementState State, float DeltaSeconds)
{
    UCapsuleComponent* Capsule = GetCapsuleComponent();
    const float TargetHeight = State == EMovementState::State_Crouch || State == EMovementState::State_Slide
        ? CrouchedCapsuleHalfHeight : DefaultCapsuleHalfHeight;
    const float Height = Capsule->GetUnscaledCapsuleHalfHeight();
    const float NewHeight = FMath::FInterpTo(Height, TargetHeight, DeltaSeconds, CrouchSpeed);
    if (!FMath::IsNearlyEqual(Height, NewHeight))
    {
        Capsule->SetCapsuleHalfHeight(NewHeight);
    }
}

uint8 AFPSCharacter::GetMovementInputFlags() const
{
    return (bWantsToAim ? FSavedMove_Character::FLAG_Custom_0 : 0) |
        (bHoldingSprint ? FSavedMove_Character::FLAG_Custom_1 : 0) |
        (bWantsCrouchedMovement ? FSavedMove_Character::FLAG_Custom_2 : 0) |
        (bWantsToFire ? FSavedMove_Character::FLAG_Custom_3 : 0);
}

void AFPSCharacter::ApplyServerMovementIntent(uint8 Flags)
{
    bWantsToAim = (Flags & FSavedMove_Character::FLAG_Custom_0) != 0;
    bHoldingSprint = (Flags & FSavedMove_Character::FLAG_Custom_1) != 0;
    bWantsCrouchedMovement = (Flags & FSavedMove_Character::FLAG_Custom_2) != 0;
    if (!bWantsCrouchedMovement)
    {
        AirSlideIntentDeadline = 0.0;
    }
    else if (GetCharacterMovement()->IsFalling())
    {
        AirSlideIntentDeadline = GetWorld()->GetTimeSeconds() + 0.25;
    }
    RefreshAimState();
}

EMovementState AFPSCharacter::ResolveMovementState(uint8 Flags, const FVector& MoveAcceleration,
    EMovementState PriorState, bool bReloading) const
{
    if (PriorState == EMovementState::State_Slide)
    {
        return PriorState;
    }
    const bool bCrouchInput = (Flags & FSavedMove_Character::FLAG_Custom_2) != 0;
    if ((bCrouchInput && (GetCharacterMovement()->IsMovingOnGround() || PriorState == EMovementState::State_Crouch)) ||
        (PriorState == EMovementState::State_Crouch && !HasSpaceToStandUp()))
    {
        return EMovementState::State_Crouch;
    }
    if (MoveAcceleration.IsNearlyZero())
    {
        return EMovementState::State_Idle;
    }

    const bool bSprintInput = (Flags & FSavedMove_Character::FLAG_Custom_1) != 0;
    const bool bAimOrFire = (Flags & (FSavedMove_Character::FLAG_Custom_0 | FSavedMove_Character::FLAG_Custom_3)) != 0;
    const bool bDirectionAllowsSprint = !bRestrictSprintAngle ||
        FVector::DotProduct(GetActorForwardVector(), MoveAcceleration.GetSafeNormal2D()) >=
            FMath::Cos(FMath::DegreesToRadians(SprintAngleLimit));
    return bSprintInput && !bAimOrFire && GetCharacterMovement()->IsMovingOnGround() &&
        bDirectionAllowsSprint && !bReloading
        ? EMovementState::State_Sprint : EMovementState::State_Walk;
}

float AFPSCharacter::GetWeaponMovementSpeed(EMovementState State, bool bAim, const AWeaponBase* Weapon,
    float DefaultSpeed) const
{
    const FMovementVariables* Movement = MovementDataMap.Find(State);
    if (!Movement)
    {
        return DefaultSpeed;
    }

    float Multiplier = 1.0f;
    if (const FStaticWeaponData* Data = Weapon ? Weapon->GetStaticWeaponData() : nullptr)
    {
        switch (State)
        {
        case EMovementState::State_Idle:
        case EMovementState::State_Walk:
            Multiplier = bAim ? Data->ADSWalkSpeedMultiplier : Data->WalkSpeedMultiplier;
            break;
        case EMovementState::State_Sprint:
            Multiplier = Data->SprintSpeedMultiplier;
            break;
        case EMovementState::State_Crouch:
            Multiplier = bAim ? Data->ADSCrouchSpeedMultiplier : 1.0f;
            break;
        default:
            break;
        }
    }

    return Movement->MaxWalkSpeed * (FMath::IsFinite(Multiplier) ? FMath::Max(0.0f, Multiplier) : 1.0f);
}

void AFPSCharacter::RefreshWeaponMovementProfile()
{
    if (UInventoryComponent* Inventory = InventoryComponent ? InventoryComponent : FindComponentByClass<UInventoryComponent>();
        HasAuthority() && Inventory && MovementProfile.Weapon.Get() != Inventory->GetCurrentWeapon())
    {
        PreviousMovementProfile = MovementProfile;
        MovementProfile.Weapon = Inventory->GetCurrentWeapon();
        ++MovementProfile.Revision;
        bWaitingForMovementProfileAck = !IsLocallyControlled();
        MovementProfileAckDeadline = GetWorld()->GetTimeSeconds() + 0.5;
        ForceNetUpdate();
    }
    RefreshAimState();
}

AWeaponBase* AFPSCharacter::SelectServerMovementProfile(uint32 ObservedRevision)
{
    if (ObservedRevision == MovementProfile.Revision || GetWorld()->GetTimeSeconds() >= MovementProfileAckDeadline)
    {
        bWaitingForMovementProfileAck = false;
    }

    // Accept the previous server profile only while its replacement is in flight.
    return bWaitingForMovementProfileAck && ObservedRevision == PreviousMovementProfile.Revision
        ? PreviousMovementProfile.Weapon.Get() : MovementProfile.Weapon.Get();
}

void AFPSCharacter::Tick(const float DeltaTime)
{
    Super::Tick(DeltaTime);

    if (!HasAuthority() && !IsLocallyControlled())
    {
        UpdateMovementCapsule(MovementState, DeltaTime);
    }

    const float CameraTargetOffset = MovementState == EMovementState::State_Crouch ||
        MovementState == EMovementState::State_Slide ? DefaultCameraOffset + CrouchedCameraHeightDelta : DefaultCameraOffset;
    const float NewLocation = FMath::FInterpTo(CurrentCameraOffset, CameraTargetOffset, DeltaTime, CrouchSpeed);
    CurrentCameraOffset = NewLocation;

    // Apply Control Rotation Pitch to the Pivot
    if (Controller)
    {
        FRotator PivotRot = PivotComponent->GetRelativeRotation();
        PivotRot.Pitch = Controller->GetControlRotation().Pitch;
        PivotComponent->SetRelativeRotation(PivotRot);
    }

    // Apply Crouching Z-Offset to the Pivot instead of the Camera
    FVector NewPivotLocation = PivotComponent->GetRelativeLocation();
    NewPivotLocation.Z = NewLocation;
    PivotComponent->SetRelativeLocation(NewPivotLocation);

    // FOV adjustments
    if (MovementDataMap.Contains(EMovementState::State_Walk))
    {
        const float WalkSpeed = GetWeaponMovementSpeed(EMovementState::State_Walk, false,
            MovementProfile.Weapon.Get(), GetCharacterMovement()->MaxWalkSpeed);
        float TargetFOV = BaseFOV + FOVOffset;
        if ((MovementState == EMovementState::State_Sprint || MovementState == EMovementState::State_Slide) &&
            GetVelocity().Size() > WalkSpeed)
        {
            TargetFOV += SpeedFOVChange;
        }
        if (InventoryComponent)
        {
            if (InventoryComponent->GetCurrentWeapon())
            {
                if (IsPlayerAiming() && InventoryComponent->GetCurrentWeapon()->GetStaticWeaponData()->bAimingFOV && !InventoryComponent->GetCurrentWeapon()->IsReloading())
                {
                    TargetFOV = BaseFOV + FOVOffset - InventoryComponent->GetCurrentWeapon()->GetStaticWeaponData()->AimingFOVChange;
                }
            }
        }

        // Interpolates between current fov and target fov
        const float InFieldOfView = FMath::FInterpTo(CameraComponent->FieldOfView, TargetFOV, DeltaTime, FOVChangeSpeed);
        // Sets the new camera FOV
        CameraComponent->SetFieldOfView(InFieldOfView);
    }
    else
    {
        UE_LOG(LogProfilingDebugging, Error, TEXT("Set up data in MovementDataMap! Fov adjustments"))
    }

    // Slide performed check, so that if the player is in the air and presses the slide key, they slide when they land
    if (IsLocallyControlled() && GetCharacterMovement()->IsMovingOnGround() && !bPerformedSlide && bWantsToSlide)
    {
        float ForwardVelocity = FVector::DotProduct(GetVelocity(), GetActorForwardVector());
        
        // Enforce forward-biased sliding upon landing
        const float WalkSpeed = GetWeaponMovementSpeed(EMovementState::State_Walk, false,
            MovementProfile.Weapon.Get(), GetCharacterMovement()->MaxWalkSpeed);
        if (ForwardVelocity > WalkSpeed * 0.8f)
        {
            StartSlide();
            bWantsToSlide = false;
        }
    }

    // Checks the floor angle to determine whether we should keep sliding or not
    CheckGroundAngle(DeltaTime);

    if (bDrawDebug)
    {
        if (InventoryComponent)
        {
            for (int Index = 0; Index < InventoryComponent->GetNumberOfWeaponSlots(); Index++)
            {
                if (InventoryComponent->GetEquippedWeapons().Contains(Index))
                {
                    GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, FString::SanitizeFloat(InventoryComponent->GetEquippedWeapons()[Index]->GetRuntimeWeaponData()->ClipSize));
                    GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, FString::SanitizeFloat(InventoryComponent->GetEquippedWeapons()[Index]->GetRuntimeWeaponData()->ClipCapacity));
                    GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, FString::SanitizeFloat(InventoryComponent->GetEquippedWeapons()[Index]->GetRuntimeWeaponData()->WeaponHealth));
                }
                else
                {
                    GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, TEXT("No Weapon Found"));
                    GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, TEXT("No Weapon Found"));
                    GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, TEXT("No Weapon Found"));
                }
                GEngine->AddOnScreenDebugMessage(-1, DeltaTime, FColor::Red, FString::FromInt(Index));
            }
        }
    }
}

// Called to bind functionality to input
void AFPSCharacter::SetupPlayerInputComponent(UInputComponent *PlayerInputComponent)
{
    Super::SetupPlayerInputComponent(PlayerInputComponent);

    // Make sure that we are using a UEnhancedInputComponent; if not, the project is not configured correctly.
    if (UEnhancedInputComponent *PlayerEnhancedInputComponent = Cast<UEnhancedInputComponent>(PlayerInputComponent))
    {
        if (UInventoryComponent *InventoryComp = FindComponentByClass<UInventoryComponent>())
        {
            InventoryComp->FiringAction = FiringAction;
            InventoryComp->PrimaryWeaponAction = PrimaryWeaponAction;
            InventoryComp->SecondaryWeaponAction = SecondaryWeaponAction;
            InventoryComp->ReloadAction = ReloadAction;
            InventoryComp->ScrollAction = ScrollAction;
            InventoryComp->InspectWeaponAction = InspectWeaponAction;

            InventoryComp->SetupInputComponent(PlayerEnhancedInputComponent);
        }

        if (JumpAction)
        {
            // Jumping
            PlayerEnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Started, this, &AFPSCharacter::Jump);
            PlayerEnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Completed, this, &AFPSCharacter::StopJumping);
            PlayerEnhancedInputComponent->BindAction(JumpAction, ETriggerEvent::Canceled, this, &AFPSCharacter::StopJumping);
        }

        if (SprintAction)
        {
            // Sprinting
            PlayerEnhancedInputComponent->BindAction(SprintAction, ETriggerEvent::Started, this, &AFPSCharacter::StartSprint);
            PlayerEnhancedInputComponent->BindAction(SprintAction, ETriggerEvent::Completed, this, &AFPSCharacter::StopSprint);
        }

        if (MovementAction)
        {
            // Move forward/back + left/right inputs
            PlayerEnhancedInputComponent->BindAction(MovementAction, ETriggerEvent::Triggered, this, &AFPSCharacter::Move);
            // Fire once when WASD is fully released to trigger the Idle state
            PlayerEnhancedInputComponent->BindAction(MovementAction, ETriggerEvent::Completed, this, &AFPSCharacter::Move);
        }

        if (LookAction)
        {
            // Look up/down + left/right
            PlayerEnhancedInputComponent->BindAction(LookAction, ETriggerEvent::Triggered, this, &AFPSCharacter::Look);
        }

        if (AimAction)
        {
            // Aiming
            PlayerEnhancedInputComponent->BindAction(AimAction, ETriggerEvent::Started, this, &AFPSCharacter::StartAds);
            PlayerEnhancedInputComponent->BindAction(AimAction, ETriggerEvent::Completed, this, &AFPSCharacter::StopAds);
            PlayerEnhancedInputComponent->BindAction(AimAction, ETriggerEvent::Canceled, this, &AFPSCharacter::StopAds);
        }

        if (CrouchAction)
        {
            // Crouching
            PlayerEnhancedInputComponent->BindAction(CrouchAction, ETriggerEvent::Started, this, &AFPSCharacter::ToggleCrouch);
            PlayerEnhancedInputComponent->BindAction(CrouchAction, ETriggerEvent::Completed, this, &AFPSCharacter::ReleaseCrouch);
        }
        if (FiringAction)
        {
            // Firing
            PlayerEnhancedInputComponent->BindAction(FiringAction, ETriggerEvent::Started, this, &AFPSCharacter::Fire);
            PlayerEnhancedInputComponent->BindAction(FiringAction, ETriggerEvent::Completed, this, &AFPSCharacter::StopFire);
            PlayerEnhancedInputComponent->BindAction(FiringAction, ETriggerEvent::Canceled, this, &AFPSCharacter::StopFire);
        }
        if (ReloadAction)
        {
            // Reloading
            PlayerEnhancedInputComponent->BindAction(ReloadAction, ETriggerEvent::Started, this, &AFPSCharacter::Reload);
        }
    }
}

bool AFPSCharacter::IsCurrentWeaponReady(const AWeaponBase* Weapon) const
{
    return IsValid(Weapon) && InventoryComponent && InventoryComponent->GetCurrentWeapon() == Weapon &&
        Weapon->GetOwner() == this && !InventoryComponent->IsPerformingWeaponSwap() &&
        (!HealthComponent || HealthComponent->GetHealth() > 0.0f);
}

bool AFPSCharacter::CanUseWeaponForFire(const AWeaponBase* Weapon) const
{
    return IsCurrentWeaponReady(Weapon) && MovementState != EMovementState::State_Slide &&
        CanFireInCurrentState() && !Weapon->IsReloading();
}

FVector AFPSCharacter::GetWeaponViewOrigin() const
{
    if (IsLocallyControlled())
    {
        return CameraComponent->GetComponentLocation();
    }

    return GetPawnViewLocation() + FVector::UpVector * (CurrentCameraOffset - DefaultCameraOffset);
}

void AFPSCharacter::Fire()
{
    bWantsToFire = true;
    TryFireCurrentWeapon();
}

void AFPSCharacter::TryFireCurrentWeapon()
{
    AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr;
    if (IsTraversalLocked() || !IsCurrentWeaponReady(Weapon) || Weapon->IsReloading())
    {
        return;
    }

    if (MovementState == EMovementState::State_Sprint)
    {
        UpdateMovementState(EMovementState::State_Walk);
    }

    const FRotator Aim = CameraComponent->GetComponentRotation();
    if (HasAuthority())
    {
        if (MovementState == EMovementState::State_Slide && Weapon->GetLoadedAmmo() <= 0)
        {
            TryBeginReload(Weapon, EReloadReason::AutomaticEmpty);
        }
        else if (CanUseWeaponForFire(Weapon))
        {
            Weapon->StartFire(GetWeaponViewOrigin(), Aim);
        }
    }
    else
    {
        if (CanUseWeaponForFire(Weapon))
        {
            Weapon->StartFire(GetWeaponViewOrigin(), Aim);
        }
        GetCharacterMovement()->FlushServerMoves();
        Server_Fire(Weapon, Aim, bWantsToAim);
    }
}

bool AFPSCharacter::Server_Fire_Validate(AWeaponBase* ExpectedWeapon, FRotator Aim, bool bAimPressed)
{
    return !Aim.ContainsNaN();
}

void AFPSCharacter::Server_Fire_Implementation(AWeaponBase* ExpectedWeapon, FRotator Aim, bool bAimPressed)
{
    if (IsTraversalLocked() || !IsCurrentWeaponReady(ExpectedWeapon))
    {
        return;
    }

    bWantsToFire = true;
    bWantsToAim = bAimPressed;
    RefreshAimState();
    if (MovementState == EMovementState::State_Slide && ExpectedWeapon->GetLoadedAmmo() <= 0)
    {
        TryBeginReload(ExpectedWeapon, EReloadReason::AutomaticEmpty);
        return;
    }
    if (MovementState == EMovementState::State_Sprint)
    {
        UpdateMovementState(EMovementState::State_Walk);
    }
    if (!CanUseWeaponForFire(ExpectedWeapon))
    {
        return;
    }

    const FRotator ServerAim = GetBaseAimRotation();
    constexpr float AimToleranceDegrees = 12.0f;
    const bool bAimWithinTolerance = FVector::DotProduct(ServerAim.Vector(), Aim.Vector()) >=
        FMath::Cos(FMath::DegreesToRadians(AimToleranceDegrees));
    ExpectedWeapon->StartFire(GetWeaponViewOrigin(), bAimWithinTolerance ? Aim : ServerAim);
}

void AFPSCharacter::StopFire()
{
    bWantsToFire = false;
    if (AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr)
    {
        Weapon->StopFire();
    }
    if (!HasAuthority())
    {
        Server_StopFire();
    }
}

void AFPSCharacter::Server_StopFire_Implementation()
{
    StopFire();
}

void AFPSCharacter::Reload()
{
    AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr;
    if (IsTraversalLocked() || !IsCurrentWeaponReady(Weapon))
    {
        return;
    }

    if (HasAuthority())
    {
        TryBeginReload(Weapon, EReloadReason::Manual);
    }
    else
    {
        GetCharacterMovement()->FlushServerMoves();
        Server_Reload(Weapon);
    }
}

void AFPSCharacter::Server_Reload_Implementation(AWeaponBase* ExpectedWeapon)
{
    TryBeginReload(ExpectedWeapon, EReloadReason::Manual);
}

bool AFPSCharacter::TryBeginReload(AWeaponBase* ExpectedWeapon, EReloadReason Reason)
{
    const bool bAutomatic = Reason == EReloadReason::AutomaticEmpty;
    if (!HasAuthority() || !IsCurrentWeaponReady(ExpectedWeapon) || !ExpectedWeapon->CanBeginReload(bAutomatic))
    {
        return false;
    }

    if (IsTraversalLocked() || MovementState == EMovementState::State_Slide)
    {
        if (bAutomatic)
        {
            PendingEmptyReload = ExpectedWeapon;
        }
        return false;
    }

    const EMovementState ReloadState = MovementState == EMovementState::State_Sprint
        ? EMovementState::State_Walk : MovementState;
    const FMovementVariables* Movement = MovementDataMap.Find(ReloadState);
    if (Movement && !Movement->bCanReload)
    {
        return false;
    }

    const double AnimationTimeLeft = ExpectedWeapon->ShotAnimationEndTime - GetWorld()->GetTimeSeconds();
    if (bAutomatic && AnimationTimeLeft > 0.0)
    {
        PendingEmptyReload = ExpectedWeapon;
        GetWorldTimerManager().SetTimer(PendingReloadTimer, this, &AFPSCharacter::RetryEmptyReload,
            static_cast<float>(AnimationTimeLeft), false);
        return false;
    }

    PendingEmptyReload = nullptr;
    GetWorldTimerManager().ClearTimer(PendingReloadTimer);
    UpdateMovementState(ReloadState);
    ExpectedWeapon->BeginReload();
    return true;
}

bool AFPSCharacter::CanCommitWeaponReload() const
{
    const FMovementVariables* Movement = MovementDataMap.Find(MovementState);
    return !IsTraversalLocked() && MovementState != EMovementState::State_Slide && (!Movement || Movement->bCanReload);
}

void AFPSCharacter::RetryEmptyReload()
{
    AWeaponBase* Weapon = PendingEmptyReload.Get();
    PendingEmptyReload = nullptr;
    TryBeginReload(Weapon, EReloadReason::AutomaticEmpty);
}

void AFPSCharacter::CancelWeaponActionsForSwap(AWeaponBase* Weapon)
{
    if (PendingEmptyReload == Weapon)
    {
        PendingEmptyReload = nullptr;
        GetWorldTimerManager().ClearTimer(PendingReloadTimer);
    }
    if (Weapon)
    {
        Weapon->StopFire();
        Weapon->CancelRecoilRecovery();
        Weapon->CancelReload();
    }
}

void AFPSCharacter::OnWeaponReloadCompleted(AWeaponBase* Weapon)
{
    if (IsCurrentWeaponReady(Weapon))
    {
        ResumeFireInput();
    }
}

void AFPSCharacter::ResumeFireInput()
{
    const AWeaponBase* Weapon = InventoryComponent ? InventoryComponent->GetCurrentWeapon() : nullptr;
    if (bWantsToFire && Weapon && Weapon->IsAutomatic())
    {
        TryFireCurrentWeapon();
    }
}

void AFPSCharacter::Client_CompleteWeaponSwap_Implementation(int32 NewSlotId, AWeaponBase* NewWeapon)
{
	if (InventoryComponent)
	{
		const bool bAlreadyEquipped = InventoryComponent->DidPredictEquip(NewWeapon);
		// Hide outgoing weapons before applying the confirmed slot.
		for (auto& Elem : InventoryComponent->EquippedWeapons)
		{
			if (Elem.Value && Elem.Value != NewWeapon)
			{
				Elem.Value->PrimaryActorTick.bCanEverTick = false;
				Elem.Value->SetActorHiddenInGame(true);
			}
		}

		InventoryComponent->SetCurrentWeaponSlot(NewSlotId);
		InventoryComponent->ForceCurrentWeapon(NewWeapon);

		if (NewWeapon)
		{
			InventoryComponent->EquippedWeapons.Add(NewSlotId, NewWeapon);
			NewWeapon->PrimaryActorTick.bCanEverTick = true;
			if (!NewWeapon->IsReloading())
			{
				NewWeapon->ResetWeaponMeshPoseToIdle();
			}
			NewWeapon->SetActorHiddenInGame(false);
			NewWeapon->SetTPAttachment();

			if (!bAlreadyEquipped && GetHandsMesh() && GetHandsMesh()->GetAnimInstance() && NewWeapon->GetStaticWeaponData()->FP_WeaponEquip)
			{
				GetHandsMesh()->GetAnimInstance()->Montage_Play(NewWeapon->GetStaticWeaponData()->FP_WeaponEquip, 1.0f);
			}
		}
	}
}


void AFPSCharacter::Client_FinishWeaponSwap_Implementation(AWeaponBase* ExpectedWeapon)
{
    if (InventoryComponent && InventoryComponent->GetCurrentWeapon() == ExpectedWeapon)
    {
        InventoryComponent->SetPerformingWeaponSwap(false);
        if (IsValid(ExpectedWeapon))
        {
            ExpectedWeapon->PlayDeferredReloadAnimations(*this);
        }
        RefreshAimState();
        ResumeFireInput();
    }
}
