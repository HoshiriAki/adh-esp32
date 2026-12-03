/* Cross-language test only: real firmware parser/encoder/RSA verifier, no HW. */
#include <assert.h>
#include <stdio.h>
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
        ota_policy_t policy = {.target = manifest.target, .model = manifest.model,
            .running_release = manifest.release_counter - 1,
            .max_image_size = UINT32_MAX, .public_key_pem = fixture_public_key};
        assert(ota_manifest_verify(&manifest, &policy, OTA_IMAGE_ESP32) == ESP_OK);
        assert(ota_digest_verify(f->image, f->image_size, manifest.sha256) == ESP_OK);
        policy.running_release = manifest.release_counter;
        assert(ota_manifest_verify(&manifest, &policy, OTA_IMAGE_ESP32) != ESP_OK);
        policy.running_release--;
        manifest.signature[0] ^= 1;
        assert(ota_manifest_verify(&manifest, &policy, OTA_IMAGE_ESP32) != ESP_OK);
        manifest.signature[0] ^= 1;
        manifest.sha256[0] ^= 1;
        assert(ota_manifest_verify(&manifest, &policy, OTA_IMAGE_ESP32) != ESP_OK);
        assert(ota_digest_verify(f->image, f->image_size, manifest.sha256) != ESP_OK);
    }
    puts("PASS SDK Node signatures and 392 canonical bytes accepted by actual C parser/encoder/RSA verifier; replay/tamper rejected");
    return 0;
}
