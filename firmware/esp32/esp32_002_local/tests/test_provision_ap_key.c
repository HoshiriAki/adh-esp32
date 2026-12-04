/* Real helper; deterministic virtual devices only. No actual credentials. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "../main/provision_ap_key.c"

#if defined(PROVISION_AP_KEY_EXTERNAL_INITIALIZER) && PROVISION_AP_KEY_EXTERNAL_INITIALIZER
#define EXTERNAL 1
#else
#define EXTERNAL 0
#endif

typedef struct { bool ns, exists; size_t length; unsigned char bytes[80]; } device_t;
typedef struct { bool open, set; int mode; } handle_t;
static device_t devices[2];
static handle_t handles[16];
static unsigned device_index, next_handle, calls, fail_at, reads, writes, commits, entropy, initializers;
static unsigned faults, short_read_at;
static esp_err_t injected_error;
static bool persist_failed_write, failed_commit_loses_key, corrupt_readback;
static char events[128], output[80];
static char fixture[80];
static size_t fixture_bytes;

static bool zero(const void *p, size_t size)
{
    const unsigned char *b = p;
    for (size_t i = 0; i < size; ++i) if (b[i]) return false;
    return true;
}

static void no_handles(void)
{
    for (size_t i = 0; i < 16; ++i) assert(!handles[i].open);
}

static void reboot(void)
{
    no_handles();
    memset(handles, 0, sizeof handles);
    next_handle = 1;
    storage_uncertain = false; /* reboot resets RAM, not virtual NVS */
    calls = fail_at = reads = writes = commits = entropy = initializers = short_read_at = 0;
    injected_error = ESP_FAIL;
    persist_failed_write = failed_commit_loses_key = corrupt_readback = false;
    memset(events, 0, sizeof events);
    memset(output, 0xa5, sizeof output);
    memset(fixture, 0, sizeof fixture);
    memcpy(fixture, "Synthetic-Test-Key!", 19); /* deliberately fictional, 19 chars */
    fixture_bytes = 20;
}

static void reset_device(bool ns)
{
    memset(devices, 0, sizeof devices);
    device_index = 0;
    devices[0].ns = ns;
    reboot();
}

static void seed_key(size_t length)
{
    device_t *d = &devices[device_index];
    assert(length <= sizeof d->bytes);
    d->ns = d->exists = true;
    d->length = length;
    for (size_t i = 0; i < length; ++i) d->bytes[i] = (unsigned char)('!' + i % 90);
}

static bool operation(char event)
{
    assert(zero(output, 64)); /* never expose the secret before dependencies pass */
    assert(calls < sizeof events - 1);
    events[calls++] = event;
    if (calls == fail_at) { ++faults; return true; }
    return false;
}

static handle_t *get_handle(nvs_handle_t h)
{
    assert(h && h < next_handle && handles[h].open);
    return &handles[h];
}

esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *h)
{
    assert(strcmp(name, "setup_ap") == 0);
    assert(mode == NVS_READONLY || mode == NVS_READWRITE);
    if (operation(mode == NVS_READONLY ? 'o' : 'O')) return injected_error;
    if (!devices[device_index].ns && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
    assert(next_handle < 16);
    devices[device_index].ns = true;
    *h = next_handle++;
    handles[*h].open = true;
    handles[*h].mode = mode;
    return ESP_OK;
}

void nvs_close(nvs_handle_t h)
{
    handle_t *handle = get_handle(h);
    memset(handle, 0, sizeof *handle); /* NOT rollback */
}

esp_err_t nvs_get_blob(nvs_handle_t h, const char *name, void *value, size_t *size)
{
    get_handle(h);
    assert(strcmp(name, "password_v1") == 0);
    if (value) ++reads;
    if (operation(value ? 'r' : 'q')) {
        if (value) memset(value, 0x5a, *size); /* partially written read output */
        return injected_error;
    }
    device_t *d = &devices[device_index];
    if (!d->exists) return ESP_ERR_NVS_NOT_FOUND;
    if (!value) { *size = d->length; return ESP_OK; }
    if (*size < d->length) { *size = d->length; return ESP_ERR_NVS_INVALID_LENGTH; }
    memcpy(value, d->bytes, d->length);
    *size = d->length;
    if (short_read_at == calls) --*size;
    if (corrupt_readback && commits) ((char *)value)[0] ^= 1;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t h, const char *name, const void *value, size_t size)
{
    handle_t *handle = get_handle(h);
    assert(handle->mode == NVS_READWRITE);
    assert(strcmp(name, "password_v1") == 0 && size >= 16 && size <= 63);
    assert(memchr(value, '\0', size) == NULL); /* raw ASCII blob, not set_str */
    ++writes;
    handle->set = true;
    assert(storage_uncertain); /* latch must precede the write attempt */
    bool failed = operation('w');
    if (!failed || persist_failed_write) {
        device_t *d = &devices[device_index];
        d->exists = true;
        d->length = size;
        memcpy(d->bytes, value, size); /* IDF set writes immediately */
    }
    return failed ? injected_error : ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t h)
{
    handle_t *handle = get_handle(h);
    assert(handle->mode == NVS_READWRITE && handle->set);
    ++commits;
    bool failed = operation('c');
    /* Usually a no-op; additionally simulate storage loss on an error. */
    if (failed && failed_commit_loses_key) devices[device_index].exists = false;
    return failed ? injected_error : ESP_OK;
}

#if EXTERNAL
esp_err_t provision_ap_key_initial(char *password, size_t capacity)
{
    assert(capacity == 64 && fixture_bytes <= capacity);
    ++initializers;
    memcpy(password, fixture, fixture_bytes);
    return operation('e') ? injected_error : ESP_OK;
}
/* No runtime_random symbol exists in this build: accidental fallback won't link. */
#else
esp_err_t runtime_random_fill(void *buffer, size_t size)
{
    assert(size == 16);
    ++entropy;
    for (size_t i = 0; i < size; ++i) ((unsigned char *)buffer)[i] = (unsigned char)(17 * i + 3 + device_index);
    return operation('e') ? injected_error : ESP_OK;
}
/* No external initializer symbol exists in ordinary builds. */
#endif

static esp_err_t invoke(void)
{
    esp_err_t err = provision_ap_key_load_or_create(output, sizeof output);
    no_handles();
    if (err != ESP_OK) assert(zero(output, sizeof output));
    else {
        assert(!storage_uncertain);
        size_t length = strlen(output);
        assert(length == devices[device_index].length && length >= 16 && length <= 63);
        assert(memcmp(output, devices[device_index].bytes, length) == 0);
        assert(zero(output + length + 1, sizeof output - length - 1));
    }
    return err;
}

static void assert_latched(void)
{
    assert(storage_uncertain);
    unsigned before = calls;
    for (unsigned i = 0; i < 3; ++i) {
        memset(output, 0xa5, sizeof output);
        assert(invoke() == ESP_ERR_INVALID_STATE && calls == before);
    }
}

static void test_capacity(void)
{
    reset_device(false);
    for (size_t capacity = 0; capacity < 64; ++capacity) {
        memset(output, 0xa5, sizeof output);
        assert(provision_ap_key_load_or_create(output, capacity) == ESP_ERR_INVALID_ARG);
        assert(zero(output, capacity));
        for (size_t i = capacity; i < sizeof output; ++i) assert((unsigned char)output[i] == 0xa5);
        assert(!calls);
    }
    assert(provision_ap_key_load_or_create(NULL, 0) == ESP_ERR_INVALID_ARG);
    assert(provision_ap_key_load_or_create(NULL, 80) == ESP_ERR_INVALID_ARG && !calls);
    unsigned char scratch[35];
    memset(scratch, 0x6b, sizeof scratch);
    clear_secret(scratch, sizeof scratch);
    assert(zero(scratch, sizeof scratch));
    clear_secret(NULL, 0);
    memset(output, 0xa5, sizeof output);
    assert(provision_ap_key_load_or_create(output, 64) == ESP_OK);
    assert((unsigned char)output[64] == 0xa5);
    no_handles();
}

static void test_restart_and_devices(void)
{
    char first[80];
    reset_device(false);
    assert(invoke() == ESP_OK && strcmp(events, "oOqewcoqr") == 0);
    assert(writes == 1 && commits == 1);
    assert(entropy == (EXTERNAL ? 0u : 1u) && initializers == (EXTERNAL ? 1u : 0u));
    if (EXTERNAL) assert(strlen(output) == 19 && strcmp(output, fixture) == 0);
    else {
        assert(strlen(output) == 32);
        for (size_t i = 0; i < 32; ++i)
            assert((output[i] >= '0' && output[i] <= '9') || (output[i] >= 'a' && output[i] <= 'f'));
    }
    memcpy(first, output, sizeof first);
    for (unsigned boot = 0; boot < 10; ++boot) {
        reboot();
        /* An invalid initializer/failed RNG cannot affect an existing key. */
        memset(fixture, 0, sizeof fixture);
        assert(invoke() == ESP_OK && memcmp(first, output, sizeof first) == 0);
        assert(strcmp(events, "oqr") == 0 && !entropy && !initializers && !writes && !commits);
    }
    device_index = 1;
    reboot();
    if (EXTERNAL) fixture[0] = 'T'; /* virtual per-device, not a real credential */
    assert(invoke() == ESP_OK && strcmp(first, output) != 0);
    device_index = 0;
    reboot();
    assert(invoke() == ESP_OK && strcmp(first, output) == 0);
}

static void test_fault_matrix(void)
{
    const esp_err_t errors[] = {ESP_FAIL, ESP_ERR_NO_MEM, ESP_ERR_INVALID_STATE,
        ESP_ERR_NVS_NOT_ENOUGH_SPACE, ESP_ERR_NVS_INVALID_HANDLE, ESP_ERR_NVS_NOT_INITIALIZED,
        ESP_ERR_NVS_PART_NOT_FOUND, ESP_ERR_NVS_NEW_VERSION_FOUND, ESP_ERR_NVS_TYPE_MISMATCH,
        ESP_ERR_NVS_INVALID_LENGTH};
    for (unsigned state = 0; state < 3; ++state) {
        reset_device(state != 0);
        if (state == 2) seed_key(19);
        assert(invoke() == ESP_OK);
        unsigned steps = calls;
        for (size_t e = 0; e < sizeof errors / sizeof errors[0]; ++e) {
            for (unsigned step = 1; step <= steps; ++step) {
                reset_device(state != 0);
                if (state == 2) seed_key(19);
                fail_at = step;
                injected_error = errors[e];
                assert(invoke() == errors[e] && calls == step);
                assert(storage_uncertain == (writes != 0));
                if (storage_uncertain) assert_latched();
                if (state == 2) assert(!entropy && !initializers && !writes && !commits);
                bool durable = devices[0].exists;
                reboot();
                assert(invoke() == ESP_OK);
                if (durable) assert(!entropy && !initializers && !writes && !commits);
            }
        }
    }
}

static void test_storage_validation(void)
{
    const size_t lengths[] = {0, 1, 15, 64, 65, 80};
    for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
        reset_device(true);
        seed_key(lengths[i]);
        assert(invoke() == ESP_ERR_NVS_INVALID_LENGTH && !reads);
        assert(!entropy && !initializers && !writes && !commits);
    }
    const unsigned char invalid[] = {0, ' ', '\n', 0x7f, 0x80, 0xff};
    for (size_t i = 0; i < sizeof invalid; ++i) {
        reset_device(true);
        seed_key(19);
        devices[0].bytes[5] = invalid[i];
        assert(invoke() == ESP_ERR_INVALID_ARG);
        assert(!entropy && !initializers && !writes && !commits);
    }
    for (size_t length = 16; length <= 63; ++length) {
        reset_device(true);
        seed_key(length);
        assert(invoke() == ESP_OK && !entropy && !initializers && !writes && !commits);
    }
    reset_device(true);
    seed_key(19);
    fail_at = 3;
    injected_error = ESP_ERR_NVS_NOT_FOUND;
    assert(invoke() == ESP_ERR_NVS_NOT_FOUND && !entropy && !initializers && !writes);
    reset_device(true);
    seed_key(19);
    short_read_at = 3;
    assert(invoke() == ESP_ERR_NVS_INVALID_LENGTH && !writes);
    for (unsigned step = 7; step <= 9; ++step) {
        reset_device(false);
        fail_at = step;
        injected_error = ESP_ERR_NVS_NOT_FOUND;
        assert(invoke() == ESP_ERR_NVS_NOT_FOUND && writes == 1 && commits == 1);
        assert_latched();
        reboot();
        assert(invoke() == ESP_OK && !entropy && !initializers && !writes && !commits);
    }
}

static void test_uncertain(void)
{
    for (unsigned persisted = 0; persisted < 2; ++persisted) {
        reset_device(false);
        fail_at = 5;
        persist_failed_write = persisted;
        assert(invoke() == ESP_FAIL && devices[0].exists == (persisted != 0));
        assert_latched();
        reboot();
        assert(invoke() == ESP_OK && writes == (persisted ? 0u : 1u));
    }
    for (unsigned lost = 0; lost < 2; ++lost) {
        reset_device(false);
        fail_at = 6;
        failed_commit_loses_key = lost;
        assert(invoke() == ESP_FAIL && devices[0].exists == !lost);
        assert_latched();
        reboot();
        assert(invoke() == ESP_OK && writes == (lost ? 1u : 0u));
    }
    reset_device(false);
    corrupt_readback = true;
    assert(invoke() == ESP_FAIL && devices[0].exists);
    assert_latched();
    reboot();
    assert(invoke() == ESP_OK && !writes);
    reset_device(false);
    short_read_at = 9;
    assert(invoke() == ESP_ERR_NVS_INVALID_LENGTH && devices[0].exists);
    assert_latched();
    reboot();
    assert(invoke() == ESP_OK && !writes);
}

#if EXTERNAL
static void test_external_validation(void)
{
    const size_t lengths[] = {0, 1, 15, 16, 19, 63, 64};
    for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
        reset_device(false);
        size_t length = lengths[i];
        memset(fixture, 'X', sizeof fixture);
        if (length < 64) fixture[length] = '\0';
        fixture_bytes = length < 64 ? length + 1 : 64;
        bool valid = length >= 16 && length <= 63;
        assert(invoke() == (valid ? ESP_OK : ESP_ERR_NVS_INVALID_LENGTH));
        assert(initializers == 1 && entropy == 0 && writes == (valid ? 1u : 0u));
    }
    const unsigned char invalid[] = {' ', '\t', '\n', 0x7f, 0x80, 0xff};
    for (size_t i = 0; i < sizeof invalid; ++i) {
        reset_device(false);
        fixture[5] = (char)invalid[i];
        assert(invoke() == ESP_ERR_INVALID_ARG && initializers == 1 && !writes && !entropy);
    }
    /* Explicit NUL inside a too-short initializer must not be treated as a blob. */
    reset_device(false);
    fixture[5] = '\0';
    assert(invoke() == ESP_ERR_NVS_INVALID_LENGTH && !writes && !entropy);
    /* Every initializer error is propagated, including NOT_FOUND, without fallback. */
    reset_device(false);
    fail_at = 4;
    injected_error = ESP_ERR_NVS_NOT_FOUND;
    assert(invoke() == ESP_ERR_NVS_NOT_FOUND && initializers == 1 && !writes && !entropy);
}
#endif

int main(void)
{
    test_capacity();
    test_restart_and_devices();
    test_fault_matrix();
    test_storage_validation();
    test_uncertain();
#if EXTERNAL
    test_external_validation();
#endif
    assert(faults >= 220);
    return 0; /* Silent, including synthetic fixture values. */
}
