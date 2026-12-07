/* Real firmware JSON parser, canonical encoding, release guard and SHA-256. No device. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ota_manager.h"
#include "ota_service.h"
#include "ota_contract_fixtures.h"

int main(void)
{
    for (size_t i = 0; i < sizeof fixtures / sizeof fixtures[0]; ++i) {
        const contract_fixture_t *f = &fixtures[i];
        ota_manifest_t manifest;
        bool available = false;
        assert(ota_service_parse_manifest(f->json, strlen(f->json), &available, &manifest) == ESP_OK);
        assert(available);
        unsigned char canonical[OTA_MANIFEST_WIRE_SIZE];
        assert(OTA_MANIFEST_WIRE_SIZE == 392);
        assert(ota_manifest_encode(&manifest, canonical) == ESP_OK);
        assert(memcmp(canonical, f->canonical, sizeof canonical) == 0);

        size_t image_size = manifest.image_size;
        uint8_t *image = malloc(image_size);
        assert(image);
        for (size_t j = 0; j < image_size; ++j) image[j] = (uint8_t)(j + f->seed);
        assert(ota_digest_verify(image, image_size, manifest.sha256) == ESP_OK);
        assert(ota_digest_verify(image, image_size - 1, manifest.sha256) != ESP_OK);
        image[0] ^= 1;
        assert(ota_digest_verify(image, image_size, manifest.sha256) != ESP_OK);
        image[0] ^= 1;
        free(image);

        ota_policy_t policy = {.target = manifest.target, .model = manifest.model,
            .running_release = manifest.release_counter, .running_version = "fixture.previous"};
        assert(ota_manifest_validate(&manifest, &policy) != ESP_OK);
        /* Counter one is the first built candidate, not an update to itself. */
        if (manifest.release_counter == 1) continue;
        policy.running_release--;
        assert(ota_manifest_validate(&manifest, &policy) == ESP_OK);
        policy.target = "wrong-board";
        assert(ota_manifest_validate(&manifest, &policy) != ESP_OK);
        policy.target = manifest.target;
        --policy.model;
        assert(ota_manifest_validate(&manifest, &policy) != ESP_OK);
        ++policy.model;
        policy.running_version = manifest.version;
        assert(ota_manifest_validate(&manifest, &policy) != ESP_OK);
        policy.running_version = "fixture.previous";
        manifest.sha256[0] ^= 1;
        /* A well-formed digest is not publisher authority. Byte/hash comparison
         * is separate from manifest and running-release checks. */
        assert(ota_manifest_validate(&manifest, &policy) == ESP_OK);
    }
    for (size_t i = 0; i < sizeof invalid_json / sizeof invalid_json[0]; ++i) {
        bool available = true;
        ota_manifest_t manifest;
        if (ota_service_parse_manifest(invalid_json[i], strlen(invalid_json[i]), &available, &manifest) == ESP_OK) {
            fprintf(stderr, "C parser accepted rejected fixture %zu: %s\n", i, invalid_json[i]);
            return EXIT_FAILURE;
        }
        assert(!available);
    }
    const char no_update[] = "{\"schema\":1,\"available\":false}";
    bool available = true;
    ota_manifest_t manifest;
    assert(ota_service_parse_manifest(no_update, sizeof no_update - 1, &available, &manifest) == ESP_OK);
    assert(!available);
    printf("PASS %zu SDK-generated fixtures match actual C parser and 392 canonical bytes; %zu invalid JSON cases rejected; board/counter/version and independent SHA-256 verified\n",
           sizeof fixtures / sizeof fixtures[0], sizeof invalid_json / sizeof invalid_json[0]);
    return 0;
}
