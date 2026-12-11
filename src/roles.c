#include "roles.h"

#include <stdio.h>

static const ProcessRoleDefinition ROLE_DEFINITIONS[PROCESS_ROLE_COUNT] = {
    {
        PROCESS_ROLE_MANAGER,
        "kierownik",
        "Kierownik",
        "nadzoruje przebieg symulacji"
    },
    {
        PROCESS_ROLE_COOK,
        "kucharz",
        "Kucharz",
        "przygotowuje produkty"
    },
    {
        PROCESS_ROLE_CASHIER,
        "kasa",
        "Kasa",
        "przyjmuje zamówienia i obsługuje płatności"
    },
    {
        PROCESS_ROLE_CLIENT,
        "klient",
        "Klient",
        "składa zamówienie i odbiera zakup"
    },
    {
        PROCESS_ROLE_LOGGER,
        "logger",
        "Logger",
        "zapisuje zdarzenia symulacji"
    }
};

const ProcessRoleDefinition *roles_get_definition(ProcessRole role)
{
    if (role < 0 || role >= PROCESS_ROLE_COUNT) {
        return NULL;
    }

    return &ROLE_DEFINITIONS[role];
}

void roles_print_definitions(void)
{
    int index;

    printf("Zdefiniowane role procesów:\n");

    for (index = 0; index < PROCESS_ROLE_COUNT; index++) {
        const ProcessRoleDefinition *definition =
            roles_get_definition((ProcessRole)index);

        printf(
            "  %s (%s): %s.\n",
            definition->display_name,
            definition->identifier,
            definition->description
        );
    }

    printf(
        "Minimalna liczba niezależnych kas: %d.\n",
        MIN_CASHIERS
    );
    printf(
        "Maksymalna liczba niezależnych kas: %d.\n",
        MAX_CASHIERS
    );
}
