/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
/*!
  @file unit_Weight.hpp
  @brief Weight Unit (HX711) for M5UnitUnified
*/
#ifndef M5_UNIT_WEIGHT_UNIT_WEIGHT_HPP
#define M5_UNIT_WEIGHT_UNIT_WEIGHT_HPP

#include <M5UnitComponent.hpp>
#include <m5_utility/container/circular_buffer.hpp>
#include <limits>  // NaN

namespace m5 {
namespace unit {

/*!
  @namespace weight
  @brief For UnitWeight
 */
namespace weight {

/*!
  @enum Gain
  @brief Input channel and gain of the next conversion
  @note The value is the number of extra PD_SCK pulses after the 24 data bits (25 to 27 pulses in total)
  @note Channel B (gain 32) is not listed because its input is tied to GND on the unit
 */
enum class Gain : uint8_t {
    A128 = 1,  //!< Channel A, gain 128 (full scale +-20 mV at AVDD 5 V). Default after reset
    A64  = 3,  //!< Channel A, gain 64 (full scale +-40 mV at AVDD 5 V)
};

/*!
  @struct Data
  @brief Measurement data group
 */
struct Data {
    int32_t raw{};      //!< ADC value (signed 24 bits, -8388608 to 8388607)
    int32_t offset{};   //!< Tare offset at the time of the measurement
    float scale{1.0f};  //!< Counts per gram at the time of the measurement

    /*!
      @brief Weight converted with the offset and the scale of this data
      @return Weight (g), NaN if the scale is zero
     */
    inline float weight() const
    {
        return (scale != 0.0f) ? static_cast<float>(static_cast<int64_t>(raw) - offset) / scale
                               : std::numeric_limits<float>::quiet_NaN();
    }
};

}  // namespace weight

/*!
  @class m5::unit::UnitWeight
  @brief Weight unit (HX711, 24-bit ADC for load cells)
  @details Reads the HX711 through two GPIO lines: DOUT on RX (input) and PD_SCK on TX (output).
  The output data rate is fixed at 10 SPS (RATE is tied to GND on the unit).
  The unit has no MCU, so the tare offset and the scale (counts per gram) are held by this class.
  @note Cannot be used through PbHub. PD_SCK must not stay high for more than 50 us,
  or the HX711 enters power down (over 60 us), which an I2C round trip per edge cannot meet
 */
class UnitWeight : public Component, public PeriodicMeasurementAdapter<UnitWeight, weight::Data> {
    M5_UNIT_COMPONENT_HPP_BUILDER(UnitWeight, 0x00);

public:
    /*!
      @struct config_t
      @brief Settings for begin
     */
    struct config_t {
        //! Start periodic measurement on begin?
        bool start_periodic{true};
        //! Gain if start on begin
        weight::Gain gain{weight::Gain::A128};
        //! Measurement interval (ms) if start on begin
        uint32_t interval{100};
    };

    /*!
      @brief Constructor
      @param addr Placeholder (GPIO unit; the address is not used)
     */
    explicit UnitWeight(const uint8_t addr = DEFAULT_ADDRESS)
        : Component(addr), _data{new m5::container::CircularBuffer<weight::Data>(1)}
    {
        auto ccfg        = component_config();
        ccfg.stored_size = 8;
        component_config(ccfg);
    }
    //! @brief Destructor
    virtual ~UnitWeight()
    {
    }

    /*!
      @brief Initialize the unit and apply the current configuration
      @return True if successful
      @note Resets the HX711 (power down and up), then blocks for up to 1 s waiting for the first conversion
      (about 0.5 s measured; the datasheet gives 400 ms typ. settling at 10 SPS. The HX711 holds DOUT high until
      the output settles)
      @note A running periodic measurement is stopped, and started again only if config_t::start_periodic is true
      @warning Fails if the unit is not connected to GPIO directly (e.g. through PbHub)
     */
    virtual bool begin() override;
    /*!
      @brief Update the periodic measurement data
      @param force If true, ignore the interval. Nothing is read if no conversion is ready (does not block)
     */
    virtual void update(const bool force = false) override;

    ///@name Settings for begin
    ///@{
    /*!
      @brief Gets the configuration
      @return Configuration applied on begin
     */
    inline config_t config() const
    {
        return _cfg;
    }
    /*!
      @brief Sets the configuration
      @param cfg Configuration to apply on begin
     */
    inline void config(const config_t& cfg)
    {
        _cfg = cfg;
    }
    ///@}

    ///@name Measurement data by periodic
    ///@{
    /*!
      @brief Latest ADC value
      @return Signed 24-bit value (0 if no data)
     */
    inline int32_t raw() const
    {
        return !empty() ? latest().raw : 0;
    }
    /*!
      @brief Latest weight
      @return Weight (g), NaN if no data
     */
    inline float weight() const
    {
        return !empty() ? latest().weight() : std::numeric_limits<float>::quiet_NaN();
    }
    ///@}

    ///@name Periodic measurement
    ///@{
    /*!
      @brief Start periodic measurement in the current settings
      @return True if successful
     */
    inline bool startPeriodicMeasurement()
    {
        return PeriodicMeasurementAdapter<UnitWeight, weight::Data>::startPeriodicMeasurement();
    }
    /*!
      @brief Start periodic measurement
      @param interval Measurement interval (ms)
      @return True if successful
      @note New data comes at 10 SPS, so an interval below 100 ms does not increase the data rate
     */
    inline bool startPeriodicMeasurement(const uint32_t interval)
    {
        return PeriodicMeasurementAdapter<UnitWeight, weight::Data>::startPeriodicMeasurement(interval);
    }
    /*!
      @brief Stop periodic measurement
      @return True if successful
     */
    inline bool stopPeriodicMeasurement()
    {
        return PeriodicMeasurementAdapter<UnitWeight, weight::Data>::stopPeriodicMeasurement();
    }
    ///@}

    ///@name Single shot measurement
    ///@{
    /*!
      @brief Measure once
      @param[out] data Measurement data
      @param timeout_ms Time to wait for a finished conversion (ms)
      @return True if successful
      @warning Fails during periodic measurement
     */
    bool measureSingleshot(weight::Data& data, const uint32_t timeout_ms = 1000);
    ///@}

    ///@name Gain
    ///@{
    /*!
      @brief Gets the current gain
      @return Gain applied to the conversions read from now on
     */
    inline weight::Gain gain() const
    {
        return _gain;
    }
    /*!
      @brief Sets the gain
      @param gain Gain
      @param timeout_ms Time to wait for a finished conversion (ms)
      @return True if successful
      @note The HX711 takes the gain from the number of pulses of a read, so this blocks until a conversion is
      read and discards it: up to 100 ms at 10 SPS, or about 0.5 s right after power up or a gain change
      @note The next conversion comes about 0.5 s after the change, when the output has settled
     */
    bool writeGain(const weight::Gain gain, const uint32_t timeout_ms = 1000);
    ///@}

    ///@name Calibration (held by this class, not by the unit)
    ///@{
    /*!
      @brief Gets the tare offset
      @return Offset (ADC count)
     */
    inline int32_t offset() const
    {
        return _offset;
    }
    /*!
      @brief Sets the tare offset
      @param offset Offset (ADC count)
      @note Applies to the data measured from now on
     */
    inline void setOffset(const int32_t offset)
    {
        _offset = offset;
    }
    /*!
      @brief Gets the scale
      @return Counts per gram
     */
    inline float scale() const
    {
        return _scale;
    }
    /*!
      @brief Sets the scale
      @param scale Counts per gram (1.0 returns the weight in ADC counts)
      @note Applies to the data measured from now on
      @note Depends on the load cell and the gain. Find it with calibrate()
     */
    inline void setScale(const float scale)
    {
        _scale = scale;
    }
    /*!
      @brief Sets the tare offset to the average of the current readings
      @param times Number of conversions to average (10 SPS, so 10 takes about 1 s)
      @return True if successful
      @note Remove everything from the load cell except the container to tare
      @note Blocks while reading. Also works during periodic measurement; the conversions read here are not
      stored in the periodic measurement data
     */
    bool tare(const uint32_t times = 10);
    /*!
      @brief Sets the scale from a known weight
      @param weight_g Weight on the load cell (g, greater than zero)
      @param times Number of conversions to average (10 SPS, so 10 takes about 1 s)
      @return True if successful
      @note Call tare() with nothing on the load cell first, then place the known weight and call this
      @note Blocks while reading. Also works during periodic measurement; the conversions read here are not
      stored in the periodic measurement data
     */
    bool calibrate(const float weight_g, const uint32_t times = 10);
    ///@}

    ///@name Power
    ///@{
    /*!
      @brief Power down the HX711
      @return True if successful
      @warning Fails during periodic measurement
     */
    bool powerDown();
    /*!
      @brief Power up the HX711
      @param timeout_ms Time to wait for a finished conversion when the gain is restored (ms)
      @return True if successful
      @note The HX711 resets to gain A128 on power up, so a different gain is written again (blocks for up to
      timeout_ms)
      @note The first conversion comes about 0.5 s after power up, when the output has settled
      @note If restoring the gain fails, the gain stays A128; call writeGain() again
     */
    bool powerUp(const uint32_t timeout_ms = 1000);
    ///@}

protected:
    bool start_periodic_measurement();
    bool start_periodic_measurement(const uint32_t interval);
    bool stop_periodic_measurement();

    bool is_ready();
    bool wait_ready(const uint32_t timeout_ms);
    bool read_raw(int32_t& raw, const weight::Gain next_gain);
    bool read_average(int32_t& avg, const uint32_t times);
    bool read_measurement(weight::Data& data);

    M5_UNIT_COMPONENT_PERIODIC_MEASUREMENT_ADAPTER_HPP_BUILDER(UnitWeight, weight::Data);

protected:
    std::unique_ptr<m5::container::CircularBuffer<weight::Data>> _data{};
    config_t _cfg{};
    weight::Gain _gain{weight::Gain::A128};  // Gain of the conversions read from now on
    int32_t _offset{};
    float _scale{1.0f};
};

}  // namespace unit
}  // namespace m5

#endif
