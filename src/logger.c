#include "logger.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    LOGGER_READ_BUFFER_SIZE = 4096
};

static void report_logger_error(
    const char *operation,
    const char *message
)
{
    int error_number = errno;

    errno = error_number;
    perror(operation);

    fprintf(
        stderr,
        "%s Kod errno: %d.\n",
        message,
        error_number
    );
}

static int logger_flush_output(void)
{
    int error_number;

    if (fflush(stdout) == EOF) {
        error_number = errno;
        errno = error_number;
        perror("Błąd systemowy fflush");

        fprintf(
            stderr,
            "Logger: nie udało się opróżnić bufora wyjścia "
            "(errno=%d).\n",
            error_number
        );

        return 0;
    }

    return 1;
}

static int logger_write_all(
    int file_descriptor,
    const char *buffer,
    size_t buffer_size
)
{
    size_t written_bytes = 0;

    while (written_bytes < buffer_size) {
        ssize_t result;

        errno = 0;
        result = write(
            file_descriptor,
            buffer + written_bytes,
            buffer_size - written_bytes
        );

        if (result < 0) {
            int error_number = errno;

            if (error_number == EINTR) {
                continue;
            }

            errno = error_number;

            report_logger_error(
                "Błąd systemowy write",
                "Logger: nie udało się zapisać danych do pliku."
            );

            return 0;
        }

        if (result == 0) {
            errno = EIO;

            report_logger_error(
                "Błąd systemowy write",
                "Logger: zapis zwrócił zero bajtów."
            );

            return 0;
        }

        written_bytes += (size_t)result;
    }

    return 1;
}

int logger_parse_invocation(
    int argc,
    char *argv[]
)
{
    if (argv == NULL) {
        return -1;
    }

    if (argc < 2 || argv[1] == NULL ||
        strcmp(argv[1], "--role") != 0) {
        return 0;
    }

    if (argc < 3 || argv[2] == NULL ||
        strcmp(argv[2], "logger") != 0) {
        return 0;
    }

    if (argc != 3) {
        fprintf(
            stderr,
            "Błąd loggera: wymagane jest użycie: "
            "--role logger.\n"
        );

        return -1;
    }

    return 1;
}

int logger_send_event(
    int output_fd,
    const char *event
)
{
    char line[LOGGER_MAX_EVENT_LENGTH];
    int written_characters;

    if (output_fd < 0) {
        fprintf(
            stderr,
            "Błąd loggera: nieprawidłowy deskryptor potoku.\n"
        );

        return 0;
    }

    if (event == NULL || *event == '\0') {
        fprintf(
            stderr,
            "Błąd loggera: nie można wysłać pustego zdarzenia.\n"
        );

        return 0;
    }

    written_characters = snprintf(
        line,
        sizeof(line),
        "%s\n",
        event
    );

    if (written_characters < 0 ||
        written_characters >= (int)sizeof(line)) {
        fprintf(
            stderr,
            "Błąd loggera: zdarzenie jest zbyt długie.\n"
        );

        return 0;
    }

    return logger_write_all(
        output_fd,
        line,
        (size_t)written_characters
    );
}

int logger_run(
    const char *log_file_path
)
{
    int log_file_descriptor;
    int simulation_result = EXIT_SUCCESS;
    char buffer[LOGGER_READ_BUFFER_SIZE];

    if (log_file_path == NULL || *log_file_path == '\0') {
        fprintf(
            stderr,
            "Błąd loggera: nieprawidłowa ścieżka pliku logu.\n"
        );

        return EXIT_FAILURE;
    }

    errno = 0;
    log_file_descriptor = open(
        log_file_path,
        O_WRONLY | O_CREAT | O_TRUNC,
        0600
    );

    if (log_file_descriptor == -1) {
        report_logger_error(
            "Błąd systemowy open",
            "Logger: nie udało się otworzyć pliku logu."
        );

        return EXIT_FAILURE;
    }

    printf(
        "Logger: rozpoczęto zapis zdarzeń do pliku '%s'.\n",
        log_file_path
    );

    if (!logger_flush_output()) {
        simulation_result = EXIT_FAILURE;
    }

    while (simulation_result == EXIT_SUCCESS) {
        ssize_t read_bytes;

        errno = 0;
        read_bytes = read(
            STDIN_FILENO,
            buffer,
            sizeof(buffer)
        );

        if (read_bytes < 0) {
            int error_number = errno;

            if (error_number == EINTR) {
                continue;
            }

            errno = error_number;

            report_logger_error(
                "Błąd systemowy read",
                "Logger: nie udało się odczytać zdarzenia z potoku."
            );

            simulation_result = EXIT_FAILURE;
            break;
        }

        if (read_bytes == 0) {
            break;
        }

        if (!logger_write_all(
                log_file_descriptor,
                buffer,
                (size_t)read_bytes
            )) {
            simulation_result = EXIT_FAILURE;
            break;
        }
    }

    errno = 0;

    if (close(log_file_descriptor) == -1) {
        report_logger_error(
            "Błąd systemowy close",
            "Logger: nie udało się zamknąć pliku logu."
        );

        simulation_result = EXIT_FAILURE;
    }

    if (simulation_result == EXIT_SUCCESS) {
        printf(
            "Logger: zakończono zapis zdarzeń pomyślnie.\n"
        );
    } else {
        fprintf(
            stderr,
            "Logger: zapis zdarzeń zakończył się błędem.\n"
        );
    }

    if (!logger_flush_output()) {
        simulation_result = EXIT_FAILURE;
    }

    return simulation_result;
}
