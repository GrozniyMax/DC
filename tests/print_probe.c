#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

/* Отдельное открытие файла в каждом процессе: LOCK_NB выявляет пересечение print. */
void print(const char * s) {
    int fd = open("/tmp/pa5-cs.lock", O_CREAT | O_RDWR, 0600);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) != 0) {
        _exit(90);
    }
    struct timespec delay = {0, 1000000};
    nanosleep(&delay, NULL);
    fputs(s, stdout);
    fflush(stdout);
    flock(fd, LOCK_UN);
    close(fd);
}
