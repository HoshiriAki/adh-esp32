#pragma once
/* RELEASE ENGINEERING INPUT, never remotely writable configuration.
 * Override using controlled compiler definitions or an audited release change.
 * No signing private key belongs on a device or in this repository.
 * Counter must be strictly increased for EVERY signed ESP32 release and match
 * the same counter compiled into the new image. Zero/empty values disable OTA.
 * Target must encode exact board + validated hardware revision, not just S3.
 * This module does not claim to replace secure boot against physical reflashing.
 */
#ifndef OTA_RELEASE_TARGET
#define OTA_RELEASE_TARGET "YN038-V1.1"
#endif
#ifndef OTA_RELEASE_MODEL
#define OTA_RELEASE_MODEL 0x0814U
#endif
#ifndef OTA_RELEASE_COUNTER
#define OTA_RELEASE_COUNTER 19U
#endif
#ifndef OTA_RELEASE_PUBLIC_KEY_PEM
#define OTA_RELEASE_PUBLIC_KEY_PEM "-----BEGIN PUBLIC KEY-----\nMIIBojANBgkqhkiG9w0BAQEFAAOCAY8AMIIBigKCAYEAnQXYznCfoVAsk66/twpi\n8T9hBTsVx+obmn3Ss3orOosRPT7+5Jg/XFYIEwJyUK/L8N28ZFBI8aqSVSer8uHN\nXgsr9iYoktEnxl9wEb0usRI2jJc+/DupHlBOkopR7Wln+vIkOEj2prR6nPu/qq01\nhq/kdBajq6KiIXiKYWq7afLFxCFZNVi2SbHT39bMIibP7vo/X8nfrIei2XMFO1Ld\nVfeklUIVZcS65d4LAKj4LNk9e2h5nyfpIr8O7qyyFc5ZJgqcFltgxMPkYDWHQ8yO\n3g8aJU0LETSW2FsXWjDjJ+JP6BfnBq7IDF3s4daHsm01uKkxEa4i9Npi30WBanEO\nfS8HfTB+WFKapXMvXoWTbrtURT6J1SsLIVtsPA2bFoCqbzhO7RuxciPm/MFXrICl\n5kplj81oYbNJ8QiUF0VV0bZitnavwncGHG4bFkQr9kvyoo06ID2P0q2ltKjYBite\nk/jZRYELm+cSFhLjDsbh4S0KME+nD2KKiU/b911roC9XAgMBAAE=\n-----END PUBLIC KEY-----\n"
#endif
