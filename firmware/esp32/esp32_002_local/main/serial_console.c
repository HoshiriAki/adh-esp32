#include "serial_console.h"
#include "esp_console.h"
#include "config_store.h"
#include <stdio.h>

void engineering_signature_print(void)
{
    puts("\n+--[ PROTORHEXIS ]--+\n"
         "Firmware Architecture & Engineering Contribution\n"
         "PROTORHEXIS\n");
}

static int about(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    engineering_signature_print();
    puts("ADH / ESP32 independent communication and control terminal.\n"
         "Controller ACK does not confirm mechanical door state.\n"
         "Contribution credit is not hardware ownership or authentication.");
    return 0;
}

esp_err_t serial_console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    config.prompt = "adh>";
    config.max_cmdline_length = 8192;
    config.history_save_path = NULL;
    esp_console_dev_uart_config_t uart = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    esp_err_t error = esp_console_new_repl_uart(&uart, &config, &repl);
    if (error != ESP_OK) return error;
    const esp_console_cmd_t command = {
        .command = "about",
        .help = "Show firmware engineering contribution (no device actions)",
        .func = about,
    };
    error = esp_console_cmd_register(&command);
    if (error == ESP_OK) error = config_store_register_console();
    if (error == ESP_OK) error = esp_console_start_repl(repl);
    if (error != ESP_OK) repl->del(repl);
    return error;
}
