// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#include "KeyImplementations.hpp"

SMC_RESULT RGPUTempValue::readAccess()
{
    auto value                             = this->provider->getTemperature(this->index);
    *reinterpret_cast<UInt16*>(this->data) = VirtualSMCAPI::encodeIntSp(this->type, value);
    return SmcSuccess;
}

SMC_RESULT RGPUPowerValue::readAccess()
{
    auto value                       = this->provider->getPower(this->index);
    *reinterpret_cast<UInt16*>(data) = VirtualSMCAPI::encodeSp(this->type, static_cast<double>(value));
    return SmcSuccess;
}

SMC_RESULT RGPUActivePowerOneShotValue::readAccess()
{
    UInt32 watts = 0;
    if (this->provider->getActivePowerOneShot(this->index, &watts) != kIOReturnSuccess) {
        return SmcNotReadable;
    }

    *reinterpret_cast<UInt16*>(this->data) =
        VirtualSMCAPI::encodeSp(this->type, static_cast<double>(watts));
    return SmcSuccess;
}

SMC_RESULT RGPUFrequencyValue::readAccess()
{
    UInt32 value = 0;
    if (this->provider->getFrequency(this->index, this->frequency, &value) != kIOReturnSuccess) {
        return SmcNotReadable;
    }

    *reinterpret_cast<UInt32*>(this->data) = OSSwapHostToBigInt32(value);
    return SmcSuccess;
}

SMC_RESULT RGPUFanRPMValue::readAccess()
{
    UInt32 value = 0;
    if (this->provider->getFanRPM(this->index, &value) != kIOReturnSuccess) {
        return SmcNotReadable;
    }

    *reinterpret_cast<UInt16*>(this->data) =
        VirtualSMCAPI::encodeIntFp(SmcKeyTypeFpe2, static_cast<UInt16>(value));
    return SmcSuccess;
}
