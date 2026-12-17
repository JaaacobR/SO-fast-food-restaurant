#ifndef FASTFOOD_LOGGER_H
#define FASTFOOD_LOGGER_H

#define LOGGER_DEFAULT_FILE_PATH "build/zdarzenia.log"
#define LOGGER_MAX_EVENT_LENGTH 1024

int logger_parse_invocation(
    int argc,
    char *argv[]
);

int logger_run(
    const char *log_file_path,
    const char *program_path
);

int logger_send_event(
    int output_fd,
    const char *event
);

#endif
