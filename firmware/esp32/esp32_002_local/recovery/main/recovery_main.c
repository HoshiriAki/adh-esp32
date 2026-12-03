#include <stdio.h>
#include "esp_console.h"
#include "esp_log.h"
#include "esp_ota_ops.h"

static int about(int argc, char **argv)
{
    (void)argc; (void)argv;
    puts("+--[ PROTORHEXIS ]--+\nFirmware Architecture & Engineering Contribution\nPROTORHEXIS\n"
         "ADH ESP32 serial recovery: no Wi-Fi, USB, modem, or controller writes.\n"
         "Commands: about, ota-status (read-only).\n"
         "Restore images through the physical ROM serial downloader after review.\n"
         "No NVS erase, partition migration, image download, or eFuse command exists.");
    return 0;
}

static int ota_status(int argc, char **argv)
{
    (void)argc; (void)argv;
    for (unsigned slot = 0; slot < 2; ++slot) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
            ESP_PARTITION_SUBTYPE_APP_OTA_0 + slot, NULL);
        if (!p) { printf("slot%u: absent\n", slot); continue; }
        esp_ota_img_states_t state;
        esp_err_t e = esp_ota_get_state_partition(p, &state);
        printf("slot%u: address=0x%lx size=0x%lx state=%d error=%s\n", slot,
               (unsigned long)p->address, (unsigned long)p->size,
               e == ESP_OK ? (int)state : -1, esp_err_to_name(e));
    }
    return 0;
}

void app_main(void)
{
    about(0, NULL);
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    config.prompt = "adh-recovery>";
    config.max_cmdline_length = 128;
    config.history_save_path = NULL;
    esp_console_dev_uart_config_t uart = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    esp_err_t error = esp_console_new_repl_uart(&uart, &config, &repl);
    if (error != ESP_OK) { ESP_LOGE("recovery", "Console unavailable: %s", esp_err_to_name(error)); return; }
    const esp_console_cmd_t commands[] = {
        {.command="about", .help="Show recovery capabilities", .func=about},
        {.command="ota-status", .help="Read two application states", .func=ota_status},
    };
    for (unsigned i = 0; error == ESP_OK && i < sizeof commands / sizeof commands[0]; ++i)
        error = esp_console_cmd_register(&commands[i]);
    if (error == ESP_OK) error = esp_console_start_repl(repl);
    if (error != ESP_OK) { ESP_LOGE("recovery", "Console startup: %s", esp_err_to_name(error)); repl->del(repl); }
}
