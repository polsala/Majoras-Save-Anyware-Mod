// SPDX-FileCopyrightText: 2026 PSala
// SPDX-License-Identifier: GPL-3.0-only

/* Linux gameplay fixture. Pause only the worker accessing the Quick Save. */
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void wait_for_gate(int fd, const char* operation, const char* suffix) {
    const char* base = getenv("SA_TEST_STORAGE_GATE");
    char gate[PATH_MAX], ready[PATH_MAX], descriptor[32], path[PATH_MAX];
    if (!base || snprintf(gate, sizeof(gate), "%s-%s", base, operation) >= (int)sizeof(gate) ||
        access(gate, F_OK) != 0) {
        return;
    }
    snprintf(descriptor, sizeof(descriptor), "/proc/self/fd/%d", fd);
    const ssize_t length = readlink(descriptor, path, sizeof(path));
    const size_t suffix_size = strlen(suffix);
    if (length < (ssize_t)suffix_size || memcmp(path + length - suffix_size, suffix, suffix_size) != 0 ||
        snprintf(ready, sizeof(ready), "%s.ready", gate) >= (int)sizeof(ready)) {
        return;
    }
    const int marker = open(ready, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    if (marker >= 0) {
        close(marker);
        while (access(gate, F_OK) == 0) {
            usleep(10000);
        }
    }
}

int fsync(int fd) {
    int (*real_fsync)(int) = (int (*)(int))dlsym(RTLD_NEXT, "fsync");
    wait_for_gate(fd, "write", "/4.mmsave.tmp");
    return real_fsync(fd);
}

size_t fread(void* data, size_t size, size_t count, FILE* file) {
    size_t (*real_fread)(void*, size_t, size_t, FILE*) = dlsym(RTLD_NEXT, "fread");
    wait_for_gate(fileno(file), "read", "/4.mmsave");
    return real_fread(data, size, count, file);
}
