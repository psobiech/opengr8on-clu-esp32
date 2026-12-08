# Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH

ESP32-S3R8 (8 MB octal PSRAM) z 16 MB flash, Ethernet W5500 na SPI, opcjonalny moduł PoE
(wariant ESP32-S3-POE-ETH). Bez RS485 i RTC, więc firmware działa jako
[GATE HTTP](../GATE_HTTP.md). Płytka `Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH` w menuconfig
(**Board**), preset `s3-eth` (zob. [Budowanie](../../README.md#budowanie)), obrazy wydania
`opengr8on-waveshare-esp32-s3-eth-gate-N16R8-<wersja>.bin` / `…-ota.bin`. Pozostałe płytki:
[Obsługiwane urządzenia](../DEVICES.md).

- [Waveshare ESP32-S3-ETH — wiki producenta](https://www.waveshare.com/wiki/ESP32-S3-ETH)
- [Schemat](https://files.waveshare.com/wiki/ESP32-S3-ETH/ESP32-S3-ETH-Schematic.pdf)

| Funkcja | GPIO / wartość | Opcja |
|---|---|---|
| W5500: SCLK / MOSI / MISO / CS | 13 / 11 / 12 / 14 | `CLU_ETH_SPI_*` |
| W5500: INT / RST | 10 / 9 | `CLU_ETH_SPI_INT_GPIO`, `CLU_ETH_SPI_RST_GPIO` |
| Przycisk konfiguracji | 0 (BOOT) | `CLU_SETUP_BUTTON_GPIO` |

- Wariant PoE ma te same piny; moduł PoE tylko zasila płytkę.
- Złącze USB-C jest podłączone do natywnego USB (GPIO19/20, USB-Serial-JTAG): przez nie wgrywa się
  firmware. Konsola główna zostaje na UART0 (GPIO43/44, wyprowadzone na listwę), log jest też
  na USB.
- Bez RTC: czas z SNTP.
- WiFi domyślnie wyłączone, można włączyć obok Ethernetu.
- Nieużywane: czytnik kart TF, złącze kamery, dioda WS2812 (GPIO21).
- Nie sprawdzone na sprzęcie.

---

# Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH

ESP32-S3R8 (8 MB octal PSRAM) with 16 MB flash, W5500 Ethernet on SPI, optional PoE module
(ESP32-S3-POE-ETH variant). No RS485 and no RTC, so the firmware runs as
[GATE HTTP](../GATE_HTTP.md). Board `Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH` in menuconfig
(**Board**), `s3-eth` preset (see [Building](../../README.md#budowanie)), release images
`opengr8on-waveshare-esp32-s3-eth-gate-N16R8-<version>.bin` / `…-ota.bin`. Other boards:
[Supported devices](../DEVICES.md#supported-devices).

- [Waveshare ESP32-S3-ETH — manufacturer wiki](https://www.waveshare.com/wiki/ESP32-S3-ETH)
- [Schematic](https://files.waveshare.com/wiki/ESP32-S3-ETH/ESP32-S3-ETH-Schematic.pdf)

| Function | GPIO / value | Option |
|---|---|---|
| W5500: SCLK / MOSI / MISO / CS | 13 / 11 / 12 / 14 | `CLU_ETH_SPI_*` |
| W5500: INT / RST | 10 / 9 | `CLU_ETH_SPI_INT_GPIO`, `CLU_ETH_SPI_RST_GPIO` |
| Setup button | 0 (BOOT) | `CLU_SETUP_BUTTON_GPIO` |

- The PoE variant has the same pins; the PoE module only powers the board.
- The USB-C port is wired to native USB (GPIO19/20, USB-Serial-JTAG): firmware is flashed through
  it. The primary console stays on UART0 (GPIO43/44, on the pin header); the log also goes to USB.
- No RTC: time from SNTP.
- WiFi is disabled by default and can be enabled alongside Ethernet.
- Unused: TF card slot, camera connector, WS2812 LED (GPIO21).
- Not verified on hardware.
