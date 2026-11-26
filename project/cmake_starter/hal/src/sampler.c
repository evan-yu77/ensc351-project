#include "hal/sampler.h"
#include "hal/i2c_current_sensor.h"
#include "hal/temp_sensor.h"
#include "hal/motor_signal.h"
#include "hal/motor.h"
#include <math.h>
#include <stdio.h>
#include <unistd.h>

SensorData sharedData = {
    .accel_x = 0,
    .accel_y = 0,
    .accel_z = 0,
    .vib_rms = 0.0f,
    .vib_valid = false,
    .vib_fault = false,
    .mic_rms = 0.0f,
    .mic_valid = false,
    .mic_warning = false,
    .voltage_v = 0.0f,
    .current_ma = 0.0f,
    .temp_c = 0.0f,
    .temp_valid = false,
    .i2c_valid = false,
    .rpm = 0,
    .motor_speed = 0,
    .is_running = true,
    .status = STATUS_OK,
    .fault_active = false,
    .fault_detection_enabled = true
};

static bool fault_printed = false;
static int vib_high_windows = 0;
static int mic_high_windows = 0;
static float prev_vib_rms = -1.0f;
static float prev_mic_rms = -1.0f;

void sampler_init(void) {
    sharedData.status = STATUS_OK;
    sharedData.fault_active = false;
    sharedData.fault_detection_enabled = true;
    sharedData.vib_fault = false;
    sharedData.mic_warning = false;
    fault_printed = false;
    vib_high_windows = 0;
    mic_high_windows = 0;
    prev_vib_rms = -1.0f;
    prev_mic_rms = -1.0f;
}

void sampler_clear_fault(void) {
    sharedData.status = STATUS_OK;
    sharedData.fault_active = false;
    sharedData.vib_fault = false;
    sharedData.mic_warning = false;
    fault_printed = false;
    vib_high_windows = 0;
    mic_high_windows = 0;
    printf("Fault cleared. System ready.\n");
}

void sampler_set_fault_detection(bool enabled) {
    sharedData.fault_detection_enabled = enabled;
    if (!enabled) {
        sampler_clear_fault();
    }
    printf("Fault detection %s.\n", enabled ? "ENABLED" : "DISABLED");
}

static void print_fault_diagnostics(SystemStatus fault) {
    printf("\n========================================\n");
    printf(" SYSTEM HALTED: FAULT DETECTED\n");
    printf("========================================\n");

    switch (fault) {
        case FAULT_STALL:
            printf("[Code 1] MOTOR STALLED (High Current, Low RPM)\n");
            printf("Tips:\n");
            printf(" - Check for physical jams or tangles on the motor shaft.\n");
            printf(" - Verify the encoder disk hasn't slipped.\n");
            printf(" - PWM duty cycle may be too low for the current load.\n");
            break;

        case FAULT_OVERCURRENT:
            printf("[Code 2] OVERCURRENT SPIKE (>= %.0f mA)\n", THRESHOLD_OVERCURRENT_MA);
            printf("Tips:\n");
            printf(" - DANGER: Check for exposed wires shorting at AO1/AO2.\n");
            printf(" - Inspect the TB6612FNG driver for overheating.\n");
            printf(" - Verify the INA219 shunt resistor is 0.1 ohms.\n");
            break;

        case FAULT_VIBRATION:
            printf("[Code 3] SEVERE VIBRATION / IMBALANCE (RMS > %.1f)\n", VIBRATION_THRESHOLD_RMS);
            printf("Tips:\n");
            printf(" - Check if motor mount screws have vibrated loose.\n");
            printf(" - Verify the rotor is centered on the shaft.\n");
            printf(" - Ensure the accelerometer is taped down securely.\n");
            break;

        case FAULT_LOW_VOLTAGE:
            printf("[Code 4] LOW SUPPLY VOLTAGE (< %.1f V)\n", THRESHOLD_LOW_VOLTAGE_V);
            printf("Tips:\n");
            printf(" - Check battery pack charge or external power supply.\n");
            printf(" - Verify INA219 VIN+ and VIN- are firmly connected in series.\n");
            printf(" - Check for loose common ground connections.\n");
            break;

        case FAULT_OVERTEMP:
            printf("[Code 5] OVERTEMPERATURE OR MISSING TEMP SENSOR (>= %.0f C)\n", THRESHOLD_TEMP_TRIP_C);
            printf("Tips:\n");
            printf(" - Let the motor and driver cool down before restarting.\n");
            printf(" - Check /sys/bus/w1/devices/ to verify the 1-Wire probe is detected.\n");
            printf(" - Confirm the 4.7k pull-up resistor and 3.3V wiring on the temp probe.\n");
            break;

        case FAULT_SENSOR_ERROR:
            printf("[Code 6] I2C SENSOR READ FAILURE (INA219)\n");
            printf("Tips:\n");
            printf(" - Check SDA/SCL wiring on /dev/i2c-1 (address 0x40).\n");
            printf(" - Run 'i2cdetect -y 1' to verify the INA219 responds.\n");
            printf(" - Confirm 3.3V logic power and common ground to the INA219.\n");
            break;

        default:
            printf("Unknown fault code: %d\n", fault);
            break;
    }

    printf("========================================\n\n");
}

static void check_for_faults(void) {
    if (!sharedData.fault_detection_enabled || sharedData.fault_active) {
        return;
    }

    // 1. I2C Sensor Health
    if (!sharedData.i2c_valid) {
        sharedData.status = FAULT_SENSOR_ERROR;
        sharedData.fault_active = true;
    }
    // 2. Overcurrent (handles both forward and reverse current)
    else if (fabsf(sharedData.current_ma) >= THRESHOLD_OVERCURRENT_MA) {
        sharedData.status = FAULT_OVERCURRENT;
        sharedData.fault_active = true;
    }
    // 3. Low Supply Voltage
    else if (sharedData.voltage_v < THRESHOLD_LOW_VOLTAGE_V) {
        sharedData.status = FAULT_LOW_VOLTAGE;
        sharedData.fault_active = true;
    }
    // 4. Overtemperature / Missing Temp Sensor
    else if (!sharedData.temp_valid || sharedData.temp_c >= THRESHOLD_TEMP_TRIP_C) {
        sharedData.status = FAULT_OVERTEMP;
        sharedData.fault_active = true;
    }
    // 5. Stall Detection
    else if (sharedData.motor_speed > 0 &&
             sharedData.rpm < THRESHOLD_RPM_MIN &&
             fabsf(sharedData.current_ma) > THRESHOLD_STALL_MA) {
        sharedData.status = FAULT_STALL;
        sharedData.fault_active = true;
    }
    // 6. Debounced 3-Axis RMS Vibration Detection
    else if (sharedData.vib_fault) {
        sharedData.status = FAULT_VIBRATION;
        sharedData.fault_active = true;
    }

    // Safety shutdown and one-time diagnostic printout
    if (sharedData.fault_active && !fault_printed) {
        motor_stop();
        sharedData.motor_speed = 0;
        print_fault_diagnostics(sharedData.status);
        fault_printed = true;
    }
}

void* background_sampler(void* arg) {
    (void)arg;

    i2c_sensor_init();
    motor_signal_init();

    // Initial temperature read so temp_valid is populated before the first fault check
    float init_t = 0.0f;
    sharedData.temp_valid = temp_sensor_read(&init_t);
    if (sharedData.temp_valid) {
        sharedData.temp_c = init_t;
    }

    int temp_tick = 0;

    while (sharedData.is_running) {
        // 1. Read 3-axis Vibration RMS from background SPI worker
        VibrationReading vib = motor_signal_get_vibration();
        sharedData.vib_valid = vib.valid;
        if (vib.valid) {
            sharedData.accel_x = vib.last_x;
            sharedData.accel_y = vib.last_y;
            sharedData.accel_z = vib.last_z;
            sharedData.vib_rms = vib.rms;

            if (vib.rms != prev_vib_rms) {
                prev_vib_rms = vib.rms;
                if (vib.over_threshold) {
                    if (vib_high_windows < 3) vib_high_windows++;
                } else {
                    if (vib_high_windows > 0) vib_high_windows--;
                }
                sharedData.vib_fault = (vib_high_windows >= 3);
            }
        } else {
            vib_high_windows = 0;
            sharedData.vib_fault = false;
        }

        // 2. Read USB Microphone RMS from background audio worker (warning only)
        AudioReading audio = motor_signal_get_audio();
        sharedData.mic_valid = audio.valid;
        if (audio.valid) {
            sharedData.mic_rms = audio.rms;

            if (audio.rms < MIC_MIN_SIGNAL_RMS || sharedData.motor_speed == 0) {
                mic_high_windows = 0;
                sharedData.mic_warning = false;
            } else if (audio.rms != prev_mic_rms) {
                prev_mic_rms = audio.rms;
                if (audio.over_threshold) {
                    if (mic_high_windows < 3) mic_high_windows++;
                } else {
                    if (mic_high_windows > 0) mic_high_windows--;
                }
                sharedData.mic_warning = (mic_high_windows >= 2);
            }
        } else {
            mic_high_windows = 0;
            sharedData.mic_warning = false;
        }

        // 3. Read INA219 Voltage (V) and Current (mA)
        float v = 0.0f, ma = 0.0f;
        sharedData.i2c_valid = i2c_sensor_read(&v, &ma);
        if (sharedData.i2c_valid) {
            sharedData.voltage_v = v;
            sharedData.current_ma = ma;
        }

        // 4. Poll 1-Wire Temperature every ~500 ms (5 ticks at 100 ms)
        if (++temp_tick >= 5) {
            float t = 0.0f;
            sharedData.temp_valid = temp_sensor_read(&t);
            if (sharedData.temp_valid) {
                sharedData.temp_c = t;
            }
            temp_tick = 0;
        }

        // 5. Evaluate safety thresholds
        check_for_faults();

        // 6. Apply requested motor speed if no fault is active
        if (!sharedData.fault_active) {
            motor_set_speed(sharedData.motor_speed);
        }

        usleep(100000); // 100 ms sample period (10 Hz)
    }

    motor_stop();
    motor_signal_cleanup();
    i2c_sensor_cleanup();
    return NULL;
}