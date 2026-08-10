// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#include "SMCRSCard.hpp"
#include "AMDCommon.hpp"
#include <Headers/kern_iokit.hpp>
#include <Headers/kern_time.hpp>

OSDefineMetaClassAndStructors(SMCRSCard, OSObject);

static const char* stringifyVega20MailboxStatus(Vega20MailboxStatus status)
{
    switch (status) {
        case Vega20MailboxStatus::Success             : return "success";
        case Vega20MailboxStatus::Disabled            : return "disabled";
        case Vega20MailboxStatus::NotVega20           : return "not-vega20";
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

    UInt32 response = 0;
    if (!this->vega20WaitForSMCResp(&response)) {
        IOLockUnlock(this->smcLock);
        SYSLOG("RSCard",
               "[Vega20Frequency] message=0x%02X argument=0x%08X preflight timeout response=0x00; no mailbox writes issued",
               message, argument);
        return Vega20MailboxStatus::PreflightTimeout;
    }

    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_90, 0);
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_82, argument);
    OSSynchronizeIO();
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_66, message);
    OSSynchronizeIO();

    if (!this->vega20WaitForSMCResp(&response)) {
        IOLockUnlock(this->smcLock);
        SYSLOG("RSCard", "[Vega20Frequency] message=0x%02X argument=0x%08X completion timeout response=0x00",
               message, argument);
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

    IOLockUnlock(this->smcLock);

    if (status != Vega20MailboxStatus::Success) {
        SYSLOG("RSCard", "[Vega20Frequency] message=0x%02X argument=0x%08X firmware response=0x%02X status=%s",
               message, argument, response, stringifyVega20MailboxStatus(status));
    }

    return status;
}

Vega20MailboxStatus SMCRSCard::vega20SendFanReadOnlyMessage(UInt32* outData, UInt32* outResponse)
{
    *outData     = 0;
    *outResponse = 0;

    if (!this->vega20FanTelemetryEnabled) { return Vega20MailboxStatus::Disabled; }

    if (!this->vega20IsExactDevice()) {
        SYSLOG("RSCard", "[Vega20FanRPM] device ID=0x%04X explicit Vega20 match=no; command rejected",
               this->deviceID);
        return Vega20MailboxStatus::NotVega20;
    }

    IOLockLock(this->smcLock);

    UInt32 response = 0;
    if (!this->vega20WaitForSMCResp(&response)) {
        IOLockUnlock(this->smcLock);
        SYSLOG("RSCard", "[Vega20FanRPM] message=0x%02X preflight timeout response=0x00; no mailbox writes issued",
               PPSMC_MSG_GetCurrentRpm_VEGA20);
        return Vega20MailboxStatus::PreflightTimeout;
    }

    // Linux's authoritative Vega20 path sends GetCurrentRpm without an
    // argument. Do not write C2PMSG_82 before this request.
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_90, 0);
    OSSynchronizeIO();
    this->soc15WriteReg32(mmVEGA20_MP1_SMN_C2PMSG_66, PPSMC_MSG_GetCurrentRpm_VEGA20);
    OSSynchronizeIO();

    if (!this->vega20WaitForSMCResp(&response)) {
        IOLockUnlock(this->smcLock);
        SYSLOG("RSCard", "[Vega20FanRPM] message=0x%02X completion timeout response=0x00",
               PPSMC_MSG_GetCurrentRpm_VEGA20);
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

    IOLockUnlock(this->smcLock);

    if (status != Vega20MailboxStatus::Success) {
        SYSLOG("RSCard", "[Vega20FanRPM] message=0x%02X firmware response=0x%02X status=%s",
               PPSMC_MSG_GetCurrentRpm_VEGA20, response, stringifyVega20MailboxStatus(status));
    }

    return status;
}

bool SMCRSCard::vega20ActivePowerSendMessageLocked(UInt32 message, UInt32 argument,
                                                    UInt32* response)
{
    if (response == nullptr) { return false; }
    *response = 0;

    UInt32 preflight = 0;
    if (!this->vega20WaitForSMCResp(&preflight)) {
        // Preflight timeout is the only exit here: no mailbox write occurred.
        return false;
    }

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
    if (!trafficCheck(trafficContext)) {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::AppleTraffic;
    }

    if (!this->vega20ActivePowerSendMessageLocked(
            PPSMC_MSG_SetDriverDramAddrHigh_VEGA20, addressHigh, &result->response10))
    {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::HighFailed;
    }
    if (!trafficCheck(trafficContext)) {
        IOLockUnlock(this->smcLock);
        return Vega20ActivePowerTransactionStatus::AppleTraffic;
    }

    if (!this->vega20ActivePowerSendMessageLocked(
            PPSMC_MSG_SetDriverDramAddrLow_VEGA20, addressLow, &result->response11))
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
            &result->response14))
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

bool SMCRSCard::vega20IsPermanentMailboxFailure(Vega20MailboxStatus status) const
{
    switch (status) {
        case Vega20MailboxStatus::Disabled:
        case Vega20MailboxStatus::NotVega20:
        case Vega20MailboxStatus::UnknownCommand:
        case Vega20MailboxStatus::UnexpectedResponse: return true;
        case Vega20MailboxStatus::Success:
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
    if (this->vega20IsPermanentMailboxFailure(status)) {
        this->vega20ClockTelemetryPermanentlyDisabled = true;
    }

    SYSLOG("RSCard", "[Vega20Frequency] %s failed status=%s permanent=%s", operation,
           stringifyVega20MailboxStatus(status),
           this->vega20ClockTelemetryPermanentlyDisabled ? "yes" : "no");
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
    if (this->vega20IsPermanentMailboxFailure(status)) {
        this->vega20FanTelemetryPermanentlyDisabled = true;
    }

    SYSLOG("RSCard", "[Vega20FanRPM] GetCurrentRpm failed status=%s permanent=%s",
           stringifyVega20MailboxStatus(status),
           this->vega20FanTelemetryPermanentlyDisabled ? "yes" : "no");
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

    this->deviceID = static_cast<UInt16>(WIOKit::readPCIConfigValue(this->dev, WIOKit::kIOPCIConfigDeviceID));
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
    return this->vega20ClockTelemetryEnabled && this->vega20ClockLock != nullptr && this->vega20IsExactDevice();
}

IOReturn SMCRSCard::getFrequency(SMCRSGPUFrequency frequency, UInt32* data)
{
    if (data == nullptr) { return kIOReturnBadArgument; }
    if (!this->supportsFrequencyTelemetry()) { return kIOReturnUnsupported; }

    auto ret = this->ensureRMMIOMapped();
    if (ret != kIOReturnSuccess) { return ret; }

    IOLockLock(this->vega20ClockLock);

    const auto nowNs = getCurrentTimeNs();
    if (this->vega20ClockTelemetryPermanentlyDisabled) {
        ret = kIOReturnUnsupported;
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
    return this->vega20FanTelemetryEnabled && this->vega20FanLock != nullptr && this->vega20IsExactDevice();
}

IOReturn SMCRSCard::getFanRPM(UInt32* data)
{
    if (data == nullptr) { return kIOReturnBadArgument; }
    if (!this->supportsFanRPMTelemetry()) { return kIOReturnUnsupported; }

    auto ret = this->ensureRMMIOMapped();
    if (ret != kIOReturnSuccess) { return ret; }

    IOLockLock(this->vega20FanLock);

    const auto nowNs = getCurrentTimeNs();
    if (this->vega20FanTelemetryPermanentlyDisabled) {
        ret = kIOReturnUnsupported;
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
