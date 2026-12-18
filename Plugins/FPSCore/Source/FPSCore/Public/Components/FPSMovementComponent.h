#pragma once

#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/CharacterMovementReplication.h"
#include "FPSMovementComponent.generated.h"

class AWeaponBase;
enum class EMovementState : uint8;

struct FFPSNetworkMoveData : FCharacterNetworkMoveData
{
    uint32 ProfileRevision = 0;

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

    void CaptureMove(uint8& OutFlags, uint32& OutRevision, TWeakObjectPtr<AWeaponBase>& OutWeapon,
        EMovementState& OutState) const;
    void PrepReplay(AWeaponBase* Weapon, EMovementState State, bool bWasAiming, bool bWasReloading);

protected:
    virtual void UpdateCharacterStateBeforeMovement(float DeltaSeconds) override;
    virtual void UpdateFromCompressedFlags(uint8 Flags) override;

private:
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
