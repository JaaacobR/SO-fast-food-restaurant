#include "error.h"

#include <errno.h>
#include <unistd.h>

void error_report_system(
    const char *operation,
    const char *message
)
{
    int error_number = errno;

    if (operation == NULL || *operation == '\0') {
        operation = "Błąd systemowy";
    }

    if (message == NULL || *message == '\0') {
        message = "Wystąpił nieokreślony błąd systemowy.";
    }

    errno = error_number;
    perror(operation);

    fprintf(
        stderr,
        "%s Kod errno: %d.\n",
        message,
        error_number
    );
}

int error_flush_stream(
    FILE *stream,
    const char *message
)
{
    if (stream == NULL) {
        fprintf(
            stderr,
            "Błąd obsługi błędów: przekazano pusty strumień.\n"
        );
        return 0;
    }

    if (fflush(stream) == EOF) {
        error_report_system(
            "Błąd systemowy fflush",
            message
        );
        return 0;
    }

    return 1;
}

int error_close_fd(
    int file_descriptor,
    const char *message
)
{
    if (file_descriptor < 0) {
        fprintf(
            stderr,
            "Błąd obsługi błędów: próba zamknięcia nieprawidłowego "
            "deskryptora.\n"
        );
        return 0;
    }

    errno = 0;

    if (close(file_descriptor) == -1) {
        error_report_system(
            "Błąd systemowy close",
            message
        );
        return 0;
    }

    return 1;
}
