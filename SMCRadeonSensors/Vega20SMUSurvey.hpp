// Copyright © 2023-2024 ChefKiss. Licensed under the Thou Shalt Not Profit License version 1.5.
// See LICENSE for details.

#pragma once
#include <IOKit/IOTypes.h>

struct Vega20SMUSurveyView
{
    bool gateEnabled{false};
    bool targetSeen{false};
    bool targetPatternMatch{false};
    bool hookRouted{false};
    UInt32 liluRegistrationError{0};
    UInt32 lastMessageID{0};
    UInt32 lastArgument{0};
    UInt64 lastCallTimestampNs{0};
    UInt64 totalCalls{0};
    UInt64 count10{0};
    UInt64 count11{0};
    UInt64 count14{0};
    UInt64 count2D{0};
    UInt64 count3C{0};
    UInt64 count86{0};
    UInt64 count9D{0};
    UInt64 countA6{0};
    UInt64 otherCount{0};
    UInt32 last10Argument{0};
    UInt32 last11Argument{0};
    UInt32 last14Argument{0};
    UInt64 last10TimestampNs{0};
    UInt64 last11TimestampNs{0};
    UInt64 last14TimestampNs{0};
    UInt64 last10Generation{0};
    UInt64 last11Generation{0};
    UInt64 last14Generation{0};
    UInt64 lastTable6MCAddress{0};
    UInt64 lastTable6Generation{0};
    UInt64 preSleepTable6MCAddress{0};
    UInt64 transitionTable6MCAddress{0};
    UInt64 transitionTable6TimestampNs{0};
    UInt64 transitionGeneration{0};
    bool transitionTable6Observed{false};
    bool transitionTable6AddressStable{false};
};

class Vega20SMUSurvey
{
public:
    static void initialiseRouting();
    static bool diagnosticsRequested();
    static void beginSleepWakeGeneration(UInt64 generation);
    static void getDiagnostics(Vega20SMUSurveyView* view);
};
