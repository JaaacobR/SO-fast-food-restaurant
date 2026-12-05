#include <stdio.h>
#include <string.h>

static void print_usage(const char *program_name)
{
    printf("Usage: %s [--help]\n", program_name);
    printf("Fast Food Restaurant Simulation\n");
}

int main(int argc, char *argv[])
{
    if (argc == 1) {
        printf("Fast Food Restaurant Simulation\n");
        printf("Use --help to display available options.\n");
        return 0;
    }

    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        print_usage(argv[0]);
        return 0;
    }

    fprintf(stderr, "Unknown option. Use --help for usage information.\n");
    return 1;
}
