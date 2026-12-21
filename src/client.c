#include "client.h"

#include "error.h"
#include "shared_memory.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
    int procedure_result = EXIT_SUCCESS;
    int entered_restaurant = 0;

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
        shared_memory_detach(&shared_memory);
        return EXIT_FAILURE;
    }

    if (!shared_memory_enter_restaurant(&shared_memory)) {
        fprintf(
            stderr,
            "Klient %d: nie udało się wejść do restauracji.\n",
            client_number
        );
        shared_memory_detach(&shared_memory);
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

    srand(
        snapshot.config.random_seed +
        (unsigned int)client_number
    );

    order.item_count = 1 + rand() % RESTAURANT_QUEUE_ITEM_LIMIT;

    for (int index = 0; index < order.item_count; index++) {
        order.product_indices[index] = rand() % MENU_ITEM_COUNT;
    }

    if (!shared_memory_send_message(&shared_memory, &order)) {
        fprintf(
            stderr,
            "Klient %d: nie udało się wysłać zamówienia do kolejki.\n",
            client_number
        );
        procedure_result = EXIT_FAILURE;
    } else {
        printf(
            "Klient %d: wysłał zamówienie do kolejki (%d pozycji): ",
            client_number,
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
        !shared_memory_leave_restaurant(&shared_memory)) {
        procedure_result = EXIT_FAILURE;
    }

    if (!shared_memory_detach(&shared_memory)) {
        procedure_result = EXIT_FAILURE;
    }

    return procedure_result;
}
