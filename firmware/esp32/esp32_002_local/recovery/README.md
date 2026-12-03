# Minimal factory recovery

Purpose-built ESP-IDF application for the retained 1 MiB factory slot. It starts only the physical UART console, prints the engineering contribution once, and provides `about` and read-only `ota-status`. It does not initialize Wi-Fi, cellular, USB Host, ADH, NVS, an HTTP listener, image downloads, or eFuse operations. It cannot issue FC10 or erase configuration. It creates no third identity or unauthenticated control command.

If automatic application rollback cannot restore a usable OTA slot, this factory image offers serial diagnostics; authorized image restoration still uses the ESP32 ROM serial downloader and a reviewed wired procedure. This deliberately small recovery is not a remote rescue service. No source file from the production controller is duplicated here.

Build in activated ESP-IDF 5.5.6:

```sh
python ../tools/build_matrix.py --variant recovery --output-dir /absolute/private-builds/adh-runtime
```

The helper resolves its own source paths; invoke it from this directory or use its absolute path. A successful build and image-size check do not prove this image has booted on the owner's board. Verify the actual flash capacity, bootloader rollback support, retained configuration/partition addresses, ROM recovery access, serial output and image digest before any authorized migration. No flashing is performed by the helper. Do not run the production application's default flash target: the production image exceeds this slot.

Existing field devices may retain their known-good factory image instead. Do not replace a working recovery image merely to update the production application. A new-device migration bundle requires independently verified addresses, boot selection and image hashes and is not automatically created by compiling this project.
