#include "manager.h"

#include "client.h"
#include "roles.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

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

static const char *lifecycle_state_name(
    RestaurantLifecycleState state
)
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

static int manager_flush_output(void)
{
    int error_number;

    if (fflush(stdout) == EOF) {
        error_number = errno;
        errno = error_number;
        perror("Błąd systemowy fflush");
        fprintf(
            stderr,
            "Kierownik: nie udało się opróżnić bufora wyjścia "
            "(errno=%d).\n",
            error_number
        );
        return 0;
    }

    return 1;
}

static void report_system_error(
    const char *operation,
    const char *message
)
{
    int error_number = errno;

    errno = error_number;
    perror(operation);
    fprintf(
        stderr,
        "%s Kod errno: %d.\n",
        message,
        error_number
    );
}

static pid_t manager_start_cook(char *program_path)
{
    pid_t process_id;

    errno = 0;
    process_id = fork();

    if (process_id == -1) {
        report_system_error(
            "Błąd systemowy fork",
            "Kierownik: nie udało się utworzyć procesu kucharza."
        );
        return -1;
    }

    if (process_id == 0) {
        char *arguments[] = {
            program_path,
            "--role",
            "cook",
            NULL
        };

        errno = 0;
        execvp(program_path, arguments);

        report_system_error(
            "Błąd systemowy execvp",
            "Kucharz: nie udało się uruchomić procedury procesu."
        );
        _exit(EXIT_FAILURE);
    }

    return process_id;
}

static pid_t manager_start_cashier(
    char *program_path,
    int cashier_number
)
{
    pid_t process_id;
    char cashier_number_text[2] = {
        (char)('0' + cashier_number),
        '\0'
    };

    errno = 0;
    process_id = fork();

    if (process_id == -1) {
        report_system_error(
            "Błąd systemowy fork",
            "Kierownik: nie udało się utworzyć procesu kasy."
        );
        return -1;
    }

    if (process_id == 0) {
        char *arguments[] = {
            program_path,
            "--role",
            "cashier",
            "--number",
            cashier_number_text,
            NULL
        };

        errno = 0;
        execvp(program_path, arguments);

        report_system_error(
            "Błąd systemowy execvp",
            "Kasa: nie udało się uruchomić procedury procesu."
        );
        _exit(EXIT_FAILURE);
    }

    return process_id;
}

static pid_t manager_start_client(
    char *program_path,
    int client_number
)
{
    pid_t process_id;

    errno = 0;
    process_id = fork();

    if (process_id == -1) {
        report_system_error(
            "Błąd systemowy fork",
            "Kierownik: nie udało się utworzyć procesu klienta."
        );
        return -1;
    }

    if (process_id == 0) {
        char client_number_text[12];
        int written_characters;
        char *arguments[6];

        written_characters = snprintf(
            client_number_text,
            sizeof(client_number_text),
            "%d",
            client_number
        );

        if (written_characters < 0 ||
            written_characters >=
                (int)sizeof(client_number_text)) {
            fprintf(
                stderr,
                "Błąd klienta: nie udało się przygotować "
                "numeru klienta.\n"
            );
            _exit(EXIT_FAILURE);
        }

        arguments[0] = program_path;
        arguments[1] = "--role";
        arguments[2] = "client";
        arguments[3] = "--number";
        arguments[4] = client_number_text;
        arguments[5] = NULL;

        errno = 0;
        execvp(program_path, arguments);

        report_system_error(
            "Błąd systemowy execvp",
            "Klient: nie udało się uruchomić procedury procesu."
        );
        _exit(EXIT_FAILURE);
    }

    return process_id;
}

static int manager_wait_for_process(
    pid_t process_id,
    const char *role_name,
    int role_number
)
{
    pid_t waited_pid;
    int process_status = 0;

    do {
        errno = 0;
        waited_pid = waitpid(
            process_id,
            &process_status,
            0
        );
    } while (waited_pid == -1 && errno == EINTR);

    if (waited_pid == -1) {
        report_system_error(
            "Błąd systemowy waitpid",
            "Kierownik: nie udało się odebrać zakończenia "
            "procesu potomnego."
        );
        return 0;
    }

    if (WIFEXITED(process_status)) {
        if (WEXITSTATUS(process_status) == EXIT_SUCCESS) {
            if (role_number > 0) {
                printf(
                    "Kierownik: %s %d zakończył procedurę "
                    "pomyślnie.\n",
                    role_name,
                    role_number
                );
            } else {
                printf(
                    "Kierownik: %s zakończył procedurę "
                    "pomyślnie.\n",
                    role_name
                );
            }

            return 1;
        }

        if (role_number > 0) {
            printf(
                "Kierownik: %s %d zakończył się kodem %d.\n",
                role_name,
                role_number,
                WEXITSTATUS(process_status)
            );
        } else {
            printf(
                "Kierownik: %s zakończył się kodem %d.\n",
                role_name,
                WEXITSTATUS(process_status)
            );
        }

        return 0;
    }

    if (WIFSIGNALED(process_status)) {
        if (role_number > 0) {
            printf(
                "Kierownik: %s %d zakończył się po sygnale %d.\n",
                role_name,
                role_number,
                WTERMSIG(process_status)
            );
        } else {
            printf(
                "Kierownik: %s zakończył się po sygnale %d.\n",
                role_name,
                WTERMSIG(process_status)
            );
        }

        return 0;
    }

    printf(
        "Kierownik: otrzymano nieoczekiwany stan procesu %s.\n",
        role_name
    );

    return 0;
}

int manager_run(
    const RestaurantConfig *config,
    char *program_path
)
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
    pid_t cook_pid = -1;
    pid_t cashier_pids[MAX_CASHIERS];
    pid_t client_pids[MAX_CLIENT_NUMBER];
    pid_t cashier_pid;
    pid_t client_pid;
    int cashier_count = 0;
    int client_count = 0;
    int simulation_result = EXIT_SUCCESS;
    int index;
    int process_finished;

    if (config == NULL) {
        fprintf(
            stderr,
            "Błąd kierownika: nie przekazano konfiguracji "
            "restauracji.\n"
        );
        return EXIT_FAILURE;
    }

    if (program_path == NULL || *program_path == '\0') {
        fprintf(
            stderr,
            "Błąd kierownika: nieprawidłowa ścieżka programu.\n"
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
        "Kierownik: tworzę proces kucharza przez fork().\n"
    );

    if (!manager_flush_output()) {
        simulation_result = EXIT_FAILURE;
    } else {
        cook_pid = manager_start_cook(program_path);

        if (cook_pid == -1) {
            simulation_result = EXIT_FAILURE;
        } else {
            status.active_cook = 1;

            printf(
                "Kierownik: uruchomiono proces kucharza "
                "(PID=%ld).\n",
                (long)cook_pid
            );
            manager_report_state(&status, config);

            printf(
                "Kierownik: oczekuję na zakończenie procedury kucharza.\n"
            );

            if (!manager_flush_output()) {
                simulation_result = EXIT_FAILURE;
            }

            if (!manager_wait_for_process(
                    cook_pid,
                    "kucharz",
                    0
                )) {
                simulation_result = EXIT_FAILURE;
            }

            status.active_cook = 0;
            manager_report_state(&status, config);
        }
    }

    printf(
        "Kierownik: uruchamiam %d niezależne stanowiska kasowe.\n",
        MIN_CASHIERS
    );

    if (!manager_flush_output()) {
        simulation_result = EXIT_FAILURE;
    } else {
        for (index = 0; index < MIN_CASHIERS; index++) {
            cashier_pid = manager_start_cashier(
                program_path,
                index + FIRST_CASHIER_NUMBER
            );

            if (cashier_pid == -1) {
                simulation_result = EXIT_FAILURE;
                break;
            }

            cashier_pids[cashier_count] = cashier_pid;
            cashier_count++;
            status.active_cashiers = cashier_count;

            printf(
                "Kierownik: uruchomiono kasę %d (PID=%ld).\n",
                index + FIRST_CASHIER_NUMBER,
                (long)cashier_pid
            );
        }

        if (cashier_count < MIN_CASHIERS) {
            fprintf(
                stderr,
                "Błąd kierownika: nie uruchomiono wymaganej "
                "minimalnej liczby kas.\n"
            );
            simulation_result = EXIT_FAILURE;
        }

        manager_report_state(&status, config);

        printf(
            "Kierownik: oczekuję na zakończenie procesów kasowych.\n"
        );

        if (!manager_flush_output()) {
            simulation_result = EXIT_FAILURE;
        }

        for (index = 0; index < cashier_count; index++) {
            if (!manager_wait_for_process(
                    cashier_pids[index],
                    "kasa",
                    index + FIRST_CASHIER_NUMBER
                )) {
                simulation_result = EXIT_FAILURE;
            }

            status.active_cashiers--;
            manager_report_state(&status, config);
        }
    }

    printf(
        "Kierownik: uruchamiam %d niezależnych klientów.\n",
        config->client_count
    );

    if (!manager_flush_output()) {
        simulation_result = EXIT_FAILURE;
    } else {
        for (index = 0; index < config->client_count; index++) {
            client_pid = manager_start_client(
                program_path,
                index + FIRST_CLIENT_NUMBER
            );

            if (client_pid == -1) {
                simulation_result = EXIT_FAILURE;
                break;
            }

            client_pids[client_count] = client_pid;
            client_count++;
            status.customers_inside = client_count;

            printf(
                "Kierownik: uruchomiono klienta %d (PID=%ld).\n",
                index + FIRST_CLIENT_NUMBER,
                (long)client_pid
            );
        }

        if (client_count < config->client_count) {
            fprintf(
                stderr,
                "Błąd kierownika: nie uruchomiono wszystkich "
                "wymaganych klientów.\n"
            );
            simulation_result = EXIT_FAILURE;
        }

        manager_report_state(&status, config);

        printf(
            "Kierownik: oczekuję na zakończenie procesów klientów.\n"
        );

        if (!manager_flush_output()) {
            simulation_result = EXIT_FAILURE;
        }

        for (index = 0; index < client_count; index++) {
            process_finished = manager_wait_for_process(
                client_pids[index],
                "klient",
                index + FIRST_CLIENT_NUMBER
            );

            if (!process_finished) {
                simulation_result = EXIT_FAILURE;
            } else {
                status.completed_clients++;
            }

            if (status.customers_inside > 0) {
                status.customers_inside--;
            }

            manager_report_state(&status, config);
        }
    }

    printf("Kierownik: rozpoczynam zamykanie restauracji.\n");
    status.lifecycle = RESTAURANT_STATE_CLOSING;
    manager_report_state(&status, config);

    printf("Kierownik: restauracja została zamknięta.\n");
    status.lifecycle = RESTAURANT_STATE_CLOSED;
    manager_report_state(&status, config);

    if (simulation_result == EXIT_SUCCESS) {
        printf(
            "Kierownik: prosta symulacja zakończyła się pomyślnie.\n"
        );
    } else {
        printf(
            "Kierownik: symulacja zakończyła się błędem.\n"
        );
    }

    return simulation_result;
}
