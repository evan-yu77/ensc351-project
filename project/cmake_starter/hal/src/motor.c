#include "hal/motor.h"
#include <gpiod.h>
#include <pthread.h>
#include <stdio.h>

#define PWM_BASE_PATH "/dev/hat/pwm/GPIO13"
#define PWM_PERIOD_NS 1000000
#include "hal/motor.h"
#include <gpiod.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>

#define PWM_BASE_PATH "/dev/hat/pwm/GPIO13"
#define PWM_PERIOD_NS 1000000

#define CHIP_AIN1_PATH "/dev/gpiochip2"
#define LINE_AIN1      8U

#define CHIP_AIN2_STBY_PATH "/dev/gpiochip1"
#define LINE_AIN2           33U
#define LINE_STBY           41U

static pthread_mutex_t motor_lock = PTHREAD_MUTEX_INITIALIZER;
static bool initialized = false;

static struct gpiod_line_request *req_chip1 = NULL;
static struct gpiod_line_request *req_chip2 = NULL;

static bool pwm_write(const char *attr, int value) {
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", PWM_BASE_PATH, attr);
    FILE *f = fopen(path, "w");
    if (f == NULL) {
        perror(path);
        return false;
    }
    fprintf(f, "%d\n", value);
    fclose(f);
    return true;
}

static struct gpiod_line_request *request_output_lines(
    const char *chip_path,
    const unsigned int *offsets,
    size_t num_offsets,
    const char *consumer
) {
    struct gpiod_chip *chip = gpiod_chip_open(chip_path);
    if (chip == NULL) {
        perror(chip_path);
        return NULL;
    }

    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *line_cfg = gpiod_line_config_new();
    struct gpiod_request_config *req_cfg = gpiod_request_config_new();
    struct gpiod_line_request *request = NULL;

    if (settings != NULL && line_cfg != NULL && req_cfg != NULL) {
        gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_OUTPUT);
        gpiod_line_settings_set_output_value(settings, GPIOD_LINE_VALUE_INACTIVE);

        if (gpiod_line_config_add_line_settings(line_cfg, offsets, num_offsets, settings) == 0) {
            gpiod_request_config_set_consumer(req_cfg, consumer);
            request = gpiod_chip_request_lines(chip, req_cfg, line_cfg);
            if (request == NULL) {
                perror("gpiod_chip_request_lines");
            }
        }
    }

    if (req_cfg != NULL) gpiod_request_config_free(req_cfg);
    if (line_cfg != NULL) gpiod_line_config_free(line_cfg);
    if (settings != NULL) gpiod_line_settings_free(settings);
    gpiod_chip_close(chip);
    return request;
}

static void release_requests(void) {
    if (req_chip1 != NULL) {
        gpiod_line_request_release(req_chip1);
        req_chip1 = NULL;
    }
    if (req_chip2 != NULL) {
        gpiod_line_request_release(req_chip2);
        req_chip2 = NULL;
    }
}

bool motor_init(void) {
    pthread_mutex_lock(&motor_lock);
    if (initialized) {
        pthread_mutex_unlock(&motor_lock);
        return true;
    }

    if (!pwm_write("enable", 0) ||
        !pwm_write("duty_cycle", 0) ||
        !pwm_write("period", PWM_PERIOD_NS)) {
        fprintf(stderr, "motor_init: PWM missing (run sudo beagle-pwm-export --pin hat-33)\n");
        pthread_mutex_unlock(&motor_lock);
        return false;
    }

    const unsigned int chip1_offsets[2] = { LINE_AIN2, LINE_STBY };
    const unsigned int chip2_offsets[1] = { LINE_AIN1 };

    req_chip1 = request_output_lines(CHIP_AIN2_STBY_PATH, chip1_offsets, 2, "mfds-motor");
    req_chip2 = request_output_lines(CHIP_AIN1_PATH, chip2_offsets, 1, "mfds-motor");

    if (req_chip1 == NULL || req_chip2 == NULL) {
        release_requests();
        pthread_mutex_unlock(&motor_lock);
        return false;
    }

    pwm_write("enable", 1);
    initialized = true;
    pthread_mutex_unlock(&motor_lock);
    return true;
}

void motor_run(int duty_percent, bool forward) {
    pthread_mutex_lock(&motor_lock);
    if (!initialized) {
        pthread_mutex_unlock(&motor_lock);
        return;
    }

    if (duty_percent < 0) duty_percent = 0;
    if (duty_percent > 100) duty_percent = 100;

    // Hold bridge in standby while updating direction
    gpiod_line_request_set_value(req_chip1, LINE_STBY, GPIOD_LINE_VALUE_INACTIVE);
    gpiod_line_request_set_value(req_chip2, LINE_AIN1,
                                 forward ? GPIOD_LINE_VALUE_ACTIVE : GPIOD_LINE_VALUE_INACTIVE);
    gpiod_line_request_set_value(req_chip1, LINE_AIN2,
                                 forward ? GPIOD_LINE_VALUE_INACTIVE : GPIOD_LINE_VALUE_ACTIVE);

    int duty_ns = (PWM_PERIOD_NS / 100) * duty_percent;
    pwm_write("duty_cycle", duty_ns);

    if (duty_percent > 0) {
        gpiod_line_request_set_value(req_chip1, LINE_STBY, GPIOD_LINE_VALUE_ACTIVE);
    }

    pthread_mutex_unlock(&motor_lock);
}

void motor_set_speed(int duty_percent) {
    if (duty_percent <= 0) {
        motor_stop();
    } else {
        motor_run(duty_percent, true);
    }
}

void motor_stop(void) {
    pthread_mutex_lock(&motor_lock);
    if (!initialized) {
        pthread_mutex_unlock(&motor_lock);
        return;
    }

    pwm_write("duty_cycle", 0);
    gpiod_line_request_set_value(req_chip1, LINE_STBY, GPIOD_LINE_VALUE_INACTIVE);
    gpiod_line_request_set_value(req_chip2, LINE_AIN1, GPIOD_LINE_VALUE_INACTIVE);
    gpiod_line_request_set_value(req_chip1, LINE_AIN2, GPIOD_LINE_VALUE_INACTIVE);

    pthread_mutex_unlock(&motor_lock);
}

void motor_cleanup(void) {
    motor_stop();
    pthread_mutex_lock(&motor_lock);
    if (initialized) {
        pwm_write("enable", 0);
        release_requests();
        initialized = false;
    }
    pthread_mutex_unlock(&motor_lock);
}