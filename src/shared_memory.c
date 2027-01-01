#include "shared_memory.h"

#include "error.h"

#include <errno.h>
#include <stdio.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/shm.h>

union shared_memory_semun {
    int value;
    struct semid_ds *buffer;
    unsigned short *array;
};

static int shared_memory_get_key(
    const char *key_path,
    int project_id,
    key_t *key
)
{
    if (key_path == NULL || *key_path == '\0' || key == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nieprawidłowa ścieżka klucza.\n"
        );
        return 0;
    }

    errno = 0;
    *key = ftok(
        key_path,
        project_id
    );

    if (*key == (key_t)-1) {
        error_report_system(
            "Błąd systemowy ftok",
            "Pamięć współdzielona: nie udało się utworzyć klucza."
        );
        return 0;
    }

    return 1;
}

static int shared_memory_validate(
    const SharedMemory *memory
)
{
    if (memory == NULL || memory->segment_id < 0 ||
        memory->semaphore_id < 0 || memory->message_queue_id < 0 ||
        memory->data == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nieprawidłowy uchwyt IPC.\n"
        );
        return 0;
    }

    return 1;
}

static int shared_memory_change_semaphore(
    SharedMemory *memory,
    unsigned short semaphore_index,
    short semaphore_change,
    const char *error_message
)
{
    struct sembuf operation = {
        .sem_num = semaphore_index,
        .sem_op = semaphore_change,
        .sem_flg = SEM_UNDO
    };
    int operation_result;

    if (!shared_memory_validate(memory)) {
        return 0;
    }

    do {
        errno = 0;
        operation_result = semop(
            memory->semaphore_id,
            &operation,
            1
        );
    } while (operation_result == -1 && errno == EINTR);

    if (operation_result == -1) {
        error_report_system(
            "Błąd systemowy semop",
            error_message
        );
        return 0;
    }

    return 1;
}

static int shared_memory_lock(
    SharedMemory *memory
)
{
    return shared_memory_change_semaphore(
        memory,
        SHARED_MEMORY_MUTEX_INDEX,
        -1,
        "Pamięć współdzielona: nie udało się zająć semafora."
    );
}

static int shared_memory_unlock(
    SharedMemory *memory
)
{
    return shared_memory_change_semaphore(
        memory,
        SHARED_MEMORY_MUTEX_INDEX,
        1,
        "Pamięć współdzielona: nie udało się zwolnić semafora."
    );
}

int shared_memory_create(
    const char *key_path,
    const RestaurantConfig *config,
    const RestaurantStatus *initial_status,
    SharedMemory *memory
)
{
    key_t shared_memory_key;
    key_t semaphore_key;
    key_t message_queue_key;
    int segment_id;
    int semaphore_id;
    int message_queue_id;
    int index;
    void *attached_address;
    union shared_memory_semun semaphore_argument;

    if (config == NULL || initial_status == NULL || memory == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak danych inicjalizacyjnych.\n"
        );
        return 0;
    }

    if (config->max_customers < 1) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: pojemność restauracji "
            "musi być dodatnia.\n"
        );
        return 0;
    }

    memory->segment_id = -1;
    memory->semaphore_id = -1;
    memory->message_queue_id = -1;
    memory->data = NULL;

    if (!shared_memory_get_key(
            key_path,
            SHARED_MEMORY_PROJECT_ID,
            &shared_memory_key
        ) ||
        !shared_memory_get_key(
            key_path,
            SHARED_MEMORY_SEMAPHORE_PROJECT_ID,
            &semaphore_key
        ) ||
        !shared_memory_get_key(
            key_path,
            SHARED_MEMORY_MESSAGE_QUEUE_PROJECT_ID,
            &message_queue_key
        )) {
        return 0;
    }

    errno = 0;
    segment_id = shmget(
        shared_memory_key,
        sizeof(RestaurantSharedData),
        IPC_CREAT | IPC_EXCL | 0600
    );

    if (segment_id == -1) {
        error_report_system(
            "Błąd systemowy shmget",
            "Pamięć współdzielona: nie udało się utworzyć segmentu."
        );
        return 0;
    }

    memory->segment_id = segment_id;

    errno = 0;
    attached_address = shmat(
        segment_id,
        NULL,
        0
    );

    if (attached_address == (void *)-1) {
        error_report_system(
            "Błąd systemowy shmat",
            "Pamięć współdzielona: nie udało się dołączyć segmentu."
        );

        if (!shared_memory_remove(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się posprzątać "
                "segmentu po błędzie shmat().\n"
            );
        }

        return 0;
    }

    memory->data = attached_address;
    memory->data->config = *config;
    memory->data->status = *initial_status;

    for (index = 0; index < MENU_ITEM_COUNT; index++) {
        memory->data->containers.current_stock[index] = 0;
        memory->data->containers.maximum_capacity[index] =
            config->container_capacity[index];
    }

    memory->data->update_number = 1UL;

    errno = 0;
    semaphore_id = semget(
        semaphore_key,
        SHARED_MEMORY_SEMAPHORE_COUNT,
        IPC_CREAT | IPC_EXCL | 0600
    );

    if (semaphore_id == -1) {
        error_report_system(
            "Błąd systemowy semget",
            "Pamięć współdzielona: nie udało się utworzyć semafora."
        );

        if (!shared_memory_detach(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się odłączyć segmentu "
                "po błędzie semget().\n"
            );
        }

        if (!shared_memory_remove(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się usunąć segmentu "
                "po błędzie semget().\n"
            );
        }

        return 0;
    }

    memory->semaphore_id = semaphore_id;
    semaphore_argument.value = 1;

    errno = 0;
    if (semctl(
            semaphore_id,
            SHARED_MEMORY_MUTEX_INDEX,
            SETVAL,
            semaphore_argument
        ) == -1) {
        error_report_system(
            "Błąd systemowy semctl",
            "Pamięć współdzielona: nie udało się ustawić semafora."
        );

        if (!shared_memory_detach(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się odłączyć segmentu "
                "po błędzie semctl().\n"
            );
        }

        if (!shared_memory_remove(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się usunąć IPC "
                "po błędzie semctl().\n"
            );
        }

        return 0;
    }

    semaphore_argument.value = config->max_customers;

    errno = 0;
    if (semctl(
            semaphore_id,
            SHARED_MEMORY_CAPACITY_INDEX,
            SETVAL,
            semaphore_argument
        ) == -1) {
        error_report_system(
            "Błąd systemowy semctl",
            "Pamięć współdzielona: nie udało się ustawić limitu "
            "klientów."
        );

        if (!shared_memory_detach(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się odłączyć segmentu "
                "po błędzie limitu klientów.\n"
            );
        }

        if (!shared_memory_remove(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się usunąć IPC "
                "po błędzie limitu klientów.\n"
            );
        }

        return 0;
    }

    errno = 0;
    message_queue_id = msgget(
        message_queue_key,
        IPC_CREAT | IPC_EXCL | 0600
    );

    if (message_queue_id == -1) {
        error_report_system(
            "Błąd systemowy msgget",
            "Pamięć współdzielona: nie udało się utworzyć kolejki "
            "komunikatów."
        );

        if (!shared_memory_detach(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się odłączyć segmentu "
                "po błędzie msgget().\n"
            );
        }

        if (!shared_memory_remove(memory)) {
            fprintf(
                stderr,
                "Pamięć współdzielona: nie udało się usunąć IPC "
                "po błędzie msgget().\n"
            );
        }

        return 0;
    }

    memory->message_queue_id = message_queue_id;

    return 1;
}

int shared_memory_attach(
    const char *key_path,
    SharedMemory *memory
)
{
    key_t shared_memory_key;
    key_t semaphore_key;
    key_t message_queue_key;
    int segment_id;
    int semaphore_id;
    int message_queue_id;
    void *attached_address;

    if (memory == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak uchwytu segmentu.\n"
        );
        return 0;
    }

    memory->segment_id = -1;
    memory->semaphore_id = -1;
    memory->message_queue_id = -1;
    memory->data = NULL;

    if (!shared_memory_get_key(
            key_path,
            SHARED_MEMORY_PROJECT_ID,
            &shared_memory_key
        ) ||
        !shared_memory_get_key(
            key_path,
            SHARED_MEMORY_SEMAPHORE_PROJECT_ID,
            &semaphore_key
        ) ||
        !shared_memory_get_key(
            key_path,
            SHARED_MEMORY_MESSAGE_QUEUE_PROJECT_ID,
            &message_queue_key
        )) {
        return 0;
    }

    errno = 0;
    segment_id = shmget(
        shared_memory_key,
        sizeof(RestaurantSharedData),
        0600
    );

    if (segment_id == -1) {
        error_report_system(
            "Błąd systemowy shmget",
            "Pamięć współdzielona: nie udało się znaleźć segmentu."
        );
        return 0;
    }

    errno = 0;
    semaphore_id = semget(
        semaphore_key,
        SHARED_MEMORY_SEMAPHORE_COUNT,
        0600
    );

    if (semaphore_id == -1) {
        error_report_system(
            "Błąd systemowy semget",
            "Pamięć współdzielona: nie udało się znaleźć semafora."
        );
        return 0;
    }

    errno = 0;
    message_queue_id = msgget(
        message_queue_key,
        0600
    );

    if (message_queue_id == -1) {
        error_report_system(
            "Błąd systemowy msgget",
            "Pamięć współdzielona: nie udało się znaleźć kolejki "
            "komunikatów."
        );
        return 0;
    }

    errno = 0;
    attached_address = shmat(
        segment_id,
        NULL,
        0
    );

    if (attached_address == (void *)-1) {
        error_report_system(
            "Błąd systemowy shmat",
            "Pamięć współdzielona: nie udało się dołączyć segmentu."
        );
        return 0;
    }

    memory->segment_id = segment_id;
    memory->semaphore_id = semaphore_id;
    memory->message_queue_id = message_queue_id;
    memory->data = attached_address;

    return 1;
}

int shared_memory_publish_status(
    SharedMemory *memory,
    const RestaurantStatus *status
)
{
    int operation_result = 1;
    int active_cashiers;
    int women_bathroom_inside;
    int men_bathroom_inside;
    int accessible_bathroom_inside;
    int queue_lengths[RESTAURANT_CASHIER_LIMIT];
    RestaurantCashierState cashier_states[RESTAURANT_CASHIER_LIMIT];
    int index;

    if (status == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak stanu do opublikowania.\n"
        );
        return 0;
    }

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    active_cashiers = memory->data->status.active_cashiers;
    women_bathroom_inside = memory->data->status.women_bathroom_inside;
    men_bathroom_inside = memory->data->status.men_bathroom_inside;
    accessible_bathroom_inside =
        memory->data->status.accessible_bathroom_inside;

    for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
        queue_lengths[index] =
            memory->data->status.cashier_queue_lengths[index];
        cashier_states[index] = memory->data->status.cashier_states[index];
    }

    memory->data->status = *status;

    for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
        memory->data->status.cashier_queue_lengths[index] =
            queue_lengths[index];
        memory->data->status.cashier_states[index] = cashier_states[index];
    }

    memory->data->status.active_cashiers = active_cashiers;
    memory->data->status.women_bathroom_inside = women_bathroom_inside;
    memory->data->status.men_bathroom_inside = men_bathroom_inside;
    memory->data->status.accessible_bathroom_inside =
        accessible_bathroom_inside;

    memory->data->update_number++;

    if (!shared_memory_unlock(memory)) {
        operation_result = 0;
    }

    return operation_result;
}

int shared_memory_read_snapshot(
    SharedMemory *memory,
    RestaurantSharedData *snapshot
)
{
    int operation_result = 1;

    if (snapshot == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak miejsca na kopię stanu.\n"
        );
        return 0;
    }

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    *snapshot = *memory->data;

    if (!shared_memory_unlock(memory)) {
        operation_result = 0;
    }

    return operation_result;
}

SharedMemoryProductionResult shared_memory_produce_product(
    SharedMemory *memory,
    int product_index
)
{
    SharedMemoryProductionResult production_result;
    int current_stock;
    int maximum_capacity;

    if (product_index < 0 || product_index >= MENU_ITEM_COUNT) {
        fprintf(
            stderr,
            "Błąd kucharza: nieprawidłowy indeks produktu.\n"
        );
        return SHARED_MEMORY_PRODUCTION_ERROR;
    }

    if (!shared_memory_lock(memory)) {
        return SHARED_MEMORY_PRODUCTION_ERROR;
    }

    current_stock = memory->data->containers.current_stock[product_index];
    maximum_capacity =
        memory->data->containers.maximum_capacity[product_index];

    if (current_stock < 0 || maximum_capacity < 1 ||
        current_stock > maximum_capacity) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nieprawidłowy stan "
            "pojemnika.\n"
        );
        production_result = SHARED_MEMORY_PRODUCTION_ERROR;
    } else if (current_stock == maximum_capacity) {
        production_result = SHARED_MEMORY_PRODUCTION_FULL;
    } else {
        memory->data->containers.current_stock[product_index]++;
        memory->data->update_number++;
        production_result = SHARED_MEMORY_PRODUCTION_ADDED;
    }

    if (!shared_memory_unlock(memory)) {
        production_result = SHARED_MEMORY_PRODUCTION_ERROR;
    }

    return production_result;
}

SharedMemoryConsumptionResult shared_memory_take_product(
    SharedMemory *memory,
    int product_index
)
{
    SharedMemoryConsumptionResult consumption_result;
    int current_stock;
    int maximum_capacity;

    if (product_index < 0 || product_index >= MENU_ITEM_COUNT) {
        fprintf(
            stderr,
            "Błąd kasy: nieprawidłowy indeks produktu.\n"
        );
        return SHARED_MEMORY_CONSUMPTION_ERROR;
    }

    if (!shared_memory_lock(memory)) {
        return SHARED_MEMORY_CONSUMPTION_ERROR;
    }

    current_stock = memory->data->containers.current_stock[product_index];
    maximum_capacity =
        memory->data->containers.maximum_capacity[product_index];

    if (current_stock < 0 || maximum_capacity < 1 ||
        current_stock > maximum_capacity) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nieprawidłowy stan "
            "pojemnika.\n"
        );
        consumption_result = SHARED_MEMORY_CONSUMPTION_ERROR;
    } else if (current_stock == 0) {
        consumption_result = SHARED_MEMORY_CONSUMPTION_EMPTY;
    } else {
        memory->data->containers.current_stock[product_index]--;
        memory->data->update_number++;
        consumption_result = SHARED_MEMORY_CONSUMPTION_TAKEN;
    }

    if (!shared_memory_unlock(memory)) {
        consumption_result = SHARED_MEMORY_CONSUMPTION_ERROR;
    }

    return consumption_result;
}

int shared_memory_send_message(
    SharedMemory *memory,
    const RestaurantQueueMessage *message
)
{
    long expected_message_type;
    size_t message_size;

    if (!shared_memory_validate(memory) || message == NULL) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe dane wysyłania.\n"
        );
        return 0;
    }

    expected_message_type = RESTAURANT_QUEUE_MESSAGE_TYPE;

    if (message->kind == RESTAURANT_MESSAGE_ORDER) {
        if (message->priority_client) {
            expected_message_type = shared_memory_cashier_priority_order_type(
                message->cashier_number
            );
        } else {
            expected_message_type = shared_memory_cashier_order_type(
                message->cashier_number
            );
        }
    } else if (message->kind == RESTAURANT_MESSAGE_SHUTDOWN ||
               message->kind == RESTAURANT_MESSAGE_CASHIER_OPEN) {
        expected_message_type = shared_memory_cashier_order_type(
            message->cashier_number
        );
    } else if (message->kind == RESTAURANT_MESSAGE_BATHROOM_REQUEST) {
        expected_message_type = shared_memory_cashier_order_type(
            message->cashier_number
        );
    } else if (message->kind == RESTAURANT_MESSAGE_PAYMENT ||
        message->kind == RESTAURANT_MESSAGE_REPLACEMENT_REQUEST ||
        message->kind == RESTAURANT_MESSAGE_BATHROOM_RESULT) {
        expected_message_type = shared_memory_client_response_type(
            message->client_number
        );
    } else if (message->kind == RESTAURANT_MESSAGE_ORDER_CHANGE ||
               message->kind == RESTAURANT_MESSAGE_ORDER_CANCEL) {
        expected_message_type = shared_memory_cashier_request_type(
            message->cashier_number
        );
    }

    if (expected_message_type < 1 ||
        message->message_type != expected_message_type ||
        (message->kind != RESTAURANT_MESSAGE_ORDER &&
         message->kind != RESTAURANT_MESSAGE_SHUTDOWN &&
         message->kind != RESTAURANT_MESSAGE_PAYMENT &&
         message->kind != RESTAURANT_MESSAGE_REPLACEMENT_REQUEST &&
         message->kind != RESTAURANT_MESSAGE_ORDER_CHANGE &&
         message->kind != RESTAURANT_MESSAGE_ORDER_CANCEL &&
         message->kind != RESTAURANT_MESSAGE_CASHIER_OPEN &&
         message->kind != RESTAURANT_MESSAGE_BATHROOM_REQUEST &&
         message->kind != RESTAURANT_MESSAGE_BATHROOM_RESULT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowy typ komunikatu.\n"
        );
        return 0;
    }

    if ((message->priority_client != 0 &&
         message->priority_client != 1) ||
        ((message->kind != RESTAURANT_MESSAGE_ORDER &&
         message->kind != RESTAURANT_MESSAGE_ORDER_CHANGE &&
         message->kind != RESTAURANT_MESSAGE_ORDER_CANCEL &&
         message->kind != RESTAURANT_MESSAGE_BATHROOM_REQUEST) &&
         message->priority_client != 0)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowy status "
            "priorytetu klienta.\n"
        );
        return 0;
    }

    if ((message->kind == RESTAURANT_MESSAGE_ORDER ||
         message->kind == RESTAURANT_MESSAGE_ORDER_CHANGE) &&
        (message->client_number < 1 ||
         message->item_count < 1 ||
         message->item_count > RESTAURANT_QUEUE_ITEM_LIMIT ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe zamówienie.\n"
        );
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_ORDER ||
        message->kind == RESTAURANT_MESSAGE_ORDER_CHANGE) {
        for (int index = 0; index < message->item_count; index++) {
            if (message->product_indices[index] < 0 ||
                message->product_indices[index] >= MENU_ITEM_COUNT) {
                fprintf(
                    stderr,
                    "Błąd kolejki komunikatów: nieprawidłowy produkt "
                    "w zamówieniu.\n"
                );
                return 0;
            }
        }
    }

    if ((message->kind == RESTAURANT_MESSAGE_ORDER_CHANGE ||
         message->kind == RESTAURANT_MESSAGE_ORDER_CANCEL) &&
        (message->client_number < 1 ||
         message->item_count < 1 ||
         message->item_count > RESTAURANT_QUEUE_ITEM_LIMIT ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowa odpowiedź klienta.\n"
        );
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_SHUTDOWN &&
        (message->client_number != 0 ||
         message->item_count != 0 ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe polecenie "
            "zakończenia kasy.\n"
        );
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_CASHIER_OPEN &&
        (message->client_number != 0 ||
         message->item_count != 0 ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe polecenie "
            "otwarcia kasy.\n"
        );
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_BATHROOM_REQUEST &&
        (message->client_number < 1 ||
         message->item_count != 0 ||
         message->priority_client != 0 ||
         message->bathroom_type < RESTAURANT_BATHROOM_WOMEN ||
         message->bathroom_type > RESTAURANT_BATHROOM_ACCESSIBLE ||
         message->bathroom_access_granted != 0 ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT ||
         (message->meal_purchased != 0 &&
          message->meal_purchased != 1))) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowa prośba o dostęp "
            "do łazienki.\n"
        );
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_REPLACEMENT_REQUEST &&
        (message->client_number < 1 ||
         message->item_count < 1 ||
         message->item_count > RESTAURANT_QUEUE_ITEM_LIMIT ||
         message->requested_product_index < 0 ||
         message->requested_product_index >= MENU_ITEM_COUNT ||
         message->order_position < 0 ||
         message->order_position >= message->item_count ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowa propozycja "
            "zamiennika.\n"
        );
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_PAYMENT &&
        (message->item_count < 1 ||
         message->item_count > RESTAURANT_QUEUE_ITEM_LIMIT ||
         message->total_price_cents < 0 ||
         (message->payment_accepted != 0 &&
          message->payment_accepted != 1) ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe potwierdzenie "
            "płatności.\n"
        );
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_BATHROOM_RESULT &&
        (message->client_number < 1 ||
         message->item_count != 0 ||
         message->bathroom_type < RESTAURANT_BATHROOM_WOMEN ||
         message->bathroom_type > RESTAURANT_BATHROOM_ACCESSIBLE ||
         (message->bathroom_access_granted != 0 &&
          message->bathroom_access_granted != 1) ||
         (message->bathroom_access_granted == 0 &&
          (message->payment_accepted != 0 ||
           message->total_price_cents != 0)) ||
         (message->bathroom_access_granted == 1 &&
          message->payment_accepted != 1) ||
         (message->total_price_cents != 0 &&
          message->total_price_cents != RESTAURANT_BATHROOM_FEE_CENTS) ||
         message->payment_accepted != 1 ||
         message->cashier_number < 1 ||
         message->cashier_number > RESTAURANT_CASHIER_LIMIT)) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe rozliczenie "
            "dostępu do łazienki.\n"
        );
        return 0;
    }

    message_size = sizeof(RestaurantQueueMessage) - sizeof(long);

    for (;;) {
        errno = 0;

        if (msgsnd(
                memory->message_queue_id,
                message,
                message_size,
                0
            ) == 0) {
            return 1;
        }

        if (errno != EINTR) {
            error_report_system(
                "Błąd systemowy msgsnd",
                "Kolejka komunikatów: nie udało się wysłać komunikatu."
            );
            return 0;
        }
    }
}

long shared_memory_client_response_type(int client_number)
{
    if (client_number < 1) {
        return -1;
    }

    return RESTAURANT_QUEUE_RESPONSE_TYPE_BASE + client_number;
}

long shared_memory_cashier_request_type(int cashier_number)
{
    if (cashier_number < 1 ||
        cashier_number > RESTAURANT_CASHIER_LIMIT) {
        return -1;
    }

    return RESTAURANT_QUEUE_CASHIER_TYPE_BASE + cashier_number;
}

long shared_memory_cashier_order_type(int cashier_number)
{
    if (cashier_number < 1 ||
        cashier_number > RESTAURANT_CASHIER_LIMIT) {
        return -1;
    }

    return RESTAURANT_QUEUE_ORDER_TYPE_BASE + cashier_number;
}

long shared_memory_cashier_priority_order_type(int cashier_number)
{
    if (cashier_number < 1 ||
        cashier_number > RESTAURANT_CASHIER_LIMIT) {
        return -1;
    }

    return RESTAURANT_QUEUE_PRIORITY_ORDER_TYPE_BASE + cashier_number;
}

int shared_memory_reserve_shortest_cashier(
    SharedMemory *memory,
    int priority_client,
    int *cashier_number,
    int *queue_length,
    int *opened_cashier_number
)
{
    int shortest_index = -1;
    int opened_index = -1;
    int index;
    int operation_result = 1;

    if ((priority_client != 0 && priority_client != 1) ||
        cashier_number == NULL || queue_length == NULL ||
        opened_cashier_number == NULL) {
        fprintf(
            stderr,
            "Błąd kolejki kas: nieprawidłowe dane rezerwacji stanowiska.\n"
        );
        return 0;
    }

    *opened_cashier_number = 0;

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
        if (memory->data->status.cashier_states[index] !=
                RESTAURANT_CASHIER_OPEN) {
            continue;
        }

        if (memory->data->status.cashier_queue_lengths[index] < 0) {
            fprintf(
                stderr,
                "Błąd kolejki kas: wykryto nieprawidłową długość kolejki.\n"
            );
            if (!shared_memory_unlock(memory)) {
                return 0;
            }
            return 0;
        }

        if (shortest_index == -1 ||
            memory->data->status.cashier_queue_lengths[index] <
            memory->data->status.cashier_queue_lengths[shortest_index]) {
            shortest_index = index;
        }
    }

    if (shortest_index == -1) {
        fprintf(
            stderr,
            "Błąd kolejki kas: brak aktywnego stanowiska kasowego.\n"
        );
        if (!shared_memory_unlock(memory)) {
            return 0;
        }
        return 0;
    }

    if (!priority_client) {
        memory->data->status.cashier_queue_lengths[shortest_index]++;
        memory->data->update_number++;
    }
    *cashier_number = shortest_index + 1;
    *queue_length =
        memory->data->status.cashier_queue_lengths[shortest_index];

    if (!priority_client && *queue_length > 7 &&
        memory->data->status.active_cashiers < RESTAURANT_CASHIER_LIMIT) {
        for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
            if (memory->data->status.cashier_states[index] ==
                    RESTAURANT_CASHIER_CLOSED) {
                opened_index = index;
                break;
            }
        }

        if (opened_index >= 0) {
            memory->data->status.cashier_states[opened_index] =
                RESTAURANT_CASHIER_OPEN;
            memory->data->status.active_cashiers++;
            *opened_cashier_number = opened_index + 1;
            memory->data->update_number++;
        }
    }

    if (!shared_memory_unlock(memory)) {
        operation_result = 0;
    }

    return operation_result;
}

int shared_memory_release_cashier_queue(
    SharedMemory *memory,
    int cashier_number
)
{
    int queue_index;
    int total_queue_length = 0;
    int active_cashiers;
    int candidate_index = -1;
    int index;
    int operation_result = 1;

    if (cashier_number < 1 ||
        cashier_number > RESTAURANT_CASHIER_LIMIT) {
        fprintf(
            stderr,
            "Błąd kolejki kas: nieprawidłowy numer kasy.\n"
        );
        return 0;
    }

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    queue_index = cashier_number - 1;

    if (memory->data->status.cashier_queue_lengths[queue_index] <= 0) {
        fprintf(
            stderr,
            "Błąd kolejki kas: nie można zmniejszyć pustej kolejki.\n"
        );
        if (!shared_memory_unlock(memory)) {
            return 0;
        }
        return 0;
    }

    memory->data->status.cashier_queue_lengths[queue_index]--;
    memory->data->update_number++;

    active_cashiers = memory->data->status.active_cashiers;

    for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
        total_queue_length +=
            memory->data->status.cashier_queue_lengths[index];
    }

    if (active_cashiers > RESTAURANT_MIN_CASHIERS &&
        total_queue_length < 7 * (active_cashiers - 1)) {
        for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
            if (memory->data->status.cashier_states[index] !=
                    RESTAURANT_CASHIER_OPEN) {
                continue;
            }

            if (candidate_index == -1 ||
                memory->data->status.cashier_queue_lengths[index] <
                memory->data->status.cashier_queue_lengths[candidate_index]) {
                candidate_index = index;
            }
        }

        if (candidate_index >= 0) {
            memory->data->status.cashier_states[candidate_index] =
                RESTAURANT_CASHIER_CLOSING;
            memory->data->status.active_cashiers--;
            memory->data->update_number++;
        }
    }

    if (!shared_memory_unlock(memory)) {
        operation_result = 0;
    }

    return operation_result;
}

int shared_memory_open_cashier(
    SharedMemory *memory,
    int cashier_number
)
{
    int cashier_index;
    int operation_result = 1;

    if (cashier_number < 1 ||
        cashier_number > RESTAURANT_CASHIER_LIMIT) {
        fprintf(
            stderr,
            "Błąd kolejki kas: nieprawidłowy numer otwieranej kasy.\n"
        );
        return 0;
    }

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    cashier_index = cashier_number - 1;

    if (memory->data->status.cashier_states[cashier_index] ==
            RESTAURANT_CASHIER_CLOSING) {
        fprintf(
            stderr,
            "Błąd kolejki kas: nie można ponownie otworzyć zamykanej kasy.\n"
        );
        if (!shared_memory_unlock(memory)) {
            return 0;
        }
        return 0;
    }

    if (memory->data->status.cashier_states[cashier_index] ==
            RESTAURANT_CASHIER_CLOSED) {
        memory->data->status.cashier_states[cashier_index] =
            RESTAURANT_CASHIER_OPEN;
        memory->data->status.active_cashiers++;
        memory->data->update_number++;
    }

    if (!shared_memory_unlock(memory)) {
        operation_result = 0;
    }

    return operation_result;
}

int shared_memory_close_least_loaded_cashier(
    SharedMemory *memory,
    int *cashier_number
)
{
    int candidate_index = -1;
    int index;
    int operation_result = 1;

    if (cashier_number == NULL) {
        fprintf(
            stderr,
            "Błąd kolejki kas: nieprawidłowe miejsce na numer kasy.\n"
        );
        return 0;
    }

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    if (memory->data->status.active_cashiers <= RESTAURANT_MIN_CASHIERS) {
        fprintf(
            stderr,
            "Błąd kolejki kas: muszą pozostać co najmniej dwie kasy.\n"
        );
        if (!shared_memory_unlock(memory)) {
            return 0;
        }
        return 0;
    }

    for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
        if (memory->data->status.cashier_states[index] !=
                RESTAURANT_CASHIER_OPEN) {
            continue;
        }

        if (candidate_index == -1 ||
            memory->data->status.cashier_queue_lengths[index] <
            memory->data->status.cashier_queue_lengths[candidate_index]) {
            candidate_index = index;
        }
    }

    if (candidate_index == -1) {
        fprintf(
            stderr,
            "Błąd kolejki kas: nie znaleziono kasy możliwej do zamknięcia.\n"
        );
        if (!shared_memory_unlock(memory)) {
            return 0;
        }
        return 0;
    }

    memory->data->status.cashier_states[candidate_index] =
        RESTAURANT_CASHIER_CLOSING;
    memory->data->status.active_cashiers--;
    memory->data->update_number++;
    *cashier_number = candidate_index + 1;

    if (!shared_memory_unlock(memory)) {
        operation_result = 0;
    }

    return operation_result;
}

int shared_memory_close_all_cashiers(
    SharedMemory *memory
)
{
    int index;
    int operation_result = 1;

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    for (index = 0; index < RESTAURANT_CASHIER_LIMIT; index++) {
        memory->data->status.cashier_states[index] =
            RESTAURANT_CASHIER_CLOSED;
        memory->data->status.cashier_queue_lengths[index] = 0;
    }

    memory->data->status.active_cashiers = 0;
    memory->data->update_number++;

    if (!shared_memory_unlock(memory)) {
        operation_result = 0;
    }

    return operation_result;
}

int shared_memory_receive_message(
    SharedMemory *memory,
    RestaurantQueueMessage *message,
    long message_type
)
{
    size_t message_size;
    ssize_t received_size;

    if (!shared_memory_validate(memory) || message == NULL ||
        message_type < 1) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe dane odbioru.\n"
        );
        return 0;
    }

    message_size = sizeof(RestaurantQueueMessage) - sizeof(long);

    for (;;) {
        errno = 0;
        received_size = msgrcv(
            memory->message_queue_id,
            message,
            message_size,
            message_type,
            0
        );

        if (received_size >= 0) {
            if (message->message_type != message_type) {
                fprintf(
                    stderr,
                    "Błąd kolejki komunikatów: otrzymano nieznany typ "
                    "komunikatu.\n"
                );
                return 0;
            }

            return 1;
        }

        if (errno != EINTR) {
            error_report_system(
                "Błąd systemowy msgrcv",
                "Kolejka komunikatów: nie udało się odebrać komunikatu."
            );
            return 0;
        }
    }
}

int shared_memory_receive_cashier_order(
    SharedMemory *memory,
    RestaurantQueueMessage *message,
    int cashier_number
)
{
    size_t message_size;
    ssize_t received_size;
    long priority_message_type;

    if (!shared_memory_validate(memory) || message == NULL ||
        cashier_number < 1 || cashier_number > RESTAURANT_CASHIER_LIMIT) {
        fprintf(
            stderr,
            "Błąd kolejki komunikatów: nieprawidłowe dane odbioru "
            "zamówienia kasowego.\n"
        );
        return 0;
    }

    priority_message_type =
        shared_memory_cashier_priority_order_type(cashier_number);
    message_size = sizeof(RestaurantQueueMessage) - sizeof(long);

    for (;;) {
        errno = 0;
        received_size = msgrcv(
            memory->message_queue_id,
            message,
            message_size,
            priority_message_type,
            IPC_NOWAIT
        );

        if (received_size >= 0) {
            if (message->message_type != priority_message_type) {
                fprintf(
                    stderr,
                    "Błąd kolejki komunikatów: otrzymano nieznany "
                    "typ zamówienia priorytetowego.\n"
                );
                return 0;
            }

            return 1;
        }

        if (errno == EINTR) {
            continue;
        }

        if (errno != ENOMSG) {
            error_report_system(
                "Błąd systemowy msgrcv",
                "Kolejka komunikatów: nie udało się sprawdzić "
                "zamówienia priorytetowego."
            );
            return 0;
        }

        break;
    }

    return shared_memory_receive_message(
        memory,
        message,
        shared_memory_cashier_order_type(cashier_number)
    );
}

int shared_memory_enter_restaurant(
    SharedMemory *memory,
    int party_size
)
{
    if (party_size < 1 ||
        party_size > RESTAURANT_MAX_CHILDREN_PER_GUARDIAN + 1) {
        fprintf(
            stderr,
            "Błąd restauracji: liczebność grupy musi wynosić od 1 do %d.\n",
            RESTAURANT_MAX_CHILDREN_PER_GUARDIAN + 1
        );
        return 0;
    }

    return shared_memory_change_semaphore(
        memory,
        SHARED_MEMORY_CAPACITY_INDEX,
        (short)-party_size,
        "Pamięć współdzielona: nie udało się zarezerwować miejsca "
        "dla klienta i jego grupy."
    );
}

int shared_memory_leave_restaurant(
    SharedMemory *memory,
    int party_size
)
{
    if (party_size < 1 ||
        party_size > RESTAURANT_MAX_CHILDREN_PER_GUARDIAN + 1) {
        fprintf(
            stderr,
            "Błąd restauracji: liczebność grupy musi wynosić od 1 do %d.\n",
            RESTAURANT_MAX_CHILDREN_PER_GUARDIAN + 1
        );
        return 0;
    }

    return shared_memory_change_semaphore(
        memory,
        SHARED_MEMORY_CAPACITY_INDEX,
        (short)party_size,
        "Pamięć współdzielona: nie udało się zwolnić miejsca "
        "dla klienta i jego grupy."
    );
}

SharedMemoryBathroomResult shared_memory_enter_bathroom(
    SharedMemory *memory,
    RestaurantBathroomType bathroom_type
)
{
    int *inside_count;
    int capacity;
    SharedMemoryBathroomResult result;

    if (!shared_memory_validate(memory)) {
        return SHARED_MEMORY_BATHROOM_ERROR;
    }

    if (bathroom_type == RESTAURANT_BATHROOM_WOMEN) {
        inside_count = &memory->data->status.women_bathroom_inside;
        capacity = RESTAURANT_BATHROOM_WOMEN_CAPACITY;
    } else if (bathroom_type == RESTAURANT_BATHROOM_MEN) {
        inside_count = &memory->data->status.men_bathroom_inside;
        capacity = RESTAURANT_BATHROOM_MEN_CAPACITY;
    } else if (bathroom_type == RESTAURANT_BATHROOM_ACCESSIBLE) {
        inside_count = &memory->data->status.accessible_bathroom_inside;
        capacity = RESTAURANT_BATHROOM_ACCESSIBLE_CAPACITY;
    } else {
        fprintf(
            stderr,
            "Błąd łazienki: nieprawidłowy typ pomieszczenia.\n"
        );
        return SHARED_MEMORY_BATHROOM_ERROR;
    }

    if (!shared_memory_lock(memory)) {
        return SHARED_MEMORY_BATHROOM_ERROR;
    }

    if (*inside_count < 0 || *inside_count > capacity) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nieprawidłowa liczba osób "
            "w łazience.\n"
        );
        result = SHARED_MEMORY_BATHROOM_ERROR;
    } else if (*inside_count == capacity) {
        result = SHARED_MEMORY_BATHROOM_FULL;
    } else {
        (*inside_count)++;
        memory->data->update_number++;
        result = SHARED_MEMORY_BATHROOM_ENTERED;
    }

    if (!shared_memory_unlock(memory)) {
        result = SHARED_MEMORY_BATHROOM_ERROR;
    }

    return result;
}

int shared_memory_leave_bathroom(
    SharedMemory *memory,
    RestaurantBathroomType bathroom_type
)
{
    int *inside_count;

    if (!shared_memory_validate(memory)) {
        return 0;
    }

    if (bathroom_type == RESTAURANT_BATHROOM_WOMEN) {
        inside_count = &memory->data->status.women_bathroom_inside;
    } else if (bathroom_type == RESTAURANT_BATHROOM_MEN) {
        inside_count = &memory->data->status.men_bathroom_inside;
    } else if (bathroom_type == RESTAURANT_BATHROOM_ACCESSIBLE) {
        inside_count = &memory->data->status.accessible_bathroom_inside;
    } else {
        fprintf(
            stderr,
            "Błąd łazienki: nieprawidłowy typ pomieszczenia.\n"
        );
        return 0;
    }

    if (!shared_memory_lock(memory)) {
        return 0;
    }

    if (*inside_count <= 0) {
        fprintf(
            stderr,
            "Błąd łazienki: nie można opuścić pustej łazienki.\n"
        );

        if (!shared_memory_unlock(memory)) {
            return 0;
        }

        return 0;
    }

    (*inside_count)--;
    memory->data->update_number++;

    return shared_memory_unlock(memory);
}

int shared_memory_detach(
    SharedMemory *memory
)
{
    if (memory == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak uchwytu segmentu do "
            "odłączenia.\n"
        );
        return 0;
    }

    if (memory->data == NULL) {
        return 1;
    }

    errno = 0;

    if (shmdt(memory->data) == -1) {
        error_report_system(
            "Błąd systemowy shmdt",
            "Pamięć współdzielona: nie udało się odłączyć segmentu."
        );
        return 0;
    }

    memory->data = NULL;

    return 1;
}

int shared_memory_remove(
    SharedMemory *memory
)
{
    int removal_result = 1;
    int removed_resource = 0;
    union shared_memory_semun semaphore_argument;

    if (memory == NULL ||
        (memory->segment_id < 0 &&
         memory->semaphore_id < 0 &&
         memory->message_queue_id < 0)) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak IPC do usunięcia.\n"
        );
        return 0;
    }

    semaphore_argument.value = 0;

    if (memory->semaphore_id >= 0) {
        removed_resource = 1;
        errno = 0;

        if (semctl(
                memory->semaphore_id,
                SHARED_MEMORY_MUTEX_INDEX,
                IPC_RMID,
                semaphore_argument
            ) == -1) {
            if (errno == EIDRM || errno == EINVAL) {
                memory->semaphore_id = -1;
            } else {
                error_report_system(
                    "Błąd systemowy semctl",
                    "Pamięć współdzielona: nie udało się usunąć semafora."
                );
                removal_result = 0;
            }
        } else {
            memory->semaphore_id = -1;
        }
    }

    if (memory->segment_id >= 0) {
        removed_resource = 1;
        errno = 0;

        if (shmctl(
                memory->segment_id,
                IPC_RMID,
                NULL
            ) == -1) {
            if (errno == EIDRM || errno == EINVAL) {
                memory->segment_id = -1;
            } else {
                error_report_system(
                    "Błąd systemowy shmctl",
                    "Pamięć współdzielona: nie udało się oznaczyć segmentu "
                    "do usunięcia."
                );
                removal_result = 0;
            }
        } else {
            memory->segment_id = -1;
        }
    }

    if (memory->message_queue_id >= 0) {
        removed_resource = 1;
        errno = 0;

        if (msgctl(
                memory->message_queue_id,
                IPC_RMID,
                NULL
            ) == -1) {
            if (errno == EIDRM || errno == EINVAL) {
                memory->message_queue_id = -1;
            } else {
                error_report_system(
                    "Błąd systemowy msgctl",
                    "Kolejka komunikatów: nie udało się usunąć kolejki."
                );
                removal_result = 0;
            }
        } else {
            memory->message_queue_id = -1;
        }
    }

    if (!removed_resource) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nie znaleziono IPC do usunięcia.\n"
        );
        return 0;
    }

    return removal_result;
}

int shared_memory_cleanup(
    SharedMemory *memory
)
{
    int cleanup_result = 1;

    if (memory == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak uchwytu podczas sprzątania.\n"
        );
        return 0;
    }

    if (!shared_memory_detach(memory)) {
        cleanup_result = 0;
    }

    if (memory->segment_id >= 0 ||
        memory->semaphore_id >= 0 ||
        memory->message_queue_id >= 0) {
        if (!shared_memory_remove(memory)) {
            cleanup_result = 0;
        }
    }

    return cleanup_result;
}
