# Espressif ESP32-S31-Function-CoreBoard-1

Moduł ESP32-S31-WROOM-3 (16 MB flash, 16 MB octal PSRAM), gigabitowy Ethernet: wewnętrzny EMAC
ESP32-S31 + PHY Motorcomm YT8531 po RGMII. Bez RS485 i RTC, więc firmware działa jako
[GATE HTTP](../GATE_HTTP.md). Płytka `Espressif ESP32-S31-Function-CoreBoard-1` w menuconfig
(**Board**), preset `s31-coreboard` (zob. [Budowanie](../../README.md#budowanie)), obrazy wydania
`opengr8on-esp32-s31-function-coreboard-1-gate-N16R16-<wersja>.bin` / `…-ota.bin`. Pozostałe płytki:
[Obsługiwane urządzenia](../DEVICES.md).

- [Instrukcja producenta](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp32-s31-function-coreboard-1/user_guide.html)
- [Schemat](https://dl.espressif.com/schematics/esp32-s31-function-coreboard-1-schematics.pdf)

| Funkcja | GPIO / wartość | Opcja |
|---|---|---|
| PHY YT8531: adres | 0 | `CLU_ETH_PHY_ADDR` |
| SMI: MDC / MDIO | 5 / 6 | `CLU_ETH_MDC_GPIO`, `CLU_ETH_MDIO_GPIO` |
| Reset PHY | 7 | `CLU_ETH_PHY_RST_GPIO` |
| RGMII: TXD0–3 / TX_CTL / TXC | 8–11 / 12 / 13 | domyślne ESP-IDF |
| RGMII: RXC / RX_CTL / RXD3–0 | 14 / 15 / 16–19 | domyślne ESP-IDF |
| Przycisk konfiguracji | 61 (BOOT) | `CLU_SETUP_BUTTON_GPIO` |

- YT8531 ma własny kwarc 25 MHz; firmware po resecie PHY włącza z powrotem autonegocjację i
  ustawia opóźnienia zegarów RGMII (~2 ns RX i TX).
- Zegar TX RGMII (125 MHz) z APLL (`CONFIG_ETH_EMAC_RGMII_TX_CLK_SRC_APLL` w
  `configs/sdkconfig.defaults.esp32s31`): MPLL zajmuje PSRAM (400 MHz), z którego nie da się
  uzyskać 125 MHz.
- Linia przerwania PHY (GPIO4) nie jest używana: sterownik odpytuje stan łącza.
- Dwa złącza USB-C: przez mostek USB-UART (konsola na UART0) i natywne USB Serial/JTAG; firmware
  wgrywa się przez którekolwiek. Kreator w przeglądarce (esptool-js) nie obsługuje jeszcze
  ESP32-S31: pierwsze wgranie przez `idf.py flash` albo `esptool`; aktualizacja przez sieć (OTA)
  działa też z przeglądarki.
- Bez RTC: czas z SNTP.
- WiFi domyślnie wyłączone, można włączyć obok Ethernetu.
- RS485 (TF-Bus / MySensors) tylko z zewnętrznym transceiverem na wolnych pinach listwy J2
  (np. GPIO38–40), płytka „Custom”.
- Nieużywane: kodek ES8311 z mikrofonem i wzmacniaczem (I2C 50/51, I2S 52–56, PA 57), dioda RGB
  (GPIO60), port USB Host.
- Sprawdzone na sprzęcie: łącze 1 Gb/s, DHCP, SNTP.

---

# Espressif ESP32-S31-Function-CoreBoard-1

ESP32-S31-WROOM-3 module (16 MB flash, 16 MB octal PSRAM), Gigabit Ethernet: the ESP32-S31's
internal EMAC + a Motorcomm YT8531 PHY over RGMII. No RS485 and no RTC, so the firmware runs as
[GATE HTTP](../GATE_HTTP.md). Board `Espressif ESP32-S31-Function-CoreBoard-1` in menuconfig
(**Board**), `s31-coreboard` preset (see [Building](../../README.md#budowanie)), release images
`opengr8on-esp32-s31-function-coreboard-1-gate-N16R16-<version>.bin` / `…-ota.bin`. Other boards:
[Supported devices](../DEVICES.md#supported-devices).

- [Manufacturer's user guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp32-s31-function-coreboard-1/user_guide.html)
- [Schematic](https://dl.espressif.com/schematics/esp32-s31-function-coreboard-1-schematics.pdf)

| Function | GPIO / value | Option |
|---|---|---|
| YT8531 PHY: address | 0 | `CLU_ETH_PHY_ADDR` |
| SMI: MDC / MDIO | 5 / 6 | `CLU_ETH_MDC_GPIO`, `CLU_ETH_MDIO_GPIO` |
| PHY reset | 7 | `CLU_ETH_PHY_RST_GPIO` |
| RGMII: TXD0–3 / TX_CTL / TXC | 8–11 / 12 / 13 | ESP-IDF defaults |
| RGMII: RXC / RX_CTL / RXD3–0 | 14 / 15 / 16–19 | ESP-IDF defaults |
| Setup button | 61 (BOOT) | `CLU_SETUP_BUTTON_GPIO` |

- The YT8531 has its own 25 MHz crystal; after the PHY reset the firmware turns autonegotiation
  back on and sets the RGMII clock delays (~2 ns RX and TX).
- RGMII TX clock (125 MHz) from the APLL (`CONFIG_ETH_EMAC_RGMII_TX_CLK_SRC_APLL` in
  `configs/sdkconfig.defaults.esp32s31`): the MPLL is held by the PSRAM at 400 MHz, which cannot be
  divided down to 125 MHz.
- The PHY interrupt line (GPIO4) is not used: the driver polls the link state.
- Two USB-C ports: through the USB-UART bridge (console on UART0) and native USB Serial/JTAG;
  either flashes the firmware. The browser flasher (esptool-js) does not support the ESP32-S31
  yet: the first install with `idf.py flash` or `esptool`; network updates (OTA) also work from the
  browser.
- No RTC: time from SNTP.
- WiFi is disabled by default and can be enabled alongside Ethernet.
- RS485 (TF-Bus / MySensors) only with an external transceiver on free J2 header pins (e.g.
  GPIO38–40), board "Custom".
- Unused: ES8311 codec with microphone and amplifier (I2C 50/51, I2S 52–56, PA 57), RGB LED
  (GPIO60), USB Host port.
- Verified on hardware: 1 Gb/s link, DHCP, SNTP.
