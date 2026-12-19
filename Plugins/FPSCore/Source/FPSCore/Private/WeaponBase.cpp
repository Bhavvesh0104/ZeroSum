// Copyright 2022 Ellie Kelemen. All Rights Reserved.

#include "WeaponBase.h"
#include "Animation/AnimationAsset.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Curves/CurveFloat.h"
#include "TimerManager.h"
#include "Animation/AnimSequence.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkeletalMeshSocket.h"
#include "Kismet/GameplayStatics.h"
#include "DrawDebugHelpers.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraComponent.h"
#include "Math/UnrealMathUtility.h"
#include "GameFramework/PlayerController.h"
#include "FPSCharacter.h"
#include "Camera/CameraComponent.h"
#include "Net/UnrealNetwork.h"

namespace
{
    const FName SecondaryMagazineSocket(TEXT("Magazine_2"));

    bool CanPlayWeaponAnimation(const USkeletalMeshComponent* WeaponMesh, const UAnimationAsset* Animation)
    {
        const USkeletalMesh* MeshAsset = WeaponMesh->GetSkeletalMeshAsset();
        return MeshAsset && Animation && MeshAsset->GetSkeleton() == Animation->GetSkeleton();
    }
}

// Sets default values
AWeaponBase::AWeaponBase()
{
    bReplicates = true;
    bAlwaysRelevant = true;
    SetAutonomousProxy(true);
    bNetUseOwnerRelevancy = true;

    // Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
    PrimaryActorTick.bCanEverTick = true;

    // Create first person mesh component
    MeshComp = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MeshComp"));
    MeshComp->SetOnlyOwnerSee(true);
    MeshComp->SetOwnerNoSee(false);
    MeshComp->bCastDynamicShadow = false;
    MeshComp->CastShadow = false;
    RootComponent = MeshComp;

    // Create third person mesh component
    TPMeshComp = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("TPMeshComp"));
    TPMeshComp->SetOwnerNoSee(true);
    TPMeshComp->bCastDynamicShadow = true;
    TPMeshComp->CastShadow = true;
    TPMeshComp->SetupAttachment(RootComponent);

    // Creating the skeletal meshes for our attachments ,making sure that they don't cast shadows and setting onlyownersee to true

    BarrelAttachment = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("BarrelAttachment"));
    BarrelAttachment->CastShadow = false;
    BarrelAttachment->SetOnlyOwnerSee(true);
    BarrelAttachment->SetupAttachment(MeshComp);

    MagazineAttachment = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("MagazineAttachment"));
    MagazineAttachment->CastShadow = false;
    MagazineAttachment->SetOnlyOwnerSee(true);
    MagazineAttachment->SetupAttachment(MeshComp, FName("Magazine"));

    SecondaryMagazineAttachment = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("SecondaryMagazineAttachment"));
    SecondaryMagazineAttachment->CastShadow = false;
    SecondaryMagazineAttachment->SetOnlyOwnerSee(true);
    SecondaryMagazineAttachment->SetupAttachment(MeshComp, SecondaryMagazineSocket);
    SecondaryMagazineAttachment->SetRelativeTransform(FTransform::Identity);
    SecondaryMagazineAttachment->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    SecondaryMagazineAttachment->SetVisibility(false);
    SecondaryMagazineAttachment->SetHiddenInGame(true);

    SightsAttachment = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("SightsAttachment"));
    SightsAttachment->CastShadow = false;
    SightsAttachment->SetOnlyOwnerSee(true);
    SightsAttachment->SetupAttachment(MeshComp);

    StockAttachment = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("StockAttachment"));
    StockAttachment->CastShadow = false;
    StockAttachment->SetOnlyOwnerSee(true);
    StockAttachment->SetupAttachment(MeshComp);

    GripAttachment = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("GripAttachment"));
    GripAttachment->CastShadow = false;
    GripAttachment->SetOnlyOwnerSee(true);
    GripAttachment->SetupAttachment(MeshComp);
}

void AWeaponBase::PreInitializeComponents()
{
    Super::PreInitializeComponents();

    if (GetOwner() != nullptr)
    {
        SetOwner(GetOwner());
    }
}

// Called when the game starts or when spawned
void AWeaponBase::BeginPlay()
{
    Super::BeginPlay();
    SetSecondaryMagazineVisible(false);

    if (HasAuthority())
    {
        SetOwner(GetInstigator());
    }

    if (WeaponDataTable && !DataTableNameRef.IsEmpty())
    {
        if (const FStaticWeaponData* Row = WeaponDataTable->FindRow<FStaticWeaponData>(
                FName(*DataTableNameRef), TEXT("AWeaponBase::BeginPlay")))
        {
            BaseWeaponData = *Row;
        }
    }
    WeaponData = BaseWeaponData;

    // Self-initialize runtime data if it hasn't been injected yet, guaranteeing full ammo on spawn
    if (HasAuthority() && GeneralWeaponData.ClipCapacity == 0)
    {
        GeneralWeaponData.WeaponClassReference = GetClass();
        GeneralWeaponData.AmmoType = WeaponData.AmmoToUse;
        GeneralWeaponData.ClipCapacity = WeaponData.ClipCapacity;
        GeneralWeaponData.WeaponHealth = 100.0f;
        GeneralWeaponData.WeaponAttachments = WeaponData.DefaultAttachments;

        if (WeaponData.bHasAttachments && WeaponData.AttachmentsDataTable)
        {
            for (FName RowName : GeneralWeaponData.WeaponAttachments)
            {
                if (FAttachmentData* AttData = WeaponData.AttachmentsDataTable->FindRow<FAttachmentData>(RowName, RowName.ToString(), true))
                {
                    if (AttData->AttachmentType == EAttachmentType::Magazine)
                    {
                        GeneralWeaponData.AmmoType = AttData->AmmoToUse;
                        GeneralWeaponData.ClipCapacity = AttData->ClipCapacity;
                    }
                }
            }
        }
        
        GeneralWeaponData.ClipSize = GeneralWeaponData.ClipCapacity;
    }

    if (RecoveryCurve)
    {
        FOnTimelineFloat RecoveryProgress;
        RecoveryProgress.BindUFunction(this, GET_FUNCTION_NAME_CHECKED(AWeaponBase, HandleRecoveryProgress));
        RecoilRecoveryTimeline.AddInterpFloat(RecoveryCurve, RecoveryProgress);
        RecoilRecoveryTimeline.SetTimelineLengthMode(ETimelineLengthMode::TL_LastKeyFrame);
    }

    SpawnAttachments();

    // Attaching weapons to their respective character meshes
    if (AFPSCharacter *CurrentPlayer = Cast<AFPSCharacter>(GetOwner()))
    {
        MeshComp->AttachToComponent(CurrentPlayer->GetHandsMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale, GetStaticWeaponData()->FP_WeaponAttachmentSocketName);
        SetTPAttachment();
    }

}

void AWeaponBase::OnRep_Owner()
{
    Super::OnRep_Owner();

    // The Client now definitively knows who owns this weapon, so we can safely attach it
    if (AFPSCharacter* CurrentPlayer = Cast<AFPSCharacter>(GetOwner()))
    {
        MeshComp->AttachToComponent(CurrentPlayer->GetHandsMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale, GetStaticWeaponData()->FP_WeaponAttachmentSocketName);
        SetTPAttachment();
        
        // Force immediate visibility check against the inventory to prevent secondary weapons from rendering on spawn
        if (UInventoryComponent* InvComp = CurrentPlayer->FindComponentByClass<UInventoryComponent>())
        {
            if (InvComp->GetCurrentWeapon() != this)
            {
                SetActorHiddenInGame(true);
                PrimaryActorTick.bCanEverTick = false;
            }
        }
    }
}

void AWeaponBase::GetLifetimeReplicatedProps(TArray<FLifetimeProperty> &OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);

    DOREPLIFETIME_CONDITION(AWeaponBase, bOnlyOwnerSee, COND_OwnerOnly);
    DOREPLIFETIME_CONDITION(AWeaponBase, bOwnerNoSee, COND_SkipOwner);
    DOREPLIFETIME_CONDITION(AWeaponBase, TPMeshComp, COND_SkipOwner);
    DOREPLIFETIME(AWeaponBase, GeneralWeaponData);
}

void AWeaponBase::OnRep_GeneralWeaponData(const FRuntimeWeaponData& PreviousData)
{
    if (PreviousData.WeaponAttachments != GeneralWeaponData.WeaponAttachments)
    {
        SpawnAttachments();
    }

    if (!GetWorldTimerManager().IsTimerActive(ShotDelay) &&
        GeneralWeaponData.CompletedReloadId >= LastOwnerReloadCommit)
    {
        PredictedClipSize = GeneralWeaponData.ClipSize;
    }
}

int32 AWeaponBase::GetLoadedAmmo() const
{
    return !HasAuthority() && PredictedClipSize != INDEX_NONE
        ? PredictedClipSize : GeneralWeaponData.ClipSize;
}

void AWeaponBase::SetStaticWeaponData(const FStaticWeaponData& NewWeaponData)
{
    BaseWeaponData = NewWeaponData;
    SpawnAttachments();
}

void AWeaponBase::SetTPAttachment()
{
    if (AFPSCharacter *CurrentPlayer = Cast<AFPSCharacter>(GetOwner()))
    {
        TPMeshComp->AttachToComponent(CurrentPlayer->GetThirdPersonMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale, GetStaticWeaponData()->TP_WeaponAttachmentSocketName);
    }
}

void AWeaponBase::SetSecondaryMagazineVisible(bool bVisible)
{
    if (!SecondaryMagazineAttachment)
    {
        return;
    }

    const bool bShow = bVisible && SecondaryMagazineAttachment->GetSkeletalMeshAsset()
        && MeshComp && MeshComp->DoesSocketExist(SecondaryMagazineSocket);
    SecondaryMagazineAttachment->SetVisibility(bShow);
    SecondaryMagazineAttachment->SetHiddenInGame(!bShow);
}

void AWeaponBase::SpawnAttachments()
{
    WeaponData = BaseWeaponData;
    DamageModifier = 0.0f;
    PelletPitchModifier = 0.0f;
    PelletYawModifier = 0.0f;
    VerticalRecoilModifier = 1.0f;
    HorizontalRecoilModifier = 1.0f;
    VerticalCameraOffset = 0.0f;

    WalkBlendSpace = WeaponData.BS_Walk;
    ADSWalkBlendSpace = WeaponData.BS_Ads_Walk;
    Anim_Idle = WeaponData.Anim_Idle;
    Anim_ADS_Idle = WeaponData.Anim_Ads_Idle;
    Anim_Sprint = WeaponData.Anim_Sprint;
    Anim_Jump_Start = WeaponData.Anim_Jump_Start;
    Anim_Jump_End = WeaponData.Anim_Jump_End;
    Anim_Fall = WeaponData.Anim_Fall;
    FP_WeaponEquip = WeaponData.FP_WeaponEquip;
    TP_WeaponEquip = WeaponData.TP_WeaponEquip;

    BarrelAttachment->SetSkeletalMesh(nullptr);
    MagazineAttachment->SetSkeletalMesh(nullptr);
    SecondaryMagazineAttachment->SetSkeletalMesh(nullptr);
    SightsAttachment->SetSkeletalMesh(nullptr);
    StockAttachment->SetSkeletalMesh(nullptr);
    GripAttachment->SetSkeletalMesh(nullptr);
    SetSecondaryMagazineVisible(false);

    if (WeaponData.bHasAttachments && WeaponData.AttachmentsDataTable != nullptr)
    {
        for (FName RowName : GeneralWeaponData.WeaponAttachments)
        {
            // Going through each of our attachments and updating our static weapon data accordingly
            const FAttachmentData* AttachmentData = WeaponData.AttachmentsDataTable->FindRow<FAttachmentData>(RowName, RowName.ToString(), true);

            if (AttachmentData)
            {
                DamageModifier += AttachmentData->BaseDamageImpact;
                PelletPitchModifier += AttachmentData->WeaponPitchVariationImpact;
                PelletYawModifier += AttachmentData->WeaponYawVariationImpact;
                HorizontalRecoilModifier += AttachmentData->HorizontalRecoilMultiplier;
                VerticalRecoilModifier += AttachmentData->VerticalRecoilMultiplier;

                if (AttachmentData->AttachmentType == EAttachmentType::Barrel)
                {

                    BarrelAttachment->SetSkeletalMesh(AttachmentData->AttachmentMesh);
                    WeaponData.MuzzleLocation = AttachmentData->MuzzleLocationOverride;
                    WeaponData.ParticleSpawnLocation = AttachmentData->ParticleSpawnLocationOverride;
                    WeaponData.bSilenced = AttachmentData->bSilenced;
                }
                else if (AttachmentData->AttachmentType == EAttachmentType::Magazine)
                {
                    MagazineAttachment->SetSkeletalMesh(AttachmentData->AttachmentMesh);
                    SetSecondaryMagazineVisible(false);
                    SecondaryMagazineAttachment->SetSkeletalMesh(AttachmentData->AttachmentMesh);
                    
                    if (AttachmentData->FiringSoundOverride) WeaponData.FireSound = AttachmentData->FiringSoundOverride;
                    if (AttachmentData->SilencedFiringSoundOverride) WeaponData.SilencedSound = AttachmentData->SilencedFiringSoundOverride;
                    
                    WeaponData.RateOfFire = AttachmentData->FireRate;
                    WeaponData.bAutomaticFire = AttachmentData->AutomaticFire;
                    
                    if (AttachmentData->VerticalRecoilCurve) WeaponData.VerticalRecoilCurve = AttachmentData->VerticalRecoilCurve;
                    if (AttachmentData->HorizontalRecoilCurve) WeaponData.HorizontalRecoilCurve = AttachmentData->HorizontalRecoilCurve;
                    if (AttachmentData->RecoilCameraShake) WeaponData.RecoilCameraShake = AttachmentData->RecoilCameraShake;
                    
                    WeaponData.bIsShotgun = AttachmentData->bIsShotgun;
                    WeaponData.ShotgunRange = AttachmentData->ShotgunRange;
                    WeaponData.ShotgunPellets = AttachmentData->ShotgunPellets;
                    
                    if (AttachmentData->EmptyWeaponReload) WeaponData.EmptyWeaponReload = AttachmentData->EmptyWeaponReload;
                    if (AttachmentData->WeaponReload) WeaponData.WeaponReload = AttachmentData->WeaponReload;
                    if (AttachmentData->WeaponIdle) WeaponData.WeaponIdle = AttachmentData->WeaponIdle;
                    if (AttachmentData->FP_EmptyPlayerReload) WeaponData.FP_EmptyPlayerReload = AttachmentData->FP_EmptyPlayerReload;
                    if (AttachmentData->TP_EmptyPlayerReload) WeaponData.TP_EmptyPlayerReload = AttachmentData->TP_EmptyPlayerReload;
                    if (AttachmentData->FP_PlayerReload) WeaponData.FP_PlayerReload = AttachmentData->FP_PlayerReload;
                    if (AttachmentData->TP_PlayerReload) WeaponData.TP_PlayerReload = AttachmentData->TP_PlayerReload;
                    if (AttachmentData->Gun_Shot) WeaponData.Gun_Shot = AttachmentData->Gun_Shot;
                    if (AttachmentData->ShotGun_Shot2) WeaponData.ShotGun_Shot2 = AttachmentData->ShotGun_Shot2;
                    if (AttachmentData->FP_Player_Shot) WeaponData.FP_Player_Shot = AttachmentData->FP_Player_Shot;
                    if (AttachmentData->TP_Player_Shot) WeaponData.TP_Player_Shot = AttachmentData->TP_Player_Shot;
                    if (AttachmentData->FP_Player_ADS_Shot) WeaponData.FP_Player_ADS_Shot = AttachmentData->FP_Player_ADS_Shot;
                    if (AttachmentData->TP_Player_ADS_Shot) WeaponData.TP_Player_ADS_Shot = AttachmentData->TP_Player_ADS_Shot;
                    
                    WeaponData.bWaitForAnim = AttachmentData->bWaitForAnim;
                    WeaponData.bPreventRapidManualFire = AttachmentData->bPreventRapidManualFire;
                }
                else if (AttachmentData->AttachmentType == EAttachmentType::Sights)
                {
                    SightsAttachment->SetSkeletalMesh(AttachmentData->AttachmentMesh);
                    VerticalCameraOffset = AttachmentData->VerticalCameraOffset;
                    WeaponData.bAimingFOV = AttachmentData->bAimingFOV;
                    WeaponData.AimingFOVChange = AttachmentData->AimingFOVChange;
                    WeaponData.ScopeMagnification = AttachmentData->ScopeMagnification;
                    WeaponData.UnmagnifiedLFoV = AttachmentData->UnmagnifiedLFoV;
                }
                else if (AttachmentData->AttachmentType == EAttachmentType::Stock)
                {
                    StockAttachment->SetSkeletalMesh(AttachmentData->AttachmentMesh);
                }
                else if (AttachmentData->AttachmentType == EAttachmentType::Grip)
                {
                    GripAttachment->SetSkeletalMesh(AttachmentData->AttachmentMesh);
                    if (AttachmentData->FP_WeaponEquip)
                    {
                        WeaponData.FP_WeaponEquip = AttachmentData->FP_WeaponEquip;
                    }
                    if (AttachmentData->TP_WeaponEquip)
                    {
                        WeaponData.TP_WeaponEquip = AttachmentData->TP_WeaponEquip;
                    }
                    if (AttachmentData->BS_Walk)
                    {
                        WalkBlendSpace = AttachmentData->BS_Walk;
                    }
                    if (AttachmentData->BS_Ads_Walk)
                    {
                        ADSWalkBlendSpace = AttachmentData->BS_Ads_Walk;
                    }
                    if (AttachmentData->Anim_Idle)
                    {
                        Anim_Idle = AttachmentData->Anim_Idle;
                    }
                    if (AttachmentData->Anim_Sprint)
                    {
                        Anim_Sprint = AttachmentData->Anim_Sprint;
                    }
                    if (AttachmentData->Anim_Ads_Idle)
                    {
                        Anim_ADS_Idle = AttachmentData->Anim_Ads_Idle;
                    }
                    if (AttachmentData->Anim_Jump_Start)
                    {
                        Anim_Jump_Start = AttachmentData->Anim_Jump_Start;
                    }
                    if (AttachmentData->Anim_Jump_End)
                    {
                        Anim_Jump_End = AttachmentData->Anim_Jump_End;
                    }
                    if (AttachmentData->Anim_Fall)
                    {
                        Anim_Fall = AttachmentData->Anim_Fall;
                    }
                }
            }
        }
    }
}

void AWeaponBase::StartFire(FVector CameraLocation, FRotator CameraRotation)
{
    if (GetWorldTimerManager().IsTimerActive(ShotDelay))
    {
        return;
    }

    if (WeaponData.bAutomaticFire && GetLoadedAmmo() > 0 && GetWorld()->GetTimeSeconds() + 0.001 < NextShotTime)
    {
        ScheduleNextAutomaticShot();
        return;
    }

    if (Fire(CameraLocation, CameraRotation))
    {
        ScheduleNextAutomaticShot();
    }
}

void AWeaponBase::ScheduleNextAutomaticShot()
{
    if (WeaponData.bAutomaticFire && FMath::IsFinite(WeaponData.RateOfFire) &&
        WeaponData.RateOfFire > 0.0f && GetLoadedAmmo() > 0 && !bIsReloading)
    {
        const float Delay = static_cast<float>(NextShotTime - GetWorld()->GetTimeSeconds());
        GetWorldTimerManager().SetTimer(ShotDelay, this, &AWeaponBase::AutomaticFireTimerCallback,
            FMath::Max(0.001f, Delay), false);
    }
}

void AWeaponBase::AutomaticFireTimerCallback()
{
    AFPSCharacter* Character = Cast<AFPSCharacter>(GetOwner());
    if (!Character || !Character->GetWantsToFire() || !Character->CanUseWeaponForFire(this))
    {
        StopFire();
        return;
    }

    if (Character->IsLocallyControlled())
    {
        const UCameraComponent* Camera = Character->GetCameraComponent();
        Fire(Camera->GetComponentLocation(), Camera->GetComponentRotation());
    }
    else if (HasAuthority())
    {
        Fire(Character->GetWeaponViewOrigin(), Character->GetBaseAimRotation());
    }
    ScheduleNextAutomaticShot();
}

void AWeaponBase::StopFire()
{
    GetWorldTimerManager().ClearTimer(ShotDelay);
    if (bRecoilBurstActive && bShouldRecover && RecoveryCurve)
    {
        bCaptureRecoveryStart = true;
        RecoilRecoveryTimeline.PlayFromStart();
    }
    bRecoilBurstActive = false;
}

bool AWeaponBase::Fire(const FVector& CameraLocation, const FRotator& CameraRotation)
{
    AFPSCharacter* Character = Cast<AFPSCharacter>(GetOwner());
    if (!Character || !Character->CanUseWeaponForFire(this) || bIsReloading)
    {
        return false;
    }

    const bool bAuthority = HasAuthority();
    const int32 LoadedAmmo = GetLoadedAmmo();
    if (LoadedAmmo <= 0)
    {
        StopFire();
        if (bAuthority && !Character->TryBeginReload(this, EReloadReason::AutomaticEmpty))
        {
            Multi_Fire_NoBullets();
        }
        return false;
    }

    const double Now = GetWorld()->GetTimeSeconds();
    if (Now + 0.001 < NextShotTime)
    {
        return false;
    }

    if (bAuthority)
    {
        --GeneralWeaponData.ClipSize;
    }
    else
    {
        PredictedClipSize = LoadedAmmo - 1;
    }

    const bool bAiming = Character->IsPlayerAiming();
    if (Character->IsLocallyControlled())
    {
        ApplyRecoil(*Character, bAiming);
    }

    const float SpreadAngle = bAiming ? WeaponData.ADSSpreadAngle : WeaponData.HipFireSpreadAngle;
    const float Cone = FMath::DegreesToRadians(FMath::Clamp(
        FMath::IsFinite(SpreadAngle) ? SpreadAngle : 0.0f, 0.0f, 89.0f));
    const FVector AimDirection = CameraRotation.Vector();
    const FVector ShotDirection = Cone > 0.0f ? FMath::VRandCone(AimDirection, Cone) : AimDirection;
    const float PelletSpread = FMath::Max(FMath::Abs(WeaponData.WeaponPitchVariation + PelletPitchModifier),
        FMath::Abs(WeaponData.WeaponYawVariation + PelletYawModifier));
    const float PelletCone = WeaponData.bIsShotgun && FMath::IsFinite(PelletSpread)
        ? FMath::DegreesToRadians(FMath::Clamp(PelletSpread, 0.0f, 89.0f)) : 0.0f;
    const int32 PelletCount = WeaponData.bIsShotgun ? WeaponData.ShotgunPellets : 1;
    const float TraceRange = WeaponData.bIsShotgun ? WeaponData.ShotgunRange : WeaponData.LengthMultiplier;
    FCollisionQueryParams QueryParams;
    QueryParams.AddIgnoredActor(this);
    QueryParams.AddIgnoredActor(Character);
    QueryParams.bTraceComplex = false;
    QueryParams.bReturnPhysicalMaterial = true;

    for (int32 Pellet = 0; Pellet < PelletCount; ++Pellet)
    {
        const FVector Direction = PelletCone > 0.0f ? FMath::VRandCone(ShotDirection, PelletCone) : ShotDirection;
        const FVector TraceEnd = CameraLocation + Direction * TraceRange;
        FHitResult Hit;
        const bool bHit = GetWorld()->LineTraceSingleByChannel(
            Hit, CameraLocation, TraceEnd, ECC_GameTraceChannel1, QueryParams);
        if (bHit)
        {
            if (bAuthority && Hit.GetActor())
            {
                const float RangeSample = WeaponData.DamageFalloffCurve
                    ? WeaponData.DamageFalloffCurve->GetFloatValue(Hit.Distance) : 1.0f;
                const float RangeMult = FMath::IsFinite(RangeSample) ? FMath::Clamp(RangeSample, 0.0f, 1.0f) : 1.0f;
                const float HeadMult = WeaponData.HeadshotDamageSurface &&
                    Hit.PhysMaterial.Get() == WeaponData.HeadshotDamageSurface ? WeaponData.HeadshotMultiplier : 1.0f;
                UGameplayStatics::ApplyPointDamage(Hit.GetActor(),
                    (WeaponData.BaseDamage + DamageModifier) * RangeMult * HeadMult,
                    Direction, Hit, Character->GetController(), this, DamageType);
            }

            if (UInventoryComponent* Inventory = Character->GetInventoryComponent())
            {
                Inventory->EventHitActor.Broadcast(Hit);
            }
        }
        else
        {
            Hit.Location = TraceEnd;
        }

        if (bShowDebug)
        {
            const USkeletalMeshComponent* TraceMesh = WeaponData.bHasAttachments &&
                BarrelAttachment->DoesSocketExist(WeaponData.MuzzleLocation) ? BarrelAttachment : MeshComp;
            DrawDebugLine(GetWorld(), TraceMesh->GetSocketLocation(WeaponData.MuzzleLocation),
                Hit.Location, FColor::Red, false, 10.0f, 0, 2.0f);
            if (bDrawObstructiveDebugs)
            {
                DrawDebugLine(GetWorld(), CameraLocation, TraceEnd, FColor::Green, false, 10.0f, 0, 2.0f);
            }
        }

        if (bAuthority) Multi_Fire(Hit);
        else PlayHitVFX(Hit);
    }

    const UAnimSequence* ShotAnimation = bUseSecondShotgunAnimation && WeaponData.ShotGun_Shot2
        ? WeaponData.ShotGun_Shot2 : WeaponData.Gun_Shot;
    const float CycleTime = WeaponData.bWaitForAnim && ShotAnimation ? ShotAnimation->GetPlayLength() : 0.0f;
    const float ShotInterval = (WeaponData.bAutomaticFire || WeaponData.bPreventRapidManualFire) &&
        FMath::IsFinite(WeaponData.RateOfFire) && WeaponData.RateOfFire > 0.0f ? 60.0f / WeaponData.RateOfFire : 0.0f;
    NextShotTime = Now + FMath::Max(ShotInterval, CycleTime);
    ShotAnimationEndTime = Now + CycleTime;

    if (bAuthority) Multi_FireOnce();
    else PlayFireVFX();

    if (!WeaponData.bAutomaticFire || LoadedAmmo == 1)
    {
        StopFire();
    }
    if (bAuthority && LoadedAmmo == 1)
    {
        Character->TryBeginReload(this, EReloadReason::AutomaticEmpty);
    }

    return true;
}

bool AWeaponBase::Multi_Fire_Validate(FHitResult HitResult)
{
    return true;
}
void AWeaponBase::Multi_Fire_Implementation(FHitResult HitResult)
{
    AFPSCharacter* Char = Cast<AFPSCharacter>(GetOwner());
    if (Char && Char->IsLocallyControlled() && !HasAuthority()) return; // Prevent double-VFX on predicting Client
    PlayHitVFX(HitResult);
}

void AWeaponBase::PlayHitVFX(FHitResult HitResult)
{
    USkeletalMeshComponent* TargetMuzzleMesh = MeshComp;
    if (AFPSCharacter* PlayerCharacter = Cast<AFPSCharacter>(GetOwner()))
    {
        if (PlayerCharacter->IsLocallyControlled())
        {
            TargetMuzzleMesh = (WeaponData.bHasAttachments && BarrelAttachment->DoesSocketExist(WeaponData.ParticleSpawnLocation)) ? BarrelAttachment : MeshComp;
        }
        else
        {
            TargetMuzzleMesh = TPMeshComp;
        }
    }

    const FRotator ParticleRotation = (HitResult.Location - TargetMuzzleMesh->GetSocketLocation(WeaponData.MuzzleLocation)).Rotation();

    // Spawns the bullet trace properly, ignoring if null in the datatable
    UNiagaraFunctionLibrary::SpawnSystemAtLocation(
        GetWorld(), 
        WeaponData.BulletTrace, 
        TargetMuzzleMesh->GetSocketLocation(WeaponData.ParticleSpawnLocation), 
        ParticleRotation
    );

    // Selecting the hit effect based on the hit physical surface material (hit.PhysMaterial.Get()) and spawning it (Niagara)

    if (!HitResult.bBlockingHit)
    {
        return;
    }

    const UPhysicalMaterial* Material = HitResult.PhysMaterial.Get();
    if (Material && (Material == WeaponData.NormalDamageSurface || Material == WeaponData.HeadshotDamageSurface))
    {
        UNiagaraFunctionLibrary::SpawnSystemAttached(WeaponData.EnemyHitEffect, HitResult.GetComponent(), "", HitResult.ImpactPoint, FRotator::ZeroRotator, EAttachLocation::KeepWorldPosition, false);
    }

    else if (Material && Material == WeaponData.GroundSurface)
    {
        UNiagaraFunctionLibrary::SpawnSystemAttached(WeaponData.GroundHitEffect, HitResult.GetComponent(), "", HitResult.ImpactPoint, FRotator::ZeroRotator, EAttachLocation::KeepWorldPosition, false);
    }
    else if (Material && Material == WeaponData.RockSurface)
    {
        UNiagaraFunctionLibrary::SpawnSystemAttached(WeaponData.RockHitEffect, HitResult.GetComponent(), "", HitResult.ImpactPoint, FRotator::ZeroRotator, EAttachLocation::KeepWorldPosition, false);
    }
    else
    {
        UNiagaraFunctionLibrary::SpawnSystemAttached(WeaponData.DefaultHitEffect, HitResult.GetComponent(), "", HitResult.ImpactPoint, FRotator::ZeroRotator, EAttachLocation::KeepWorldPosition, false);
    }
}

bool AWeaponBase::Multi_FireOnce_Validate()
{
    return true;
}
void AWeaponBase::Multi_FireOnce_Implementation()
{
    AFPSCharacter* Char = Cast<AFPSCharacter>(GetOwner());
    if (Char && Char->IsLocallyControlled() && !HasAuthority()) return; // Prevent double-VFX on predicting Client
    PlayFireVFX();
}

void AWeaponBase::PlayFireVFX()
{
    if (UAnimSequence* ShotAnimation = bUseSecondShotgunAnimation && WeaponData.ShotGun_Shot2
            ? WeaponData.ShotGun_Shot2 : WeaponData.Gun_Shot)
    {
        MeshComp->PlayAnimation(ShotAnimation, false);
        if (CanPlayWeaponAnimation(TPMeshComp, ShotAnimation))
        {
            TPMeshComp->PlayAnimation(ShotAnimation, false);
        }
    }
    if (WeaponData.bIsShotgun && WeaponData.ShotGun_Shot2)
    {
        bUseSecondShotgunAnimation = !bUseSecondShotgunAnimation;
    }

    UNiagaraFunctionLibrary::SpawnSystemAttached(EjectedCasing, MagazineAttachment, FName("ejection_port"),
        FVector::ZeroVector, FRotator(0.0f, 270.0f, 0.0f), EAttachLocation::SnapToTarget, true, true);

    if (AFPSCharacter* PlayerCharacter = Cast<AFPSCharacter>(GetOwner()))
    {
        UAnimMontage* TargetMontage = nullptr;

        if (PlayerCharacter->IsLocallyControlled())
        {
            TargetMontage = PlayerCharacter->IsPlayerAiming() && WeaponData.FP_Player_ADS_Shot ? WeaponData.FP_Player_ADS_Shot : WeaponData.FP_Player_Shot;
            if (TargetMontage && PlayerCharacter->GetHandsMesh()->GetAnimInstance())
            {
                PlayerCharacter->GetHandsMesh()->GetAnimInstance()->Montage_Play(TargetMontage, 1.0f);
            }
        }
        else
        {
            TargetMontage = PlayerCharacter->IsPlayerAiming() && WeaponData.TP_Player_ADS_Shot ? WeaponData.TP_Player_ADS_Shot : WeaponData.TP_Player_Shot;
            if (TargetMontage && PlayerCharacter->GetThirdPersonMesh()->GetAnimInstance())
            {
                PlayerCharacter->GetThirdPersonMesh()->GetAnimInstance()->Montage_Play(TargetMontage, 1.0f);
            }
        }
    }

    // Determines which mesh to attach the VFX to based on perspective
    USkeletalMeshComponent* TargetVFXMesh = MeshComp;

    if (AFPSCharacter* PlayerCharacter = Cast<AFPSCharacter>(GetOwner()))
    {
        if (PlayerCharacter->IsLocallyControlled())
        {
            TargetVFXMesh = (WeaponData.bHasAttachments && BarrelAttachment->DoesSocketExist(WeaponData.ParticleSpawnLocation)) ? BarrelAttachment : MeshComp;
        }
        else
        {
            TargetVFXMesh = TPMeshComp;
        }
    }

    if (TargetVFXMesh)
    {
        // Spawns the muzzle flash attached to the designated socket
        UNiagaraFunctionLibrary::SpawnSystemAttached(
            WeaponData.MuzzleFlash,
            TargetVFXMesh,
            WeaponData.ParticleSpawnLocation,
            FVector::ZeroVector,
            FRotator::ZeroRotator,
            EAttachLocation::SnapToTarget,
            true
        );
    }

    // Spawning the firing sound
    if (WeaponData.bSilenced)
    {
        UGameplayStatics::PlaySoundAtLocation(GetWorld(), WeaponData.SilencedSound, MeshComp->GetSocketLocation(WeaponData.MuzzleLocation));
    }
    else
    {
        UGameplayStatics::PlaySoundAtLocation(GetWorld(), WeaponData.FireSound, MeshComp->GetSocketLocation(WeaponData.MuzzleLocation));
    }
}

bool AWeaponBase::Multi_Fire_NoBullets_Validate()
{
    return true;
}
void AWeaponBase::Multi_Fire_NoBullets_Implementation()
{
    PlayNoBulletsVFX();
}

void AWeaponBase::PlayNoBulletsVFX()
{
    UGameplayStatics::PlaySoundAtLocation(GetWorld(), WeaponData.EmptyFireSound,
        MeshComp->GetSocketLocation(WeaponData.MuzzleLocation));
}

void AWeaponBase::ApplyRecoil(AFPSCharacter& Character, bool bAiming)
{
    APlayerController* Controller = Cast<APlayerController>(Character.GetController());
    if (!Controller)
    {
        return;
    }

    const double Now = GetWorld()->GetTimeSeconds();
    if (!bRecoilBurstActive)
    {
        RecoilRecoveryTimeline.Stop();
        ControlRotation = Controller->GetControlRotation();
        BurstStartTime = Now;
        bRecoilBurstActive = true;
        bShouldRecover = true;
    }

    const float BurstSeconds = static_cast<float>(Now - BurstStartTime);
    const float HipMultiplier = !bAiming && FMath::IsFinite(WeaponData.HipRecoilMultiplier)
        ? FMath::Max(WeaponData.HipRecoilMultiplier, 0.0f) : 1.0f;
    if (WeaponData.VerticalRecoilCurve)
    {
        Controller->AddPitchInput(WeaponData.VerticalRecoilCurve->GetFloatValue(BurstSeconds) *
            VerticalRecoilModifier * HipMultiplier);
    }
    if (WeaponData.HorizontalRecoilCurve)
    {
        Controller->AddYawInput(WeaponData.HorizontalRecoilCurve->GetFloatValue(BurstSeconds) *
            HorizontalRecoilModifier * HipMultiplier);
    }
    if (WeaponData.RecoilCameraShake)
    {
        Controller->ClientStartCameraShake(WeaponData.RecoilCameraShake);
    }
}

void AWeaponBase::CancelRecoilRecovery()
{
    bShouldRecover = false;
    RecoilRecoveryTimeline.Stop();
}

bool AWeaponBase::CanBeginReload(bool bEmptyOnly) const
{
    const int32 LoadedAmmo = GeneralWeaponData.ClipSize;
    const int32 Capacity = GeneralWeaponData.ClipCapacity;
    const int32 AllowedAmmo = Capacity + (LoadedAmmo > 0 && WeaponData.bCanBeChambered ? 1 : 0);
    return HasAuthority() && !bIsReloading && Capacity > 0 && LoadedAmmo < AllowedAmmo &&
        (!bEmptyOnly || LoadedAmmo <= 0);
}

void AWeaponBase::BeginReload()
{
    bIsReloading = true;
    bReloadStartedEmpty = GeneralWeaponData.ClipSize <= 0;
    ++ActiveReloadId;
    StopFire();

    const UAnimMontage* Hands = bReloadStartedEmpty ? WeaponData.FP_EmptyPlayerReload : WeaponData.FP_PlayerReload;
    const UAnimMontage* ThirdPerson = bReloadStartedEmpty ? WeaponData.TP_EmptyPlayerReload : WeaponData.TP_PlayerReload;
    const UAnimSequenceBase* WeaponAnimation = Cast<UAnimSequenceBase>(
        bReloadStartedEmpty ? WeaponData.EmptyWeaponReload : WeaponData.WeaponReload);
    const float Duration = Hands ? Hands->GetPlayLength() : ThirdPerson ? ThirdPerson->GetPlayLength()
        : WeaponAnimation ? WeaponAnimation->GetPlayLength() : 2.0f;
    GetWorldTimerManager().SetTimer(ReloadingDelay, this, &AWeaponBase::UpdateAmmo,
        FMath::Max(0.01f, Duration), false);
    Multi_StartReload(ActiveReloadId, bReloadStartedEmpty);
}

void AWeaponBase::CancelReload()
{
    if (!bIsReloading)
    {
        return;
    }
    if (HasAuthority())
    {
        GetWorldTimerManager().ClearTimer(ReloadingDelay);
        Multi_EndReload(ActiveReloadId, bReloadStartedEmpty, false, GeneralWeaponData.ClipSize);
    }
    else
    {
        Multi_EndReload_Implementation(ActiveReloadId, bReloadStartedEmpty, false, 0);
    }
}

void AWeaponBase::Multi_StartReload_Implementation(uint32 ReloadId, bool bEmpty)
{
    AFPSCharacter* Character = Cast<AFPSCharacter>(GetOwner());
    if (!Character || ReloadId < ActiveReloadId)
    {
        return;
    }

    ActiveReloadId = ReloadId;
    bIsReloading = true;
    bReloadStartedEmpty = bEmpty;
    StopFire();
    // The reload multicast and the owner's swap-finish RPC use different actor channels.
    bReloadInterruptedByTraversal = !HasAuthority() && Character->IsLocallyControlled() && Character->IsTraversalLocked();
    bReloadAnimationsDeferred = bReloadInterruptedByTraversal ||
        (!HasAuthority() && Character->IsLocallyControlled() && !Character->IsCurrentWeaponReady(this));
    if (!bReloadAnimationsDeferred)
    {
        PlayReloadAnimations(*Character, bEmpty);
    }
}

void AWeaponBase::PlayDeferredReloadAnimations(AFPSCharacter& Character)
{
    if (bReloadAnimationsDeferred && bIsReloading && !Character.IsTraversalLocked() && Character.IsCurrentWeaponReady(this))
    {
        bReloadAnimationsDeferred = false;
        PlayReloadAnimations(Character, bReloadStartedEmpty);
    }
}

void AWeaponBase::PlayReloadAnimations(AFPSCharacter& Character, bool bEmpty)
{
    UAnimationAsset* WeaponAnimation = bEmpty ? WeaponData.EmptyWeaponReload : WeaponData.WeaponReload;
    if (WeaponAnimation)
    {
        MeshComp->PlayAnimation(WeaponAnimation, false);
        if (CanPlayWeaponAnimation(TPMeshComp, WeaponAnimation))
        {
            TPMeshComp->PlayAnimation(WeaponAnimation, false);
        }
    }

    USkeletalMeshComponent* CharacterMesh = Character.IsLocallyControlled()
        ? Character.GetHandsMesh() : Character.GetThirdPersonMesh();
    UAnimMontage* Montage = Character.IsLocallyControlled()
        ? (bEmpty ? WeaponData.FP_EmptyPlayerReload : WeaponData.FP_PlayerReload)
        : (bEmpty ? WeaponData.TP_EmptyPlayerReload : WeaponData.TP_PlayerReload);
    if (UAnimInstance* AnimInstance = CharacterMesh->GetAnimInstance(); AnimInstance && Montage)
    {
        AnimInstance->Montage_Play(Montage);
    }
}

void AWeaponBase::StopReloadAnimations(AFPSCharacter& Character)
{
    const bool bLocal = Character.IsLocallyControlled();
    USkeletalMeshComponent* CharacterMesh = bLocal ? Character.GetHandsMesh() : Character.GetThirdPersonMesh();
    UAnimMontage* Montage = bLocal
        ? (bReloadStartedEmpty ? WeaponData.FP_EmptyPlayerReload : WeaponData.FP_PlayerReload)
        : (bReloadStartedEmpty ? WeaponData.TP_EmptyPlayerReload : WeaponData.TP_PlayerReload);
    if (UAnimInstance* AnimInstance = CharacterMesh->GetAnimInstance(); AnimInstance && Montage)
    {
        AnimInstance->Montage_Stop(0.1f, Montage);
    }
}

void AWeaponBase::Multi_EndReload_Implementation(uint32 ReloadId, bool bEmpty, bool bCompleted, int32 LoadedAmmo)
{
    if (ReloadId != ActiveReloadId || bEmpty != bReloadStartedEmpty || !bIsReloading)
    {
        return;
    }

    bIsReloading = false;
    const bool bHadReloadAnimations = !bReloadAnimationsDeferred;
    const bool bResumeAfterTraversalCancel = bReloadInterruptedByTraversal && !bEmpty;
    bReloadAnimationsDeferred = false;
    bReloadInterruptedByTraversal = false;
    AFPSCharacter* Character = Cast<AFPSCharacter>(GetOwner());
    if (Character && !bCompleted && bHadReloadAnimations)
    {
        StopReloadAnimations(*Character);
    }

    ResetWeaponMeshPoseToIdle();

    if (Character && Character->IsLocallyControlled() && (bCompleted || bResumeAfterTraversalCancel))
    {
        if (bCompleted && !HasAuthority())
        {
            LastOwnerReloadCommit = ReloadId;
            PredictedClipSize = LoadedAmmo;
        }
        if (bCompleted)
        {
            Character->OnWeaponReloadCompleted(this);
        }
        else if (Character->IsCurrentWeaponReady(this))
        {
            // The authority can confirm the tactical reload cancel after predicted traversal has ended.
            Character->ResumeFireInput();
        }
    }
}

bool AWeaponBase::ConfigureThirdPersonMuzzleSocket(const USkeletalMesh* FirstPersonMesh, USkeletalMesh* ThirdPersonMesh)
{
#if WITH_EDITOR
    if (!FirstPersonMesh || !ThirdPersonMesh || FirstPersonMesh->GetSkeleton() == ThirdPersonMesh->GetSkeleton())
    {
        return false;
    }

    const FName MuzzleName(TEXT("MuzzleSocket"));
    const FName GripName(TEXT("Grip"));
    const USkeletalMeshSocket* SourceSocket = FirstPersonMesh->FindSocket(MuzzleName);
    const FReferenceSkeleton& FirstPersonRef = FirstPersonMesh->GetRefSkeleton();
    const FReferenceSkeleton& ThirdPersonRef = ThirdPersonMesh->GetRefSkeleton();
    if (!SourceSocket || SourceSocket->BoneName != GripName ||
        FirstPersonRef.GetNum() == 0 || FirstPersonRef.GetBoneName(0) != GripName ||
        ThirdPersonRef.GetNum() != 1 || ThirdPersonRef.GetBoneName(0) != GripName)
    {
        return false;
    }

    const FTransform SourceLocal(SourceSocket->RelativeRotation, SourceSocket->RelativeLocation, SourceSocket->RelativeScale);
    const FTransform HalfTurn(FRotator(0.0, 180.0, 0.0));
    const FTransform TargetComponent = SourceLocal * FirstPersonRef.GetRefBonePose()[0] * HalfTurn;
    const FTransform TargetLocal = TargetComponent.GetRelativeTransform(ThirdPersonRef.GetRefBonePose()[0]);

    USkeletalMeshSocket* TargetSocket = ThirdPersonMesh->FindSocket(MuzzleName);
    ThirdPersonMesh->Modify();
    if (!TargetSocket)
    {
        TargetSocket = NewObject<USkeletalMeshSocket>(ThirdPersonMesh, NAME_None, RF_Transactional);
        TargetSocket->SocketName = MuzzleName;
        TargetSocket->BoneName = GripName;
        ThirdPersonMesh->AddSocket(TargetSocket, true);
    }

    TargetSocket->Modify();
    TargetSocket->BoneName = GripName;
    TargetSocket->RelativeLocation = TargetLocal.GetTranslation();
    TargetSocket->RelativeRotation = TargetLocal.Rotator();
    TargetSocket->RelativeScale = TargetLocal.GetScale3D();
    ThirdPersonMesh->MarkPackageDirty();
    return true;
#else
    return false;
#endif
}

void AWeaponBase::ResetWeaponMeshPoseToIdle()
{
    for (USkeletalMeshComponent* WeaponMesh : {MeshComp, TPMeshComp})
    {
        if (UAnimInstance* AnimInstance = WeaponMesh->GetAnimInstance())
        {
            AnimInstance->Montage_Stop(0.0f);
        }

        if (CanPlayWeaponAnimation(WeaponMesh, WeaponData.WeaponIdle))
        {
            WeaponMesh->PlayAnimation(WeaponData.WeaponIdle, false);
            WeaponMesh->SetPosition(0.0f, false);
        }
        else if (WeaponMesh->GetAnimationMode() == EAnimationMode::AnimationSingleNode)
        {
            WeaponMesh->Stop();
            WeaponMesh->SetAnimation(nullptr);
        }
        WeaponMesh->RefreshBoneTransforms();
    }
    SetSecondaryMagazineVisible(false);
}

void AWeaponBase::Multi_SwapWeaponAnim_Implementation()
{
    if (AFPSCharacter *FPSCharacter = Cast<AFPSCharacter>(GetOwner()))
    {
        if (!HasAuthority() && FPSCharacter->IsLocallyControlled())
        {
            return;
        }
        if (FPSCharacter->IsLocallyControlled() && GetStaticWeaponData()->FP_WeaponEquip)
        {
            if (FPSCharacter->GetHandsMesh()->GetAnimInstance())
            {
                FPSCharacter->GetHandsMesh()->GetAnimInstance()->Montage_Play(GetStaticWeaponData()->FP_WeaponEquip, 1.0f);
            }
        }
        else if (!FPSCharacter->IsLocallyControlled() && GetStaticWeaponData()->TP_WeaponEquip)
        {
            if (FPSCharacter->GetThirdPersonMesh()->GetAnimInstance())
            {
                FPSCharacter->GetThirdPersonMesh()->GetAnimInstance()->Montage_Play(GetStaticWeaponData()->TP_WeaponEquip, 1.0f);
            }
        }
    }
}

void AWeaponBase::Multi_UnequipWeaponAnim_Implementation()
{
    if (AFPSCharacter *FPSCharacter = Cast<AFPSCharacter>(GetOwner()))
    {
        if (FPSCharacter->IsLocallyControlled())
        {
            return;
        }
        if (GetStaticWeaponData()->TP_WeaponUnequip && FPSCharacter->GetThirdPersonMesh()->GetAnimInstance())
        {
            FPSCharacter->GetThirdPersonMesh()->GetAnimInstance()->Montage_Play(GetStaticWeaponData()->TP_WeaponUnequip, 1.0f);
        }
    }
}

void AWeaponBase::UpdateAmmo()
{
    AFPSCharacter* Character = Cast<AFPSCharacter>(GetOwner());
    if (!HasAuthority() || !bIsReloading)
    {
        return;
    }
    if (!Character || !Character->IsCurrentWeaponReady(this) || !Character->CanCommitWeaponReload())
    {
        CancelReload();
        return;
    }

    GeneralWeaponData.ClipSize = GeneralWeaponData.ClipCapacity +
        (!bReloadStartedEmpty && WeaponData.bCanBeChambered ? 1 : 0);
    GeneralWeaponData.CompletedReloadId = ActiveReloadId;
    ForceNetUpdate();
    Multi_EndReload(ActiveReloadId, bReloadStartedEmpty, true, GeneralWeaponData.ClipSize);
}

// Called every frame
void AWeaponBase::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    RecoilRecoveryTimeline.TickTimeline(DeltaTime);

    // Ensure consistent attachment for both Client and Server, fixing initialization race conditions
    if (AFPSCharacter* CurrentPlayer = Cast<AFPSCharacter>(GetOwner()))
    {
        // 1. Force Third Person Attachment (Legacy brute-force behavior)
        TPMeshComp->AttachToComponent(CurrentPlayer->GetThirdPersonMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale, GetStaticWeaponData()->TP_WeaponAttachmentSocketName);

        // 2. Intelligently force First Person Attachment if it failed during BeginPlay/OnRep_Owner
        if (MeshComp->GetAttachParent() == nullptr || MeshComp->GetAttachParent() != CurrentPlayer->GetHandsMesh())
        {
            MeshComp->AttachToComponent(CurrentPlayer->GetHandsMesh(), FAttachmentTransformRules::SnapToTargetNotIncludingScale, GetStaticWeaponData()->FP_WeaponAttachmentSocketName);
        }
    }

}

void AWeaponBase::HandleRecoveryProgress(float Value)
{
    const AFPSCharacter* Character = Cast<AFPSCharacter>(GetOwner());
    if (!Character || !Character->IsLocallyControlled())
    {
        return;
    }
    if (AController* Controller = Character->GetController())
    {
        if (bCaptureRecoveryStart)
        {
            RecoveryStartRotation = Controller->GetControlRotation();
            bCaptureRecoveryStart = false;
        }
        const FRotator Delta = (ControlRotation - RecoveryStartRotation).GetNormalized();
        Controller->SetControlRotation(RecoveryStartRotation + Delta * FMath::Clamp(Value, 0.0f, 1.0f));
    }
}
