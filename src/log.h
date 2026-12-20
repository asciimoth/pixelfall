#ifndef PIXELFALL_LOG_H
#define PIXELFALL_LOG_H

#include <stdbool.h>

typedef enum { LOG_DEBUG, LOG_INFO, LOG_WARN, LOG_ERROR, LOG_OFF } LogLevel;

// Resolve a case-insensitive name without changing the threshold. False if unknown.
bool log_parse_level(const char *name, LogLevel *result);

// Configure once before starting workers. Names are case insensitive, NULL selects info.
// An unknown name returns false and leaves the threshold unchanged.
bool log_set_level(const char *name);

// Check before preparing expensive log arguments.
bool log_enabled(LogLevel level);

// Write and flush one timestamped line to stdout. Omit the trailing newline.
// Levels below the threshold and LOG_OFF produce no output.
void log_write(LogLevel level, const char *format, ...) __attribute__((format(printf, 2, 3)));

#endif
