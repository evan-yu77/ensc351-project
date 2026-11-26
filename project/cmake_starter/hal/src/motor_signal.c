#define _POSIX_C_SOURCE 200809L

#include "hal/motor_signal.h"
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SPI_DEVICE_PATH   "/dev/spidev0.0"
#define SPI_SPEED_HZ      500000U
#define VIBRATION_SAMPLES 40
#define MIC_MIN_SAMPLES   4000U
#define ARECORD_CMD       "arecord -q -D plughw:CARD=Microphone,DEV=0 -f S16_LE -r 16000 -c 1 -t raw -d 1"

static pthread_mutex_t signal_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t vib_thread;
static pthread_t mic_thread;
static bool vib_thread_started = false;
static bool mic_thread_started = false;
static bool worker_running = false;

static VibrationReading latest_vib = {
    .rms = 0.0f,
    .last_x = 0,
    .last_y = 0,
    .last_z = 0,
    .valid = false,
    .over_threshold = false
};

static AudioReading latest_audio = {
    .rms = 0.0f,
    .valid = false,
    .over_threshold = false
};

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static bool is_worker_running(void) {
    pthread_mutex_lock(&signal_lock);
    bool running = worker_running;
    pthread_mutex_unlock(&signal_lock);
    return running;
}

static bool read_adc_channel(int fd, int channel, int *out_val) {
    uint8_t tx[3] = {
        (uint8_t)(6 | (channel >> 2)),
        (uint8_t)((channel & 3) << 6),
        0
    };
    uint8_t rx[3] = {0, 0, 0};

    struct spi_ioc_transfer transfer;
    memset(&transfer, 0, sizeof(transfer));
    transfer.tx_buf = (uintptr_t)tx;
    transfer.rx_buf = (uintptr_t)rx;
    transfer.len = 3;
    transfer.speed_hz = SPI_SPEED_HZ;
    transfer.bits_per_word = 8;

    if (ioctl(fd, SPI_IOC_MESSAGE(1), &transfer) < 0) {
        return false;
    }

    *out_val = ((rx[1] & 0x0F) << 8) | rx[2];
    return true;
}

static bool sample_vibration_window(VibrationReading *out) {
    int fd = open(SPI_DEVICE_PATH, O_RDWR);
    if (fd < 0) {
        return false;
    }

    uint8_t mode = SPI_MODE_0;
    uint8_t bits = 8;
    uint32_t speed = SPI_SPEED_HZ;

    if (ioctl(fd, SPI_IOC_WR_MODE, &mode) < 0 ||
        ioctl(fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
        ioctl(fd, SPI_IOC_WR_MAX_SPEED_HZ, &speed) < 0) {
        close(fd);
        return false;
    }

    double points[VIBRATION_SAMPLES][3];
    double means[3] = {0.0, 0.0, 0.0};
    int last_xyz[3] = {0, 0, 0};

    for (int i = 0; i < VIBRATION_SAMPLES; i++) {
        if (!is_worker_running()) {
            close(fd);
            return false;
        }

        for (int ch = 0; ch < 3; ch++) {
            int raw = 0;
            if (!read_adc_channel(fd, ch, &raw)) {
                close(fd);
                return false;
            }
            points[i][ch] = (double)raw;
            means[ch] += (double)raw;
            last_xyz[ch] = raw;
        }

        sleep_ms(10);
    }

    close(fd);

    for (int ch = 0; ch < 3; ch++) {
        means[ch] /= (double)VIBRATION_SAMPLES;
    }

    double sum_sq = 0.0;
    for (int i = 0; i < VIBRATION_SAMPLES; i++) {
        for (int ch = 0; ch < 3; ch++) {
            double diff = points[i][ch] - means[ch];
            sum_sq += diff * diff;
        }
    }

    float rms = (float)sqrt(sum_sq / (double)VIBRATION_SAMPLES);
    out->rms = rms;
    out->last_x = last_xyz[0];
    out->last_y = last_xyz[1];
    out->last_z = last_xyz[2];
    out->valid = true;
    out->over_threshold = (rms > VIBRATION_THRESHOLD_RMS);
    return true;
}

static bool sample_microphone_window(AudioReading *out) {
    FILE *pipe = popen(ARECORD_CMD, "r");
    if (pipe == NULL) {
        return false;
    }

    int16_t buffer[1024];
    double sum_sq = 0.0;
    size_t total_samples = 0;
    size_t received = 0;

    while ((received = fread(buffer, sizeof(int16_t), 1024, pipe)) > 0) {
        for (size_t i = 0; i < received; i++) {
            double sample = (double)buffer[i];
            sum_sq += sample * sample;
        }
        total_samples += received;
    }

    int status = pclose(pipe);
    if (status == -1 ||
        !WIFEXITED(status) ||
        WEXITSTATUS(status) != 0 ||
        total_samples < MIC_MIN_SAMPLES) {
        return false;
    }

    float rms = (float)sqrt(sum_sq / (double)total_samples);
    out->rms = rms;
    out->valid = true;
    out->over_threshold = (rms > MIC_THRESHOLD_RMS);
    return true;
}

static void *vibration_worker(void *arg) {
    (void)arg;

    while (is_worker_running()) {
        VibrationReading sample;
        memset(&sample, 0, sizeof(sample));

        if (sample_vibration_window(&sample)) {
            pthread_mutex_lock(&signal_lock);
            latest_vib = sample;
            pthread_mutex_unlock(&signal_lock);
        } else {
            pthread_mutex_lock(&signal_lock);
            latest_vib.valid = false;
            latest_vib.over_threshold = false;
            pthread_mutex_unlock(&signal_lock);
            sleep_ms(1000);
        }
    }

    return NULL;
}

static void *microphone_worker(void *arg) {
    (void)arg;

    while (is_worker_running()) {
        AudioReading sample;
        memset(&sample, 0, sizeof(sample));

        if (sample_microphone_window(&sample)) {
            pthread_mutex_lock(&signal_lock);
            latest_audio = sample;
            pthread_mutex_unlock(&signal_lock);
        } else {
            pthread_mutex_lock(&signal_lock);
            latest_audio.valid = false;
            latest_audio.over_threshold = false;
            pthread_mutex_unlock(&signal_lock);
            sleep_ms(2000);
        }
    }

    return NULL;
}

bool motor_signal_init(void) {
    pthread_mutex_lock(&signal_lock);
    if (worker_running) {
        pthread_mutex_unlock(&signal_lock);
        return true;
    }
    worker_running = true;
    pthread_mutex_unlock(&signal_lock);

    if (pthread_create(&vib_thread, NULL, vibration_worker, NULL) != 0) {
        perror("motor_signal_init: failed to create vibration thread");
        motor_signal_cleanup();
        return false;
    }
    vib_thread_started = true;

    if (pthread_create(&mic_thread, NULL, microphone_worker, NULL) != 0) {
        perror("motor_signal_init: failed to create microphone thread");
        motor_signal_cleanup();
        return false;
    }
    mic_thread_started = true;

    return true;
}

VibrationReading motor_signal_get_vibration(void) {
    pthread_mutex_lock(&signal_lock);
    VibrationReading copy = latest_vib;
    pthread_mutex_unlock(&signal_lock);
    return copy;
}

AudioReading motor_signal_get_audio(void) {
    pthread_mutex_lock(&signal_lock);
    AudioReading copy = latest_audio;
    pthread_mutex_unlock(&signal_lock);
    return copy;
}

void motor_signal_cleanup(void) {
    pthread_mutex_lock(&signal_lock);
    worker_running = false;
    pthread_mutex_unlock(&signal_lock);

    if (vib_thread_started) {
        pthread_join(vib_thread, NULL);
        vib_thread_started = false;
    }
    if (mic_thread_started) {
        pthread_join(mic_thread, NULL);
        mic_thread_started = false;
    }
}