#include "manager.h"

#include "client.h"
#include "error.h"
#include "logger.h"
#include "roles.h"
#include "shared_memory.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum {
    MANAGER_REGISTERED_CHILD_LIMIT = MAX_CLIENT_NUMBER + MAX_CASHIERS + 2,
    MANAGER_FIFO_COMMAND_LIMIT = 64
};

static volatile sig_atomic_t manager_open_cashier_requested = 0;
static volatile sig_atomic_t manager_close_cashier_requested = 0;
static volatile sig_atomic_t manager_evacuation_requested = 0;
static volatile sig_atomic_t manager_evacuation_reported = 0;
static volatile sig_atomic_t manager_signal_error_number = 0;
static volatile sig_atomic_t manager_registered_child_count = 0;
static pid_t manager_registered_children[MANAGER_REGISTERED_CHILD_LIMIT];

typedef struct {
    SharedMemory *memory;
    const RestaurantConfig *config;
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    int stop_requested;
    int thread_failed;
    int started;
} ManagerStatusPanel;

static void manager_signal_handler(int signal_number)
{
    if (signal_number == SIGUSR1) {
        manager_open_cashier_requested = 1;
        return;
    }

    if (signal_number == SIGUSR2) {
        manager_close_cashier_requested = 1;
        return;
    }

    if (signal_number == SIGTERM) {
        int index;

        manager_evacuation_requested = 1;

        for (index = 0;
             index < manager_registered_child_count;
             index++) {
            if (manager_registered_children[index] <= 0) {
                continue;
            }

            errno = 0;

            if (kill(
                    manager_registered_children[index],
                    SIGTERM
                ) == -1) {
                manager_signal_error_number = errno;
            }
        }
    }
}

static void manager_register_child(pid_t process_id)
{
    sig_atomic_t count = manager_registered_child_count;

    if (process_id <= 0 || count >= MANAGER_REGISTERED_CHILD_LIMIT) {
        return;
    }

    manager_registered_children[count] = process_id;
    manager_registered_child_count = count + 1;
}

static void manager_unregister_child(pid_t process_id)
{
    sig_atomic_t count = manager_registered_child_count;
    int index;

    for (index = 0; index < count; index++) {
        if (manager_registered_children[index] == process_id) {
            manager_registered_children[index] = -1;
            return;
        }
    }
}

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

static void manager_report_thread_error(
    const char *operation,
    int error_number,
    const char *message
)
{
    errno = error_number;
    error_report_system(operation, message);
}

static int manager_status_panel_print(
    const ManagerStatusPanel *panel
)
{
    RestaurantSharedData snapshot;
    int index;

    if (panel == NULL || panel->memory == NULL ||
        panel->config == NULL) {
        fprintf(
            stderr,
            "Błąd panelu statusu: nieprawidłowe dane panelu.\n"
        );
        return 0;
    }

    if (!shared_memory_read_snapshot(panel->memory, &snapshot)) {
        fprintf(
            stderr,
            "Panel statusu: nie udało się odczytać wspólnego stanu.\n"
        );
        return 0;
    }

    printf(
        "\nPanel statusu kierownika (aktualizacja %lu):\n",
        snapshot.update_number
    );
    printf(
        "  Cykl życia: %s; klienci: %d/%d; zakończeni: %d/%d.\n",
        lifecycle_state_name(snapshot.status.lifecycle),
        snapshot.status.customers_inside,
        panel->config->max_customers,
        snapshot.status.completed_clients,
        panel->config->client_count
    );
    printf(
        "  Aktywne kasy: %d; kucharz: %s; logger: %s.\n",
        snapshot.status.active_cashiers,
        snapshot.status.active_cook ? "tak" : "nie",
        snapshot.status.active_logger ? "tak" : "nie"
    );

    printf("  Kolejki kas: ");

    for (index = 0; index < MAX_CASHIERS; index++) {
        printf(
            "%d=%d%s",
            index + FIRST_CASHIER_NUMBER,
            snapshot.status.cashier_queue_lengths[index],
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

    printf("  Pojemniki: ");

    for (index = 0; index < MENU_ITEM_COUNT; index++) {
        printf(
            "%s=%d/%d%s",
            container_product_name(index),
            snapshot.containers.current_stock[index],
            snapshot.containers.maximum_capacity[index],
            index + 1 == MENU_ITEM_COUNT ? ".\n" : ", "
        );
    }

    if (!error_flush_stream(
            stdout,
            "Panel statusu: nie udało się opróżnić bufora wyjścia."
        )) {
        return 0;
    }

    return 1;
}

static void *manager_status_panel_thread(void *argument)
{
    ManagerStatusPanel *panel = argument;

    if (panel == NULL) {
        fprintf(
            stderr,
            "Błąd panelu statusu: wątek otrzymał puste dane.\n"
        );
        return NULL;
    }

    for (;;) {
        struct timespec deadline;
        int mutex_result;
        int wait_result;

        mutex_result = pthread_mutex_lock(&panel->mutex);

        if (mutex_result != 0) {
            manager_report_thread_error(
                "Błąd systemowy pthread_mutex_lock",
                mutex_result,
                "Panel statusu: nie udało się zająć muteksu."
            );
            panel->thread_failed = 1;
            return NULL;
        }

        if (panel->stop_requested) {
            mutex_result = pthread_mutex_unlock(&panel->mutex);

            if (mutex_result != 0) {
                manager_report_thread_error(
                    "Błąd systemowy pthread_mutex_unlock",
                    mutex_result,
                    "Panel statusu: nie udało się zwolnić muteksu."
                );
                panel->thread_failed = 1;
            }

            return NULL;
        }

        errno = 0;

        if (clock_gettime(CLOCK_REALTIME, &deadline) == -1) {
            int error_number = errno;

            manager_report_thread_error(
                "Błąd systemowy clock_gettime",
                error_number,
                "Panel statusu: nie udało się wyznaczyć czasu oczekiwania."
            );
            panel->thread_failed = 1;

            mutex_result = pthread_mutex_unlock(&panel->mutex);

            if (mutex_result != 0) {
                manager_report_thread_error(
                    "Błąd systemowy pthread_mutex_unlock",
                    mutex_result,
                    "Panel statusu: nie udało się zwolnić muteksu."
                );
            }

            return NULL;
        }

        deadline.tv_sec++;

        wait_result = pthread_cond_timedwait(
            &panel->condition,
            &panel->mutex,
            &deadline
        );

        mutex_result = pthread_mutex_unlock(&panel->mutex);

        if (mutex_result != 0) {
            manager_report_thread_error(
                "Błąd systemowy pthread_mutex_unlock",
                mutex_result,
                "Panel statusu: nie udało się zwolnić muteksu."
            );
            panel->thread_failed = 1;
            return NULL;
        }

        if (wait_result != 0 && wait_result != ETIMEDOUT) {
            manager_report_thread_error(
                "Błąd systemowy pthread_cond_timedwait",
                wait_result,
                "Panel statusu: oczekiwanie na odświeżenie nie powiodło się."
            );
            panel->thread_failed = 1;
            return NULL;
        }

        if (wait_result == ETIMEDOUT &&
            !manager_status_panel_print(panel)) {
            panel->thread_failed = 1;
            return NULL;
        }
    }
}

static int manager_status_panel_start(
    ManagerStatusPanel *panel,
    SharedMemory *memory,
    const RestaurantConfig *config
)
{
    int thread_result;

    if (panel == NULL || memory == NULL || config == NULL) {
        fprintf(
            stderr,
            "Błąd panelu statusu: nieprawidłowe dane uruchamiania.\n"
        );
        return 0;
    }

    panel->memory = memory;
    panel->config = config;
    panel->stop_requested = 0;
    panel->thread_failed = 0;
    panel->started = 0;

    thread_result = pthread_mutex_init(&panel->mutex, NULL);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_mutex_init",
            thread_result,
            "Panel statusu: nie udało się utworzyć muteksu."
        );
        return 0;
    }

    thread_result = pthread_cond_init(&panel->condition, NULL);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_cond_init",
            thread_result,
            "Panel statusu: nie udało się utworzyć zmiennej warunkowej."
        );

        thread_result = pthread_mutex_destroy(&panel->mutex);

        if (thread_result != 0) {
            manager_report_thread_error(
                "Błąd systemowy pthread_mutex_destroy",
                thread_result,
                "Panel statusu: nie udało się usunąć muteksu."
            );
        }

        return 0;
    }

    thread_result = pthread_create(
        &panel->thread,
        NULL,
        manager_status_panel_thread,
        panel
    );

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_create",
            thread_result,
            "Panel statusu: nie udało się uruchomić wątku."
        );

        thread_result = pthread_cond_destroy(&panel->condition);

        if (thread_result != 0) {
            manager_report_thread_error(
                "Błąd systemowy pthread_cond_destroy",
                thread_result,
                "Panel statusu: nie udało się usunąć zmiennej warunkowej."
            );
        }

        thread_result = pthread_mutex_destroy(&panel->mutex);

        if (thread_result != 0) {
            manager_report_thread_error(
                "Błąd systemowy pthread_mutex_destroy",
                thread_result,
                "Panel statusu: nie udało się usunąć muteksu."
            );
        }

        return 0;
    }

    panel->started = 1;
    return 1;
}

static int manager_status_panel_stop(
    ManagerStatusPanel *panel
)
{
    int thread_result;
    int panel_result = 1;
    int thread_failed;

    if (panel == NULL || !panel->started) {
        return 1;
    }

    thread_result = pthread_mutex_lock(&panel->mutex);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_mutex_lock",
            thread_result,
            "Panel statusu: nie udało się zająć muteksu podczas zamykania."
        );
        return 0;
    }

    panel->stop_requested = 1;

    thread_result = pthread_cond_broadcast(&panel->condition);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_cond_broadcast",
            thread_result,
            "Panel statusu: nie udało się obudzić wątku."
        );
        panel_result = 0;
    }

    thread_result = pthread_mutex_unlock(&panel->mutex);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_mutex_unlock",
            thread_result,
            "Panel statusu: nie udało się zwolnić muteksu podczas zamykania."
        );
        panel_result = 0;
    }

    thread_result = pthread_join(panel->thread, NULL);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_join",
            thread_result,
            "Panel statusu: nie udało się dołączyć zakończenia wątku."
        );
        return 0;
    }

    thread_result = pthread_mutex_trylock(&panel->mutex);

    if (thread_result == 0) {
        thread_failed = panel->thread_failed;

        thread_result = pthread_mutex_unlock(&panel->mutex);

        if (thread_result != 0) {
            manager_report_thread_error(
                "Błąd systemowy pthread_mutex_unlock",
                thread_result,
                "Panel statusu: nie udało się odczytać stanu wątku."
            );
            panel_result = 0;
        }

        if (thread_failed) {
            panel_result = 0;
        }
    } else {
        manager_report_thread_error(
            "Błąd systemowy pthread_mutex_trylock",
            thread_result,
            "Panel statusu: nie udało się sprawdzić stanu wątku."
        );
        panel_result = 0;
    }

    thread_result = pthread_cond_destroy(&panel->condition);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_cond_destroy",
            thread_result,
            "Panel statusu: nie udało się usunąć zmiennej warunkowej."
        );
        panel_result = 0;
    }

    thread_result = pthread_mutex_destroy(&panel->mutex);

    if (thread_result != 0) {
        manager_report_thread_error(
            "Błąd systemowy pthread_mutex_destroy",
            thread_result,
            "Panel statusu: nie udało się usunąć muteksu."
        );
        panel_result = 0;
    }

    panel->started = 0;
    return panel_result;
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

static int manager_install_signal_handlers(void)
{
    struct sigaction action;

    if (sigemptyset(&action.sa_mask) == -1) {
        error_report_system(
            "Błąd systemowy sigemptyset",
            "Kierownik: nie udało się przygotować maski sygnałów."
        );
        return 0;
    }

    action.sa_handler = manager_signal_handler;
    action.sa_flags = 0;

    if (sigaction(SIGUSR1, &action, NULL) == -1) {
        error_report_system(
            "Błąd systemowy sigaction",
            "Kierownik: nie udało się obsłużyć sygnału otwarcia kasy."
        );
        return 0;
    }

    if (sigaction(SIGUSR2, &action, NULL) == -1) {
        error_report_system(
            "Błąd systemowy sigaction",
            "Kierownik: nie udało się obsłużyć sygnału zamknięcia kasy."
        );
        return 0;
    }

    if (sigaction(SIGTERM, &action, NULL) == -1) {
        error_report_system(
            "Błąd systemowy sigaction",
            "Kierownik: nie udało się obsłużyć sygnału ewakuacji."
        );
        return 0;
    }

    return 1;
}

static int manager_create_command_fifo(
    const char *program_path,
    char *fifo_path,
    size_t fifo_path_size,
    int *fifo_fd
)
{
    struct stat fifo_status;
    int written_characters;

    if (program_path == NULL || *program_path == '\0' ||
        fifo_path == NULL || fifo_path_size == 0 || fifo_fd == NULL) {
        fprintf(
            stderr,
            "Błąd kierownika: nieprawidłowe dane tworzenia FIFO.\n"
        );
        return 0;
    }

    written_characters = snprintf(
        fifo_path,
        fifo_path_size,
        "%s.commands.fifo",
        program_path
    );

    if (written_characters < 0 ||
        (size_t)written_characters >= fifo_path_size) {
        fprintf(
            stderr,
            "Błąd kierownika: ścieżka FIFO jest zbyt długa.\n"
        );
        return 0;
    }

    errno = 0;

    if (mkfifo(fifo_path, 0600) == -1 && errno != EEXIST) {
        error_report_system(
            "Błąd systemowy mkfifo",
            "Kierownik: nie udało się utworzyć FIFO poleceń."
        );
        return 0;
    }

    errno = 0;

    if (stat(fifo_path, &fifo_status) == -1) {
        error_report_system(
            "Błąd systemowy stat",
            "Kierownik: nie udało się sprawdzić pliku FIFO poleceń."
        );
        return 0;
    }

    if (!S_ISFIFO(fifo_status.st_mode)) {
        fprintf(
            stderr,
            "Błąd kierownika: istniejąca ścieżka poleceń nie jest FIFO.\n"
        );
        return 0;
    }

    errno = 0;

    *fifo_fd = open(
        fifo_path,
        O_RDWR | O_NONBLOCK
    );

    if (*fifo_fd == -1) {
        error_report_system(
            "Błąd systemowy open",
            "Kierownik: nie udało się otworzyć FIFO poleceń."
        );
        return 0;
    }

    return 1;
}

static int manager_reset_command_process_signals(void)
{
    struct sigaction action;

    if (sigemptyset(&action.sa_mask) == -1) {
        error_report_system(
            "Błąd systemowy sigemptyset",
            "Proces poleceń FIFO: nie udało się przygotować maski sygnałów."
        );
        return 0;
    }

    action.sa_handler = SIG_DFL;
    action.sa_flags = 0;

    if (sigaction(SIGUSR1, &action, NULL) == -1 ||
        sigaction(SIGUSR2, &action, NULL) == -1 ||
        sigaction(SIGTERM, &action, NULL) == -1) {
        error_report_system(
            "Błąd systemowy sigaction",
            "Proces poleceń FIFO: nie udało się przywrócić sygnałów."
        );
        return 0;
    }

    return 1;
}

static int manager_command_signal(const char *command)
{
    if (command == NULL) {
        return 0;
    }

    if (strcmp(command, "1") == 0 || strcmp(command, "OPEN") == 0) {
        return SIGUSR1;
    }

    if (strcmp(command, "2") == 0 || strcmp(command, "CLOSE") == 0) {
        return SIGUSR2;
    }

    if (strcmp(command, "3") == 0 ||
        strcmp(command, "EVACUATE") == 0) {
        return SIGTERM;
    }

    return 0;
}

static int manager_process_fifo_command(
    char *command,
    pid_t manager_pid
)
{
    size_t command_length;
    int signal_number;

    if (command == NULL) {
        return 0;
    }

    command_length = strlen(command);

    while (command_length > 0 &&
           isspace((unsigned char)command[command_length - 1])) {
        command[command_length - 1] = '\0';
        command_length--;
    }

    while (*command != '\0' && isspace((unsigned char)*command)) {
        command++;
    }

    signal_number = manager_command_signal(command);

    if (signal_number == 0) {
        fprintf(
            stderr,
            "Błąd FIFO: nieznane polecenie '%s'. Użyj 1, 2 albo 3.\n",
            command
        );
        return 1;
    }

    errno = 0;

    if (kill(manager_pid, signal_number) == -1) {
        if (errno == ESRCH) {
            return 0;
        }

        error_report_system(
            "Błąd systemowy kill",
            "Proces poleceń FIFO: nie udało się przekazać sygnału kierownikowi."
        );
        return 0;
    }

    printf(
        "Proces poleceń FIFO: przekazano kierownikowi polecenie '%s'.\n",
        command
    );

    return 1;
}

static int manager_command_process_run(
    int fifo_fd,
    pid_t manager_pid
)
{
    char command[MANAGER_FIFO_COMMAND_LIMIT];
    size_t command_length = 0;

    for (;;) {
        char character;
        ssize_t read_bytes;

        errno = 0;
        read_bytes = read(fifo_fd, &character, sizeof(character));

        if (read_bytes == -1) {
            if (errno == EINTR) {
                continue;
            }

            error_report_system(
                "Błąd systemowy read",
                "Proces poleceń FIFO: nie udało się odczytać polecenia."
            );
            return 0;
        }

        if (read_bytes == 0) {
            return 1;
        }

        if (character != '\n') {
            if (command_length + 1 >= sizeof(command)) {
                fprintf(
                    stderr,
                    "Błąd FIFO: polecenie jest zbyt długie.\n"
                );
                command_length = 0;
                continue;
            }

            command[command_length] = character;
            command_length++;
            continue;
        }

        command[command_length] = '\0';

        if (!manager_process_fifo_command(command, manager_pid)) {
            return 1;
        }

        command_length = 0;
    }
}

static pid_t manager_start_command_process(
    int fifo_fd
)
{
    pid_t process_id;

    errno = 0;
    process_id = fork();

    if (process_id == -1) {
        error_report_system(
            "Błąd systemowy fork",
            "Kierownik: nie udało się utworzyć procesu obsługi FIFO."
        );
        return -1;
    }

    if (process_id == 0) {
        int file_flags;
        int procedure_result;

        if (!manager_reset_command_process_signals()) {
            _exit(EXIT_FAILURE);
        }

        errno = 0;
        file_flags = fcntl(fifo_fd, F_GETFL);

        if (file_flags == -1) {
            error_report_system(
                "Błąd systemowy fcntl",
                "Proces poleceń FIFO: nie udało się odczytać trybu FIFO."
            );
            _exit(EXIT_FAILURE);
        }

        errno = 0;

        if (fcntl(fifo_fd, F_SETFL, file_flags & ~O_NONBLOCK) == -1) {
            error_report_system(
                "Błąd systemowy fcntl",
                "Proces poleceń FIFO: nie udało się włączyć blokującego "
                "odczytu FIFO."
            );
            _exit(EXIT_FAILURE);
        }

        procedure_result = manager_command_process_run(
            fifo_fd,
            getppid()
        );

        if (!error_close_fd(
                fifo_fd,
                "Proces poleceń FIFO: nie udało się zamknąć FIFO."
            )) {
            procedure_result = 0;
        }

        _exit(procedure_result ? EXIT_SUCCESS : EXIT_FAILURE);
    }

    return process_id;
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

static int manager_open_cashier_by_command(
    SharedMemory *memory,
    int log_write_fd
)
{
    RestaurantSharedData snapshot;
    RestaurantQueueMessage message;
    int cashier_number = 0;
    int index;

    if (!shared_memory_read_snapshot(memory, &snapshot)) {
        return 0;
    }

    for (index = 0; index < MAX_CASHIERS; index++) {
        if (snapshot.status.cashier_states[index] ==
                RESTAURANT_CASHIER_CLOSED) {
            cashier_number = index + FIRST_CASHIER_NUMBER;
            break;
        }
    }

    if (cashier_number == 0) {
        printf(
            "Kierownik: polecenie otwarcia kasy odrzucone; "
            "wszystkie stanowiska są już otwarte albo zamykane.\n"
        );
        return 1;
    }

    if (!shared_memory_open_cashier(memory, cashier_number)) {
        return 0;
    }

    message = (RestaurantQueueMessage){
        .message_type = shared_memory_cashier_order_type(cashier_number),
        .kind = RESTAURANT_MESSAGE_CASHIER_OPEN,
        .cashier_number = cashier_number
    };

    if (!shared_memory_send_message(memory, &message)) {
        return 0;
    }

    printf(
        "Kierownik: polecenie sygnału 1 otworzyło kasę %d.\n",
        cashier_number
    );

    if (!manager_log_event(
            log_write_fd,
            "Kierownik: ręcznie otwarto stanowisko kasowe."
        )) {
        return 0;
    }

    return 1;
}

static int manager_close_cashier_by_command(
    SharedMemory *memory,
    int log_write_fd
)
{
    int cashier_number;

    if (!shared_memory_close_least_loaded_cashier(
            memory,
            &cashier_number
        )) {
        return 1;
    }

    printf(
        "Kierownik: polecenie sygnału 2 rozpoczęło zamykanie kasy %d "
        "z najkrótszą kolejką.\n",
        cashier_number
    );

    if (!manager_log_event(
            log_write_fd,
            "Kierownik: ręcznie rozpoczęto zamykanie stanowiska kasowego."
        )) {
        return 0;
    }

    return 1;
}

static int manager_process_pending_commands(
    SharedMemory *memory,
    int log_write_fd
)
{
    int command_result = 1;

    if (manager_signal_error_number != 0) {
        errno = (int)manager_signal_error_number;
        error_report_system(
            "Błąd systemowy kill",
            "Kierownik: nie udało się wysłać sygnału do procesu potomnego."
        );
        manager_signal_error_number = 0;
        command_result = 0;
    }

    if (manager_open_cashier_requested) {
        manager_open_cashier_requested = 0;

        if (!manager_open_cashier_by_command(memory, log_write_fd)) {
            command_result = 0;
        }
    }

    if (manager_close_cashier_requested) {
        manager_close_cashier_requested = 0;

        if (!manager_close_cashier_by_command(memory, log_write_fd)) {
            command_result = 0;
        }
    }

    if (manager_evacuation_requested &&
        !manager_evacuation_reported) {
        manager_evacuation_reported = 1;
        printf(
            "Kierownik: otrzymano sygnał 3; rozpoczęto natychmiastową "
            "ewakuację klientów i obsługi.\n"
        );

        if (!manager_log_event(
                log_write_fd,
                "Kierownik: rozpoczęto ewakuację po sygnale SIGTERM."
            )) {
            command_result = 0;
        }
    }

    return command_result;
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
    manager_register_child(process_id);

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
    manager_register_child(process_id);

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

static int manager_raise_evacuation(void)
{
    errno = 0;

    if (raise(SIGTERM) == -1) {
        error_report_system(
            "Błąd systemowy raise",
            "Kierownik: nie udało się uruchomić awaryjnej ewakuacji."
        );
        return 0;
    }

    return 1;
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

        if (!manager_raise_evacuation()) {
            return 0;
        }

        return 0;
    }

    manager_unregister_child(process_id);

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

static int manager_cleanup_registered_children(void)
{
    int cleanup_result = 1;
    sig_atomic_t child_count = manager_registered_child_count;
    int index;

    for (index = 0; index < child_count; index++) {
        pid_t process_id = manager_registered_children[index];
        int process_status = 0;
        pid_t waited_pid;

        if (process_id <= 0) {
            continue;
        }

        errno = 0;

        if (kill(process_id, SIGTERM) == -1 && errno != ESRCH) {
            error_report_system(
                "Błąd systemowy kill",
                "Kierownik: nie udało się zakończyć pozostawionego "
                "procesu potomnego."
            );
            cleanup_result = 0;
        }

        do {
            errno = 0;
            waited_pid = waitpid(
                process_id,
                &process_status,
                0
            );
        } while (waited_pid == -1 && errno == EINTR);

        if (waited_pid == -1 && errno != ECHILD) {
            error_report_system(
                "Błąd systemowy waitpid",
                "Kierownik: nie udało się odebrać pozostawionego "
                "procesu potomnego."
            );
            cleanup_result = 0;
        }

        manager_unregister_child(process_id);
    }

    return cleanup_result;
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
    ManagerStatusPanel status_panel = {
        .memory = NULL,
        .config = NULL,
        .stop_requested = 0,
        .thread_failed = 0,
        .started = 0
    };

    pid_t logger_pid = -1;
    pid_t cook_pid = -1;
    pid_t command_pid = -1;
    pid_t cashier_pids[MAX_CASHIERS];
    pid_t client_pids[MAX_CLIENT_NUMBER];
    pid_t cashier_pid;
    pid_t client_pid;

    int logger_write_fd = -1;
    int command_fifo_fd = -1;
    int cook_read_fd = -1;
    int cashier_read_fds[MAX_CASHIERS];
    int client_read_fds[MAX_CLIENT_NUMBER];
    int cashier_count = 0;
    int client_count = 0;
    int simulation_result = EXIT_SUCCESS;
    int command_fifo_created = 0;
    char command_fifo_path[PATH_MAX];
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

    if (!manager_install_signal_handlers()) {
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

    if (!manager_status_panel_start(
            &status_panel,
            &shared_memory,
            config
        )) {
        simulation_result = EXIT_FAILURE;
    } else {
        printf(
            "Kierownik: uruchomiono wątek panelu statusu.\n"
        );
    }

    printf(
        "Kierownik: tworzę FIFO poleceń dla ręcznego sterowania kasami.\n"
    );

    if (!manager_create_command_fifo(
            program_path,
            command_fifo_path,
            sizeof(command_fifo_path),
            &command_fifo_fd
        )) {
        simulation_result = EXIT_FAILURE;
    } else {
        command_fifo_created = 1;
        command_pid = manager_start_command_process(command_fifo_fd);

        if (command_pid == -1) {
            simulation_result = EXIT_FAILURE;
        } else {
            printf(
                "Kierownik: FIFO poleceń jest dostępne pod ścieżką %s.\n",
                command_fifo_path
            );
            printf(
                "Kierownik: polecenia FIFO: 1=otwarcie, 2=zamknięcie, "
                "3=ewakuacja.\n"
            );
        }
    }

    if (!manager_process_pending_commands(
            &shared_memory,
            -1
        )) {
        simulation_result = EXIT_FAILURE;
    }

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
            if (manager_evacuation_requested) {
                break;
            }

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
            if (manager_evacuation_requested) {
                break;
            }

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
            if (manager_evacuation_requested) {
                break;
            }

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

        if (client_count < config->client_count &&
            !manager_evacuation_requested) {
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

            if (!manager_process_pending_commands(
                    &shared_memory,
                    logger_write_fd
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

    if (!manager_process_pending_commands(
            &shared_memory,
            logger_write_fd
        )) {
        simulation_result = EXIT_FAILURE;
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

    if (!manager_cleanup_registered_children()) {
        simulation_result = EXIT_FAILURE;
    }

    if (!manager_report_state(
            &status,
            config,
            &shared_memory
        )) {
        simulation_result = EXIT_FAILURE;
    }

    if (command_pid != -1) {
        errno = 0;

        if (kill(command_pid, SIGTERM) == -1 && errno != ESRCH) {
            error_report_system(
                "Błąd systemowy kill",
                "Kierownik: nie udało się zakończyć procesu obsługi FIFO."
            );
            simulation_result = EXIT_FAILURE;
        }

        if (!manager_wait_for_process(
                command_pid,
                "proces poleceń FIFO",
                0
            )) {
            simulation_result = EXIT_FAILURE;
        }

        command_pid = -1;
    }

    if (command_fifo_fd >= 0) {
        if (!error_close_fd(
                command_fifo_fd,
                "Kierownik: nie udało się zamknąć FIFO poleceń."
            )) {
            simulation_result = EXIT_FAILURE;
        }

        command_fifo_fd = -1;
    }

    if (command_fifo_created) {
        errno = 0;

        if (unlink(command_fifo_path) == -1 && errno != ENOENT) {
            error_report_system(
                "Błąd systemowy unlink",
                "Kierownik: nie udało się usunąć FIFO poleceń."
            );
            simulation_result = EXIT_FAILURE;
        }

        command_fifo_created = 0;
    }

    if (!manager_status_panel_stop(&status_panel)) {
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

    if (!shared_memory_cleanup(&shared_memory)) {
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
