#include "client.h"

#include "error.h"
#include "roles.h"
#include "shared_memory.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const char *client_product_name(
    int product_index
)
{
    static const char *const product_names[MENU_ITEM_COUNT] = {
        "D1", "D2", "D3", "D4", "D5", "D6",
        "N1", "N2", "N3"
    };

    if (product_index < 0 || product_index >= MENU_ITEM_COUNT) {
        return "nieznany";
    }

    return product_names[product_index];
}

static int client_payment_is_valid(
    const RestaurantQueueMessage *payment,
    int client_number,
    int expected_item_count
)
{
    if (payment == NULL ||
        payment->message_type !=
            shared_memory_client_response_type(client_number) ||
        payment->kind != RESTAURANT_MESSAGE_PAYMENT ||
        payment->client_number != client_number ||
        payment->item_count != expected_item_count ||
        (payment->payment_accepted != 0 &&
         payment->payment_accepted != 1) ||
        payment->total_price_cents < 0 ||
        payment->cashier_number < FIRST_CASHIER_NUMBER ||
        payment->cashier_number > MAX_CASHIERS) {
        return 0;
    }

    if (payment->payment_accepted == 1 &&
        payment->total_price_cents <= 0) {
        return 0;
    }

    return 1;
}

static int client_replacement_request_is_valid(
    const RestaurantQueueMessage *request,
    int client_number,
    int expected_item_count
)
{
    if (request == NULL ||
        request->message_type !=
            shared_memory_client_response_type(client_number) ||
        request->kind != RESTAURANT_MESSAGE_REPLACEMENT_REQUEST ||
        request->client_number != client_number ||
        request->item_count != expected_item_count ||
        request->requested_product_index < 0 ||
        request->requested_product_index >= MENU_ITEM_COUNT ||
        request->order_position < 0 ||
        request->order_position >= expected_item_count ||
        request->cashier_number < FIRST_CASHIER_NUMBER ||
        request->cashier_number > MAX_CASHIERS) {
        return 0;
    }

    return 1;
}

static int client_bathroom_result_is_valid(
    const RestaurantQueueMessage *result,
    int client_number,
    RestaurantBathroomType expected_bathroom_type
)
{
    if (result == NULL ||
        result->message_type !=
            shared_memory_client_response_type(client_number) ||
        result->kind != RESTAURANT_MESSAGE_BATHROOM_RESULT ||
        result->client_number != client_number ||
        result->item_count != 0 ||
        result->bathroom_type != expected_bathroom_type ||
        (result->bathroom_access_granted != 0 &&
         result->bathroom_access_granted != 1) ||
        (result->bathroom_access_granted == 0 &&
         (result->payment_accepted != 0 ||
          result->total_price_cents != 0)) ||
        (result->bathroom_access_granted == 1 &&
         result->payment_accepted != 1) ||
        (result->total_price_cents != 0 &&
         result->total_price_cents != RESTAURANT_BATHROOM_FEE_CENTS) ||
        result->cashier_number < FIRST_CASHIER_NUMBER ||
        result->cashier_number > MAX_CASHIERS) {
        return 0;
    }

    return 1;
}

static const char *client_bathroom_name(
    RestaurantBathroomType bathroom_type
)
{
    switch (bathroom_type) {
        case RESTAURANT_BATHROOM_WOMEN:
            return "damskiej";

        case RESTAURANT_BATHROOM_MEN:
            return "męskiej";

        case RESTAURANT_BATHROOM_ACCESSIBLE:
            return "dla osób z ograniczeniami sprawności";
    }

    return "nieznanej";
}

static int client_wait_in_bathroom(void)
{
    struct timespec waiting_time = {
        .tv_sec = 0,
        .tv_nsec = 100000000L
    };

    for (;;) {
        errno = 0;

        if (nanosleep(&waiting_time, &waiting_time) == 0) {
            return 1;
        }

        if (errno != EINTR) {
            error_report_system(
                "Błąd systemowy nanosleep",
                "Klient: nie udało się odczekać pobytu w łazience."
            );
            return 0;
        }
    }
}

static int parse_client_number(
    const char *text,
    int *client_number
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

    if (value < FIRST_CLIENT_NUMBER ||
        value > MAX_CLIENT_NUMBER) {
        return 0;
    }

    *client_number = (int)value;
    return 1;
}

int client_parse_invocation(
    int argc,
    char *argv[],
    int *client_number
)
{
    if (argv == NULL || client_number == NULL) {
        return -1;
    }

    if (argc < 2 || argv[1] == NULL ||
        strcmp(argv[1], "--role") != 0) {
        return 0;
    }

    if (argc < 3 || argv[2] == NULL ||
        strcmp(argv[2], "client") != 0) {
        return 0;
    }

    if (argc != 5 || argv[3] == NULL ||
        strcmp(argv[3], "--number") != 0 ||
        argv[4] == NULL) {
        fprintf(
            stderr,
            "Błąd klienta: wymagane jest użycie: "
            "--role client --number LICZBA.\n"
        );
        return -1;
    }

    if (!parse_client_number(argv[4], client_number)) {
        fprintf(
            stderr,
            "Błąd klienta: numer klienta musi być liczbą "
            "od %d do %d.\n",
            FIRST_CLIENT_NUMBER,
            MAX_CLIENT_NUMBER
        );
        return -1;
    }

    return 1;
}

int client_run(
    int client_number,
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
    RestaurantQueueMessage order = {
        .message_type = RESTAURANT_QUEUE_MESSAGE_TYPE,
        .kind = RESTAURANT_MESSAGE_ORDER,
        .client_number = client_number,
        .item_count = 0
    };
    RestaurantQueueMessage payment;
    int procedure_result = EXIT_SUCCESS;
    int entered_restaurant = 0;
    int change_count = 0;
    int cashier_number = 0;
    int queue_length = 0;
    int opened_cashier_number = 0;
    int priority_client;
    int payment_received = 0;
    int meal_purchased = 0;
    RestaurantBathroomType bathroom_type;
    int child_count;
    int party_size;

    if (client_number < FIRST_CLIENT_NUMBER ||
        client_number > MAX_CLIENT_NUMBER) {
        fprintf(
            stderr,
            "Błąd klienta: nieprawidłowy numer klienta.\n"
        );
        return EXIT_FAILURE;
    }

    if (program_path == NULL || *program_path == '\0') {
        fprintf(
            stderr,
            "Błąd klienta: nieprawidłowa ścieżka programu.\n"
        );
        return EXIT_FAILURE;
    }

    if (!shared_memory_attach(program_path, &shared_memory)) {
        fprintf(
            stderr,
            "Klient %d: nie udało się dołączyć do pamięci współdzielonej.\n",
            client_number
        );
        return EXIT_FAILURE;
    }

    if (!shared_memory_read_snapshot(&shared_memory, &snapshot)) {
        fprintf(
            stderr,
            "Klient %d: nie udało się odczytać wspólnego stanu restauracji.\n",
            client_number
        );
        if (!shared_memory_detach(&shared_memory)) {
            fprintf(
                stderr,
                "Klient %d: nie udało się odłączyć pamięci po błędzie.\n",
                client_number
            );
        }
        return EXIT_FAILURE;
    }

    srand(
        snapshot.config.random_seed +
        (unsigned int)client_number
    );

    priority_client =
        rand() % 100 < RESTAURANT_PRIORITY_CLIENT_PERCENT;

    if (rand() % 100 < RESTAURANT_CHILD_GROUP_PERCENT) {
        child_count = 1 + rand() % RESTAURANT_MAX_CHILDREN_PER_GUARDIAN;
    } else {
        child_count = 0;
    }

    party_size = 1 + child_count;

    if (priority_client || child_count > 0) {
        bathroom_type = RESTAURANT_BATHROOM_ACCESSIBLE;
    } else if (rand() % 2 == 0) {
        bathroom_type = RESTAURANT_BATHROOM_WOMEN;
    } else {
        bathroom_type = RESTAURANT_BATHROOM_MEN;
    }

    if (!shared_memory_enter_restaurant(&shared_memory, party_size)) {
        fprintf(
            stderr,
            "Klient %d: nie udało się wejść do restauracji.\n",
            client_number
        );
        if (!shared_memory_detach(&shared_memory)) {
            fprintf(
                stderr,
                "Klient %d: nie udało się odłączyć pamięci po błędzie.\n",
                client_number
            );
        }
        return EXIT_FAILURE;
    }

    entered_restaurant = 1;

    printf(
        "Klient %d: proces potomny rozpoczął procedurę wejścia "
        "do restauracji.\n",
        client_number
    );
    printf(
        "Klient %d: odczytano wspólną konfigurację, restauracja działa od %d do %d.\n",
        client_number,
        snapshot.config.open_hour,
        snapshot.config.close_hour
    );
    printf(
        "Klient %d: wszedł do restauracji; limit wynosi %d osób.\n",
        client_number,
        snapshot.config.max_customers
    );

    if (child_count > 0) {
        printf(
            "Klient %d: dorosły opiekun wprowadził %d dziecko/dzieci "
            "w wieku do %d lat; grupa liczy %d osób.\n",
            client_number,
            child_count,
            RESTAURANT_CHILD_MAX_AGE,
            party_size
        );
    }

    if (priority_client) {
        printf(
            "Klient %d: posiada ograniczenia sprawności i otrzymuje "
            "priorytet obsługi.\n",
            client_number
        );
    }

    if (!shared_memory_reserve_shortest_cashier(
            &shared_memory,
            priority_client,
            &cashier_number,
            &queue_length,
            &opened_cashier_number
        )) {
        fprintf(
            stderr,
            "Klient %d: nie udało się wybrać najkrótszej kolejki kasowej.\n",
            client_number
        );
        procedure_result = EXIT_FAILURE;
    } else {
        if (opened_cashier_number > 0) {
            RestaurantQueueMessage open_message = {
                .message_type = shared_memory_cashier_order_type(
                    opened_cashier_number
                ),
                .kind = RESTAURANT_MESSAGE_CASHIER_OPEN,
                .client_number = 0,
                .item_count = 0,
                .cashier_number = opened_cashier_number
            };

            printf(
                "Klient %d: kolejka przekroczyła 7 osób; otwieram "
                "automatycznie kasę %d.\n",
                client_number,
                opened_cashier_number
            );

            if (!shared_memory_send_message(
                    &shared_memory,
                    &open_message
                )) {
                fprintf(
                    stderr,
                    "Klient %d: nie udało się przekazać polecenia "
                    "otwarcia kasy %d.\n",
                    client_number,
                    opened_cashier_number
                );
                procedure_result = EXIT_FAILURE;
            }
        }

        order.message_type = priority_client
            ? shared_memory_cashier_priority_order_type(cashier_number)
            : shared_memory_cashier_order_type(cashier_number);
        order.cashier_number = cashier_number;
        order.priority_client = priority_client;

        if (priority_client) {
            printf(
                "Klient %d: omija kolejkę i kieruje się bezpośrednio do "
                "kasy %d; oczekujących pozostaje %d.\n",
                client_number,
                cashier_number,
                queue_length
            );
        } else {
            printf(
                "Klient %d: wybrał kasę %d; długość kolejki po dołączeniu: %d.\n",
                client_number,
                cashier_number,
                queue_length
            );
        }

        order.item_count = 1 + rand() % RESTAURANT_QUEUE_ITEM_LIMIT;

        for (int index = 0; index < order.item_count; index++) {
            order.product_indices[index] = rand() % MENU_ITEM_COUNT;
        }

        if (procedure_result != EXIT_SUCCESS ||
            !shared_memory_send_message(&shared_memory, &order)) {
            fprintf(
                stderr,
                "Klient %d: nie udało się wysłać zamówienia do wybranej "
                "kasy.\n",
                client_number
            );

            if (!priority_client &&
                !shared_memory_release_cashier_queue(
                    &shared_memory,
                    cashier_number
                )) {
                procedure_result = EXIT_FAILURE;
            }

            procedure_result = EXIT_FAILURE;
        } else {
            printf(
                "Klient %d: wysłał zamówienie do kasy %d (%d pozycji): ",
                client_number,
                cashier_number,
                order.item_count
            );

            for (int index = 0; index < order.item_count; index++) {
                printf(
                    "%s%s",
                    client_product_name(order.product_indices[index]),
                    index + 1 == order.item_count ? "" : ", "
                );
            }

            printf(".\n");

            for (;;) {
                if (!shared_memory_receive_message(
                        &shared_memory,
                        &payment,
                        shared_memory_client_response_type(client_number)
                    )) {
                    fprintf(
                        stderr,
                        "Klient %d: nie udało się odebrać komunikatu od "
                        "kasy.\n",
                        client_number
                    );
                    procedure_result = EXIT_FAILURE;
                    break;
                }

                if (payment.kind == RESTAURANT_MESSAGE_PAYMENT) {
                    if (!client_payment_is_valid(
                            &payment,
                            client_number,
                            order.item_count
                        )) {
                        fprintf(
                            stderr,
                            "Klient %d: otrzymał nieprawidłowe "
                            "rozliczenie.\n",
                            client_number
                        );
                        procedure_result = EXIT_FAILURE;
                    } else if (payment.payment_accepted) {
                        payment_received = 1;
                        meal_purchased = 1;
                        printf(
                            "Klient %d: kasa %d naliczyła %d.%02d zł; "
                            "płatność została zaakceptowana.\n",
                            client_number,
                            payment.cashier_number,
                            payment.total_price_cents / 100,
                            payment.total_price_cents % 100
                        );
                    } else {
                        payment_received = 1;
                        printf(
                            "Klient %d: zrezygnował z zamówienia; "
                            "płatność nie została pobrana.\n",
                            client_number
                        );
                    }
                    break;
                }

                if (!client_replacement_request_is_valid(
                        &payment,
                        client_number,
                        order.item_count
                    )) {
                    fprintf(
                        stderr,
                        "Klient %d: otrzymał nieprawidłową propozycję "
                        "zamiennika.\n",
                        client_number
                    );
                    procedure_result = EXIT_FAILURE;
                    break;
                }

                RestaurantQueueMessage decision = order;
                int cancel_order =
                    change_count >= RESTAURANT_MAX_ORDER_CHANGES ||
                    rand() % 100 >= 75;

                decision.message_type = shared_memory_cashier_request_type(
                    payment.cashier_number
                );
                decision.cashier_number = payment.cashier_number;

                if (cancel_order) {
                    decision.kind = RESTAURANT_MESSAGE_ORDER_CANCEL;
                    printf(
                        "Klient %d: brak produktu %s; rezygnuje z "
                        "zamówienia.\n",
                        client_number,
                        client_product_name(payment.requested_product_index)
                    );
                } else {
                    int replacement_product =
                        payment.requested_product_index;

                    while (replacement_product ==
                           payment.requested_product_index) {
                        replacement_product = rand() % MENU_ITEM_COUNT;
                    }

                    order.product_indices[payment.order_position] =
                        replacement_product;
                    decision = order;
                    decision.message_type =
                        shared_memory_cashier_request_type(
                            payment.cashier_number
                        );
                    decision.kind = RESTAURANT_MESSAGE_ORDER_CHANGE;
                    decision.cashier_number = payment.cashier_number;
                    change_count++;

                    printf(
                        "Klient %d: brak produktu %s; wybiera zamiennik "
                        "%s.\n",
                        client_number,
                        client_product_name(payment.requested_product_index),
                        client_product_name(replacement_product)
                    );
                }

                if (!shared_memory_send_message(
                        &shared_memory,
                        &decision
                    )) {
                    fprintf(
                        stderr,
                        "Klient %d: nie udało się wysłać decyzji "
                        "dotyczącej zamiennika.\n",
                        client_number
                    );
                    procedure_result = EXIT_FAILURE;
                    break;
                }
            }

            if (payment_received &&
                rand() % 100 < RESTAURANT_BATHROOM_USAGE_PERCENT) {
                RestaurantQueueMessage bathroom_request = {
                    .message_type = shared_memory_cashier_order_type(
                        payment.cashier_number
                    ),
                    .kind = RESTAURANT_MESSAGE_BATHROOM_REQUEST,
                    .client_number = client_number,
                    .item_count = 0,
                    .cashier_number = payment.cashier_number,
                    .meal_purchased = meal_purchased,
                    .bathroom_type = bathroom_type
                };
                RestaurantQueueMessage bathroom_result;

                printf(
                    "Klient %d: prosi o dostęp do łazienki.\n",
                    client_number
                );

                if (!shared_memory_send_message(
                        &shared_memory,
                        &bathroom_request
                    ) ||
                    !shared_memory_receive_message(
                        &shared_memory,
                        &bathroom_result,
                        shared_memory_client_response_type(client_number)
                    )) {
                    fprintf(
                        stderr,
                        "Klient %d: nie udało się rozliczyć dostępu "
                        "do łazienki.\n",
                        client_number
                    );
                    procedure_result = EXIT_FAILURE;
                } else if (!client_bathroom_result_is_valid(
                        &bathroom_result,
                        client_number,
                        bathroom_type
                    )) {
                    fprintf(
                        stderr,
                        "Klient %d: otrzymał nieprawidłowe rozliczenie "
                        "łazienki.\n",
                        client_number
                    );
                    procedure_result = EXIT_FAILURE;
                } else if (!bathroom_result.bathroom_access_granted) {
                    printf(
                        "Klient %d: łazienka %s jest pełna; dostęp "
                        "nie został przyznany.\n",
                        client_number,
                        client_bathroom_name(bathroom_type)
                    );
                } else if (bathroom_result.total_price_cents == 0) {
                    printf(
                        "Klient %d: uzyskał bezpłatny dostęp do łazienki %s "
                        "dzięki zakupowi.\n",
                        client_number,
                        client_bathroom_name(bathroom_type)
                    );
                } else {
                    printf(
                        "Klient %d: kasa pobrała 5,00 zł za dostęp do "
                        "łazienki %s bez zakupu.\n",
                        client_number,
                        client_bathroom_name(bathroom_type)
                    );
                }

                if (bathroom_result.bathroom_access_granted) {
                    if (!client_wait_in_bathroom() ||
                        !shared_memory_leave_bathroom(
                            &shared_memory,
                            bathroom_type
                        )) {
                        procedure_result = EXIT_FAILURE;
                    }
                }
            }
        }
    }

    printf(
        "Klient %d: wykonuję początkową procedurę klienta.\n",
        client_number
    );
    printf(
        "Klient %d: początkowa procedura zakończyła się "
        "pomyślnie.\n",
        client_number
    );

    if (!error_flush_stream(
            stdout,
            "Klient: nie udało się przekazać komunikatów."
        )) {
        procedure_result = EXIT_FAILURE;
    }

    if (entered_restaurant &&
        !shared_memory_leave_restaurant(&shared_memory, party_size)) {
        procedure_result = EXIT_FAILURE;
    }

    if (!shared_memory_detach(&shared_memory)) {
        procedure_result = EXIT_FAILURE;
    }

    return procedure_result;
}
