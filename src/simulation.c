#include "simulation.h"

#include "manager.h"

#include <stdio.h>
#include <stdlib.h>

int simulation_run(
    const RestaurantConfig *config,
    char *program_path
)
{
    if (config == NULL) {
        fprintf(
            stderr,
            "Błąd symulacji: nie przekazano konfiguracji restauracji.\n"
        );
        return EXIT_FAILURE;
    }

    if (config->simulation_mode != SIMULATION_MODE_TEST) {
        fprintf(
            stderr,
            "Błąd symulacji: wybrano nieobsługiwany tryb.\n"
        );
        return EXIT_FAILURE;
    }

    return manager_run(config, program_path);
}
