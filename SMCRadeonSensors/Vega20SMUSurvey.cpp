// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#include "Vega20SMUSurvey.hpp"
#include <Headers/kern_api.hpp>
#include <Headers/kern_version.hpp>
#include <Headers/kern_patcher.hpp>
#include <Headers/kern_time.hpp>
#include <Headers/kern_util.hpp>
#include <libkern/libkern.h>
#include <stdatomic.h>

static_assert(sizeof(void*) == 8, "The audited Apple Vega20 sender is x86_64 only");
static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "The SMU survey requires lock-free 64-bit atomics");

namespace
{
// The survey concept and initial pass-through wrapper are adapted from
// LorysMay's implementation shared with KGP.
constexpr const char* BootArgument = "-smcrv20smusniff";
constexpr const char* TargetBundleID = "com.apple.kext.AMDRadeonX5000HWLibs";
constexpr const char* TargetSymbol = "_Vega20_SendMsgToSmcWithParameter";
constexpr mach_vm_address_t TargetFunctionOffset = 0x1E8EB9;

// Exact 25G76 entry bytes. Besides identifying the function, these preserve
// the audited x86_64 ABI mapping: RDI=SMU object, ESI=message, EDX=argument.
constexpr UInt8 TargetEntryPattern[] = {
    0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56,
    0x41, 0x55, 0x41, 0x54, 0x53, 0x50, 0x41, 0x89,
    0xD7, 0x89, 0xF3, 0x49, 0x89, 0xFE, 0x48, 0x8B,
    0x3F, 0xE8, 0x99, 0x6C, 0xEE, 0xFF,
};

// Exact 25G76 body bytes at function + 0x37. They cover the Vega20 MP1
// response, argument, and message register offsets 0x29A, 0x292, and 0x282.
constexpr mach_vm_address_t TargetMailboxPatternOffset = 0x37;
constexpr UInt8 TargetMailboxPattern[] = {
    0xBE, 0x01, 0x00, 0x00, 0x00, 0x31, 0xD2, 0x31,
    0xC9, 0x41, 0xB8, 0x9A, 0x02, 0x00, 0x00, 0xE8,
    0x6B, 0x93, 0xFE, 0xFF, 0x4C, 0x89, 0xF7, 0x89,
    0xC6, 0x31, 0xD2, 0xE8, 0xC4, 0x17, 0xF5, 0xFF,
    0x49, 0x8B, 0x3E, 0xBE, 0x01, 0x00, 0x00, 0x00,
    0x31, 0xD2, 0x31, 0xC9, 0x41, 0xB8, 0x92, 0x02,
    0x00, 0x00, 0xE8, 0x48, 0x93, 0xFE, 0xFF, 0x4C,
    0x89, 0xF7, 0x89, 0xC6, 0x44, 0x89, 0xFA, 0xE8,
    0xA0, 0x17, 0xF5, 0xFF, 0x49, 0x8B, 0x3E, 0xBE,
    0x01, 0x00, 0x00, 0x00, 0x31, 0xD2, 0x31, 0xC9,
    0x41, 0xB8, 0x82, 0x02, 0x00, 0x00, 0xE8, 0x24,
    0x93, 0xFE, 0xFF, 0x41, 0x89, 0xC4, 0x49, 0x8B,
};

// Exact 25G76 body bytes at function + 0xD5. They verify that the resolved
// 0x282 register receives the unchanged message and that the response wait
// follows the write.
constexpr mach_vm_address_t TargetMessageWritePatternOffset = 0xD5;
constexpr UInt8 TargetMessageWritePattern[] = {
    0x4C, 0x89, 0xF7, 0x44, 0x89, 0xE6, 0x89, 0xDA,
    0xE8, 0x39, 0x17, 0xF5, 0xFF, 0x4C, 0x89, 0xF7,
    0xE8, 0x7F, 0xFC, 0xFF, 0xFF, 0x41, 0x89, 0xC7,
};

const char* TargetPaths[] = {
    "/System/Library/Extensions/AMDRadeonX5000HWServices.kext/Contents/PlugIns/AMDRadeonX5000HWLibs.kext/Contents/MacOS/AMDRadeonX5000HWLibs",
};

KernelPatcher::KextInfo TargetKext{
    TargetBundleID, TargetPaths, arrsize(TargetPaths),
    {true, false, false, false, true}, {}, KernelPatcher::KextInfo::Unloaded
};

using AppleVega20SendMessage = UInt32 (*)(void* smu, UInt32 message, UInt32 argument);
AppleVega20SendMessage OriginalSendMessage{nullptr};

_Atomic(bool) GateEnabled = ATOMIC_VAR_INIT(false);
_Atomic(bool) TargetSeen = ATOMIC_VAR_INIT(false);
_Atomic(bool) TargetPatternMatch = ATOMIC_VAR_INIT(false);
_Atomic(bool) HookRouted = ATOMIC_VAR_INIT(false);
_Atomic(UInt32) LiluRegistrationError = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LastCall = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LastCallTimestampNs = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) TotalCalls = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Count10 = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Count11 = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Count14 = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Count2D = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Count3C = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Count86 = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Count9D = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) CountA6 = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) OtherCount = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) Last10Argument = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) Last11Argument = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) Last14Argument = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Last10TimestampNs = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Last11TimestampNs = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Last14TimestampNs = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Last10Generation = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Last11Generation = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) Last14Generation = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) PendingAddressHigh = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) PendingAddressLow = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LastTable6MCAddress = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LastTable6Generation = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) CurrentLifecycleGeneration = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) PreSleepTable6MCAddress = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) TransitionTable6MCAddress = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) TransitionTable6TimestampNs = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) TransitionGeneration = ATOMIC_VAR_INIT(0);
_Atomic(bool) TransitionTable6CaptureClaimed = ATOMIC_VAR_INIT(false);
_Atomic(bool) TransitionTable6Observed = ATOMIC_VAR_INIT(false);

bool patternFitsImage(mach_vm_address_t imageOffset, size_t patternSize, size_t imageSize)
{
    return imageOffset <= imageSize && patternSize <= imageSize - imageOffset;
}

bool hasExactTargetPatterns(mach_vm_address_t target, mach_vm_address_t image, size_t imageSize)
{
    if (target < image || target - image != TargetFunctionOffset) { return false; }

    if (!patternFitsImage(TargetFunctionOffset, sizeof(TargetEntryPattern), imageSize)
        || memcmp(reinterpret_cast<const void*>(target), TargetEntryPattern,
                  sizeof(TargetEntryPattern)) != 0)
    {
        return false;
    }

    const auto mailboxImageOffset = TargetFunctionOffset + TargetMailboxPatternOffset;
    if (!patternFitsImage(mailboxImageOffset, sizeof(TargetMailboxPattern), imageSize)
        || memcmp(reinterpret_cast<const void*>(target + TargetMailboxPatternOffset),
                  TargetMailboxPattern, sizeof(TargetMailboxPattern)) != 0)
    {
        return false;
    }

    const auto messageWriteImageOffset = TargetFunctionOffset + TargetMessageWritePatternOffset;
    return patternFitsImage(messageWriteImageOffset, sizeof(TargetMessageWritePattern), imageSize)
           && memcmp(reinterpret_cast<const void*>(target + TargetMessageWritePatternOffset),
                     TargetMessageWritePattern, sizeof(TargetMessageWritePattern)) == 0;
}

UInt32 wrapSendMessage(void* smu, UInt32 message, UInt32 argument)
{
    const UInt64 nowNs = getCurrentTimeNs();
    const UInt64 generation = atomic_load_explicit(
        &CurrentLifecycleGeneration, memory_order_acquire);
    atomic_store_explicit(&LastCallTimestampNs, nowNs, memory_order_release);
    const UInt64 packedCall = (static_cast<UInt64>(message) << 32) | argument;
    atomic_store_explicit(&LastCall, packedCall, memory_order_release);
    atomic_fetch_add_explicit(&TotalCalls, 1, memory_order_relaxed);

    _Atomic(UInt64)* bucket = nullptr;
    switch (message) {
        case 0x10:
            atomic_store_explicit(&Last10Argument, argument, memory_order_relaxed);
            atomic_store_explicit(&Last10TimestampNs, nowNs, memory_order_relaxed);
            atomic_store_explicit(&Last10Generation, generation, memory_order_release);
            atomic_store_explicit(&PendingAddressHigh, argument, memory_order_release);
            bucket = &Count10;
            break;
        case 0x11:
            atomic_store_explicit(&Last11Argument, argument, memory_order_relaxed);
            atomic_store_explicit(&Last11TimestampNs, nowNs, memory_order_relaxed);
            atomic_store_explicit(&Last11Generation, generation, memory_order_release);
            atomic_store_explicit(&PendingAddressLow, argument, memory_order_release);
            bucket = &Count11;
            break;
        case 0x14: {
            atomic_store_explicit(&Last14Argument, argument, memory_order_relaxed);
            atomic_store_explicit(&Last14TimestampNs, nowNs, memory_order_relaxed);
            atomic_store_explicit(&Last14Generation, generation, memory_order_release);
            if (argument == 6) {
                const UInt64 mcAddress =
                    (static_cast<UInt64>(atomic_load_explicit(
                         &PendingAddressHigh, memory_order_acquire)) << 32)
                    | atomic_load_explicit(&PendingAddressLow, memory_order_acquire);
                atomic_store_explicit(&LastTable6MCAddress, mcAddress,
                                      memory_order_relaxed);
                atomic_store_explicit(&LastTable6Generation, generation,
                                      memory_order_release);

                const UInt64 transition = atomic_load_explicit(
                    &TransitionGeneration, memory_order_acquire);
                bool expected = false;
                if (transition != 0 && generation == transition
                    && atomic_load_explicit(&Last10Generation,
                                            memory_order_acquire) == generation
                    && atomic_load_explicit(&Last11Generation,
                                            memory_order_acquire) == generation
                    && atomic_compare_exchange_strong_explicit(
                        &TransitionTable6CaptureClaimed, &expected, true,
                        memory_order_acq_rel, memory_order_acquire))
                {
                    atomic_store_explicit(&TransitionTable6MCAddress, mcAddress,
                                          memory_order_relaxed);
                    atomic_store_explicit(&TransitionTable6TimestampNs, nowNs,
                                          memory_order_relaxed);
                    atomic_store_explicit(&TransitionTable6Observed, true,
                                          memory_order_release);
                }
            }
            bucket = &Count14;
            break;
        }
        case 0x2D: bucket = &Count2D; break;
        case 0x3C: bucket = &Count3C; break;
        case 0x86: bucket = &Count86; break;
        case 0x9D: bucket = &Count9D; break;
        case 0xA6: bucket = &CountA6; break;
        default: bucket = &OtherCount; break;
    }
    atomic_fetch_add_explicit(bucket, 1, memory_order_relaxed);

    return OriginalSendMessage(smu, message, argument);
}

void targetKextLoaded(void*, KernelPatcher& patcher, size_t index,
                      mach_vm_address_t address, size_t size)
{
    if (index != TargetKext.loadIndex
        || !atomic_load_explicit(&GateEnabled, memory_order_acquire))
    {
        return;
    }

    atomic_store_explicit(&TargetSeen, true, memory_order_release);
    const auto target = patcher.solveSymbol(index, TargetSymbol, address, size, false);
    if (target == 0) {
        patcher.clearError();
        return;
    }
    if (!hasExactTargetPatterns(target, address, size)) { return; }
    atomic_store_explicit(&TargetPatternMatch, true, memory_order_release);

    KernelPatcher::RouteRequest request{TargetSymbol, wrapSendMessage, OriginalSendMessage};
    if (!patcher.routeMultiple(index, &request, 1, address, size)) {
        patcher.clearError();
        return;
    }

    atomic_store_explicit(&HookRouted, true, memory_order_release);
}
}

void Vega20SMUSurvey::initialiseRouting()
{
    // The verified Darwin-27 image carries the same 25G342 HWLibs donor.
    // Every target load still requires the live sender entry and mailbox
    // contract to match before this passive observer is routed.
    const auto kernel = getKernelVersion();
    const bool eligibleKernel = kernel == KernelVersion::Tahoe
                                || static_cast<int>(kernel) == 27;
    const bool gateEnabled = eligibleKernel && checkKernelArgument(BootArgument);
    atomic_store_explicit(&GateEnabled, gateEnabled, memory_order_release);
    if (!gateEnabled) { return; }

    const auto error = lilu.onKextLoad(&TargetKext, 1, targetKextLoaded, nullptr);
    if (error != LiluAPI::Error::NoError) {
        atomic_store_explicit(&LiluRegistrationError, static_cast<UInt32>(error),
                              memory_order_release);
    }
}

bool Vega20SMUSurvey::diagnosticsRequested()
{
    return atomic_load_explicit(&GateEnabled, memory_order_acquire);
}

void Vega20SMUSurvey::beginSleepWakeGeneration(UInt64 generation)
{
    if (!diagnosticsRequested() || generation == 0) { return; }

    atomic_store_explicit(&PreSleepTable6MCAddress,
                          atomic_load_explicit(&LastTable6MCAddress,
                                               memory_order_acquire),
                          memory_order_relaxed);
    atomic_store_explicit(&TransitionTable6MCAddress, 0, memory_order_relaxed);
    atomic_store_explicit(&TransitionTable6TimestampNs, 0, memory_order_relaxed);
    atomic_store_explicit(&TransitionTable6Observed, false, memory_order_relaxed);
    atomic_store_explicit(&TransitionTable6CaptureClaimed, false,
                          memory_order_relaxed);
    atomic_store_explicit(&TransitionGeneration, generation, memory_order_relaxed);
    atomic_store_explicit(&CurrentLifecycleGeneration, generation,
                          memory_order_release);
}

void Vega20SMUSurvey::getDiagnostics(Vega20SMUSurveyView* view)
{
    if (view == nullptr) { return; }

    *view = {};
    view->gateEnabled = atomic_load_explicit(&GateEnabled, memory_order_acquire);
    view->targetSeen = atomic_load_explicit(&TargetSeen, memory_order_acquire);
    view->targetPatternMatch = atomic_load_explicit(&TargetPatternMatch, memory_order_acquire);
    view->hookRouted = atomic_load_explicit(&HookRouted, memory_order_acquire);
    view->liluRegistrationError =
        atomic_load_explicit(&LiluRegistrationError, memory_order_acquire);
    const UInt64 packedCall = atomic_load_explicit(&LastCall, memory_order_acquire);
    view->lastMessageID = static_cast<UInt32>(packedCall >> 32);
    view->lastArgument = static_cast<UInt32>(packedCall);
    view->lastCallTimestampNs =
        atomic_load_explicit(&LastCallTimestampNs, memory_order_acquire);
    view->totalCalls = atomic_load_explicit(&TotalCalls, memory_order_acquire);
    view->count10 = atomic_load_explicit(&Count10, memory_order_acquire);
    view->count11 = atomic_load_explicit(&Count11, memory_order_acquire);
    view->count14 = atomic_load_explicit(&Count14, memory_order_acquire);
    view->count2D = atomic_load_explicit(&Count2D, memory_order_acquire);
    view->count3C = atomic_load_explicit(&Count3C, memory_order_acquire);
    view->count86 = atomic_load_explicit(&Count86, memory_order_acquire);
    view->count9D = atomic_load_explicit(&Count9D, memory_order_acquire);
    view->countA6 = atomic_load_explicit(&CountA6, memory_order_acquire);
    view->otherCount = atomic_load_explicit(&OtherCount, memory_order_acquire);
    view->last10Argument = atomic_load_explicit(&Last10Argument, memory_order_acquire);
    view->last11Argument = atomic_load_explicit(&Last11Argument, memory_order_acquire);
    view->last14Argument = atomic_load_explicit(&Last14Argument, memory_order_acquire);
    view->last10TimestampNs = atomic_load_explicit(&Last10TimestampNs, memory_order_acquire);
    view->last11TimestampNs = atomic_load_explicit(&Last11TimestampNs, memory_order_acquire);
    view->last14TimestampNs = atomic_load_explicit(&Last14TimestampNs, memory_order_acquire);
    view->last10Generation = atomic_load_explicit(&Last10Generation, memory_order_acquire);
    view->last11Generation = atomic_load_explicit(&Last11Generation, memory_order_acquire);
    view->last14Generation = atomic_load_explicit(&Last14Generation, memory_order_acquire);
    view->lastTable6MCAddress = atomic_load_explicit(&LastTable6MCAddress, memory_order_acquire);
    view->lastTable6Generation = atomic_load_explicit(&LastTable6Generation, memory_order_acquire);
    view->preSleepTable6MCAddress = atomic_load_explicit(
        &PreSleepTable6MCAddress, memory_order_acquire);
    view->transitionTable6Observed = atomic_load_explicit(
        &TransitionTable6Observed, memory_order_acquire);
    view->transitionTable6MCAddress = atomic_load_explicit(
        &TransitionTable6MCAddress, memory_order_acquire);
    view->transitionTable6TimestampNs = atomic_load_explicit(
        &TransitionTable6TimestampNs, memory_order_acquire);
    view->transitionGeneration = atomic_load_explicit(
        &TransitionGeneration, memory_order_acquire);
    view->transitionTable6AddressStable = view->transitionTable6Observed
                                          && view->preSleepTable6MCAddress != 0
                                          && view->transitionTable6MCAddress
                                                 == view->preSleepTable6MCAddress;
}
