#include "cook.h"

#include "error.h"

#include <stdio.h>
#include <stdlib.h>

int cook_run(void)
{
    printf("Kucharz: proces potomny rozpoczął procedurę początkową.\n");
    printf("Kucharz: sprawdzam gotowość stanowiska kuchennego.\n");
    printf(
        "Kucharz: procedura początkowa zakończyła się pomyślnie.\n"
    );

    if (!error_flush_stream(
            stdout,
            "Kucharz: nie udało się przekazać komunikatów."
        )) {
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
