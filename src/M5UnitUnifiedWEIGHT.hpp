/*
 * SPDX-FileCopyrightText: 2024 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */
/*!
  @file M5UnitUnifiedWEIGHT.hpp
  @brief Main header of M5Unit-WEIGHT

  @mainpage M5Unit-WEIGHT
  Library for weight units using M5UnitUnified.
  - UnitWeightI2C (SKU:U180): Weight I2C unit
  - UnitMiniScales (SKU:U177): Mini Scales unit (UnitWeightI2C with an RGB LED and a button)
  - UnitWeight (SKU:U030): Weight unit (HX711, GPIO)
*/
#ifndef M5_UNIT_UNIFIED_WEIGHT_HPP
#define M5_UNIT_UNIFIED_WEIGHT_HPP

#include "unit/unit_WeightI2C.hpp"
#include "unit/unit_MiniScales.hpp"
#include "unit/unit_Weight.hpp"

/*!
  @namespace m5
  @brief Top level namespace of M5Stack
 */
namespace m5 {

/*!
  @namespace unit
  @brief Unit-related namespace
 */
namespace unit {

}  // namespace unit
}  // namespace m5
#endif
