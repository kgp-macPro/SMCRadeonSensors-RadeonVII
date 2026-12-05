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
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>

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

    atomic_init(&this->frequencyLifecycleNotifierRegistered, false);
    atomic_init(&this->mp1TimerSuspended, false);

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

    // Register the Vega20 MP1 lifecycle observer after the baseline service,
    // VirtualSMC and periodic Active Power setup have completed, without
    // interposing on the hardware-validated Active Power startup sequence.
    auto* primaryCard = this->getCard(0);
    if (primaryCard != nullptr && primaryCard->supportsVega20MP1Lifecycle()) {
        this->frequencySleepWakeNotifier = registerPrioritySleepWakeInterest(
            frequencySleepWakeNotificationHandler, this, nullptr);
        const bool registered = this->frequencySleepWakeNotifier != nullptr;
        atomic_store_explicit(&this->frequencyLifecycleNotifierRegistered,
                              registered, memory_order_release);
        if (!registered) {
            SYSLOG("SMCRS", "[Vega20MP1Lifecycle] failed to register priority sleep/wake notification; dynamic MP1 telemetry suspended fail-closed");
            atomic_store_explicit(&this->mp1TimerSuspended, true,
                                  memory_order_release);
            if (this->smuSurveyTimer != nullptr) {
                this->smuSurveyTimer->disable();
                this->smuSurveyTimer->cancelTimeout();
            }
            primaryCard->suspendVega20MP1Telemetry();
            Vega20ActivePowerOneShot::suspendForSystemSleep(1);
        }
        this->publishVega20FrequencyLifecycleDiagnostics();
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
    if (this->frequencySleepWakeNotifier != nullptr) {
        this->frequencySleepWakeNotifier->remove();
        this->frequencySleepWakeNotifier = nullptr;
    }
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

    Vega20FrequencyLifecycleView before;
    const bool publishLifecycle = index == 0 && obj->supportsFrequencyTelemetry();
    if (publishLifecycle) { obj->getVega20FrequencyLifecycleDiagnostics(&before); }

    const auto result = obj->getFrequency(frequency, data);
    if (publishLifecycle) {
        Vega20FrequencyLifecycleView after;
        obj->getVega20FrequencyLifecycleDiagnostics(&after);
        if (after.state != before.state
            || after.clockRevalidationAttempts != before.clockRevalidationAttempts
            || after.clockRevalidationSuccesses != before.clockRevalidationSuccesses
            || after.clockRevalidationFailures != before.clockRevalidationFailures)
        {
            this->publishVega20FrequencyLifecycleDiagnostics(&after);
        }
    }
    return result;
}

IOReturn PRODUCT_NAME::getFanRPM(UInt32 index, UInt32* data)
{
    auto* obj = this->getCard(index);
    if (obj == nullptr) { return kIOReturnNotFound; }

    Vega20FrequencyLifecycleView before;
    const bool publishLifecycle = index == 0 && obj->supportsFanRPMTelemetry();
    if (publishLifecycle) { obj->getVega20FrequencyLifecycleDiagnostics(&before); }
    const auto result = obj->getFanRPM(data);
    if (publishLifecycle) {
        Vega20FrequencyLifecycleView after;
        obj->getVega20FrequencyLifecycleDiagnostics(&after);
        if (after.state != before.state
            || after.fanRevalidationAttempts != before.fanRevalidationAttempts
            || after.fanRevalidationSuccesses != before.fanRevalidationSuccesses
            || after.fanRevalidationFailures != before.fanRevalidationFailures)
        {
            this->publishVega20FrequencyLifecycleDiagnostics(&after);
        }
    }
    return result;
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
    this->setProperty("Vega20SMUSurveyLast10Argument", view.last10Argument, 32);
    this->setProperty("Vega20SMUSurveyLast11Argument", view.last11Argument, 32);
    this->setProperty("Vega20SMUSurveyLast14Argument", view.last14Argument, 32);
    this->setProperty("Vega20SMUSurveyLast10TimestampNs", view.last10TimestampNs, 64);
    this->setProperty("Vega20SMUSurveyLast11TimestampNs", view.last11TimestampNs, 64);
    this->setProperty("Vega20SMUSurveyLast14TimestampNs", view.last14TimestampNs, 64);
    this->setProperty("Vega20SMUSurveyLast10Generation", view.last10Generation, 64);
    this->setProperty("Vega20SMUSurveyLast11Generation", view.last11Generation, 64);
    this->setProperty("Vega20SMUSurveyLast14Generation", view.last14Generation, 64);
    this->setProperty("Vega20SMUSurveyLastTable6MCAddress",
                      view.lastTable6MCAddress, 64);
    this->setProperty("Vega20SMUSurveyLastTable6Generation",
                      view.lastTable6Generation, 64);
    this->setProperty("Vega20SMUSurveyPreSleepTable6MCAddress",
                      view.preSleepTable6MCAddress, 64);
    this->setProperty("Vega20SMUSurveyTransitionTable6MCAddress",
                      view.transitionTable6MCAddress, 64);
    this->setProperty("Vega20SMUSurveyTransitionTable6TimestampNs",
                      view.transitionTable6TimestampNs, 64);
    this->setProperty("Vega20SMUSurveyTransitionGeneration",
                      view.transitionGeneration, 64);
    this->setProperty("Vega20SMUSurveyTransitionTable6Observed",
                      view.transitionTable6Observed);
    this->setProperty("Vega20SMUSurveyTransitionTable6AddressStable",
                      view.transitionTable6AddressStable);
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
    this->setProperty("Vega20ActivePowerLifecycleSuspended",
                      view.lifecycleSuspended);
    this->setProperty("Vega20ActivePowerWakeRevalidationPending",
                      view.wakeRevalidationPending);
    this->setProperty("Vega20ActivePowerWakeResourceValidated",
                      view.wakeResourceValidated);
    this->setProperty("Vega20ActivePowerAllocationReusedAfterWake",
                      view.allocationReusedAfterWake);
    this->setProperty("Vega20ActivePowerAllocationReacquiredAfterWake",
                      view.allocationReacquiredAfterWake);
    this->setProperty("Vega20ActivePowerLifecycleGeneration",
                      view.lifecycleGeneration, 64);
    this->setProperty("Vega20ActivePowerLifecycleSuspendCount",
                      view.lifecycleSuspendCount, 64);
    this->setProperty("Vega20ActivePowerLifecycleWakeCount",
                      view.lifecycleWakeCount, 64);
    this->setProperty("Vega20ActivePowerLifecycleRearmCount",
                      view.lifecycleRearmCount, 64);
    this->setProperty("Vega20ActivePowerLifecycleBlockedRefreshes",
                      view.lifecycleBlockedRefreshes, 64);
    this->setProperty("Vega20ActivePowerSuccessfulAppleInitialiseCount",
                      view.successfulAppleInitialiseCount, 64);
    this->setProperty("Vega20ActivePowerAllocationEpoch", view.allocationEpoch, 64);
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

void PRODUCT_NAME::publishVega20FrequencyLifecycleDiagnostics(
    const Vega20FrequencyLifecycleView* suppliedView)
{
    auto* card = this->getCard(0);
    if (card == nullptr || !card->supportsVega20MP1Lifecycle()) { return; }

    Vega20FrequencyLifecycleView localView;
    const auto* view = suppliedView;
    if (view == nullptr) {
        card->getVega20FrequencyLifecycleDiagnostics(&localView);
        view = &localView;
    }

    this->setProperty("Vega20FrequencyLifecycleNotifierRegistered",
                      atomic_load_explicit(&this->frequencyLifecycleNotifierRegistered,
                                           memory_order_acquire));
    this->setProperty("Vega20FrequencyLifecycleState",
                      SMCRSCard::vega20FrequencyLifecycleStateName(view->state));
    this->setProperty("Vega20FrequencyLifecycleStateCode",
                      static_cast<UInt32>(view->state), 32);
    this->setProperty("Vega20FrequencyLifecycleGeneration", view->generation, 64);
    this->setProperty("Vega20FrequencySuspendCount", view->suspendCount, 64);
    this->setProperty("Vega20FrequencyWakeCount", view->wakeCount, 64);
    this->setProperty("Vega20MP1LifecycleState",
                      SMCRSCard::vega20FrequencyLifecycleStateName(view->state));
    this->setProperty("Vega20MP1LifecycleStateCode",
                      static_cast<UInt32>(view->state), 32);
    this->setProperty("Vega20MP1LifecycleGeneration", view->generation, 64);
    this->setProperty("Vega20MP1SuspendCount", view->suspendCount, 64);
    this->setProperty("Vega20MP1WakeCount", view->wakeCount, 64);
    this->setProperty("Vega20MP1TimerSuspended",
                      atomic_load_explicit(&this->mp1TimerSuspended,
                                           memory_order_acquire));
    this->setProperty("Vega20ClockRevalidationAttempts",
                      view->clockRevalidationAttempts, 64);
    this->setProperty("Vega20ClockRevalidationSuccesses",
                      view->clockRevalidationSuccesses, 64);
    this->setProperty("Vega20ClockRevalidationFailures",
                      view->clockRevalidationFailures, 64);
    this->setProperty("Vega20ClockLastMessage", view->clockLastMessage, 32);
    this->setProperty("Vega20ClockLastSelector", view->clockLastArgument, 32);
    this->setProperty("Vega20ClockLastResponse", view->clockLastResponse, 32);
    this->setProperty("Vega20ClockLastStatus",
                      SMCRSCard::vega20MailboxStatusName(view->clockLastStatus));
    this->setProperty("Vega20ClockLastStatusCode",
                      static_cast<UInt32>(view->clockLastStatus), 32);
    this->setProperty("Vega20ClockPermanentlyDisabled",
                      view->clockPermanentlyDisabled);
    this->setProperty("Vega20ClockPermanentDisableReason",
                      SMCRSCard::vega20ClockDisableReasonName(
                          view->clockDisableReason));
    this->setProperty("Vega20ClockPairValid", view->clockPairValid);
    this->setProperty("Vega20ClockSMUVersionValid", view->smuVersionValid);
    this->setProperty("Vega20FanRevalidationAttempts",
                      view->fanRevalidationAttempts, 64);
    this->setProperty("Vega20FanRevalidationSuccesses",
                      view->fanRevalidationSuccesses, 64);
    this->setProperty("Vega20FanRevalidationFailures",
                      view->fanRevalidationFailures, 64);
    this->setProperty("Vega20FanLastMessage", view->fanLastMessage, 32);
    this->setProperty("Vega20FanLastResponse", view->fanLastResponse, 32);
    this->setProperty("Vega20FanLastStatus",
                      SMCRSCard::vega20MailboxStatusName(view->fanLastStatus));
    this->setProperty("Vega20FanPermanentlyDisabled",
                      view->fanPermanentlyDisabled);
    this->setProperty("Vega20FanRPMValid", view->fanRPMValid);
}

IOReturn PRODUCT_NAME::frequencySleepWakeNotificationHandler(
    void* target, void*, UInt32 messageType, IOService*, void* messageArgument,
    vm_size_t)
{
    auto* service = OSDynamicCast(PRODUCT_NAME, static_cast<PRODUCT_NAME*>(target));
    if (service == nullptr) { return kIOReturnBadArgument; }

    auto* card = service->getCard(0);
    switch (messageType) {
        case kIOMessageSystemWillSleep:
        case kIOMessageSystemWillPowerOff:
        case kIOMessageSystemWillRestart: {
            UInt64 generation = 1;
            if (card != nullptr) {
                Vega20FrequencyLifecycleView view;
                card->getVega20FrequencyLifecycleDiagnostics(&view);
                generation = view.generation + 1;
            }
            atomic_store_explicit(&service->mp1TimerSuspended, true,
                                  memory_order_release);
            if (service->smuSurveyTimer != nullptr) {
                service->smuSurveyTimer->disable();
                service->smuSurveyTimer->cancelTimeout();
            }
            Vega20SMUSurvey::beginSleepWakeGeneration(generation);
            if (card != nullptr) { card->suspendVega20MP1Telemetry(); }
            Vega20ActivePowerOneShot::suspendForSystemSleep(generation);
            service->publishVega20FrequencyLifecycleDiagnostics();
            service->publishSMUSurveyDiagnostics();
            service->publishActivePowerDiagnostics();
            break;
        }
        case kIOMessageSystemHasPoweredOn:
        case kIOMessageSystemWillNotSleep: {
            UInt64 generation = 1;
            if (card != nullptr
                && card->getVega20FrequencyLifecycleState()
                       != Vega20FrequencyLifecycleState::Running)
            {
                card->markVega20MP1NeedsRevalidation();
                Vega20FrequencyLifecycleView view;
                card->getVega20FrequencyLifecycleDiagnostics(&view);
                generation = view.generation;
                Vega20ActivePowerOneShot::markNeedsWakeRevalidation(generation);
                service->publishVega20FrequencyLifecycleDiagnostics();
            }
            atomic_store_explicit(&service->mp1TimerSuspended, false,
                                  memory_order_release);
            if (service->smuSurveyTimer != nullptr) {
                service->smuSurveyTimer->enable();
                service->smuSurveyTimer->setTimeoutMS(
                    Vega20ActivePowerOneShot::RefreshIntervalMs);
            }
            service->publishActivePowerDiagnostics();
            break;
        }
        case kIOMessageCanSystemSleep:
        case kIOMessageSystemWillPowerOn: break;
        default: return kIOReturnUnsupported;
    }

    auto* note = static_cast<sleepWakeNote*>(messageArgument);
    if (note != nullptr) {
        note->returnValue = 0;
        acknowledgeSleepWakeNotification(note->powerRef);
    }
    return kIOReturnSuccess;
}

void PRODUCT_NAME::smuSurveyTimerAction(OSObject* owner, IOTimerEventSource* sender)
{
    auto* service = OSDynamicCast(PRODUCT_NAME, owner);
    if (service == nullptr || sender == nullptr) { return; }
    if (atomic_load_explicit(&service->mp1TimerSuspended, memory_order_acquire)) {
        return;
    }

    if (Vega20ActivePowerOneShot::diagnosticsRequested()) {
        auto* card = service->getCard(0);
        Vega20ActivePowerView before;
        Vega20ActivePowerOneShot::getDiagnostics(&before);
        bool rearmedThisTick = false;
        if (before.wakeRevalidationPending && card != nullptr) {
            const bool mp1Ready = card->revalidateVega20MP1ForPower();
            if (mp1Ready) {
                rearmedThisTick = Vega20ActivePowerOneShot::tryResumeAfterWake(card);
                service->publishVega20FrequencyLifecycleDiagnostics();
            }
        }
        if (!before.wakeRevalidationPending || !rearmedThisTick) {
            Vega20ActivePowerView current;
            Vega20ActivePowerOneShot::getDiagnostics(&current);
            if (!current.wakeRevalidationPending) {
                Vega20ActivePowerOneShot::refresh(card);
            }
        }
        service->publishActivePowerDiagnostics();
    }
    service->publishSMUSurveyDiagnostics();
    if (!atomic_load_explicit(&service->mp1TimerSuspended, memory_order_acquire)) {
        sender->setTimeoutMS(Vega20ActivePowerOneShot::RefreshIntervalMs);
    }
}

void PRODUCT_NAME::stopSMUSurveyDiagnostics()
{
    atomic_store_explicit(&this->mp1TimerSuspended, true, memory_order_release);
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
    // Lilu's pinned header ends at Tahoe; the runtime compares this numeric
    // major with Darwin 27. Keep the hardware telemetry opt-ins independent.
    static_cast<KernelVersion>(27),
    []() {
        Vega20SMUSurvey::initialiseRouting();
        Vega20ActivePowerOneShot::initialiseRouting();
    },
};
