/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
/*
  Example using M5UnitUnified for UnitWeight

  Prints the weight of each measurement to the serial output (Serial Plotter format),
  and draws it when the board has a screen.

  BtnA: click to tare, hold to calibrate with the calibration weight placed on the load cell,
        double-click to clear the saved calibration
  The scale (counts per gram) found by the calibration is saved in NVS and loaded on the next boot.
  Until it is calibrated, the weight is shown in ADC counts ("count") instead of grams.
*/
// Weight (g) of the calibration weight; override with a build flag, e.g. -DCALIBRATION_WEIGHT_G=144
#if !defined(CALIBRATION_WEIGHT_G)
#define CALIBRATION_WEIGHT_G (100.0f)
#endif

#include <cinttypes>
#include <cmath>
#include <string>
#include <nvs.h>
#include <nvs_flash.h>

#include <M5Unified.h>
#include <M5UnitUnified.h>
#include <M5UnitUnifiedWEIGHT.h>
#include <M5Utility.h>
#include <wiring/m5_unit_unified_wiring.hpp>  // Board-aware connection helpers (include last)

namespace {
auto& lcd = M5.Display;
m5::unit::UnitUnified Units;
m5::unit::UnitWeight unit;

// Weight (g) placed on the load cell for the calibration
constexpr float known_weight_g{CALIBRATION_WEIGHT_G};
// NVS namespace and key of the saved scale
constexpr char nvs_namespace[]{"unitweight"};
constexpr char nvs_key_scale[]{"scale"};
constexpr uint32_t notice_duration{1000};  // How long a notice is shown (ms)

LGFX_Sprite sprite;
bool has_lcd{};
float number_scale{1.0f};  // Text size of the weight
std::string value_text{};  // Weight shown at the center
bool redraw{true};
const char* notice{};  // Shown instead of the weight for a while (e.g. after tare)
m5::utility::elapsed_time_t notice_at{};
bool calibrated{};  // True if the scale comes from a calibration (the weight is in grams)

bool is_valid_scale(const float s)
{
    return std::isfinite(s) && s != 0.0f;
}

bool load_scale(float& scale)
{
    nvs_handle_t h{};
    if (nvs_open(nvs_namespace, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    float s{};
    size_t len{sizeof(s)};
    const bool ok = (nvs_get_blob(h, nvs_key_scale, &s, &len) == ESP_OK) && len == sizeof(s) && is_valid_scale(s);
    nvs_close(h);
    if (ok) {
        scale = s;
    }
    return ok;
}

bool save_scale(const float scale)
{
    nvs_handle_t h{};
    if (nvs_open(nvs_namespace, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    const bool ok = (nvs_set_blob(h, nvs_key_scale, &scale, sizeof(scale)) == ESP_OK) && (nvs_commit(h) == ESP_OK);
    nvs_close(h);
    return ok;
}

bool erase_scale()
{
    nvs_handle_t h{};
    if (nvs_open(nvs_namespace, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    const esp_err_t err = nvs_erase_key(h, nvs_key_scale);
    const bool ok       = (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) && (nvs_commit(h) == ESP_OK);
    nvs_close(h);
    return ok;
}

void log_not_calibrated()
{
    M5.Log.printf("Not calibrated (weight in counts): place %.1f g and hold BtnA\n", known_weight_g);
}

void show_notice(const char* text)
{
    notice    = text;
    notice_at = m5::utility::millis();
    redraw    = true;
}

void tare()
{
    const bool success = unit.tare();
    M5.Log.printf("Tare: %s offset:%" PRId32 "\n", success ? "OK" : "FAILED", unit.offset());
    show_notice(success ? "TARE" : "FAILED");
}

void calibrate()
{
    const bool success = unit.calibrate(known_weight_g);
    const bool saved   = success && save_scale(unit.scale());
    M5.Log.printf("Calibrate with %.1f g: %s scale:%f %s\n", known_weight_g, success ? "OK" : "FAILED", unit.scale(),
                  saved ? "(saved)" : "(not saved)");
    if (success) {
        calibrated = true;
    }
    show_notice(!success ? "FAILED" : saved ? "CALIB" : "UNSAVED");
}

void clear_calibration()
{
    const bool erased = erase_scale();
    unit.setScale(1.0f);
    calibrated = false;
    M5.Log.printf("Calibration cleared%s\n", erased ? "" : " (failed to erase the saved scale)");
    log_not_calibrated();
    show_notice(erased ? "CLEAR" : "UNSAVED");
}

void handle_button()
{
    if (M5.BtnA.wasSingleClicked()) {
        tare();
    } else if (M5.BtnA.wasHold()) {
        calibrate();
    } else if (M5.BtnA.wasDoubleClicked()) {
        clear_calibration();
    }
}

void draw_lcd()
{
    sprite.fillSprite(0);
    sprite.setFont(&fonts::Orbitron_Light_32);
    sprite.setTextDatum(middle_center);
    sprite.setTextSize(number_scale, number_scale);
    if (notice) {
        sprite.drawString(notice, sprite.width() / 2, sprite.height() / 2);
    } else if (!value_text.empty()) {
        sprite.drawString(value_text.c_str(), sprite.width() / 2, sprite.height() / 2);
    }
    sprite.setFont(&fonts::Font0);
    sprite.setTextSize(lcd.width() >= 320 ? 2.0f : 1.0f);
    sprite.setTextDatum(bottom_right);
    sprite.drawString(calibrated ? "g" : "count", sprite.width() - 2, sprite.height() - 2);
    sprite.pushSprite(&lcd, 0, 0);
}

}  // namespace

void setup()
{
    M5.begin();
    M5.setTouchButtonHeightByRatio(100);

    // The screen shall be in landscape mode
    if (lcd.height() > lcd.width()) {
        lcd.setRotation(1);
    }

    // Board-aware connection: PortB (DOUT on the input pin, PD_SCK on the output pin), PortA if no PortB
    if (!m5::unit::wiring::addGPIO(Units, unit) || !Units.begin()) {
        M5_LOGE("Failed to begin");
        m5::unit::wiring::failStop();
    }
    // NVS is usually initialized already (Arduino, M5GFX); initialize it here for the ESP-IDF build
    const esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err != ESP_OK) {
        M5_LOGW("NVS is not available (%d): the calibration is not saved", nvs_err);
    }
    float scale{1.0f};
    calibrated = load_scale(scale);
    unit.setScale(scale);
    if (!unit.tare()) {
        M5_LOGW("Failed to tare: click BtnA to retry");
    }

    M5_LOGI("M5UnitUnified initialized");
    M5_LOGI("%s", Units.debugInfo().c_str());
    M5_LOGI("BtnA: click to tare, hold to calibrate with %.1f g, double-click to clear the calibration",
            known_weight_g);
    if (calibrated) {
        M5.Log.printf("Calibrated: scale %f (counts per gram)\n", unit.scale());
    } else {
        log_not_calibrated();
    }

    // Display setup (skip for no-LCD or EPD devices)
    has_lcd = lcd.width() > 0 && lcd.height() > 0 && !lcd.isEPD();
    if (has_lcd) {
        sprite.setPsram(false);
        sprite.setColorDepth(1);  // Two colors: background and text
        has_lcd = sprite.createSprite(lcd.width(), lcd.height());
    }
    if (has_lcd) {
        sprite.setPaletteColor(0, TFT_BLACK);
        sprite.setPaletteColor(1, 0x66CCFFU /* Sky blue (RGB888) */);
        sprite.setTextColor(1, 0);
        // Fit "-00000.0" into 90% of the width
        sprite.setFont(&fonts::Orbitron_Light_32);
        sprite.setTextSize(1);
        number_scale = sprite.width() * 0.9f / sprite.textWidth("-00000.0");
        sprite.fillSprite(0);
        sprite.pushSprite(&lcd, 0, 0);
    }
}

void loop()
{
    M5.update();
    Units.update();

    if (unit.updated()) {
        // Can be checked e.g. by serial plotters
        const float w = unit.weight();
        M5.Log.printf(">Weight:%f\n>Raw:%" PRId32 "\n", w, unit.raw());
        const std::string text = m5::utility::formatString("%.1f", w);
        if (text != value_text) {
            value_text = text;
            redraw     = true;
        }
    }

    handle_button();

    if (notice && m5::utility::hasElapsed(notice_at, notice_duration)) {
        notice = nullptr;
        redraw = true;
    }
    if (has_lcd && redraw) {
        redraw = false;
        draw_lcd();
    }
}

#if !defined(ARDUINO)
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_timer.h>

#if CONFIG_FREERTOS_UNICORE
// Single-core SoCs: run loop() back-to-back, but every ~2 s yield a 5 ms slice so the IDLE task
// runs and feeds the task watchdog (default 5 s).
static inline void feedIdleTaskPeriodically(void)
{
    constexpr uint32_t FEED_INTERVAL_MS{2000};
    constexpr TickType_t FEED_SLEEP_TICKS{pdMS_TO_TICKS(5)};
    static uint32_t s_last_feed_ms{};
    const uint32_t now_ms{static_cast<uint32_t>(esp_timer_get_time() / 1000)};
    if (now_ms - s_last_feed_ms >= FEED_INTERVAL_MS) {
        s_last_feed_ms = now_ms;
        vTaskDelay(FEED_SLEEP_TICKS);
    }
}
#endif

extern "C" void app_main(void)
{
    setup();
    for (;;) {
#if CONFIG_FREERTOS_UNICORE
        feedIdleTaskPeriodically();
#endif
        loop();
    }
}
#endif
