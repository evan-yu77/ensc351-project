// Main program to build the application
// Has main(); does initialization and cleanup and perhaps some basic logic.

#define _POSIX_C_SOURCE 200809L

#include "hal/sampler.h"
#include "hal/udp.h"
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

static void handle_shutdown_signal(int sig) {
    (void)sig;
    sharedData.is_running = false;
}

int main(void) {
    struct sigaction sa;
    sa.sa_handler = handle_shutdown_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    sampler_init();

    pthread_t sampler_thread;
    pthread_t udp_thread;

    if (pthread_create(&sampler_thread, NULL, background_sampler, NULL) != 0) {
        perror("main: failed to start background_sampler");
        return 1;
    }

    if (pthread_create(&udp_thread, NULL, udp_network_thread, NULL) != 0) {
        perror("main: failed to start udp_network_thread");
        sharedData.is_running = false;
        pthread_join(sampler_thread, NULL);
        return 1;
    }

    printf("MFDS C HAL daemon running (UDP port %d). Press Ctrl+C to stop.\n", UDP_SERVER_PORT);

    // Wait for sampler to finish stopping the motor and releasing HAL resources
    pthread_join(sampler_thread, NULL);

    // Cancel UDP thread if it is blocked in recvfrom()
    pthread_cancel(udp_thread);
    pthread_join(udp_thread, NULL);

    printf("MFDS C HAL daemon exited cleanly.\n");
    return 0;
}