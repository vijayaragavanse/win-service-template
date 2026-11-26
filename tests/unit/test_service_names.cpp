#include "core/service_names.h"

#include <gtest/gtest.h>

using namespace winsvc;

TEST(ServiceNames, KnownValues)
{
    EXPECT_EQ(ServiceStateName(SERVICE_RUNNING), L"RUNNING");
    EXPECT_EQ(ServiceStateName(SERVICE_STOP_PENDING), L"STOP_PENDING");
    EXPECT_EQ(ControlName(SERVICE_CONTROL_PRESHUTDOWN), L"PRESHUTDOWN");
    EXPECT_EQ(ControlName(SERVICE_CONTROL_SESSIONCHANGE), L"SESSIONCHANGE");
    EXPECT_EQ(PowerEventName(PBT_APMSUSPEND), L"SUSPEND");
    EXPECT_EQ(PowerEventName(PBT_APMRESUMEAUTOMATIC), L"RESUME_AUTOMATIC");
    EXPECT_EQ(SessionEventName(WTS_SESSION_LOCK), L"SESSION_LOCK");
}

TEST(ServiceNames, UnknownValuesAreVisibleNotDropped)
{
    EXPECT_EQ(ServiceStateName(0), L"UNKNOWN(0x0)");
    EXPECT_EQ(ControlName(0xBEEF), L"UNKNOWN(0xBEEF)");
    EXPECT_EQ(PowerEventName(0x1234), L"UNKNOWN(0x1234)");
    EXPECT_EQ(SessionEventName(999), L"UNKNOWN(0x3E7)");
}

TEST(ServiceNames, AcceptedControls)
{
    EXPECT_EQ(AcceptedControlsText(0), L"(none)");
    EXPECT_EQ(AcceptedControlsText(SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_PRESHUTDOWN), L"STOP PRESHUTDOWN");
    EXPECT_EQ(AcceptedControlsText(SERVICE_ACCEPT_STOP | 0x80000000), L"STOP UNKNOWN(0x80000000)");
}

TEST(ServiceNames, StartTypes)
{
    EXPECT_EQ(StartTypeName(SERVICE_AUTO_START, true), L"Automatic (Delayed Start)");
    EXPECT_EQ(StartTypeName(SERVICE_AUTO_START, false), L"Automatic");
    EXPECT_EQ(StartTypeName(SERVICE_DEMAND_START, false), L"Manual");
    EXPECT_EQ(StartTypeName(42, false), L"UNKNOWN(0x2A)");
}
