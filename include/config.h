#ifndef FASTFOOD_CONFIG_H
#define FASTFOOD_CONFIG_H

enum {
    MEAL_COUNT = 6,
    DRINK_COUNT = 3,
    MENU_ITEM_COUNT = MEAL_COUNT + DRINK_COUNT
};

typedef enum {
    SIMULATION_MODE_TEST = 0
} SimulationMode;

typedef struct {
    int open_hour;
    int close_hour;
    int max_customers;
    int client_count;
    unsigned int random_seed;
    SimulationMode simulation_mode;
    int price_cents[MENU_ITEM_COUNT];
    int container_capacity[MENU_ITEM_COUNT];
} RestaurantConfig;

typedef enum {
    CONFIG_PARSE_OK = 0,
    CONFIG_PARSE_HELP_REQUESTED,
    CONFIG_PARSE_ERROR
} ConfigParseResult;

void config_set_defaults(RestaurantConfig *config);

ConfigParseResult config_parse_arguments(
    RestaurantConfig *config,
    int argc,
    char *argv[]
);

const char *config_simulation_mode_name(SimulationMode mode);

void config_print(const RestaurantConfig *config);

#endif
