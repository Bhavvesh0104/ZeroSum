#pragma once

#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/CharacterMovementReplication.h"
#include "TimerManager.h"
#include "FPSMovementComponent.generated.h"

class AWeaponBase;
enum class EMovementState : uint8;

UENUM(BlueprintType)
enum class ETraversalType : uint8
{
    None,
    LowVault,
    LowMantle,
    MidVault,
    MidMantle
};

USTRUCT()
struct FFPSTraversalState
{
    GENERATED_BODY()

    UPROPERTY()
    uint32 TraversalId = 0;

    UPROPERTY()
    ETraversalType Type = ETraversalType::None;

    UPROPERTY()
    float ServerStartTime = 0.0f;

    UPROPERTY()
    float Duration = 0.0f;
};

struct FFPSTraversalPath
{
    uint32 RequestId = 0;
    ETraversalType Type = ETraversalType::None;
    FVector Start = FVector::ZeroVector;
    FVector Target = FVector::ZeroVector;
    double ApexZ = 0.0;
    double VaultLeadFraction = 0.0;
    double VaultTailFraction = 0.0;
    float EntryHorizontalSpeed = 0.0f;
    uint16 Yaw = 0;
    float Duration = 0.0f;
    float Elapsed = 0.0f;

    bool IsActive() const { return Type != ETraversalType::None; }
};

struct FFPSTraversalJumpState
{
    double JumpStartZ = 0.0;
    float TimeSinceJumpPressed = -1.0f;

    bool IsActive() const { return TimeSinceJumpPressed >= 0.0f; }
};

struct FFPSTraversalRequest
{
    uint32 Id = 0;
    uint16 Yaw = 0;
    float EntryHorizontalSpeed = 0.0f;
    float EntryForwardSpeed = 0.0f;
    FFPSTraversalJumpState AirborneCatch;
};

struct FFPSMoveResponseData : FCharacterMoveResponseDataContainer
{
    FFPSTraversalPath Path;
    FFPSTraversalJumpState JumpState;
    uint32 LastRequestId = 0;
    float CapsuleHalfHeight = 0.0f;

    virtual void ServerFillResponseData(const UCharacterMovementComponent& Movement,
        const FClientAdjustment& PendingAdjustment) override;
    virtual bool Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* PackageMap) override;
};

struct FFPSNetworkMoveData : FCharacterNetworkMoveData
{
    uint32 ProfileRevision = 0;
    uint8 TraversalIntent = 0;
    FFPSTraversalRequest TraversalRequest;

    virtual void ClientFillNetworkMoveData(const FSavedMove_Character& ClientMove, ENetworkMoveType MoveType) override;
    virtual bool Serialize(UCharacterMovementComponent& Movement, FArchive& Ar, UPackageMap* PackageMap,
        ENetworkMoveType MoveType) override;
};

struct FFPSNetworkMoveDataContainer : FCharacterNetworkMoveDataContainer
{
    FFPSNetworkMoveDataContainer();

    FFPSNetworkMoveData Moves[3];
};

UCLASS()
class FPSCORE_API UFPSMovementComponent : public UCharacterMovementComponent
{
    GENERATED_BODY()

public:
    UFPSMovementComponent(const FObjectInitializer& ObjectInitializer);

    virtual float GetMaxSpeed() const override;
    virtual FNetworkPredictionData_Client* GetPredictionData_Client() const override;
    virtual void MoveAutonomous(float ClientTimeStamp, float DeltaTime, uint8 CompressedFlags,
        const FVector& NewAccel) override;

    bool TryQueueTraversal(const FVector& Input);
    bool HasTraversalLock() const { return Path.IsActive() || QueuedTraversal.Id != 0; }
    virtual void ClientHandleMoveResponse(const FCharacterMoveResponseDataContainer& Response) override;

    void CaptureMove(const FVector& NewAccel, uint8& OutFlags, uint32& OutRevision, TWeakObjectPtr<AWeaponBase>& OutWeapon,
        EMovementState& OutState, uint8& OutTraversalIntent, FFPSTraversalRequest& OutTraversalRequest);
    void PrepReplay(AWeaponBase* Weapon, EMovementState State, bool bWasAiming, bool bWasReloading,
        uint8 TraversalIntent, const FFPSTraversalRequest& TraversalRequest, float SavedCapsuleHalfHeight);

protected:
    virtual void ControlledCharacterMove(const FVector& InputVector, float DeltaSeconds) override;
    virtual bool DoJump(bool bReplayingMoves, float DeltaTime) override;
    virtual void UpdateCharacterStateBeforeMovement(float DeltaSeconds) override;
    virtual void UpdateFromCompressedFlags(uint8 Flags) override;
    virtual void PhysCustom(float DeltaTime, int32 Iterations) override;
    virtual void OnMovementModeChanged(EMovementMode PreviousMode, uint8 PreviousCustomMode) override;
    virtual bool ClientUpdatePositionAfterServerUpdate() override;
    virtual void OnClientCorrectionReceived(FNetworkPredictionData_Client_Character& ClientData,
        float TimeStamp, FVector NewLocation, FVector NewVelocity, UPrimitiveComponent* NewBase,
        FName NewBaseBoneName, bool bHasBase, bool bBaseRelativePosition, uint8 ServerMovementMode,
        FVector ServerGravityDirection) override;
    virtual void ServerMoveHandleClientError(float ClientTimeStamp, float DeltaTime, const FVector& Accel,
        const FVector& RelativeClientLocation, UPrimitiveComponent* ClientMovementBase, FName ClientBaseBoneName,
        uint8 ClientMovementMode) override;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "1"))
    float MinTraversalHeight = 60.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "1"))
    float MinAirborneTraversalHeight = 25.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "1"))
    float MaxLowTraversalHeight = 90.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "1"))
    float MinMidTraversalHeight = 91.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "1"))
    float MaxTraversalHeight = 135.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "5"))
    float MaxVaultDepth = 65.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "5"))
    float MinMantleDepth = 60.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "1"))
    float TraversalReach = 95.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "1"))
    float MaxTraversalReach = 135.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "5"))
    float MaxVaultDrop = 220.0f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "0.05", ClampMax = "2"))
    float LowVaultDuration = 0.45f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "0.05", ClampMax = "2"))
    float LowMantleDuration = 0.48f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "0.05", ClampMax = "2"))
    float MidVaultDuration = 0.55f;

    UPROPERTY(EditDefaultsOnly, Category = "Traversal", meta = (ClampMin = "0.05", ClampMax = "2"))
    float MidMantleDuration = 0.60f;

private:
    friend struct FFPSMoveResponseData;

    uint8 GetLocalTraversalIntent(const FVector& Input) const;
    double GetGroundReferenceZ(double CapsuleBottomZ) const;
    bool FindTraversalPath(const FFPSTraversalRequest& Request, FFPSTraversalPath& OutPath) const;
    void ConsumeTraversalRequest(const FFPSTraversalRequest& Request);
    void FinishTraversal();
    void SyncTraversalState();
    void AbortTraversal();

    FFPSTraversalPath Path;
    FFPSTraversalRequest QueuedTraversal;
    FFPSTraversalRequest MoveTraversalRequest;
    FFPSTraversalJumpState JumpState;
    uint8 MoveTraversalIntent = 0;
    uint32 NextRequestId = 0;
    uint32 LastRequestId = 0;
    FTimerHandle TraversalTimeout;
    bool bApplyingCorrection = false;
    bool bReplayInProgress = false;
    const FFPSMoveResponseData* IncomingResponse = nullptr;

    FFPSMoveResponseData ServerCorrection;
    FFPSMoveResponseData MoveResponse;
    FFPSNetworkMoveDataContainer MoveDataContainer;
    TWeakObjectPtr<AWeaponBase> ReplayWeapon;
    TOptional<EMovementState> ReplayState;
    bool bReplayAiming = false;
    bool bReplayReloading = false;
    TWeakObjectPtr<AWeaponBase> MoveWeapon;
    TOptional<EMovementState> MoveState;
    uint8 MoveFlags = 0;
    bool bProcessingNetworkMove = false;
    bool bReplayingMove = false;
};
