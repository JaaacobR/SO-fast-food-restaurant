#include "logger.h"

#include "error.h"
#include "shared_memory.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum {
    LOGGER_READ_BUFFER_SIZE = 4096
};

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

            error_report_system(
                "Błąd systemowy write",
                "Logger: nie udało się zapisać danych do pliku."
            );

            return 0;
        }

        if (result == 0) {
            errno = EIO;

            error_report_system(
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
    const char *log_file_path,
    const char *program_path
)
{
    SharedMemory shared_memory = {
        .segment_id = -1,
        .semaphore_id = -1,
        .message_queue_id = -1,
        .data = NULL
    };
    RestaurantSharedData snapshot;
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

    if (program_path == NULL || *program_path == '\0') {
        fprintf(
            stderr,
            "Błąd loggera: nieprawidłowa ścieżka programu.\n"
        );
        return EXIT_FAILURE;
    }

    if (!shared_memory_attach(program_path, &shared_memory)) {
        fprintf(
            stderr,
            "Logger: nie udało się dołączyć do pamięci współdzielonej.\n"
        );
        return EXIT_FAILURE;
    }

    if (!shared_memory_read_snapshot(&shared_memory, &snapshot)) {
        fprintf(
            stderr,
            "Logger: nie udało się odczytać wspólnego stanu restauracji.\n"
        );
        if (!shared_memory_detach(&shared_memory)) {
            fprintf(
                stderr,
                "Logger: nie udało się odłączyć pamięci po błędzie.\n"
            );
        }
        return EXIT_FAILURE;
    }

    errno = 0;
    log_file_descriptor = open(
        log_file_path,
        O_WRONLY | O_CREAT | O_TRUNC,
        0600
    );

    if (log_file_descriptor == -1) {
        error_report_system(
            "Błąd systemowy open",
            "Logger: nie udało się otworzyć pliku logu."
        );

        if (!shared_memory_detach(&shared_memory)) {
            return EXIT_FAILURE;
        }

        return EXIT_FAILURE;
    }

    printf(
        "Logger: rozpoczęto zapis zdarzeń do pliku '%s'.\n",
        log_file_path
    );
    printf(
        "Logger: odczytano wspólny numer aktualizacji stanu: %lu.\n",
        snapshot.update_number
    );

    if (!error_flush_stream(
            stdout,
            "Logger: nie udało się opróżnić bufora wyjścia."
        )) {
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

            error_report_system(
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

    if (!error_close_fd(
            log_file_descriptor,
            "Logger: nie udało się zamknąć pliku logu."
        )) {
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

    if (!error_flush_stream(
            stdout,
            "Logger: nie udało się opróżnić końcowego bufora wyjścia."
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (!shared_memory_detach(&shared_memory)) {
        simulation_result = EXIT_FAILURE;
    }

    return simulation_result;
}
