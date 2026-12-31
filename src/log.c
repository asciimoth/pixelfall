#define _POSIX_C_SOURCE 200809L

#include "log.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <strings.h>
#include <time.h>

static const char *const names[] = {"DEBUG", "INFO", "WARN", "ERROR", "OFF"};
static LogLevel minimum = LOG_INFO;

bool log_parse_level(const char *name, LogLevel *result) {
    for (LogLevel level = LOG_DEBUG; level <= LOG_OFF; ++level) {
        if (!strcasecmp(name, names[level])) {
            *result = level;
            return true;
        }
    }
    return false;
}

bool log_set_level(const char *name) {
    return log_parse_level(name ? name : names[LOG_INFO], &minimum);
}

bool log_enabled(LogLevel level) {
    return level >= minimum && level < LOG_OFF;
}

void log_write(LogLevel level, const char *format, ...) {
    if (!log_enabled(level))
        return;

    int saved_errno = errno;
#ifdef _WIN32
    _lock_file(stdout);
#else
    flockfile(stdout);
#endif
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
#ifdef _WIN32
    _unlock_file(stdout);
#else
    funlockfile(stdout);
#endif
    errno = saved_errno;
}
