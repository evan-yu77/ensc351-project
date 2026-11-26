#ifndef MOTOR_SIGNAL_H
#define MOTOR_SIGNAL_H

#include <stdbool.h>

#define VIBRATION_THRESHOLD_RMS 55.0f
#define MIC_BASELINE_RMS        2750.0f
#define MIC_THRESHOLD_RMS       4000.0f
#define MIC_MIN_SIGNAL_RMS      25.0f

typedef struct {
    float rms;
    int last_x;
    int last_y;
    int last_z;
    bool valid;
    bool over_threshold;
} VibrationReading;

typedef struct {
    float rms;
    bool valid;
    bool over_threshold;
} AudioReading;

// Starts the background vibration (SPI) and microphone (ALSA/arecord) worker threads.
bool motor_signal_init(void);

// Thread-safe snapshots of the latest computed RMS windows.
VibrationReading motor_signal_get_vibration(void);
AudioReading motor_signal_get_audio(void);

// Signals worker threads to stop and joins them cleanly.
void motor_signal_cleanup(void);

#endif