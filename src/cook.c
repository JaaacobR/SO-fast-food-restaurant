#include "cook.h"

#include "error.h"
#include "shared_memory.h"

#include <stdio.h>
#include <stdlib.h>

int cook_run(const char *program_path)
{
    SharedMemory shared_memory = {
        .segment_id = -1,
        .data = NULL
    };
    int procedure_result = EXIT_SUCCESS;

    if (program_path == NULL || *program_path == '\0') {
        fprintf(
            stderr,
            "Błąd kucharza: nieprawidłowa ścieżka programu.\n"
        );
        return EXIT_FAILURE;
    }

    if (!shared_memory_attach(program_path, &shared_memory)) {
        fprintf(
            stderr,
            "Kucharz: nie udało się dołączyć do pamięci współdzielonej.\n"
        );
        return EXIT_FAILURE;
    }

    printf("Kucharz: proces potomny rozpoczął procedurę początkową.\n");
    printf(
        "Kucharz: odczytano wspólną konfigurację, pojemność P1 wynosi %d.\n",
        shared_memory.data->config.container_capacity[0]
    );
    printf("Kucharz: sprawdzam gotowość stanowiska kuchennego.\n");
    printf(
        "Kucharz: procedura początkowa zakończyła się pomyślnie.\n"
    );

    if (!error_flush_stream(
            stdout,
            "Kucharz: nie udało się przekazać komunikatów."
        )) {
        procedure_result = EXIT_FAILURE;
    }

    if (!shared_memory_detach(&shared_memory)) {
        procedure_result = EXIT_FAILURE;
    }

    return procedure_result;
}
