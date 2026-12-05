// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#include "Vega20ActivePowerOneShot.hpp"
#include "SMCRSCard.hpp"
#include "Vega20SMUSurvey.hpp"
#include <Headers/kern_api.hpp>
#include <Headers/kern_version.hpp>
#include <Headers/kern_devinfo.hpp>
#include <Headers/kern_iokit.hpp>
#include <Headers/kern_patcher.hpp>
#include <Headers/kern_time.hpp>
#include <Headers/kern_util.hpp>
#include <IOKit/IOLib.h>
#include <IOKit/pci/IOPCIDevice.h>
#include <libkern/libkern.h>
#include <mach-o/loader.h>
#include <stdatomic.h>

static_assert(sizeof(void*) == 8, "The audited Apple Vega20 ABI is x86_64 only");
static_assert(ATOMIC_INT_LOCK_FREE == 2, "Active Power requires lock-free 32-bit atomics");
static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "Active Power requires lock-free 64-bit atomics");

namespace
{
// The active Vega20 SMU metrics/table-6 sequence is adapted from LorysMay's
// experimental Power implementation shared with KGP. The destination strategy
// is derived from KGP's audit of Apple's 25G76 reserved-VRAM allocator path.
constexpr const char* BootArgument = "-smcrv20activepwrpoc";
constexpr const char* SurveyBootArgument = "-smcrv20smusniff";
constexpr const char* PassiveBootArgument = "-smcrv20passivepwrpoc";
constexpr const char* TargetBundleID = "com.apple.kext.AMDRadeonX5000HWLibs";
constexpr const char* SmuInitialiseSymbol = "_SmuVega20_Initialize";
constexpr const char* AllocateFBMemorySymbol = "_PECI_AllocateFBMemory";
constexpr UInt16 AMDVendorID = 0x1002;
constexpr UInt32 PPResultOK = 1;
constexpr mach_vm_address_t SmuInitialiseOffset = 0x1EA233;
constexpr mach_vm_address_t AllocateFBMemoryOffset = 0x0D3323;
constexpr mach_vm_address_t MetricsAllocationCallsiteOffset = 0x287;
constexpr mach_vm_address_t AllocateFBMemoryBodyOffset = 0xB0;
constexpr UInt8 Sentinel = 0xA5;
constexpr UInt64 NanosecondsPerMillisecond = 1000ULL * 1000ULL;
constexpr UInt64 QuietIntervalNs =
    static_cast<UInt64>(Vega20ActivePowerOneShot::QuietIntervalMs)
    * NanosecondsPerMillisecond;
constexpr UInt32 UnsetResponse = 0xFFFFFFFFU;

constexpr UInt8 SmuInitialiseEntryPattern[] = {
    0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56,
    0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xEC,
    0x18, 0x41, 0x89, 0xF4, 0x48, 0x89, 0xFB, 0x31,
    0xC0, 0x89, 0x45, 0xC4, 0x89, 0x45, 0xD0, 0x89,
    0x45, 0xD4, 0x89, 0x45, 0xC8, 0x89, 0x45, 0xCC,
    0x48, 0x8B, 0x3F, 0xBE, 0xF0, 0x00, 0x00, 0x00,
    0xBA, 0x02, 0x00, 0x00, 0x00, 0xE8, 0x8A, 0x23,
    0xEE, 0xFF, 0x48, 0x89, 0x43, 0x20, 0x48, 0x85,
};

// This exact callsite verifies the live PECI argument, the 0x5C logical size,
// zero third argument, high/low result pointers, allocator call, and the
// version-1/size-0x5C descriptor write used by table 6 on 25G76.
constexpr UInt8 MetricsAllocationCallsitePattern[] = {
    0x48, 0x8B, 0x3B, 0xBE, 0x5C, 0x00, 0x00, 0x00,
    0x31, 0xD2, 0x4C, 0x89, 0xF9, 0x4D, 0x89, 0xE0,
    0xE8, 0x54, 0x8E, 0xEE, 0xFF, 0x48, 0x85, 0xC0,
    0x0F, 0x84, 0xB2, 0x06, 0x00, 0x00, 0x49, 0x89,
    0xC5, 0x48, 0xB8, 0x01, 0x00, 0x00, 0x00, 0x5C,
    0x00, 0x00, 0x00,
};

constexpr UInt8 AllocateFBMemoryEntryPattern[] = {
    0x55, 0x48, 0x89, 0xE5, 0x41, 0x57, 0x41, 0x56,
    0x41, 0x54, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x4C,
    0x89, 0xC3, 0x49, 0x89, 0xCE, 0x49, 0x89, 0xFF,
    0x31, 0xC0, 0x48, 0x89, 0x45, 0xD8, 0x48, 0x89,
    0x45, 0xD0, 0x48, 0x89, 0x45, 0xC8, 0x48, 0x89,
    0x45, 0xC0, 0x48, 0x89, 0x45, 0xB8, 0x48, 0x89,
    0x45, 0xB0, 0x48, 0x89, 0x45, 0xA0, 0x48, 0x8D,
    0x86, 0xFF, 0x0F, 0x00, 0x00, 0x48, 0x25, 0x00,
};

// This body pattern verifies the private MCIL type-0x80 request and the ABI
// that returns high, low, and CPU mapping values to the caller.
constexpr UInt8 AllocateFBMemoryBodyPattern[] = {
    0x48, 0xB8, 0x48, 0x00, 0x00, 0x00, 0x80, 0x00,
    0x00, 0x00, 0x48, 0x8D, 0x75, 0x98, 0x48, 0x89,
    0x06, 0x48, 0xB8, 0x09, 0x00, 0x00, 0x02, 0x01,
    0x00, 0x00, 0x00, 0x48, 0x89, 0x46, 0x34, 0x49,
    0x8B, 0x07, 0x48, 0x8B, 0x78, 0x08, 0xFF, 0x50,
    0x60, 0x85, 0xC0, 0x74, 0x04, 0x31, 0xC0, 0xEB,
    0x0F, 0x8B, 0x45, 0xB4, 0x41, 0x89, 0x06, 0x8B,
    0x45, 0xB0, 0x89, 0x03, 0x48, 0x8B, 0x45, 0xC0,
};

const char* TargetPaths[] = {
    "/System/Library/Extensions/AMDRadeonX5000HWServices.kext/Contents/PlugIns/AMDRadeonX5000HWLibs.kext/Contents/MacOS/AMDRadeonX5000HWLibs",
};

KernelPatcher::KextInfo TargetKext{
    TargetBundleID, TargetPaths, arrsize(TargetPaths),
    {true, false, false, false, true}, {}, KernelPatcher::KextInfo::Unloaded
};

using AppleSmuVega20Initialise = UInt32 (*)(void* smuManager, UInt32 firmwareType);
using ApplePECIAllocateFBMemory = void* (*)(void* peci, UInt64 size, UInt32 flags,
                                            UInt32* mcAddressHigh, UInt32* mcAddressLow);
AppleSmuVega20Initialise OriginalSmuVega20Initialise{nullptr};
ApplePECIAllocateFBMemory AllocateFBMemory{nullptr};

_Atomic(bool) GateEnabled = ATOMIC_VAR_INIT(false);
_Atomic(bool) SurveyGateEnabled = ATOMIC_VAR_INIT(false);
_Atomic(bool) PassivePowerConflict = ATOMIC_VAR_INIT(false);
_Atomic(bool) EarlyIdentityReady = ATOMIC_VAR_INIT(false);
_Atomic(bool) EarlyIdentityMatch = ATOMIC_VAR_INIT(false);
_Atomic(bool) EarlyIdentityAmbiguous = ATOMIC_VAR_INIT(false);
_Atomic(UInt16) EarlyVendorID = ATOMIC_VAR_INIT(0);
_Atomic(UInt16) EarlyDeviceID = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) EarlyRegistryEntryID = ATOMIC_VAR_INIT(0);
_Atomic(bool) TargetSeen = ATOMIC_VAR_INIT(false);
_Atomic(bool) TargetPatternMatch = ATOMIC_VAR_INIT(false);
_Atomic(bool) AllocatorResolved = ATOMIC_VAR_INIT(false);
_Atomic(bool) HookRouted = ATOMIC_VAR_INIT(false);
_Atomic(UInt32) LiluRegistrationError = ATOMIC_VAR_INIT(0);
_Atomic(bool) AllocatorCalled = ATOMIC_VAR_INIT(false);
_Atomic(UInt32) AllocatorCallCount = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) SuccessfulAppleInitialiseCount = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) AllocationEpoch = ATOMIC_VAR_INIT(0);
_Atomic(bool) BufferAllocated = ATOMIC_VAR_INIT(false);
_Atomic(bool) BufferPrepared = ATOMIC_VAR_INIT(false);
_Atomic(uintptr_t) BufferCPUAddress = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) BufferMCAddressHigh = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) BufferMCAddressLow = ATOMIC_VAR_INIT(0);
_Atomic(bool) CardZeroEligible = ATOMIC_VAR_INIT(false);
_Atomic(bool) LateIdentityReady = ATOMIC_VAR_INIT(false);
_Atomic(bool) PhysicalIdentityValidated = ATOMIC_VAR_INIT(false);
_Atomic(UInt16) LateVendorID = ATOMIC_VAR_INIT(0);
_Atomic(UInt16) LateDeviceID = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LateRegistryEntryID = ATOMIC_VAR_INIT(0);
_Atomic(bool) PeriodicPathReady = ATOMIC_VAR_INIT(false);
_Atomic(bool) PeriodicEnabled = ATOMIC_VAR_INIT(false);
_Atomic(bool) TerminalDisabled = ATOMIC_VAR_INIT(false);
_Atomic(bool) LifecycleSuspended = ATOMIC_VAR_INIT(false);
_Atomic(bool) WakeRevalidationPending = ATOMIC_VAR_INIT(false);
_Atomic(bool) WakeResourceValidated = ATOMIC_VAR_INIT(false);
_Atomic(bool) AllocationReusedAfterWake = ATOMIC_VAR_INIT(false);
_Atomic(bool) AllocationReacquiredAfterWake = ATOMIC_VAR_INIT(false);
_Atomic(UInt64) LifecycleGeneration = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) SuspendAllocationEpoch = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LifecycleSuspendCount = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LifecycleWakeCount = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LifecycleRearmCount = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) LifecycleBlockedRefreshes = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) RefreshAttempts = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) RefreshSuccesses = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) RefreshSkippedBusy = ATOMIC_VAR_INIT(0);
_Atomic(UInt64) TransactionCollisions = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) LastResponse10 = ATOMIC_VAR_INIT(UnsetResponse);
_Atomic(UInt32) LastResponse11 = ATOMIC_VAR_INIT(UnsetResponse);
_Atomic(UInt32) LastResponse14 = ATOMIC_VAR_INIT(UnsetResponse);
_Atomic(UInt32) LastPowerWatts = ATOMIC_VAR_INIT(0);
// Packed coherent cache: upper 48 bits are monotonic milliseconds and lower
// 16 bits are whole watts. A zero tuple means no readable sample; 0 W remains
// valid because a successful sample always has a nonzero timestamp.
_Atomic(UInt64) PowerSnapshot = ATOMIC_VAR_INIT(0);
_Atomic(UInt32) TerminalStage = ATOMIC_VAR_INIT(
    static_cast<UInt32>(Vega20ActivePowerStage::Disabled));
_Atomic(UInt32) TerminalError = ATOMIC_VAR_INIT(
    static_cast<UInt32>(Vega20ActivePowerError::None));

IOLock* ActiveTransactionLock{nullptr};
UInt8 OwnedMetricsCopy[Vega20ActivePowerOneShot::MetricsSize]{};

bool patternFitsImage(mach_vm_address_t offset, size_t patternSize, size_t imageSize)
{
    return offset <= imageSize && patternSize <= imageSize - offset;
}

bool addressInsideImage(mach_vm_address_t target, mach_vm_address_t image, size_t imageSize)
{
    return target >= image && target - image < imageSize;
}

bool hasExactImageABI(mach_vm_address_t image, size_t imageSize)
{
    if (imageSize < sizeof(mach_header_64)) { return false; }
    const auto* header = reinterpret_cast<const mach_header_64*>(image);
    return header->magic == MH_MAGIC_64 && header->cputype == CPU_TYPE_X86_64
           && header->filetype == MH_KEXT_BUNDLE;
}

bool hasExactTargetPatterns(mach_vm_address_t initialise, mach_vm_address_t allocator,
                            mach_vm_address_t image, size_t imageSize)
{
    if (!hasExactImageABI(image, imageSize)
        || !addressInsideImage(initialise, image, imageSize)
        || !addressInsideImage(allocator, image, imageSize)
        || initialise - image != SmuInitialiseOffset
        || allocator - image != AllocateFBMemoryOffset)
    {
        return false;
    }

    if (!patternFitsImage(SmuInitialiseOffset, sizeof(SmuInitialiseEntryPattern), imageSize)
        || memcmp(reinterpret_cast<const void*>(initialise), SmuInitialiseEntryPattern,
                  sizeof(SmuInitialiseEntryPattern)) != 0)
    {
        return false;
    }

    const auto callsiteImageOffset = SmuInitialiseOffset + MetricsAllocationCallsiteOffset;
    if (!patternFitsImage(callsiteImageOffset, sizeof(MetricsAllocationCallsitePattern), imageSize)
        || memcmp(reinterpret_cast<const void*>(initialise + MetricsAllocationCallsiteOffset),
                  MetricsAllocationCallsitePattern,
                  sizeof(MetricsAllocationCallsitePattern)) != 0)
    {
        return false;
    }

    if (!patternFitsImage(AllocateFBMemoryOffset, sizeof(AllocateFBMemoryEntryPattern), imageSize)
        || memcmp(reinterpret_cast<const void*>(allocator), AllocateFBMemoryEntryPattern,
                  sizeof(AllocateFBMemoryEntryPattern)) != 0)
    {
        return false;
    }

    const auto allocatorBodyImageOffset = AllocateFBMemoryOffset + AllocateFBMemoryBodyOffset;
    return patternFitsImage(allocatorBodyImageOffset, sizeof(AllocateFBMemoryBodyPattern), imageSize)
           && memcmp(reinterpret_cast<const void*>(allocator + AllocateFBMemoryBodyOffset),
                     AllocateFBMemoryBodyPattern, sizeof(AllocateFBMemoryBodyPattern)) == 0;
}

void setStage(Vega20ActivePowerStage stage)
{
    atomic_store_explicit(&TerminalStage, static_cast<UInt32>(stage), memory_order_release);
}

void failClosed(Vega20ActivePowerError error)
{
    UInt32 expected = static_cast<UInt32>(Vega20ActivePowerError::None);
    atomic_compare_exchange_strong_explicit(
        &TerminalError, &expected, static_cast<UInt32>(error),
        memory_order_acq_rel, memory_order_acquire);
    atomic_store_explicit(&PowerSnapshot, 0, memory_order_release);
    atomic_store_explicit(&PeriodicEnabled, false, memory_order_release);
    atomic_store_explicit(&TerminalDisabled, true, memory_order_release);
    setStage(Vega20ActivePowerStage::FailedDisabled);
}

void validatePhysicalIdentityIfReady()
{
    // Lilu's early PCI scan and the VirtualSMC card registration can run in
    // either order. A missing early scan is not an identity mismatch: defer
    // the comparison until both complete, while keeping power transactions
    // disabled. A real mismatch still fails closed before any SMU request.
    if (!atomic_load_explicit(&EarlyIdentityMatch, memory_order_acquire)
        || !atomic_load_explicit(&LateIdentityReady, memory_order_acquire))
    {
        return;
    }

    if (atomic_load_explicit(&EarlyVendorID, memory_order_acquire)
            != atomic_load_explicit(&LateVendorID, memory_order_acquire)
        || atomic_load_explicit(&EarlyDeviceID, memory_order_acquire)
            != atomic_load_explicit(&LateDeviceID, memory_order_acquire)
        || atomic_load_explicit(&EarlyRegistryEntryID, memory_order_acquire)
            != atomic_load_explicit(&LateRegistryEntryID, memory_order_acquire))
    {
        atomic_store_explicit(&CardZeroEligible, false, memory_order_release);
        failClosed(Vega20ActivePowerError::PhysicalIdentityMismatch);
        return;
    }

    atomic_store_explicit(&PhysicalIdentityValidated, true, memory_order_release);
}

bool isDisplayClass(UInt32 classCode)
{
    const UInt32 displayClass = (classCode >> 8) & WIOKit::ClassCode::PCISubclassMask;
    return displayClass == WIOKit::ClassCode::DisplayController
           || displayClass == WIOKit::ClassCode::VGAController
           || displayClass == WIOKit::ClassCode::Ex3DController
           || displayClass == WIOKit::ClassCode::XGAController;
}

struct EarlyIdentityScan
{
    bool unresolvedRadeon{false};
    UInt32 distinctMatches{0};
    UInt16 vendorID{0};
    UInt16 deviceID{0};
    UInt64 registryEntryID{0};
};

void inspectEarlyVideoEntry(IORegistryEntry* entry, bool amdHint, EarlyIdentityScan* scan)
{
    if (scan == nullptr) { return; }
    if (entry == nullptr || !WIOKit::awaitPublishing(entry)) {
        if (amdHint) { scan->unresolvedRadeon = true; }
        return;
    }

    auto* pci = OSDynamicCast(IOPCIDevice, entry);
    if (pci == nullptr) {
        if (amdHint) { scan->unresolvedRadeon = true; }
        return;
    }

    const UInt32 vendorRaw = WIOKit::readPCIConfigValue(pci, WIOKit::kIOPCIConfigVendorID);
    const UInt32 deviceRaw = WIOKit::readPCIConfigValue(pci, WIOKit::kIOPCIConfigDeviceID);
    const UInt32 classRaw = WIOKit::readPCIConfigValue(pci, WIOKit::kIOPCIConfigClassCode);
    if (vendorRaw == 0xFFFFFFFFU || deviceRaw == 0xFFFFFFFFU || classRaw == 0xFFFFFFFFU) {
        if (amdHint) { scan->unresolvedRadeon = true; }
        return;
    }

    const UInt16 vendor = static_cast<UInt16>(vendorRaw);
    const UInt16 device = static_cast<UInt16>(deviceRaw);
    if (vendor != AMDVendorID || !isDisplayClass(classRaw)) {
        return;
    }

    const UInt64 entryID = pci->getRegistryEntryID();
    if (entryID == 0) {
        scan->unresolvedRadeon = true;
        return;
    }
    if (scan->distinctMatches == 0) {
        scan->vendorID = vendor;
        scan->deviceID = device;
        scan->registryEntryID = entryID;
        scan->distinctMatches = 1;
    }
    else if (scan->registryEntryID != entryID) {
        scan->distinctMatches++;
    }
}

void patcherLoaded(void*, KernelPatcher&)
{
    if (!atomic_load_explicit(&GateEnabled, memory_order_acquire)) { return; }

    auto* deviceInfo = DeviceInfo::create();
    if (deviceInfo == nullptr) {
        failClosed(Vega20ActivePowerError::EarlyDeviceInfoUnavailable);
        return;
    }

    EarlyIdentityScan scan;
    inspectEarlyVideoEntry(deviceInfo->videoBuiltin, false, &scan);
    for (size_t i = 0; i < deviceInfo->videoExternal.size(); i++) {
        auto& video = deviceInfo->videoExternal[i];
        inspectEarlyVideoEntry(video.video, video.vendor == AMDVendorID, &scan);
    }

    atomic_store_explicit(&EarlyIdentityAmbiguous,
                          scan.unresolvedRadeon || scan.distinctMatches > 1,
                          memory_order_relaxed);
    atomic_store_explicit(&EarlyIdentityReady, true, memory_order_release);
    if (scan.unresolvedRadeon || scan.distinctMatches > 1) {
        failClosed(Vega20ActivePowerError::EarlyIdentityAmbiguous);
        return;
    }
    if (scan.distinctMatches != 1) {
        failClosed(Vega20ActivePowerError::EarlyRadeonMissing);
        return;
    }

    atomic_store_explicit(&EarlyVendorID, scan.vendorID, memory_order_relaxed);
    atomic_store_explicit(&EarlyDeviceID, scan.deviceID, memory_order_relaxed);
    atomic_store_explicit(&EarlyRegistryEntryID, scan.registryEntryID, memory_order_relaxed);
    atomic_store_explicit(&EarlyIdentityMatch, true, memory_order_release);
    setStage(Vega20ActivePowerStage::WaitingForTarget);
    validatePhysicalIdentityIfReady();
}

UInt32 wrapSmuVega20Initialise(void* smuManager, UInt32 firmwareType)
{
    const UInt32 result = OriginalSmuVega20Initialise(smuManager, firmwareType);
    if (result != PPResultOK) {
        failClosed(Vega20ActivePowerError::AppleInitialiseFailed);
        return result;
    }

    const UInt64 initialiseEpoch = atomic_fetch_add_explicit(
        &SuccessfulAppleInitialiseCount, 1, memory_order_acq_rel) + 1;

    if (!atomic_load_explicit(&GateEnabled, memory_order_acquire)
        || !atomic_load_explicit(&SurveyGateEnabled, memory_order_acquire)
        || atomic_load_explicit(&PassivePowerConflict, memory_order_acquire)
        || !atomic_load_explicit(&EarlyIdentityMatch, memory_order_acquire)
        || !atomic_load_explicit(&TargetPatternMatch, memory_order_acquire)
        || !atomic_load_explicit(&AllocatorResolved, memory_order_acquire))
    {
        return result;
    }

    // A later successful Apple initializer invocation is a canonical allocator
    // epoch with a live PECI context. Allocate once for that invocation and
    // atomically replace our retained CPU/MC pair only after it succeeds.
    setStage(Vega20ActivePowerStage::WaitingForAllocation);
    if (smuManager == nullptr) {
        failClosed(Vega20ActivePowerError::ApplePECIContextInvalid);
        return result;
    }
    auto* peci = *reinterpret_cast<void* const volatile*>(smuManager);
    if (peci == nullptr) {
        failClosed(Vega20ActivePowerError::ApplePECIContextInvalid);
        return result;
    }

    UInt32 addressHigh = 0;
    UInt32 addressLow = 0;
    atomic_store_explicit(&AllocatorCalled, true, memory_order_relaxed);
    atomic_fetch_add_explicit(&AllocatorCallCount, 1, memory_order_relaxed);
    void* cpuPointer = AllocateFBMemory(peci, Vega20ActivePowerOneShot::MetricsSize, 0,
                                        &addressHigh, &addressLow);
    if (cpuPointer == nullptr) {
        failClosed(Vega20ActivePowerError::AppleAllocationFailed);
        return result;
    }
    if (addressHigh == 0 && addressLow == 0) {
        failClosed(Vega20ActivePowerError::AppleAllocationAddressInvalid);
        return result;
    }

    if (ActiveTransactionLock != nullptr) { IOLockLock(ActiveTransactionLock); }
    atomic_store_explicit(&BufferCPUAddress, reinterpret_cast<uintptr_t>(cpuPointer),
                          memory_order_relaxed);
    atomic_store_explicit(&BufferMCAddressHigh, addressHigh, memory_order_relaxed);
    atomic_store_explicit(&BufferMCAddressLow, addressLow, memory_order_relaxed);
    atomic_store_explicit(&BufferPrepared, true, memory_order_relaxed);
    atomic_store_explicit(&BufferAllocated, true, memory_order_relaxed);
    atomic_store_explicit(&AllocationEpoch, initialiseEpoch, memory_order_release);
    if (ActiveTransactionLock != nullptr) { IOLockUnlock(ActiveTransactionLock); }
    setStage(Vega20ActivePowerStage::WaitingForService);
    return result;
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
    if (!atomic_load_explicit(&EarlyIdentityMatch, memory_order_acquire)) { return; }

    const auto initialise = patcher.solveSymbol(index, SmuInitialiseSymbol, address, size, false);
    const auto allocator = patcher.solveSymbol(index, AllocateFBMemorySymbol, address, size, false);
    if (initialise == 0 || allocator == 0) {
        patcher.clearError();
        failClosed(Vega20ActivePowerError::TargetSymbolRejected);
        return;
    }
    if (!hasExactTargetPatterns(initialise, allocator, address, size)) {
        failClosed(Vega20ActivePowerError::TargetPatternRejected);
        return;
    }

    AllocateFBMemory = reinterpret_cast<ApplePECIAllocateFBMemory>(allocator);
    atomic_store_explicit(&AllocatorResolved, true, memory_order_relaxed);
    atomic_store_explicit(&TargetPatternMatch, true, memory_order_release);

    KernelPatcher::RouteRequest request{
        SmuInitialiseSymbol, wrapSmuVega20Initialise, OriginalSmuVega20Initialise
    };
    if (!patcher.routeMultiple(index, &request, 1, address, size)) {
        patcher.clearError();
        failClosed(Vega20ActivePowerError::TargetRouteFailed);
        return;
    }

    atomic_store_explicit(&HookRouted, true, memory_order_release);
    setStage(Vega20ActivePowerStage::WaitingForAppleInitialise);
}

bool sameSurveyWindow(const Vega20SMUSurveyView& left, const Vega20SMUSurveyView& right)
{
    return left.totalCalls == right.totalCalls && left.count10 == right.count10
           && left.count11 == right.count11 && left.count14 == right.count14;
}

struct SurveyCheckContext
{
    Vega20SMUSurveyView expected{};
};

bool surveyStillQuiet(void* opaque)
{
    auto* context = static_cast<SurveyCheckContext*>(opaque);
    if (context == nullptr) { return false; }
    Vega20SMUSurveyView current;
    Vega20SMUSurvey::getDiagnostics(&current);
    return sameSurveyWindow(context->expected, current);
}

bool surveyIntervalIsQuiet(const Vega20SMUSurveyView& survey, UInt64 nowNs)
{
    return survey.lastCallTimestampNs == 0
           || getTimeSinceNs(survey.lastCallTimestampNs, nowNs) >= QuietIntervalNs;
}

UInt64 makePowerSnapshot(UInt32 watts)
{
    UInt64 timestampMs = getCurrentTimeNs() / NanosecondsPerMillisecond;
    if (timestampMs == 0) { timestampMs = 1; }
    return (timestampMs << 16) | static_cast<UInt64>(watts);
}

bool decodePowerSnapshot(UInt64 snapshot, UInt64 nowNs, UInt32* watts, UInt64* ageMs)
{
    if (snapshot == 0 || watts == nullptr || ageMs == nullptr) { return false; }
    const UInt64 timestampMs = snapshot >> 16;
    const UInt64 nowMs = nowNs / NanosecondsPerMillisecond;
    *watts = static_cast<UInt32>(snapshot & 0xFFFFU);
    *ageMs = nowMs > timestampMs ? nowMs - timestampMs : 0;
    return *ageMs < Vega20ActivePowerOneShot::StaleIntervalMs;
}

void evaluateReadiness()
{
    if (!atomic_load_explicit(&GateEnabled, memory_order_acquire)
        || static_cast<Vega20ActivePowerError>(
               atomic_load_explicit(&TerminalError, memory_order_acquire))
               != Vega20ActivePowerError::None)
    {
        atomic_store_explicit(&PeriodicEnabled, false, memory_order_release);
        return;
    }

    Vega20SMUSurveyView survey;
    Vega20SMUSurvey::getDiagnostics(&survey);
    const bool ready = atomic_load_explicit(&SurveyGateEnabled, memory_order_acquire)
                       && survey.gateEnabled && survey.hookRouted
                       && atomic_load_explicit(&EarlyIdentityMatch, memory_order_acquire)
                       && atomic_load_explicit(&TargetPatternMatch, memory_order_acquire)
                       && atomic_load_explicit(&HookRouted, memory_order_acquire)
                       && atomic_load_explicit(&BufferAllocated, memory_order_acquire)
                       && atomic_load_explicit(&CardZeroEligible, memory_order_acquire)
                       && atomic_load_explicit(&PhysicalIdentityValidated,
                                               memory_order_acquire)
                       && atomic_load_explicit(&PeriodicPathReady, memory_order_acquire)
                       && !atomic_load_explicit(&LifecycleSuspended, memory_order_acquire)
                       && !atomic_load_explicit(&WakeRevalidationPending,
                                                memory_order_acquire)
                       && ActiveTransactionLock != nullptr;
    atomic_store_explicit(&PeriodicEnabled, ready, memory_order_release);
    if (ready) {
        setStage(atomic_load_explicit(&RefreshSuccesses, memory_order_acquire) == 0
                     ? Vega20ActivePowerStage::PeriodicReady
                     : Vega20ActivePowerStage::Running);
    }
}
}

void Vega20ActivePowerOneShot::initialiseRouting()
{
    // Darwin 27 uses the same 25G342 HWLibs donor on the verified 26B131
    // image. Version selection alone never authorizes routing: the loaded
    // allocator and SMU callsites must pass hasExactTargetPatterns first.
    // Later Darwin-27 builds with a changed Apple ABI fail closed.
    const auto kernel = getKernelVersion();
    const bool eligibleKernel = kernel == KernelVersion::Tahoe
                                || static_cast<int>(kernel) == 27;
    const bool enabled = eligibleKernel && checkKernelArgument(BootArgument);
    const bool survey = checkKernelArgument(SurveyBootArgument);
    const bool passiveConflict = checkKernelArgument(PassiveBootArgument);
    atomic_store_explicit(&GateEnabled, enabled, memory_order_release);
    atomic_store_explicit(&SurveyGateEnabled, survey, memory_order_release);
    atomic_store_explicit(&PassivePowerConflict, passiveConflict, memory_order_release);
    if (!enabled) { return; }

    setStage(Vega20ActivePowerStage::WaitingForEarlyIdentity);
    if (!survey) {
        failClosed(Vega20ActivePowerError::SurveyGateMissing);
        return;
    }
    if (passiveConflict) {
        failClosed(Vega20ActivePowerError::PassivePowerConflict);
        return;
    }
#if !defined(__x86_64__)
    failClosed(Vega20ActivePowerError::UnsupportedArchitecture);
    return;
#else
    ActiveTransactionLock = IOLockAlloc();
    if (ActiveTransactionLock == nullptr) {
        failClosed(Vega20ActivePowerError::TransactionLockAllocationFailed);
        return;
    }

    auto error = lilu.onPatcherLoad(patcherLoaded, nullptr);
    if (error == LiluAPI::Error::NoError) {
        error = lilu.onKextLoad(&TargetKext, 1, targetKextLoaded, nullptr);
    }
    if (error != LiluAPI::Error::NoError) {
        atomic_store_explicit(&LiluRegistrationError, static_cast<UInt32>(error),
                              memory_order_release);
        failClosed(Vega20ActivePowerError::LiluRegistrationFailed);
    }
#endif
}

bool Vega20ActivePowerOneShot::diagnosticsRequested()
{
    return atomic_load_explicit(&GateEnabled, memory_order_acquire);
}

bool Vega20ActivePowerOneShot::shouldRegisterPowerKey()
{
    return atomic_load_explicit(&GateEnabled, memory_order_acquire)
           && !atomic_load_explicit(&PassivePowerConflict, memory_order_acquire)
           && atomic_load_explicit(&CardZeroEligible, memory_order_acquire)
           && static_cast<Vega20ActivePowerError>(
                  atomic_load_explicit(&TerminalError, memory_order_acquire))
                  == Vega20ActivePowerError::None;
}

void Vega20ActivePowerOneShot::setCardEligibility(bool cardZeroReady, UInt16 vendorID,
                                                   UInt16 deviceID, UInt64 registryEntryID,
                                                   bool exactVega20)
{
    atomic_store_explicit(&LateVendorID, vendorID, memory_order_relaxed);
    atomic_store_explicit(&LateDeviceID, deviceID, memory_order_relaxed);
    atomic_store_explicit(&LateRegistryEntryID, registryEntryID, memory_order_release);
    if (!diagnosticsRequested()) { return; }

    const bool cardEligible = cardZeroReady && exactVega20 && vendorID == AMDVendorID
                              && registryEntryID != 0;
    atomic_store_explicit(&CardZeroEligible, cardEligible, memory_order_release);
    if (!cardEligible) {
        failClosed(Vega20ActivePowerError::CardZeroRejected);
        return;
    }
    atomic_store_explicit(&LateIdentityReady, true, memory_order_release);
    validatePhysicalIdentityIfReady();
    evaluateReadiness();
}

void Vega20ActivePowerOneShot::setPeriodicPathReady(bool ready)
{
    atomic_store_explicit(&PeriodicPathReady, ready, memory_order_release);
    if (!ready) {
        failClosed(Vega20ActivePowerError::PeriodicTimerUnavailable);
        return;
    }
    evaluateReadiness();
}

void Vega20ActivePowerOneShot::clearPeriodicPathReady()
{
    atomic_store_explicit(&PeriodicPathReady, false, memory_order_release);
    atomic_store_explicit(&PeriodicEnabled, false, memory_order_release);
}

void Vega20ActivePowerOneShot::suspendForSystemSleep(UInt64 generation)
{
    if (!diagnosticsRequested()) { return; }

    if (atomic_load_explicit(&TerminalDisabled, memory_order_acquire)) {
        atomic_store_explicit(&PowerSnapshot, 0, memory_order_release);
        return;
    }

    atomic_store_explicit(&PeriodicEnabled, false, memory_order_release);
    atomic_store_explicit(&LifecycleSuspended, true, memory_order_release);
    atomic_store_explicit(&WakeRevalidationPending, false, memory_order_release);

    if (ActiveTransactionLock != nullptr) { IOLockLock(ActiveTransactionLock); }
    atomic_store_explicit(&PowerSnapshot, 0, memory_order_release);
    atomic_store_explicit(&WakeResourceValidated, false, memory_order_relaxed);
    atomic_store_explicit(&AllocationReusedAfterWake, false, memory_order_relaxed);
    atomic_store_explicit(&AllocationReacquiredAfterWake, false, memory_order_relaxed);
    atomic_store_explicit(&LifecycleGeneration, generation, memory_order_relaxed);
    atomic_store_explicit(&SuspendAllocationEpoch,
                          atomic_load_explicit(&AllocationEpoch, memory_order_acquire),
                          memory_order_release);
    atomic_fetch_add_explicit(&LifecycleSuspendCount, 1, memory_order_relaxed);
    setStage(Vega20ActivePowerStage::Suspended);
    if (ActiveTransactionLock != nullptr) { IOLockUnlock(ActiveTransactionLock); }
}

void Vega20ActivePowerOneShot::markNeedsWakeRevalidation(UInt64 generation)
{
    if (!diagnosticsRequested()) { return; }
    if (atomic_load_explicit(&TerminalDisabled, memory_order_acquire)) { return; }
    atomic_store_explicit(&LifecycleGeneration, generation, memory_order_relaxed);
    atomic_store_explicit(&PeriodicEnabled, false, memory_order_release);
    atomic_store_explicit(&LifecycleSuspended, false, memory_order_relaxed);
    atomic_store_explicit(&WakeRevalidationPending, true, memory_order_release);
    atomic_fetch_add_explicit(&LifecycleWakeCount, 1, memory_order_relaxed);
    setStage(Vega20ActivePowerStage::NeedsRevalidation);
}

bool Vega20ActivePowerOneShot::tryResumeAfterWake(SMCRSCard* card)
{
    if (!diagnosticsRequested()
        || !atomic_load_explicit(&WakeRevalidationPending, memory_order_acquire))
    {
        return true;
    }
    if (card == nullptr
        || ActiveTransactionLock == nullptr
        || card->getVega20FrequencyLifecycleState()
               != Vega20FrequencyLifecycleState::Running
        || atomic_load_explicit(&TerminalDisabled, memory_order_acquire))
    {
        return false;
    }

    IOLockLock(ActiveTransactionLock);
    if (!atomic_load_explicit(&WakeRevalidationPending, memory_order_acquire)) {
        IOLockUnlock(ActiveTransactionLock);
        return true;
    }

    const UInt64 generation = atomic_load_explicit(&LifecycleGeneration,
                                                    memory_order_acquire);
    const UInt64 allocationEpoch = atomic_load_explicit(&AllocationEpoch,
                                                        memory_order_acquire);
    const UInt64 suspendedEpoch = atomic_load_explicit(&SuspendAllocationEpoch,
                                                       memory_order_acquire);
    const bool freshAllocation = allocationEpoch > suspendedEpoch;

    Vega20SMUSurveyView survey;
    Vega20SMUSurvey::getDiagnostics(&survey);
    // Numeric pointer/address persistence alone is not authorization. Reuse is
    // accepted only when the passive Apple sender proves that a new-generation
    // 0x10/0x11/Table-6 0x14 sequence re-establishes the same Apple descriptor
    // MC address. Together with the unchanged initializer/allocation epoch,
    // this is the runtime proof that the retained reserved-VRAM provider epoch
    // and its CPU mapping remain live.
    const bool stableAppleReservedVRAMEpoch =
        allocationEpoch != 0 && allocationEpoch == suspendedEpoch
        && survey.transitionGeneration == generation
        && survey.transitionTable6Observed
        && survey.transitionTable6AddressStable;
    const bool resourceValidated = freshAllocation || stableAppleReservedVRAMEpoch;
    const bool addressValid = atomic_load_explicit(&BufferCPUAddress,
                                                   memory_order_acquire) != 0
                              && (atomic_load_explicit(&BufferMCAddressHigh,
                                                       memory_order_acquire) != 0
                                  || atomic_load_explicit(&BufferMCAddressLow,
                                                          memory_order_acquire) != 0);
    if (!resourceValidated || !addressValid) {
        IOLockUnlock(ActiveTransactionLock);
        return false;
    }

    atomic_store_explicit(&WakeResourceValidated, true, memory_order_relaxed);
    atomic_store_explicit(&AllocationReacquiredAfterWake, freshAllocation,
                          memory_order_relaxed);
    atomic_store_explicit(&AllocationReusedAfterWake,
                          stableAppleReservedVRAMEpoch, memory_order_relaxed);
    atomic_store_explicit(&WakeRevalidationPending, false, memory_order_release);
    atomic_fetch_add_explicit(&LifecycleRearmCount, 1, memory_order_relaxed);
    setStage(Vega20ActivePowerStage::PeriodicReady);
    IOLockUnlock(ActiveTransactionLock);

    evaluateReadiness();
    return atomic_load_explicit(&PeriodicEnabled, memory_order_acquire);
}

IOReturn Vega20ActivePowerOneShot::refresh(SMCRSCard* card)
{
    evaluateReadiness();
    if (card == nullptr
        || !atomic_load_explicit(&PeriodicEnabled, memory_order_acquire)
        || atomic_load_explicit(&TerminalDisabled, memory_order_acquire))
    {
        if (atomic_load_explicit(&LifecycleSuspended, memory_order_acquire)
            || atomic_load_explicit(&WakeRevalidationPending, memory_order_acquire))
        {
            atomic_fetch_add_explicit(&LifecycleBlockedRefreshes, 1,
                                      memory_order_relaxed);
        }
        return kIOReturnNotReady;
    }

    atomic_fetch_add_explicit(&RefreshAttempts, 1, memory_order_relaxed);
    Vega20SMUSurveyView surveyBeforeLock;
    Vega20SMUSurvey::getDiagnostics(&surveyBeforeLock);
    if (!surveyBeforeLock.gateEnabled || !surveyBeforeLock.hookRouted) {
        failClosed(Vega20ActivePowerError::SurveyHookUnavailable);
        return kIOReturnNotReady;
    }

    // The survey timestamp is written at entry to Apple's sender. A recent
    // call skips this tick immediately; the workloop never sleeps to create a
    // quiet window. Observation reduces risk but is not Apple-driver locking.
    if (!surveyIntervalIsQuiet(surveyBeforeLock, getCurrentTimeNs())) {
        atomic_fetch_add_explicit(&RefreshSkippedBusy, 1, memory_order_relaxed);
        return kIOReturnBusy;
    }

    IOLockLock(ActiveTransactionLock);
    if (atomic_load_explicit(&LifecycleSuspended, memory_order_acquire)
        || atomic_load_explicit(&WakeRevalidationPending, memory_order_acquire))
    {
        IOLockUnlock(ActiveTransactionLock);
        atomic_fetch_add_explicit(&LifecycleBlockedRefreshes, 1,
                                  memory_order_relaxed);
        return kIOReturnNotReady;
    }
    Vega20SMUSurveyView surveyBeforeTransaction;
    Vega20SMUSurvey::getDiagnostics(&surveyBeforeTransaction);
    if (!sameSurveyWindow(surveyBeforeLock, surveyBeforeTransaction)
        || !surveyIntervalIsQuiet(surveyBeforeTransaction, getCurrentTimeNs()))
    {
        IOLockUnlock(ActiveTransactionLock);
        atomic_fetch_add_explicit(&RefreshSkippedBusy, 1, memory_order_relaxed);
        return kIOReturnBusy;
    }

    const uintptr_t cpuAddress = atomic_load_explicit(&BufferCPUAddress, memory_order_acquire);
    const UInt32 addressHigh = atomic_load_explicit(&BufferMCAddressHigh, memory_order_acquire);
    const UInt32 addressLow = atomic_load_explicit(&BufferMCAddressLow, memory_order_acquire);
    if (cpuAddress == 0 || (addressHigh == 0 && addressLow == 0)) {
        IOLockUnlock(ActiveTransactionLock);
        failClosed(Vega20ActivePowerError::BufferUnavailable);
        return kIOReturnNotReady;
    }

    auto* destination = reinterpret_cast<volatile UInt8*>(cpuAddress);
    for (UInt32 i = 0; i < MetricsSize; i++) { destination[i] = Sentinel; }
    OSSynchronizeIO();
    setStage(Vega20ActivePowerStage::Refreshing);

    SurveyCheckContext surveyContext{surveyBeforeTransaction};
    Vega20ActivePowerTransactionResult transactionResult;
    const auto transactionStatus = card->vega20ActivePowerOneShotTransaction(
        addressHigh, addressLow, surveyStillQuiet, &surveyContext, &transactionResult);
    if (transactionResult.response10 != UnsetResponse) {
        atomic_store_explicit(&LastResponse10, transactionResult.response10,
                              memory_order_relaxed);
    }
    if (transactionResult.response11 != UnsetResponse) {
        atomic_store_explicit(&LastResponse11, transactionResult.response11,
                              memory_order_relaxed);
    }
    if (transactionResult.response14 != UnsetResponse) {
        atomic_store_explicit(&LastResponse14, transactionResult.response14,
                              memory_order_release);
    }
    switch (transactionStatus) {
        case Vega20ActivePowerTransactionStatus::Success: break;
        case Vega20ActivePowerTransactionStatus::LifecycleUnavailable:
        case Vega20ActivePowerTransactionStatus::PreflightNotReady:
            IOLockUnlock(ActiveTransactionLock);
            atomic_fetch_add_explicit(&LifecycleBlockedRefreshes, 1,
                                      memory_order_relaxed);
            setStage(Vega20ActivePowerStage::Running);
            return kIOReturnNotReady;
        case Vega20ActivePowerTransactionStatus::AppleTraffic:
            if (transactionResult.response10 == UnsetResponse) {
                IOLockUnlock(ActiveTransactionLock);
                atomic_fetch_add_explicit(&RefreshSkippedBusy, 1, memory_order_relaxed);
                setStage(atomic_load_explicit(&RefreshSuccesses, memory_order_acquire) == 0
                             ? Vega20ActivePowerStage::PeriodicReady
                             : Vega20ActivePowerStage::Running);
                return kIOReturnBusy;
            }
            IOLockUnlock(ActiveTransactionLock);
            atomic_fetch_add_explicit(&TransactionCollisions, 1, memory_order_relaxed);
            failClosed(Vega20ActivePowerError::AppleTrafficObserved);
            return kIOReturnBusy;
        case Vega20ActivePowerTransactionStatus::HighFailed:
            IOLockUnlock(ActiveTransactionLock);
            failClosed(Vega20ActivePowerError::DriverDramAddrHighFailed);
            return kIOReturnIOError;
        case Vega20ActivePowerTransactionStatus::LowFailed:
            IOLockUnlock(ActiveTransactionLock);
            failClosed(Vega20ActivePowerError::DriverDramAddrLowFailed);
            return kIOReturnIOError;
        case Vega20ActivePowerTransactionStatus::TransferFailed:
            IOLockUnlock(ActiveTransactionLock);
            failClosed(Vega20ActivePowerError::TransferTableFailed);
            return kIOReturnIOError;
        case Vega20ActivePowerTransactionStatus::Invalid:
        case Vega20ActivePowerTransactionStatus::MappingFailed:
            IOLockUnlock(ActiveTransactionLock);
            failClosed(Vega20ActivePowerError::BufferUnavailable);
            return kIOReturnNotReady;
    }

    OSSynchronizeIO();
    bool changed = false;
    for (UInt32 i = 0; i < MetricsSize; i++) {
        const UInt8 value = destination[i];
        OwnedMetricsCopy[i] = value;
        changed |= value != Sentinel;
    }
    if (!changed) {
        IOLockUnlock(ActiveTransactionLock);
        failClosed(Vega20ActivePowerError::MetricsUnchanged);
        return kIOReturnIOError;
    }

    const UInt32 watts = static_cast<UInt32>(OwnedMetricsCopy[CurrSocketPowerOffset])
                         | (static_cast<UInt32>(OwnedMetricsCopy[CurrSocketPowerOffset + 1]) << 8);
    atomic_store_explicit(&LastPowerWatts, watts, memory_order_relaxed);
    if (watts > MaximumEncodableWatts) {
        IOLockUnlock(ActiveTransactionLock);
        failClosed(Vega20ActivePowerError::PowerImplausible);
        return kIOReturnOverrun;
    }

    atomic_store_explicit(&PowerSnapshot, makePowerSnapshot(watts), memory_order_release);
    atomic_fetch_add_explicit(&RefreshSuccesses, 1, memory_order_relaxed);
    setStage(Vega20ActivePowerStage::Running);
    IOLockUnlock(ActiveTransactionLock);
    return kIOReturnSuccess;
}

IOReturn Vega20ActivePowerOneShot::readPower(UInt32* watts)
{
    if (watts == nullptr) { return kIOReturnBadArgument; }
    if (atomic_load_explicit(&TerminalDisabled, memory_order_acquire)) {
        return kIOReturnNotReady;
    }

    UInt64 ageMs = 0;
    if (!decodePowerSnapshot(atomic_load_explicit(&PowerSnapshot, memory_order_acquire),
                             getCurrentTimeNs(), watts, &ageMs))
    {
        return kIOReturnNotReady;
    }
    return kIOReturnSuccess;
}

void Vega20ActivePowerOneShot::getDiagnostics(Vega20ActivePowerView* view)
{
    if (view == nullptr) { return; }
    *view = {};
    evaluateReadiness();
    view->gateEnabled = atomic_load_explicit(&GateEnabled, memory_order_acquire);
    view->surveyGateEnabled = atomic_load_explicit(&SurveyGateEnabled, memory_order_acquire);
    view->passivePowerConflict = atomic_load_explicit(&PassivePowerConflict, memory_order_acquire);
    view->targetSeen = atomic_load_explicit(&TargetSeen, memory_order_acquire);
    view->targetPatternMatch = atomic_load_explicit(&TargetPatternMatch, memory_order_acquire);
    view->allocatorHookRouted = atomic_load_explicit(&HookRouted, memory_order_acquire);
    view->allocatorResolved = atomic_load_explicit(&AllocatorResolved, memory_order_acquire);
    view->allocatorCalled = atomic_load_explicit(&AllocatorCalled, memory_order_acquire);
    view->allocatorCallCount = atomic_load_explicit(&AllocatorCallCount, memory_order_acquire);
    view->bufferAllocated = atomic_load_explicit(&BufferAllocated, memory_order_acquire);
    view->bufferPrepared = atomic_load_explicit(&BufferPrepared, memory_order_acquire);
    view->cpuPointerValid = atomic_load_explicit(&BufferCPUAddress, memory_order_acquire) != 0;
    view->hardwareAddressValid =
        atomic_load_explicit(&BufferMCAddressHigh, memory_order_acquire) != 0
        || atomic_load_explicit(&BufferMCAddressLow, memory_order_acquire) != 0;
    view->cardZeroEligible = atomic_load_explicit(&CardZeroEligible, memory_order_acquire);
    view->periodicEnabled = atomic_load_explicit(&PeriodicEnabled, memory_order_acquire);
    view->terminalDisabled = atomic_load_explicit(&TerminalDisabled, memory_order_acquire);
    view->lifecycleSuspended = atomic_load_explicit(&LifecycleSuspended,
                                                    memory_order_acquire);
    view->wakeRevalidationPending = atomic_load_explicit(
        &WakeRevalidationPending, memory_order_acquire);
    view->wakeResourceValidated = atomic_load_explicit(
        &WakeResourceValidated, memory_order_acquire);
    view->allocationReusedAfterWake = atomic_load_explicit(
        &AllocationReusedAfterWake, memory_order_acquire);
    view->allocationReacquiredAfterWake = atomic_load_explicit(
        &AllocationReacquiredAfterWake, memory_order_acquire);
    view->earlyVega20Match = atomic_load_explicit(&EarlyIdentityMatch, memory_order_acquire);
    view->earlyIdentityAmbiguous =
        atomic_load_explicit(&EarlyIdentityAmbiguous, memory_order_acquire);
    view->earlyVendorID = atomic_load_explicit(&EarlyVendorID, memory_order_acquire);
    view->earlyDeviceID = atomic_load_explicit(&EarlyDeviceID, memory_order_acquire);
    view->earlyRegistryEntryID = atomic_load_explicit(&EarlyRegistryEntryID, memory_order_acquire);
    view->lateVendorID = atomic_load_explicit(&LateVendorID, memory_order_acquire);
    view->lateDeviceID = atomic_load_explicit(&LateDeviceID, memory_order_acquire);
    view->lateRegistryEntryID = atomic_load_explicit(&LateRegistryEntryID, memory_order_acquire);
    view->liluRegistrationError = atomic_load_explicit(&LiluRegistrationError, memory_order_acquire);
    view->refreshIntervalMs = RefreshIntervalMs;
    view->refreshAttempts = atomic_load_explicit(&RefreshAttempts, memory_order_acquire);
    view->refreshSuccesses = atomic_load_explicit(&RefreshSuccesses, memory_order_acquire);
    view->refreshSkippedBusy = atomic_load_explicit(&RefreshSkippedBusy, memory_order_acquire);
    view->transactionCollisions =
        atomic_load_explicit(&TransactionCollisions, memory_order_acquire);
    view->lifecycleGeneration = atomic_load_explicit(&LifecycleGeneration,
                                                     memory_order_acquire);
    view->lifecycleSuspendCount = atomic_load_explicit(&LifecycleSuspendCount,
                                                       memory_order_acquire);
    view->lifecycleWakeCount = atomic_load_explicit(&LifecycleWakeCount,
                                                    memory_order_acquire);
    view->lifecycleRearmCount = atomic_load_explicit(&LifecycleRearmCount,
                                                     memory_order_acquire);
    view->lifecycleBlockedRefreshes = atomic_load_explicit(
        &LifecycleBlockedRefreshes, memory_order_acquire);
    view->successfulAppleInitialiseCount = atomic_load_explicit(
        &SuccessfulAppleInitialiseCount, memory_order_acquire);
    view->allocationEpoch = atomic_load_explicit(&AllocationEpoch,
                                                 memory_order_acquire);
    view->lastHighResponse = atomic_load_explicit(&LastResponse10, memory_order_acquire);
    view->lastLowResponse = atomic_load_explicit(&LastResponse11, memory_order_acquire);
    view->lastTransfer14Response = atomic_load_explicit(&LastResponse14, memory_order_acquire);
    view->currSocketPowerRaw = atomic_load_explicit(&LastPowerWatts, memory_order_acquire);
    view->powerWatts = view->currSocketPowerRaw;
    UInt32 snapshotWatts = 0;
    view->powerValid = !view->terminalDisabled
                       && decodePowerSnapshot(
                           atomic_load_explicit(&PowerSnapshot, memory_order_acquire),
                           getCurrentTimeNs(), &snapshotWatts, &view->lastSuccessAgeMs);
    view->terminalStage = static_cast<Vega20ActivePowerStage>(
        atomic_load_explicit(&TerminalStage, memory_order_acquire));
    view->terminalError = static_cast<Vega20ActivePowerError>(
        atomic_load_explicit(&TerminalError, memory_order_acquire));
}

const char* Vega20ActivePowerOneShot::stageName(Vega20ActivePowerStage stage)
{
    switch (stage) {
        case Vega20ActivePowerStage::Disabled: return "DISABLED";
        case Vega20ActivePowerStage::WaitingForEarlyIdentity: return "WAITING_FOR_EARLY_IDENTITY";
        case Vega20ActivePowerStage::WaitingForTarget: return "WAITING_FOR_TARGET";
        case Vega20ActivePowerStage::WaitingForAppleInitialise: return "WAITING_FOR_APPLE_INITIALISE";
        case Vega20ActivePowerStage::WaitingForAllocation: return "WAITING_FOR_ALLOCATION";
        case Vega20ActivePowerStage::WaitingForService: return "WAITING_FOR_SERVICE";
        case Vega20ActivePowerStage::PeriodicReady: return "PERIODIC_READY";
        case Vega20ActivePowerStage::Refreshing: return "REFRESHING";
        case Vega20ActivePowerStage::Running: return "RUNNING";
        case Vega20ActivePowerStage::Suspended: return "SUSPENDED";
        case Vega20ActivePowerStage::NeedsRevalidation: return "NEEDS_REVALIDATION";
        case Vega20ActivePowerStage::FailedDisabled: return "FAILED_DISABLED";
    }
    return "INVALID";
}

const char* Vega20ActivePowerOneShot::errorName(Vega20ActivePowerError error)
{
    switch (error) {
        case Vega20ActivePowerError::None: return "NONE";
        case Vega20ActivePowerError::SurveyGateMissing: return "SURVEY_GATE_MISSING";
        case Vega20ActivePowerError::PassivePowerConflict: return "PASSIVE_POWER_CONFLICT";
        case Vega20ActivePowerError::UnsupportedArchitecture: return "UNSUPPORTED_ARCHITECTURE";
        case Vega20ActivePowerError::TransactionLockAllocationFailed: return "TRANSACTION_LOCK_ALLOCATION_FAILED";
        case Vega20ActivePowerError::LiluRegistrationFailed: return "LILU_REGISTRATION_FAILED";
        case Vega20ActivePowerError::EarlyDeviceInfoUnavailable: return "EARLY_DEVICE_INFO_UNAVAILABLE";
        case Vega20ActivePowerError::EarlyRadeonMissing: return "EARLY_RADEON_MISSING";
        case Vega20ActivePowerError::EarlyIdentityAmbiguous: return "EARLY_IDENTITY_AMBIGUOUS";
        case Vega20ActivePowerError::TargetSymbolRejected: return "TARGET_SYMBOL_REJECTED";
        case Vega20ActivePowerError::TargetPatternRejected: return "TARGET_PATTERN_REJECTED";
        case Vega20ActivePowerError::TargetRouteFailed: return "TARGET_ROUTE_FAILED";
        case Vega20ActivePowerError::AppleInitialiseFailed: return "APPLE_INITIALISE_FAILED";
        case Vega20ActivePowerError::ApplePECIContextInvalid: return "APPLE_PECI_CONTEXT_INVALID";
        case Vega20ActivePowerError::AppleAllocationFailed: return "APPLE_ALLOCATION_FAILED";
        case Vega20ActivePowerError::AppleAllocationAddressInvalid: return "APPLE_ALLOCATION_ADDRESS_INVALID";
        case Vega20ActivePowerError::CardZeroRejected: return "CARD_ZERO_REJECTED";
        case Vega20ActivePowerError::PhysicalIdentityMismatch: return "PHYSICAL_IDENTITY_MISMATCH";
        case Vega20ActivePowerError::PeriodicTimerUnavailable: return "PERIODIC_TIMER_UNAVAILABLE";
        case Vega20ActivePowerError::SurveyHookUnavailable: return "SURVEY_HOOK_UNAVAILABLE";
        case Vega20ActivePowerError::AppleTrafficObserved: return "APPLE_TRAFFIC_OBSERVED";
        case Vega20ActivePowerError::BufferUnavailable: return "BUFFER_UNAVAILABLE";
        case Vega20ActivePowerError::DriverDramAddrHighFailed: return "DRIVER_DRAM_ADDR_HIGH_FAILED";
        case Vega20ActivePowerError::DriverDramAddrLowFailed: return "DRIVER_DRAM_ADDR_LOW_FAILED";
        case Vega20ActivePowerError::TransferTableFailed: return "TRANSFER_TABLE_FAILED";
        case Vega20ActivePowerError::MetricsUnchanged: return "METRICS_UNCHANGED";
        case Vega20ActivePowerError::PowerImplausible: return "POWER_IMPLAUSIBLE";
    }
    return "INVALID";
}
