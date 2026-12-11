#include "cashier.h"

#include "roles.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int parse_cashier_number(
    const char *text,
    int *cashier_number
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

    if (value < FIRST_CASHIER_NUMBER ||
        value > MAX_CASHIERS) {
        return 0;
    }

    *cashier_number = (int)value;
    return 1;
}

int cashier_parse_invocation(
    int argc,
    char *argv[],
    int *cashier_number
)
{
    if (argv == NULL || cashier_number == NULL) {
        return -1;
    }

    if (argc < 2 || argv[1] == NULL ||
        strcmp(argv[1], "--role") != 0) {
        return 0;
    }

    if (argc < 3 || argv[2] == NULL ||
        strcmp(argv[2], "cashier") != 0) {
        return 0;
    }

    if (argc != 5 || argv[3] == NULL ||
        strcmp(argv[3], "--number") != 0 ||
        argv[4] == NULL) {
        fprintf(
            stderr,
            "Błąd kasy: wymagane jest użycie: "
            "--role cashier --number LICZBA.\n"
        );
        return -1;
    }

    if (!parse_cashier_number(argv[4], cashier_number)) {
        fprintf(
            stderr,
            "Błąd kasy: numer stanowiska musi być liczbą "
            "od %d do %d.\n",
            FIRST_CASHIER_NUMBER,
            MAX_CASHIERS
        );
        return -1;
    }

    return 1;
}

static int cashier_flush_output(void)
{
    int error_number;

    if (fflush(stdout) == EOF) {
        error_number = errno;
        errno = error_number;
        perror("Błąd systemowy fflush");
        fprintf(
            stderr,
            "Kasa: nie udało się przekazać komunikatów "
            "(errno=%d).\n",
            error_number
        );
        return 0;
    }

    return 1;
}

int cashier_run(int cashier_number)
{
    if (cashier_number < FIRST_CASHIER_NUMBER ||
        cashier_number > MAX_CASHIERS) {
        fprintf(
            stderr,
            "Błąd kasy: nieprawidłowy numer stanowiska.\n"
        );
        return EXIT_FAILURE;
    }

    printf(
        "Kasa %d: proces potomny rozpoczął procedurę stanowiska.\n",
        cashier_number
    );
    printf(
        "Kasa %d: sprawdzam gotowość do obsługi klientów.\n",
        cashier_number
    );
    printf(
        "Kasa %d: stanowisko jest gotowe do pracy.\n",
        cashier_number
    );

    if (!cashier_flush_output()) {
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
