#ifndef ENCODER_H
#define ENCODER_H

#include <stdbool.h>

#define ENCODER_PPR 87.0f

// Starts rising-edge capture thread on gpiochip0 line 7
bool encoder_init(void);

// Returns total accumulated rising-edge pulses since startup
long encoder_get_total_pulses(void);

// Stops the capture thread and releases the GPIO line
void encoder_cleanup(void);

#endif