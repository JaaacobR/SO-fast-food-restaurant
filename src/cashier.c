#include "cashier.h"

#include "error.h"
#include "roles.h"
#include "shared_memory.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int cashier_message_is_valid(
    const RestaurantQueueMessage *message
)
{
    int index;

    if (message == NULL) {
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_SHUTDOWN) {
        return message->item_count == 0;
    }

    if (message->kind != RESTAURANT_MESSAGE_ORDER ||
        message->client_number < 1 ||
        message->item_count < 1 ||
        message->item_count > RESTAURANT_QUEUE_ITEM_LIMIT) {
        return 0;
    }

    for (index = 0; index < message->item_count; index++) {
        if (message->product_indices[index] < 0 ||
            message->product_indices[index] >= MENU_ITEM_COUNT) {
            return 0;
        }
    }

    return 1;
}

static int parse_cashier_number(
    const char *text,
    int *cashier_number
)
{
    char *end = NULL;
    long value;

    if (text == NULL || *text == '\0' || text[0] == '-') {
        return 0;
    }

    errno = 0;
    value = strtol(text, &end, 10);

    if (errno == ERANGE || end == text || *end != '\0') {
        return 0;
    }

    if (value < FIRST_CASHIER_NUMBER ||
        value > MAX_CASHIERS) {
        return 0;
    }

    *cashier_number = (int)value;
    return 1;
}

int cashier_parse_invocation(
    int argc,
    char *argv[],
    int *cashier_number
)
{
    if (argv == NULL || cashier_number == NULL) {
        return -1;
    }

    if (argc < 2 || argv[1] == NULL ||
        strcmp(argv[1], "--role") != 0) {
        return 0;
    }

    if (argc < 3 || argv[2] == NULL ||
        strcmp(argv[2], "cashier") != 0) {
        return 0;
    }

    if (argc != 5 || argv[3] == NULL ||
        strcmp(argv[3], "--number") != 0 ||
        argv[4] == NULL) {
        fprintf(
            stderr,
            "Błąd kasy: wymagane jest użycie: "
            "--role cashier --number LICZBA.\n"
        );
        return -1;
    }

    if (!parse_cashier_number(argv[4], cashier_number)) {
        fprintf(
            stderr,
            "Błąd kasy: numer stanowiska musi być liczbą "
            "od %d do %d.\n",
            FIRST_CASHIER_NUMBER,
            MAX_CASHIERS
        );
        return -1;
    }

    return 1;
}

int cashier_run(
    int cashier_number,
    const char *program_path
)
{
    SharedMemory shared_memory = {
        .segment_id = -1,
        .semaphore_id = -1,
        .message_queue_id = -1,
        .data = NULL
    };
    RestaurantSharedData snapshot;
    int procedure_result = EXIT_SUCCESS;
    int processed_orders = 0;
    int issued_products = 0;
    int missing_products = 0;

    if (cashier_number < FIRST_CASHIER_NUMBER ||
        cashier_number > MAX_CASHIERS) {
        fprintf(
            stderr,
            "Błąd kasy: nieprawidłowy numer stanowiska.\n"
        );
        return EXIT_FAILURE;
    }

    if (program_path == NULL || *program_path == '\0') {
        fprintf(
            stderr,
            "Błąd kasy: nieprawidłowa ścieżka programu.\n"
        );
        return EXIT_FAILURE;
    }

    if (!shared_memory_attach(program_path, &shared_memory)) {
        fprintf(
            stderr,
            "Kasa %d: nie udało się dołączyć do pamięci współdzielonej.\n",
            cashier_number
        );
        return EXIT_FAILURE;
    }

    if (!shared_memory_read_snapshot(&shared_memory, &snapshot)) {
        fprintf(
            stderr,
            "Kasa %d: nie udało się odczytać wspólnego stanu restauracji.\n",
            cashier_number
        );
        shared_memory_detach(&shared_memory);
        return EXIT_FAILURE;
    }

    printf(
        "Kasa %d: proces potomny rozpoczął procedurę stanowiska.\n",
        cashier_number
    );
    printf(
        "Kasa %d: odczytano wspólną konfigurację, lokal ma pojemność %d klientów.\n",
        cashier_number,
        snapshot.config.max_customers
    );
    printf(
        "Kasa %d: sprawdzam gotowość do obsługi klientów.\n",
        cashier_number
    );
    printf(
        "Kasa %d: stanowisko jest gotowe do pracy.\n",
        cashier_number
    );

    printf(
        "Kasa %d: oczekuję na zamówienia z kolejki komunikatów.\n",
        cashier_number
    );

    for (;;) {
        RestaurantQueueMessage message;

        if (!shared_memory_receive_message(
                &shared_memory,
                &message,
                RESTAURANT_QUEUE_MESSAGE_TYPE
            )) {
            procedure_result = EXIT_FAILURE;
            break;
        }

        if (!cashier_message_is_valid(&message)) {
            fprintf(
                stderr,
                "Kasa %d: otrzymano nieprawidłowy komunikat.\n",
                cashier_number
            );
            procedure_result = EXIT_FAILURE;
            break;
        }

        if (message.kind == RESTAURANT_MESSAGE_SHUTDOWN) {
            printf(
                "Kasa %d: otrzymano polecenie zakończenia pracy.\n",
                cashier_number
            );
            break;
        }

        processed_orders++;

        int total_price_cents = 0;
        int order_successful = 1;

        for (int index = 0; index < message.item_count; index++) {
            int product_index = message.product_indices[index];
            SharedMemoryConsumptionResult consumption_result;

            total_price_cents += snapshot.config.price_cents[product_index];

            consumption_result = shared_memory_take_product(
                &shared_memory,
                product_index
            );

            if (consumption_result == SHARED_MEMORY_CONSUMPTION_ERROR) {
                order_successful = 0;
                break;
            }

            if (consumption_result == SHARED_MEMORY_CONSUMPTION_EMPTY) {
                missing_products++;
                continue;
            }

            issued_products++;
        }

        RestaurantQueueMessage payment = {
            .message_type = shared_memory_client_response_type(
                message.client_number
            ),
            .kind = RESTAURANT_MESSAGE_PAYMENT,
            .client_number = message.client_number,
            .item_count = message.item_count,
            .total_price_cents = order_successful ? total_price_cents : 0,
            .payment_accepted = order_successful,
            .cashier_number = cashier_number
        };

        if (!shared_memory_send_message(&shared_memory, &payment)) {
            procedure_result = EXIT_FAILURE;
            break;
        }

        if (!order_successful) {
            procedure_result = EXIT_FAILURE;
            break;
        }
    }

    printf(
        "Kasa %d: podsumowanie — zamówienia=%d, wydane produkty=%d, "
        "braki produktów=%d.\n",
        cashier_number,
        processed_orders,
        issued_products,
        missing_products
    );

    if (!error_flush_stream(
            stdout,
            "Kasa: nie udało się przekazać komunikatów."
        )) {
        procedure_result = EXIT_FAILURE;
    }

    if (!shared_memory_detach(&shared_memory)) {
        procedure_result = EXIT_FAILURE;
    }

    return procedure_result;
}
