#include "hal/temp_sensor.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>

#define W1_DEVICES_DIR "/sys/bus/w1/devices"

bool temp_sensor_read(float *temp_c) {
    if (temp_c == NULL) {
        return false;
    }
    *temp_c = NAN;

    DIR *dir = opendir(W1_DEVICES_DIR);
    if (dir == NULL) {
        return false;
    }

    struct dirent *entry = NULL;
    char path[512];

    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.') {
            continue;
        }

        int written = snprintf(path, sizeof(path),
                               W1_DEVICES_DIR "/%s/temperature",
                               entry->d_name);
        if (written < 0 || (size_t)written >= sizeof(path)) {
            continue;
        }

        FILE *f = fopen(path, "r");
        if (f == NULL) {
            continue;
        }

        double millideg = 0.0;
        if (fscanf(f, "%lf", &millideg) == 1) {
            fclose(f);
            closedir(dir);
            *temp_c = (float)(millideg / 1000.0);
            return true;
        }

        fclose(f);
    }

    closedir(dir);
    return false;
}