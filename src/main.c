#include "config.h"
#include "simulation.h"

#include <stdlib.h>

int main(int argc, char *argv[])
{
    RestaurantConfig config;
    ConfigParseResult parse_result;

    config_set_defaults(&config);

    parse_result = config_parse_arguments(&config, argc, argv);

    if (parse_result == CONFIG_PARSE_HELP_REQUESTED) {
        return EXIT_SUCCESS;
    }

    if (parse_result == CONFIG_PARSE_ERROR) {
        return EXIT_FAILURE;
    }

    config_print(&config);

    return simulation_run(&config);
}
