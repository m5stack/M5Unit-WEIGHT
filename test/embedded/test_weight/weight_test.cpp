/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
/*
  UnitTest for UnitWeight
  A load cell must be connected to the unit (an open input reads noise)
*/
#include <gtest/gtest.h>
#include <M5Unified.h>
#include <M5UnitUnified.hpp>
#include <googletest/test_template.hpp>
#include <googletest/test_helper.hpp>
#include <unit/unit_Weight.hpp>
#include <cmath>
#include <cstdlib>

using namespace m5::unit::googletest;
using namespace m5::unit;
using namespace m5::unit::weight;

class TestWeight : public GPIOComponentTestBase<UnitWeight> {
protected:
    virtual UnitWeight* get_instance() override
    {
        auto ptr = new m5::unit::UnitWeight();
        if (ptr) {
            auto ccfg        = ptr->component_config();
            ccfg.stored_size = 8;
            ptr->component_config(ccfg);
        }
        return ptr;
    }
};

namespace {

// Starts with A64 so that every write really changes the gain (the unit begins with A128)
constexpr Gain gain_table[] = {Gain::A64, Gain::A128};
constexpr int32_t raw_min{-8388608};
constexpr int32_t raw_max{8388607};
// Shown when the reading saturates
constexpr char saturation_hint[]{"saturated: check the load cell connection and the load"};
// Tolerance of the reading right after tare with nothing changed on the load cell (ADC count)
constexpr int32_t tare_tolerance{2000};
// New data comes at 10 SPS (about 100 ms, the internal oscillator varies)
constexpr uint32_t conversion_period_min_ms{85};
constexpr uint32_t conversion_period_tolerance_ms{130};
// The first conversion after a gain change (datasheet TYP 400 ms, measured 526 ms)
constexpr uint32_t settling_min_ms{400};
// The first conversion after power up (measured 435-530 ms); well above the conversion period
constexpr uint32_t power_up_min_ms{300};
// Lower bound of each interval when the interval setting is shorter than the conversion period
constexpr uint32_t no_duplicate_min_interval_ms{50};

// Time (ms) until the next conversion is read
uint32_t measure_elapsed(UnitWeight* const unit, Data& d)
{
    const auto at = m5::utility::millis();
    EXPECT_TRUE(unit->measureSingleshot(d));
    return static_cast<uint32_t>(m5::utility::millis() - at);
}

}  // namespace

TEST_F(TestWeight, CheckConfig)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->stopPeriodicMeasurement());
    EXPECT_FALSE(unit->inPeriodic());

    auto cfg           = unit->config();
    cfg.start_periodic = false;
    cfg.gain           = Gain::A64;
    cfg.interval       = 178;
    unit->config(cfg);

    EXPECT_TRUE(unit->begin());
    EXPECT_FALSE(unit->inPeriodic());
    EXPECT_EQ(unit->gain(), Gain::A64);
    EXPECT_EQ(unit->interval(), 100U);  // Not changed without start_periodic

    cfg.start_periodic = true;
    cfg.gain           = Gain::A128;
    unit->config(cfg);

    EXPECT_TRUE(unit->begin());
    EXPECT_TRUE(unit->inPeriodic());
    EXPECT_EQ(unit->gain(), Gain::A128);
    EXPECT_EQ(unit->interval(), 178U);

    {
        auto r = collect_periodic_measurements(unit.get(), 1, 2000);
        EXPECT_FALSE(r.timed_out);
        EXPECT_FALSE(unit->empty());
    }

    // begin() can be called again while measuring, and drops the samples of the previous begin
    cfg.gain = Gain::A64;
    unit->config(cfg);
    EXPECT_TRUE(unit->begin());
    EXPECT_TRUE(unit->empty());
    EXPECT_TRUE(unit->inPeriodic());
    EXPECT_EQ(unit->gain(), Gain::A64);
}

TEST_F(TestWeight, Gain)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->stopPeriodicMeasurement());

    // Channel B (26 pulses) and out of range values are rejected
    const auto prev = unit->gain();
    EXPECT_FALSE(unit->writeGain(static_cast<Gain>(2)));
    EXPECT_FALSE(unit->writeGain(static_cast<Gain>(0)));
    EXPECT_EQ(unit->gain(), prev);

    // A gain selected on the first conversion after power up (begin) takes effect without extra settling,
    // so read one conversion first
    Data d{};
    EXPECT_TRUE(unit->measureSingleshot(d));

    for (auto&& g : gain_table) {
        EXPECT_TRUE(unit->writeGain(g));
        EXPECT_EQ(unit->gain(), g);

        // The first conversion with the new gain comes after the output has settled
        EXPECT_GE(measure_elapsed(unit.get(), d), settling_min_ms) << static_cast<unsigned>(m5::stl::to_underlying(g));
        EXPECT_GT(d.raw, raw_min) << saturation_hint;
        EXPECT_LT(d.raw, raw_max) << saturation_hint;
    }
}

TEST_F(TestWeight, Singleshot)
{
    SCOPED_TRACE(ustr);

    Data d{};
    EXPECT_TRUE(unit->inPeriodic());
    EXPECT_FALSE(unit->measureSingleshot(d));

    EXPECT_TRUE(unit->stopPeriodicMeasurement());

    unit->setOffset(1234);
    unit->setScale(56.5f);
    uint32_t cnt{8};
    while (cnt--) {
        EXPECT_TRUE(unit->measureSingleshot(d));
        EXPECT_GT(d.raw, raw_min) << saturation_hint;
        EXPECT_LT(d.raw, raw_max) << saturation_hint;
        EXPECT_EQ(d.offset, 1234);
        EXPECT_FLOAT_EQ(d.scale, 56.5f);
        EXPECT_FLOAT_EQ(d.weight(), static_cast<float>(d.raw - 1234) / 56.5f);
    }

    unit->setScale(0.0f);
    EXPECT_TRUE(unit->measureSingleshot(d));
    EXPECT_TRUE(std::isnan(d.weight()));
}

TEST_F(TestWeight, Periodic)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->inPeriodic());
    EXPECT_TRUE(unit->stopPeriodicMeasurement());
    EXPECT_FALSE(unit->inPeriodic());

    for (auto&& g : gain_table) {
        EXPECT_TRUE(unit->writeGain(g));
        EXPECT_TRUE(unit->startPeriodicMeasurement(100));
        EXPECT_TRUE(unit->inPeriodic());

        auto r = collect_periodic_measurements(unit.get(), 8, 2000);
        EXPECT_FALSE(r.timed_out);
        EXPECT_EQ(r.update_count, 8U);
        EXPECT_LE(r.median(), conversion_period_tolerance_ms);

        EXPECT_TRUE(unit->stopPeriodicMeasurement());
        EXPECT_FALSE(unit->inPeriodic());

        EXPECT_TRUE(unit->full());
        EXPECT_EQ(unit->available(), 8U);

        uint32_t cnt{4};
        while (unit->available() && cnt--) {
            EXPECT_GT(unit->oldest().raw, raw_min) << saturation_hint;
            EXPECT_LT(unit->oldest().raw, raw_max) << saturation_hint;
            unit->discard();
        }
        EXPECT_EQ(unit->available(), 4U);
        unit->flush();
        EXPECT_EQ(unit->available(), 0U);
        EXPECT_TRUE(unit->empty());
    }

    // An interval shorter than the conversion period reads each conversion once
    EXPECT_TRUE(unit->startPeriodicMeasurement(20));
    {
        auto r = collect_periodic_measurements(unit.get(), 8, 2000);
        EXPECT_FALSE(r.timed_out);
        EXPECT_EQ(r.update_count, 8U);
        EXPECT_GE(r.median(), conversion_period_min_ms);
        EXPECT_GE(r.min_interval(), no_duplicate_min_interval_ms);  // No conversion is read twice
        EXPECT_LE(r.median(), conversion_period_tolerance_ms);
    }
    EXPECT_TRUE(unit->stopPeriodicMeasurement());
}

TEST_F(TestWeight, Calibration)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->stopPeriodicMeasurement());
    EXPECT_TRUE(unit->writeGain(Gain::A128));

    EXPECT_FALSE(unit->tare(0));
    EXPECT_TRUE(unit->tare(10));

    const float scale = unit->scale();
    EXPECT_FALSE(unit->calibrate(0.0f));
    EXPECT_FALSE(unit->calibrate(-100.0f));
    EXPECT_FALSE(unit->calibrate(100.0f, 0));
    EXPECT_FALSE(unit->calibrate(1e-45f));  // The scale becomes zero or infinite
    EXPECT_FLOAT_EQ(unit->scale(), scale);

    // Also works during periodic measurement
    EXPECT_TRUE(unit->startPeriodicMeasurement());
    EXPECT_TRUE(unit->tare(3));
}

TEST_F(TestWeight, TareWithLoadCell)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->stopPeriodicMeasurement());
    EXPECT_TRUE(unit->writeGain(Gain::A128));
    EXPECT_TRUE(unit->tare(10));

    // Nothing changed on the load cell: the reading stays near the offset
    unit->setScale(1.0f);
    Data d{};
    EXPECT_TRUE(unit->measureSingleshot(d));
    EXPECT_EQ(d.offset, unit->offset());
    EXPECT_LE(std::abs(d.raw - d.offset), tare_tolerance)
        << d.raw << " / " << d.offset << ": keep the load cell unloaded and untouched during the test";
    EXPECT_LE(std::fabs(d.weight()), static_cast<float>(tare_tolerance));
}

TEST_F(TestWeight, Power)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->inPeriodic());
    EXPECT_FALSE(unit->powerDown());
    EXPECT_TRUE(unit->stopPeriodicMeasurement());

    EXPECT_TRUE(unit->writeGain(Gain::A64));
    Data d{};
    // The next conversion comes within 300 ms unless powered down
    EXPECT_TRUE(unit->measureSingleshot(d));

    EXPECT_TRUE(unit->powerDown());
    EXPECT_FALSE(unit->measureSingleshot(d, 300));  // No conversion while powered down

    // Restoring the gain waits for the first conversion after power up
    const auto at = m5::utility::millis();
    EXPECT_TRUE(unit->powerUp());
    EXPECT_GE(static_cast<uint32_t>(m5::utility::millis() - at), power_up_min_ms);
    EXPECT_EQ(unit->gain(), Gain::A64);  // Restored after the reset of power up
    EXPECT_TRUE(unit->measureSingleshot(d));
    EXPECT_GT(d.raw, raw_min) << saturation_hint;
    EXPECT_LT(d.raw, raw_max) << saturation_hint;
}
