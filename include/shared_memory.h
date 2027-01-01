#ifndef FASTFOOD_SHARED_MEMORY_H
#define FASTFOOD_SHARED_MEMORY_H

#include "config.h"

enum {
    SHARED_MEMORY_PROJECT_ID = 'R',
    SHARED_MEMORY_SEMAPHORE_PROJECT_ID = 'S',
    SHARED_MEMORY_MESSAGE_QUEUE_PROJECT_ID = 'Q',
    SHARED_MEMORY_SEMAPHORE_COUNT = 2,
    SHARED_MEMORY_MUTEX_INDEX = 0,
    SHARED_MEMORY_CAPACITY_INDEX = 1
};

enum {
    RESTAURANT_QUEUE_MESSAGE_TYPE = 1,
    RESTAURANT_QUEUE_RESPONSE_TYPE_BASE = 1000,
    RESTAURANT_QUEUE_CASHIER_TYPE_BASE = 2000,
    RESTAURANT_QUEUE_ORDER_TYPE_BASE = 3000,
    RESTAURANT_QUEUE_PRIORITY_ORDER_TYPE_BASE = 4000,
    RESTAURANT_QUEUE_ITEM_LIMIT = 3,
    RESTAURANT_MAX_ORDER_CHANGES = 3,
    RESTAURANT_CASHIER_LIMIT = 4,
    RESTAURANT_MIN_CASHIERS = 2,
    RESTAURANT_PRIORITY_CLIENT_PERCENT = 1,
    RESTAURANT_BATHROOM_USAGE_PERCENT = 25,
    RESTAURANT_BATHROOM_FEE_CENTS = 500,
    RESTAURANT_BATHROOM_WOMEN_CAPACITY = 3,
    RESTAURANT_BATHROOM_MEN_CAPACITY = 4,
    RESTAURANT_BATHROOM_ACCESSIBLE_CAPACITY = 1,
    RESTAURANT_MAX_CHILDREN_PER_GUARDIAN = 3,
    RESTAURANT_CHILD_MAX_AGE = 6,
    RESTAURANT_CHILD_GROUP_PERCENT = 15
};

typedef enum {
    RESTAURANT_STATE_INITIALIZING = 0,
    RESTAURANT_STATE_OPEN,
    RESTAURANT_STATE_CLOSING,
    RESTAURANT_STATE_CLOSED
} RestaurantLifecycleState;

typedef enum {
    RESTAURANT_CASHIER_CLOSED = 0,
    RESTAURANT_CASHIER_OPEN,
    RESTAURANT_CASHIER_CLOSING
} RestaurantCashierState;

typedef enum {
    RESTAURANT_BATHROOM_WOMEN = 0,
    RESTAURANT_BATHROOM_MEN,
    RESTAURANT_BATHROOM_ACCESSIBLE
} RestaurantBathroomType;

typedef struct {
    RestaurantLifecycleState lifecycle;
    int customers_inside;
    int completed_clients;
    int active_cashiers;
    int cashier_queue_lengths[RESTAURANT_CASHIER_LIMIT];
    RestaurantCashierState cashier_states[RESTAURANT_CASHIER_LIMIT];
    int women_bathroom_inside;
    int men_bathroom_inside;
    int accessible_bathroom_inside;
    int active_cook;
    int active_logger;
    int manager_active;
} RestaurantStatus;

typedef struct {
    int current_stock[MENU_ITEM_COUNT];
    int maximum_capacity[MENU_ITEM_COUNT];
} RestaurantContainers;

typedef struct {
    RestaurantConfig config;
    RestaurantStatus status;
    RestaurantContainers containers;
    unsigned long update_number;
} RestaurantSharedData;

typedef struct {
    int segment_id;
    int semaphore_id;
    int message_queue_id;
    RestaurantSharedData *data;
} SharedMemory;

typedef enum {
    SHARED_MEMORY_PRODUCTION_ERROR = -1,
    SHARED_MEMORY_PRODUCTION_FULL = 0,
    SHARED_MEMORY_PRODUCTION_ADDED = 1
} SharedMemoryProductionResult;

typedef enum {
    SHARED_MEMORY_CONSUMPTION_ERROR = -1,
    SHARED_MEMORY_CONSUMPTION_EMPTY = 0,
    SHARED_MEMORY_CONSUMPTION_TAKEN = 1
} SharedMemoryConsumptionResult;

typedef enum {
    RESTAURANT_MESSAGE_ORDER = 1,
    RESTAURANT_MESSAGE_SHUTDOWN = 2,
    RESTAURANT_MESSAGE_PAYMENT = 3,
    RESTAURANT_MESSAGE_REPLACEMENT_REQUEST = 4,
    RESTAURANT_MESSAGE_ORDER_CHANGE = 5,
    RESTAURANT_MESSAGE_ORDER_CANCEL = 6,
    RESTAURANT_MESSAGE_CASHIER_OPEN = 7,
    RESTAURANT_MESSAGE_BATHROOM_REQUEST = 8,
    RESTAURANT_MESSAGE_BATHROOM_RESULT = 9
} RestaurantMessageKind;

typedef struct {
    long message_type;
    RestaurantMessageKind kind;
    int client_number;
    int item_count;
    int product_indices[RESTAURANT_QUEUE_ITEM_LIMIT];
    int total_price_cents;
    int payment_accepted;
    int cashier_number;
    int priority_client;
    int meal_purchased;
    RestaurantBathroomType bathroom_type;
    int bathroom_access_granted;
    int requested_product_index;
    int order_position;
} RestaurantQueueMessage;

int shared_memory_create(
    const char *key_path,
    const RestaurantConfig *config,
    const RestaurantStatus *initial_status,
    SharedMemory *memory
);

int shared_memory_attach(
    const char *key_path,
    SharedMemory *memory
);

int shared_memory_publish_status(
    SharedMemory *memory,
    const RestaurantStatus *status
);

int shared_memory_read_snapshot(
    SharedMemory *memory,
    RestaurantSharedData *snapshot
);

SharedMemoryProductionResult shared_memory_produce_product(
    SharedMemory *memory,
    int product_index
);

SharedMemoryConsumptionResult shared_memory_take_product(
    SharedMemory *memory,
    int product_index
);

int shared_memory_send_message(
    SharedMemory *memory,
    const RestaurantQueueMessage *message
);

long shared_memory_client_response_type(int client_number);

long shared_memory_cashier_request_type(int cashier_number);

long shared_memory_cashier_order_type(int cashier_number);

long shared_memory_cashier_priority_order_type(int cashier_number);

int shared_memory_reserve_shortest_cashier(
    SharedMemory *memory,
    int priority_client,
    int *cashier_number,
    int *queue_length,
    int *opened_cashier_number
);

int shared_memory_release_cashier_queue(
    SharedMemory *memory,
    int cashier_number
);

int shared_memory_open_cashier(
    SharedMemory *memory,
    int cashier_number
);

int shared_memory_close_least_loaded_cashier(
    SharedMemory *memory,
    int *cashier_number
);

int shared_memory_close_all_cashiers(
    SharedMemory *memory
);

int shared_memory_receive_message(
    SharedMemory *memory,
    RestaurantQueueMessage *message,
    long message_type
);

int shared_memory_receive_cashier_order(
    SharedMemory *memory,
    RestaurantQueueMessage *message,
    int cashier_number
);

typedef enum {
    SHARED_MEMORY_BATHROOM_ERROR = -1,
    SHARED_MEMORY_BATHROOM_FULL = 0,
    SHARED_MEMORY_BATHROOM_ENTERED = 1
} SharedMemoryBathroomResult;

SharedMemoryBathroomResult shared_memory_enter_bathroom(
    SharedMemory *memory,
    RestaurantBathroomType bathroom_type
);

int shared_memory_leave_bathroom(
    SharedMemory *memory,
    RestaurantBathroomType bathroom_type
);

int shared_memory_enter_restaurant(
    SharedMemory *memory,
    int party_size
);

int shared_memory_leave_restaurant(
    SharedMemory *memory,
    int party_size
);

int shared_memory_detach(
    SharedMemory *memory
);

int shared_memory_remove(
    SharedMemory *memory
);

int shared_memory_cleanup(
    SharedMemory *memory
);

#endif
