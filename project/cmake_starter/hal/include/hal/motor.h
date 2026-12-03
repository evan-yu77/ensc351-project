#ifndef MOTOR_H
#define MOTOR_H

#include <stdbool.h>

bool motor_init(void);

void motor_run(int duty_percent, bool forward);

void motor_set_speed(int duty_percent);

void motor_stop(void);

void motor_cleanup(void);

#endif