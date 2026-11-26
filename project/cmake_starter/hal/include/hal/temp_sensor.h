#ifndef TEMP_SENSOR_H
#define TEMP_SENSOR_H

#include <stdbool.h>

// Scans /sys/bus/w1/devices/*/temperature and writes degrees Celsius to *temp_c.
// Returns false (and sets *temp_c = NAN) if no 1-Wire sensor is found or readable.
bool temp_sensor_read(float *temp_c);

#endif