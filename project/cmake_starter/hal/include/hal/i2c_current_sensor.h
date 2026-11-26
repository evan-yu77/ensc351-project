#ifndef I2C_CURRENT_SENSOR_H
#define I2C_CURRENT_SENSOR_H

#include <stdbool.h>

bool i2c_sensor_init(void);

bool i2c_sensor_read(float *voltage_v, float *current_ma);

void i2c_sensor_cleanup(void);

#endif