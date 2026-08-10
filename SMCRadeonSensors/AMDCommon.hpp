// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#pragma once
#include <Headers/kern_util.hpp>

constexpr UInt32 mmPCIE_INDEX  = 0xC;
constexpr UInt32 mmPCIE_DATA   = 0xD;
constexpr UInt32 mmPCIE_INDEX2 = 0xE;
constexpr UInt32 mmPCIE_DATA2  = 0xF;

constexpr UInt32 mmSMC_IND_INDEX_0  = 0x80;
constexpr UInt32 mmSMC_IND_DATA_0   = 0x81;
constexpr UInt32 mmSMC_IND_INDEX_11 = 0x1AC;
constexpr UInt32 mmSMC_IND_DATA_11  = 0x1AD;

constexpr UInt32 ixCG_MULT_THERMAL_STATUS = 0xC0300014;

constexpr UInt32 THM_BASE = 0x16600;

constexpr UInt32 mmTHM_TCON_CUR_TMP = 0;
constexpr UInt32 CUR_TEMP_RANGE_SEL = 0x80000;
#define GET_TCON_CUR_TEMP(v) (((v) & 0xFFE00000) >> 21)

constexpr UInt32 mmCG_MULT_THERMAL_STATUS_THM9  = 0x5A;
constexpr UInt32 mmCG_MULT_THERMAL_STATUS_THM11 = 0x5F;
#define GET_THERMAL_STATUS_CTF_TEMP(v) (((v) & 0x3FE00) >> 9)

constexpr UInt32 AMDGPU_MAX_USEC_TIMEOUT = 100000;

constexpr UInt32 MP_BASE_SMU9        = 0x16000;
constexpr UInt32 mmMP1_SMN_C2PMSG_66 = 0x282;
constexpr UInt32 mmMP1_SMN_C2PMSG_82 = 0x292;
constexpr UInt32 mmMP1_SMN_C2PMSG_90 = 0x29A;

constexpr UInt32 mmSMC_MESSAGE_0_SMU7 = 0x94;
constexpr UInt32 mmSMC_RESP_0_SMU7    = 0x95;
constexpr UInt32 SMC_RESP_0_MASK_SMU7 = 0xFFFF;
constexpr UInt32 mmSMC_MSG_ARG_0_SMU7 = 0xA4;

constexpr UInt32 ixSMU_PM_STATUS_95 = 0x3FF7C;

constexpr UInt32 PPSMC_MSG_PmStatusLogStart_SMU7  = 0x170;
constexpr UInt32 PPSMC_MSG_PmStatusLogSample_SMU7 = 0x171;
constexpr UInt32 PPSMC_MSG_GetCurrPkgPwr_SMU7     = 0x282;

constexpr UInt32 PPSMC_MSG_GetCurrPkgPwr_SMU9 = 0x61;

// Vega20/Radeon VII read-only frequency telemetry constants. These are
// intentionally separate from the existing generic SMU9 path and use the
// authoritative absolute MP1 dword indices for Vega20.
constexpr UInt16 VEGA20_DEVICE_ID_FIRST = 0x66A0;
constexpr UInt16 VEGA20_DEVICE_ID_LAST  = 0x66AF;

constexpr UInt32 mmVEGA20_MP1_SMN_C2PMSG_66 = 0x16282;
constexpr UInt32 mmVEGA20_MP1_SMN_C2PMSG_82 = 0x16292;
constexpr UInt32 mmVEGA20_MP1_SMN_C2PMSG_90 = 0x1629A;

constexpr UInt32 PPSMC_MSG_GetSmuVersion_VEGA20   = 0x02;
constexpr UInt32 PPSMC_MSG_GetDpmClockFreq_VEGA20 = 0x2D;

// Vega20's direct, no-argument, read-only current fan tachometer request.
// A successful response leaves the whole-RPM result in C2PMSG_82.
constexpr UInt32 PPSMC_MSG_GetCurrentRpm_VEGA20 = 0x3C;

// Vega20 active table-transfer messages used only by the independently gated
// one-shot research module. These are not reachable from frequency, fan,
// temperature, or SMC read paths.
constexpr UInt32 PPSMC_MSG_SetDriverDramAddrHigh_VEGA20 = 0x10;
constexpr UInt32 PPSMC_MSG_SetDriverDramAddrLow_VEGA20  = 0x11;
constexpr UInt32 PPSMC_MSG_TransferTableSmu2Dram_VEGA20 = 0x14;
constexpr UInt32 TABLE_SMU_METRICS_VEGA20               = 6;

constexpr UInt32 PPCLK_GFXCLK_VEGA20 = 0;
constexpr UInt32 PPCLK_UCLK_VEGA20   = 5;

constexpr UInt32 PPSMC_ARG_GFXCLK_VEGA20 = PPCLK_GFXCLK_VEGA20 << 16;
constexpr UInt32 PPSMC_ARG_UCLK_VEGA20   = PPCLK_UCLK_VEGA20 << 16;

constexpr UInt32 PPSMC_RESULT_OK_VEGA20                    = 0x01;
constexpr UInt32 PPSMC_RESULT_FAILED_VEGA20                = 0xFF;
constexpr UInt32 PPSMC_RESULT_UNKNOWN_COMMAND_VEGA20       = 0xFE;
constexpr UInt32 PPSMC_RESULT_REJECTED_PREREQUISITE_VEGA20 = 0xFD;
constexpr UInt32 PPSMC_RESULT_REJECTED_BUSY_VEGA20         = 0xFC;

// 100,000 iterations * 1 microsecond delay gives a 100 ms polling-delay
// budget per preflight/completion wait, excluding MMIO and lock overhead.
constexpr UInt32 VEGA20_CLOCK_POLL_DELAY_US      = 1;
constexpr UInt32 VEGA20_CLOCK_TIMEOUT_ITERATIONS = 100000;

// AppleMonitorCenter offers a fastest refresh interval of 0.5 seconds. A
// 500 ms pair lifetime lets CGxC and CGxM share one coherent refresh while
// limiting steady-state access to two UCLK/GFXCLK transaction pairs per second.
constexpr UInt64 VEGA20_CLOCK_CACHE_LIFETIME_NS  = 500000000ULL;
constexpr UInt64 VEGA20_CLOCK_FAILURE_BACKOFF_NS = 1000000000ULL;

// Deliberately broad: zero means unavailable and values above 10 GHz are
// rejected, not clamped or exposed.
constexpr UInt32 VEGA20_CLOCK_MAX_PLAUSIBLE_MHZ = 10000;

// Fan telemetry is intentionally more conservative than the validated
// frequency path for its first hardware validation. A successful sample is
// reused for one second; a failed sample is not exposed and suppresses a new
// attempt for five seconds.
constexpr UInt64 VEGA20_FAN_CACHE_LIFETIME_NS  = 1000000000ULL;
constexpr UInt64 VEGA20_FAN_FAILURE_BACKOFF_NS = 5000000000ULL;

// fpe2 can represent values below 16384 RPM. Keep a small margin below that
// encoding limit and reject, rather than clamp, larger firmware results.
constexpr UInt32 VEGA20_FAN_MAX_PLAUSIBLE_RPM = 16000;
