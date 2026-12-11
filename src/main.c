#include "config.h"
#include "cook.h"
#include "simulation.h"

#include <stdlib.h>
#include <string.h>

static int is_cook_process(int argc, char *argv[])
{
    if (argv == NULL || argc != 3) {
        return 0;
    }

    if (argv[1] == NULL || argv[2] == NULL) {
        return 0;
    }

    return strcmp(argv[1], "--role") == 0 &&
           strcmp(argv[2], "cook") == 0;
}

int main(int argc, char *argv[])
{
    RestaurantConfig config;
    ConfigParseResult parse_result;

    if (is_cook_process(argc, argv)) {
        return cook_run();
    }

    config_set_defaults(&config);

    parse_result = config_parse_arguments(&config, argc, argv);

    if (parse_result == CONFIG_PARSE_HELP_REQUESTED) {
        return EXIT_SUCCESS;
    }

    if (parse_result == CONFIG_PARSE_ERROR) {
        return EXIT_FAILURE;
    }

    config_print(&config);

    return simulation_run(&config, argv[0]);
}
