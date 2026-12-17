#ifndef FASTFOOD_CLIENT_H
#define FASTFOOD_CLIENT_H

enum {
    FIRST_CLIENT_NUMBER = 1,
    MAX_CLIENT_NUMBER = 1000
};

int client_parse_invocation(
    int argc,
    char *argv[],
    int *client_number
);

int client_run(
    int client_number,
    const char *program_path
);

#endif
