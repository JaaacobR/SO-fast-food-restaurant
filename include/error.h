#ifndef FASTFOOD_ERROR_H
#define FASTFOOD_ERROR_H

#include <stdio.h>

void error_report_system(
    const char *operation,
    const char *message
);

int error_flush_stream(
    FILE *stream,
    const char *message
);

int error_close_fd(
    int file_descriptor,
    const char *message
);

#endif
