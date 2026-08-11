// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#pragma once
#include "SMCRSCard.hpp"
#include "Vega20ActivePowerOneShot.hpp"
#include "Vega20SMUSurvey.hpp"
#include <Headers/kern_iokit.hpp>
#include <IOKit/IOService.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOWorkLoop.h>
#include <stdatomic.h>
#include <VirtualSMCSDK/AppleSmcBridge.hpp>
#include <VirtualSMCSDK/kern_vsmcapi.hpp>

class EXPORT PRODUCT_NAME : public IOService
{
    OSDeclareDefaultStructors(PRODUCT_NAME);

    static constexpr size_t      MaxIndexCount = sizeof("0123456789ABCDEF") - 1;
    static constexpr const char* KeyIndexes    = "0123456789ABCDEF";

    static constexpr SMC_KEY KeyTGxP(size_t i) { return SMC_MAKE_IDENTIFIER('T', 'G', KeyIndexes[i], 'P'); }
    static constexpr SMC_KEY KeyTGxD(size_t i) { return SMC_MAKE_IDENTIFIER('T', 'G', KeyIndexes[i], 'D'); }
    static constexpr SMC_KEY KeyTGxp(size_t i) { return SMC_MAKE_IDENTIFIER('T', 'G', KeyIndexes[i], 'p'); }
    static constexpr SMC_KEY KeyTGxd(size_t i) { return SMC_MAKE_IDENTIFIER('T', 'G', KeyIndexes[i], 'd'); }
    static constexpr SMC_KEY KeyTGDD = SMC_MAKE_IDENTIFIER('T', 'G', 'D', 'D');
    static constexpr SMC_KEY KeyPGxR(size_t i) { return SMC_MAKE_IDENTIFIER('P', 'G', KeyIndexes[i], 'R'); }
    static constexpr SMC_KEY KeyPGxC(size_t i) { return SMC_MAKE_IDENTIFIER('P', 'G', KeyIndexes[i], 'C'); }
    static constexpr SMC_KEY KeyCGxC(size_t i) { return SMC_MAKE_IDENTIFIER('C', 'G', KeyIndexes[i], 'C'); }
    static constexpr SMC_KEY KeyCGxM(size_t i) { return SMC_MAKE_IDENTIFIER('C', 'G', KeyIndexes[i], 'M'); }
    static constexpr SMC_KEY KeyFNum = SMC_MAKE_IDENTIFIER('F', 'N', 'u', 'm');
    static constexpr SMC_KEY KeyFxAc(size_t i) { return SMC_MAKE_IDENTIFIER('F', KeyIndexes[i], 'A', 'c'); }
    static constexpr SMC_KEY KeyFxID(size_t i) { return SMC_MAKE_IDENTIFIER('F', KeyIndexes[i], 'I', 'D'); }
    static constexpr size_t  Vega20FanSMCIndexBase = 7;

    VirtualSMCAPI::Plugin vsmcPlugin{
        .product = xStringify(PRODUCT_NAME),
        .version = parseModuleVersion(xStringify(MODULE_VERSION)),
        .apiver  = VirtualSMCAPI::Version,
    };

    OSArray*    cards{nullptr};
    IONotifier* vsmcNotifier{nullptr};
    IONotifier* frequencySleepWakeNotifier{nullptr};
    _Atomic(bool) frequencyLifecycleNotifierRegistered;
    IOWorkLoop* smuSurveyWorkLoop{nullptr};
    IOTimerEventSource* smuSurveyTimer{nullptr};
    _Atomic(bool) mp1TimerSuspended;

    void publishSMUSurveyDiagnostics();
    void publishActivePowerDiagnostics();
    void publishVega20FrequencyLifecycleDiagnostics(
        const Vega20FrequencyLifecycleView* suppliedView = nullptr);
    void stopSMUSurveyDiagnostics();
    static void smuSurveyTimerAction(OSObject* owner, IOTimerEventSource* sender);

public:
    IOService* probe(IOService* provider, SInt32* score) APPLE_KEXT_OVERRIDE;
    bool       start(IOService* provider) APPLE_KEXT_OVERRIDE;
    void       free() APPLE_KEXT_OVERRIDE;
    void       stop(IOService* provider) APPLE_KEXT_OVERRIDE;

    virtual UInt32     getCardCount();
    virtual SMCRSCard* getCard(UInt32 index);
    virtual UInt16     getTemperature(UInt32 index);
    virtual float      getPower(UInt32 index);
    virtual IOReturn   getFrequency(UInt32 index, SMCRSGPUFrequency frequency, UInt32* data);
    virtual IOReturn   getFanRPM(UInt32 index, UInt32* data);
    IOReturn           getActivePowerOneShot(UInt32 index, UInt32* data);

    static bool vsmcNotificationHandler(void* target, void* refCon, IOService* newService, IONotifier* notifier);
    static IOReturn frequencySleepWakeNotificationHandler(
        void* target, void* refCon, UInt32 messageType, IOService* provider,
        void* messageArgument, vm_size_t argSize);
};
