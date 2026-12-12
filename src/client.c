#include "client.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_client_number(
    const char *text,
    int *client_number
)
{
    char *end = NULL;
    long value;

    if (text == NULL || *text == '\0' || text[0] == '-') {
        return 0;
    }

    errno = 0;
    value = strtol(text, &end, 10);

    if (errno == ERANGE || end == text || *end != '\0') {
        return 0;
    }

    if (value < FIRST_CLIENT_NUMBER ||
        value > MAX_CLIENT_NUMBER) {
        return 0;
    }

    *client_number = (int)value;
    return 1;
}

int client_parse_invocation(
    int argc,
    char *argv[],
    int *client_number
)
{
    if (argv == NULL || client_number == NULL) {
        return -1;
    }

    if (argc < 2 || argv[1] == NULL ||
        strcmp(argv[1], "--role") != 0) {
        return 0;
    }

    if (argc < 3 || argv[2] == NULL ||
        strcmp(argv[2], "client") != 0) {
        return 0;
    }

    if (argc != 5 || argv[3] == NULL ||
        strcmp(argv[3], "--number") != 0 ||
        argv[4] == NULL) {
        fprintf(
            stderr,
            "Błąd klienta: wymagane jest użycie: "
            "--role client --number LICZBA.\n"
        );
        return -1;
    }

    if (!parse_client_number(argv[4], client_number)) {
        fprintf(
            stderr,
            "Błąd klienta: numer klienta musi być liczbą "
            "od %d do %d.\n",
            FIRST_CLIENT_NUMBER,
            MAX_CLIENT_NUMBER
        );
        return -1;
    }

    return 1;
}

static int client_flush_output(void)
{
    int error_number;

    if (fflush(stdout) == EOF) {
        error_number = errno;
        errno = error_number;
        perror("Błąd systemowy fflush");
        fprintf(
            stderr,
            "Klient: nie udało się przekazać komunikatów "
            "(errno=%d).\n",
            error_number
        );
        return 0;
    }

    return 1;
}

int client_run(int client_number)
{
    if (client_number < FIRST_CLIENT_NUMBER ||
        client_number > MAX_CLIENT_NUMBER) {
        fprintf(
            stderr,
            "Błąd klienta: nieprawidłowy numer klienta.\n"
        );
        return EXIT_FAILURE;
    }

    printf(
        "Klient %d: proces potomny rozpoczął procedurę wejścia "
        "do restauracji.\n",
        client_number
    );
    printf(
        "Klient %d: wykonuję początkową procedurę klienta.\n",
        client_number
    );
    printf(
        "Klient %d: początkowa procedura zakończyła się "
        "pomyślnie.\n",
        client_number
    );

    if (!client_flush_output()) {
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
