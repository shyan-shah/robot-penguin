// Every pin on the ESP32-S3-DevKitC-1 (N8R8 or N16R8), in one place.
//
// S3 N8R8: GPIO 22-25 do not exist; 26-37 are the SPI flash and octal PSRAM;
// 19/20 are native USB, 43/44 UART0. Everything below is from the safe set
// (1-18, 21, 38-42, 47, 48), and none of it is a strapping pin.
//
// This build needs an ESP32-S3: speech recognition (ESP-SR) does not run on a
// classic ESP32.
#pragma once

// servos, in joint order: hip_R, hip_L, ankle_R, ankle_L, flipper_R, flipper_L, beak
static const int SERVO_PIN[7] = {4, 5, 6, 7, 15, 16, 17};

// MPU6050
static const int I2C_SDA = 8, I2C_SCL = 9;

// INMP441 microphone (I2S0, RX). Tie its L/R pin to GND (left channel).
#define PIN_MIC_BCLK 41
#define PIN_MIC_WS   42
#define PIN_MIC_SD   2

// MAX98357A amplifier (I2S1, TX). Leave SD on the breakout default ((L+R)/2);
// the gain pin floating gives 9 dB, plenty for a 23 mm speaker.
#define PIN_AMP_BCLK 39
#define PIN_AMP_LRC  40
#define PIN_AMP_DIN  38
