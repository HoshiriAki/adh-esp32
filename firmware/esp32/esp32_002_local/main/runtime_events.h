#pragma once
// Version-1 event types. Payloads are bounded JSON without credentials or modem IDs.
typedef enum {
    RUNTIME_EVENT_BOOT = 1,
    RUNTIME_EVENT_WIFI = 2,
    RUNTIME_EVENT_CELLULAR = 3,
    RUNTIME_EVENT_NETWORK = 4,
    RUNTIME_EVENT_SESSION = 5,
    RUNTIME_EVENT_ADH_LINK = 6,
    RUNTIME_EVENT_ADH_IDENTITY = 7,
    RUNTIME_EVENT_OPERATION = 8,
    RUNTIME_EVENT_OTA = 9,
    RUNTIME_EVENT_ERROR = 10,
} runtime_event_type_t;
