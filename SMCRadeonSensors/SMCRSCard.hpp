// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#pragma once
#include <IOKit/IOService.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <stdatomic.h>

enum struct SMCRSChipFamily
{
    Unknown,
    SeaIslands,
    SouthernIslands,
    VolcanicIslands,
    ArcticIslands,
    Raven,
    Navi,
};

#ifdef DEBUG
inline const char* stringifyChipFamily(SMCRSChipFamily value)
{
    switch (value) {
        case SMCRSChipFamily::SeaIslands     : return "Sea Islands";
        case SMCRSChipFamily::SouthernIslands: return "Southern Islands";
        case SMCRSChipFamily::VolcanicIslands: return "Volcanic Islands";
        case SMCRSChipFamily::ArcticIslands  : return "Arctic Islands";
        case SMCRSChipFamily::Raven          : return "Raven";
        case SMCRSChipFamily::Navi           : return "Navi";
        default                              : return "Unknown";
    }
}
#endif

class SMCRSAttributes
{
    static constexpr UInt16 ChipFamilyMask = 7U;
    static constexpr UInt16 IsTHM11        = (1U << 3);
    static constexpr UInt16 SupportsPower  = (1U << 4);
    static constexpr UInt16 IsVega20       = (1U << 5);

    UInt16 value{0};

public:
    inline SMCRSChipFamily getFamily() const { return static_cast<SMCRSChipFamily>(this->value & ChipFamilyMask); }
    inline bool            isTHM11() const { return (this->value & IsTHM11) != 0; }
    inline bool            supportsPower() const { return (this->value & SupportsPower) != 0; }
    inline bool            isVega20() const { return (this->value & IsVega20) != 0; }

    inline void setFamily(SMCRSChipFamily value) { this->value |= static_cast<UInt16>(value); }
    inline void setIsTHM11() { this->value |= IsTHM11; }
    inline void setSupportsPower() { this->value |= SupportsPower; }
    inline void setIsVega20() { this->value |= IsVega20; }
};

enum struct Vega20MailboxStatus : UInt8
{
    Success,
    Disabled,
    NotVega20,
    PreflightTimeout,
    CompletionTimeout,
    Failed,
    UnknownCommand,
    RejectedPrerequisite,
    RejectedBusy,
    UnexpectedResponse,
    LifecycleUnavailable,
};

enum struct Vega20FrequencyLifecycleState : UInt32
{
    Running,
    Suspending,
    Suspended,
    NeedsRevalidation,
};

enum struct Vega20ClockDisableReason : UInt8
{
    None,
    PermanentMailboxFailure,
};

enum struct SMCRSGPUFrequency : UInt8
{
    Core,
    Memory,
};

enum struct Vega20ActivePowerTransactionStatus : UInt8
{
    Success,
    Invalid,
    MappingFailed,
    LifecycleUnavailable,
    PreflightNotReady,
    AppleTraffic,
    HighFailed,
    LowFailed,
    TransferFailed,
};

struct Vega20ActivePowerTransactionResult
{
    UInt32 response10{0xFFFFFFFFU};
    UInt32 response11{0xFFFFFFFFU};
    UInt32 response14{0xFFFFFFFFU};
    bool hardwareWriteStarted{false};
};

struct Vega20FrequencyLifecycleView
{
    Vega20FrequencyLifecycleState state{Vega20FrequencyLifecycleState::Running};
    UInt64 generation{0};
    UInt64 suspendCount{0};
    UInt64 wakeCount{0};
    UInt64 clockRevalidationAttempts{0};
    UInt64 clockRevalidationSuccesses{0};
    UInt64 clockRevalidationFailures{0};
    UInt32 clockLastMessage{0};
    UInt32 clockLastArgument{0};
    UInt32 clockLastResponse{0xFFFFFFFFU};
    Vega20MailboxStatus clockLastStatus{Vega20MailboxStatus::Disabled};
    Vega20ClockDisableReason clockDisableReason{Vega20ClockDisableReason::None};
    bool clockPermanentlyDisabled{false};
    bool clockPairValid{false};
    bool smuVersionValid{false};
    UInt64 fanRevalidationAttempts{0};
    UInt64 fanRevalidationSuccesses{0};
    UInt64 fanRevalidationFailures{0};
    UInt32 fanLastMessage{0};
    UInt32 fanLastResponse{0xFFFFFFFFU};
    Vega20MailboxStatus fanLastStatus{Vega20MailboxStatus::Disabled};
    bool fanPermanentlyDisabled{false};
    bool fanRPMValid{false};
};

using Vega20ActivePowerTrafficCheck = bool (*)(void* context);

class SMCRSCard : public OSObject
{
    OSDeclareDefaultStructors(SMCRSCard);

    IOPCIDevice*     dev{nullptr};
    volatile UInt32* rmmioPtr{nullptr};
    IOMemoryMap*     rmmio{nullptr};
    SMCRSAttributes  attributes{};
    IOLock*          regLock{nullptr};
    IOLock*          indLock{nullptr};
    IOLock*          smcLock{nullptr};
    IOLock*          vega20MP1RevalidationLock{nullptr};
    IOLock*          vega20ClockLock{nullptr};
    IOLock*          vega20FanLock{nullptr};
    UInt16           deviceID{0};
    UInt16           physicalVendorID{0};
    UInt64           physicalRegistryEntryID{0};
    _Atomic(UInt32)  vega20FrequencyLifecycleState;
    _Atomic(UInt64)  vega20FrequencyGeneration;
    _Atomic(UInt64)  vega20FrequencySuspendCount;
    _Atomic(UInt64)  vega20FrequencyWakeCount;
    bool             vega20ClockTelemetryEnabled{false};
    bool             vega20ClockTelemetryPermanentlyDisabled{false};
    bool             vega20ClockNeedsRevalidation{false};
    bool             vega20SmuVersionValid{false};
    bool             vega20ClockPairValid{false};
    UInt32           vega20SmuVersion{0};
    UInt32           vega20GFXCLKMHz{0};
    UInt32           vega20UCLKMHz{0};
    UInt64           vega20ClockLastSuccessNs{0};
    UInt64           vega20ClockLastAttemptNs{0};
    UInt64           vega20ClockRevalidationAttempts{0};
    UInt64           vega20ClockRevalidationSuccesses{0};
    UInt64           vega20ClockRevalidationFailures{0};
    UInt64           vega20ClockLastLoggedFailureGeneration{0xFFFFFFFFFFFFFFFFULL};
    UInt32           vega20ClockLastMessage{0};
    UInt32           vega20ClockLastArgument{0};
    UInt32           vega20ClockLastResponse{0xFFFFFFFFU};
    Vega20MailboxStatus vega20ClockLastStatus{Vega20MailboxStatus::Disabled};
    Vega20ClockDisableReason vega20ClockDisableReason{Vega20ClockDisableReason::None};
    bool             vega20FanTelemetryEnabled{false};
    bool             vega20FanTelemetryPermanentlyDisabled{false};
    bool             vega20FanNeedsRevalidation{false};
    bool             vega20FanRPMValid{false};
    UInt32           vega20FanRPM{0};
    UInt64           vega20FanLastSuccessNs{0};
    UInt64           vega20FanLastAttemptNs{0};
    UInt64           vega20FanRevalidationAttempts{0};
    UInt64           vega20FanRevalidationSuccesses{0};
    UInt64           vega20FanRevalidationFailures{0};
    UInt64           vega20FanLastLoggedFailureGeneration{0xFFFFFFFFFFFFFFFFULL};
    UInt32           vega20FanLastMessage{0};
    UInt32           vega20FanLastResponse{0xFFFFFFFFU};
    Vega20MailboxStatus vega20FanLastStatus{Vega20MailboxStatus::Disabled};

    IOReturn ensureRMMIOMapped();
    UInt32   readReg32(UInt32 reg);
    void     writeReg32(UInt32 reg, UInt32 val);
    UInt32   soc15ReadReg32(UInt32 reg);
    void     soc15WriteReg32(UInt32 reg, UInt32 val);
    UInt32   readIndirectSMC(UInt32 reg);
    void     writeIndirectSMC(UInt32 reg, UInt32 val);
    UInt32   smu7WaitForSMCResp();
    UInt32   smu7SendMessageToSMC(UInt32 message, UInt32 param = 0, UInt32* outData = nullptr);
    UInt32   smu9WaitForSMCResp();
    UInt32   smu9SendMessageToSMC(UInt32 message, UInt32 param = 0, UInt32* outData = nullptr);

    bool vega20WaitForSMCResp(UInt32* response);
    Vega20MailboxStatus
    vega20SendReadOnlyMessage(UInt32 message, UInt32 argument, UInt32* outData, UInt32* outResponse);
    bool     vega20IsExactDevice() const;
    bool     vega20IsPermanentMailboxFailure(Vega20MailboxStatus status) const;
    IOReturn vega20RefreshClockPairLocked();
    IOReturn vega20RecordClockFailureLocked(Vega20MailboxStatus status, const char* operation);
    Vega20MailboxStatus
    vega20SendFanReadOnlyMessage(UInt32* outData, UInt32* outResponse);
    bool vega20ActivePowerSendMessageLocked(UInt32 message, UInt32 argument,
                                             UInt32* response, bool* writeIssued);
    Vega20MailboxStatus vega20ProbeMP1Readiness(UInt32* version, UInt32* response);
    IOReturn vega20RefreshFanRPMLocked();
    IOReturn vega20RecordFanFailureLocked(Vega20MailboxStatus status);

    bool vega20ValidateWakeIdentityAndMapping();
    bool vega20CompleteMP1Revalidation();
    void vega20InvalidateClockStateLocked();
    void vega20InvalidateFanStateLocked();

    IOReturn smu7GetTemp(UInt16* data);
    IOReturn thm9GetTemp(UInt16* data);
    IOReturn thm11GetTemp(UInt16* data);
    IOReturn thm10GetTemp(UInt16* data);

    IOReturn smu7GetPowerPMStatus(float* data);
    IOReturn smu7GetPowerSMC(float* data);
    IOReturn smu9GetPower(float* data);

public:
    bool     initialise(IOPCIDevice* device);
    inline UInt16 getDeviceID() const { return this->deviceID; }
    inline bool   isExactVega20() const { return this->vega20IsExactDevice(); }
    bool getPhysicalPCIIdentity(UInt16* vendorID, UInt16* physicalDeviceID,
                                UInt64* registryEntryID) const;
    void suspendVega20MP1Telemetry();
    void markVega20MP1NeedsRevalidation();
    bool revalidateVega20MP1ForPower();
    bool supportsVega20MP1Lifecycle() const;
    void getVega20FrequencyLifecycleDiagnostics(Vega20FrequencyLifecycleView* view);
    Vega20FrequencyLifecycleState getVega20FrequencyLifecycleState() const;
    static const char* vega20FrequencyLifecycleStateName(Vega20FrequencyLifecycleState state);
    static const char* vega20MailboxStatusName(Vega20MailboxStatus status);
    static const char* vega20ClockDisableReasonName(Vega20ClockDisableReason reason);
    Vega20ActivePowerTransactionStatus vega20ActivePowerOneShotTransaction(
        UInt32 addressHigh, UInt32 addressLow, Vega20ActivePowerTrafficCheck trafficCheck,
        void* trafficContext, Vega20ActivePowerTransactionResult* result);
    IOReturn getTemperature(UInt16* data);
    bool     supportsPower();
    IOReturn getPower(float* data);
    bool     supportsFrequencyTelemetry();
    IOReturn getFrequency(SMCRSGPUFrequency frequency, UInt32* data);
    bool     supportsFanRPMTelemetry();
    IOReturn getFanRPM(UInt32* data);
};
