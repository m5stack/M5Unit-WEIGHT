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

constexpr Gain gain_table[] = {Gain::A128, Gain::A64};
constexpr int32_t raw_min{-8388608};
constexpr int32_t raw_max{8388607};
// Tolerance of the reading right after tare with nothing changed on the load cell (ADC count)
constexpr int32_t tare_tolerance{2000};
// New data comes at 10 SPS (about 100 ms, the internal oscillator varies)
constexpr uint32_t conversion_period_tolerance_ms{130};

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
    EXPECT_NE(unit->interval(), 178U);

    cfg.start_periodic = true;
    cfg.gain           = Gain::A128;
    unit->config(cfg);

    EXPECT_TRUE(unit->begin());
    EXPECT_TRUE(unit->inPeriodic());
    EXPECT_EQ(unit->gain(), Gain::A128);
    EXPECT_EQ(unit->interval(), 178U);

    // begin() can be called again while measuring
    cfg.gain = Gain::A64;
    unit->config(cfg);
    EXPECT_TRUE(unit->begin());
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

    for (auto&& g : gain_table) {
        EXPECT_TRUE(unit->writeGain(g));
        EXPECT_EQ(unit->gain(), g);

        Data d{};
        EXPECT_TRUE(unit->measureSingleshot(d));
        EXPECT_GE(d.raw, raw_min);
        EXPECT_LE(d.raw, raw_max);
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
        EXPECT_GE(d.raw, raw_min);
        EXPECT_LE(d.raw, raw_max);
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
        EXPECT_EQ(unit->raw(), unit->latest().raw);

        uint32_t cnt{4};
        while (unit->available() && cnt--) {
            EXPECT_GE(unit->oldest().raw, raw_min);
            EXPECT_LE(unit->oldest().raw, raw_max);
            unit->discard();
        }
        EXPECT_EQ(unit->available(), 4U);
        unit->flush();
        EXPECT_EQ(unit->available(), 0U);
        EXPECT_TRUE(unit->empty());
    }
}

TEST_F(TestWeight, Calibration)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->stopPeriodicMeasurement());
    EXPECT_TRUE(unit->writeGain(Gain::A128));

    EXPECT_FALSE(unit->tare(0));
    EXPECT_TRUE(unit->tare(10));

    // Nothing changed on the load cell: the reading stays near the offset
    unit->setScale(1.0f);
    Data d{};
    EXPECT_TRUE(unit->measureSingleshot(d));
    EXPECT_EQ(d.offset, unit->offset());
    EXPECT_LE(std::abs(d.raw - d.offset), tare_tolerance) << d.raw << " / " << d.offset;
    EXPECT_LE(std::fabs(d.weight()), static_cast<float>(tare_tolerance));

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

TEST_F(TestWeight, Power)
{
    SCOPED_TRACE(ustr);

    EXPECT_TRUE(unit->inPeriodic());
    EXPECT_FALSE(unit->powerDown());
    EXPECT_TRUE(unit->stopPeriodicMeasurement());

    EXPECT_TRUE(unit->writeGain(Gain::A64));

    EXPECT_TRUE(unit->powerDown());
    Data d{};
    EXPECT_FALSE(unit->measureSingleshot(d, 300));  // No conversion while powered down

    EXPECT_TRUE(unit->powerUp());
    EXPECT_EQ(unit->gain(), Gain::A64);  // Restored after the reset of power up
    EXPECT_TRUE(unit->measureSingleshot(d));
    EXPECT_GE(d.raw, raw_min);
    EXPECT_LE(d.raw, raw_max);
}
