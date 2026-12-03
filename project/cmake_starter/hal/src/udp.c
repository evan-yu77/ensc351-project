#include "hal/udp.h"
#include "hal/sampler.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

void *udp_network_thread(void *arg) {
    (void)arg;

    int sockfd;
    struct sockaddr_in server_addr, client_addr;
    socklen_t addr_len = sizeof(client_addr);
    char buffer[256];

    if ((sockfd = socket(AF_INET, SOCK_DGRAM, 0)) < 0) {
        perror("socket creation failed");
        exit(EXIT_FAILURE);
    }

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;
    server_addr.sin_port = htons(UDP_SERVER_PORT);

    if (bind(sockfd, (const struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind failed");
        close(sockfd);
        exit(EXIT_FAILURE);
    }

    while (sharedData.is_running) {
        int n = recvfrom(sockfd, buffer, sizeof(buffer) - 1, 0,
                         (struct sockaddr *)&client_addr, &addr_len);
        if (n < 0) {
            perror("recvfrom failed");
            continue;
        }
        buffer[n] = '\0';

        char response[512];
        int duty = 0;
        char dir_str[16] = {0};
        float seconds = 0.0f;

        if (sscanf(buffer, "start %d %15s %f", &duty, dir_str, &seconds) == 3) {
            bool forward = (strcmp(dir_str, "forward") == 0);
            if (!forward && strcmp(dir_str, "reverse") != 0) {
                snprintf(response, sizeof(response),
                         "ERROR: Direction must be forward or reverse.\n");
            } else {
                char err[160] = {0};
                if (sampler_start_motor(duty, forward, seconds, err, sizeof(err))) {
                    snprintf(response, sizeof(response),
                             "OK: Motor START %s, %d%%, %.1fs\n", dir_str, duty, seconds);
                } else {
                    snprintf(response, sizeof(response), "ERROR: %s\n", err);
                }
            }
        } else if (strncmp(buffer, "stop", 4) == 0) {
            sampler_stop_motor("Manual stop");
            snprintf(response, sizeof(response), "OK: Motor stopped\n");
        } else if (strncmp(buffer, "reset", 5) == 0) {
            sampler_clear_fault();
            snprintf(response, sizeof(response), "OK: Fault cleared. System ready.\n");
        } else if (strncmp(buffer, "fault on", 8) == 0) {
            sampler_set_fault_detection(true);
            snprintf(response, sizeof(response), "OK: Fault detection enabled\n");
        } else if (strncmp(buffer, "fault off", 9) == 0) {
            sampler_set_fault_detection(false);
            snprintf(response, sizeof(response), "OK: Fault detection disabled\n");
        } else {
            if (strncmp(buffer, "? live", 6) == 0) {
                sampler_record_heartbeat();
            }

            SensorData snap = sampler_get_snapshot();
            snprintf(response, sizeof(response),
                     "Accel X: %d, Accel Y: %d, VibRMS: %.1f, MicRMS: %.1f, MicWarn: %d, "
                     "Voltage: %.2f, Current (mA): %.1f, Temp: %.1f, TempValid: %d, TempWarn: %d, "
                     "RPM: %d, EncHz: %.2f, Pulses: %ld, Running: %d, Speed: %d, "
                     "Dir: %s, Cont: %d, Rem: %.1f, Fault: %d\n",
                     snap.accel_x, snap.accel_y, snap.vib_rms,
                     snap.mic_rms, snap.mic_warning ? 1 : 0,
                     snap.voltage_v, snap.current_ma, snap.temp_c,
                     snap.temp_valid ? 1 : 0, snap.temp_warn ? 1 : 0,
                     snap.rpm, snap.encoder_hz, snap.encoder_pulses,
                     snap.motor_running ? 1 : 0, snap.motor_speed,
                     snap.motor_forward ? "forward" : "reverse",
                     snap.continuous_mode ? 1 : 0, snap.remaining_s,
                     snap.status);
        }

        sendto(sockfd, response, strlen(response), 0,
               (const struct sockaddr *)&client_addr, addr_len);
    }

    close(sockfd);
    return NULL;
}