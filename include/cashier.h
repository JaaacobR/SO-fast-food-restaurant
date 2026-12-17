#ifndef FASTFOOD_CASHIER_H
#define FASTFOOD_CASHIER_H

int cashier_parse_invocation(
    int argc,
    char *argv[],
    int *cashier_number
);

int cashier_run(
    int cashier_number,
    const char *program_path
);

#endif
