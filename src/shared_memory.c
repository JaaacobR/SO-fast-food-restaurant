#include "shared_memory.h"

#include "error.h"

#include <errno.h>
#include <stdio.h>
#include <sys/ipc.h>
#include <sys/shm.h>

static int shared_memory_get_key(
    const char *key_path,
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
        SHARED_MEMORY_PROJECT_ID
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
        memory->data == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nieprawidłowy uchwyt segmentu.\n"
        );
        return 0;
    }

    return 1;
}

int shared_memory_create(
    const char *key_path,
    const RestaurantConfig *config,
    const RestaurantStatus *initial_status,
    SharedMemory *memory
)
{
    key_t key;
    int segment_id;
    void *attached_address;

    if (config == NULL || initial_status == NULL || memory == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak danych inicjalizacyjnych.\n"
        );
        return 0;
    }

    memory->segment_id = -1;
    memory->data = NULL;

    if (!shared_memory_get_key(key_path, &key)) {
        return 0;
    }

    errno = 0;
    segment_id = shmget(
        key,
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

        errno = 0;
        if (shmctl(segment_id, IPC_RMID, NULL) == -1) {
            error_report_system(
                "Błąd systemowy shmctl",
                "Pamięć współdzielona: nie udało się usunąć pustego "
                "segmentu."
            );
        }

        return 0;
    }

    memory->segment_id = segment_id;
    memory->data = attached_address;
    memory->data->config = *config;
    memory->data->status = *initial_status;
    memory->data->update_number = 1UL;

    return 1;
}

int shared_memory_attach(
    const char *key_path,
    SharedMemory *memory
)
{
    key_t key;
    int segment_id;
    void *attached_address;

    if (memory == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: brak uchwytu segmentu.\n"
        );
        return 0;
    }

    memory->segment_id = -1;
    memory->data = NULL;

    if (!shared_memory_get_key(key_path, &key)) {
        return 0;
    }

    errno = 0;
    segment_id = shmget(
        key,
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
    memory->data = attached_address;

    return 1;
}

int shared_memory_publish_status(
    SharedMemory *memory,
    const RestaurantStatus *status
)
{
    if (!shared_memory_validate(memory) || status == NULL) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nie można opublikować stanu.\n"
        );
        return 0;
    }

    memory->data->status = *status;
    memory->data->update_number++;

    return 1;
}

int shared_memory_detach(
    SharedMemory *memory
)
{
    if (!shared_memory_validate(memory)) {
        return 0;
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
    if (memory == NULL || memory->segment_id < 0) {
        fprintf(
            stderr,
            "Błąd pamięci współdzielonej: nieprawidłowy identyfikator "
            "segmentu do usunięcia.\n"
        );
        return 0;
    }

    errno = 0;

    if (shmctl(memory->segment_id, IPC_RMID, NULL) == -1) {
        error_report_system(
            "Błąd systemowy shmctl",
            "Pamięć współdzielona: nie udało się oznaczyć segmentu "
            "do usunięcia."
        );
        return 0;
    }

    memory->segment_id = -1;

    return 1;
}
