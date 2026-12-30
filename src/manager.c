#include "manager.h"

#include "client.h"
#include "error.h"
#include "logger.h"
#include "roles.h"
#include "shared_memory.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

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

static const char *cashier_state_name(
    RestaurantCashierState state
)
{
    switch (state) {
        case RESTAURANT_CASHIER_CLOSED:
            return "zamknięta";

        case RESTAURANT_CASHIER_OPEN:
            return "otwarta";

        case RESTAURANT_CASHIER_CLOSING:
            return "zamykanie";
    }

    return "nieznany";
}

static const char *container_product_name(
    int container_index
)
{
    static const char *const product_names[MENU_ITEM_COUNT] = {
        "D1", "D2", "D3", "D4", "D5", "D6",
        "N1", "N2", "N3"
    };

    if (container_index < 0 ||
        container_index >= MENU_ITEM_COUNT) {
        return "nieznany";
    }

    return product_names[container_index];
}

static int manager_report_state(
    RestaurantStatus *status,
    const RestaurantConfig *config,
    SharedMemory *memory
)
{
    RestaurantSharedData snapshot;
    int index;

    if (!shared_memory_read_snapshot(memory, &snapshot)) {
        return 0;
    }

    status->active_cashiers = snapshot.status.active_cashiers;

    for (index = 0; index < MAX_CASHIERS; index++) {
        status->cashier_queue_lengths[index] =
            snapshot.status.cashier_queue_lengths[index];
        status->cashier_states[index] = snapshot.status.cashier_states[index];
    }

    if (!shared_memory_publish_status(memory, status)) {
        return 0;
    }

    if (!shared_memory_read_snapshot(memory, &snapshot)) {
        return 0;
    }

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

    printf("  Długości kolejek kasowych: ");

    for (index = 0; index < MAX_CASHIERS; index++) {
        printf(
            "kasa %d=%d%s",
            index + FIRST_CASHIER_NUMBER,
            snapshot.status.cashier_queue_lengths[index],
            index + 1 == MAX_CASHIERS ? ".\n" : ", "
        );
    }

    printf("  Stany stanowisk kasowych: ");

    for (index = 0; index < MAX_CASHIERS; index++) {
        printf(
            "kasa %d=%s%s",
            index + FIRST_CASHIER_NUMBER,
            cashier_state_name(snapshot.status.cashier_states[index]),
            index + 1 == MAX_CASHIERS ? ".\n" : ", "
        );
    }

    printf(
        "  Łazienki: damska=%d/%d, męska=%d/%d, dostępna=%d/%d.\n",
        snapshot.status.women_bathroom_inside,
        RESTAURANT_BATHROOM_WOMEN_CAPACITY,
        snapshot.status.men_bathroom_inside,
        RESTAURANT_BATHROOM_MEN_CAPACITY,
        snapshot.status.accessible_bathroom_inside,
        RESTAURANT_BATHROOM_ACCESSIBLE_CAPACITY
    );

    printf("  Stan pojemników:\n");

    for (index = 0; index < MENU_ITEM_COUNT; index++) {
        printf(
            "    P%d (%s): %d/%d.\n",
            index + 1,
            container_product_name(index),
            snapshot.containers.current_stock[index],
            snapshot.containers.maximum_capacity[index]
        );
    }

    return 1;
}

static int manager_ignore_sigpipe(void)
{
    void (*previous_handler)(int);

    errno = 0;
    previous_handler = signal(
        SIGPIPE,
        SIG_IGN
    );

    if (previous_handler == SIG_ERR) {
        error_report_system(
            "Błąd systemowy signal",
            "Kierownik: nie udało się zabezpieczyć zapisu "
            "do potoku loggera."
        );

        return 0;
    }

    return 1;
}

static int manager_log_event(
    int log_write_fd,
    const char *event
)
{
    if (log_write_fd < 0) {
        return 1;
    }

    if (!logger_send_event(log_write_fd, event)) {
        fprintf(
            stderr,
            "Kierownik: nie udało się przekazać zdarzenia "
            "do loggera.\n"
        );

        return 0;
    }

    return 1;
}

static pid_t manager_start_logger(
    char *program_path,
    int *log_write_fd
)
{
    int logger_pipe[2];
    pid_t process_id;

    if (log_write_fd == NULL) {
        fprintf(
            stderr,
            "Błąd kierownika: nieprawidłowe miejsce na deskryptor "
            "loggera.\n"
        );

        return -1;
    }

    errno = 0;

    if (pipe(logger_pipe) == -1) {
        error_report_system(
            "Błąd systemowy pipe",
            "Kierownik: nie udało się utworzyć potoku loggera."
        );

        return -1;
    }

    errno = 0;
    process_id = fork();

    if (process_id == -1) {
        error_report_system(
            "Błąd systemowy fork",
            "Kierownik: nie udało się utworzyć procesu loggera."
        );

        error_close_fd(
            logger_pipe[0],
            "Kierownik: nie udało się zamknąć końca odczytującego "
            "potoku."
        );

        error_close_fd(
            logger_pipe[1],
            "Kierownik: nie udało się zamknąć końca zapisującego "
            "potoku."
        );

        return -1;
    }

    if (process_id == 0) {
        char *arguments[] = {
            program_path,
            "--role",
            "logger",
            NULL
        };

        if (!error_close_fd(
                logger_pipe[1],
                "Logger: nie udało się zamknąć końca zapisującego "
                "potoku."
            )) {
            _exit(EXIT_FAILURE);
        }

        errno = 0;

        if (dup2(logger_pipe[0], STDIN_FILENO) == -1) {
            error_report_system(
                "Błąd systemowy dup2",
                "Logger: nie udało się podłączyć potoku "
                "do wejścia standardowego."
            );

            _exit(EXIT_FAILURE);
        }

        if (!error_close_fd(
                logger_pipe[0],
                "Logger: nie udało się zamknąć pierwotnego "
                "deskryptora potoku."
            )) {
            _exit(EXIT_FAILURE);
        }

        errno = 0;
        execvp(program_path, arguments);

        error_report_system(
            "Błąd systemowy execvp",
            "Logger: nie udało się uruchomić procesu loggera."
        );

        _exit(EXIT_FAILURE);
    }

    if (!error_close_fd(
            logger_pipe[0],
            "Kierownik: nie udało się zamknąć końca odczytującego "
            "potoku loggera."
        )) {
        error_close_fd(
            logger_pipe[1],
            "Kierownik: nie udało się zamknąć końca zapisującego "
            "potoku loggera."
        );

        *log_write_fd = -1;
        return process_id;
    }

    *log_write_fd = logger_pipe[1];

    return process_id;
}

static pid_t manager_start_role_process(
    char *program_path,
    char *const arguments[],
    int *read_fd
)
{
    int role_pipe[2];
    pid_t process_id;

    if (program_path == NULL || *program_path == '\0' ||
        arguments == NULL || read_fd == NULL) {
        fprintf(
            stderr,
            "Błąd kierownika: nieprawidłowe dane uruchamiania roli.\n"
        );
        return -1;
    }

    errno = 0;
    if (pipe(role_pipe) == -1) {
        error_report_system(
            "Błąd systemowy pipe",
            "Kierownik: nie udało się utworzyć potoku dla roli."
        );
        return -1;
    }

    errno = 0;
    process_id = fork();

    if (process_id == -1) {
        error_report_system(
            "Błąd systemowy fork",
            "Kierownik: nie udało się utworzyć procesu roli."
        );

        error_close_fd(
            role_pipe[0],
            "Kierownik: nie udało się zamknąć końca odczytującego "
            "potoku roli."
        );

        error_close_fd(
            role_pipe[1],
            "Kierownik: nie udało się zamknąć końca zapisującego "
            "potoku roli."
        );

        return -1;
    }

    if (process_id == 0) {
        if (!error_close_fd(
                role_pipe[0],
                "Rola: nie udało się zamknąć końca odczytującego potoku."
            )) {
            _exit(EXIT_FAILURE);
        }

        errno = 0;
        if (dup2(role_pipe[1], STDOUT_FILENO) == -1) {
            error_report_system(
                "Błąd systemowy dup2",
                "Rola: nie udało się przekierować standardowego wyjścia."
            );
            _exit(EXIT_FAILURE);
        }

        errno = 0;
        if (dup2(role_pipe[1], STDERR_FILENO) == -1) {
            error_report_system(
                "Błąd systemowy dup2",
                "Rola: nie udało się przekierować wyjścia diagnostycznego."
            );
            _exit(EXIT_FAILURE);
        }

        if (role_pipe[1] != STDOUT_FILENO &&
            role_pipe[1] != STDERR_FILENO) {
            if (!error_close_fd(
                    role_pipe[1],
                    "Rola: nie udało się zamknąć pierwotnego deskryptora "
                    "potoku."
                )) {
                _exit(EXIT_FAILURE);
            }
        }

        errno = 0;
        execvp(program_path, arguments);

        error_report_system(
            "Błąd systemowy execvp",
            "Rola: nie udało się uruchomić procedury procesu."
        );

        _exit(EXIT_FAILURE);
    }

    error_close_fd(
        role_pipe[1],
        "Kierownik: nie udało się zamknąć końca zapisującego potoku."
    );

    *read_fd = role_pipe[0];

    return process_id;
}

static pid_t manager_start_cook(
    char *program_path,
    int *read_fd
)
{
    char *arguments[] = {
        program_path,
        "--role",
        "cook",
        NULL
    };

    return manager_start_role_process(
        program_path,
        arguments,
        read_fd
    );
}

static pid_t manager_start_cashier(
    char *program_path,
    int cashier_number,
    int *read_fd
)
{
    char cashier_number_text[2] = {
        (char)('0' + cashier_number),
        '\0'
    };
    char *arguments[] = {
        program_path,
        "--role",
        "cashier",
        "--number",
        cashier_number_text,
        NULL
    };

    return manager_start_role_process(
        program_path,
        arguments,
        read_fd
    );
}

static pid_t manager_start_client(
    char *program_path,
    int client_number,
    int *read_fd
)
{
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
        written_characters >= (int)sizeof(client_number_text)) {
        fprintf(
            stderr,
            "Błąd klienta: nie udało się przygotować numeru klienta.\n"
        );
        return -1;
    }

    arguments[0] = program_path;
    arguments[1] = "--role";
    arguments[2] = "client";
    arguments[3] = "--number";
    arguments[4] = client_number_text;
    arguments[5] = NULL;

    return manager_start_role_process(
        program_path,
        arguments,
        read_fd
    );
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
        error_report_system(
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

static int manager_collect_role_output(
    int read_fd,
    const char *role_name,
    int role_number,
    int log_write_fd
)
{
    char buffer[4096];
    int collection_result = 1;

    if (read_fd < 0 || role_name == NULL) {
        fprintf(
            stderr,
            "Błąd kierownika: nieprawidłowy potok komunikatów roli.\n"
        );
        return 0;
    }

    for (;;) {
        ssize_t read_bytes;

        errno = 0;
        read_bytes = read(
            read_fd,
            buffer,
            sizeof(buffer)
        );

        if (read_bytes < 0) {
            int error_number = errno;

            if (error_number == EINTR) {
                continue;
            }

            errno = error_number;
            error_report_system(
                "Błąd systemowy read",
                "Kierownik: nie udało się odebrać komunikatu roli."
            );
            collection_result = 0;
            break;
        }

        if (read_bytes == 0) {
            break;
        }

        if (role_number > 0) {
            printf(
                "Kierownik: odebrano komunikat od %s %d: ",
                role_name,
                role_number
            );
        } else {
            printf(
                "Kierownik: odebrano komunikat od %s: ",
                role_name
            );
        }

        if (fwrite(
                buffer,
                1,
                (size_t)read_bytes,
                stdout
            ) != (size_t)read_bytes) {
            int error_number = errno;

            errno = error_number;
            error_report_system(
                "Błąd systemowy fwrite",
                "Kierownik: nie udało się wyświetlić komunikatu roli."
            );
            collection_result = 0;
        }

        if (buffer[read_bytes - 1] != '\n') {
            putchar('\n');
        }

        if (!error_flush_stream(
                stdout,
                "Kierownik: nie udało się opróżnić bufora wyjścia."
            )) {
            collection_result = 0;
        }
    }

    if (!error_close_fd(
            read_fd,
            "Kierownik: nie udało się zamknąć końca odczytującego "
            "potoku roli."
        )) {
        collection_result = 0;
    }

    if (!manager_log_event(
            log_write_fd,
            "Kierownik: odebrano komunikat diagnostyczny od roli."
        )) {
        collection_result = 0;
    }

    return collection_result;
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
    SharedMemory shared_memory = {
        .segment_id = -1,
        .semaphore_id = -1,
        .message_queue_id = -1,
        .data = NULL
    };

    pid_t logger_pid = -1;
    pid_t cook_pid = -1;
    pid_t cashier_pids[MAX_CASHIERS];
    pid_t client_pids[MAX_CLIENT_NUMBER];
    pid_t cashier_pid;
    pid_t client_pid;

    int logger_write_fd = -1;
    int cook_read_fd = -1;
    int cashier_read_fds[MAX_CASHIERS];
    int client_read_fds[MAX_CLIENT_NUMBER];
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

    if (!manager_ignore_sigpipe()) {
        return EXIT_FAILURE;
    }

    printf(
        "Kierownik: tworzę pamięć współdzieloną restauracji.\n"
    );

    if (!shared_memory_create(
            program_path,
            config,
            &status,
            &shared_memory
        )) {
        return EXIT_FAILURE;
    }

    printf(
        "Kierownik: pamięć współdzielona została utworzona.\n"
    );

    printf(
        "Kierownik: uruchamiam osobny proces loggera.\n"
    );

    if (!error_flush_stream(
            stdout,
            "Kierownik: nie udało się opróżnić bufora wyjścia."
        )) {
        simulation_result = EXIT_FAILURE;
    } else {
        logger_pid = manager_start_logger(
            program_path,
            &logger_write_fd
        );

        if (logger_pid == -1) {
            simulation_result = EXIT_FAILURE;
        } else {
            status.active_logger = 1;

            printf(
                "Kierownik: uruchomiono logger (PID=%ld).\n",
                (long)logger_pid
            );

            if (!manager_log_event(
                    logger_write_fd,
                    "Logger: rozpoczęto rejestrowanie zdarzeń."
                )) {
                simulation_result = EXIT_FAILURE;
            }
        }
    }

    printf(
        "Kierownik: rozpoczynam cykl życia restauracji.\n"
    );

    if (!manager_report_state(
            &status,
            config,
            &shared_memory
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (!manager_log_event(
            logger_write_fd,
            "Kierownik: rozpoczęto cykl życia restauracji."
        )) {
        simulation_result = EXIT_FAILURE;
    }

    roles_print_definitions();

    printf(
        "Kierownik: otwieram restaurację.\n"
    );

    status.lifecycle = RESTAURANT_STATE_OPEN;

    if (!manager_log_event(
            logger_write_fd,
            "Kierownik: restauracja została otwarta."
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (!manager_report_state(
            &status,
            config,
            &shared_memory
        )) {
        simulation_result = EXIT_FAILURE;
    }

    printf(
        "Kierownik: tworzę proces kucharza przez fork().\n"
    );

    if (!error_flush_stream(
            stdout,
            "Kierownik: nie udało się opróżnić bufora wyjścia."
        )) {
        simulation_result = EXIT_FAILURE;
    } else {
        cook_pid = manager_start_cook(
            program_path,
            &cook_read_fd
        );

        if (cook_pid == -1) {
            simulation_result = EXIT_FAILURE;
        } else {
            status.active_cook = 1;

            printf(
                "Kierownik: uruchomiono proces kucharza "
                "(PID=%ld).\n",
                (long)cook_pid
            );

            if (!manager_log_event(
                    logger_write_fd,
                    "Kierownik: uruchomiono proces kucharza."
                )) {
                simulation_result = EXIT_FAILURE;
            }

            if (!manager_report_state(
                    &status,
                    config,
                    &shared_memory
                )) {
                simulation_result = EXIT_FAILURE;
            }

            printf(
                "Kierownik: oczekuję na zakończenie procedury "
                "kucharza.\n"
            );

            if (!error_flush_stream(
                    stdout,
                    "Kierownik: nie udało się opróżnić bufora wyjścia."
                )) {
                simulation_result = EXIT_FAILURE;
            }

            if (!manager_wait_for_process(
                    cook_pid,
                    "kucharz",
                    0
                )) {
                simulation_result = EXIT_FAILURE;
            }

            if (!manager_collect_role_output(
                    cook_read_fd,
                    "kucharza",
                    0,
                    logger_write_fd
                )) {
                simulation_result = EXIT_FAILURE;
            }

            cook_read_fd = -1;

            if (!manager_log_event(
                    logger_write_fd,
                    "Kierownik: zakończono procedurę kucharza."
                )) {
                simulation_result = EXIT_FAILURE;
            }

            status.active_cook = 0;

            if (!manager_report_state(
                    &status,
                    config,
                    &shared_memory
                )) {
                simulation_result = EXIT_FAILURE;
            }
        }
    }

    printf(
        "Kierownik: uruchamiam %d niezależne stanowiska kasowe.\n",
        MIN_CASHIERS
    );

    if (!error_flush_stream(
            stdout,
            "Kierownik: nie udało się opróżnić bufora wyjścia."
        )) {
        simulation_result = EXIT_FAILURE;
    } else {
        for (index = 0; index < MIN_CASHIERS; index++) {
            cashier_pid = manager_start_cashier(
                program_path,
                index + FIRST_CASHIER_NUMBER,
                &cashier_read_fds[cashier_count]
            );

            if (cashier_pid == -1) {
                simulation_result = EXIT_FAILURE;
                break;
            }

            cashier_pids[cashier_count] = cashier_pid;
            cashier_count++;

            printf(
                "Kierownik: uruchomiono kasę %d (PID=%ld).\n",
                index + FIRST_CASHIER_NUMBER,
                (long)cashier_pid
            );

            if (!manager_log_event(
                    logger_write_fd,
                    "Kierownik: uruchomiono proces kasy."
                )) {
                simulation_result = EXIT_FAILURE;
            }
        }

        if (cashier_count < MIN_CASHIERS) {
            fprintf(
                stderr,
                "Błąd kierownika: nie uruchomiono wymaganej "
                "minimalnej liczby kas.\n"
            );

            simulation_result = EXIT_FAILURE;
        }

        for (index = 0; index < cashier_count; index++) {
            if (!shared_memory_open_cashier(
                    &shared_memory,
                    index + FIRST_CASHIER_NUMBER
                )) {
                simulation_result = EXIT_FAILURE;
            }
        }

        for (index = cashier_count; index < MAX_CASHIERS; index++) {
            cashier_pid = manager_start_cashier(
                program_path,
                index + FIRST_CASHIER_NUMBER,
                &cashier_read_fds[cashier_count]
            );

            if (cashier_pid == -1) {
                simulation_result = EXIT_FAILURE;
                break;
            }

            cashier_pids[cashier_count] = cashier_pid;
            cashier_count++;

            printf(
                "Kierownik: uruchomiono oczekujący proces kasy %d "
                "(PID=%ld).\n",
                index + FIRST_CASHIER_NUMBER,
                (long)cashier_pid
            );

            if (!manager_log_event(
                    logger_write_fd,
                    "Kierownik: uruchomiono oczekujący proces kasy."
                )) {
                simulation_result = EXIT_FAILURE;
            }
        }

        if (!manager_report_state(
                &status,
                config,
                &shared_memory
            )) {
            simulation_result = EXIT_FAILURE;
        }

        printf(
            "Kierownik: kasy pozostają aktywne i oczekują na zamówienia.\n"
        );

        if (!error_flush_stream(
                stdout,
                "Kierownik: nie udało się opróżnić bufora wyjścia."
        )) {
            simulation_result = EXIT_FAILURE;
        }
    }

    printf(
        "Kierownik: uruchamiam %d niezależnych klientów.\n",
        config->client_count
    );

    if (!error_flush_stream(
            stdout,
            "Kierownik: nie udało się opróżnić bufora wyjścia."
        )) {
        simulation_result = EXIT_FAILURE;
    } else {
        for (index = 0; index < config->client_count; index++) {
            client_pid = manager_start_client(
                program_path,
                index + FIRST_CLIENT_NUMBER,
                &client_read_fds[client_count]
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

            if (!manager_log_event(
                    logger_write_fd,
                    "Kierownik: uruchomiono proces klienta."
                )) {
                simulation_result = EXIT_FAILURE;
            }
        }

        if (client_count < config->client_count) {
            fprintf(
                stderr,
                "Błąd kierownika: nie uruchomiono wszystkich "
                "wymaganych klientów.\n"
            );

            simulation_result = EXIT_FAILURE;
        }

        if (!manager_report_state(
                &status,
                config,
                &shared_memory
            )) {
            simulation_result = EXIT_FAILURE;
        }

        printf(
            "Kierownik: oczekuję na zakończenie procesów klientów.\n"
        );

        if (!error_flush_stream(
                stdout,
                "Kierownik: nie udało się opróżnić bufora wyjścia."
            )) {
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

            if (!manager_collect_role_output(
                    client_read_fds[index],
                    "klienta",
                    index + FIRST_CLIENT_NUMBER,
                    logger_write_fd
                )) {
                simulation_result = EXIT_FAILURE;
            }

            if (status.customers_inside > 0) {
                status.customers_inside--;
            }

            if (!manager_report_state(
                    &status,
                    config,
                    &shared_memory
                )) {
                simulation_result = EXIT_FAILURE;
            }
        }

        if (!manager_log_event(
                logger_write_fd,
                "Kierownik: zakończono procedury klientów."
            )) {
            simulation_result = EXIT_FAILURE;
        }
    }

    printf(
        "Kierownik: wysyłam kasom polecenie zakończenia pracy.\n"
    );

    for (index = 0; index < cashier_count; index++) {
        RestaurantQueueMessage shutdown_message = {
            .message_type = shared_memory_cashier_order_type(
                index + FIRST_CASHIER_NUMBER
            ),
            .kind = RESTAURANT_MESSAGE_SHUTDOWN,
            .client_number = 0,
            .item_count = 0,
            .cashier_number = index + FIRST_CASHIER_NUMBER
        };

        if (!shared_memory_send_message(
                &shared_memory,
                &shutdown_message
            )) {
            simulation_result = EXIT_FAILURE;
        }
    }

    for (index = 0; index < cashier_count; index++) {
        if (!manager_wait_for_process(
                cashier_pids[index],
                "kasa",
                index + FIRST_CASHIER_NUMBER
            )) {
            simulation_result = EXIT_FAILURE;
        }

        if (!manager_collect_role_output(
                cashier_read_fds[index],
                "kasy",
                index + FIRST_CASHIER_NUMBER,
                logger_write_fd
            )) {
            simulation_result = EXIT_FAILURE;
        }

        if (!manager_report_state(
                &status,
                config,
                &shared_memory
            )) {
            simulation_result = EXIT_FAILURE;
        }
    }

    if (!shared_memory_close_all_cashiers(&shared_memory)) {
        simulation_result = EXIT_FAILURE;
    }

    if (!manager_log_event(
            logger_write_fd,
            "Kierownik: zakończono procedury kasowe."
        )) {
        simulation_result = EXIT_FAILURE;
    }

    printf(
        "Kierownik: rozpoczynam zamykanie restauracji.\n"
    );

    status.lifecycle = RESTAURANT_STATE_CLOSING;

    if (!manager_log_event(
            logger_write_fd,
            "Kierownik: rozpoczęto zamykanie restauracji."
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (!manager_report_state(
            &status,
            config,
            &shared_memory
        )) {
        simulation_result = EXIT_FAILURE;
    }

    printf(
        "Kierownik: restauracja została zamknięta.\n"
    );

    status.lifecycle = RESTAURANT_STATE_CLOSED;

    if (!manager_log_event(
            logger_write_fd,
            "Kierownik: restauracja została zamknięta."
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (!manager_report_state(
            &status,
            config,
            &shared_memory
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (logger_write_fd >= 0) {
        if (!manager_log_event(
                logger_write_fd,
                "Kierownik: kończę przekazywanie zdarzeń do loggera."
            )) {
            simulation_result = EXIT_FAILURE;
        }

        if (!error_close_fd(
                logger_write_fd,
                "Kierownik: nie udało się zamknąć potoku loggera."
            )) {
            simulation_result = EXIT_FAILURE;
        }

        logger_write_fd = -1;
    }

    if (logger_pid != -1) {
        if (!manager_wait_for_process(
                logger_pid,
                "logger",
                0
            )) {
            simulation_result = EXIT_FAILURE;
        }

        status.active_logger = 0;
    }

    if (!manager_report_state(
            &status,
            config,
            &shared_memory
        )) {
        simulation_result = EXIT_FAILURE;
    }

    printf(
        "Kierownik: odłączam i usuwam pamięć współdzieloną.\n"
    );

    if (!error_flush_stream(
            stdout,
            "Kierownik: nie udało się opróżnić bufora wyjścia."
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (!shared_memory_detach(&shared_memory)) {
        simulation_result = EXIT_FAILURE;
    }

    if (!shared_memory_remove(&shared_memory)) {
        simulation_result = EXIT_FAILURE;
    }

    if (simulation_result == EXIT_SUCCESS) {
        printf(
            "Kierownik: prosta symulacja zakończyła się "
            "pomyślnie.\n"
        );
    } else {
        printf(
            "Kierownik: symulacja zakończyła się błędem.\n"
        );
    }

    return simulation_result;
}
