#define _POSIX_C_SOURCE 200809L

#include "log.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <strings.h>
#include <time.h>

static const char *const names[] = {"DEBUG", "INFO", "WARN", "ERROR", "OFF"};
static LogLevel minimum = LOG_INFO;

bool log_set_level(const char *name) {
    if (!name)
        name = names[LOG_INFO];
    for (LogLevel level = LOG_DEBUG; level <= LOG_OFF; ++level) {
        if (!strcasecmp(name, names[level])) {
            minimum = level;
            return true;
        }
    }
    return false;
}

void log_write(LogLevel level, const char *format, ...) {
    if (level < minimum || level >= LOG_OFF)
        return;

    int saved_errno = errno;
    flockfile(stdout);
    struct timespec now;
    struct tm utc;
    char stamp[32];
    if (clock_gettime(CLOCK_REALTIME, &now) == 0 && gmtime_r(&now.tv_sec, &utc) &&
        strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%S", &utc))
        printf("%s.%03ldZ ", stamp, now.tv_nsec / 1000000);
    else
        fputs("unknown-time ", stdout);
    printf("%s ", names[level]);
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    putchar('\n');
    fflush(stdout);
    funlockfile(stdout);
    errno = saved_errno;
}
