#ifndef FASTFOOD_ROLES_H
#define FASTFOOD_ROLES_H

enum {
    FIRST_CASHIER_NUMBER = 1,
    MIN_CASHIERS = 2,
    MAX_CASHIERS = 4
};

typedef enum {
    PROCESS_ROLE_MANAGER = 0,
    PROCESS_ROLE_COOK,
    PROCESS_ROLE_CASHIER,
    PROCESS_ROLE_CLIENT,
    PROCESS_ROLE_LOGGER,
    PROCESS_ROLE_COUNT
} ProcessRole;

typedef struct {
    ProcessRole role;
    const char *identifier;
    const char *display_name;
    const char *description;
} ProcessRoleDefinition;

const ProcessRoleDefinition *roles_get_definition(ProcessRole role);

void roles_print_definitions(void);

#endif
