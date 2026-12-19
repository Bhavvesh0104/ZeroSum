// Copyright 2022 Ellie Kelemen. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "InputAction.h"
#include "InputActionValue.h"
// ReSharper disable once CppUnusedIncludeDirective
#include "InputMappingContext.h" // Rider may mark this as unused, but this is incorrect and removal will cause issues
#include "WeaponBase.h"
#include "Components/InventoryComponent.h"
#include "Components/FPSMovementComponent.h"
#include "Components/HealthComponent.h"
#include "GameFramework/Character.h"
#include "FPSCharacter.generated.h"

class UCameraComponent;
class USkeletalMeshComponent;
class AWeaponBase;
class UAnimMontage;
class UBlendSpace;

/** Movement state enumerator holding all possible movement states */
UENUM(BlueprintType)
enum class EMovementState : uint8
{
	State_Idle UMETA(DisplayName = "Idle"),
	State_Walk UMETA(DisplayName = "Walking"),
	State_Sprint UMETA(DisplayName = "Sprinting"),
	State_Crouch UMETA(DisplayName = "Crouching"),
	State_Slide UMETA(DisplayName = "Sliding"),
	State_Vault UMETA(DisplayName = "Vaulting")
};

/** Variables associated with each movement state */
USTRUCT(BlueprintType)
struct FMovementVariables
{
	GENERATED_BODY()

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Movement Variables")
	bool bCanFire = true;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Movement Variables")
	bool bCanReload = true;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Movement Variables")
	float MaxAcceleration = 2048.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Movement Variables")
	float BreakingDecelerationWalking = 2048.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Movement Variables")
	float GroundFriction = 8.0f;

	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Movement Variables")
	float MaxWalkSpeed = 0.0f;
};

USTRUCT()
struct FFPSMovementProfile
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<AWeaponBase> Weapon = nullptr;

	UPROPERTY()
	uint32 Revision = 0;
};

enum class EReloadReason : uint8 { Manual, AutomaticEmpty };

UCLASS()
class FPSCORE_API AFPSCharacter : public ACharacter
{
	GENERATED_BODY()

public:
	/** Returns the character's forward movement (from 0 to 1) */
	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	float GetForwardMovement() const { return ForwardMovement; }

	/** Returns the character's sideways movement (from 0 to 1) */
	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	float GetRightMovement() const { return RightMovement; }

	/** Returns the character's vertical mouse position (from 0 to 1) */
	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	float GetMouseY() const { return MouseY; }

	/** Returns the character's horizontal mouse position (from 0 to 1) */
	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	float GetMouseX() const { return MouseX; }

	/** Update the base FOV
	 * @param NewFOV The FOV to use as a new BaseFOV
	 */
	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	void SetBaseFOV(const float NewFOV) { BaseFOV = NewFOV; }

	/** Returns the current visibility of the crosshair */
	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	bool IsCrosshairVisible() const { return bShowCrosshair; }

	/** Update the visibility of the crosshair in HUD UI component
	 * @param bVisible The new visibility of the crosshair
	 */
	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	void SetCrosshairVisibility(const bool bVisible) { bShowCrosshair = bVisible; }

	/** Returns whether the player is currently aiming or not */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	bool IsPlayerAiming() const;

	/** Returns whether the player wants to fire */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	bool GetWantsToFire() const { return bWantsToFire; }

	/** Returns the character's current movement state */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	EMovementState GetMovementState() const { return MovementState; }

	/** Checks if the player can fire in their current movement state */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	bool CanFireInCurrentState() const
	{
		if (IsTraversalLocked())
		{
			return false;
		}
		if (MovementDataMap.Contains(MovementState))
		{
			return MovementDataMap[MovementState].bCanFire;
		}
		return true;
	}

	/** Returns the character's hands mesh */
	USkeletalMeshComponent *GetHandsMesh() const { return HandsMeshComp; }

	/** Returns the character's third person mesh */
	USkeletalMeshComponent *GetThirdPersonMesh() const { return ThirdPersonMesh; }

	/** Returns the character's shadow mesh */
	USkeletalMeshComponent *GetShadowMesh() const { return ShadowMesh; }

	/** Returns a reference to the player's camera component */
	UCameraComponent *GetCameraComponent() const { return CameraComponent; }

	/** Returns the character's empty-handed walking blend space */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	UBlendSpace *GetEmptyWalkBlendSpace() const { return BS_Walk; }

	/** Returns the character's empty-handed idle animation */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	UAnimSequence *GetEmptyIdleAnim() const { return Anim_Idle; }

	/** Returns the character's set of animations */
	UFUNCTION(BlueprintPure, Category = "Weapon Base", meta = (DeprecatedFunction))
	FHandsAnimSet GetWeaponAnimations() const
	{
		return GetPlayerAnimations();
	}

	/** Returns the character's set of animations */
	UFUNCTION(BlueprintPure, Category = "Weapon Base")
	FHandsAnimSet GetPlayerAnimations() const
	{
		FHandsAnimSet PlayerAnimSet;
		PlayerAnimSet.BS_Walk = BS_Walk;
		PlayerAnimSet.BS_Ads_Walk = BS_Walk;
		PlayerAnimSet.Anim_Idle = Anim_Idle;
		PlayerAnimSet.Anim_Ads_Idle = Anim_Idle;
		PlayerAnimSet.Anim_Jump_Start = Anim_Jump_Start;
		PlayerAnimSet.Anim_Jump_End = Anim_Jump_End;
		PlayerAnimSet.Anim_Fall = Anim_Fall;
		PlayerAnimSet.Anim_Sprint = Anim_Sprint;
		return PlayerAnimSet;
	}

	/** Returns the character's current input mapping context */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	UInputMappingContext *GetBaseMappingContext() const { return BaseMappingContext; }

	/** Returns the Inventory Component */
	UInventoryComponent *GetInventoryComponent() const { return InventoryComponent; }

	/** Returns the Health Component */
	UFUNCTION(BlueprintPure, Category = "FPS Character")
	UHealthComponent* GetHealthComponent() const { return HealthComponent; }

	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	void UpdateFOVOffset(const float NewOffset) { FOVOffset = NewOffset; }

	UFUNCTION(BlueprintCallable, Category = "FPS Character")
	void RuntimeUpdateMovementValues(const EMovementState MovementStateToUpdate, const FMovementVariables NewMovementVariables)
	{
		MovementDataMap[MovementStateToUpdate] = NewMovementVariables;
	}

	/** A global system that handles updates to the movement state and changes relevant values accordingly
	 *	@param NewMovementState The new movement state of the player
	 */
	void UpdateMovementState(EMovementState NewMovementState);

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	bool IsTraversalLocked() const;
	bool IsCurrentWeaponReady(const AWeaponBase* Weapon) const;
	bool CanUseWeaponForFire(const AWeaponBase* Weapon) const;
	FVector GetWeaponViewOrigin() const;
	bool CanCommitWeaponReload() const;
	bool TryBeginReload(AWeaponBase* ExpectedWeapon, EReloadReason Reason);
	void OnWeaponReloadCompleted(AWeaponBase* Weapon);
	void CancelWeaponActionsForSwap(AWeaponBase* Weapon);
	void ResumeFireInput();
	void RefreshWeaponMovementProfile();

	// Updates local weapon visual state and plays the equip montage on the client
	UFUNCTION(Client, Reliable)
	void Client_CompleteWeaponSwap(int32 NewSlotId, AWeaponBase* NewWeapon);

	// Unlocks weapon swap state and restores firing permissions on the client
	UFUNCTION(Client, Reliable)
	void Client_FinishWeaponSwap(AWeaponBase* ExpectedWeapon);

protected:
	/** Calling Fire Function */
	void Fire();

	/** Calling StopFire Function */
	void StopFire();

	/** Calling Reload Function */
	void Reload();

	UFUNCTION(Server, Reliable, WithValidation)
	void Server_Fire(AWeaponBase* ExpectedWeapon, FRotator Aim, bool bAimPressed);
	bool Server_Fire_Validate(AWeaponBase* ExpectedWeapon, FRotator Aim, bool bAimPressed);
	void Server_Fire_Implementation(AWeaponBase* ExpectedWeapon, FRotator Aim, bool bAimPressed);

	UFUNCTION(Server, Reliable)
	void Server_StopFire();

	UFUNCTION(Server, Reliable)
	void Server_Reload(AWeaponBase* ExpectedWeapon);

	UFUNCTION(Server, Reliable)
	void Server_RequestSlide(bool bStart);

	UFUNCTION(Client, Reliable)
	void Client_RejectSlide();

	UFUNCTION(NetMulticast, Reliable)
	void Multi_SlideAnim();
	void Multi_SlideAnim_Implementation();

	/** Pivot component for independent pitch rotation */
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category = "Components")
    USceneComponent* PivotComponent;

	/** The character's FPS camera component */
	UPROPERTY(BlueprintReadWrite, EditAnywhere, Category = "Components")
	UCameraComponent *CameraComponent;
	
	/** The character's hands mesh component */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Components")
	USkeletalMeshComponent *HandsMeshComp;

	/** The character's third person mesh component */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Components")
	USkeletalMeshComponent *ThirdPersonMesh;

	/** The character's third person mesh component */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Components")
	USkeletalMeshComponent *ShadowMesh;

	/** Hand animation blend space for when the player has no weapon  */
	UPROPERTY(EditDefaultsOnly, Category = "Animations | Blend Spaces")
	UBlendSpace *BS_Walk;

	/** Hand animation for when the player has no weapon and is idle */
	UPROPERTY(EditDefaultsOnly, Category = "Animations | Sequences")
	UAnimSequence *Anim_Idle;

	/** Hand animation for when the player has no weapon and starts to jump */
	UPROPERTY(EditDefaultsOnly, Category = "Animations | Sequences")
	UAnimSequence *Anim_Jump_Start;

	/** Hand animation for when the player has no weapon and stops jumping */
	UPROPERTY(EditDefaultsOnly, Category = "Animations | Sequences")
	UAnimSequence *Anim_Jump_End;

	/** Hand animation for when the player has no weapon and is falling */
	UPROPERTY(EditDefaultsOnly, Category = "Animations | Sequences")
	UAnimSequence *Anim_Fall;

	/** Hand animation for when the player has no weapon and is sprinting */
	UPROPERTY(EditDefaultsOnly, Category = "Animations | Sequences")
	UAnimSequence *Anim_Sprint;

	UPROPERTY(EditDefaultsOnly, Category = "Animations | Traversal")
	TObjectPtr<UAnimMontage> FPTraversalMontage;

	UPROPERTY(EditDefaultsOnly, Category = "Animations | Traversal")
	TObjectPtr<UAnimMontage> TP_LowVaultMontage;

	UPROPERTY(EditDefaultsOnly, Category = "Animations | Traversal")
	TObjectPtr<UAnimMontage> TP_LowMantleMontage;

	UPROPERTY(EditDefaultsOnly, Category = "Animations | Traversal")
	TObjectPtr<UAnimMontage> TP_MidVaultMontage;

	UPROPERTY(EditDefaultsOnly, Category = "Animations | Traversal")
	TObjectPtr<UAnimMontage> TP_MidMantleMontage;

	UPROPERTY(EditDefaultsOnly, Category = "Animations | Traversal")
	TObjectPtr<UAnimMontage> TPTraversalFallbackMontage;

	/** FP Slide montage */
	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Animations | Montages")
	UAnimMontage *FP_SlideMontage;

	/** TP Slide montage */
	UPROPERTY(EditDefaultsOnly, BlueprintReadWrite, Category = "Animations | Montages")
	UAnimMontage *TP_SlideMontage;

private:
#pragma region FUNCTIONS

	/** Sets default values for this character's properties */
	AFPSCharacter(const FObjectInitializer& ObjectInitializer);

	friend class UFPSMovementComponent;

	void ApplyMovementTuning(EMovementState State);
	void UpdateMovementCapsule(EMovementState State, float DeltaSeconds);
	uint8 GetMovementInputFlags() const;
	void ApplyServerMovementIntent(uint8 Flags);
	EMovementState ResolveMovementState(uint8 Flags, const FVector& MoveAcceleration,
		EMovementState PriorState, bool bReloading) const;
	float GetWeaponMovementSpeed(EMovementState State, bool bAim, const AWeaponBase* Weapon, float DefaultSpeed) const;
	AWeaponBase* SelectServerMovementProfile(uint32 ObservedRevision);
	void RefreshAimState();
	void TryFireCurrentWeapon();
	void RetryEmptyReload();
	void ApplyTraversalState(const FFPSTraversalPath& Path);
	UAnimMontage* GetThirdPersonTraversalMontage(ETraversalType Type) const;

	UFUNCTION()
	void OnRep_TraversalState();

	UFUNCTION()
	void OnRep_MovementState();

	/** Called when the game starts or when spawned */
	virtual void BeginPlay() override;

	virtual void PawnClientRestart() override;
	virtual void Jump() override;
	virtual void StopJumping() override;
	float GetTraversalForwardInput(const FVector& Input) const;

	/** Alternative to the built in Crouch function
	 *  Handles crouch input and decides what action to perform based on the character's current state
	 */
	void ToggleCrouch();

	/** Transitions the character out of the crouched state
	 *	@param bToWalk Whether to transition into a sprint state
	 */
	void StopCrouch();

	/** Exits the character from the slide state if they are sliding and updates bHoldingCrouch */
	void ReleaseCrouch();

	/** Starting to sprint */
	void StartSprint();

	/** Stopping to sprint */
	void StopSprint();

	/** Starting to slide */
	void StartSlide();

	/** Stopping to slide */
	void StopSlide();

	/** Slide Timing Out */
	void TimeOutSlide();

	/** Checks the angle of the floor to determine slide behaviour */
	void CheckGroundAngle(float DeltaTime);

	/** Trace above the player to make sure we have enough space to stand up */
	bool HasSpaceToStandUp() const;

	/** Move the character left/right and forward/back
	 *	@param Value The value passed in by the Input Component
	 */
	void Move(const FInputActionValue &Value);

	/** Look left/right and up/down
	 *	@param Value The value passed in by the Input Component
	 */
	void Look(const FInputActionValue &Value);

	/** Starts ADS */
	void StartAds();

	/** Ends ADS */
	void StopAds();

	/** Called every frame */
	virtual void Tick(float DeltaTime) override;

#pragma endregion

#pragma region USER_VARIABLES

	/** Prints debug variables if true */
	UPROPERTY(EditDefaultsOnly, Category = "Debug")
	bool bDrawDebug;

	/** Sets the height of the player's capsule component when crouched */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Crouch")
	float CrouchedCapsuleHalfHeight = 58.0f;

	/** The rate at which the character crouches */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Crouch")
	float CrouchSpeed = 10.0f;

	/** Whether crouching has to be held or can be toggled */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Crouch")
	bool bCrouchIsToggle = false;

	/** Whether to prevent the user from sprinting past a specific angle */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Sprint")
	bool bRestrictSprintAngle;

	/** The maximum angle at which the player can sprint before returning to a walk */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Sprint")
	float SprintAngleLimit = 180;

	/** Whether the character is allowed to slide */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Slide")
	bool bCanSlide = true;

	/** The time in seconds between the beginning of a slide and when it is ended */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Slide")
	float SlideTime = 1.0f;

	/** The time in seconds before the player can slide again */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Slide")
	float SlideTimeOut = 1.0f;

	/** The angle that the floor has to be at in order for sliding to not be cancelled after SlideTime has passed */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Slide")
	float SlideContinueAngle = -15.0f;

	/** Whether the character is allowed to vault */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Vault")
	bool bCanVault = true;

	/** A map holding data for each movement state */
	UPROPERTY(EditDefaultsOnly, Category = "Movement | Data")
	TMap<EMovementState, FMovementVariables> MovementDataMap;

	/** The game's default FOV */
	UPROPERTY(EditDefaultsOnly, Category = "Camera | FOV")
	float BaseFOV = 90.0f;

	/** The speed at which FOV changes occur */
	UPROPERTY(EditDefaultsOnly, Category = "Camera | FOV")
	float FOVChangeSpeed = 6.0f;

	/** The increase in FOV during fast actions, such as sprinting and sliding */
	UPROPERTY(EditDefaultsOnly, Category = "Camera | FOV")
	float SpeedFOVChange = 5.0f;

#pragma endregion

#pragma region INTERNAL_VARIABLES

	/** Enumerator holding the 5 possible movement states defined by EMovementState */
	UPROPERTY(ReplicatedUsing = OnRep_MovementState)
	EMovementState MovementState = EMovementState::State_Idle;

	UPROPERTY(ReplicatedUsing = OnRep_TraversalState)
	FFPSTraversalState TraversalState;

	bool bTraversalPresentationReady = false;
	uint32 PresentedTraversalId = 0;
	ETraversalType PresentedTraversalType = ETraversalType::None;

	UPROPERTY(Replicated)
	FFPSMovementProfile MovementProfile;

	UPROPERTY()
	FFPSMovementProfile PreviousMovementProfile;

	double MovementProfileAckDeadline = 0.0;
	bool bWaitingForMovementProfileAck = false;

	UPROPERTY()
	TObjectPtr<AWeaponBase> PendingEmptyReload = nullptr;

	FTimerHandle PendingReloadTimer;

	/** Hit results for various line traces */
	FHitResult FootstepHit;

	FHitResult AngleHit;

	/** Whether the player is holding down the aim down sights button */
	bool bWantsToAim = false;

	/** Whether the player is holding down the fire button */
	bool bWantsToFire = false;

	bool bHoldingSprint = false;
	bool bWantsCrouchedMovement = false;

	/** Whether we should display a crosshair or not */
	bool bShowCrosshair;

	/** Whether the player is actually aiming down sights */
	UPROPERTY(Replicated)
	bool bIsAiming = false;

	/** Whether the player is holding the crouch button */
	bool bHoldingCrouch = false;

	/** Whether the character has performed a slide yet? */
	bool bPerformedSlide = false;

	/** Whether the player wants to slide (is holding the crouch/slide key, but not on the ground) */
	bool bWantsToSlide = false;
	double AirSlideIntentDeadline = 0.0;

	/** Whether the character is walking */
	bool bIsWalking;

	/** Whether the character is sprinting */
	bool bIsSprinting;

	/** Whether the character is sprinting */
	bool bIsSliding;

	/** Whether the character is crouching */
	bool bIsCrouching = false;

	/** Set automatically, the base height of the capsule */
	float DefaultCapsuleHalfHeight;

	/** The current angle of the floor beneath the player */
	float FloorAngle;

	bool bJumpHeld = false;

	/** The forward movement value (used to drive animations) */
	float ForwardMovement;

	/** The right movement value (used to drive animations) */
	float RightMovement;

	/** The look up value (used to drive procedural weapon sway) */
	float MouseY;

	/** The right look value (used to drive procedural weapon sway) */
	float MouseX;

	/** The change in height of the camera + hands rest on when the player is crouched. This
	 *	is calculated automatically
	 *
	 *	In order to best line up with the crouched height, this should be equal to the
	 *	CrouchedCapsuleHalfHeight minus the capsule's default height. For example, if the default capsule half height
	 *	is 88.0f, and the crouched half height is 58.0f, then the crouched camera height delta should be -30
	 */
	float CrouchedCameraHeightDelta;

	/** The default offset of the camera from a Z position of 0, set automatically on BeginPlay */
	float DefaultCameraOffset;

	/** The current offset of the camera */
	float CurrentCameraOffset = 0.0f;

	/** A user-driven FOV offset. This will apply an additional offset to the base FOV, whatever that may be. */
	float FOVOffset;

	/** Timer manager for sliding */
	FTimerHandle SlideStop;

	/** Timer manager for sliding */
	FTimerHandle SlideTimeOutHandler;

	/** A reference to the player's Inventory Component */
	UPROPERTY()
	UInventoryComponent *InventoryComponent;

	/** A reference to the player's Health Component */
	UPROPERTY()
	UHealthComponent *HealthComponent;

#pragma endregion

#pragma region INPUT

	/** Input actions */

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *MovementAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *LookAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *JumpAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *SprintAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *CrouchAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *FiringAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *PrimaryWeaponAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *SecondaryWeaponAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *ReloadAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *AimAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *ScrollAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *InspectWeaponAction;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Actions")
	UInputAction *PauseAction;

	/** Input Mappings */

	UPROPERTY(EditDefaultsOnly, Category = "Input | Mappings")
	UInputMappingContext *BaseMappingContext;

	UPROPERTY(EditDefaultsOnly, Category = "Input | Mappings")
	int32 BaseMappingPriority = 0;

	/** Called to bind functionality to input */
	virtual void SetupPlayerInputComponent(class UInputComponent *PlayerInputComponent) override;

#pragma endregion
};
