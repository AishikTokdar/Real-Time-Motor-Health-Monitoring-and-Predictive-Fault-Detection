#ifndef SENSORS_H
#define SENSORS_H

#include <Arduino.h>
#include <math.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_ADXL345_U.h>
#include <DallasTemperature.h>
#include <OneWire.h>
#include "config.h"

extern Adafruit_ADXL345_Unified accel;
extern DallasTemperature tempSensor;
extern volatile unsigned long pulseCount;
extern volatile unsigned long lastPulseTime;
extern float filteredRPM;
extern float offsetVoltage;
extern float tempOffset;
extern unsigned long rpmDebounceUs;
extern bool accelReady;
extern bool currentCalibrationValid;
extern unsigned long temperatureRequestTime;

// Keep the ISR out of line to avoid Xtensa IRAM relocation errors.
void countPulse();

inline float readRPM()
{
    static unsigned long lastTime = 0;
    static bool initialized = false;
    unsigned long now = millis();
    if (!initialized) {
        noInterrupts();
        pulseCount = 0;
        interrupts();
        lastTime = now;
        initialized = true;
        return filteredRPM;
    }
    unsigned long elapsed = now - lastTime;
    if (elapsed < RPM_INTERVAL_MS) return filteredRPM;
    noInterrupts();
    unsigned long count = pulseCount;
    pulseCount = 0;
    interrupts();
    lastTime = now;
    float rawRPM = count * 60000.0f / (elapsed * RPM_PULSES_PER_REVOLUTION);
    if (rawRPM > RPM_MAX_VALID) return NAN;
    filteredRPM = 0.7f * filteredRPM + 0.3f * rawRPM;
    return filteredRPM;
}

inline float readTemperature()
{
    static float lastTemperature = NAN;
    if (millis() - temperatureRequestTime >= TEMPERATURE_CONVERSION_MS) {
        float raw = tempSensor.getTempCByIndex(0);
        float corrected = raw + tempOffset;
        lastTemperature = (isfinite(raw) && raw != DEVICE_DISCONNECTED_C &&
                           raw >= -55 && raw <= 125 && isfinite(corrected) &&
                           corrected >= -55 && corrected <= 125) ? corrected : NAN;
        tempSensor.requestTemperatures();
        temperatureRequestTime = millis();
    }
    return lastTemperature;
}

inline bool readVibration(float &mean, float &rms, float &stddev)
{
    mean = rms = stddev = NAN;
    // getEvent can succeed on I2C failure; verify the device ID around sampling.
    if (!accelReady || accel.getDeviceID() != 0xE5) return false;
    float runningMean = 0, m2 = 0;
    for (int i = 0; i < VIBRATION_SAMPLES; ++i) {
        sensors_event_t event;
        if (!accel.getEvent(&event)) return false;
        float magnitude = sqrtf(event.acceleration.x * event.acceleration.x +
                                event.acceleration.y * event.acceleration.y +
                                event.acceleration.z * event.acceleration.z);
        if (!isfinite(magnitude) || magnitude < 0.1f) return false;
        float delta = magnitude - runningMean;
        runningMean += delta / (i + 1);
        m2 += delta * (magnitude - runningMean);
        delay(VIBRATION_SAMPLE_INTERVAL_MS);
    }
    if (accel.getDeviceID() != 0xE5) return false;
    mean = runningMean;
    float variance = m2 / VIBRATION_SAMPLES;
    variance = variance > 0 ? variance : 0;
    rms = sqrtf(variance + mean * mean);
    stddev = sqrtf(variance);
    return true;
}

inline bool readCurrent(float &mean, float &rms, float &stddev)
{
    mean = rms = stddev = NAN;
    if (!currentCalibrationValid) return false;
    float runningMean = 0, m2 = 0;
    for (int i = 0; i < CURRENT_SAMPLES; ++i) {
        int adc = analogRead(CURRENT_PIN);
        if (adc < 10 || adc > 4000) return false;
        float current = (adc * 3.3f / 4095.0f - offsetVoltage) / ACS712_SENSITIVITY;
        if (fabsf(current) < 0.05f) current = 0;
        float magnitude = fabsf(current);
        float delta = magnitude - runningMean;
        runningMean += delta / (i + 1);
        m2 += delta * (magnitude - runningMean);
    }
    mean = runningMean;
    float variance = m2 / CURRENT_SAMPLES;
    variance = variance > 0 ? variance : 0;
    rms = sqrtf(variance + mean * mean);
    stddev = sqrtf(variance);
    return true;
}
#endif
