#include "provision_ap_key.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "nvs.h"
#if !defined(PROVISION_AP_KEY_EXTERNAL_INITIALIZER) || !PROVISION_AP_KEY_EXTERNAL_INITIALIZER
#include "runtime_random.h"
#endif

static const char key_namespace[] = "setup_ap";
static const char key_name[] = "password_v1";
/* set_blob can change flash even on error; close is not rollback (and IDF
 * 5.5.6 commit is currently a no-op). Never select a new key after uncertainty. */
static bool storage_uncertain;

static void clear_secret(void *buffer, size_t size)
{
    volatile unsigned char *p = buffer;
    while (size--) *p++ = 0;
}

static esp_err_t valid_password(const char *password, size_t size)
{
    if (size < 16 || size > 63) return ESP_ERR_NVS_INVALID_LENGTH;
    for (size_t i = 0; i < size; ++i) {
        if ((unsigned char)password[i] < 0x21 || (unsigned char)password[i] > 0x7e)
            return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

/* Only the length lookup establishes absence; a later NOT_FOUND is an
 * inconsistent read, never authorization to replace an existing credential. */
static esp_err_t read_key(nvs_handle_t handle, char key[64], size_t *length, bool *missing)
{
    size_t size = 0;
    *missing = false;
    esp_err_t err = nvs_get_blob(handle, key_name, NULL, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        *missing = true;
        return err;
    }
    if (err != ESP_OK) return err;
    if (size < 16 || size > 63) return ESP_ERR_NVS_INVALID_LENGTH;
    size_t expected = size;
    err = nvs_get_blob(handle, key_name, key, &size);
    if (err != ESP_OK) return err;
    if (size != expected) return ESP_ERR_NVS_INVALID_LENGTH;
    err = valid_password(key, size);
    if (err != ESP_OK) return err;
    key[size] = '\0';
    *length = size;
    return ESP_OK;
}

static esp_err_t initial_password(char password[64], size_t *length)
{
    esp_err_t err;
#if defined(PROVISION_AP_KEY_EXTERNAL_INITIALIZER) && PROVISION_AP_KEY_EXTERNAL_INITIALIZER
    err = provision_ap_key_initial(password, 64);
    if (err != ESP_OK) return err;
#else
    uint8_t bytes[16] = {0};
    err = runtime_random_fill(bytes, sizeof bytes);
    if (err == ESP_OK) {
        static const char hex[] = "0123456789abcdef";
        for (size_t i = 0; i < sizeof bytes; ++i) {
            password[2 * i] = hex[bytes[i] >> 4];
            password[2 * i + 1] = hex[bytes[i] & 15];
        }
        password[32] = '\0';
    }
    clear_secret(bytes, sizeof bytes);
    if (err != ESP_OK) return err;
#endif
    size_t size = 0;
    while (size < 64 && password[size] != '\0') ++size;
    err = valid_password(password, size);
    if (err == ESP_OK) *length = size;
    return err;
}

esp_err_t provision_ap_key_load_or_create(char *password, size_t capacity)
{
    char key[64] = {0};
    char confirmed[64] = {0};
    size_t length = 0, confirmed_length = 0;
    nvs_handle_t handle = 0;
    bool opened = false, missing = false;
    esp_err_t err = ESP_ERR_INVALID_ARG;

    if (password) clear_secret(password, capacity);
    if (!password || capacity < PROVISION_AP_KEY_PASSWORD_CAPACITY) goto done;
    if (storage_uncertain) {
        err = ESP_ERR_INVALID_STATE;
        goto done;
    }
    err = nvs_open(key_namespace, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        opened = true;
        err = read_key(handle, key, &length, &missing);
        if (err == ESP_OK) goto output;
        if (!missing) goto done;
        nvs_close(handle);
        opened = false;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        goto done;
    }
    err = nvs_open(key_namespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) goto done;
    opened = true;
    /* Do not overwrite a key that appeared since the read-only lookup. */
    err = read_key(handle, key, &length, &missing);
    if (err == ESP_OK) goto output;
    if (!missing) goto done;
    err = initial_password(key, &length);
    if (err != ESP_OK) goto done;
    storage_uncertain = true;
    err = nvs_set_blob(handle, key_name, key, length);
    if (err != ESP_OK) goto done;
    err = nvs_commit(handle);
    if (err != ESP_OK) goto done;
    nvs_close(handle);
    opened = false;
    err = nvs_open(key_namespace, NVS_READONLY, &handle);
    if (err != ESP_OK) goto done;
    opened = true;
    err = read_key(handle, confirmed, &confirmed_length, &missing);
    if (err != ESP_OK) goto done;
    if (length != confirmed_length || memcmp(key, confirmed, length) != 0) {
        err = ESP_FAIL;
        goto done;
    }
    storage_uncertain = false;

output:
    /* No caller-visible secret until every required storage operation passed. */
    memcpy(password, key, length + 1);
    err = ESP_OK;
done:
    if (opened) nvs_close(handle);
    clear_secret(key, sizeof key);
    clear_secret(confirmed, sizeof confirmed);
    if (err != ESP_OK && password) clear_secret(password, capacity);
    return err;
}
