#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    MIN_CAPACITY = 1,
    MAX_CAPACITY = 200,
    MIN_CLIENT_COUNT = 1,
    MAX_CLIENT_COUNT = 1000,
    MIN_CONTAINER_CAPACITY = 1,
    MAX_CONTAINER_CAPACITY = 1000,
    MAX_PRICE_CENTS = 99999
};

static const char *const MENU_ITEM_NAMES[MENU_ITEM_COUNT] = {
    "D1", "D2", "D3", "D4", "D5", "D6", "N1", "N2", "N3"
};

static const int DEFAULT_PRICES[MENU_ITEM_COUNT] = {
    1599, 1749, 1999, 1449, 2199, 1899, 599, 699, 799
};

static const int DEFAULT_CONTAINER_CAPACITIES[MENU_ITEM_COUNT] = {
    12, 10, 8, 12, 6, 9, 20, 20, 16
};

static void print_usage(const char *program_name)
{
    printf("Sposób użycia: %s [opcje]\n", program_name);
    printf("\n");
    printf("Opcje:\n");
    printf("  --help                         Wyświetla tę pomoc.\n");
    printf("  --mode TRYB                   Ustawia tryb symulacji: test.\n");
    printf("  --open-hour GODZINA            Godzina otwarcia, od 0 do 23.\n");
    printf("  --close-hour GODZINA           Godzina zamknięcia, od 1 do 24.\n");
    printf("  --capacity LICZBA              Maksymalna liczba klientów w lokalu, od 1 do 200.\n");
    printf("  --clients LICZBA               Łączna liczba symulowanych klientów, od 1 do 1000.\n");
    printf("  --seed LICZBA                  Ziarno generatora pseudolosowego.\n");
    printf("  --price PRODUKT CENA           Ustawia cenę, np. --price D1 15.99.\n");
    printf("  --container ID LICZBA          Ustawia pojemność, np. --container P1 12.\n");
    printf("\n");
    printf("Produkty: D1, D2, D3, D4, D5, D6, N1, N2, N3.\n");
    printf("Pojemniki: P1, P2, P3, P4, P5, P6, P7, P8, P9.\n");
    printf("W cenach używaj kropki jako separatora dziesiętnego.\n");
}

static int parse_bounded_int(
    const char *text,
    int minimum,
    int maximum,
    int *result
)
{
    char *end = NULL;
    long value;

    if (text == NULL || *text == '\0' ||
        isspace((unsigned char)text[0])) {
        return 0;
    }

    errno = 0;
    value = strtol(text, &end, 10);

    if (errno == ERANGE || end == text || *end != '\0') {
        return 0;
    }

    if (value < minimum || value > maximum) {
        return 0;
    }

    *result = (int)value;
    return 1;
}

static int parse_seed(const char *text, unsigned int *result)
{
    char *end = NULL;
    unsigned long value;

    if (text == NULL || *text == '\0' ||
        text[0] == '-' ||
        isspace((unsigned char)text[0])) {
        return 0;
    }

    errno = 0;
    value = strtoul(text, &end, 10);

    if (errno == ERANGE || end == text || *end != '\0') {
        return 0;
    }

    if (value > UINT_MAX) {
        return 0;
    }

    *result = (unsigned int)value;
    return 1;
}

static int parse_price_cents(const char *text, int *result)
{
    const char *cursor = text;
    int whole = 0;
    int fractional = 0;
    int fractional_digits = 0;
    int cents;
    size_t whole_digits = 0;

    if (text == NULL || *text == '\0') {
        return 0;
    }

    while (isdigit((unsigned char)*cursor)) {
        if (whole_digits >= 3) {
            return 0;
        }

        whole = whole * 10 + (*cursor - '0');
        whole_digits++;
        cursor++;
    }

    if (cursor == text) {
        return 0;
    }

    if (*cursor == '.') {
        cursor++;

        while (isdigit((unsigned char)*cursor)) {
            if (fractional_digits == 2) {
                return 0;
            }

            fractional = fractional * 10 + (*cursor - '0');
            fractional_digits++;
            cursor++;
        }

        if (fractional_digits == 0) {
            return 0;
        }
    }

    if (*cursor != '\0') {
        return 0;
    }

    if (fractional_digits == 1) {
        fractional *= 10;
    }

    cents = whole * 100 + fractional;

    if (cents < 1 || cents > MAX_PRICE_CENTS) {
        return 0;
    }

    *result = cents;
    return 1;
}

static int menu_item_index(const char *name)
{
    int index;

    for (index = 0; index < MENU_ITEM_COUNT; index++) {
        if (strcmp(name, MENU_ITEM_NAMES[index]) == 0) {
            return index;
        }
    }

    return -1;
}

static int container_index(const char *name)
{
    if (name == NULL || strlen(name) != 2 || name[0] != 'P') {
        return -1;
    }

    if (name[1] < '1' || name[1] > '9') {
        return -1;
    }

    return name[1] - '1';
}

static const char *next_option_value(
    int argc,
    char *argv[],
    int *index,
    const char *option
)
{
    if (*index + 1 >= argc) {
        fprintf(
            stderr,
            "Błąd konfiguracji: opcja %s wymaga wartości.\n",
            option
        );
        return NULL;
    }

    (*index)++;
    return argv[*index];
}

static void print_invalid_value(
    const char *option,
    const char *value,
    const char *expected
)
{
    fprintf(
        stderr,
        "Błąd konfiguracji: nieprawidłowa wartość '%s' dla opcji %s. "
        "Oczekiwano: %s.\n",
        value,
        option,
        expected
    );
}

void config_set_defaults(RestaurantConfig *config)
{
    int index;

    config->open_hour = 8;
    config->close_hour = 22;
    config->max_customers = 30;
    config->client_count = 100;
    config->random_seed = 12345U;
    config->simulation_mode = SIMULATION_MODE_TEST;

    for (index = 0; index < MENU_ITEM_COUNT; index++) {
        config->price_cents[index] = DEFAULT_PRICES[index];
        config->container_capacity[index] =
            DEFAULT_CONTAINER_CAPACITIES[index];
    }
}

ConfigParseResult config_parse_arguments(
    RestaurantConfig *config,
    int argc,
    char *argv[]
)
{
    int index;

    for (index = 1; index < argc; index++) {
        const char *option = argv[index];
        const char *value;

        if (strcmp(option, "--help") == 0) {
            print_usage(argv[0]);
            return CONFIG_PARSE_HELP_REQUESTED;
        }

        if (strcmp(option, "--mode") == 0) {
            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            if (strcmp(value, "test") != 0) {
                print_invalid_value(
                    option,
                    value,
                    "wartość test"
                );
                return CONFIG_PARSE_ERROR;
            }

            config->simulation_mode = SIMULATION_MODE_TEST;
            continue;
        }

        if (strcmp(option, "--open-hour") == 0) {
            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            if (!parse_bounded_int(
                    value,
                    0,
                    23,
                    &config->open_hour
                )) {
                print_invalid_value(
                    option,
                    value,
                    "liczbę całkowitą od 0 do 23"
                );
                return CONFIG_PARSE_ERROR;
            }

            continue;
        }

        if (strcmp(option, "--close-hour") == 0) {
            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            if (!parse_bounded_int(
                    value,
                    1,
                    24,
                    &config->close_hour
                )) {
                print_invalid_value(
                    option,
                    value,
                    "liczbę całkowitą od 1 do 24"
                );
                return CONFIG_PARSE_ERROR;
            }

            continue;
        }

        if (strcmp(option, "--capacity") == 0) {
            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            if (!parse_bounded_int(
                    value,
                    MIN_CAPACITY,
                    MAX_CAPACITY,
                    &config->max_customers
                )) {
                print_invalid_value(
                    option,
                    value,
                    "liczbę całkowitą od 1 do 200"
                );
                return CONFIG_PARSE_ERROR;
            }

            continue;
        }

        if (strcmp(option, "--clients") == 0) {
            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            if (!parse_bounded_int(
                    value,
                    MIN_CLIENT_COUNT,
                    MAX_CLIENT_COUNT,
                    &config->client_count
                )) {
                print_invalid_value(
                    option,
                    value,
                    "liczbę całkowitą od 1 do 1000"
                );
                return CONFIG_PARSE_ERROR;
            }

            continue;
        }

        if (strcmp(option, "--seed") == 0) {
            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            if (!parse_seed(value, &config->random_seed)) {
                print_invalid_value(
                    option,
                    value,
                    "nieujemną liczbę całkowitą od 0 do UINT_MAX"
                );
                return CONFIG_PARSE_ERROR;
            }

            continue;
        }

        if (strcmp(option, "--price") == 0) {
            const char *item_name;
            int item_index;
            int price_cents;

            item_name = next_option_value(argc, argv, &index, option);

            if (item_name == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            item_index = menu_item_index(item_name);

            if (item_index < 0) {
                print_invalid_value(
                    option,
                    item_name,
                    "jedną z wartości: D1, D2, D3, D4, D5, D6, N1, N2, N3"
                );
                return CONFIG_PARSE_ERROR;
            }

            if (!parse_price_cents(value, &price_cents)) {
                print_invalid_value(
                    option,
                    value,
                    "cenę od 0.01 do 999.99"
                );
                return CONFIG_PARSE_ERROR;
            }

            config->price_cents[item_index] = price_cents;
            continue;
        }

        if (strcmp(option, "--container") == 0) {
            const char *container_name;
            int item_index;
            int capacity;

            container_name = next_option_value(argc, argv, &index, option);

            if (container_name == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            value = next_option_value(argc, argv, &index, option);

            if (value == NULL) {
                return CONFIG_PARSE_ERROR;
            }

            item_index = container_index(container_name);

            if (item_index < 0) {
                print_invalid_value(
                    option,
                    container_name,
                    "jedną z wartości: P1, P2, P3, P4, P5, P6, P7, P8, P9"
                );
                return CONFIG_PARSE_ERROR;
            }

            if (!parse_bounded_int(
                    value,
                    MIN_CONTAINER_CAPACITY,
                    MAX_CONTAINER_CAPACITY,
                    &capacity
                )) {
                print_invalid_value(
                    option,
                    value,
                    "liczbę całkowitą od 1 do 1000"
                );
                return CONFIG_PARSE_ERROR;
            }

            config->container_capacity[item_index] = capacity;
            continue;
        }

        fprintf(
            stderr,
            "Błąd konfiguracji: nieznana opcja '%s'.\n",
            option
        );
        fprintf(
            stderr,
            "Użyj --help, aby wyświetlić dostępne opcje.\n"
        );
        return CONFIG_PARSE_ERROR;
    }

    if (config->close_hour <= config->open_hour) {
        fprintf(
            stderr,
            "Błąd konfiguracji: wartość --close-hour musi być większa "
            "niż --open-hour.\n"
        );
        return CONFIG_PARSE_ERROR;
    }

    return CONFIG_PARSE_OK;
}

const char *config_simulation_mode_name(SimulationMode mode)
{
    if (mode == SIMULATION_MODE_TEST) {
        return "testowy";
    }

    return "nieznany";
}

void config_print(const RestaurantConfig *config)
{
    int index;

    printf("Zweryfikowana konfiguracja restauracji:\n");
    printf(
        "Godziny otwarcia: %02d:00-%02d:00\n",
        config->open_hour,
        config->close_hour
    );
    printf(
        "Maksymalna liczba klientów w lokalu: %d\n",
        config->max_customers
    );
    printf(
        "Łączna liczba symulowanych klientów: %d\n",
        config->client_count
    );
    printf(
        "Ziarno generatora pseudolosowego: %u\n",
        config->random_seed
    );
    printf(
        "Tryb symulacji: %s\n",
        config_simulation_mode_name(config->simulation_mode)
    );
    printf("Menu i pojemności pojemników:\n");

    for (index = 0; index < MENU_ITEM_COUNT; index++) {
        printf(
            "  %s: %d.%02d zł, pojemnik P%d: %d\n",
            MENU_ITEM_NAMES[index],
            config->price_cents[index] / 100,
            config->price_cents[index] % 100,
            index + 1,
            config->container_capacity[index]
        );
    }
}
