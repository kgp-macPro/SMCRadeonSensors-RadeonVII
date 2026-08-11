// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#pragma once
#include <IOKit/IOReturn.h>
#include <IOKit/IOTypes.h>

class SMCRSCard;

enum struct Vega20ActivePowerStage : UInt32
{
    Disabled,
    WaitingForEarlyIdentity,
    WaitingForTarget,
    WaitingForAppleInitialise,
    WaitingForAllocation,
    WaitingForService,
    PeriodicReady,
    Refreshing,
    Running,
    Suspended,
    NeedsRevalidation,
    FailedDisabled,
};

enum struct Vega20ActivePowerError : UInt32
{
    None,
    SurveyGateMissing,
    PassivePowerConflict,
    UnsupportedArchitecture,
    TransactionLockAllocationFailed,
    LiluRegistrationFailed,
    EarlyDeviceInfoUnavailable,
    EarlyRadeonMissing,
    EarlyIdentityAmbiguous,
    TargetSymbolRejected,
    TargetPatternRejected,
    TargetRouteFailed,
    AppleInitialiseFailed,
    ApplePECIContextInvalid,
    AppleAllocationFailed,
    AppleAllocationAddressInvalid,
    CardZeroRejected,
    PhysicalIdentityMismatch,
    PeriodicTimerUnavailable,
    SurveyHookUnavailable,
    AppleTrafficObserved,
    BufferUnavailable,
    DriverDramAddrHighFailed,
    DriverDramAddrLowFailed,
    TransferTableFailed,
    MetricsUnchanged,
    PowerImplausible,
};

struct Vega20ActivePowerView
{
    bool gateEnabled{false};
    bool surveyGateEnabled{false};
    bool passivePowerConflict{false};
    bool targetSeen{false};
    bool targetPatternMatch{false};
    bool allocatorHookRouted{false};
    bool allocatorResolved{false};
    bool allocatorCalled{false};
    bool bufferAllocated{false};
    bool bufferPrepared{false};
    bool cpuPointerValid{false};
    bool hardwareAddressValid{false};
    bool cardZeroEligible{false};
    bool periodicEnabled{false};
    bool terminalDisabled{false};
    bool powerValid{false};
    bool lifecycleSuspended{false};
    bool wakeRevalidationPending{false};
    bool wakeResourceValidated{false};
    bool allocationReusedAfterWake{false};
    bool allocationReacquiredAfterWake{false};
    bool earlyVega20Match{false};
    bool earlyIdentityAmbiguous{false};
    UInt16 earlyVendorID{0};
    UInt16 earlyDeviceID{0};
    UInt16 lateVendorID{0};
    UInt16 lateDeviceID{0};
    UInt32 liluRegistrationError{0};
    UInt32 allocatorCallCount{0};
    UInt32 refreshIntervalMs{0};
    UInt32 lastHighResponse{0xFFFFFFFFU};
    UInt32 lastLowResponse{0xFFFFFFFFU};
    UInt32 lastTransfer14Response{0xFFFFFFFFU};
    UInt32 currSocketPowerRaw{0};
    UInt32 powerWatts{0};
    UInt64 earlyRegistryEntryID{0};
    UInt64 lateRegistryEntryID{0};
    UInt64 refreshAttempts{0};
    UInt64 refreshSuccesses{0};
    UInt64 refreshSkippedBusy{0};
    UInt64 transactionCollisions{0};
    UInt64 lastSuccessAgeMs{0};
    UInt64 lifecycleGeneration{0};
    UInt64 lifecycleSuspendCount{0};
    UInt64 lifecycleWakeCount{0};
    UInt64 lifecycleRearmCount{0};
    UInt64 lifecycleBlockedRefreshes{0};
    UInt64 successfulAppleInitialiseCount{0};
    UInt64 allocationEpoch{0};
    Vega20ActivePowerStage terminalStage{Vega20ActivePowerStage::Disabled};
    Vega20ActivePowerError terminalError{Vega20ActivePowerError::None};
};

class Vega20ActivePowerOneShot
{
public:
    static constexpr UInt32 MetricsSize = 0x5C;
    static constexpr UInt32 CurrSocketPowerOffset = 0x24;
    static constexpr UInt32 MaximumEncodableWatts = 511;
    static constexpr UInt32 RefreshIntervalMs = 1000;
    static constexpr UInt32 QuietIntervalMs = 250;
    static constexpr UInt32 StaleIntervalMs = 3000;

    static void initialiseRouting();
    static bool diagnosticsRequested();
    static bool shouldRegisterPowerKey();
    static void setCardEligibility(bool cardZeroReady, UInt16 vendorID, UInt16 deviceID,
                                   UInt64 registryEntryID, bool exactVega20);
    static void setPeriodicPathReady(bool ready);
    static void clearPeriodicPathReady();
    static void suspendForSystemSleep(UInt64 generation);
    static void markNeedsWakeRevalidation(UInt64 generation);
    static bool tryResumeAfterWake(SMCRSCard* card);
    static IOReturn refresh(SMCRSCard* card);
    static IOReturn readPower(UInt32* watts);
    static void getDiagnostics(Vega20ActivePowerView* view);
    static const char* stageName(Vega20ActivePowerStage stage);
    static const char* errorName(Vega20ActivePowerError error);
};
