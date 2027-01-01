#include "cashier.h"

#include "error.h"
#include "roles.h"
#include "shared_memory.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int cashier_message_is_valid(
    const RestaurantQueueMessage *message,
    int cashier_number
)
{
    int index;

    if (message == NULL) {
        return 0;
    }

    if (message->priority_client != 0 &&
        message->priority_client != 1) {
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_ORDER) {
        if (message->message_type !=
            (message->priority_client
                ? shared_memory_cashier_priority_order_type(cashier_number)
                : shared_memory_cashier_order_type(cashier_number))) {
            return 0;
        }
    } else if (message->message_type !=
               shared_memory_cashier_order_type(cashier_number)) {
        return 0;
    }

    if (message->kind == RESTAURANT_MESSAGE_SHUTDOWN) {
        return message->client_number == 0 &&
            message->item_count == 0 &&
            message->priority_client == 0 &&
            message->cashier_number == cashier_number;
    }

    if (message->kind == RESTAURANT_MESSAGE_CASHIER_OPEN) {
        return message->client_number == 0 &&
            message->item_count == 0 &&
            message->priority_client == 0 &&
            message->cashier_number == cashier_number;
    }

    if (message->kind == RESTAURANT_MESSAGE_BATHROOM_REQUEST) {
        return message->client_number >= 1 &&
            message->item_count == 0 &&
            message->priority_client == 0 &&
            (message->meal_purchased == 0 ||
             message->meal_purchased == 1) &&
            message->cashier_number == cashier_number;
    }

    if (message->kind != RESTAURANT_MESSAGE_ORDER ||
        message->client_number < 1 ||
        message->cashier_number != cashier_number ||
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

static int cashier_wait_for_activation(
    SharedMemory *memory,
    int cashier_number
)
{
    RestaurantQueueMessage message;

    for (;;) {
        if (!shared_memory_receive_message(
                memory,
                &message,
                shared_memory_cashier_order_type(cashier_number)
            )) {
            return -1;
        }

        if (!cashier_message_is_valid(&message, cashier_number)) {
            fprintf(
                stderr,
                "Kasa %d: otrzymano nieprawidłowe polecenie oczekiwania.\n",
                cashier_number
            );
            return -1;
        }

        if (message.kind == RESTAURANT_MESSAGE_CASHIER_OPEN) {
            printf(
                "Kasa %d: stanowisko zostało automatycznie otwarte.\n",
                cashier_number
            );
            return 1;
        }

        if (message.kind == RESTAURANT_MESSAGE_SHUTDOWN) {
            printf(
                "Kasa %d: zakończono oczekiwanie bez otwierania stanowiska.\n",
                cashier_number
            );
            return 0;
        }

        fprintf(
            stderr,
            "Kasa %d: otrzymano zamówienie przed otwarciem stanowiska.\n",
            cashier_number
        );
        return -1;
    }
}

static int cashier_order_decision_is_valid(
    const RestaurantQueueMessage *decision,
    int client_number,
    int item_count,
    int cashier_number,
    int priority_client
)
{
    if (decision == NULL ||
        decision->message_type !=
            shared_memory_cashier_request_type(cashier_number) ||
        decision->client_number != client_number ||
        decision->item_count != item_count ||
        decision->cashier_number != cashier_number ||
        decision->priority_client != priority_client ||
        (decision->kind != RESTAURANT_MESSAGE_ORDER_CHANGE &&
         decision->kind != RESTAURANT_MESSAGE_ORDER_CANCEL)) {
        return 0;
    }

    if (decision->kind == RESTAURANT_MESSAGE_ORDER_CHANGE) {
        for (int index = 0; index < decision->item_count; index++) {
            if (decision->product_indices[index] < 0 ||
                decision->product_indices[index] >= MENU_ITEM_COUNT) {
                return 0;
            }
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
    int activation_result;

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
        if (!shared_memory_detach(&shared_memory)) {
            fprintf(
                stderr,
                "Kasa %d: nie udało się odłączyć pamięci po błędzie.\n",
                cashier_number
            );
        }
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

    if (cashier_number > MIN_CASHIERS) {
        printf(
            "Kasa %d: stanowisko oczekuje na automatyczne otwarcie.\n",
            cashier_number
        );

        activation_result = cashier_wait_for_activation(
            &shared_memory,
            cashier_number
        );

        if (activation_result < 0) {
            if (!shared_memory_detach(&shared_memory)) {
                fprintf(
                    stderr,
                    "Kasa %d: nie udało się odłączyć pamięci po błędzie.\n",
                    cashier_number
                );
            }
            return EXIT_FAILURE;
        }

        if (activation_result == 0) {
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
    }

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

        if (!shared_memory_receive_cashier_order(
                &shared_memory,
                &message,
                cashier_number
            )) {
            procedure_result = EXIT_FAILURE;
            break;
        }

        if (!cashier_message_is_valid(&message, cashier_number)) {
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

        if (message.kind == RESTAURANT_MESSAGE_CASHIER_OPEN) {
            printf(
                "Kasa %d: potwierdzono otwarcie stanowiska.\n",
                cashier_number
            );
            continue;
        }

        if (message.kind == RESTAURANT_MESSAGE_BATHROOM_REQUEST) {
            RestaurantQueueMessage bathroom_result = {
                .message_type = shared_memory_client_response_type(
                    message.client_number
                ),
                .kind = RESTAURANT_MESSAGE_BATHROOM_RESULT,
                .client_number = message.client_number,
                .item_count = 0,
                .total_price_cents = message.meal_purchased
                    ? 0
                    : RESTAURANT_BATHROOM_FEE_CENTS,
                .payment_accepted = 1,
                .cashier_number = cashier_number
            };

            if (!message.meal_purchased) {
                printf(
                    "Kasa %d: klient %d nie kupił posiłku; pobieram "
                    "opłatę za łazienkę 5,00 zł.\n",
                    cashier_number,
                    message.client_number
                );
            } else {
                printf(
                    "Kasa %d: klient %d kupił posiłek; przyznaję "
                    "bezpłatny dostęp do łazienki.\n",
                    cashier_number,
                    message.client_number
                );
            }

            if (!shared_memory_send_message(
                    &shared_memory,
                    &bathroom_result
                )) {
                procedure_result = EXIT_FAILURE;
                break;
            }

            continue;
        }

        processed_orders++;

        RestaurantQueueMessage current_order = message;
        int total_price_cents = 0;
        int order_cancelled = 0;
        int order_successful = 1;

        for (int index = 0; index < current_order.item_count; index++) {
            for (;;) {
                int product_index = current_order.product_indices[index];
                SharedMemoryConsumptionResult consumption_result;

                consumption_result = shared_memory_take_product(
                    &shared_memory,
                    product_index
                );

                if (consumption_result ==
                    SHARED_MEMORY_CONSUMPTION_ERROR) {
                    order_successful = 0;
                    break;
                }

                if (consumption_result ==
                    SHARED_MEMORY_CONSUMPTION_TAKEN) {
                    total_price_cents +=
                        snapshot.config.price_cents[product_index];
                    issued_products++;
                    break;
                }

                missing_products++;

                RestaurantQueueMessage request = {
                    .message_type = shared_memory_client_response_type(
                        current_order.client_number
                    ),
                    .kind = RESTAURANT_MESSAGE_REPLACEMENT_REQUEST,
                    .client_number = current_order.client_number,
                    .item_count = current_order.item_count,
                    .cashier_number = cashier_number,
                    .requested_product_index = product_index,
                    .order_position = index
                };
                RestaurantQueueMessage decision;

                if (!shared_memory_send_message(
                        &shared_memory,
                        &request
                    ) ||
                    !shared_memory_receive_message(
                        &shared_memory,
                        &decision,
                        shared_memory_cashier_request_type(
                            cashier_number
                        )
                    )) {
                    order_successful = 0;
                    break;
                }

                if (!cashier_order_decision_is_valid(
                        &decision,
                        current_order.client_number,
                        current_order.item_count,
                        cashier_number,
                        current_order.priority_client
                    )) {
                    fprintf(
                        stderr,
                        "Kasa %d: otrzymano nieprawidłową decyzję "
                        "klienta.\n",
                        cashier_number
                    );
                    order_successful = 0;
                    break;
                }

                if (decision.kind == RESTAURANT_MESSAGE_ORDER_CANCEL) {
                    order_cancelled = 1;
                    break;
                }

                current_order = decision;
            }

            if (!order_successful || order_cancelled) {
                break;
            }
        }

        RestaurantQueueMessage payment = {
            .message_type = shared_memory_client_response_type(
                current_order.client_number
            ),
            .kind = RESTAURANT_MESSAGE_PAYMENT,
            .client_number = current_order.client_number,
            .item_count = current_order.item_count,
            .total_price_cents =
                order_successful && !order_cancelled ? total_price_cents : 0,
            .payment_accepted = order_successful && !order_cancelled,
            .cashier_number = cashier_number
        };

        if (!shared_memory_send_message(&shared_memory, &payment)) {
            procedure_result = EXIT_FAILURE;
        }

        if (!current_order.priority_client &&
            !shared_memory_release_cashier_queue(
                    &shared_memory,
                    cashier_number
                )) {
            procedure_result = EXIT_FAILURE;
        }

        if (procedure_result != EXIT_SUCCESS) {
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
