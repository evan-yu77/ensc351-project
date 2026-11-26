#include "hal/i2c_current_sensor.h"
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define I2C_DEVICE_PATH "/dev/i2c-1"
#define INA219_ADDRESS  0x40
#define REG_SHUNT_VOLT  0x01
#define REG_BUS_VOLT    0x02
#define SHUNT_OHMS      0.1f

static int i2c_fd = -1;

static bool read_register(uint8_t reg, uint16_t *out_value) {
    if (i2c_fd < 0 || out_value == NULL) {
        return false;
    }

    uint8_t buffer[2] = {0, 0};
    struct i2c_msg messages[2];
    memset(messages, 0, sizeof(messages));

    // Write register pointer
    messages[0].addr  = INA219_ADDRESS;
    messages[0].flags = 0;
    messages[0].len   = 1;
    messages[0].buf   = &reg;

    // Repeated-start read of 2 bytes (big-endian)
    messages[1].addr  = INA219_ADDRESS;
    messages[1].flags = I2C_M_RD;
    messages[1].len   = 2;
    messages[1].buf   = buffer;

    struct i2c_rdwr_ioctl_data transaction;
    memset(&transaction, 0, sizeof(transaction));
    transaction.msgs  = messages;
    transaction.nmsgs = 2;

    if (ioctl(i2c_fd, I2C_RDWR, &transaction) != 2) {
        return false;
    }

    *out_value = (uint16_t)(((uint16_t)buffer[0] << 8) | buffer[1]);
    return true;
}

bool i2c_sensor_init(void) {
    if (i2c_fd >= 0) {
        return true;
    }

    i2c_fd = open(I2C_DEVICE_PATH, O_RDWR);
    if (i2c_fd < 0) {
        perror("i2c_sensor_init: cannot open " I2C_DEVICE_PATH);
        return false;
    }
    return true;
}

bool i2c_sensor_read(float *voltage_v, float *current_ma) {
    uint16_t bus_reg = 0;
    uint16_t shunt_raw = 0;

    if (!read_register(REG_BUS_VOLT, &bus_reg) ||
        !read_register(REG_SHUNT_VOLT, &shunt_raw)) {
        return false;
    }

    // Bus voltage: bits [15:3], 4 mV per LSB
    if (voltage_v != NULL) {
        *voltage_v = (float)((bus_reg >> 3) & 0x1FFF) * 0.004f;
    }

    // Shunt voltage: signed 16-bit, 10 uV per LSB -> convert A to mA
    if (current_ma != NULL) {
        int16_t shunt_signed = (int16_t)shunt_raw;
        float current_a = ((float)shunt_signed * 0.00001f) / SHUNT_OHMS;
        *current_ma = current_a * 1000.0f;
    }

    return true;
}

void i2c_sensor_cleanup(void) {
    if (i2c_fd >= 0) {
        close(i2c_fd);
        i2c_fd = -1;
    }
}