#include "cook.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static int cook_flush_output(void)
{
    int error_number;

    if (fflush(stdout) == EOF) {
        error_number = errno;
        errno = error_number;
        perror("Błąd systemowy fflush");
        fprintf(
            stderr,
            "Kucharz: nie udało się przekazać komunikatów "
            "(errno=%d).\n",
            error_number
        );
        return 0;
    }

    return 1;
}

int cook_run(void)
{
    printf("Kucharz: proces potomny rozpoczął procedurę początkową.\n");
    printf("Kucharz: sprawdzam gotowość stanowiska kuchennego.\n");
    printf(
        "Kucharz: procedura początkowa zakończyła się pomyślnie.\n"
    );

    if (!cook_flush_output()) {
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
