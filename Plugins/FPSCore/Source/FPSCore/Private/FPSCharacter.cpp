// Copyright 2022 Ellie Kelemen. All Rights Reserved.

#include "FPSCharacter.h"
#include "DrawDebugHelpers.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Curves/CurveFloat.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "FPSCharacterController.h"
#include "WeaponBase.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/InventoryComponent.h"
#include "Components/FPSMovementComponent.h"
#include "Net/UnrealNetwork.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/TimelineComponent.h"
#include "Engine/Engine.h"
#include "TimerManager.h"
#include "Engine/LocalPlayer.h"
#include "Math/UnrealMathUtility.h"
// ReSharper disable once CppUnusedIncludeDirective
#include "EnhancedInputSubsystems.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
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

    // Binding a timeline to our vaulting curve
    if (VaultTimelineCurve)
    {
        FOnTimelineFloat TimelineProgress;
        TimelineProgress.BindUFunction(this, FName("TimelineProgress"));
        VaultTimeline.AddInterpFloat(VaultTimelineCurve, TimelineProgress);
    }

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

void AFPSCharacter::Jump()
{
    Super::Jump(); // Execute the base physics jump

    // Strip the sprint state so the Animation Blueprint falls back to standard air logic
    if (MovementState == EMovementState::State_Sprint)
    {
        UpdateMovementState(EMovementState::State_Walk);
    }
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
    if (MovementState == EMovementState::State_Slide)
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
        GetCharacterMovement()->IsMovingOnGround() && MovementState != EMovementState::State_Vault &&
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
    if (!HasAuthority() && !IsLocallyControlled())
    {
        return bIsAiming;
    }

    return bWantsToAim && MovementState != EMovementState::State_Slide &&
        MovementState != EMovementState::State_Vault && (!InventoryComponent || !InventoryComponent->IsPerformingWeaponSwap());
}

void AFPSCharacter::RefreshAimState()
{
    if (HasAuthority())
    {
        bIsAiming = IsPlayerAiming();
    }
}

void AFPSCharacter::CheckVault()
{
    if (!bCanVault || !VaultTimelineCurve || (HealthComponent && HealthComponent->GetHealth() <= 0.0f))
        return;

    float ForwardVelocity = FVector::DotProduct(GetVelocity(), GetActorForwardVector());
    if (!(ForwardVelocity > 0 && !bIsVaulting && GetCharacterMovement()->IsFalling()))
        return;

    // Store these for future use.
    FVector ColliderLocation = GetCapsuleComponent()->GetComponentLocation();
    FRotator ColliderRotation = GetCapsuleComponent()->GetComponentRotation();
    FVector StartLocation = ColliderLocation;
    FVector EndLocation = ColliderLocation + UKismetMathLibrary::GetForwardVector(ColliderRotation) * 75;
    if (bDrawDebug)
    {
        DrawDebugCapsule(GetWorld(), StartLocation, 50, 30, FQuat::Identity, FColor::Red);
    }

    FCollisionQueryParams TraceParams;
    TraceParams.bTraceComplex = true;
    TraceParams.AddIgnoredActor(this);

    // Checking if we are near a wall
    if (!GetWorld()->SweepSingleByChannel(MantleHit, StartLocation, EndLocation, FQuat::Identity, ECC_WorldStatic, FCollisionShape::MakeCapsule(30, 50), TraceParams))
        return;
    if (!MantleHit.bBlockingHit)
        return;

    FVector ForwardImpactPoint = MantleHit.ImpactPoint;
    FVector ForwardImpactNormal = MantleHit.ImpactNormal;
    FVector CapsuleLocation = ForwardImpactPoint;
    CapsuleLocation.Z = ColliderLocation.Z;
    CapsuleLocation += ForwardImpactNormal * -15;
    StartLocation = CapsuleLocation;
    StartLocation.Z += 100;
    EndLocation = CapsuleLocation;

    // Checking if we can stand up on the wall that we've hit
    if (!GetWorld()->SweepSingleByChannel(MantleHit, StartLocation, EndLocation, FQuat::Identity, ECC_WorldStatic, FCollisionShape::MakeSphere(1), TraceParams))
        return;
    if (!GetCharacterMovement()->IsWalkable(MantleHit))
        return;

    FVector SecondaryVaultStartLocation = MantleHit.ImpactPoint;
    SecondaryVaultStartLocation.Z += 5;
    FVector SecondaryVaultEndLocation = SecondaryVaultStartLocation;
    SecondaryVaultEndLocation.Z = 0;
    FVector SecondaryVaultHeightCheckLocation = SecondaryVaultStartLocation;
    SecondaryVaultHeightCheckLocation.Z += VaultSpaceHeight;

    if (bDrawDebug)
    {
        DrawDebugSphere(GetWorld(), SecondaryVaultStartLocation, 10, 8, FColor::Orange);
    }

    float InitialTraceHeight = 0;
    float PreviousTraceHeight = 0;
    float CurrentTraceHeight = 0;
    bool bInitialSwitch = false;
    bool bVaultFailed = true;

    int i;

    FVector ForwardAddition = UKismetMathLibrary::GetForwardVector(ColliderRotation) * 5;
    float CalculationHeight = GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2;
    float ScaledCapsuleWithoutHemisphere = GetCapsuleComponent()->GetScaledCapsuleHalfHeight_WithoutHemisphere();

    // Tracing downwards VaultTraceAmount times and looking for a significant change in height followed by a space large enough to stand
    for (i = 0; i <= VaultTraceAmount; i++)
    {
        SecondaryVaultStartLocation += ForwardAddition;
        SecondaryVaultEndLocation += ForwardAddition;
        SecondaryVaultHeightCheckLocation += ForwardAddition;
        bVaultFailed = true;
        if (!GetWorld()->LineTraceSingleByChannel(VaultHit, SecondaryVaultStartLocation, SecondaryVaultEndLocation, ECC_WorldStatic, TraceParams))
            continue;
        if (bDrawDebug)
        {
            DrawDebugLine(GetWorld(), SecondaryVaultStartLocation, VaultHit.ImpactPoint, FColor::Red, false, 10.0f, 0.0f, 2.0f);
        }

        if (bDrawDebug)
        {
            DrawDebugLine(GetWorld(), SecondaryVaultStartLocation, SecondaryVaultHeightCheckLocation, FColor::Green, false, 10.0f, 0.0f, 2.0f);
        }
        if (GetWorld()->LineTraceSingleByChannel(VaultHeightHit, SecondaryVaultStartLocation, SecondaryVaultHeightCheckLocation, ECC_WorldStatic, TraceParams))
            break;

        float TraceLength = SecondaryVaultStartLocation.Z - VaultHit.ImpactPoint.Z;
        if (!bInitialSwitch)
        {
            InitialTraceHeight = TraceLength;
            bInitialSwitch = true;
        }

        PreviousTraceHeight = CurrentTraceHeight;
        CurrentTraceHeight = TraceLength;
        if (!(!(FMath::IsNearlyEqual(CurrentTraceHeight, InitialTraceHeight, 20.0f)) && CurrentTraceHeight < MaxMantleHeight))
            continue;

        if (!FMath::IsNearlyEqual(PreviousTraceHeight, CurrentTraceHeight, 3.0f))
            continue;

        FVector DownTracePoint = VaultHit.Location;
        DownTracePoint.Z = VaultHit.ImpactPoint.Z;

        FVector CalculationVector = FVector::ZeroVector;
        CalculationVector.Z = CalculationHeight;
        DownTracePoint += CalculationVector;
        StartLocation = DownTracePoint;
        StartLocation.Z += ScaledCapsuleWithoutHemisphere;
        EndLocation = DownTracePoint;
        EndLocation.Z -= ScaledCapsuleWithoutHemisphere;

        if (bDrawDebug)
        {
            DrawDebugCapsule(GetWorld(), StartLocation, GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), GetCapsuleComponent()->GetUnscaledCapsuleRadius(), FQuat::Identity, FColor::Green, false, 10.0f);
        }
        if (GetWorld()->SweepSingleByChannel(VaultHit, StartLocation, EndLocation, FQuat::Identity, ECC_WorldStatic, FCollisionShape::MakeSphere(GetCapsuleComponent()->GetUnscaledCapsuleRadius()), TraceParams))
            continue;

        // If we find such a location, break the loop and vault
        ForwardImpactNormal.X -= 1;
        ForwardImpactNormal.Y -= 1;
        VaultTargetLocation = FTransform(UKismetMathLibrary::MakeRotFromX(ForwardImpactNormal), DownTracePoint);
        bIsVaulting = true;
        Vault(VaultTargetLocation);
        bVaultFailed = false;
        break;
    }

    if (!bVaultFailed)
        return;

    // If the vault has failed (there is no space or the surface is too high), we proceed to perform the mantle logic

    FVector DownTracePoint = MantleHit.Location;
    DownTracePoint.Z = MantleHit.ImpactPoint.Z;

    FVector CalculationVector = FVector::ZeroVector;
    CalculationVector.Z = GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2;
    DownTracePoint += CalculationVector;
    StartLocation = DownTracePoint;
    StartLocation.Z += GetCapsuleComponent()->GetScaledCapsuleHalfHeight_WithoutHemisphere();
    EndLocation = DownTracePoint;
    EndLocation.Z -= GetCapsuleComponent()->GetScaledCapsuleHalfHeight_WithoutHemisphere();

    // Looking for a safe place to mantle to
    if (GetWorld()->SweepSingleByChannel(MantleHit, StartLocation, EndLocation, FQuat::Identity, ECC_WorldStatic,
                                         FCollisionShape::MakeSphere(GetCapsuleComponent()->GetUnscaledCapsuleRadius()),
                                         TraceParams))
        return;

    ForwardImpactNormal.X -= 1;
    ForwardImpactNormal.Y -= 1;
    VaultTargetLocation = FTransform(UKismetMathLibrary::MakeRotFromX(ForwardImpactNormal), DownTracePoint);
    bIsVaulting = true;

    // Calling vault with our mantle target point
    Vault(VaultTargetLocation);
}

// Progresses the timeline that is used to vault the character
void AFPSCharacter::TimelineProgress(const float Value)
{
    const FVector NewLocation = FMath::Lerp(VaultStartLocation.GetLocation(), VaultEndLocation.GetLocation(), Value);
    SetActorLocation(NewLocation);
    if (Value == 1)
    {
        bIsVaulting = false;
        UpdateMovementState(EMovementState::State_Walk);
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

void AFPSCharacter::Vault(const FTransform TargetTransform)
{
    if (HasAuthority())
    {
        Multi_Vault(TargetTransform);
    }
    else if (IsLocallyControlled())
    {
        Multi_Vault_Implementation(TargetTransform);
        Server_Vault();
    }
}

void AFPSCharacter::Server_Vault_Implementation()
{
    CheckVault();
}

void AFPSCharacter::Multi_Vault_Implementation(const FTransform TargetTransform)
{
    if (IsLocallyControlled() && VaultTimeline.IsPlaying())
    {
        VaultEndLocation = TargetTransform;
        return;
    }

    VaultStartLocation = GetActorTransform();
    VaultEndLocation = TargetTransform;
    UpdateMovementState(EMovementState::State_Vault);
    if (VaultMontage)
    {
        if (UAnimInstance* AnimInstance = HandsMeshComp->GetAnimInstance())
        {
            AnimInstance->Montage_Play(VaultMontage);
        }
        if (UAnimInstance* AnimInstance = ThirdPersonMesh->GetAnimInstance())
        {
            AnimInstance->Montage_Play(VaultMontage);
        }
    }
    VaultTimeline.PlayFromStart();
}

void AFPSCharacter::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME_CONDITION(AFPSCharacter, MovementState, COND_SkipOwner);
    DOREPLIFETIME_CONDITION(AFPSCharacter, bIsAiming, COND_SkipOwner);
    DOREPLIFETIME(AFPSCharacter, MovementProfile);
}

void AFPSCharacter::OnRep_MovementState()
{
    bIsSprinting = MovementState == EMovementState::State_Sprint;
    bIsCrouching = MovementState == EMovementState::State_Crouch;
    bIsWalking = MovementState == EMovementState::State_Walk;
    bIsSliding = MovementState == EMovementState::State_Slide;
    bIsVaulting = MovementState == EMovementState::State_Vault;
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
    else if (HasAuthority() && PreviousState == EMovementState::State_Slide && PendingEmptyReload)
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
    if (PriorState == EMovementState::State_Slide || PriorState == EMovementState::State_Vault)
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

    VaultTimeline.TickTimeline(DeltaTime);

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

    if (HasAuthority() || IsLocallyControlled())
    {
        CheckVault();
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
    if (!IsCurrentWeaponReady(Weapon) || Weapon->IsReloading())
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
    if (!IsCurrentWeaponReady(ExpectedWeapon))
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
    if (!IsCurrentWeaponReady(Weapon))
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

    if (MovementState == EMovementState::State_Slide)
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
    return MovementState != EMovementState::State_Slide && (!Movement || Movement->bCanReload);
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
