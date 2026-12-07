/* Host-only platform fixture for test_r1_ota_mutations.py. No network or hardware. */
#include "ota_manager.h"
#include "esp_flash.h"
#include "esp_ota_ops.h"
#include "r1_mutation_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FULL_SIZE (sizeof fixture_bytes - 1)
#define MOCK_HANDLE 37U

enum fixture_case { NORMAL, WRONG_SHA, SHORT, EXTRA, TARGET, MODEL, VERSION, COUNTER,
                    END_FAIL, DESC_FAIL, BOOT_FAIL, OBSERVER_FAIL, EMBEDDED_VERSION };
static const char *const case_names[] = {
    "normal", "sha", "short", "extra", "target", "model", "running-version", "counter",
    "native-end", "native-description", "native-boot", "observer-refusal", "embedded-version"
};
static const esp_partition_t partition[] = {
    {.address=0x120000, .size=0x200000, .subtype=ESP_PARTITION_SUBTYPE_APP_OTA_0},
    {.address=0x320000, .size=0x200000, .subtype=ESP_PARTITION_SUBTYPE_APP_OTA_1},
    {.address=0x010000, .size=0x100000, .subtype=ESP_PARTITION_SUBTYPE_APP_FACTORY}
};
static const char url[] = "https://fixture.invalid/image.bin";
static const char *api_name, *case_name;
static enum fixture_case scenario;
static bool observed;
static int running, inactive, selected, write_slot = -1, boot_slot = -1;
static unsigned partition_queries, acquisitions, releases, opens, closes;
static unsigned begins, writes, ends, aborts, descriptions, boot_calls, downloaded, integrity;
static bool lease, opened, live_handle, end_ok, description_ok, integrity_ok, eof;
static bool boot_after_end, boot_after_description, boot_after_integrity;
static bool downloaded_at_eof, downloaded_before_end, integrity_after_desc;
static size_t actual_size, position, begin_size, written, downloaded_bytes;
static unsigned char memory[3][sizeof fixture_bytes + 16], original[sizeof memory];
static esp_app_desc_t running_desc = {.project_name="fixture-project", .version="old-fixture", .app_elf_sha256={0x11}};
static esp_app_desc_t candidate = {.project_name="fixture-project", .version="new-fixture", .app_elf_sha256={0x52, 0x47}};

/* The runner never counts a mock/runtime error as a killed mutation. */
#define INTERNAL(test) do { if (!(test)) { \
    fprintf(stderr, "FIXTURE ERROR %s:%d %s\n", __FILE__, __LINE__, #test); exit(92); \
} } while (0)
#define REQUIRE(test, marker) do { if (!(test)) { \
    fprintf(stderr, "FAIL R1_OTA_MUTATION %s %s %s\n", api_name, case_name, marker); exit(91); \
} } while (0)

static int slot_index(const esp_partition_t *part)
{
    for (int i = 0; i < 3; ++i) if (part == &partition[i]) return i;
    INTERNAL(false);
    return -1;
}

const esp_partition_t *esp_ota_get_running_partition(void)
{
    ++partition_queries;
    return &partition[running];
}
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *from)
{
    INTERNAL(!from);
    return &partition[inactive];
}
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    INTERNAL(type == ESP_PARTITION_TYPE_APP && !label);
    for (int i = 0; i < 3; ++i) if (partition[i].subtype == subtype) return &partition[i];
    return NULL;
}
esp_err_t esp_flash_get_size(void *chip, uint32_t *size)
{
    INTERNAL(!chip && size);
    *size = 8U * 1024U * 1024U;
    return ESP_OK;
}
esp_err_t esp_ota_get_state_partition(const esp_partition_t *part, esp_ota_img_states_t *state)
{
    INTERNAL(slot_index(part) >= 0 && state);
    *state = ESP_OTA_IMG_VALID;
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) { INTERNAL(false); return ESP_FAIL; }
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void) { INTERNAL(false); return ESP_FAIL; }

/* Record exact side effects rather than having mocks silently enforce the guards being tested. */
esp_err_t esp_ota_begin(const esp_partition_t *part, size_t size, esp_ota_handle_t *handle)
{
    INTERNAL(lease && opened && !live_handle && handle);
    write_slot = slot_index(part);
    begin_size = size;
    ++begins;
    live_handle = true;
    *handle = MOCK_HANDLE;
    memset(memory[write_slot], 0xff, sizeof memory[write_slot]);
    return ESP_OK;
}
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *buf, size_t len)
{
    INTERNAL(live_handle && handle == MOCK_HANDLE && buf && len && len <= sizeof memory[0] - written);
    memcpy(memory[write_slot] + written, buf, len);
    written += len;
    ++writes;
    return ESP_OK;
}
esp_err_t esp_ota_end(esp_ota_handle_t handle)
{
    INTERNAL(live_handle && handle == MOCK_HANDLE);
    live_handle = false;
    ++ends;
    end_ok = scenario != END_FAIL;
    return end_ok ? ESP_OK : ESP_ERR_OTA_VALIDATE_FAILED;
}
esp_err_t esp_ota_abort(esp_ota_handle_t handle)
{
    INTERNAL(live_handle && handle == MOCK_HANDLE);
    live_handle = false;
    ++aborts;
    return ESP_OK;
}
esp_err_t esp_ota_get_partition_description(const esp_partition_t *part, esp_app_desc_t *desc)
{
    INTERNAL(desc);
    *desc = slot_index(part) == inactive ? candidate : running_desc;
    ++descriptions;
    description_ok = scenario != DESC_FAIL;
    return description_ok ? ESP_OK : ESP_ERR_NOT_FOUND;
}
const esp_app_desc_t *esp_app_get_description(void) { return &running_desc; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *part)
{
    INTERNAL(lease && opened);
    boot_slot = slot_index(part);
    ++boot_calls;
    boot_after_end = end_ok;
    boot_after_description = description_ok;
    boot_after_integrity = integrity_ok;
    if (scenario == BOOT_FAIL) return ESP_ERR_OTA_SELECT_INFO_INVALID;
    selected = boot_slot;
    return ESP_OK;
}

static esp_err_t take_lease(void *ctx)
{
    INTERNAL(ctx == &lease && !lease);
    lease = true; ++acquisitions;
    return ESP_OK;
}
static void drop_lease(void *ctx)
{
    INTERNAL(ctx == &lease && lease && !opened && !live_handle);
    lease = false; ++releases;
}
static esp_err_t open_stream(void *ctx, const char *request_url, void **stream)
{
    INTERNAL(ctx == &position && lease && !opened && !strcmp(request_url, url));
    opened = true; ++opens; *stream = &position;
    return ESP_OK;
}
static int read_stream(void *stream, void *buf, size_t capacity)
{
    INTERNAL(stream == &position && lease && opened && capacity >= 16);
    const size_t remaining = actual_size - position;
    if (!remaining) { eof = true; return 0; }
    const size_t n = remaining < 16 ? remaining : 16;
    memcpy(buf, fixture_bytes + position, n);
    position += n;
    return (int)n;
}
static bool valid_stream(void *stream)
{
    INTERNAL(stream == &position && lease && opened);
    return true;
}
static void close_stream(void *stream)
{
    INTERNAL(stream == &position && lease && opened && !live_handle);
    opened = false; ++closes;
}
static esp_err_t on_download(void *ctx)
{
    INTERNAL(ctx == &downloaded && lease && opened);
    ++downloaded;
    downloaded_at_eof = eof;
    downloaded_before_end = !ends && !boot_calls;
    downloaded_bytes = written;
    return ESP_OK;
}
static esp_err_t on_integrity(void *ctx, const ota_boot_image_t *image)
{
    INTERNAL(ctx == &downloaded && lease && opened && image);
    ++integrity;
    integrity_after_desc = end_ok && description_ok && downloaded == 1 &&
        image->slot_subtype == (uint32_t)partition[inactive].subtype &&
        !memcmp(image->elf_sha256, candidate.app_elf_sha256, sizeof image->elf_sha256);
    integrity_ok = scenario != OBSERVER_FAIL;
    return integrity_ok ? ESP_OK : ESP_ERR_NO_MEM;
}

static void check_policy_rejection(esp_err_t result, bool rejected)
{
    REQUIRE(!partition_queries && !acquisitions && !opens && !begins && !writes && !boot_calls &&
            !memcmp(memory, original, sizeof memory), "policy-rejection-before-io");
    REQUIRE(result == ESP_ERR_INVALID_VERSION && (observed || rejected), "policy-error-code-or-flag");
}

static void check_streamed(esp_err_t result, bool rejected)
{
    REQUIRE(begins == 1 && write_slot == inactive && begin_size == FULL_SIZE &&
            !memcmp(memory[running], original + (size_t)running * sizeof memory[0], sizeof memory[0]) &&
            !memcmp(memory[2], original + 2 * sizeof memory[0], sizeof memory[0]), "active-or-unapproved-slot-write");
    if (scenario == EXTRA) {
        REQUIRE(written <= FULL_SIZE, "write-past-declared-length");
        REQUIRE(written == FULL_SIZE && position == FULL_SIZE + 1 && !ends && !boot_calls,
                "excess-bytes-not-observed-or-rejected");
    } else {
        REQUIRE(written == actual_size && eof, "fixture-stream-size-or-eof");
    }
    REQUIRE(writes == 3 && !memcmp(memory[inactive], fixture_bytes, scenario == SHORT ? FULL_SIZE - 1 : FULL_SIZE),
            "fixture-expected-write-prefix");
    REQUIRE(observed || !rejected, "stream-failure-reported-as-manifest-rejection");
    REQUIRE(acquisitions == 1 && releases == 1 && opens == 1 && closes == 1 &&
            !lease && !opened && !live_handle, "stream-or-lease-leak");
    const bool exact = scenario != SHORT && scenario != EXTRA;
    if (scenario == SHORT) REQUIRE(!ends && !boot_calls, "native-end-before-exact-length");
    if (scenario == WRONG_SHA) REQUIRE(!ends && !boot_calls, "native-end-before-digest-acceptance");
    REQUIRE(downloaded == (unsigned)(observed && exact), "downloaded-observer-count");
    if (downloaded) REQUIRE(downloaded_at_eof && downloaded_before_end && downloaded_bytes == FULL_SIZE,
                            "downloaded-not-exact-or-out-of-order");
    switch (scenario) {
    case WRONG_SHA:
        REQUIRE(result == ESP_ERR_INVALID_CRC && aborts == 1 && !integrity && selected == running,
                "digest-failure-not-aborted");
        return;
    case SHORT: case EXTRA:
        REQUIRE(result == ESP_ERR_INVALID_SIZE && aborts == 1 && !integrity && selected == running,
                "length-failure-not-aborted");
        return;
    case END_FAIL:
        REQUIRE(!boot_calls && selected == running, "boot-attempt-after-native-end-failure");
        REQUIRE(result == ESP_ERR_OTA_VALIDATE_FAILED && ends == 1 && !descriptions && !aborts && !integrity,
                "native-end-failure-not-propagated");
        return;
    case DESC_FAIL:
        REQUIRE(!boot_calls && selected == running, "boot-attempt-after-native-description-failure");
        REQUIRE(result == ESP_ERR_NOT_FOUND && ends == 1 && descriptions == 1 && !aborts && !integrity,
                "native-description-failure-not-propagated");
        return;
    case EMBEDDED_VERSION:
        REQUIRE(!boot_calls && selected == running, "boot-attempt-after-embedded-version-mismatch");
        REQUIRE(result == ESP_ERR_INVALID_VERSION && ends == 1 && descriptions == 1 && !aborts && !integrity,
                "embedded-version-failure-not-propagated");
        return;
    case OBSERVER_FAIL:
        REQUIRE(!boot_calls && selected == running, "boot-attempt-after-observer-refusal");
        REQUIRE(result == ESP_ERR_NO_MEM && ends == 1 && descriptions == 1 && !aborts && integrity == 1 &&
                integrity_after_desc, "observer-refusal-not-propagated");
        return;
    default:
        break;
    }
    REQUIRE(ends == 1 && descriptions == 1 && !aborts && integrity == (unsigned)observed &&
            (!observed || integrity_after_desc), "fixture-native-or-observer-order");
    REQUIRE(boot_calls == 1, "boot-selection-count");
    REQUIRE(boot_slot == inactive, "incorrect-boot-slot");
    REQUIRE(boot_after_end && boot_after_description && (!observed || boot_after_integrity),
            "boot-before-prerequisites");
    if (scenario == BOOT_FAIL) {
        REQUIRE(result != ESP_OK && selected == running, "native-boot-failure-reported-as-success");
        REQUIRE(result == ESP_ERR_OTA_SELECT_INFO_INVALID, "native-boot-error-code-changed");
    } else {
        REQUIRE(result == ESP_OK && selected == inactive, "normal-install-not-selected");
    }
}

int main(int argc, char **argv)
{
    INTERNAL(argc == 4);
    api_name = argv[1]; case_name = argv[2];
    observed = !strcmp(api_name, "observed");
    INTERNAL(observed || !strcmp(api_name, "base"));
    INTERNAL(!strcmp(argv[3], "a") || !strcmp(argv[3], "b"));
    running = !strcmp(argv[3], "b"); inactive = 1 - running; selected = running;
    size_t i = 0;
    while (i < sizeof case_names / sizeof *case_names && strcmp(case_names[i], case_name)) ++i;
    INTERNAL(i < sizeof case_names / sizeof *case_names);
    scenario = (enum fixture_case)i;
    INTERNAL(observed || scenario != OBSERVER_FAIL);
    for (int slot = 0; slot < 3; ++slot) memset(memory[slot], 0xa0 + slot, sizeof memory[slot]);
    memcpy(original, memory, sizeof memory);
    actual_size = scenario == SHORT ? FULL_SIZE - 1 : scenario == EXTRA ? FULL_SIZE + 1 : FULL_SIZE;
    ota_manifest_t m = {.kind=OTA_IMAGE_ESP32, .target="fixture-board", .model=100,
                        .release_counter=8, .version="new-fixture", .image_size=FULL_SIZE};
    const ota_policy_t policy = {.target="fixture-board", .model=100, .running_release=7,
                                 .running_version=running_desc.version};
    strcpy(m.url, url);
    memcpy(m.sha256, scenario == SHORT ? fixture_short_sha : scenario == EXTRA ? fixture_extra_sha : fixture_full_sha,
           sizeof m.sha256);
    if (scenario == WRONG_SHA) m.sha256[0] ^= 1;
    if (scenario == TARGET) strcpy(m.target, "different-board");
    if (scenario == MODEL) ++m.model;
    if (scenario == VERSION) { strcpy(m.version, policy.running_version); strcpy(candidate.version, m.version); }
    if (scenario == COUNTER) m.release_counter = policy.running_release;
    if (scenario == EMBEDDED_VERSION) strcpy(candidate.version, "different-version");
    const ota_transport_t transport = {.ctx=&position, .open=open_stream, .read=read_stream,
                                      .valid=valid_stream, .close=close_stream};
    const ota_maintenance_t lock = {.ctx=&lease, .acquire=take_lease, .release=drop_lease};
    const ota_install_observer_t observer = {.ctx=&downloaded, .downloaded=on_download, .integrity_checked=on_integrity};
    bool rejected = true; /* Base must clear this for every non-manifest path. */
    const esp_err_t result = observed ? ota_manager_install_observed(&m, &policy, &transport, &lock, &observer) :
                                       ota_manager_install(&m, &policy, &transport, &lock, &rejected);
    if (scenario == TARGET || scenario == MODEL || scenario == VERSION || scenario == COUNTER)
        check_policy_rejection(result, rejected);
    else
        check_streamed(result, rejected);
    printf("PASS R1_OTA_BASELINE %s %s %s\n", api_name, case_name, argv[3]);
    return 0;
}
