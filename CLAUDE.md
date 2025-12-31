# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

Arduino library for the M5StickCPlus2 microcontroller board. This is a thin wrapper around M5Unified that provides convenient access to the device's hardware components (display, IMU, buttons, speaker, microphone, RTC, power management).

## Build and Development

**Target Board**: `m5stack:esp32:stickc_plus2`

**Arduino CLI compilation** (used by CI):
```bash
arduino-cli compile --fqbn m5stack:esp32:stickc_plus2 <sketch_path>
```

**Dependencies** (automatically managed):
- M5Unified - Core hardware abstraction
- M5GFX - Graphics and display
- IRremote - IR transmission support

**Code style**: Enforced via `.clang-format` (run clang-format before committing)

## Architecture

```
M5StickCPlus2 (thin wrapper)
    └── M5Unified (actual implementation)
        ├── Display/Lcd (M5GFX - 135x240 LCD)
        ├── Imu (9-axis: accel, gyro, magnetometer)
        ├── Power (battery voltage, LED, sleep/wake)
        ├── RTC (real-time clock)
        ├── Speaker (mono audio output)
        ├── Mic (audio input)
        ├── BtnA, BtnB, BtnPWR (button inputs)
        ├── In_I2C (internal I2C bus)
        └── Ex_I2C (external I2C via Port A)
```

The library source is minimal (~50 lines total):
- `src/M5StickCPlus2.h` - Class definition exposing hardware components
- `src/M5StickCPlus2.cpp` - Global `StickCP2` singleton, delegates to M5Unified

## Usage Pattern

All sketches follow this structure:
```cpp
#include "M5StickCPlus2.h"

void setup() {
    auto cfg = M5.config();
    StickCP2.begin(cfg);
    // Configure components...
}

void loop() {
    StickCP2.update();  // Must call every loop to update button/sensor states
    // Use StickCP2.Display, StickCP2.Imu, StickCP2.BtnA, etc.
}
```

## Hardware Constraints

- **Audio exclusivity**: Speaker and Microphone cannot operate simultaneously
- **Button events**: Require `StickCP2.update()` call to process state changes
- **IMU data**: Call `StickCP2.Imu.update()` then `getImuData()` for fresh readings

## Examples

Examples in `examples/` directory demonstrate each hardware feature:
- `Basic/` - Core functionality (display, buttons, IMU, audio, RTC, IR, power)
- `Hat/` and `Unit/` - External hardware expansion (DAC)

## CI Workflows

- `arduino-action-stickc-plus2-compile.yml` - Compiles all examples
- `Arduino-Lint-Check.yml` - Library structure validation
- `clang-format-check.yml` - Code style enforcement
