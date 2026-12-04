/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
/*!
  @file unit_Weight.cpp
  @brief Weight Unit (HX711) for M5UnitUnified
*/
#include "unit_Weight.hpp"
#include <cmath>

#include <M5Utility.hpp>
#if defined(ESP_PLATFORM)
#include <freertos/FreeRTOS.h>
#endif

using namespace m5::utility::mmh3;
using namespace m5::unit::types;
using namespace m5::unit::weight;

namespace {
// HX711 timing (datasheet "Serial Interface" / "Reset and Power-Down")
constexpr uint32_t sck_half_period_us{1};         // PD_SCK high/low time (T3/T4 min 0.2 us, T3 max 50 us)
constexpr uint32_t power_down_us{80};             // PD_SCK high longer than 60 us enters power down
constexpr uint32_t first_ready_timeout_ms{1000};  // First conversion comes about 0.5 s after power up
constexpr uint32_t conversion_timeout_ms{1000};   // About 0.5 s after a gain change, 100 ms otherwise (10 SPS)
constexpr uint8_t data_bits{24};

#if defined(ESP_PLATFORM)
portMUX_TYPE hx711_mux = portMUX_INITIALIZER_UNLOCKED;
// Keep PD_SCK high shorter than 50 us: an interrupt or a task switch in the middle of a read powers the HX711 down
struct CriticalSection {
    CriticalSection()
    {
        portENTER_CRITICAL(&hx711_mux);
    }
    ~CriticalSection()
    {
        portEXIT_CRITICAL(&hx711_mux);
    }
};
#else
struct CriticalSection {
};
#endif

}  // namespace

namespace m5 {
namespace unit {

// class UnitWeight
const char UnitWeight::name[] = "UnitWeight";
const types::uid_t UnitWeight::uid{"UnitWeight"_mmh3};
const types::attr_t UnitWeight::attr{attribute::AccessGPIO};

bool UnitWeight::begin()
{
    // The PD_SCK pulses need direct GPIO (see the class note)
    if (!adapter() || adapter()->type() != Adapter::Type::GPIO) {
        M5_LIB_LOGE("Requires a direct GPIO connection (PbHub is not supported)");
        return false;
    }

    // begin() may be called again (e.g. after config()): stop the running measurement and drop the samples of
    // the previous begin
    if (inPeriodic() && !stop_periodic_measurement()) {
        M5_LIB_LOGE("Failed to stop periodic measurement");
        return false;
    }
    _data->clear();
    _updated = false;

    const auto ssize = stored_size();
    assert(ssize && "stored_size must be greater than zero");
    if (ssize != _data->capacity()) {
        _data.reset(new m5::container::CircularBuffer<Data>(ssize));
        if (!_data) {
            M5_LIB_LOGE("Failed to allocate");
            return false;
        }
    }

    // RX: DOUT, TX: PD_SCK
    if (!pinModeRX(gpio::Mode::Input) || !pinModeTX(gpio::Mode::Output)) {
        M5_LIB_LOGE("Failed to set pin mode");
        return false;
    }

    // Reset to a known state (gain A128), then apply the gain
    _gain = Gain::A128;
    if (!writeDigitalTX(true)) {
        M5_LIB_LOGE("Failed to power down");
        return false;
    }
    m5::utility::delayMicroseconds(power_down_us);
    if (!powerUp(first_ready_timeout_ms) || !wait_ready(first_ready_timeout_ms)) {
        return false;
    }
    if (_cfg.gain != _gain && !writeGain(_cfg.gain, first_ready_timeout_ms)) {
        return false;
    }

    return _cfg.start_periodic ? start_periodic_measurement(_cfg.interval) : true;
}

void UnitWeight::update(const bool force)
{
    _updated = false;
    if (inPeriodic()) {
        const elapsed_time_t at{m5::utility::millis()};
        if ((force || !_latest || m5::utility::hasElapsed(_latest, _interval, at)) && is_ready()) {
            Data d{};
            _updated = read_measurement(d);
            if (_updated) {
                _latest = at;
                _data->push_back(d);
            }
        }
    }
}

bool UnitWeight::measureSingleshot(weight::Data& data, const uint32_t timeout_ms)
{
    if (inPeriodic()) {
        M5_LIB_LOGD("Periodic measurements are running");
        return false;
    }
    return wait_ready(timeout_ms) && read_measurement(data);
}

bool UnitWeight::writeGain(const weight::Gain gain, const uint32_t timeout_ms)
{
    if (gain != Gain::A128 && gain != Gain::A64) {
        M5_LIB_LOGE("Invalid gain %u", m5::stl::to_underlying(gain));
        return false;
    }
    // The pulses after the 24 data bits select the gain of the next conversion
    int32_t discard{};
    if (!wait_ready(timeout_ms) || !read_raw(discard, gain)) {
        M5_LIB_LOGE("Failed to write gain");
        return false;
    }
    _gain = gain;
    return true;
}

bool UnitWeight::tare(const uint32_t times)
{
    int32_t avg{};
    if (!read_average(avg, times)) {
        return false;
    }
    _offset = avg;
    return true;
}

bool UnitWeight::calibrate(const float weight_g, const uint32_t times)
{
    if (!(weight_g > 0.0f)) {
        M5_LIB_LOGE("Weight must be greater than zero %f", weight_g);
        return false;
    }
    int32_t avg{};
    if (!read_average(avg, times)) {
        return false;
    }
    const float s = static_cast<float>(static_cast<int64_t>(avg) - _offset) / weight_g;
    if (s == 0.0f || !std::isfinite(s)) {
        M5_LIB_LOGE("Invalid scale %f", s);
        return false;
    }
    _scale = s;
    return true;
}

bool UnitWeight::powerDown()
{
    if (inPeriodic()) {
        M5_LIB_LOGD("Periodic measurements are running");
        return false;
    }
    if (!writeDigitalTX(true)) {
        return false;
    }
    m5::utility::delayMicroseconds(power_down_us);
    return true;
}

bool UnitWeight::powerUp(const uint32_t timeout_ms)
{
    if (!writeDigitalTX(false)) {
        M5_LIB_LOGE("Failed to power up");
        return false;
    }
    // Reset to gain A128 on power up
    const auto gain = _gain;
    _gain           = Gain::A128;
    if (gain != Gain::A128 && !writeGain(gain, timeout_ms)) {
        M5_LIB_LOGE("Failed to restore the gain %u, stays A128", m5::stl::to_underlying(gain));
        return false;
    }
    return true;
}

// --------------------------------
bool UnitWeight::start_periodic_measurement()
{
    return start_periodic_measurement(_cfg.interval);
}

bool UnitWeight::start_periodic_measurement(const uint32_t interval)
{
    if (inPeriodic()) {
        M5_LIB_LOGD("Already running");
        return false;
    }
    _interval = interval;
    _periodic = true;
    _latest   = 0;
    return true;
}

bool UnitWeight::stop_periodic_measurement()
{
    _periodic = false;
    return true;
}

bool UnitWeight::is_ready()
{
    // DOUT goes low when a conversion is ready
    bool high{true};
    return readDigitalRX(high) && !high;
}

bool UnitWeight::wait_ready(const uint32_t timeout_ms)
{
    const auto start_at = m5::utility::millis();
    do {
        if (is_ready()) {
            return true;
        }
        m5::utility::delay(1);
    } while (!m5::utility::hasElapsed(start_at, timeout_ms));
    M5_LIB_LOGE("Timeout waiting for a conversion");
    return false;
}

bool UnitWeight::read_raw(int32_t& raw, const weight::Gain next_gain)
{
    uint32_t v{};
    bool ok{true};
    {
        CriticalSection cs{};
        // MSB first, one bit per PD_SCK pulse
        for (uint_fast8_t i = 0; ok && i < data_bits; ++i) {
            bool bit{};
            ok = writeDigitalTX(true);
            m5::utility::delayMicroseconds(sck_half_period_us);
            ok = ok && readDigitalRX(bit);
            ok = writeDigitalTX(false) && ok;
            m5::utility::delayMicroseconds(sck_half_period_us);
            v = (v << 1) | (bit ? 1U : 0U);
        }
        // Extra pulses select the input and gain of the next conversion
        for (uint_fast8_t i = 0; ok && i < m5::stl::to_underlying(next_gain); ++i) {
            ok = writeDigitalTX(true);
            m5::utility::delayMicroseconds(sck_half_period_us);
            ok = writeDigitalTX(false) && ok;
            m5::utility::delayMicroseconds(sck_half_period_us);
        }
    }
    if (!ok) {
        M5_LIB_LOGE("Failed to read");
        return false;
    }
    raw = m5::utility::unsigned_to_signed<24>(v);
    return true;
}

bool UnitWeight::read_average(int32_t& avg, const uint32_t times)
{
    if (!times) {
        M5_LIB_LOGE("times must be greater than zero");
        return false;
    }
    // Read directly (also during periodic measurement); a conversion comes every 100 ms
    int64_t sum{};
    for (uint32_t i = 0; i < times; ++i) {
        int32_t r{};
        if (!wait_ready(conversion_timeout_ms) || !read_raw(r, _gain)) {
            return false;
        }
        sum += r;
    }
    avg = static_cast<int32_t>(sum / static_cast<int64_t>(times));
    return true;
}

bool UnitWeight::read_measurement(weight::Data& data)
{
    if (!read_raw(data.raw, _gain)) {
        return false;
    }
    data.offset = _offset;
    data.scale  = _scale;
    return true;
}

}  // namespace unit
}  // namespace m5
