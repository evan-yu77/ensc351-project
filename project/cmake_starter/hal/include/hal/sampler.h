#ifndef SAMPLER_H
#define SAMPLER_H

#include <stdbool.h>
#include <stddef.h>

// Electrical, thermal, and motion thresholds
#define THRESHOLD_OVERCURRENT_MA 1000.0f // 1.0 A hard current trip
#define THRESHOLD_STALL_MA       600.0f  // Current draw indicating a jammed shaft
#define THRESHOLD_RPM_MIN        15      // Minimum expected RPM after spin-up grace period
#define THRESHOLD_LOW_VOLTAGE_V  2.5f
#define THRESHOLD_TEMP_WARN_C    55.0f
#define THRESHOLD_TEMP_TRIP_C    70.0f

// Motor run & watchdog limits 
#define WATCHDOG_TIMEOUT_S       3.0
#define STALL_GRACE_PERIOD_S     1.0
#define MAX_RUN_SECONDS          10.0f
#define MIN_RUN_SECONDS          0.2f
#define MIN_ACTIVE_DUTY          15

typedef enum {
    STATUS_OK = 0,
    FAULT_STALL = 1,
    FAULT_OVERCURRENT = 2,
    FAULT_VIBRATION = 3,
    FAULT_LOW_VOLTAGE = 4,
    FAULT_OVERTEMP = 5,
    FAULT_SENSOR_ERROR = 6
} SystemStatus;

typedef struct {
    int accel_x;
    int accel_y;
    int accel_z;
    float vib_rms;
    bool vib_valid;
    bool vib_fault;

    float mic_rms;
    bool mic_valid;
    bool mic_warning;

    float voltage_v;
    float current_ma;
    float temp_c;
    bool temp_valid;
    bool temp_warn;
    bool i2c_valid;

    int rpm;
    float encoder_hz;
    long encoder_pulses;

    int motor_speed;
    bool motor_forward;
    bool motor_running;
    bool continuous_mode;
    float remaining_s;
    bool is_running;

    SystemStatus status;
    bool fault_active;
    bool fault_detection_enabled;
} SensorData;

extern SensorData sharedData;

void sampler_init(void);
void sampler_clear_fault(void);
void sampler_set_fault_detection(bool enabled);
bool sampler_start_motor(int duty, bool forward, float seconds, char *err_buf, size_t err_len);
void sampler_stop_motor(const char *reason);
void sampler_record_heartbeat(void);
SensorData sampler_get_snapshot(void);
void *background_sampler(void *arg);

#endif