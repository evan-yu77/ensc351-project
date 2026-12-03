#define _POSIX_C_SOURCE 200809L

#include "hal/sampler.h"
#include "hal/encoder.h"
#include "hal/i2c_current_sensor.h"
#include "hal/motor.h"
#include "hal/motor_signal.h"
#include "hal/temp_sensor.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <time.h>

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
    .temp_warn = false,
    .i2c_valid = false,
    .rpm = 0,
    .encoder_hz = 0.0f,
    .encoder_pulses = 0,
    .motor_speed = 0,
    .motor_forward = true,
    .motor_running = false,
    .continuous_mode = false,
    .remaining_s = 0.0f,
    .is_running = true,
    .status = STATUS_OK,
    .fault_active = false,
    .fault_detection_enabled = true
};

static pthread_mutex_t data_lock = PTHREAD_MUTEX_INITIALIZER;
static bool fault_printed = false;
static int vib_high_windows = 0;
static int mic_high_windows = 0;
static float prev_vib_rms = -1.0f;
static float prev_mic_rms = -1.0f;
static double deadline_s = 0.0;
static double motor_started_s = 0.0;
static double last_heartbeat_s = 0.0;

static double now_monotonic_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void stop_motor_locked(const char *reason) {
    bool was_running = sharedData.motor_running;
    motor_stop();
    sharedData.motor_running = false;
    sharedData.continuous_mode = false;
    sharedData.motor_speed = 0;
    sharedData.remaining_s = 0.0f;
    if (was_running && reason != NULL) {
        printf("Motor stopped: %s\n", reason);
    }
}

static void clear_fault_locked(void) {
    sharedData.status = STATUS_OK;
    sharedData.fault_active = false;
    sharedData.vib_fault = false;
    sharedData.mic_warning = false;
    fault_printed = false;
    vib_high_windows = 0;
    mic_high_windows = 0;
}

void sampler_init(void) {
    pthread_mutex_lock(&data_lock);
    clear_fault_locked();
    sharedData.fault_detection_enabled = true;
    prev_vib_rms = -1.0f;
    prev_mic_rms = -1.0f;
    last_heartbeat_s = now_monotonic_s();
    pthread_mutex_unlock(&data_lock);
}

void sampler_clear_fault(void) {
    pthread_mutex_lock(&data_lock);
    clear_fault_locked();
    pthread_mutex_unlock(&data_lock);
    printf("Fault cleared. System ready.\n");
}

void sampler_set_fault_detection(bool enabled) {
    pthread_mutex_lock(&data_lock);
    sharedData.fault_detection_enabled = enabled;
    if (!enabled) {
        clear_fault_locked();
    }
    pthread_mutex_unlock(&data_lock);
    printf("Fault detection %s.\n", enabled ? "ENABLED" : "DISABLED");
}

void sampler_record_heartbeat(void) {
    pthread_mutex_lock(&data_lock);
    last_heartbeat_s = now_monotonic_s();
    pthread_mutex_unlock(&data_lock);
}

void sampler_stop_motor(const char *reason) {
    pthread_mutex_lock(&data_lock);
    stop_motor_locked(reason);
    pthread_mutex_unlock(&data_lock);
}

bool sampler_start_motor(int duty, bool forward, float seconds, char *err_buf, size_t err_len) {
    if (duty < MIN_ACTIVE_DUTY || duty > 100) {
        snprintf(err_buf, err_len, "Duty must be between %d and 100%%.", MIN_ACTIVE_DUTY);
        return false;
    }
    if (!(seconds == 0.0f || (seconds >= MIN_RUN_SECONDS && seconds <= MAX_RUN_SECONDS))) {
        snprintf(err_buf, err_len, "Duration must be 0 (continuous) or 0.2-10.0 seconds.");
        return false;
    }

    pthread_mutex_lock(&data_lock);

    if (sharedData.fault_active) {
        snprintf(err_buf, err_len, "Active fault (Code %d). Press Reset Fault first.", sharedData.status);
        pthread_mutex_unlock(&data_lock);
        return false;
    }

    stop_motor_locked("Replaced by new command");

    if (sharedData.fault_detection_enabled) {
        if (!sharedData.i2c_valid) {
            snprintf(err_buf, err_len, "INA219 sensor read is not healthy; motor start blocked.");
            pthread_mutex_unlock(&data_lock);
            return false;
        }
        if (fabsf(sharedData.current_ma) >= THRESHOLD_OVERCURRENT_MA) {
            snprintf(err_buf, err_len, "Unsafe current reading; motor start blocked.");
            pthread_mutex_unlock(&data_lock);
            return false;
        }
        if (sharedData.voltage_v < THRESHOLD_LOW_VOLTAGE_V) {
            snprintf(err_buf, err_len, "Low supply voltage (< %.1f V); motor start blocked.", THRESHOLD_LOW_VOLTAGE_V);
            pthread_mutex_unlock(&data_lock);
            return false;
        }
        if (!sharedData.temp_valid || sharedData.temp_c >= THRESHOLD_TEMP_TRIP_C) {
            snprintf(err_buf, err_len, "Temperature sensor missing or over limit; motor start blocked.");
            pthread_mutex_unlock(&data_lock);
            return false;
        }
    }

    double now = now_monotonic_s();
    sharedData.motor_speed = duty;
    sharedData.motor_forward = forward;
    sharedData.continuous_mode = (seconds == 0.0f);
    motor_started_s = now;
    deadline_s = sharedData.continuous_mode ? 0.0 : (now + (double)seconds);
    sharedData.remaining_s = seconds;
    last_heartbeat_s = now;
    sharedData.motor_running = true;

    motor_run(duty, forward);
    pthread_mutex_unlock(&data_lock);

    printf("Motor START %s, %d%%, %.1fs\n", forward ? "forward" : "reverse", duty, seconds);
    return true;
}

SensorData sampler_get_snapshot(void) {
    pthread_mutex_lock(&data_lock);
    SensorData copy = sharedData;
    pthread_mutex_unlock(&data_lock);
    return copy;
}

static void print_fault_diagnostics(SystemStatus fault) {
    printf("\n========================================\n");
    printf(" SYSTEM HALTED: FAULT DETECTED\n");
    printf("========================================\n");

    switch (fault) {
        case FAULT_STALL:
            printf("[Code 1] MOTOR STALLED (High Current, Low RPM)\n");
            printf(" - Check for physical jams or tangles on the motor shaft.\n");
            printf(" - Verify the encoder disk and C1 signal wire on gpiochip0 line 7.\n");
            printf(" - PWM duty cycle may be too low for the current load.\n");
            break;
        case FAULT_OVERCURRENT:
            printf("[Code 2] OVERCURRENT SPIKE (>= %.0f mA)\n", THRESHOLD_OVERCURRENT_MA);
            printf(" - DANGER: Check for exposed wires shorting at AO1/AO2.\n");
            printf(" - Inspect the TB6612FNG driver for overheating.\n");
            printf(" - Verify the INA219 shunt resistor is 0.1 ohms.\n");
            break;
        case FAULT_VIBRATION:
            printf("[Code 3] SEVERE VIBRATION / IMBALANCE (RMS > %.1f)\n", VIBRATION_THRESHOLD_RMS);
            printf(" - Check if motor mount screws have vibrated loose.\n");
            printf(" - Verify the rotor is centered on the shaft.\n");
            printf(" - Ensure the accelerometer is taped securely to stationary housing.\n");
            break;
        case FAULT_LOW_VOLTAGE:
            printf("[Code 4] LOW SUPPLY VOLTAGE (< %.1f V)\n", THRESHOLD_LOW_VOLTAGE_V);
            printf(" - Check external battery pack charge.\n");
            printf(" - Verify INA219 VIN+ and VIN- are firmly wired in series.\n");
            printf(" - Check for loose common ground connections.\n");
            break;
        case FAULT_OVERTEMP:
            printf("[Code 5] OVERTEMPERATURE OR MISSING TEMP SENSOR (>= %.0f C)\n", THRESHOLD_TEMP_TRIP_C);
            printf(" - Let the motor and driver cool down before restarting.\n");
            printf(" - Check /sys/bus/w1/devices/ for a detected 1-Wire probe.\n");
            printf(" - Confirm the 4.7k pull-up resistor and 3.3V wiring.\n");
            break;
        case FAULT_SENSOR_ERROR:
            printf("[Code 6] I2C SENSOR READ FAILURE (INA219)\n");
            printf(" - Check SDA/SCL wiring on /dev/i2c-1 (address 0x40).\n");
            printf(" - Run 'i2cdetect -y -r 1' to verify the INA219 responds.\n");
            printf(" - Confirm 3.3V logic power and common ground.\n");
            break;
        default:
            printf("Unknown fault code: %d\n", fault);
            break;
    }

    printf("========================================\n\n");
}

static void check_for_faults_locked(double now) {
    if (!sharedData.fault_detection_enabled || sharedData.fault_active) {
        return;
    }

    if (!sharedData.i2c_valid) {
        sharedData.status = FAULT_SENSOR_ERROR;
        sharedData.fault_active = true;
    } else if (fabsf(sharedData.current_ma) >= THRESHOLD_OVERCURRENT_MA) {
        sharedData.status = FAULT_OVERCURRENT;
        sharedData.fault_active = true;
    } else if (sharedData.voltage_v < THRESHOLD_LOW_VOLTAGE_V) {
        sharedData.status = FAULT_LOW_VOLTAGE;
        sharedData.fault_active = true;
    } else if (!sharedData.temp_valid || sharedData.temp_c >= THRESHOLD_TEMP_TRIP_C) {
        sharedData.status = FAULT_OVERTEMP;
        sharedData.fault_active = true;
    } else if (sharedData.motor_running &&
               (now - motor_started_s) > STALL_GRACE_PERIOD_S &&
               sharedData.rpm < THRESHOLD_RPM_MIN &&
               fabsf(sharedData.current_ma) > THRESHOLD_STALL_MA) {
        sharedData.status = FAULT_STALL;
        sharedData.fault_active = true;
    } else if (sharedData.vib_fault) {
        sharedData.status = FAULT_VIBRATION;
        sharedData.fault_active = true;
    }

    if (sharedData.fault_active && !fault_printed) {
        stop_motor_locked("Safety fault trip");
        print_fault_diagnostics(sharedData.status);
        fault_printed = true;
    }
}

void *background_sampler(void *arg) {
    (void)arg;

    motor_init();
    encoder_init();
    i2c_sensor_init();
    motor_signal_init();

    // Initial electrical + thermal reads before entering the control loop
    float init_v = 0.0f, init_ma = 0.0f, init_t = 0.0f;
    bool init_i2c = i2c_sensor_read(&init_v, &init_ma);
    bool init_temp = temp_sensor_read(&init_t);

    long last_pulses = encoder_get_total_pulses();
    double last_rpm_time = now_monotonic_s();

    pthread_mutex_lock(&data_lock);
    sharedData.i2c_valid = init_i2c;
    if (init_i2c) {
        sharedData.voltage_v = init_v;
        sharedData.current_ma = init_ma;
    }
    sharedData.temp_valid = init_temp;
    if (init_temp) {
        sharedData.temp_c = init_t;
        sharedData.temp_warn = (init_t >= THRESHOLD_TEMP_WARN_C);
    }
    last_heartbeat_s = last_rpm_time;
    pthread_mutex_unlock(&data_lock);

    int tick = 0;

    while (sharedData.is_running) {
        tick++;
        double now = now_monotonic_s();

        // Read I2C INA219 every 100 ms (every 4 ticks) outside mutex
        bool poll_i2c = (tick % 4 == 0);
        float v = 0.0f, ma = 0.0f;
        bool i2c_ok = false;
        if (poll_i2c) {
            i2c_ok = i2c_sensor_read(&v, &ma);
        }

        // Read 1-Wire temperature & compute encoder RPM every 500 ms (every 20 ticks)
        bool poll_slow = (tick % 20 == 0);
        float t = 0.0f;
        bool temp_ok = false;
        long cur_pulses = 0;
        float hz = 0.0f;
        int rpm = 0;
        if (poll_slow) {
            temp_ok = temp_sensor_read(&t);
            cur_pulses = encoder_get_total_pulses();
            double elapsed = now - last_rpm_time;
            if (elapsed < 0.001) elapsed = 0.001;
            long delta = cur_pulses - last_pulses;
            if (delta < 0) delta = 0;
            hz = (float)((double)delta / elapsed);
            rpm = (int)lroundf((hz * 60.0f) / ENCODER_PPR);
            last_pulses = cur_pulses;
            last_rpm_time = now;
        }

        // Grab latest non-blocking RMS snapshots from SPI/audio workers
        VibrationReading vib = motor_signal_get_vibration();
        AudioReading audio = motor_signal_get_audio();

        pthread_mutex_lock(&data_lock);

        if (poll_i2c) {
            sharedData.i2c_valid = i2c_ok;
            if (i2c_ok) {
                sharedData.voltage_v = v;
                sharedData.current_ma = ma;
            }
        }

        if (poll_slow) {
            sharedData.temp_valid = temp_ok;
            if (temp_ok) {
                sharedData.temp_c = t;
                sharedData.temp_warn = (t >= THRESHOLD_TEMP_WARN_C);
            } else {
                sharedData.temp_warn = false;
            }
            sharedData.encoder_pulses = cur_pulses;
            sharedData.encoder_hz = hz;
            sharedData.rpm = rpm;
        }

        // Debounce vibration (3 high windows)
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

        // Debounce acoustic noise (2 high windows while running, warning only)
        sharedData.mic_valid = audio.valid;
        if (audio.valid) {
            sharedData.mic_rms = audio.rms;
            if (audio.rms < MIC_MIN_SIGNAL_RMS || !sharedData.motor_running) {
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

        // Watchdog: timed run deadline + 3 s dashboard heartbeat check
        if (sharedData.motor_running) {
            if (sharedData.continuous_mode) {
                if ((now - last_heartbeat_s) > WATCHDOG_TIMEOUT_S) {
                    stop_motor_locked("Dashboard disconnected (>3 s heartbeat loss)");
                }
            } else {
                double rem = deadline_s - now;
                if (rem <= 0.0) {
                    stop_motor_locked("Timed run completed");
                } else {
                    sharedData.remaining_s = (float)rem;
                }
            }
        }

        // Fault evaluation (on I2C ticks or immediately if vibration tripped)
        if (poll_i2c || sharedData.vib_fault) {
            check_for_faults_locked(now);
        }

        pthread_mutex_unlock(&data_lock);

        sleep_ms(25); // 40 Hz watchdog loop
    }

    sampler_stop_motor("Server closing");
    motor_signal_cleanup();
    i2c_sensor_cleanup();
    encoder_cleanup();
    motor_cleanup();
    return NULL;
}