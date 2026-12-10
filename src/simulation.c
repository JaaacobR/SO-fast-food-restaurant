#include "simulation.h"

#include "roles.h"

#include <stdio.h>
#include <stdlib.h>

typedef enum {
    RESTAURANT_STATE_INITIALIZING = 0,
    RESTAURANT_STATE_OPEN,
    RESTAURANT_STATE_CLOSING,
    RESTAURANT_STATE_CLOSED
} RestaurantLifecycleState;

typedef struct {
    RestaurantLifecycleState lifecycle;
    int customers_inside;
    int completed_clients;
    int active_cashiers;
    int active_cook;
    int active_logger;
    int manager_active;
} RestaurantStatus;

static const char *lifecycle_state_name(RestaurantLifecycleState state)
{
    switch (state) {
        case RESTAURANT_STATE_INITIALIZING:
            return "inicjalizacja";

        case RESTAURANT_STATE_OPEN:
            return "otwarta";

        case RESTAURANT_STATE_CLOSING:
            return "zamykanie";

        case RESTAURANT_STATE_CLOSED:
            return "zamknięta";
    }

    return "nieznany";
}

static void manager_report_state(
    const RestaurantStatus *status,
    const RestaurantConfig *config
)
{
    printf("Kierownik: raport stanu restauracji.\n");
    printf(
        "  Etap cyklu życia: %s.\n",
        lifecycle_state_name(status->lifecycle)
    );
    printf(
        "  Klienci wewnątrz: %d/%d.\n",
        status->customers_inside,
        config->max_customers
    );
    printf(
        "  Zakończeni klienci: %d/%d.\n",
        status->completed_clients,
        config->client_count
    );
    printf(
        "  Aktywne role: kierownik=%d, kucharz=%d, kasy=%d, "
        "klienci=%d, logger=%d.\n",
        status->manager_active,
        status->active_cook,
        status->active_cashiers,
        status->customers_inside,
        status->active_logger
    );
}

int simulation_run(const RestaurantConfig *config)
{
    RestaurantStatus status = {
        .lifecycle = RESTAURANT_STATE_INITIALIZING,
        .customers_inside = 0,
        .completed_clients = 0,
        .active_cashiers = 0,
        .active_cook = 0,
        .active_logger = 0,
        .manager_active = 1
    };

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

    printf("Kierownik: rozpoczynam cykl życia restauracji.\n");
    manager_report_state(&status, config);

    roles_print_definitions();

    printf("Kierownik: otwieram restaurację.\n");
    status.lifecycle = RESTAURANT_STATE_OPEN;
    manager_report_state(&status, config);

    printf(
        "Kierownik: w tym etapie nie uruchamiam procesów potomnych. "
        "Zostaną dodane w kolejnych commitach.\n"
    );

    printf("Kierownik: rozpoczynam zamykanie restauracji.\n");
    status.lifecycle = RESTAURANT_STATE_CLOSING;
    manager_report_state(&status, config);

    printf("Kierownik: restauracja została zamknięta.\n");
    status.lifecycle = RESTAURANT_STATE_CLOSED;
    manager_report_state(&status, config);

    printf("Kierownik: prosta symulacja zakończyła się pomyślnie.\n");

    return EXIT_SUCCESS;
}
