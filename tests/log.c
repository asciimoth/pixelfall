#define _POSIX_C_SOURCE 200809L

#include "log.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static void check_line(FILE *file, const char *expected) {
    char line[128];
    char *result = fgets(line, sizeof line, file);
    assert(result);
    const char pattern[] = "0000-00-00T00:00:00.000Z ";
    for (size_t i = 0; pattern[i]; ++i)
        assert(pattern[i] == '0' ? isdigit((unsigned char)line[i]) : line[i] == pattern[i]);
    assert(!strcmp(line + sizeof pattern - 1, expected));
}

static void set_level(const char *name, bool valid) {
    bool ok = log_set_level(name);
    assert(ok == valid);
}

int main(void) {
    FILE *file = tmpfile();
    assert(file);
    int fd = dup2(fileno(file), STDOUT_FILENO);
    assert(fd == STDOUT_FILENO);

    log_write(LOG_DEBUG, "hidden");
    errno = ENOENT;
    log_write(LOG_INFO, "player %d %s", 2, "joined");
    assert(errno == ENOENT);
    set_level("DeBuG", true);
    log_write(LOG_DEBUG, "detail");
    set_level("warn", true);
    set_level("warning!", false);
    set_level("", false);
    log_write(LOG_INFO, "hidden");
    log_write(LOG_WARN, "late");
    log_write(LOG_ERROR, "failed");
    set_level("error", true);
    log_write(LOG_WARN, "hidden");
    log_write(LOG_ERROR, "retry");
    set_level("off", true);
    log_write(LOG_ERROR, "hidden");
    set_level(NULL, true);
    log_write(LOG_DEBUG, "hidden");
    log_write(LOG_INFO, "default");

    // Read without flushing stdout to check that redirected logs are immediately visible.
    rewind(file);
    check_line(file, "INFO player 2 joined\n");
    check_line(file, "DEBUG detail\n");
    check_line(file, "WARN late\n");
    check_line(file, "ERROR failed\n");
    check_line(file, "ERROR retry\n");
    check_line(file, "INFO default\n");
    int end = fgetc(file);
    int error = ferror(file);
    assert(end == EOF && !error);
    fclose(file);
    return 0;
}
