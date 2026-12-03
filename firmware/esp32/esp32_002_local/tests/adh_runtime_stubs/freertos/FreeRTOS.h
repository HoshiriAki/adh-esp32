#pragma once
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef unsigned TickType_t;
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define portENTER_CRITICAL(lock) do { assert(pthread_mutex_lock(lock) == 0); } while (0)
#define portEXIT_CRITICAL(lock) do { assert(pthread_mutex_unlock(lock) == 0); } while (0)
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
