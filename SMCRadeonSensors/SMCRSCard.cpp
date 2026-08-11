// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#include "SMCRSCard.hpp"
#include "AMDCommon.hpp"
#include <Headers/kern_iokit.hpp>
#include <Headers/kern_time.hpp>

OSDefineMetaClassAndStructors(SMCRSCard, OSObject);

const char* SMCRSCard::vega20MailboxStatusName(Vega20MailboxStatus status)
{
    switch (status) {
        case Vega20MailboxStatus::Success             : return "success";
        case Vega20MailboxStatus::Disabled            : return "disabled";
        case Vega20MailboxStatus::NotVega20           : return "not-vega20";
        case Vega20MailboxStatus::LifecycleUnavailable: return "lifecycle-unavailable";
        case Vega20MailboxStatus::PreflightTimeout    : return "preflight-timeout";
        case Vega20MailboxStatus::CompletionTimeout   : return "completion-timeout";
        case Vega20MailboxStatus::Failed              : return "failed";
        case Vega20MailboxStatus::UnknownCommand      : return "unknown-command";
        case Vega20MailboxStatus::RejectedPrerequisite: return "rejected-prerequisite";
        case Vega20MailboxStatus::RejectedBusy        : return "rejected-busy";
        case Vega20MailboxStatus::UnexpectedResponse  : return "unexpected-response";
    }

    return "invalid-status";
}

const char* SMCRSCard::vega20FrequencyLifecycleStateName(Vega20FrequencyLifecycleState state)
{
    switch (state) {
        case Vega20FrequencyLifecycleState::Running          : return "Running";
        case Vega20FrequencyLifecycleState::Suspending       : return "Suspending";
        case Vega20FrequencyLifecycleState::Suspended        : return "Suspended";
        case Vega20FrequencyLifecycleState::NeedsRevalidation: return "NeedsRevalidation";
    }

    return "Invalid";
}

const char* SMCRSCard::vega20ClockDisableReasonName(Vega20ClockDisableReason reason)
{
    switch (reason) {
        case Vega20ClockDisableReason::None                   : return "NONE";
        case Vega20ClockDisableReason::PermanentMailboxFailure:
            return "PERMANENT_MAILBOX_CLASSIFICATION";
    }

    return "INVALID";
}

static const char* stringifyVega20MailboxStatus(Vega20MailboxStatus status)
{
    return SMCRSCard::vega20MailboxStatusName(status);
}

IOReturn SMCRSCard::ensureRMMIOMapped()
{
    if (this->rmmio == nullptr) {
        IOLockLock(this->regLock);
        this->dev->setMemoryEnable(true);
        this->dev->setBusMasterEnable(true);
        auto bar5 = this->attributes.getFamily() >= SMCRSChipFamily::SouthernIslands;
        this->rmmio =
            this->dev->mapDeviceMemoryWithRegister(bar5 ? kIOPCIConfigBaseAddress5 : kIOPCIConfigBaseAddress2);
        if (this->rmmio == nullptr || !this->rmmio->getLength()) {
            SYSLOG("RSCard", "Failed to map BAR%d", bar5 ? 5 : 2);
            OSSafeReleaseNULL(this->rmmio);
            IOLockUnlock(this->regLock);
            return kIOReturnDeviceError;
        }
        this->rmmioPtr = reinterpret_cast<volatile UInt32*>(this->rmmio->getVirtualAddress());
        if (this->rmmioPtr == nullptr) {
            SYSLOG("RSCard", "Failed to get virtual address for BAR%d", bar5 ? 5 : 2);
            OSSafeReleaseNULL(this->rmmio);
            IOLockUnlock(this->regLock);
            return kIOReturnDeviceError;
        }
        DBGLOG("RSCard", "Using BAR%d, located at %p", bar5 ? 5 : 2, this->rmmioPtr);
        IOLockUnlock(this->regLock);
    }

    return kIOReturnSuccess;
}

UInt32 SMCRSCard::readReg32(UInt32 reg)
{
    IOLockLock(this->regLock);
    UInt32 ret;
    if ((reg * sizeof(*this->rmmioPtr)) < this->rmmio->getLength()) { ret = this->rmmioPtr[reg]; }
    else {
        this->rmmioPtr[mmPCIE_INDEX] = reg;
        ret                          = this->rmmioPtr[mmPCIE_DATA];
    }
    IOLockUnlock(this->regLock);
    return ret;
}

void SMCRSCard::writeReg32(UInt32 reg, UInt32 val)
{
    IOLockLock(this->regLock);
    if ((reg * sizeof(*this->rmmioPtr)) < this->rmmio->getLength()) { this->rmmioPtr[reg] = val; }
    else {
        this->rmmioPtr[mmPCIE_INDEX] = reg;
        this->rmmioPtr[mmPCIE_DATA]  = val;
    }
    IOLockUnlock(this->regLock);
}

UInt32 SMCRSCard::soc15ReadReg32(UInt32 reg)
{
    IOLockLock(this->regLock);
    UInt32 ret;
    if ((reg * sizeof(*this->rmmioPtr)) < this->rmmio->getLength()) { ret = this->rmmioPtr[reg]; }
    else {
        this->rmmioPtr[mmPCIE_INDEX2] = reg;
        ret                           = this->rmmioPtr[mmPCIE_DATA2];
    }
    IOLockUnlock(this->regLock);
    return ret;
}

void SMCRSCard::soc15WriteReg32(UInt32 reg, UInt32 val)
{
    IOLockLock(this->regLock);
    if ((reg * sizeof(*this->rmmioPtr)) < this->rmmio->getLength()) { this->rmmioPtr[reg] = val; }
    else {
        this->rmmioPtr[mmPCIE_INDEX2] = reg;
        this->rmmioPtr[mmPCIE_DATA2]  = val;
    }
    IOLockUnlock(this->regLock);
}

UInt32 SMCRSCard::readIndirectSMC(UInt32 reg)
{
    IOLockLock(this->indLock);
    UInt32 ret;
    switch (this->attributes.getFamily()) {
        case SMCRSChipFamily::SeaIslands:
        case SMCRSChipFamily::SouthernIslands:
            this->writeReg32(mmSMC_IND_INDEX_0, reg);
            ret = this->readReg32(mmSMC_IND_DATA_0);
            break;
        case SMCRSChipFamily::VolcanicIslands:
            this->writeReg32(mmSMC_IND_INDEX_11, reg);
            ret = this->readReg32(mmSMC_IND_DATA_11);
            break;
        default: ret = 0xFFFFFFFF; break;
    }
    IOLockUnlock(this->indLock);
    return ret;
}

void SMCRSCard::writeIndirectSMC(UInt32 reg, UInt32 val)
{
    IOLockLock(this->indLock);
    switch (this->attributes.getFamily()) {
        case SMCRSChipFamily::SeaIslands:
        case SMCRSChipFamily::SouthernIslands:
            this->writeReg32(mmSMC_IND_INDEX_0, reg);
            this->writeReg32(mmSMC_IND_DATA_0, val);
            break;
        case SMCRSChipFamily::VolcanicIslands:
            this->writeReg32(mmSMC_IND_INDEX_11, reg);
            this->writeReg32(mmSMC_IND_DATA_11, val);
            break;
        default: break;
    }
    IOLockUnlock(this->indLock);
}

UInt32 SMCRSCard::smu7WaitForSMCResp()
{
    UInt32 ret = 0;
    for (UInt32 i = 0; i < AMDGPU_MAX_USEC_TIMEOUT; i++) {
        ret = this->readReg32(mmSMC_RESP_0_SMU7) & SMC_RESP_0_MASK_SMU7;
        if (ret != 0) { break; }

        IOSleep(1);
    }

    return ret;
}

UInt32 SMCRSCard::smu7SendMessageToSMC(UInt32 message, UInt32 param, UInt32* outData)
{
    IOLockLock(this->smcLock);
    this->smu7WaitForSMCResp();
    this->writeReg32(mmSMC_MSG_ARG_0_SMU7, param);
    this->writeReg32(mmSMC_RESP_0_SMU7, 0);
    this->writeReg32(mmSMC_MESSAGE_0_SMU7, message);

    const auto resp = this->smu7WaitForSMCResp();

    if (outData != nullptr) { *outData = this->readReg32(mmSMC_MSG_ARG_0_SMU7); }

    IOLockUnlock(this->smcLock);
    return resp;
}

UInt32 SMCRSCard::smu9WaitForSMCResp()
{
    UInt32 ret = 0;
    for (UInt32 i = 0; i < AMDGPU_MAX_USEC_TIMEOUT; i++) {
        ret = this->readReg32(MP_BASE_SMU9 + mmMP1_SMN_C2PMSG_90);
        if (ret != 0) { break; }

        IOSleep(1);
    }

    return ret;
}

UInt32 SMCRSCard::smu9SendMessageToSMC(UInt32 message, UInt32 param, UInt32* outData)
{
    IOLockLock(this->smcLock);
    this->smu7WaitForSMCResp();
    this->writeReg32(MP_BASE_SMU9 + mmMP1_SMN_C2PMSG_82, param);
    this->writeReg32(MP_BASE_SMU9 + mmMP1_SMN_C2PMSG_90, 0);
    this->writeReg32(MP_BASE_SMU9 + mmMP1_SMN_C2PMSG_66, message);

    const auto resp = this->smu7WaitForSMCResp();

    if (outData != nullptr) { *outData = this->readReg32(mmMP1_SMN_C2PMSG_82); }

    IOLockUnlock(this->smcLock);
    return resp;
}

bool SMCRSCard::vega20WaitForSMCResp(UInt32* response)
{
    *response = 0;
    for (UInt32 i = 0; i < VEGA20_CLOCK_TIMEOUT_ITERATIONS; i++) {
        const auto value = this->soc15ReadReg32(mmVEGA20_MP1_SMN_C2PMSG_90);
        if (value != 0) {
            *response = value;
            return true;
        }

        IODelay(VEGA20_CLOCK_POLL_DELAY_US);
    }

    return false;
}

Vega20MailboxStatus
SMCRSCard::vega20SendReadOnlyMessage(UInt32 message, UInt32 argument, UInt32* outData, UInt32* outResponse)
{
    *outData     = 0;
    *outResponse = 0;

    if (!this->vega20ClockTelemetryEnabled) { return Vega20MailboxStatus::Disabled; }

    if (!this->vega20IsExactDevice()) {
        SYSLOG("RSCard", "[Vega20Frequency] device ID=0x%04X explicit Vega20 match=no; command rejected",
               this->deviceID);
        return Vega20MailboxStatus::NotVega20;
    }

    IOLockLock(this->smcLock);

    const auto lifecycleState = this->getVega20FrequencyLifecycleState();
    if (lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended)
    {
        this->vega20ClockLastMessage  = message;
        this->vega20ClockLastArgument = argument;
        this->vega20ClockLastResponse = 0;
        this->vega20ClockLastStatus   = Vega20MailboxStatus::LifecycleUnavailable;
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::LifecycleUnavailable;
    }

    UInt32 response = 0;
    if (!this->vega20WaitForSMCResp(&response)) {
        this->vega20ClockLastMessage  = message;
        this->vega20ClockLastArgument = argument;
        this->vega20ClockLastResponse = response;
        this->vega20ClockLastStatus   = Vega20MailboxStatus::PreflightTimeout;
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::PreflightTimeout;
    }

    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_90, 0);
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_82, argument);
    OSSynchronizeIO();
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_66, message);
    OSSynchronizeIO();

    if (!this->vega20WaitForSMCResp(&response)) {
        this->vega20ClockLastMessage  = message;
        this->vega20ClockLastArgument = argument;
        this->vega20ClockLastResponse = response;
        this->vega20ClockLastStatus   = Vega20MailboxStatus::CompletionTimeout;
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::CompletionTimeout;
    }

    *outResponse = response;

    Vega20MailboxStatus status;
    switch (response) {
        case PPSMC_RESULT_OK_VEGA20:
            *outData = this->soc15ReadReg32(mmVEGA20_MP1_SMN_C2PMSG_82);
            status   = Vega20MailboxStatus::Success;
            break;
        case PPSMC_RESULT_FAILED_VEGA20: status = Vega20MailboxStatus::Failed; break;
        case PPSMC_RESULT_UNKNOWN_COMMAND_VEGA20: status = Vega20MailboxStatus::UnknownCommand; break;
        case PPSMC_RESULT_REJECTED_PREREQUISITE_VEGA20:
            status = Vega20MailboxStatus::RejectedPrerequisite;
            break;
        case PPSMC_RESULT_REJECTED_BUSY_VEGA20: status = Vega20MailboxStatus::RejectedBusy; break;
        default                             : status = Vega20MailboxStatus::UnexpectedResponse; break;
    }

    this->vega20ClockLastMessage  = message;
    this->vega20ClockLastArgument = argument;
    this->vega20ClockLastResponse = response;
    this->vega20ClockLastStatus   = status;
    IOLockUnlock(this->smcLock);

    return status;
}

Vega20MailboxStatus SMCRSCard::vega20SendFanReadOnlyMessage(UInt32* outData, UInt32* outResponse)
{
    *outData     = 0;
    *outResponse = 0;
    this->vega20FanLastMessage = PPSMC_MSG_GetCurrentRpm_VEGA20;

    if (!this->vega20FanTelemetryEnabled) { return Vega20MailboxStatus::Disabled; }

    if (!this->vega20IsExactDevice()) {
        SYSLOG("RSCard", "[Vega20FanRPM] device ID=0x%04X explicit Vega20 match=no; command rejected",
               this->deviceID);
        return Vega20MailboxStatus::NotVega20;
    }

    IOLockLock(this->smcLock);

    const auto lifecycleState = this->getVega20FrequencyLifecycleState();
    if (lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended)
    {
        this->vega20FanLastResponse = 0;
        this->vega20FanLastStatus = Vega20MailboxStatus::LifecycleUnavailable;
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::LifecycleUnavailable;
    }

    UInt32 response = 0;
    if (!this->vega20WaitForSMCResp(&response)) {
        this->vega20FanLastResponse = response;
        this->vega20FanLastStatus = Vega20MailboxStatus::PreflightTimeout;
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::PreflightTimeout;
    }

    // Linux's authoritative Vega20 path sends GetCurrentRpm without an
    // argument. Do not write C2PMSG_82 before this request.
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_90, 0);
    OSSynchronizeIO();
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_66, PPSMC_MSG_GetCurrentRpm_VEGA20);
    OSSynchronizeIO();

    if (!this->vega20WaitForSMCResp(&response)) {
        this->vega20FanLastResponse = response;
        this->vega20FanLastStatus = Vega20MailboxStatus::CompletionTimeout;
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::CompletionTimeout;
    }

    *outResponse = response;

    Vega20MailboxStatus status;
    switch (response) {
        case PPSMC_RESULT_OK_VEGA20:
            *outData = this->soc15ReadReg32(mmVEGA20_MP1_SMN_C2PMSG_82);
            status   = Vega20MailboxStatus::Success;
            break;
        case PPSMC_RESULT_FAILED_VEGA20: status = Vega20MailboxStatus::Failed; break;
        case PPSMC_RESULT_UNKNOWN_COMMAND_VEGA20: status = Vega20MailboxStatus::UnknownCommand; break;
        case PPSMC_RESULT_REJECTED_PREREQUISITE_VEGA20:
            status = Vega20MailboxStatus::RejectedPrerequisite;
            break;
        case PPSMC_RESULT_REJECTED_BUSY_VEGA20: status = Vega20MailboxStatus::RejectedBusy; break;
        default                             : status = Vega20MailboxStatus::UnexpectedResponse; break;
    }

    this->vega20FanLastResponse = response;
    this->vega20FanLastStatus = status;
    IOLockUnlock(this->smcLock);

    return status;
}

Vega20MailboxStatus SMCRSCard::vega20ProbeMP1Readiness(UInt32* version, UInt32* outResponse)
{
    if (version == nullptr || outResponse == nullptr || !this->vega20IsExactDevice()) {
        return Vega20MailboxStatus::NotVega20;
    }
    *version = 0;
    *outResponse = 0;

    IOLockLock(this->smcLock);
    if (this->getVega20FrequencyLifecycleState()
        != Vega20FrequencyLifecycleState::NeedsRevalidation)
    {
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::LifecycleUnavailable;
    }

    UInt32 response = 0;
    if (!this->vega20WaitForSMCResp(&response)) {
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::PreflightTimeout;
    }

    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_90, 0);
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_82, 0);
    OSSynchronizeIO();
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_66,
                          PPSMC_MSG_GetSmuVersion_VEGA20);
    OSSynchronizeIO();

    if (!this->vega20WaitForSMCResp(&response)) {
        IOLockUnlock(this->smcLock);
        return Vega20MailboxStatus::CompletionTimeout;
    }
    *outResponse = response;

    Vega20MailboxStatus status;
    switch (response) {
        case PPSMC_RESULT_OK_VEGA20:
            *version = this->soc15ReadReg32(mmVEGA20_MP1_SMN_C2PMSG_82);
            status = Vega20MailboxStatus::Success;
            break;
        case PPSMC_RESULT_FAILED_VEGA20: status = Vega20MailboxStatus::Failed; break;
        case PPSMC_RESULT_UNKNOWN_COMMAND_VEGA20:
            status = Vega20MailboxStatus::UnknownCommand;
            break;
        case PPSMC_RESULT_REJECTED_PREREQUISITE_VEGA20:
            status = Vega20MailboxStatus::RejectedPrerequisite;
            break;
        case PPSMC_RESULT_REJECTED_BUSY_VEGA20:
            status = Vega20MailboxStatus::RejectedBusy;
            break;
        default: status = Vega20MailboxStatus::UnexpectedResponse; break;
    }
    IOLockUnlock(this->smcLock);
    return status;
}

bool SMCRSCard::vega20ActivePowerSendMessageLocked(UInt32 message, UInt32 argument,
                                                    UInt32* response, bool* writeIssued)
{
    if (response == nullptr || writeIssued == nullptr) { return false; }
    *response = 0;
    *writeIssued = false;

    UInt32 preflight = 0;
    if (!this->vega20WaitForSMCResp(&preflight)) {
        // Preflight timeout is the only exit here: no mailbox write occurred.
        return false;
    }

    *writeIssued = true;
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_90, 0);
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_82, argument);
    OSSynchronizeIO();
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_66, message);
    OSSynchronizeIO();

    if (!this->vega20WaitForSMCResp(response)) { return false; }
    return *response == PPSMC_RESULT_OK_VEGA20;
}

Vega20ActivePowerTransactionStatus SMCRSCard::vega20ActivePowerOneShotTransaction(
    UInt32 addressHigh, UInt32 addressLow, Vega20ActivePowerTrafficCheck trafficCheck,
    void* trafficContext, Vega20ActivePowerTransactionResult* result)
{
    if (trafficCheck == nullptr || result == nullptr || !this->vega20IsExactDevice())
    {
        return Vega20ActivePowerTransactionStatus::Invalid;
    }
    *result = {};

    if (this->ensureRMMIOMapped() != kIOReturnSuccess) {
        return Vega20ActivePowerTransactionStatus::MappingFailed;
    }

    // Lock order for the isolated active path is:
    // active module lock -> smcLock -> short-lived regLock inside SOC15 access.
    // smcLock remains held across the complete 0x10/0x11/0x14 sequence. This
    // serializes SMCRadeonSensors only; the survey checks observe, but cannot
    // arbitrate with, Apple's private sender.
    IOLockLock(this->smcLock);
    if (this->getVega20FrequencyLifecycleState()
        != Vega20FrequencyLifecycleState::Running)
    {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::LifecycleUnavailable;
    }
    if (!trafficCheck(trafficContext)) {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::AppleTraffic;
    }

    bool writeIssued = false;
    if (!this->vega20ActivePowerSendMessageLocked(
            PPSMC_MSG_SetDriverDramAddrHigh_VEGA20, addressHigh,
            &result->response10, &writeIssued))
    {
        result->hardwareWriteStarted = writeIssued;
        IOLockUnlock(this->smcLock);
        return writeIssued ? Vega20ActivePowerTransactionStatus::HighFailed
                           : Vega20ActivePowerTransactionStatus::PreflightNotReady;
    }
    result->hardwareWriteStarted = true;
    if (!trafficCheck(trafficContext)) {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::AppleTraffic;
    }

    if (!this->vega20ActivePowerSendMessageLocked(
            PPSMC_MSG_SetDriverDramAddrLow_VEGA20, addressLow,
            &result->response11, &writeIssued))
    {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::LowFailed;
    }
    if (!trafficCheck(trafficContext)) {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::AppleTraffic;
    }

    // This is the only source call site for our one permitted table-6 transfer.
    if (!this->vega20ActivePowerSendMessageLocked(
            PPSMC_MSG_TransferTableSmu2Dram_VEGA20, TABLE_SMU_METRICS_VEGA20,
            &result->response14, &writeIssued))
    {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::TransferFailed;
    }
    if (!trafficCheck(trafficContext)) {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::AppleTraffic;
    }

    IOLockUnlock(this->smcLock);
    return Vega20ActivePowerTransactionStatus::Success;
}

bool SMCRSCard::vega20IsExactDevice() const
{
    return this->attributes.isVega20() && this->deviceID >= VEGA20_DEVICE_ID_FIRST
           && this->deviceID <= VEGA20_DEVICE_ID_LAST;
}

bool SMCRSCard::getPhysicalPCIIdentity(UInt16* vendorID, UInt16* physicalDeviceID,
                                       UInt64* registryEntryID) const
{
    if (vendorID == nullptr || physicalDeviceID == nullptr || registryEntryID == nullptr
        || this->dev == nullptr)
    {
        return false;
    }

    const UInt32 vendorRaw = WIOKit::readPCIConfigValue(
        this->dev, WIOKit::kIOPCIConfigVendorID);
    const UInt32 deviceRaw = WIOKit::readPCIConfigValue(
        this->dev, WIOKit::kIOPCIConfigDeviceID);
    const UInt64 entryID = this->dev->getRegistryEntryID();
    if (vendorRaw == 0xFFFFFFFFU || deviceRaw == 0xFFFFFFFFU || entryID == 0) {
        return false;
    }

    *vendorID = static_cast<UInt16>(vendorRaw);
    *physicalDeviceID = static_cast<UInt16>(deviceRaw);
    *registryEntryID = entryID;
    return true;
}

Vega20FrequencyLifecycleState SMCRSCard::getVega20FrequencyLifecycleState() const
{
    return static_cast<Vega20FrequencyLifecycleState>(atomic_load_explicit(
        &this->vega20FrequencyLifecycleState, memory_order_acquire));
}

void SMCRSCard::vega20InvalidateClockStateLocked()
{
    this->vega20ClockPairValid     = false;
    this->vega20SmuVersionValid    = false;
    this->vega20SmuVersion         = 0;
    this->vega20GFXCLKMHz          = 0;
    this->vega20UCLKMHz            = 0;
    this->vega20ClockLastSuccessNs = 0;
    this->vega20ClockLastAttemptNs = 0;
}

bool SMCRSCard::vega20ValidateWakeIdentityAndMapping()
{
    UInt16 vendorID = 0;
    UInt16 currentDeviceID = 0;
    UInt64 registryEntryID = 0;
    if (!this->getPhysicalPCIIdentity(&vendorID, &currentDeviceID, &registryEntryID)
        || vendorID != this->physicalVendorID || currentDeviceID != this->deviceID
        || registryEntryID != this->physicalRegistryEntryID || !this->vega20IsExactDevice())
    {
        return false;
    }

    return this->ensureRMMIOMapped() == kIOReturnSuccess && this->rmmio != nullptr
           && this->rmmio->getLength() != 0 && this->rmmio->getVirtualAddress() != 0
           && this->rmmioPtr != nullptr;
}

bool SMCRSCard::vega20CompleteMP1Revalidation()
{
    if (this->getVega20FrequencyLifecycleState()
        == Vega20FrequencyLifecycleState::Running)
    {
        return true;
    }
    UInt32 expected = static_cast<UInt32>(
        Vega20FrequencyLifecycleState::NeedsRevalidation);
    return atomic_compare_exchange_strong_explicit(
        &this->vega20FrequencyLifecycleState, &expected,
        static_cast<UInt32>(Vega20FrequencyLifecycleState::Running),
        memory_order_release, memory_order_acquire);
}

void SMCRSCard::vega20InvalidateFanStateLocked()
{
    this->vega20FanRPMValid = false;
    this->vega20FanRPM = 0;
    this->vega20FanLastSuccessNs = 0;
    this->vega20FanLastAttemptNs = 0;
}

void SMCRSCard::suspendVega20MP1Telemetry()
{
    if (!this->vega20IsExactDevice() || this->vega20MP1RevalidationLock == nullptr) {
        return;
    }

    // Publish the boundary before draining smcLock. Every project-originated
    // Vega20 MP1 path rechecks this state after acquiring smcLock, so no new
    // command can begin once Suspending is visible.
    atomic_store_explicit(
        &this->vega20FrequencyLifecycleState,
        static_cast<UInt32>(Vega20FrequencyLifecycleState::Suspending),
        memory_order_release);

    IOLockLock(this->vega20MP1RevalidationLock);
    IOLockLock(this->smcLock);
    IOLockUnlock(this->smcLock);
    IOLockUnlock(this->vega20MP1RevalidationLock);

    if (this->vega20ClockLock != nullptr) {
        IOLockLock(this->vega20ClockLock);
        this->vega20ClockNeedsRevalidation = true;
        this->vega20InvalidateClockStateLocked();
        IOLockUnlock(this->vega20ClockLock);
    }
    if (this->vega20FanLock != nullptr) {
        IOLockLock(this->vega20FanLock);
        this->vega20FanNeedsRevalidation = true;
        this->vega20InvalidateFanStateLocked();
        IOLockUnlock(this->vega20FanLock);
    }

    atomic_fetch_add_explicit(&this->vega20FrequencySuspendCount, 1,
                              memory_order_relaxed);
    atomic_store_explicit(
        &this->vega20FrequencyLifecycleState,
        static_cast<UInt32>(Vega20FrequencyLifecycleState::Suspended),
        memory_order_release);
    SYSLOG("RSCard", "[Vega20MP1Lifecycle] state=Suspended; mailbox drained and dynamic clock/fan caches invalidated");
}

void SMCRSCard::markVega20MP1NeedsRevalidation()
{
    if (!this->vega20IsExactDevice() || this->vega20MP1RevalidationLock == nullptr) {
        return;
    }

    IOLockLock(this->vega20MP1RevalidationLock);
    if (this->vega20ClockLock != nullptr) {
        IOLockLock(this->vega20ClockLock);
        this->vega20ClockNeedsRevalidation = true;
        this->vega20InvalidateClockStateLocked();
        IOLockUnlock(this->vega20ClockLock);
    }
    if (this->vega20FanLock != nullptr) {
        IOLockLock(this->vega20FanLock);
        this->vega20FanNeedsRevalidation = true;
        this->vega20InvalidateFanStateLocked();
        IOLockUnlock(this->vega20FanLock);
    }
    atomic_fetch_add_explicit(&this->vega20FrequencyGeneration, 1,
                              memory_order_relaxed);
    atomic_fetch_add_explicit(&this->vega20FrequencyWakeCount, 1,
                              memory_order_relaxed);
    atomic_store_explicit(
        &this->vega20FrequencyLifecycleState,
        static_cast<UInt32>(Vega20FrequencyLifecycleState::NeedsRevalidation),
        memory_order_release);
    IOLockUnlock(this->vega20MP1RevalidationLock);

    SYSLOG("RSCard", "[Vega20MP1Lifecycle] state=NeedsRevalidation; wake callback issued no MP1 command");
}

bool SMCRSCard::revalidateVega20MP1ForPower()
{
    if (!this->supportsVega20MP1Lifecycle()) { return false; }
    auto state = this->getVega20FrequencyLifecycleState();
    if (state == Vega20FrequencyLifecycleState::Running) { return true; }
    if (state != Vega20FrequencyLifecycleState::NeedsRevalidation) { return false; }

    IOLockLock(this->vega20MP1RevalidationLock);
    state = this->getVega20FrequencyLifecycleState();
    if (state == Vega20FrequencyLifecycleState::Running) {
        IOLockUnlock(this->vega20MP1RevalidationLock);
        return true;
    }
    if (state != Vega20FrequencyLifecycleState::NeedsRevalidation
        || !this->vega20ValidateWakeIdentityAndMapping())
    {
        IOLockUnlock(this->vega20MP1RevalidationLock);
        return false;
    }

    UInt32 version = 0;
    UInt32 response = 0;
    const auto status = this->vega20ProbeMP1Readiness(&version, &response);
    const bool ready = status == Vega20MailboxStatus::Success && version != 0
                       && this->vega20CompleteMP1Revalidation();
    IOLockUnlock(this->vega20MP1RevalidationLock);
    if (ready) {
        SYSLOG("RSCard", "[Vega20MP1Lifecycle] deferred Power readiness succeeded; state=Running SMU=0x%08X",
               version);
    }
    return ready;
}

bool SMCRSCard::supportsVega20MP1Lifecycle() const
{
    return this->vega20IsExactDevice() && this->vega20MP1RevalidationLock != nullptr;
}

void SMCRSCard::getVega20FrequencyLifecycleDiagnostics(
    Vega20FrequencyLifecycleView* view)
{
    if (view == nullptr) { return; }

    view->state = this->getVega20FrequencyLifecycleState();
    view->generation = atomic_load_explicit(&this->vega20FrequencyGeneration,
                                            memory_order_acquire);
    view->suspendCount = atomic_load_explicit(&this->vega20FrequencySuspendCount,
                                              memory_order_acquire);
    view->wakeCount = atomic_load_explicit(&this->vega20FrequencyWakeCount,
                                           memory_order_acquire);

    if (this->vega20ClockLock != nullptr) { IOLockLock(this->vega20ClockLock); }
    view->clockRevalidationAttempts = this->vega20ClockRevalidationAttempts;
    view->clockRevalidationSuccesses = this->vega20ClockRevalidationSuccesses;
    view->clockRevalidationFailures = this->vega20ClockRevalidationFailures;
    view->clockLastMessage = this->vega20ClockLastMessage;
    view->clockLastArgument = this->vega20ClockLastArgument;
    view->clockLastResponse = this->vega20ClockLastResponse;
    view->clockLastStatus = this->vega20ClockLastStatus;
    view->clockDisableReason = this->vega20ClockDisableReason;
    view->clockPermanentlyDisabled = this->vega20ClockTelemetryPermanentlyDisabled;
    view->clockPairValid = this->vega20ClockPairValid;
    view->smuVersionValid = this->vega20SmuVersionValid;
    if (this->vega20ClockLock != nullptr) { IOLockUnlock(this->vega20ClockLock); }

    if (this->vega20FanLock != nullptr) { IOLockLock(this->vega20FanLock); }
    view->fanRevalidationAttempts = this->vega20FanRevalidationAttempts;
    view->fanRevalidationSuccesses = this->vega20FanRevalidationSuccesses;
    view->fanRevalidationFailures = this->vega20FanRevalidationFailures;
    view->fanLastMessage = this->vega20FanLastMessage;
    view->fanLastResponse = this->vega20FanLastResponse;
    view->fanLastStatus = this->vega20FanLastStatus;
    view->fanPermanentlyDisabled = this->vega20FanTelemetryPermanentlyDisabled;
    view->fanRPMValid = this->vega20FanRPMValid;
    if (this->vega20FanLock != nullptr) { IOLockUnlock(this->vega20FanLock); }
}

bool SMCRSCard::vega20IsPermanentMailboxFailure(Vega20MailboxStatus status) const
{
    switch (status) {
        case Vega20MailboxStatus::Disabled:
        case Vega20MailboxStatus::NotVega20:
        case Vega20MailboxStatus::UnknownCommand:
        case Vega20MailboxStatus::UnexpectedResponse: return true;
        case Vega20MailboxStatus::Success:
        case Vega20MailboxStatus::LifecycleUnavailable:
        case Vega20MailboxStatus::PreflightTimeout:
        case Vega20MailboxStatus::CompletionTimeout:
        case Vega20MailboxStatus::Failed:
        case Vega20MailboxStatus::RejectedPrerequisite:
        case Vega20MailboxStatus::RejectedBusy: return false;
    }

    return true;
}

IOReturn SMCRSCard::vega20RecordClockFailureLocked(Vega20MailboxStatus status, const char* operation)
{
    this->vega20ClockPairValid = false;
    const auto lifecycleState = this->getVega20FrequencyLifecycleState();
    const bool lifecycleRevalidation =
        this->vega20ClockNeedsRevalidation
        || lifecycleState == Vega20FrequencyLifecycleState::NeedsRevalidation
        || lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended;
    if (!lifecycleRevalidation && this->vega20IsPermanentMailboxFailure(status)) {
        this->vega20ClockTelemetryPermanentlyDisabled = true;
        this->vega20ClockDisableReason =
            Vega20ClockDisableReason::PermanentMailboxFailure;
    }

    const UInt64 generation = atomic_load_explicit(
        &this->vega20FrequencyGeneration, memory_order_acquire);
    if (lifecycleState == Vega20FrequencyLifecycleState::Running
        || this->vega20ClockLastLoggedFailureGeneration != generation)
    {
        this->vega20ClockLastLoggedFailureGeneration = generation;
        SYSLOG("RSCard",
               "[Vega20Frequency] lifecycle=%s operation=%s command=0x%02X selector=0x%08X response=0x%02X status=%s clock-disable=%s reason=%s",
               vega20FrequencyLifecycleStateName(lifecycleState), operation,
               this->vega20ClockLastMessage, this->vega20ClockLastArgument,
               this->vega20ClockLastResponse, vega20MailboxStatusName(status),
               this->vega20ClockTelemetryPermanentlyDisabled ? "entered" : "not-entered",
               lifecycleRevalidation ? "wake-revalidation-failure-is-retryable"
                                     : vega20ClockDisableReasonName(
                                           this->vega20ClockDisableReason));
    }
    return kIOReturnNotReady;
}

IOReturn SMCRSCard::vega20RefreshClockPairLocked()
{
    this->vega20ClockPairValid     = false;
    this->vega20ClockLastAttemptNs = getCurrentTimeNs();

    UInt32 response = 0;
    UInt32 value    = 0;

    if (!this->vega20SmuVersionValid) {
        const auto status =
            this->vega20SendReadOnlyMessage(PPSMC_MSG_GetSmuVersion_VEGA20, 0, &value, &response);
        if (status != Vega20MailboxStatus::Success) {
            return this->vega20RecordClockFailureLocked(status, "GetSmuVersion");
        }

        this->vega20SmuVersion      = value;
        this->vega20SmuVersionValid = true;
        SYSLOG("RSCard", "[Vega20Frequency] SMU version raw=0x%08X decimal=%u", value, value);
    }

    UInt32 stagedUCLKMHz   = 0;
    UInt32 stagedGFXCLKMHz = 0;

    value = response = 0;
    auto status = this->vega20SendReadOnlyMessage(PPSMC_MSG_GetDpmClockFreq_VEGA20,
                                                  PPSMC_ARG_UCLK_VEGA20, &value, &response);
    if (status != Vega20MailboxStatus::Success) {
        return this->vega20RecordClockFailureLocked(status, "GetDpmClockFreq(UCLK)");
    }
    stagedUCLKMHz = value;

    value = response = 0;
    status = this->vega20SendReadOnlyMessage(PPSMC_MSG_GetDpmClockFreq_VEGA20,
                                             PPSMC_ARG_GFXCLK_VEGA20, &value, &response);
    if (status != Vega20MailboxStatus::Success) {
        return this->vega20RecordClockFailureLocked(status, "GetDpmClockFreq(GFXCLK)");
    }
    stagedGFXCLKMHz = value;

    if (stagedUCLKMHz == 0 || stagedGFXCLKMHz == 0
        || stagedUCLKMHz > VEGA20_CLOCK_MAX_PLAUSIBLE_MHZ
        || stagedGFXCLKMHz > VEGA20_CLOCK_MAX_PLAUSIBLE_MHZ)
    {
        SYSLOG("RSCard",
               "[Vega20Frequency] successful commands returned unusable pair UCLK=%u MHz GFXCLK=%u MHz",
               stagedUCLKMHz, stagedGFXCLKMHz);
        return kIOReturnNotReady;
    }

    // Commit only after both staged values pass the same validation pass, so
    // CGxC and CGxM never observe a half-updated pair.
    this->vega20UCLKMHz            = stagedUCLKMHz;
    this->vega20GFXCLKMHz          = stagedGFXCLKMHz;
    this->vega20ClockLastSuccessNs = getCurrentTimeNs();
    this->vega20ClockPairValid     = true;
    return kIOReturnSuccess;
}

IOReturn SMCRSCard::vega20RecordFanFailureLocked(Vega20MailboxStatus status)
{
    this->vega20FanRPMValid = false;
    const auto lifecycleState = this->getVega20FrequencyLifecycleState();
    const bool lifecycleRevalidation =
        this->vega20FanNeedsRevalidation
        || lifecycleState == Vega20FrequencyLifecycleState::NeedsRevalidation
        || lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended;
    if (!lifecycleRevalidation && this->vega20IsPermanentMailboxFailure(status)) {
        this->vega20FanTelemetryPermanentlyDisabled = true;
    }

    const UInt64 generation = atomic_load_explicit(
        &this->vega20FrequencyGeneration, memory_order_acquire);
    if (lifecycleState == Vega20FrequencyLifecycleState::Running
        || this->vega20FanLastLoggedFailureGeneration != generation)
    {
        this->vega20FanLastLoggedFailureGeneration = generation;
        SYSLOG("RSCard",
               "[Vega20FanRPM] lifecycle=%s message=0x%02X response=0x%02X status=%s permanent=%s",
               vega20FrequencyLifecycleStateName(lifecycleState),
               PPSMC_MSG_GetCurrentRpm_VEGA20, this->vega20FanLastResponse,
               stringifyVega20MailboxStatus(status),
               this->vega20FanTelemetryPermanentlyDisabled ? "yes" : "no");
    }
    return kIOReturnNotReady;
}

IOReturn SMCRSCard::vega20RefreshFanRPMLocked()
{
    this->vega20FanRPMValid       = false;
    this->vega20FanLastAttemptNs = getCurrentTimeNs();

    UInt32 response = 0;
    UInt32 value    = 0;
    const auto status = this->vega20SendFanReadOnlyMessage(&value, &response);
    if (status != Vega20MailboxStatus::Success) {
        return this->vega20RecordFanFailureLocked(status);
    }

    // Zero is a valid tachometer result (including on a stopped fan or the
    // water-cooled Radeon VII under test). It must not be conflated with a
    // mailbox failure. Values which cannot be represented safely as fpe2 are
    // rejected rather than clamped.
    if (value > VEGA20_FAN_MAX_PLAUSIBLE_RPM) {
        SYSLOG("RSCard", "[Vega20FanRPM] successful command returned implausible RPM=%u", value);
        return kIOReturnNotReady;
    }

    this->vega20FanRPM            = value;
    this->vega20FanLastSuccessNs  = getCurrentTimeNs();
    this->vega20FanRPMValid       = true;
    return kIOReturnSuccess;
}

IOReturn SMCRSCard::smu7GetTemp(UInt16* data)
{
    auto ctfTemp = GET_THERMAL_STATUS_CTF_TEMP(this->readIndirectSMC(ixCG_MULT_THERMAL_STATUS));
    *data        = (ctfTemp & 0x200) ? 255 : (ctfTemp & 0x1FF);
    return kIOReturnSuccess;
}

IOReturn SMCRSCard::thm9GetTemp(UInt16* data)
{
    auto reg = this->soc15ReadReg32(THM_BASE + mmCG_MULT_THERMAL_STATUS_THM9);
    *data    = GET_THERMAL_STATUS_CTF_TEMP(reg) & 0x1FF;
    return kIOReturnSuccess;
}

IOReturn SMCRSCard::thm11GetTemp(UInt16* data)
{
    auto reg = this->soc15ReadReg32(THM_BASE + mmCG_MULT_THERMAL_STATUS_THM11);
    *data    = GET_THERMAL_STATUS_CTF_TEMP(reg) & 0x1FF;
    return kIOReturnSuccess;
}

IOReturn SMCRSCard::thm10GetTemp(UInt16* data)
{
    auto reg = this->soc15ReadReg32(THM_BASE + mmTHM_TCON_CUR_TMP);
    *data    = GET_TCON_CUR_TEMP(reg) / 8;
    if (reg & CUR_TEMP_RANGE_SEL) { *data -= 49; }
    return kIOReturnSuccess;
}

static inline float fractional8BitToFloat(UInt32 value)
{
    return static_cast<float>((value & 0xFFFFFF00) >> 8) + static_cast<float>(value & 0xFF) * 0.001;
}

IOReturn SMCRSCard::smu7GetPowerPMStatus(float* data)
{
    this->smu7SendMessageToSMC(PPSMC_MSG_PmStatusLogStart_SMU7);
    this->writeIndirectSMC(ixSMU_PM_STATUS_95, 0);
    UInt32 value = 0;
    for (size_t i = 0; i < 10; i += 1) {
        this->smu7SendMessageToSMC(PPSMC_MSG_PmStatusLogSample_SMU7);
        value = this->readIndirectSMC(ixSMU_PM_STATUS_95);
        if (value != 0) { break; }
        IOSleep(500);
    }
    if (value == 0) { return kIOReturnError; }
    *data = fractional8BitToFloat(value);
    return kIOReturnSuccess;
}

IOReturn SMCRSCard::smu7GetPowerSMC(float* data)
{
    UInt32 value = 0;
    if (this->smu7SendMessageToSMC(PPSMC_MSG_GetCurrPkgPwr_SMU7, 0, &value) != 1) { return kIOReturnError; }
    if (value == 0) { return this->smu7GetPowerPMStatus(data); }
    *data = fractional8BitToFloat(value);
    return kIOReturnSuccess;
}

IOReturn SMCRSCard::smu9GetPower(float* data)
{
    UInt32 value = 0;
    if (this->smu9SendMessageToSMC(PPSMC_MSG_GetCurrPkgPwr_SMU9, 0, &value) != 1) { return kIOReturnError; }
    *data = static_cast<float>(value);
    return kIOReturnSuccess;
}

bool SMCRSCard::initialise(IOPCIDevice* device)
{
    if (device == nullptr) { return false; }

    this->dev = device;

    atomic_init(&this->vega20FrequencyLifecycleState,
                static_cast<UInt32>(Vega20FrequencyLifecycleState::Running));
    atomic_init(&this->vega20FrequencyGeneration, 0);
    atomic_init(&this->vega20FrequencySuspendCount, 0);
    atomic_init(&this->vega20FrequencyWakeCount, 0);

    this->deviceID = static_cast<UInt16>(WIOKit::readPCIConfigValue(this->dev, WIOKit::kIOPCIConfigDeviceID));
    this->physicalVendorID = static_cast<UInt16>(
        WIOKit::readPCIConfigValue(this->dev, WIOKit::kIOPCIConfigVendorID));
    this->physicalRegistryEntryID = this->dev->getRegistryEntryID();
    switch (this->deviceID) {
        case 0x15D8:    // Picasso
        case 0x15DD:    // Raven
        case 0x15E7:    // Barcelo
        case 0x1636:    // Renoir
        case 0x1638:    // Cezanne
        case 0x164C:    // Lucienne
            this->attributes.setFamily(SMCRSChipFamily::Raven);
            break;
        case 0x66A0 ... 0x66AF:    // Vega 20
            this->attributes.setFamily(SMCRSChipFamily::ArcticIslands);
            this->attributes.setIsTHM11();
            this->attributes.setIsVega20();
            break;
        case 0x6860 ... 0x687F:    // Vega 10
            this->attributes.setSupportsPower();
        case 0x69A0 ... 0x69AF:    // Vega 12
            this->attributes.setFamily(SMCRSChipFamily::ArcticIslands);
            break;
        case 0x67C0 ... 0x67FF:    // Polaris 10, Polaris 11
        case 0x6980 ... 0x699F:    // Polaris 12
            this->attributes.setFamily(SMCRSChipFamily::VolcanicIslands);
            this->attributes.setSupportsPower();
            break;
        case 0x6600 ... 0x666F:    // Bonaire
        case 0x67A0 ... 0x67BF:    // Hawaii
        case 0x6900 ... 0x693F:    // Tonga
            this->attributes.setFamily(SMCRSChipFamily::SouthernIslands);
            this->attributes.setSupportsPower();
            break;
        case 0x6780 ... 0x679F:    // Tahiti
        case 0x6800 ... 0x683F:    // Venus, Cape Verde, ...
            this->attributes.setFamily(SMCRSChipFamily::SeaIslands);
            this->attributes.setSupportsPower();
            break;
        case 0x7310 ... 0x73FF:    // Navi 1x, Navi 2x
            this->attributes.setFamily(SMCRSChipFamily::Navi);
            break;
        default: SYSLOG("RSCard", "Unsupported card 0x%04X", this->deviceID); return false;
    }

    DBGLOG("RSCard", "Chip Family: %s", stringifyChipFamily(this->attributes.getFamily()));
    DBGLOG("RSCard", "Is THM11: %s", this->attributes.isTHM11() ? "Yes" : "No");
    DBGLOG("RSCard", "Power: %s", this->attributes.supportsPower() ? "Supported" : "Unsupported");

    this->regLock = IOLockAlloc();
    if (regLock == nullptr) {
        SYSLOG("RSCard", "Failed to allocate regLock");
        return false;
    }

    this->indLock = IOLockAlloc();
    if (indLock == nullptr) {
        SYSLOG("RSCard", "Failed to allocate indLock");
        return false;
    }

    this->smcLock = IOLockAlloc();
    if (smcLock == nullptr) {
        SYSLOG("RSCard", "Failed to allocate smcLock");
        return false;
    }

    const bool anyVega20MP1Gate = checkKernelArgument("-smcrv20clockpoc")
                                  || checkKernelArgument("-smcrv20fanpoc")
                                  || checkKernelArgument("-smcrv20activepwrpoc");
    if (this->vega20IsExactDevice() && anyVega20MP1Gate) {
        this->vega20MP1RevalidationLock = IOLockAlloc();
        if (this->vega20MP1RevalidationLock == nullptr) {
            SYSLOG("RSCard", "[Vega20MP1Lifecycle] failed to allocate shared revalidation lock");
            return false;
        }
    }

    if (this->vega20IsExactDevice() && checkKernelArgument("-smcrv20clockpoc")) {
        this->vega20ClockLock = IOLockAlloc();
        if (this->vega20ClockLock == nullptr) {
            SYSLOG("RSCard", "[Vega20Frequency] failed to allocate telemetry lock; frequency keys disabled");
        }
        else {
            this->vega20ClockTelemetryEnabled = true;
            SYSLOG("RSCard",
                   "[Vega20Frequency] gate enabled device ID=0x%04X; CGxC/CGxM telemetry available",
                   this->deviceID);
        }
    }

    if (this->vega20IsExactDevice() && checkKernelArgument("-smcrv20fanpoc")) {
        this->vega20FanLock = IOLockAlloc();
        if (this->vega20FanLock == nullptr) {
            SYSLOG("RSCard", "[Vega20FanRPM] failed to allocate telemetry lock; fan key disabled");
        }
        else {
            this->vega20FanTelemetryEnabled = true;
            SYSLOG("RSCard", "[Vega20FanRPM] gate enabled device ID=0x%04X; read-only RPM telemetry available",
                   this->deviceID);
        }
    }

    return true;
}

IOReturn SMCRSCard::getTemperature(UInt16* data)
{
    auto ret = this->ensureRMMIOMapped();
    if (ret != kIOReturnSuccess) { return ret; }

    switch (this->attributes.getFamily()) {
        case SMCRSChipFamily::SeaIslands:
        case SMCRSChipFamily::SouthernIslands:
        case SMCRSChipFamily::VolcanicIslands: return this->smu7GetTemp(data);
        case SMCRSChipFamily::ArcticIslands:
            if (this->attributes.isTHM11()) { return this->thm11GetTemp(data); }
            return this->thm9GetTemp(data);
        case SMCRSChipFamily::Raven:
        case SMCRSChipFamily::Navi : return this->thm10GetTemp(data);
        default                    : return kIOReturnUnsupported;
    }
}

bool SMCRSCard::supportsPower() { return this->attributes.supportsPower(); }

IOReturn SMCRSCard::getPower(float* data)
{
    auto ret = this->ensureRMMIOMapped();
    if (ret != kIOReturnSuccess) { return ret; }

    if (!this->supportsPower()) { return kIOReturnUnsupported; }
    switch (this->attributes.getFamily()) {
        case SMCRSChipFamily::SeaIslands     : return this->smu7GetPowerPMStatus(data);
        case SMCRSChipFamily::SouthernIslands:
        case SMCRSChipFamily::VolcanicIslands: return this->smu7GetPowerSMC(data);
        case SMCRSChipFamily::ArcticIslands  : return this->smu9GetPower(data);
        default                              : return kIOReturnUnsupported;
    }
}

bool SMCRSCard::supportsFrequencyTelemetry()
{
    return this->vega20ClockTelemetryEnabled && this->vega20ClockLock != nullptr
           && this->vega20MP1RevalidationLock != nullptr && this->vega20IsExactDevice();
}

IOReturn SMCRSCard::getFrequency(SMCRSGPUFrequency frequency, UInt32* data)
{
    if (data == nullptr) { return kIOReturnBadArgument; }
    if (!this->supportsFrequencyTelemetry()) { return kIOReturnUnsupported; }

    auto lifecycleState = this->getVega20FrequencyLifecycleState();
    if (lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended)
    {
        return kIOReturnNotReady;
    }

    auto ret = this->ensureRMMIOMapped();
    if (ret != kIOReturnSuccess) { return ret; }

    IOLockLock(this->vega20ClockLock);

    const auto nowNs = getCurrentTimeNs();
    lifecycleState = this->getVega20FrequencyLifecycleState();
    if (lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended)
    {
        ret = kIOReturnNotReady;
    }
    else if (this->vega20ClockTelemetryPermanentlyDisabled) {
        ret = kIOReturnUnsupported;
    }
    else if (lifecycleState == Vega20FrequencyLifecycleState::NeedsRevalidation
             || this->vega20ClockNeedsRevalidation) {
        IOLockLock(this->vega20MP1RevalidationLock);
        lifecycleState = this->getVega20FrequencyLifecycleState();
        if (lifecycleState != Vega20FrequencyLifecycleState::Running
            && lifecycleState != Vega20FrequencyLifecycleState::NeedsRevalidation)
        {
            ret = kIOReturnNotReady;
        }
        else if (this->vega20ClockLastAttemptNs != 0
            && getTimeSinceNs(this->vega20ClockLastAttemptNs, nowNs)
                   < VEGA20_CLOCK_FAILURE_BACKOFF_NS)
        {
            ret = kIOReturnNotReady;
        }
        else {
            this->vega20ClockRevalidationAttempts += 1;
            if (!this->vega20ValidateWakeIdentityAndMapping()) {
                this->vega20ClockLastMessage  = 0;
                this->vega20ClockLastArgument = 0;
                this->vega20ClockLastResponse = 0;
                this->vega20ClockLastStatus   =
                    Vega20MailboxStatus::RejectedPrerequisite;
                this->vega20ClockLastAttemptNs = nowNs;
                ret = this->vega20RecordClockFailureLocked(
                    Vega20MailboxStatus::RejectedPrerequisite,
                    "wake identity/BAR5 validation");
            }
            else {
                this->vega20SmuVersionValid = false;
                this->vega20ClockPairValid  = false;
                ret = this->vega20RefreshClockPairLocked();
            }

            if (ret == kIOReturnSuccess && this->vega20CompleteMP1Revalidation()) {
                this->vega20ClockNeedsRevalidation = false;
                this->vega20ClockRevalidationSuccesses += 1;
                SYSLOG("RSCard",
                       "[Vega20Frequency] lifecycle=NeedsRevalidation lazy revalidation succeeded; state=Running SMU=0x%08X UCLK=%u MHz GFXCLK=%u MHz",
                       this->vega20SmuVersion, this->vega20UCLKMHz,
                       this->vega20GFXCLKMHz);
            }
            else if (ret == kIOReturnSuccess) {
                // A concurrent sleep transition won the state change. Never
                // publish values produced across that lifecycle boundary.
                this->vega20InvalidateClockStateLocked();
                this->vega20ClockRevalidationFailures += 1;
                ret = kIOReturnNotReady;
            }
            else {
                this->vega20ClockRevalidationFailures += 1;
            }
        }
        IOLockUnlock(this->vega20MP1RevalidationLock);
    }
    else if (this->vega20ClockPairValid
             && getTimeSinceNs(this->vega20ClockLastSuccessNs, nowNs) < VEGA20_CLOCK_CACHE_LIFETIME_NS)
    {
        ret = kIOReturnSuccess;
    }
    else if (!this->vega20ClockPairValid && this->vega20ClockLastAttemptNs != 0
             && getTimeSinceNs(this->vega20ClockLastAttemptNs, nowNs) < VEGA20_CLOCK_FAILURE_BACKOFF_NS)
    {
        ret = kIOReturnNotReady;
    }
    else {
        ret = this->vega20RefreshClockPairLocked();
    }

    if (ret == kIOReturnSuccess) {
        switch (frequency) {
            case SMCRSGPUFrequency::Core  : *data = this->vega20GFXCLKMHz; break;
            case SMCRSGPUFrequency::Memory: *data = this->vega20UCLKMHz; break;
            default                       : ret = kIOReturnBadArgument; break;
        }
    }

    IOLockUnlock(this->vega20ClockLock);
    return ret;
}

bool SMCRSCard::supportsFanRPMTelemetry()
{
    return this->vega20FanTelemetryEnabled && this->vega20FanLock != nullptr
           && this->vega20MP1RevalidationLock != nullptr && this->vega20IsExactDevice();
}

IOReturn SMCRSCard::getFanRPM(UInt32* data)
{
    if (data == nullptr) { return kIOReturnBadArgument; }
    if (!this->supportsFanRPMTelemetry()) { return kIOReturnUnsupported; }

    auto lifecycleState = this->getVega20FrequencyLifecycleState();
    if (lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended)
    {
        return kIOReturnNotReady;
    }

    auto ret = this->ensureRMMIOMapped();
    if (ret != kIOReturnSuccess) { return ret; }

    IOLockLock(this->vega20FanLock);

    const auto nowNs = getCurrentTimeNs();
    lifecycleState = this->getVega20FrequencyLifecycleState();
    if (lifecycleState == Vega20FrequencyLifecycleState::Suspending
        || lifecycleState == Vega20FrequencyLifecycleState::Suspended)
    {
        ret = kIOReturnNotReady;
    }
    else if (this->vega20FanTelemetryPermanentlyDisabled) {
        ret = kIOReturnUnsupported;
    }
    else if (lifecycleState == Vega20FrequencyLifecycleState::NeedsRevalidation
             || this->vega20FanNeedsRevalidation) {
        IOLockLock(this->vega20MP1RevalidationLock);
        lifecycleState = this->getVega20FrequencyLifecycleState();
        if (lifecycleState != Vega20FrequencyLifecycleState::Running
            && lifecycleState != Vega20FrequencyLifecycleState::NeedsRevalidation)
        {
            ret = kIOReturnNotReady;
        }
        else if (this->vega20FanLastAttemptNs != 0
                 && getTimeSinceNs(this->vega20FanLastAttemptNs, nowNs)
                        < VEGA20_FAN_FAILURE_BACKOFF_NS)
        {
            ret = kIOReturnNotReady;
        }
        else {
            this->vega20FanRevalidationAttempts += 1;
            UInt32 version = 0;
            UInt32 response = 0;
            if (!this->vega20ValidateWakeIdentityAndMapping()) {
                this->vega20FanLastResponse = 0;
                this->vega20FanLastStatus = Vega20MailboxStatus::RejectedPrerequisite;
                this->vega20FanLastAttemptNs = nowNs;
                ret = this->vega20RecordFanFailureLocked(
                    Vega20MailboxStatus::RejectedPrerequisite);
            }
            else if (lifecycleState == Vega20FrequencyLifecycleState::NeedsRevalidation) {
                const auto readiness = this->vega20ProbeMP1Readiness(&version, &response);
                if (readiness != Vega20MailboxStatus::Success || version == 0) {
                    this->vega20FanLastMessage = PPSMC_MSG_GetSmuVersion_VEGA20;
                    this->vega20FanLastResponse = response;
                    this->vega20FanLastStatus = readiness;
                    this->vega20FanLastAttemptNs = nowNs;
                    ret = this->vega20RecordFanFailureLocked(readiness);
                }
                else {
                    ret = this->vega20RefreshFanRPMLocked();
                }
            }
            else {
                ret = this->vega20RefreshFanRPMLocked();
            }

            if (ret == kIOReturnSuccess && this->vega20CompleteMP1Revalidation()) {
                this->vega20FanNeedsRevalidation = false;
                this->vega20FanRevalidationSuccesses += 1;
                SYSLOG("RSCard", "[Vega20FanRPM] lifecycle=NeedsRevalidation lazy revalidation succeeded; state=Running SMU=0x%08X RPM=%u",
                       version, this->vega20FanRPM);
            }
            else if (ret == kIOReturnSuccess) {
                this->vega20InvalidateFanStateLocked();
                this->vega20FanRevalidationFailures += 1;
                ret = kIOReturnNotReady;
            }
            else {
                this->vega20FanRevalidationFailures += 1;
            }
        }
        IOLockUnlock(this->vega20MP1RevalidationLock);
    }
    else if (this->vega20FanRPMValid
             && getTimeSinceNs(this->vega20FanLastSuccessNs, nowNs) < VEGA20_FAN_CACHE_LIFETIME_NS)
    {
        ret = kIOReturnSuccess;
    }
    else if (!this->vega20FanRPMValid && this->vega20FanLastAttemptNs != 0
             && getTimeSinceNs(this->vega20FanLastAttemptNs, nowNs) < VEGA20_FAN_FAILURE_BACKOFF_NS)
    {
        ret = kIOReturnNotReady;
    }
    else {
        ret = this->vega20RefreshFanRPMLocked();
    }

    if (ret == kIOReturnSuccess) { *data = this->vega20FanRPM; }

    IOLockUnlock(this->vega20FanLock);
    return ret;
}
