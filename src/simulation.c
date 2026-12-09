#include "simulation.h"

#include "roles.h"

#include <stdio.h>
#include <stdlib.h>

int simulation_run(const RestaurantConfig *config)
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

    printf("Uruchamianie trybu symulacji: testowy.\n");
    roles_print_definitions();
    printf(
        "Tryb testowy sprawdza konfigurację i definicje ról.\n"
    );
    printf(
        "Procesy potomne nie są jeszcze uruchamiane na tym etapie.\n"
    );
    printf("Symulacja testowa zakończyła się pomyślnie.\n");

    return EXIT_SUCCESS;
}
