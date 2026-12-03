#include "hal/encoder.h"
#include <gpiod.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define ENC_CHIP_PATH  "/dev/gpiochip0"
#define ENC_LINE       7U
#define ENC_BUF_CAP    64U
#define ENC_TIMEOUT_NS 150000000LL // 150 ms

static pthread_mutex_t enc_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t enc_thread;
static bool enc_running = false;
static bool enc_thread_started = false;
static long enc_total_pulses = 0;

static struct gpiod_line_request *enc_req = NULL;
static struct gpiod_edge_event_buffer *enc_buf = NULL;

static void *encoder_worker(void *arg) {
    (void)arg;

    while (true) {
        pthread_mutex_lock(&enc_lock);
        bool keep_going = enc_running;
        pthread_mutex_unlock(&enc_lock);
        if (!keep_going) {
            break;
        }

        int ret = gpiod_line_request_wait_edge_events(enc_req, ENC_TIMEOUT_NS);
        if (ret > 0) {
            int count = gpiod_line_request_read_edge_events(enc_req, enc_buf, ENC_BUF_CAP);
            if (count > 0) {
                pthread_mutex_lock(&enc_lock);
                enc_total_pulses += count;
                pthread_mutex_unlock(&enc_lock);
            }
        }
    }

    return NULL;
}

bool encoder_init(void) {
    pthread_mutex_lock(&enc_lock);
    if (enc_running) {
        pthread_mutex_unlock(&enc_lock);
        return true;
    }

    struct gpiod_chip *chip = gpiod_chip_open(ENC_CHIP_PATH);
    if (chip == NULL) {
        perror("encoder_init: failed to open " ENC_CHIP_PATH);
        pthread_mutex_unlock(&enc_lock);
        return false;
    }

    struct gpiod_line_settings *settings = gpiod_line_settings_new();
    struct gpiod_line_config *line_cfg = gpiod_line_config_new();
    struct gpiod_request_config *req_cfg = gpiod_request_config_new();
    const unsigned int offset = ENC_LINE;

    if (settings != NULL && line_cfg != NULL && req_cfg != NULL) {
        gpiod_line_settings_set_direction(settings, GPIOD_LINE_DIRECTION_INPUT);
        gpiod_line_settings_set_edge_detection(settings, GPIOD_LINE_EDGE_RISING);

        if (gpiod_line_config_add_line_settings(line_cfg, &offset, 1, settings) == 0) {
            gpiod_request_config_set_consumer(req_cfg, "mfds-encoder");
            enc_req = gpiod_chip_request_lines(chip, req_cfg, line_cfg);
        }
    }

    if (req_cfg != NULL) gpiod_request_config_free(req_cfg);
    if (line_cfg != NULL) gpiod_line_config_free(line_cfg);
    if (settings != NULL) gpiod_line_settings_free(settings);
    gpiod_chip_close(chip);

    if (enc_req == NULL) {
        perror("encoder_init: failed to request rising-edge events");
        pthread_mutex_unlock(&enc_lock);
        return false;
    }

    enc_buf = gpiod_edge_event_buffer_new(ENC_BUF_CAP);
    if (enc_buf == NULL) {
        perror("encoder_init: failed to allocate event buffer");
        gpiod_line_request_release(enc_req);
        enc_req = NULL;
        pthread_mutex_unlock(&enc_lock);
        return false;
    }

    enc_total_pulses = 0;
    enc_running = true;
    pthread_mutex_unlock(&enc_lock);

    if (pthread_create(&enc_thread, NULL, encoder_worker, NULL) != 0) {
        perror("encoder_init: failed to spawn encoder thread");
        encoder_cleanup();
        return false;
    }
    enc_thread_started = true;
    return true;
}

long encoder_get_total_pulses(void) {
    pthread_mutex_lock(&enc_lock);
    long pulses = enc_total_pulses;
    pthread_mutex_unlock(&enc_lock);
    return pulses;
}

void encoder_cleanup(void) {
    pthread_mutex_lock(&enc_lock);
    enc_running = false;
    pthread_mutex_unlock(&enc_lock);

    if (enc_thread_started) {
        pthread_join(enc_thread, NULL);
        enc_thread_started = false;
    }
    if (enc_buf != NULL) {
        gpiod_edge_event_buffer_free(enc_buf);
        enc_buf = NULL;
    }
    if (enc_req != NULL) {
        gpiod_line_request_release(enc_req);
        enc_req = NULL;
    }
}