#include "cook.h"

#include "error.h"
#include "shared_memory.h"

#include <stdio.h>
#include <stdlib.h>

enum {
    MIN_PRODUCTION_ATTEMPTS = MENU_ITEM_COUNT,
    MAX_PRODUCTION_ATTEMPTS = MENU_ITEM_COUNT * 3
};

static const char *cook_product_name(
    int product_index
)
{
    static const char *const product_names[MENU_ITEM_COUNT] = {
        "D1", "D2", "D3", "D4", "D5", "D6",
        "N1", "N2", "N3"
    };

    if (product_index < 0 || product_index >= MENU_ITEM_COUNT) {
        return "nieznany";
    }

    return product_names[product_index];
}

int cook_run(const char *program_path)
{
    SharedMemory shared_memory = {
        .segment_id = -1,
        .semaphore_id = -1,
        .message_queue_id = -1,
        .data = NULL
    };
    RestaurantSharedData snapshot;
    int procedure_result = EXIT_SUCCESS;
    int production_attempts;
    int attempt;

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

    if (!shared_memory_read_snapshot(&shared_memory, &snapshot)) {
        fprintf(
            stderr,
            "Kucharz: nie udało się odczytać wspólnego stanu restauracji.\n"
        );
        if (!shared_memory_detach(&shared_memory)) {
            fprintf(
                stderr,
                "Kucharz: nie udało się odłączyć pamięci po błędzie.\n"
            );
        }
        return EXIT_FAILURE;
    }

    printf("Kucharz: proces potomny rozpoczął procedurę początkową.\n");
    printf(
        "Kucharz: odczytano wspólną konfigurację, pojemność P1 wynosi %d.\n",
        snapshot.containers.maximum_capacity[0]
    );
    printf("Kucharz: sprawdzam gotowość stanowiska kuchennego.\n");
    printf(
        "Kucharz: procedura początkowa zakończyła się pomyślnie.\n"
    );

    srand(snapshot.config.random_seed);
    production_attempts = MIN_PRODUCTION_ATTEMPTS +
        rand() % (MAX_PRODUCTION_ATTEMPTS - MIN_PRODUCTION_ATTEMPTS + 1);

    printf(
        "Kucharz: rozpoczynam losową produkcję, liczba prób: %d.\n",
        production_attempts
    );

    for (attempt = 0; attempt < production_attempts; attempt++) {
        int product_index = rand() % MENU_ITEM_COUNT;
        SharedMemoryProductionResult production_result;

        production_result = shared_memory_produce_product(
            &shared_memory,
            product_index
        );

        if (production_result == SHARED_MEMORY_PRODUCTION_ERROR) {
            procedure_result = EXIT_FAILURE;
            break;
        }

        if (production_result == SHARED_MEMORY_PRODUCTION_FULL) {
            printf(
                "Kucharz: pojemnik P%d (%s) jest pełny; pomijam "
                "produkcję.\n",
                product_index + 1,
                cook_product_name(product_index)
            );
            continue;
        }

        if (!shared_memory_read_snapshot(
                &shared_memory,
                &snapshot
            )) {
            procedure_result = EXIT_FAILURE;
            break;
        }

        printf(
            "Kucharz: wyprodukowano %s i odłożono do P%d; stan %d/%d.\n",
            cook_product_name(product_index),
            product_index + 1,
            snapshot.containers.current_stock[product_index],
            snapshot.containers.maximum_capacity[product_index]
        );
    }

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
