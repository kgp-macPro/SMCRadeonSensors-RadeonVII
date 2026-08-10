// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#include "SMCRadeonSensors.hpp"
#include "KeyImplementations.hpp"
#include "SMCRSCard.hpp"
#include "Vega20ActivePowerOneShot.hpp"
#include "Vega20SMUSurvey.hpp"
#include <Headers/kern_api.hpp>
#include <Headers/kern_devinfo.hpp>
#include <Headers/kern_iokit.hpp>
#include <Headers/plugin_start.hpp>
#include <Headers/kern_version.hpp>
#include <Headers/kern_time.hpp>

OSDefineMetaClassAndStructors(PRODUCT_NAME, IOService);

struct SMCRSFanDescriptor
{
    UInt8 type;
    UInt8 zone;
    UInt8 location;
    UInt8 reserved;
    char  function[12];
};

static_assert(sizeof(SMCRSFanDescriptor) == 16, "SMC fan descriptor must be 16 bytes");

IOService* PRODUCT_NAME::probe(IOService* provider, SInt32* score)
{
    if (IOService::probe(provider, score) != this) { return nullptr; }

    this->setProperty("VersionInfo", kextVersion);

    auto* dict = IOService::serviceMatching("IOPCIDevice");
    if (dict == nullptr) {
        SYSLOG("SMCRS", "Failed to create matching dict for IOPCIDevice");
        return nullptr;
    }
    auto* iter = IOService::getMatchingServices(dict);
    dict->release();
    if (iter == nullptr) {
        SYSLOG("SMCRS", "Failed to get iterator over IOPCIDevice");
        return nullptr;
    }
    this->cards = OSArray::withCapacity(0);
    if (this->cards == nullptr) {
        SYSLOG("SMCRS", "Failed to allocate cards array");
        iter->release();
        return nullptr;
    }
    for (auto* device = OSDynamicCast(IOPCIDevice, iter->getNextObject()); device;
         device       = OSDynamicCast(IOPCIDevice, iter->getNextObject()))
    {
        WIOKit::awaitPublishing(device);
        auto vendorID  = WIOKit::readPCIConfigValue(device, WIOKit::kIOPCIConfigVendorID);
        auto classCode = (WIOKit::readPCIConfigValue(device, WIOKit::kIOPCIConfigClassCode) >> 8)
                         & WIOKit::ClassCode::PCISubclassMask;
        if (vendorID == WIOKit::VendorID::ATIAMD
            && (classCode == WIOKit::ClassCode::DisplayController || classCode == WIOKit::ClassCode::VGAController
                || classCode == WIOKit::ClassCode::Ex3DController || classCode == WIOKit::ClassCode::XGAController))
        {
            auto* card = new SMCRSCard{};
            if (card == nullptr) { continue; }
            if (card->initialise(device)) {
                this->cards->setObject(card);
            }
            card->release();
        }
    }
    iter->release();

    if (this->cards->getCount() == 0) {
        OSSafeReleaseNULL(this->cards);
        return nullptr;
    }

    DBGLOG("SMCRS", "Found %u cards", this->cards->getCount());

    auto* primaryCard = this->getCard(0);
    UInt16 activePowerVendorID = 0;
    UInt16 activePowerDeviceID = 0;
    UInt64 activePowerRegistryEntryID = 0;
    const bool activePowerCardZeroReady =
        primaryCard != nullptr
        && primaryCard->getPhysicalPCIIdentity(
            &activePowerVendorID, &activePowerDeviceID, &activePowerRegistryEntryID);
    Vega20ActivePowerOneShot::setCardEligibility(
        activePowerCardZeroReady, activePowerVendorID, activePowerDeviceID,
        activePowerRegistryEntryID, primaryCard != nullptr && primaryCard->isExactVega20());

    const bool activePowerEnabled = Vega20ActivePowerOneShot::shouldRegisterPowerKey();
    if (Vega20ActivePowerOneShot::diagnosticsRequested()) {
        this->publishActivePowerDiagnostics();
    }

    UInt8 vega20FanCount = 0;
    for (UInt32 i = 0; i < this->cards->getCount(); i++) {
        auto* card = this->getCard(i);
        if (card == nullptr) { continue; }

        VirtualSMCAPI::addKey(KeyTGxD(i), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new RGPUTempValue(this, i)));
        VirtualSMCAPI::addKey(KeyTGxP(i), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new RGPUTempValue(this, i)));
        VirtualSMCAPI::addKey(KeyTGxd(i), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new RGPUTempValue(this, i)));
        VirtualSMCAPI::addKey(KeyTGxp(i), vsmcPlugin.data,
                              VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new RGPUTempValue(this, i)));

        if (card->supportsPower()) {
            VirtualSMCAPI::addKey(KeyPGxR(i), vsmcPlugin.data,
                                  VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new RGPUPowerValue(this, i)));
            VirtualSMCAPI::addKey(KeyPGxC(i), vsmcPlugin.data,
                                  VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new RGPUPowerValue(this, i)));
        }

        if (i == 0 && activePowerEnabled) {
            VirtualSMCAPI::addKey(
                KeyPGxR(i), vsmcPlugin.data,
                VirtualSMCAPI::valueWithSp(
                    0, SmcKeyTypeSp96, new RGPUActivePowerOneShotValue(this, i)));
        }

        if (card->supportsFrequencyTelemetry()) {
            VirtualSMCAPI::addKey(
                KeyCGxC(i), vsmcPlugin.data,
                VirtualSMCAPI::valueWithUint32(
                    0, new RGPUFrequencyValue(this, i, SMCRSGPUFrequency::Core)));
            VirtualSMCAPI::addKey(
                KeyCGxM(i), vsmcPlugin.data,
                VirtualSMCAPI::valueWithUint32(
                    0, new RGPUFrequencyValue(this, i, SMCRSGPUFrequency::Memory)));
        }

        const auto fanSMCIndex = Vega20FanSMCIndexBase + vega20FanCount;
        if (card->supportsFanRPMTelemetry() && fanSMCIndex < MaxIndexCount) {
            VirtualSMCAPI::addKey(
                KeyFxAc(fanSMCIndex), vsmcPlugin.data,
                VirtualSMCAPI::valueWithFp(
                    0, SmcKeyTypeFpe2, new RGPUFanRPMValue(this, i)));

            const SMCRSFanDescriptor descriptor{
                6, static_cast<UInt8>(i), 4, 0, "Vega20 GPU"
            };
            VirtualSMCAPI::addKey(
                KeyFxID(fanSMCIndex), vsmcPlugin.data,
                VirtualSMCAPI::valueWithData(
                    reinterpret_cast<const SMC_DATA*>(&descriptor), sizeof(descriptor),
                    SmcKeyTypeFds, nullptr, SMC_KEY_ATTRIBUTE_CONST | SMC_KEY_ATTRIBUTE_READ));
            vega20FanCount++;
        }

        if (i == 0) {
            VirtualSMCAPI::addKey(KeyTGDD, vsmcPlugin.data,
                                  VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new RGPUTempValue(this, i)));
        }
    }

    if (vega20FanCount > 0) {
        VirtualSMCAPI::addKey(
            KeyFNum, vsmcPlugin.data,
            VirtualSMCAPI::valueWithUint8(
                static_cast<UInt8>(Vega20FanSMCIndexBase + vega20FanCount), nullptr,
                SMC_KEY_ATTRIBUTE_CONST | SMC_KEY_ATTRIBUTE_READ));
    }

    // VG0C: Voltage
    // IG0R: Current
    // PG0C: Power
    // PG0R: Power

    qsort(const_cast<VirtualSMCKeyValue*>(vsmcPlugin.data.data()), vsmcPlugin.data.size(), sizeof(VirtualSMCKeyValue),
          VirtualSMCKeyValue::compare);

    return this;
}

bool PRODUCT_NAME::start(IOService* provider)
{
    if (!IOService::start(provider)) {
        SYSLOG("SMCRS", "Failed to start the parent");
        return false;
    }

    SYSLOG("SMCRS", "Copyright 2023-2024 ChefKiss. If you've paid for this, you've been scammed.");

    this->setProperty("VersionInfo", kextVersion);

    this->vsmcNotifier = VirtualSMCAPI::registerHandler(vsmcNotificationHandler, this);
    if (this->vsmcNotifier == nullptr) {
        SYSLOG("init", "VirtualSMCAPI::registerHandler failed");
        IOService::stop(provider);
        return false;
    }

    if (Vega20SMUSurvey::diagnosticsRequested()) {
        this->publishSMUSurveyDiagnostics();
        this->smuSurveyWorkLoop = IOWorkLoop::workLoop();
        this->smuSurveyTimer = IOTimerEventSource::timerEventSource(this, smuSurveyTimerAction);
        if (this->smuSurveyWorkLoop != nullptr && this->smuSurveyTimer != nullptr
            && this->smuSurveyWorkLoop->addEventSource(this->smuSurveyTimer) == kIOReturnSuccess)
        {
            this->smuSurveyTimer->setTimeoutMS(Vega20ActivePowerOneShot::RefreshIntervalMs);

            if (Vega20ActivePowerOneShot::diagnosticsRequested()) {
                Vega20ActivePowerOneShot::setPeriodicPathReady(true);
                this->publishActivePowerDiagnostics();
            }
        } else {
            if (Vega20ActivePowerOneShot::diagnosticsRequested()) {
                Vega20ActivePowerOneShot::setPeriodicPathReady(false);
            }
            this->stopSMUSurveyDiagnostics();
        }
    }

    return true;
}

bool PRODUCT_NAME::vsmcNotificationHandler(void* target, void*, IOService* newService, IONotifier*)
{
    if (target == nullptr || newService == nullptr) {
        SYSLOG("SMCRS", "Null notification");
        return false;
    }

    auto& plugin = static_cast<PRODUCT_NAME*>(target)->vsmcPlugin;
    auto  ret = newService->callPlatformFunction(VirtualSMCAPI::SubmitPlugin, true, target, &plugin, nullptr, nullptr);
    if (ret == kIOReturnSuccess) {
        DBGLOG("SMCRS", "Submitted plugin");
        return true;
    }
    if (ret == kIOReturnUnsupported) { SYSLOG("SMCRS", "Plugin submitted to non-VSMC"); }
    else {
        SYSLOG("SMCRS", "Plugin submission failure: 0x%X", ret);
    }
    return false;
}

void PRODUCT_NAME::stop(IOService*) { PANIC("SMCRS", "Called stop!!!"); }

void PRODUCT_NAME::free()
{
    this->stopSMUSurveyDiagnostics();
    OSSafeReleaseNULL(this->cards);
    IOService::free();
}

UInt32 PRODUCT_NAME::getCardCount() { return this->cards ? this->cards->getCount() : 0; }

SMCRSCard* PRODUCT_NAME::getCard(UInt32 index)
{
    if (index >= this->getCardCount()) { return nullptr; }
    return OSDynamicCast(SMCRSCard, this->cards->getObject(index));
}

UInt16 PRODUCT_NAME::getTemperature(UInt32 index)
{
    UInt16 temp = 0xFF;
    auto*  obj  = this->getCard(index);
    if (obj != nullptr) { obj->getTemperature(&temp); }
    return temp;
}

float PRODUCT_NAME::getPower(UInt32 index)
{
    float power = 0.0;
    auto* obj   = this->getCard(index);
    if (obj != nullptr) { obj->getPower(&power); }
    return power;
}

IOReturn PRODUCT_NAME::getFrequency(UInt32 index, SMCRSGPUFrequency frequency, UInt32* data)
{
    auto* obj = this->getCard(index);
    if (obj == nullptr) { return kIOReturnNotFound; }
    return obj->getFrequency(frequency, data);
}

IOReturn PRODUCT_NAME::getFanRPM(UInt32 index, UInt32* data)
{
    auto* obj = this->getCard(index);
    if (obj == nullptr) { return kIOReturnNotFound; }
    return obj->getFanRPM(data);
}

IOReturn PRODUCT_NAME::getActivePowerOneShot(UInt32 index, UInt32* data)
{
    if (index != 0 || data == nullptr) { return kIOReturnBadArgument; }
    return Vega20ActivePowerOneShot::readPower(data);
}

void PRODUCT_NAME::publishSMUSurveyDiagnostics()
{
    Vega20SMUSurveyView view;
    Vega20SMUSurvey::getDiagnostics(&view);
    this->setProperty("Vega20SMUSurveyGateEnabled", view.gateEnabled);
    this->setProperty("Vega20SMUSurveyLiluRegistrationError", view.liluRegistrationError, 32);
    this->setProperty("Vega20SMUSurveyTargetSeen", view.targetSeen);
    this->setProperty("Vega20SMUSurveyTargetPatternMatch", view.targetPatternMatch);
    this->setProperty("Vega20SMUSurveyHookRouted", view.hookRouted);
    this->setProperty("Vega20SMUSurveyTotalCalls", view.totalCalls, 64);
    this->setProperty("Vega20SMUSurveyLastMessageID", view.lastMessageID, 32);
    this->setProperty("Vega20SMUSurveyLastArgument", view.lastArgument, 32);
    this->setProperty("Vega20SMUSurveyLastCallTimestampNs", view.lastCallTimestampNs, 64);
    this->setProperty("Vega20SMUSurveyCount10", view.count10, 64);
    this->setProperty("Vega20SMUSurveyCount11", view.count11, 64);
    this->setProperty("Vega20SMUSurveyCount14", view.count14, 64);
    this->setProperty("Vega20SMUSurveyCount2D", view.count2D, 64);
    this->setProperty("Vega20SMUSurveyCount3C", view.count3C, 64);
    this->setProperty("Vega20SMUSurveyCount86", view.count86, 64);
    this->setProperty("Vega20SMUSurveyCount9D", view.count9D, 64);
    this->setProperty("Vega20SMUSurveyCountA6", view.countA6, 64);
    this->setProperty("Vega20SMUSurveyOtherCount", view.otherCount, 64);
}

void PRODUCT_NAME::publishActivePowerDiagnostics()
{
    Vega20ActivePowerView view;
    Vega20ActivePowerOneShot::getDiagnostics(&view);

    this->setProperty("Vega20ActivePowerGateEnabled", view.gateEnabled);
    this->setProperty("Vega20ActivePowerSurveyGateEnabled", view.surveyGateEnabled);
    this->setProperty("Vega20ActivePowerPassiveConflict", view.passivePowerConflict);
    this->setProperty("Vega20ActivePowerTargetSeen", view.targetSeen);
    this->setProperty("Vega20ActivePowerTargetPatternMatch", view.targetPatternMatch);
    this->setProperty("Vega20ActivePowerAllocatorHookRouted", view.allocatorHookRouted);
    this->setProperty("Vega20ActivePowerAllocatorResolved", view.allocatorResolved);
    this->setProperty("Vega20ActivePowerAllocatorCalled", view.allocatorCalled);
    this->setProperty("Vega20ActivePowerAllocatorCallCount", view.allocatorCallCount, 32);
    this->setProperty("Vega20ActivePowerBufferAllocated", view.bufferAllocated);
    this->setProperty("Vega20ActivePowerBufferPrepared", view.bufferPrepared);
    this->setProperty("Vega20ActivePowerCpuPointerValid", view.cpuPointerValid);
    this->setProperty("Vega20ActivePowerHardwareAddressValid", view.hardwareAddressValid);
    this->setProperty("Vega20ActivePowerAddressType", "AppleReservedVRAMMC");
    this->setProperty("Vega20ActivePowerEarlyVendorID", view.earlyVendorID, 16);
    this->setProperty("Vega20ActivePowerEarlyDeviceID", view.earlyDeviceID, 16);
    this->setProperty("Vega20ActivePowerEarlyRegistryEntryID", view.earlyRegistryEntryID, 64);
    this->setProperty("Vega20ActivePowerEarlyVega20Match", view.earlyVega20Match);
    this->setProperty("Vega20ActivePowerEarlyIdentityAmbiguous",
                      view.earlyIdentityAmbiguous);
    this->setProperty("Vega20ActivePowerLateVendorID", view.lateVendorID, 16);
    this->setProperty("Vega20ActivePowerLateDeviceID", view.lateDeviceID, 16);
    this->setProperty("Vega20ActivePowerLateRegistryEntryID", view.lateRegistryEntryID, 64);
    this->setProperty("Vega20ActivePowerCardZeroEligible", view.cardZeroEligible);
    this->setProperty("Vega20ActivePowerLiluRegistrationError", view.liluRegistrationError, 32);
    this->setProperty("Vega20ActivePowerPeriodicEnabled", view.periodicEnabled);
    this->setProperty("Vega20ActivePowerRefreshIntervalMs", view.refreshIntervalMs, 32);
    this->setProperty("Vega20ActivePowerRefreshAttempts", view.refreshAttempts, 64);
    this->setProperty("Vega20ActivePowerRefreshSuccesses", view.refreshSuccesses, 64);
    this->setProperty("Vega20ActivePowerRefreshSkippedBusy", view.refreshSkippedBusy, 64);
    this->setProperty("Vega20ActivePowerTransactionCollisions",
                      view.transactionCollisions, 64);
    this->setProperty("Vega20ActivePowerTerminalDisabled", view.terminalDisabled);
    this->setProperty("Vega20ActivePowerLastHighResponse", view.lastHighResponse, 32);
    this->setProperty("Vega20ActivePowerLastLowResponse", view.lastLowResponse, 32);
    this->setProperty("Vega20ActivePowerLastTransfer14Response",
                      view.lastTransfer14Response, 32);
    this->setProperty("Vega20ActivePowerCurrSocketPowerRaw", view.currSocketPowerRaw, 32);
    this->setProperty("Vega20ActivePowerPowerWatts", view.powerWatts, 32);
    this->setProperty("Vega20ActivePowerPowerValid", view.powerValid);
    this->setProperty("Vega20ActivePowerLastSuccessAgeMs", view.lastSuccessAgeMs, 64);
    this->setProperty("Vega20ActivePowerTerminalStage",
                      Vega20ActivePowerOneShot::stageName(view.terminalStage));
    this->setProperty("Vega20ActivePowerTerminalStageCode",
                      static_cast<UInt32>(view.terminalStage), 32);
    this->setProperty("Vega20ActivePowerTerminalError",
                      Vega20ActivePowerOneShot::errorName(view.terminalError));
    this->setProperty("Vega20ActivePowerTerminalErrorCode",
                      static_cast<UInt32>(view.terminalError), 32);
}

void PRODUCT_NAME::smuSurveyTimerAction(OSObject* owner, IOTimerEventSource* sender)
{
    auto* service = OSDynamicCast(PRODUCT_NAME, owner);
    if (service == nullptr || sender == nullptr) { return; }

    if (Vega20ActivePowerOneShot::diagnosticsRequested()) {
        Vega20ActivePowerOneShot::refresh(service->getCard(0));
        service->publishActivePowerDiagnostics();
    }
    service->publishSMUSurveyDiagnostics();
    sender->setTimeoutMS(Vega20ActivePowerOneShot::RefreshIntervalMs);
}

void PRODUCT_NAME::stopSMUSurveyDiagnostics()
{
    if (this->smuSurveyTimer != nullptr) {
        if (Vega20ActivePowerOneShot::diagnosticsRequested()) {
            Vega20ActivePowerOneShot::clearPeriodicPathReady();
        }
        this->smuSurveyTimer->disable();
        this->smuSurveyTimer->cancelTimeout();
        if (this->smuSurveyWorkLoop != nullptr) {
            this->smuSurveyWorkLoop->removeEventSource(this->smuSurveyTimer);
        }
    }
    OSSafeReleaseNULL(this->smuSurveyTimer);
    OSSafeReleaseNULL(this->smuSurveyWorkLoop);
}

static const char* BootArgumentDebug[] = {
    "-RSDebug",
};

PluginConfiguration ADDPR(config) {
    xStringify(PRODUCT_NAME),
    parseModuleVersion(xStringify(MODULE_VERSION)),
    LiluAPI::AllowNormal | LiluAPI::AllowInstallerRecovery | LiluAPI::AllowSafeMode,
    nullptr,
    0,
    BootArgumentDebug,
    arrsize(BootArgumentDebug),
    nullptr,
    0,
    KernelVersion::Mojave,
    KernelVersion::Tahoe,
    []() {
        Vega20SMUSurvey::initialiseRouting();
        Vega20ActivePowerOneShot::initialiseRouting();
    },
};
