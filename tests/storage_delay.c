// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

/* Linux gameplay fixture. Pause only the worker staging the Quick Save. */
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int fsync(int fd) {
    int (*real_fsync)(int) = (int (*)(int))dlsym(RTLD_NEXT, "fsync");
    const char* gate = getenv("SA_TEST_STORAGE_GATE");
    if (gate && access(gate, F_OK) == 0) {
        char descriptor[32], path[PATH_MAX];
        const char suffix[] = "/4.mmsave.tmp";
        snprintf(descriptor, sizeof(descriptor), "/proc/self/fd/%d", fd);
        const ssize_t length = readlink(descriptor, path, sizeof(path));
        if (length >= (ssize_t)(sizeof(suffix) - 1) &&
            memcmp(path + length - (sizeof(suffix) - 1), suffix, sizeof(suffix) - 1) == 0) {
            char ready[PATH_MAX];
            if (snprintf(ready, sizeof(ready), "%s.ready", gate) < (int)sizeof(ready)) {
                const int marker = open(ready, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
                if (marker >= 0) {
                    close(marker);
                    while (access(gate, F_OK) == 0) {
                        usleep(10000);
                    }
                }
            }
        }
    }
    return real_fsync(fd);
}
