# opengr8on-clu-esp32 — sprzętowa CLU Grentona na ESP32-S3

[![CI](https://github.com/psobiech/opengr8on-clu-esp32/actions/workflows/firmware.yml/badge.svg?branch=develop)](https://github.com/psobiech/opengr8on-clu-esp32/actions/workflows/firmware.yml)

> **Uwaga / Note:** Dokumentacja, opisy protokołów i zachowanie firmware w tym repozytorium mogą
> zawierać błędy, nieścisłości lub domysły. Nie gwarantujemy ich dokładności ani kompletności.
> Oprogramowanie jest dostarczane bez żadnej gwarancji — zob. [Zastrzeżenie prawne](#zastrzeżenie-prawne).
>
> Documentation, protocol descriptions and firmware behaviour in this repository may contain errors,
> inaccuracies, or guesswork. No guarantee of accuracy or completeness is provided. The software
> comes with no warranty — see [Disclaimer](#disclaimer).

Firmware, który z ESP32-S3 (R8: 16 MB flash, 8 MB PSRAM) i transceivera RS485 robi jednostkę
centralną (CLU) zgodną z systemem Grenton. Object Manager (OM) — albo rozszerzenie VS Code
[opengr8on-vscode](https://github.com/psobiech/opengr8on-vscode) w jego roli — widzi ją jak zwykłą
CLU: wykrywa ją, wgrywa projekt (OM.LUA / USER.LUA), steruje obiektami i odczytuje diagnostykę.
Po stronie RS485 CLU jest masterem magistrali TF-Bus i obsługuje prawdziwe moduły Grentona lub moduły oparte na MySensors, np. Nippy.

Aby rozpocząć wystarczy płyka z ESP32S3 (np. https://kamami.pl/xiao/1184486-xiao-esp32s3-plytka-z-modulem-wifi-i-ble-esp32-s3-5906623414963.html) i przęglądarka Chrome wraz z **[flasherem w przeglądarce](https://psobiech.github.io/opengr8on-clu-esp32/)**

> **Wczesna faza rozwoju.** Większość funkcji jest przetestowana na hoście (testy jednostkowe,
> porównanie z przechwytem prawdziwej CLU), ale część zachowań jest odgadnięta i może zachowywać się nieco inaczej

## Spis treści

- [Lista funkcji](docs/FEATURES.md)
- [Budowanie i wgrywanie](#budowanie-i-wgrywanie)
- [Architektura](#architektura)
- [Zgodność z CLU_ZWAVE_2](#zgodność-z-clu_zwave_2)
- [Funkcje ponad CLU_ZWAVE_2](#funkcje-ponad-clu_zwave_2)
- [Sprzęt](#sprzęt)
- [Konfiguracja](#konfiguracja)
- [MQTT / Home Assistant](#mqtt--home-assistant)
- [Testy](#testy)
- [Bezpieczeństwo](#bezpieczeństwo)
- [Licencje](#licencje)
- [Zastrzeżenie prawne](#zastrzeżenie-prawne)

## Budowanie i wgrywanie

### Gotowe obrazy

Bez instalowania ESP-IDF. Każde wydanie na stronie
[Releases](https://github.com/psobiech/opengr8on-clu-esp32/releases) ma dla każdego obrazu pełny
obraz `opengr8on-<urządzenie>-<typ>[-<magistrala>]-<pamięć>-<wersja>.bin` (instalacja / aktualizacja
przez USB) i sam obraz aplikacji `…-<wersja>-ota.bin` ([aktualizacja przez sieć](#aktualizacja-przez-sieć-ota)).
Części nazwy:

- `<urządzenie>`: płytka, jak w `docs/devices/<urządzenie>.md` (`waveshare-esp32-s3-rs485-can`,
  `kincony-f8`, `kincony-kc868-a8v3`, `waveshare-esp32-s3-eth`, `esp32-s31-function-coreboard-1`, `grenton-gate`); `custom-esp32s3` = dowolna płytka ESP32-S3,
- `<typ>`: `clu` (CLU_ZWAVE_2) albo `gate` ([GATE HTTP](docs/GATE_HTTP.md)),
- `<magistrala>`: co działa na RS485, `tfbus` (moduły Grenton) albo `mysensors`
  ([MySensors](docs/MYSENSORS.md)); brak przy `gate`,
- `<pamięć>`: `N<flash MB>R<PSRAM MB>`, np. `N16R8` = 16 MB flash, 8 MB PSRAM; musi pasować do płytki.

Nazwy pochodzą z `vendor.opengr8on` presetów w `CMakePresets.json`.

| Płytka | Pełny obraz z wydania (USB) | Układ | Sieć |  Przetestowane | 

| Płytka | Pełny obraz z wydania (USB) | Układ | Sieć |  Przetestowane | 
|---|---|---|---|---|
| [Waveshare ESP32-S3-RS485-CAN](docs/devices/waveshare-esp32-s3-rs485-can.md) ([sklep Kamami](https://kamami.pl/moduly-wifi/1201081-industrial-esp32-s3-control-board-with-rs485-and-can-communication-interfaces-supports-wi-fi-blue-5902186330269.html)) | `opengr8on-waveshare-esp32-s3-rs485-can-clu-tfbus-N16R8-<wersja>.bin` | `esp32s3` | WiFi | TAK|
| [KinCony F8](docs/devices/kincony-f8.md) ([strona produktu](https://www.kincony.com/kincony-f8-esp32-s3-16a-removable-relay-board.html)) | `opengr8on-kincony-f8-clu-tfbus-N16R8-<wersja>.bin` | `esp32s3` | Ethernet | TAK|
| [KinCony KC868-A8v3](docs/devices/kincony-kc868-a8v3.md) ([strona produktu](https://www.kincony.com/esp32-s3-8-channel-relay-module.html)) | `opengr8on-kincony-kc868-a8v3-clu-tfbus-N16R8-<wersja>.bin` | `esp32s3` | Ethernet | TAK|
| [Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH](docs/devices/waveshare-esp32-s3-eth.md) ([sklep Kamami](https://kamami.pl/esp32/1197443-esp32-s3-eth-development-board-10-100mbps-rj45-ethernet-port-wi-fi-bluetooth-support-240mhz-dua-5902186307285.html)) — GATE HTTP | `opengr8on-waveshare-esp32-s3-eth-gate-N16R8-<wersja>.bin` | `esp32s3` | Ethernet | TAK|
| [ESP32-S31-Function-CoreBoard-1](docs/devices/esp32-s31-function-coreboard-1.md) — GATE HTTP, wgrywanie przez `esptool` | `opengr8on-esp32-s31-function-coreboard-1-gate-N16R16-<wersja>.bin` | `esp32s31` | Ethernet 1 Gb/s | TAK|
| [ESP32-S3 N8R8](docs/devices/other-esp32-s3.md) ([sklep Kamami](https://kamami.pl/esp32/1184834-esp32-s3-microcontroller-2-4ghz-wi-fi-development-board-240mhz-dual-core-processor-esp32-s3-wroom-5906623423545.html)) — GATE HTTP, 8 MB flash / 8 MB PSRAM | `opengr8on-custom-esp32s3-gate-N8R8-<wersja>.bin` | `esp32s3` | WiFi | W trakcie|

Wariant CLU z bramką [MySensors](docs/MYSENSORS.md) zamiast TF-Bus: `-clu-mysensors-` zamiast
`-clu-tfbus-`, np. `opengr8on-kincony-f8-clu-mysensors-N16R8-<wersja>.bin`.

[GATE HTTP](docs/GATE_HTTP.md) na dowolnej płytce ESP32-S3 (WiFi, bez TF-Bus):
`opengr8on-custom-esp32s3-gate-N16R8-<wersja>.bin` (16 MB flash, 8 MB PSRAM) albo
`opengr8on-custom-esp32s3-gate-N8R8-<wersja>.bin` (8 MB flash, 8 MB octal PSRAM), każdy z `-ota.bin`
i `.zip`. Przez Ethernet na [Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH](docs/devices/waveshare-esp32-s3-eth.md):
`opengr8on-waveshare-esp32-s3-eth-gate-N16R8-<wersja>.bin`; przez gigabitowy Ethernet na
[ESP32-S31-Function-CoreBoard-1](docs/devices/esp32-s31-function-coreboard-1.md):
`opengr8on-esp32-s31-function-coreboard-1-gate-N16R16-<wersja>.bin` (wgrywanie przez `esptool`,
kreator w przeglądarce nie obsługuje jeszcze ESP32-S31 przez USB; aktualizacja przez sieć działa).
[GATE ALARM](docs/SATEL.md) (Satel) na dowolnej płytce ESP32-S3 (WiFi, 16 MB flash, 8 MB PSRAM):
`opengr8on-custom-esp32s3-gate-alarm-N16R8-<wersja>.bin`, z `-ota.bin` i `.zip`.
Przejście między układami partycji 16 MB i 8 MB wymaga pełnej instalacji przez USB
(kasuje dane); OTA nie zmienia tablicy partycji.

Dla [Grenton GATE](docs/devices/grenton-gate.md) wydanie ma tylko `opengr8on-grenton-gate-clu-N4R8-<wersja>.zip`
(zob. [Wgrywanie z linii poleceń](#wgrywanie-z-linii-poleceń)), bez osobnych `.bin`.

Obrazy można wgrać
**[flasherem w przeglądarce](https://psobiech.github.io/opengr8on-clu-esp32/)** (Chrome / Edge na
komputerze, Web Serial): wybierz w nim obraz `.bin` płytki i tryb: **Instalacja**
(kasuje cały flash), **Aktualizacja** (stan i dysk `a:\` zostają) albo **Tylko ustawienia**.
Ustawienia (seryjny, PIN, WiFi, MQTT) są zapisywane tylko po zaznaczeniu **Zapisz nowe
ustawienia**; bez tego zostają te z urządzenia (instalacja odczytuje je przed kasowaniem i wgrywa
z powrotem). Obraz ustawień powstaje w przeglądarce (ten sam co z `mknvs.py`,
hasła nigdzie nie są wysyłane); można go też pobrać jako `cfg.bin`, a zapisany `cfg.bin`
wczytać z powrotem do formularza (krok 2). Flasher sprawdza, czy obraz
pasuje do podłączonego układu, a po wgraniu pokazuje log UART.

### Aktualizacja przez sieć (OTA)

Z hasłem OTA (`--ota-pass` w `mknvs.py`, pole we flasherze w przeglądarce albo `CLU_OTA_PASSWORD`)
CLU przyjmuje nowy firmware przez HTTP — obraz aplikacji `opengr8on-<obraz>-<wersja>-ota.bin`
z wydania (`<obraz>` = `<urządzenie>-<typ>[-<magistrala>]-<pamięć>`, zob. [Gotowe obrazy](#gotowe-obrazy);
w paczce / artefakcie `opengr8on-<obraz>-ota.bin`, to samo co
`opengr8on_clu_esp32.bin` z budowania; a nie pełny obraz). Bez hasła serwer nie startuje.

**Z przeglądarki:** otwórz `http://IP_CLU:8080/`, wybierz plik, wpisz hasło, **Update**. Strona
najpierw sprawdza hasło, potem wysyła obraz z paskiem postępu (plik `cfg.bin` o rozmiarze 12288 bajtów trafia na `/cfg`, jako ustawienia); po restarcie (~20 s) pokazuje nową
wersję. Działa w każdej przeglądarce (strona i `/ota` to ten sam adres).

**Z linii poleceń:**

```bash
curl -u ota:HASLO --data-binary @opengr8on-waveshare-esp32-s3-rs485-can-clu-tfbus-N16R8-v0.0.3-ota.bin http://IP_CLU:8080/ota
```

Nazwa użytkownika jest dowolna. Obraz trafia do drugiego slotu OTA, jest weryfikowany (układ,
SHA-256, nazwa projektu), a CLU restartuje się do niego; ustawienia, stan i dysk `a:\` zostają.
Bootloader przywraca poprzedni firmware, jeśli nowy nie dostanie IP albo w ciągu 60 s pracy padnie
(wyjątek, watchdog); celowy restart (reset z OM, przycisk MQTT, kolejna aktualizacja) zatwierdza go
od razu (`BOOTLOADER_APP_ROLLBACK_ENABLE`; wymaga bootloadera z tej wersji lub nowszej, wgranego raz przez
USB/UART). Odpowiedzi: `200` — wgrane, restart; `401` — złe hasło (każda próba ~2 s); `400` — nie ten
plik / inny układ; `411` — brak obrazu; `413` — obraz większy niż slot.

**Zmiana ustawień przez sieć** (broker MQTT, WiFi itd. bez USB): zbuduj nowy obraz ustawień
(`mknvs.py`, zob. [Wgrywanie z linii poleceń](#wgrywanie-z-linii-poleceń), krok 2 — z **wszystkimi** wartościami, bo obraz zastępuje całą
partycję `cfg`, także z `--ota-pass`) i wyślij go na ten sam adres z tym samym hasłem:

```bash
curl -u ota:HASLO --data-binary @cfg.bin http://IP_CLU:8080/cfg
```

CLU zapisuje partycję `cfg` i restartuje się. Obraz musi mieć dokładnie rozmiar partycji (12 KB, tak
jak z `mknvs.py`) i zawierać `ota_pass` (8..64 bajty); inaczej odpowiedź to `400`, a poprzednie ustawienia
zostają przywrócone. Nowe hasło obowiązuje po restarcie. Plain HTTP: hasło i ustawienia płyną po LAN jawnym tekstem.

**Z [flashera w przeglądarce](https://psobiech.github.io/opengr8on-clu-esp32/):** tryb **Przez sieć
(OTA)** w kroku 3 (domyślnie nadal wgrywanie przez USB) — adres CLU i hasło OTA; przyjmuje pełny
obraz z wydania (wycina z niego aplikację) albo `…-ota.bin`; z zaznaczonym **Zapisz nowe ustawienia**
wysyła same ustawienia (`POST /cfg`, bez firmware, plik z wydania niepotrzebny; zastępują wszystkie ustawienia
na CLU, więc uzupełnij też WiFi i MQTT). CLU wysyła nagłówki
CORS dla `CLU_OTA_CORS_ORIGIN` (domyślnie `https://psobiech.github.io`), ale strona HTTPS może połączyć się z
adresem HTTP w sieci lokalnej tylko w przeglądarce z dostępem do sieci lokalnej (Chrome, po zgodzie
użytkownika). Gdy połączenie zostanie zablokowane (Firefox, Safari, odmowa), flasher daje link do
strony samej CLU i zapisuje obraz aplikacji do wybrania tam. **Pokaż log CLU (sieć)** w tym trybie pokazuje
log CLU (to samo hasło, `GET /log`), także w trakcie aktualizacji i po restarcie (łączy się ponownie).
Bez przeglądarki: `curl -N -u ota:HASLO http://IP_CLU:8080/log`. Wymaga logu telnet (`CLU_TELNET`).

Uwaga: obrazy `waveshare-esp32-s3-rs485-can`, `kincony-f8`, `kincony-kc868-a8v3`, `waveshare-esp32-s3-eth` i `custom-esp32s3` to ten sam układ (`esp32s3`) — CLU
nie odróżni płytki, wgraj obraz właściwy dla swojej.

### Wgrywanie z linii poleceń

Do linii poleceń służy zip z wydania. Płytki CLU: `opengr8on-<urządzenie>-clu-<pamięć>-<wersja>.zip`
z katalogami `tfbus/` i `mysensors/` (wariant [MySensors](docs/MYSENSORS.md)), każdy z zawartością
artefaktu z GitHub Actions (`opengr8on-<urządzenie>-clu-tfbus-<pamięć>` /
`opengr8on-<urządzenie>-clu-mysensors-<pamięć>`); zip Grenton GATE ma tylko `tfbus/` (bez gotowego
wariantu MySensors). GATE HTTP: `opengr8on-custom-esp32s3-gate-<pamięć>-<wersja>.zip` z jednym
katalogiem `firmware/` (artefakt `opengr8on-custom-esp32s3-gate-<pamięć>`). W każdym katalogu
(`<obraz>` jak w nazwie artefaktu, bez `opengr8on-`):

- `opengr8on-<obraz>-full.bin`: pełny obraz od adresu `0x0` (ten sam co `.bin`
  wydania),
- `opengr8on-<obraz>-ota.bin`: sam obraz aplikacji do aktualizacji przez sieć
  (ten sam co `-ota.bin` wydania),
- osobne obrazy i `flash_args`: aktualizacja bez kasowania ustawień — pełny obraz nadpisuje też
  partycje `nvs` (`0x9000`) i `cfg` (`0x12000`) leżące przed aplikacją,
- `mknvs.py`: obraz ustawień (`cfg.bin`),
- `opengr8on_clu_esp32.elf`: do dekodowania zrzutów awarii tej wersji,
- `CHIP` (`esp32s3` / `esp32`, wartość dla `--chip`) i `VERSION`.

Potrzebny jest Python 3 i:

```bash
pip install "esptool>=5" esp-idf-nvs-partition-gen
```

Port: `/dev/ttyUSB0` / `/dev/ttyACM0` na Linuksie, `/dev/cu.usbserial-…` na macOS, `COM3` na
Windows. Jeśli esptool nie może się połączyć, wejdź w tryb programowania (download mode) ręcznie: przytrzymaj
**BOOT** (GPIO0 do masy), naciśnij i puść **RESET**, puść BOOT.

**1. Pierwsza instalacja** (kasuje cały flash, także ustawienia i dysk `a:\`):

```bash
unzip opengr8on-waveshare-esp32-s3-rs485-can-clu-N16R8-v0.0.2-alpha.zip -d clu && cd clu/tfbus   # albo clu/mysensors
esptool --chip esp32s3 --port /dev/ttyUSB0 erase-flash
esptool --chip esp32s3 --port /dev/ttyUSB0 write-flash 0x0 opengr8on-waveshare-esp32-s3-rs485-can-clu-tfbus-N16R8-full.bin
```

**2. Ustawienia** (opcjonalnie): numer seryjny i PIN emulowanej CLU, WiFi, MQTT, w osobnej
partycji `cfg` (`0x12000`, 12 KB). Wartości z niej mają pierwszeństwo przed wkompilowanymi
domyślnymi; pominięte opcje zostają domyślne (seryjny i PIN losowane przy pierwszym starcie,
widoczne w logu UART).

```bash
python mknvs.py --serial 221010155 --pin ABCD1234 \
    --wifi-ssid MojaSiec --wifi-pass 'haslo-wifi' \
    --mqtt-uri mqtt://192.168.1.10:1883 --mqtt-user clu --mqtt-pass 'haslo-mqtt' \
    -o cfg.bin
esptool --chip esp32s3 --port /dev/ttyUSB0 write-flash 0x12000 cfg.bin
```

| Opcja | Klucz (partycja `cfg`) | Opis |
|---|---|---|
| `--serial` | `cfg/sn` (u32) | numer seryjny CLU, dziesiętnie (jak `CLU_SERIAL`) |
| `--pin` | `cfg/pin` | PIN / klucz prywatny, 8 znaków (jak `CLU_PRIVATE_KEY`) |
| `--wifi-ssid`, `--wifi-pass` | `cfg/wifi_ssid`, `cfg/wifi_pass` | sieć WiFi; tylko obrazy z WiFi (`waveshare-esp32-s3-rs485-can`, `custom-esp32s3`; płytki z Ethernetem są budowane bez WiFi) |
| `--mqtt-uri` | `cfg/mqtt_uri` | broker, np. `mqtt://192.168.1.10:1883`, `mqtts://host:8883`; puste = wartość z menuconfig |
| `--mqtt-user`, `--mqtt-pass` | `cfg/mqtt_user`, `cfg/mqtt_pass` | dane logowania do brokera |
| `--ota-pass` | `cfg/ota_pass` | hasło aktualizacji przez sieć, 8..64 bajty (zob. [Aktualizacja przez sieć](#aktualizacja-przez-sieć-ota)); pominięte = OTA wyłączone |

Obraz zastępuje tylko partycję `cfg`: stan zapisywany w czasie pracy (partycja `nvs`: klucze
projektu z OM, statyczne IP, lista modułów TF-Bus, czas) zostaje, więc ustawienia można zmieniać w
dowolnym momencie — wgraj nowy obraz i zrestartuj. Gdy numer seryjny albo PIN różni się od
obecnego, CLU go przyjmuje, a klucze projektu wracają do fabrycznych (OM wymaga ponownego
`req_set_key`). Pełny obraz z kroku 1 czyści też `cfg`, więc ustawienia wgrywa się po nim.
`--csv plik.csv` zapisuje też źródłowy CSV (z hasłami jawnym tekstem).

**3. Aktualizacja** z zachowaniem ustawień, stanu i dysku `a:\` (z rozpakowanego katalogu;
wgrywa też aktualną tablicę partycji, adresy aplikacji się nie zmieniają):

```bash
esptool --chip esp32s3 --port /dev/ttyUSB0 write-flash @flash_args
```

Bez Pythona: [flasher w przeglądarce](https://psobiech.github.io/opengr8on-clu-esp32/) (wyżej).

Grenton GATE: `--chip esp32`, w pozostałych przykładach bez zmian (tylko `tfbus/`). Wariant MySensors: katalog
`mysensors/`, pełny obraz `opengr8on-<urządzenie>-clu-mysensors-<pamięć>-full.bin`.

### Obrazy z GitHub Actions

Workflow **Firmware** uruchamia równolegle kompilacje płytek i testy hosta, a testy emulatora używają
już zbudowanego obrazu `gate-http`. Przy pushu lub pull requeście na `develop` (oraz przy ręcznym
uruchomieniu) artefakty znajdziesz w **Actions** → przebieg *Firmware* → **Artifacts**; jest osobny
artefakt na obraz, `opengr8on-<obraz>` (zawartość jak katalog `tfbus/` / `mysensors/` / `firmware/`
w `.zip` wydania, zob. wyżej). Do flashera wybierz z niego `…-full.bin` (USB) albo `…-ota.bin` (przez sieć); tagi `v*`
publikują wydanie.

### Wymagania do budowania

- **ESP-IDF 6.1** (projekt budowany na 6.1.1, zob. `dependencies.lock`), target `esp32s3` albo
  `esp32` (Grenton GATE).
- Sieć przy pierwszym budowaniu: component manager pobiera `espressif/mqtt`
  (`components/clu_mqtt/idf_component.yml`), `espressif/w5500` i na `esp32` `espressif/lan87xx`
  (`main/idf_component.yml`) oraz `espressif/onewire_bus` (`components/clu_localio/idf_component.yml`), bo esp-mqtt i sterowniki Ethernet nie są już częścią ESP-IDF 6.
- Lua jest dołączona w repozytorium (`components/lua`), nic więcej nie trzeba instalować.

### Budowanie

Płytkę wybiera preset CMake (`CMakePresets.json`). Każdy ma własny katalog `build/<preset>/`
(z wygenerowanym `sdkconfig` w środku) i target, więc można przełączać się między płytkami bez
`set-target` i bez czyszczenia. Śledzone ustawienia domyślne płytek: `configs/sdkconfig.defaults*`.

| Preset | Płytka | Domyślne (`sdkconfig.defaults` +) |
|---|---|---|
| `waveshare` (domyślny) | [Waveshare ESP32-S3-RS485-CAN](docs/devices/waveshare-esp32-s3-rs485-can.md) | — |
| `gate` | [Grenton GATE](docs/devices/grenton-gate.md) (`esp32`) | — |
| `f8` | [KinCony F8](docs/devices/kincony-f8.md) | `.f8` |
| `a8v3` | [KinCony KC868-A8v3](docs/devices/kincony-kc868-a8v3.md) | `.a8v3` |
| `waveshare-mysensors`, `f8-mysensors`, `a8v3-mysensors` | jw., wariant [MySensors](docs/MYSENSORS.md) (bez presetu dla Grenton GATE) | płytki + `.mysensors` |
| `gate-http` | [GATE HTTP](docs/GATE_HTTP.md) na ESP32-S3 (WiFi) | `.gate-http` |
| `gate-http-N8R8` | [GATE HTTP](docs/GATE_HTTP.md) na ESP32-S3 N8R8 (8 MB flash, 8 MB PSRAM, WiFi) | `.gate-http` + `.N8R8` |
| `s3-eth` | [GATE HTTP](docs/GATE_HTTP.md) na [Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH](docs/devices/waveshare-esp32-s3-eth.md) (Ethernet W5500) | `.gate-http` + `.s3-eth` |
| `s31-coreboard` | [GATE HTTP](docs/GATE_HTTP.md) na [ESP32-S31-Function-CoreBoard-1](docs/devices/esp32-s31-function-coreboard-1.md) (gigabitowy Ethernet YT8531, target `esp32s31`) | `.gate-http` + `.s31-coreboard` |
| `gate-alarm` | [GATE ALARM](docs/SATEL.md) (Satel) na ESP32-S3 (WiFi) | `.gate-alarm` |
| `gate-http-low-memory` | GATE HTTP, profil 4 MB flash / 2 MB PSRAM do [testów emulatora](test/emulator/README.md) (bez wydania) | `.gate-http` + `.gate-http-low-memory` |

ESP-IDF dokłada też plik targetu: `sdkconfig.defaults.esp32s3` / `.esp32` / `.esp32s31` (tablica partycji).

```bash
. /opt/esp-idf/export.sh        # ścieżka do Twojej instalacji ESP-IDF
export IDF_PRESET=f8            # wybór płytki; bez tego: waveshare
idf.py menuconfig               # zob. "Konfiguracja"
idf.py build flash monitor
```

Jednorazowo bez zmiennej: `idf.py --preset gate build`.

### Pierwsze uruchomienie

Log na UART wypisuje `SN=… MAC=… PIN(private key)=…`. Fabryczny klucz projektu jest wyprowadzany z
PIN-u ([opengr8on-node `docs/UDP.pl.md`](https://github.com/psobiech/opengr8on-node/blob/develop/docs/UDP.pl.md#szyfrowanie-i-klucze)). Wpisz PIN w Object Managerze (albo w `clu-repl`) przy
pierwszym `req_set_key`. Linia z PIN-em trafia tylko na UART, nie na telnet.

## Architektura

| Komponent | Rola |
|---|---|
| `main/` | start, WiFi/Ethernet/IP (`clu_net`, `clu_eth`), czas/SNTP/RTC (`clu_time`), serwer UDP/1234 (`udp_server`), diagnostyka OM (`clu_diag`), stan CLU (`clu_state`) |
| `components/clu_crypto` | AES-128-CBC/PKCS#7 (PSA crypto, mbedtls 4) |
| `components/clu_proto` | wyprowadzanie kluczy, ramkowanie TF-Bus, emulowane moduły TF-Bus, protokół TFTP, linie MySensors (czysty C, testowany na hoście) |
| `components/clu_lua` | środowisko Lua: prelude (model obiektów OM), obiekty wirtualne (`objects.lua`) |
| `components/lua` | Lua 5.3.6 (domyślnie, jak w CLU) i 5.5.1 (opcja `CLU_LUA_5_5`), domyślnie `float` + 64-bitowe liczby całkowite; opcjonalny tryb 32-bit (`CLU_LUA_32BITS`) |
| `components/tfbus_uart` | UART RS485 half-duplex |
| `components/tfbus_master` | master magistrali: rejestr modułów, adresowanie, odpytywanie, discovery |
| `components/tfbus_drivers` | sterowniki modułów TF-Bus, zob. [TFBUS.md](docs/TFBUS.md) |
| `components/clu_tftp` | serwer TFTP (a:\ i p:\) |
| `components/clu_telnet` | konsola logów (TCP 23, tylko odczyt) |
| `components/clu_mqtt` | MQTT + discovery Home Assistant |
| `components/clu_http` | obiekty HttpRequest / HttpListener [GATE HTTP](docs/GATE_HTTP.md) |
| `components/clu_satel` | obiekty Satel / SatelZone / SatelInput / SatelOutput [GATE ALARM](docs/SATEL.md) |
| `components/clu_mysensors` | kontroler MySensors, zob. [MYSENSORS.md](docs/MYSENSORS.md) |
| `components/clu_ota` | aktualizacja firmware przez HTTP z hasłem (`POST /ota`), potwierdzanie nowego obrazu |
| `components/clu_rtc` | zegar RTC PCF85063 albo DS3231 na I2C (podtrzymywany bateryjnie) |
| `components/clu_i2c` | wspólne magistrale I2C (jedna na parę pinów: RTC + ekspander IO + wyświetlacz) |
| `components/clu_display` | ekran statusu na OLED SSD1306 (`CLU_DISPLAY`) |
| `components/clu_localio` | IO płytki (PCF8575) jako moduł IO_MODULE_DIN_8, wejścia analogowe i czujniki 1-Wire jako ANALOG_DIN + ONE_WIRE, odpowiadające na ramki TF-Bus |
| `tools/mknvs.py` | obraz partycji `cfg` z ustawieniami dla gotowych obrazów (seryjny, PIN, WiFi, MQTT) |
| `web/` | flasher w przeglądarce (GitHub Pages): obraz z Releases + ustawienia generowane na stronie (`web/nvs.js`) |

Partycje (`partitions.csv`): NVS (klucze, PIN, sieć, czas), `cfg` (12 KB pod `0x12000`, ustawienia
z `mknvs.py`, firmware tylko je czyta), dwie partycje aplikacji po 4 MB, FAT 6 MB jako `a:\`
(projekt, CONFIG.JSON, STORAGE.DAT, certyfikaty).
Dla `gate-http-N8R8`: `partitions_8mb.csv`, dwie partycje aplikacji po 3 MB i FAT 1920 KB.
Dla `gate` i `gate-http-low-memory`: `partitions_4mb.csv`, dwie partycje
aplikacji po 1,5 MB i FAT 896 KB.

> **Pokrycie testami:** Ponad 2265 testów, pokryte 96,5% linii (75% gałęzi)
> całego kodu C i 99,0% kodu Lua; razem 97,1%.
> Testy hosta zastępują ESP-IDF zaślepkami: nie sprawdzają WiFi, FAT, UART ani zegarów na
> prawdziwym sprzęcie. Uzupełniają je testy emulatora ([test/emulator](test/emulator/README.md),
> w CI): prawdziwy obraz ESP32-S3 w `esp-emu`.

## Zgodność z CLU_ZWAVE_2

Punkt odniesienia: CLU_ZWAVE_2 z firmware 5.15.24 (build 2635; raportowane fwApiVer 0x203) i Object Manager 1.13.x. Legenda: ✅ gotowe,
🟡 gotowe, ale niezweryfikowane na prawdziwym sprzęcie / semantyka odgadnięta, ❌ brak.

### Protokół UDP i usługi CLU

| Obszar | Stan | Uwagi |
|---|---|---|
| Discovery, `req_set_key`, `req_reset`, `req:` (Lua), clientReport | ✅ | AES-128-CBC, klucze jak w [opengr8on-node `docs/UDP.pl.md`](https://github.com/psobiech/opengr8on-node/blob/develop/docs/UDP.pl.md) |
| `req_set_clu_ip` | ✅ | statyczny IP w NVS (osobno dla interfejsu, przez który przyszło żądanie), zakładana maska /24, `0.0.0.0` = powrót do DHCP; DNS z cech 25/26 |
| Czas: SNTP (cecha 22), TimeZone (23), OnTimeChange (zdarzenie 13) | ✅ | zapisywane w NVS |
| TFTP (`req_start_ftp` / `req_tftp_stop`, octet + netascii) | ✅ | |
| Diagnostyka OM (`req_diagnostic_refresh` → `m:\DIAGNOSTIC_PACK.JSON`) | ✅ | napięcie zawsze 0 (brak pomiaru) |
| Logi w OM (Diagnostyka › Logi, telnet TCP 23) | ✅ | |
| `req_refresh_modules` (wyszukiwanie nowych modułów) | ✅ | czasy DISCOVER zgodne z przechwytem prawdziwej CLU, zob. [TFBUS.md](docs/TFBUS.md) |

### Lua i obiekty

| Obszar | Stan | Uwagi |
|---|---|---|
| Lua 5.3.6, MAIN/OM/USER.LUA, tryb awaryjny, OBJECT/SYSTEM | ✅ | prelude przetestowane z prawdziwym OM.LUA |
| Lokalna CLU (klasa 0): Uptime, State, Date/Time, AddToLog, SetDateTime | ✅ | |
| Zdalna CLU (klasa 1): `execute(0, "lua")`, `get`/`set`/`execute` | ✅ | w zdarzeniach wywołanie czeka na odpowiedź (korutyna) |
| Timer, Calendar (cron), EventScheduler, PresenceSensor v2, Storage | 🟡 | Storage: trwałe zmienne w `a:\STORAGE.DAT` |
| Scheduler, Thermostat v2, SunriseSunsetCalendar v3 | 🟡 | format danych zgodny z OM, sterowanie niezweryfikowane |
| Push | 🟡 | tylko wpis do logu (brak chmury Grentona) |
| MultiFanACThermostat, PIDcontroller | ❌ | |

### Moduły TF-Bus

| Moduł | Stan | Uwagi |
|---|---|---|
| Master: RESET/SEEK/ADDR_ASSIGN, odpytywanie, obecność | ✅ | kolejność zweryfikowana z przechwytem |
| Nowe moduły: DISCOVER (0x08), VERSION_QUERY, `tfbusDevices` w `a:\CONFIG.JSON` | ✅ | moduły offline adresowane ponownie |
| IO_MODULE_DIN_8 (0x1e), RELAY_DIN_4 (0x15) | ✅ | DOUT/DIN, czasowe Switch*, click/hold ze zboczy wejść |
| ROLLER_SH_DIN_3 (0x2a), ROLLER_SH_DIN (0x17) | 🟡 | maska bitowa ruch/stop niezweryfikowana |
| TOUCH_PANEL_FM_4 (0x1c) | 🟡 | przyciski, temperatura, światło, buzzer; LED niezweryfikowane |
| SMART_PANEL_FM_4 (0x03) | 🟡 | przyciski (LED, etykiety, ikony A / B, tryb), gesty i ich ikony, czujniki, rysowanie (PrintText/PrintFloat/DrawLine/DrawPoint/DrawBox/DrawIcon), strony (SetPageNr/Next/Prev; nazwa strony, Id i nazwy obiektów), Beep; pozostała zawartość stron (PANEL_PAGE) nieobsługiwana |
| DIMMER_MOSFET_DIN (0x1a) | 🟡 | DIMM; zgodne z przechwytem, zdarzenia niezweryfikowane; zob. [TFBUS.md](docs/TFBUS.md#dimmer_mosfet_din) |
| LED_RGBW_DIN (0x18) | 🟡 | LEDRGB, LED_CHANNEL ×4, LED_CCT ×2, PowerSupplyVoltage; zgodne z przechwytem, zdarzenia niezweryfikowane; zob. [TFBUS.md](docs/TFBUS.md#led_rgbw_din) |
| Pozostałe moduły TF-Bus (ściemniacze FM, LED FM, analogowe itd.) | ❌ | brak sterowników |
| Wbudowane IO płytki (PCF8575) jako IO_MODULE_DIN_8 | 🟡 | [KinCony F8](docs/devices/kincony-f8.md) (sprawdzone na sprzęcie), [KC868-A8v3](docs/devices/kincony-kc868-a8v3.md) (sprawdzone na sprzęcie) |
| Wbudowane wejścia analogowe i czujniki 1-Wire (DS18B20 / DS18S20) jako ANALOG_DIN + ONE_WIRE | 🟡 | [KinCony F8](docs/devices/kincony-f8.md#wejścia-analogowe-i-czujniki-1-wire) (niesprawdzone na sprzęcie) |

### Czego brakuje względem CLU_ZWAVE_2

- **Z-Wave** — brak radia; węzły Z-Wave z OM.LUA są pomijane.
- **Ethernet** — wewnętrzny EMAC na targecie `esp32` (LAN8720A na sprzęcie Grenton GATE, inne
  PHY RMII przez sterownik generyczny, np. JL1101) i `esp32s31` (YT8531 po RGMII na
  ESP32-S31-Function-CoreBoard-1); ESP32-S3 nie ma EMAC, więc tam Ethernet tylko
  przez W5500 na SPI (KinCony F8, KC868-A8v3, Waveshare ESP32-S3-ETH) albo wyłącznie WiFi.
- **Pomiar napięcia magistrali** (cechy 27–30, zdarzenia OnBusVoltage*) — brak ADC na płytce.
- **Chmura Grentona** (aplikacja mobilna, Push) — świadomie wyłączona; zamiast niej MQTT + Home Assistant.
- **Aktualizacja firmware z OM** — firmware wgrywa się przez USB albo [OTA](#aktualizacja-przez-sieć-ota).
- Sterowniki większości typów modułów, pełna zawartość stron SMART_PANEL, MultiFanACThermostat,
  PIDcontroller.
- Cechy QoS (24) i TelnetLogLevel (31) są tylko zapamiętywane.

## Funkcje ponad CLU_ZWAVE_2

- **MQTT + discovery Home Assistant** — encje HA tworzone automatycznie z OM.LUA, z nazwami z OM;
  sterowanie przekaźnikami, roletami, zdarzenia przycisków, czujniki paneli. Szczegóły:
  [MQTT / Home Assistant](#mqtt--home-assistant).
- **Diagnostyka firmware w HA** — heap, PSRAM, pamięć Lua, RSSI, IP, przyczyna resetu, liczniki
  TF-Bus, obecność każdego modułu, przycisk Restart.
- **Surowe API obiektów przez MQTT** (opcjonalne) — get/set dowolnej cechy, wywołanie dowolnej
  metody.
- **`MQTT.*` w USER.LUA** — własne mapowania encji, ukrywanie, publikowanie dowolnych tematów.
- **Definicje LuaLS** API skryptów (podpowiedzi w edytorze), zob. [LUALS.md](docs/LUALS.md).
- **MySensors zamiast TF-Bus** (opcja kompilacji), zob. [MYSENSORS.md](docs/MYSENSORS.md).
- **Emulacja GATE HTTP** (HttpRequest / HttpListener) zamiast CLU, zob. [GATE_HTTP.md](docs/GATE_HTTP.md).
- **Emulacja GATE ALARM** (centrala Satel INTEGRA przez ETHM-1) zamiast CLU, zob. [SATEL.md](docs/SATEL.md).
- **Bez chmury Grentona** — OM nie rejestruje CLU w chmurze (zob. niżej).
- **Aktualizacja firmware przez sieć** (OTA, HTTP z hasłem, cofanie nieudanej aktualizacji).
- **Lua 5.5** jako opcja kompilacji.
- **Wzmocnienia bezpieczeństwa** zgodne z OM; jedyna zmiana obsługi: discovery, klucz i TFTP tylko w oknie
  konfiguracji po starcie lub po wciśnięciu BOOT (zob. [Bezpieczeństwo](#bezpieczeństwo)).
- **Testy hosta** porównujące sterowniki bajt po bajcie z przechwytem prawdziwej CLU.

## Sprzęt

Piny, profile i uwagi do każdej płytki: [docs/DEVICES.md](docs/DEVICES.md). Wymagany PSRAM, zob.
[Wymagania pamięci](docs/DEVICES.md#wymagania-pamięci).

| Płytka | Układ | Sieć | Uwagi |
|---|---|---|---|
| [Waveshare ESP32-S3-RS485-CAN](docs/devices/waveshare-esp32-s3-rs485-can.md) | ESP32-S3R8 | WiFi | zalecana; RS485 i RTC na płytce |
| [Inne płytki ESP32-S3](docs/devices/other-esp32-s3.md) | ESP32-S3, 16 MB / 8 MB PSRAM | WiFi | własny transceiver RS485 |
| [KinCony F8](docs/devices/kincony-f8.md), [KC868-A8v3](docs/devices/kincony-kc868-a8v3.md) | ESP32-S3 N16R8 | Ethernet W5500 | 8 przekaźników + 8 wejść jako IO_MODULE_DIN_8 |
| [Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH](docs/devices/waveshare-esp32-s3-eth.md) | ESP32-S3R8, 16 MB flash | Ethernet W5500 (opcjonalnie PoE) | GATE HTTP; bez RS485 i RTC |
| [ESP32-S31-Function-CoreBoard-1](docs/devices/esp32-s31-function-coreboard-1.md) | ESP32-S31-WROOM-3, 16 MB / 16 MB PSRAM | Ethernet 1 Gb/s YT8531 | GATE HTTP; target `esp32s31` |
| [Grenton GATE](docs/devices/grenton-gate.md) | ESP32-WROVER-B | Ethernet LAN8720A | target `esp32` |

Płytki dostępne w sklepach:

- [Waveshare ESP32-S3-RS485-CAN — Kamami](https://kamami.pl/moduly-wifi/1201081-industrial-esp32-s3-control-board-with-rs485-and-can-communication-interfaces-supports-wi-fi-blue-5902186330269.html)
- [KinCony F8 — KinCony](https://www.kincony.com/kincony-f8-esp32-s3-16a-removable-relay-board.html)
- [KinCony KC868-A8v3 — KinCony](https://www.kincony.com/esp32-s3-8-channel-relay-module.html)
- [Waveshare ESP32-S3-ETH / ESP32-S3-POE-ETH — Waveshare](https://www.waveshare.com/wiki/ESP32-S3-ETH)
- [ESP32-S3 Mini N8R8 — Kamami](https://kamami.pl/esp32/1203762-esp32-s3-mini-development-board-based-on-esp32-s3fh4r2-esp32-s3-pico-1-n8r8-dual-core-processor-24.html) (wariant N8R8 ma 8 MB flash; wymagane jest 16 MB)

## Konfiguracja

Wszystko w `idf.py menuconfig` na głównym poziomie menu; opcje ESP-IDF w **Advanced (ESP-IDF)**.

**Board** (`CLU_BOARD`) ustala sprzęt płytki: interfejs Ethernet, piny RS485 / I2C / W5500 / PHY,
układ RTC, IO na płytce i przycisk setup. Dla wybranej płytki te opcje są ukryte i zawsze zgodne
z płytką (także po zmianie płytki w istniejącym `sdkconfig`); **Custom** pokazuje je wszystkie,
zaczynając od wartości poprzednio wybranej płytki. Domyślnie: Waveshare ESP32-S3-RS485-CAN na
`esp32s3`, Grenton GATE na `esp32`; presety `f8` / `a8v3` wybierają płytki KinCony. Rozmiar flash,
tryb PSRAM i konsola to opcje ESP-IDF: ustawia je target i `configs/sdkconfig.defaults.*` presetu.

### Sieć

| Opcja | Domyślnie | Opis |
|---|---|---|
| `CLU_ETH` | z płytki (Custom: y na `esp32`, n na `esp32s3`) | Ethernet |
| `CLU_ETH_IF` | EMAC na `esp32`, W5500 na `esp32s3` | wewnętrzny EMAC + PHY RMII (tylko `esp32`, zob. [Grenton GATE](docs/devices/grenton-gate.md)) albo W5500 na SPI (zob. [KinCony F8](docs/devices/kincony-f8.md), [KC868-A8v3](docs/devices/kincony-kc868-a8v3.md)) |
| `CLU_ETH_PHY` | LAN87xx | EMAC: sterownik PHY, LAN8720A albo generyczny IEEE 802.3 (np. JL1101) |
| `CLU_ETH_SPI_*_GPIO` | z płytki (Custom: piny F8) | W5500: SCLK / MOSI / MISO / CS / INT (`-1` = odpytywanie co 10 ms) / RST (`-1` = brak) |
| `CLU_ETH_SPI_CLOCK_MHZ` | 20 | W5500: zegar SPI |
| `CLU_WIFI` | y bez Ethernetu, n z nim | WiFi STA; z Ethernetem opcjonalne (oba równolegle) |
| `CLU_WIFI_SSID` / `CLU_WIFI_PASSWORD` | — | sieć WiFi; `cfg/wifi_ssid` / `cfg/wifi_pass` z partycji `cfg` mają pierwszeństwo ([`mknvs.py`](#wgrywanie-z-linii-poleceń)); bez SSID WiFi jest wyłączone |
| `CLU_WIFI_BSSID` | puste | przypięcie do konkretnego AP (`aa:bb:cc:dd:ee:ff`) |
| `CLU_WIFI_WPA3_ONLY` | n | odrzucaj AP z WPA2 |
| `CLU_WIFI_MAX_TX_POWER` | 0 | moc nadawania w 0,25 dBm, 0 = domyślna sterownika |

Adres IP: DHCP; statyczny ustawia OM przez `req_set_clu_ip` (zapisywany w NVS, także gdy równy
bieżącemu adresowi z DHCP — wtedy go przypina), osobno dla
każdego interfejsu: zmienia się konfiguracja tego, przez który przyszło żądanie (podsieć nadawcy;
spoza obu podsieci: Ethernet). WiFi: przestrzeń NVS `clu_net` (jak dotąd), Ethernet: `clu_net_eth`;
serwery DNS (cechy 25/26) są wspólne. W odpowiedziach (`resp:<ip>:…`) CLU podaje adres
interfejsu, przez który widzi rozmówcę. Przy obu interfejsach trasa domyślna idzie przez Ethernet.

### Tożsamość CLU

| Opcja | Domyślnie | Opis |
|---|---|---|
| `CLU_SERIAL` | losowy | numer seryjny (dziesiętnie), zapisywany w NVS przy pierwszym starcie |
| `CLU_PRIVATE_KEY` | losowy | PIN / klucz prywatny (8 znaków A–Z0–9) |
| `CLU_IV` | losowy | fabryczny IV projektu (32 znaki hex) |
| `CLU_DEVICE` | CLU_ZWAVE_2 | typ urządzenia widziany przez OM (`Device type`): CLU_ZWAVE_2 (hwType 0x13, fwApiVer 0x203, firmware 5.15.24-2635) albo GATE HTTP (hwType 0x12, fwApiVer 0x578, firmware 1.4.2-2346, [GATE_HTTP.md](docs/GATE_HTTP.md)), albo GATE ALARM (jak GATE HTTP z fwType 2, [SATEL.md](docs/SATEL.md)) |

Numer seryjny i PIN ustawione w menuconfig zastępują zapisane w NVS; puste = wartości z partycji
`cfg` (gotowe obrazy, `mknvs.py`, zob. [Gotowe obrazy](#gotowe-obrazy)), a bez nich
zapisane w NVS albo losowe przy pierwszym starcie.

### TF-Bus / RS485

Podmenu **RS485 bus (TF-Bus / MySensors)**.

| Opcja | Domyślnie | Opis |
|---|---|---|
| `CLU_BUS` | `CLU_TFBUS` | co działa na pinach RS485 / UART: `CLU_TFBUS` (master TF-Bus), `CLU_MYSENSORS` ([MYSENSORS.md](docs/MYSENSORS.md)) albo `CLU_BUS_NONE` (RS485 wyłączone: tylko obiekty wirtualne, skrypty, usługi sieciowe i IO na płytce; jedyny wybór przy `CLU_DEVICE` = GATE HTTP / GATE ALARM) |
| `CLU_RS485_UART` | 1 | numer UART |
| `CLU_RS485_TX_GPIO` / `RX_GPIO` | z płytki (Custom: 17 / 18, na `esp32` 4 / 3) | piny |
| `CLU_RS485_DE_GPIO` | z płytki (Custom: 21, na `esp32` 5) | pin DE/RE, `-1` = transceiver z automatycznym kierunkiem (F8, A8v3) |
| `CLU_TFBUS_BAUD` | 115200 | prędkość TF-Bus (MySensors: własna opcja, zob. [MYSENSORS.md](docs/MYSENSORS.md)) |

### IO na płytce, RTC, wyświetlacz

Opcje **On-board IO as a TF-Bus module (PCF8575)**, **RTC** i wyświetlacza, w menu zaraz pod
**RS485 bus (TF-Bus / MySensors)**.

| Opcja | Domyślnie | Opis |
|---|---|---|
| `CLU_LOCAL_IO` | n (y w profilach F8 / A8v3) | 8 przekaźników + 8 wejść płytki na PCF8575 jako IO_MODULE_DIN_8, zob. [KinCony F8](docs/devices/kincony-f8.md), [KC868-A8v3](docs/devices/kincony-kc868-a8v3.md); działa z każdym `CLU_BUS`, także bez RS485 (`CLU_BUS_NONE`) |
| `CLU_LOCAL_IO_SDA_GPIO` / `SCL_GPIO` | 8 / 18 | I2C ekspandera (te same piny co RTC = wspólna magistrala) |
| `CLU_LOCAL_IO_ADDR` | 0x24 (A8v3: 0x22) | adres PCF8575 |
| `CLU_LOCAL_IO_OUT_PINS` | P10–P17 | przekaźniki na P10–P17 (wejścia P00–P07, F8) albo P00–P07 (wejścia P10–P17, A8v3) |
| `CLU_LOCAL_IO_OUT_ACTIVE_LOW` / `IN_ACTIVE_LOW` | y / y | polaryzacja wyjść / wejść |
| `CLU_LOCAL_IO_SN` | losowy | numer seryjny modułu (dziesiętnie), zapisywany w NVS |
| `CLU_LOCAL_IO_ANALOG_INPUTS` | pusta (F8: `5:1.51,7:1.51,6:6.667,4:6.667`) | piny ADC1 jako AnalogIN modułu ANALOG_DIN (`GPIO:współczynnik`), zob. [KinCony F8](docs/devices/kincony-f8.md#wejścia-analogowe-i-czujniki-1-wire) |
| `CLU_LOCAL_IO_ONEWIRE_GPIOS` | pusta | piny magistral 1-Wire, do 4 (DS18B20 / DS18S20 jako moduły ONE_WIRE); F8: osobno dla każdego zacisku DIN1–DIN4 w `CLU_LOCAL_IO_F8_DINx_MODE` |
| `CLU_LOCAL_IO_SN3` | losowy | numer seryjny modułu ANALOG_DIN, zapisywany w NVS |
| `CLU_RTC` | y (n na `esp32`) | zegar RTC (brak układu jest logowany i pomijany) |
| `CLU_RTC_CHIP` | PCF85063 | układ: PCF85063 (Waveshare) albo DS3231 (KinCony F8, KC868-A8v3) |
| `CLU_RTC_SDA_GPIO` / `SCL_GPIO` | 39 / 38 | piny I2C zegara RTC (mogą być wspólne z ekspanderem IO) |
| `CLU_DISPLAY` | n (y w profilu F8) | ekran statusu na OLED SSD1306 128x64 (I2C), zob. [KinCony F8](docs/devices/kincony-f8.md#wyświetlacz) |
| `CLU_DISPLAY_SDA_GPIO` / `SCL_GPIO` / `ADDR` | 8 / 18 / 0x3c | piny I2C i adres wyświetlacza (magistrala może być wspólna z RTC i ekspanderem IO) |

### Inne

| Opcja | Domyślnie | Opis |
|---|---|---|
| `CLU_SOFT_RESET` | y | `req_reset` przeładowuje Lua zamiast restartu układu |
| `CLU_SETUP_WINDOW_S` | 0 | okno konfiguracji po uruchomieniu CLU [s]: discovery, zmiana klucza/IP, TFTP (`0` = zawsze) |
| `CLU_SETUP_BUTTON_GPIO` | 0 (BOOT; GATE: 34) | przycisk otwierający okno konfiguracji w trakcie pracy, `-1` = brak; tylko gdy `CLU_SETUP_WINDOW_S` ≠ 0 |
| `CLU_LUA_5_3` / `CLU_LUA_5_5` | 5.3 | wersja Lua (5.3 jak w CLU, 5.5 eksperymentalnie) |
| `CLU_LUA_FLOAT` | y | liczby Lua typu `float` (~7 cyfr znaczących) zamiast `double`; liczby całkowite Lua pozostają 64-bitowe |
| `CLU_LUA_32BITS` | n | tryb ograniczony: liczby całkowite Lua są 32-bitowe (≥2³¹ stają się ujemne), a `millis` przekracza zakres po ok. 24,9 dnia; liczby Lua typu `float` |
| `CLU_LUA_MEM_LIMIT_KB` | 4096 | limit sterty Lua (KB) |
| `CLU_LUA_INTERNAL_RESERVE_KB` | 64 | wewnętrzny RAM zostawiany dla systemu |
| `CLU_TELNET` | y | konsola logów |
| `CLU_TELNET_PORT` / `MAX_CLIENTS` / `HISTORY` | 23 / 2 / 8192 | port, liczba klientów, bufor historii |
| `CLU_TELNET_ALLOW` | puste (wszyscy) | dozwolone adresy: IP lub CIDR |
| `CLU_OTA` | y | aktualizacja przez sieć ([OTA](#aktualizacja-przez-sieć-ota)) |
| `CLU_OTA_PASSWORD` | puste (wyłączone) | hasło OTA, 8..64 znaki; `cfg/ota_pass` z partycji `cfg` ma pierwszeństwo |
| `CLU_OTA_PORT` | 8080 | port HTTP (strona aktualizacji pod `/`) |
| `CLU_OTA_CORS_ORIGIN` | `https://psobiech.github.io` | strona, która może wywołać `POST /ota` z przeglądarki (CORS); puste = tylko strona CLU |

### Projekt

Projekt wgrywa się normalnie z Object Managera (OM.LUA, USER.LUA przez TFTP). Moduły TF-Bus
wykrywa się w OM przyciskiem odświeżania modułów; lista trafia do `a:\CONFIG.JSON`.

Listą modułów zarządza CLU: każdy moduł wykryty na magistrali dostaje najniższy wolny adres,
zapamiętany w NVS razem z numerem seryjnym, więc adresy nie zmieniają się po restarcie.
Magistrala działa od startu, także bez MAIN.LUA / OM.LUA (wykrywanie, odpytywanie,
`tfbusDevices`); OM.LUA tylko przypisuje modułom nazwy po numerze seryjnym, a inicjalizacja
modułów (sterowniki) rusza po `SYSTEM.Init`. Moduł z OM.LUA, którego CLU nie zna, jest
dopisywany do listy. Moduły znikają z listy tylko przy odświeżeniu modułów
(`req_refresh_modules`), gdy nie ma ich na magistrali; moduł chwilowo offline zostaje. Usunięty
moduł zachowuje jednak swój adres: gdy wróci, dostaje ten sam, a nowe moduły zajmują go dopiero,
gdy nie ma już innych wolnych adresów.

Zamiast Object Managera można użyć rozszerzenia VS Code
[opengr8on-vscode](https://github.com/psobiech/opengr8on-vscode): projekt jako pliki YAML + Lua
w gicie, z których generuje te same OM.LUA / USER.LUA co Object Manager i wysyła je przez TFTP;
wykrywa CLU, pokazuje moduły, wartości na żywo i logi (telnet).

## MQTT / Home Assistant

### Włączenie

`idf.py menuconfig` → **OpenGr8on MQTT / Home Assistant**:

| Opcja | Domyślnie | Opis |
|---|---|---|
| `CLU_MQTT_BROKER_URI` | puste = wyłączone | np. `mqtt://192.168.1.10`, `mqtts://broker:8883`; `cfg/mqtt_uri` z partycji `cfg` ma pierwszeństwo ([`mknvs.py`](#wgrywanie-z-linii-poleceń)) |
| `CLU_MQTT_USERNAME` / `PASSWORD` | anonimowo | `cfg/mqtt_user` / `cfg/mqtt_pass` z partycji `cfg` mają pierwszeństwo |
| `CLU_MQTT_CLIENT_ID` | `opengr8on-CLU<serial>` | |
| `CLU_MQTT_TOPIC_BASE` | `grenton` | |
| `CLU_MQTT_KEEPALIVE` | 30 s | |
| `CLU_MQTT_SCAN_MS` | 300 ms | interwał skanowania stanu obiektów (komendy i zdarzenia obiektów wyzwalają skan od razu) |
| `CLU_MQTT_HA_DISCOVERY` | y | discovery Home Assistant |
| `CLU_MQTT_HA_PREFIX` | `homeassistant` | prefiks discovery |
| `CLU_MQTT_DIAGNOSTICS` | y | encje diagnostyczne firmware |
| `CLU_MQTT_DIAG_INTERVAL` | 30 s | próbkowanie diagnostyki |
| `CLU_MQTT_LOG` | **n** | log (ESP_LOG, Lua `print`) na `<base>/system/log`, linia na wiadomość, QoS 0; bufor `CLU_MQTT_LOG_BUFFER` (4096 B) na czas rozłączenia |
| `CLU_MQTT_OBJECT_API` | **n** | surowe API obiektów (zob. niżej) |

Klient łączy się, gdy CLU dostanie adres IP (bez czekania na skrypty Lua), o ile cecha lokalnej
CLU **UseCloud (18)** = 1 — domyślnie w OM; OM.LUA zapisuje `CLUxxx:set(18, 1)`. Discovery Home
Assistanta jest wysyłane po `SYSTEM.Init` (po OM.LUA). `CLUxxx:set(18, 0)` (z OM, `req:` lub skryptu)
publikuje `offline` i rozłącza, `set(18, 1)` łączy ponownie. `CLUxxx:get(19)` (CloudConnection) = 1,
gdy broker jest połączony.

**Brak rejestracji w chmurze Grentona.** Przy UseCloud=1 OM (1.12.1) zwykle czyta
`a:\CLOUD-PUBLIC.CSR`, zleca podpisanie chmurze Grentona i wgrywa `CLOUD-PUBLIC.CRT` /
`CLOUD-ROOT.PEM` — ale tylko gdy `a:\CLOUD-PUBLIC.CRT` nie istnieje lub jest pusty. Firmware przy
starcie zapisuje niepusty zastępczy `CLOUD-PUBLIC.CRT`, więc OM pomija ten krok.

**TLS** (`mqtts://`, `wss://`): CA z `a:\MQTT_CA.PEM`, jeśli istnieje (wgranie przez TFTP), w
przeciwnym razie wbudowany pakiet publicznych CA.

### Home Assistant

1. Zainstaluj broker (np. dodatek Mosquitto) i integrację MQTT w HA z włączonym discovery
   (Home Assistant 2024.11 lub nowszy: discovery per urządzenie).
2. Utwórz użytkownika brokera dla CLU, wpisz URI i dane w menuconfig, zbuduj i wgraj.
3. Wgraj projekt z OM. Po połączeniu CLU pojawia się w HA jako urządzenie nazwane według
   `-- NAME_CLU` z OM.LUA, a każdy moduł TF-Bus jako osobne urządzenie podpięte pod CLU
   (`via_device`, nazwa `<model> <numer seryjny>`) z własnymi wejściami / wyjściami; obiekty
   wirtualne, cechy użytkownika i diagnostyka zostają przy CLU. Encje mają nazwy z komentarzy
   `-- NAME_IO`.

Urządzenie CLU: model = płytka (menuconfig „Board”), `hw_version` = układ i jego rewizja,
`sw_version` = wersja tego firmware (nie wersja Grentona zgłaszana do OM). Urządzenie modułu:
producent Grenton (moduły płytki: OpenGr8on, moduły węzłów MySensors: MySensors), `sw_version` / `hw_version` z VERSION_QUERY magistrali
(konfiguracje są wysyłane ponownie, gdy wersje pojawią się po zbudowaniu encji). Encje modułu znanego
masterowi magistrali są dostępne tylko, gdy CLU jest online **i** łącze modułu
(`<base>/system/tfbus/modules/<module>`) = ON — moduł, który przestał odpowiadać, pokazuje encje
jako niedostępne zamiast starych wartości (moduł, którego master jeszcze nie zna, dostaje to, gdy się
pojawi). Temat łącza jest publikowany także bez diagnostyki.

Discovery jest per urządzenie HA, ze skróconymi kluczami HA (`stat_t`, `cmd_t`, `dev`, …): jedna
konfiguracja retained `homeassistant/device/<object_id>/config` z encjami w `cmps`.

| `object_id` | Zawartość |
|---|---|
| `opengr8on_CLU<serial>` | obiekty OM na CLU (wirtualne, lokalna CLU) |
| `opengr8on_CLU<serial>_var` | cechy użytkownika CLU |
| `opengr8on_CLU<serial>_system` | diagnostyka firmware (`CLU_MQTT_DIAGNOSTICS`) |
| `opengr8on_CLU<serial>_<moduł>` | moduł (osobne urządzenie HA) |
| `opengr8on_CLU<serial>_<obiekt>` | obiekt z `subdevice = true` (przycisk i ekran panelu, LED_CHANNEL, LED_CCT): urządzenie pod modułem |

Pierwsze trzy to jedno urządzenie HA (te same `ids`). Konfiguracje są wysyłane przy każdym połączeniu
i gdy HA opublikuje `online` na `homeassistant/status`. Encja, która zniknęła po zmianie OM.LUA lub
USER.LUA, jest raz wysyłana jako `{"p": "<platforma>"}` (HA ją usuwa); urządzenie bez encji dostaje
pustą konfigurację. Lista wysłanych encji jest w `a:\STORAGE.DAT`. Konfiguracje per encja ze
starszego firmware (`homeassistant/<component>/opengr8on_CLU<serial>/<id>/config`) są czyszczone raz.

| Klasa | Encja HA | Polecenia |
|---|---|---|
| DOUT (4) | `switch` | ON/OFF → SwitchOn/SwitchOff |
| DIN (3) | `binary_sensor` + `event` | — |
| DIMM (5) | `light` (schemat JSON, `brightness`) | jasność → Value; ON → SwitchOn (ostatnia wartość), OFF → SwitchOff; `transition` → Ramp (ON/OFF) |
| LED_CHANNEL (49) | własne urządzenie pod modułem: `light` (schemat JSON, `brightness`), `event` (value_change, switch_on/off, value_rise/lower, out_of_range), `number` Ramp Time (config) | jasność → SetValue; ON → SwitchOn (ostatnia wartość), OFF → SwitchOff; `transition` → Ramp; Ramp Time → RampTime (0–15000 ms) |
| LED_CCT (72) | własne urządzenie pod modułem: `light` (schemat JSON, `color_temp`, 2700–6500 K), `event` (value_change, color_temp_change, switch_on/off, out_of_range), `number` Ramp Time (config) | jak LED_CHANNEL + temperatura → SetColorTemp |
| LEDRGB (9) | `light` (schemat JSON, `rgbw`), `event` (jak LED_CHANNEL), `number` Ramp Time / Red / Green / Blue Correction (config) | kolor/jasność → SetRGBvalue + SetWhiteValue; ON → ostatni kolor, OFF → SwitchOff; `transition` → Ramp; Ramp Time → RampTime (0–15000 ms), korekcje → Red/Green/BlueCorrection (0–100 %) |
| BUTTON (7) | `event` (press, release, short_press, long_press, hold, click) | — |
| PANEL_BUTTON (30) | własne urządzenie pod panelem: `event` jak BUTTON, `button` LED Green On / LED Red On / LED Off / LED Green Blink / LED Red Blink, `text` Label / Icon A / Icon B, `select` Mode | PRESS → LedSwitchOn / RedLedSwitchOn / LedSwitchOff / ShowOK / ShowError (panel nie zgłasza stanu LED); Label → SetLabel, Icon A / Icon B → SetIconA / SetIconB (nazwa pliku ikony; do 15 znaków); Mode → SetMode (Monostable / Bistable / Locked) |
| ROLLER_SHUTTER (24) | `cover` (0 zamknięta … 100 otwarta) | OPEN/CLOSE → HoldUp/HoldDown, STOP, pozycja → SetPosition |
| PANELSENSTEMP (20) / PANELSENSLIGHT (21) | `sensor` °C / % | — |
| PowerSupplyVoltage (12) | `sensor` V | — |
| AnalogIN (12, moduł ANALOG_DIN) | `sensor` Value (bez jednostki: zależy od wejścia i `Scale`) | — |
| ONEW_SENSOR (23) | `sensor` °C | — |
| ONE_WIRE_HUB (73) | `sensor` aktywne czujniki (diagnostyka), `button` RefreshSensors | PRESS → RefreshSensors |
| PANEL (29, SMART_PANEL_FM_4) | własne urządzenie pod panelem: `event` (gesture_up/down/left/right, proximity, page_change, display_on/off), `button` Display On / Beep / Display Clear / Display Show Buttons / Display Next Page / Display Previous Page, `text` Display Text, `number` Display X / Y / Display Page, `select` Display Font | Display Clear: wybudzenie + ClearScreen + wyświetlenie; Display Text: wybudzenie + PrintText(X, Y, tekst ≤ 16 znaków, czcionka) + wyświetlenie, bez czyszczenia (Clear, potem kilka Text składa ekran); każda encja kończy rysowanie sama (inaczej panel pokazuje `! TIMEOUT !`), Draw zamiast DisplayContent na panelach z fwApiVer < 5; Display Page → SetPageNr (stan: ostatnio ustawiona strona); brak polecenia wyłączenia ekranu |
| Timer (6) | `sensor` pozostały czas (s, zaokrąglany w górę), `button` start / stop | PRESS → Start / Stop |
| Calendar (15) | `switch` State, `sensor` ToNextRun (min), `event` calendar | ON/OFF → Start/Stop |
| Scheduler (16) | `sensor` Value, `switch` running (State) | ON/OFF → Start/Stop |
| Thermostat v2 (18) | `climate`: tryb off / heat, presety none / away / auto / boost, temperatura zadana i bieżąca, akcja heating / idle | temperatura (5–35 °C, krok 0,5) → PointValue; heat / off → Start / Stop; away → tryb urlopowy, auto → harmonogram, boost → HeatUp (+5 °C na 60 min), none → wyjście z away / auto |
| PresenceSensor v2 (40) | `binary_sensor` occupancy, `switch` locked | ON/OFF → Locked (cecha 5) |
| SunriseSunsetCalendar (39) | `sensor` wschód / zachód (timestamp), `binary_sensor` dzień | — |
| Statistics (47) / StatisticsPulse (48) | `sensor` Value | — |
| cecha użytkownika CLU (`_type` w OM.LUA) | `number` (liczba, pole), `text` (napis, do 255 bajtów), `switch` (boolean) | wartość → zmienna (przez `setVar` z OM.LUA) |
| lokalna CLU (0)¹ | `sensor` czas startu i stan (starting/ok/emergency), `event` time_change | — |
| moduł TF-Bus (2)¹ | `binary_sensor` connectivity | — |
| firmware (`system`)¹ | `sensor` wersja firmware, heap / min. heap / PSRAM / pamięć Lua (KiB), obciążenie rdzeni CPU, RSSI, IP, przyczyna resetu, ostatnia awaria, moduły online / łącznie / pominięte odpytania, obciążenie / zajętość TF-Bus; `button` Restart | — |

Kanały modułów płytki (on-board IO), za którymi nie ma sprzętu, nie dostają domyślnych encji: OM
widzi wszystkie obiekty emulowanego modułu, a np. DOUT modułu wejść GPIO niczego nie sterują,
jego DIN poza listą pinów lub na pinie magistrali 1-Wire są zawsze nieaktywne, nieustawione wejścia
AnalogIN, PowerSupplyVoltage i AnalogOUT nie mają sprzętu. `MQTT.expose` w USER.LUA nadal je wystawia.

¹ `CLU_MQTT_DIAGNOSTICS`, sekcja „Diagnostic” w HA. Heap, PSRAM, pamięć Lua, RSSI i pominięte
odpytania próbkowane co `CLU_MQTT_DIAG_INTERVAL` s, reszta przy zwykłym skanowaniu; publikowane
tylko przy zmianie.

### Tematy

`<base>` = `grenton/CLU<serial>`.

```
<base>/status                                  online/offline (retained, LWT)
<base>/<obj>/state                             retained, przy zmianie
<base>/<obj>/set                               polecenie
<base>/<obj>/position | position/set           rolety
<base>/<obj>/event                             {"event_type":"click"} (nie retained)
<base>/var/<feature>/state | set               cecha użytkownika CLU

<base>/system/clu/firmware                             wersja firmware (git describe)

<base>/system/clu/boot_time | state | reset_reason     ISO time | starting/ok/emergency | text
<base>/system/clu/last_crash                           text: przyczyna, zadanie i PC awarii przed tym startem
<base>/system/clu/event                                {"event_type":"time_change"}
<base>/system/clu/restart/set                          PRESS -> reboot
<base>/system/memory/heap_free | heap_min | psram_free | lua     KiB
<base>/system/cpu/load_0 | load_1                      % czasu poza zadaniem idle rdzenia 0 | 1 (średnia z okna >= 10 s)
<base>/system/network/rssi | ip                        dBm | text
<base>/system/tfbus/online | total | missed_polls      counters
<base>/system/tfbus/load | busy                        % ostatnich 10 s: bajty na linii | magistrala zajęta (wysyłanie + czekanie na odpowiedź)
<base>/system/tfbus/modules/<module>                   ON/OFF
<base>/system/log                                      linie logu (CLU_MQTT_LOG, nie retained)
```

### Surowe API obiektów

Tylko z `CLU_MQTT_OBJECT_API=y`. Dowolna cecha / metoda dowolnego obiektu z OM.LUA (w tym lokalnej
CLU); ładunki to wartości JSON, odpowiedzi nie są retained.

| Publikuj | Odpowiedź na | Przykład odpowiedzi |
|---|---|---|
| `<base>/<OBJ>/feature/<idx>/get` (dowolny ładunek) | `<base>/<OBJ>/feature/<idx>` | `{"ok":true,"value":0}` |
| `<base>/<OBJ>/feature/<idx>/set` `2500` / `"txt"` / `true` / zwykły tekst | `<base>/<OBJ>/feature/<idx>` | odczytana wartość |
| `<base>/<OBJ>/execute/<idx>` `[args…]` / pojedyncza wartość / pusto | `<base>/<OBJ>/execute/<idx>/result` | `{"ok":true,"value":…}` / `{"ok":false,"error":"…"}` |

Proxy zdalnych CLU (klasa 1) są odrzucane (ich `execute(0, s)` uruchamia Lua na drugiej CLU).

### Nadpisania w USER.LUA

Przed lub po OM.LUA, także z OnInit:

```lua
MQTT.expose(DOU1529, "light")                        -- replace the default mapping
MQTT.expose("TIM0001", { kind = "sensor", feature = 3, unit = "ms", name = "Countdown" })
MQTT.expose(TIM0001, { kind = "button", execute = 0, name = "Start timer" })
MQTT.hide(DOU7295)
MQTT.hide("system")                                  -- no firmware entities
MQTT.publish("custom/topic", "payload", true)        -- retained; MQTT.connected(), MQTT.root
```

- Rodzaje: `switch`, `light` (DIMM / LED_CHANNEL: jasność, LED_CCT: jasność + temperatura, LEDRGB: RGBW, inne: ON/OFF), `binary_sensor`, `sensor`, `number`, `text` (`max` = długość), `climate` (Thermostat v2), `select` (`map = {[wartość] = "opcja"}`; `number` / `text` / `select` także `read = function(o)` /
  `write = function(o, v)` zamiast cechy), `cover`, `event`, `button`, `module`.
- Opcje: `name` (zastępuje etykietę obiektu), `name_suffix` (dopisywany do etykiety), `subdevice = true`
  (obiekt modułu jako osobne urządzenie HA pod modułem, nazwane etykietą; encja ma wtedy nazwę
  `name_suffix` albo nazwę urządzenia), `feature`,
  `unit`, `device_class`, `state_class`, `icon`, `entity_category`, `events`; czujniki także
  `text = true` (stan tekstowy), `map = {[v] = "label"}` (enum), `fn = function(v) … end`
  (przekształcenie wartości, też `binary_sensor`); `number`: `min` / `max` / `step` / `mode`
  (domyślnie cały zakres int32, krok 0.001, `box`); przyciski `execute = idx` (+ `args = {…}`) (lub
  `press = function(o) … end`).
- Cechy użytkownika CLU wybiera się po nazwie: `MQTT.expose("temperatura", { kind = "sensor" })`,
  `MQTT.hide("temperatura")`.

## Testy

Testy działają na hoście (Linux), bez ESP-IDF i bez sprzętu. Kompilują właściwe źródła firmware z
zaślepkami FreeRTOS/ESP (`test/host/stubs`), z ASan i UBSan.

Wymagania: `gcc`/`clang`, `make`, interpreter `lua5.3` (i `lua5.5` dla testów 5.5); dla
`test_crypto` mbedtls 3.6 z API PSA (Arch: pakiet `mbedtls3`; gdzie indziej ustaw `MBEDTLS3_INC` /
`MBEDTLS3_LIB`) — bez niego test jest pomijany.

```bash
make -C test/host test                            # wszystko poniżej
make -C test/host test-lua OM="/path/to/OM.LUA"   # dodatkowo wczytaj prawdziwy OM.LUA przez prelude
make -C test/host LUA=5.5 clean test              # to samo na Lua 5.5
make -C test/host luals                           # LuaLS, zob. docs/LUALS.md
make -C test/host LUA_FLOAT=0 clean test           # kontrolnie z liczbami Lua typu double
make -C test/host LUA32=1 clean test               # tryb Lua 32-bit: int32 + float
make -C test/host LUA=5.5 LUA32=1 clean test      # tryb 32-bit także na Lua 5.5
make -C test/host coverage                        # pokrycie C (gcov) i Lua; FAIL_UNDER=<%> = próg
make -C test/host fuzz                            # libFuzzer (clang) na parserach danych z sieci / magistrali; FUZZ_TIME=<s> na harness
```

| Test | Co sprawdza |
|---|---|
| `test_proto` | ramkowanie TF-Bus, wyprowadzanie kluczy, TFTP, nagłówek żądania HTTP |
| `test_proto_props` | kodeki `clu_proto` na generowanych danych (stałe ziarno): kodowanie → dekodowanie daje wejście, strumienie TF-Bus / RS485 dzielone w losowych miejscach i z szumem dają te same ramki, ścieżki TFTP zawsze w `/fs/<dysk>/` |
| `fuzz/` (`make fuzz`) | harnessy libFuzzer: nagłówek HTTP, strumień i payloady TF-Bus, MySensors (linie, MyMessage, RS485), żądania / ścieżki / netascii TFTP, PKCS#7, serwer UDP (`fuzz_udp`: pętla odbioru i `dispatch()` na odszyfrowanym tekście, odpowiedzi zdalnych CLU; reguły bezpieczeństwa jako niezmienniki: odpowiedź tylko na ramkę żądania, poza oknem konfiguracji bez zmiany klucza / IP / TFTP i bez kluczy temp / PIN, klucz broadcast bez resetu i skryptów); ziarna w `fuzz/seeds`, crash w `out/fuzz/crash-*` |
| `test_crypto` | AES i klucze vs. wektory z opengr8on-node |
| `test_drivers` | sekwencje sterowników bajt po bajcie vs. przechwyt prawdziwej CLU |
| `test_master` | master magistrali na symulowanej magistrali (adresowanie, discovery, odpytywanie) |
| `test_prelude.lua` | model obiektów Lua, obiekty wirtualne, OM.LUA z `fixtures/` |
| `test/web/test_nvs.mjs` | obraz ustawień z flashera (`web/nvs.js`) bajt po bajcie jak `tools/mknvs.py` (`node test/web/test_nvs.mjs`) |
| `test/web/test_ota.mjs` | aktualizacja przez sieć we flasherze (`web/ota.js`): wycinanie obrazu aplikacji z pełnego obrazu, adres CLU, Basic auth |
| `test_mqtt.lua` | mapowanie encji HA, tematy, surowe API |
| `test_udp` | serwer UDP (`main/udp_server.c`): discovery, klucze, `req:`, TFTP/diagnostyka, reset, wywołania zdalnych CLU, okno konfiguracji i przycisk |
| `test_uart` | transport RS485 (`tfbus_uart.c`) na symulowanym sterowniku UART: echo, odpowiedzi dzielone, timeouty, lokalne moduły |
| `test_localio` | emulacja IO_MODULE_DIN_8 (`localio.c`): DISCOVER, adresowanie, odpytywanie, ACTIVATE/DEACTIVATE, debouncing, awarie ekspandera, RESET |
| `test_localio_sensors` | wejścia analogowe / czujniki 1-Wire jako moduły (`localio_sensors.c`): DISCOVER, status, lista czujników przy przeszukaniach, błędy odczytu, CRC8, dekodowanie DS18B20 / DS18S20 |
| `test_localio_f8` / `test_localio_a8v3` | IO płytki (`clu_localio.c`) na symulowanym PCF8575: mapowanie pinów F8 / A8v3, numer seryjny w NVS |
| `test_sys` | `main/`: statyczne IP i DNS, strefa czasu, SNTP i odtwarzanie czasu z RTC, tożsamość i klucze (NVS), CONFIG.JSON / config.txt, pakiet diagnostyczny, `sys_info` |
| `test_tftp` | serwer TFTP: pobieranie / wysyłanie (octet, netascii), utrata pakietów, obce hosty, limity, błędy |
| `test_telnet` | konsola logów: historia, filtr `CLU_TELNET_ALLOW`, komendy telnet (IAC, Ctrl-C), wolni klienci |
| `test_mqttc` | połączenie MQTT (`clu_mqtt.c`): konfiguracja klienta i TLS, subskrypcje, wiadomości przychodzące, API Lua |
| `test_mysensors` / `test_mysensors.lua` | MySensors, zob. [MYSENSORS.md](docs/MYSENSORS.md#kod-i-testy) |
| `test_lua` | środowisko Lua (`clu_lua.c`): wywołania `req:`, limit czasu, zdarzenia, przeładowanie, tryb awaryjny, `BAD_M.LUA` |
| `test_rtc` | RTC PCF85063 i DS3231: kodowanie BCD ↔ epoch (lata przestępne, zakres 2000–2099, flagi OS / OSF, tryb 12h), sterownik I2C na symulowanych układach, wspólna magistrala I2C |
| `test_main` | kolejność startu, konfiguracja modułów, zdarzenia WiFi, mapowanie cech CLU (NTP, strefa, DNS, UseCloud); `test_main_nobus` / `test_main_mysensors`: bez magistrali / z MySensors |

`make coverage` zapisuje też `test/host/out/coverage/summary.md` (tabela Markdown) i `coverage.json`;
wymaga tylko `gcc`/`gcov`, `python3` i `luac$(LUA)`.

## Bezpieczeństwo

### Wzmocnienia

- **Lua uruchamia tylko tekst:** `load`/`loadfile`/`dofile`/`require` i skrypty startowe odrzucają
  prekompilowany bytecode (niezweryfikowany bytecode = dowolny dostęp do pamięci). `string.dump` i
  `package.loadlib` są usunięte, z `debug` zostaje tylko `traceback`.
- **Stos i sterta:** limit rekursji C w Lua 120 (`components/lua/CMakeLists.txt`) przy stosie
  zadania Lua 48 KB; stack protector, watchpoint końca stosu i lekkie zatruwanie sterty
  (`sdkconfig.defaults`). Limit sterty Lua (`CLU_LUA_MEM_LIMIT_KB`, domyślnie 4 MB).
- **Limit czasu `req:`** 2,5 s — zapętlone skrypty nie zawieszają środowiska. Limit liczy tylko
  instrukcje Lua; długie wywołania C (np. `string.find` z backtrackingiem) nie są przerywane.
- **Brak wyroczni paddingu CBC:** pakiety, które dają się odszyfrować, ale nie są poleceniem
  `req…`, nie dostają odpowiedzi.
- **Okno konfiguracji po starcie** (`CLU_SETUP_WINDOW_S`, domyślnie `0` = wyłączone, np. 60 s włącza): tylko przez
  tyle sekund od pełnego uruchomienia CLU po starcie układu (zasilanie, przycisk reset, restart;
  odliczanie rusza, gdy WiFi po raz pierwszy dostanie IP) albo od
  wciśnięcia przycisku konfiguracji (`CLU_SETUP_BUTTON_GPIO`, domyślnie BOOT/GPIO0, przytrzymanie ≥100 ms
  w trakcie pracy — przytrzymany podczas resetu włącza tryb wgrywania), a w trybie awaryjnym
  (MAIN.LUA zawiódł: błąd skryptu albo dwa starty z rzędu zakończone wyjątkiem / watchdogiem w zadaniu
  Lua w ciągu 2 min — MAIN.LUA zostaje jako BAD_M.LUA, działa EMERGNCY.LUA) bez limitu czasu, aż CLU z niego wyjdzie — CLU odpowiada na
  discovery (`req_discovery_clu`), przyjmuje `req_set_key`, `req_set_clu_ip`, `req_start_ftp` i
  `req_diagnostic_refresh` oraz w ogóle próbuje klucza PIN/tymczasowego. Później discovery i
  broadcastowy `req_set_clu_ip` są ignorowane bez odpowiedzi, pozostałe dostają `resp:ERROR`,
  a pakiety pod kluczem PIN nie są odszyfrowywane. Zwykła praca pod kluczem projektu (`req:`,
  `req_reset`, `req_refresh_modules`, `req_tftp_stop`) działa bez zmian. Sesja TFTP otwarta w
  oknie trwa do `req_tftp_stop` lub limitu bezczynności. Discovery odebrane w oknie utrzymuje je
  otwarte (bez limitu czasu) aż do najbliższego `req_reset` (miękkiego lub twardego) albo restartu
  układu. Miękki reset (`req_reset` przy
  `CLU_SOFT_RESET`) **nie** otwiera okna ponownie — pakiet da się odtworzyć (stały IV). **Wpływ na
  OM:** przed wyszukiwaniem CLU, ustawieniem klucza projektu lub wgrywaniem projektu wciśnij
  przycisk BOOT (lub zresetuj płytkę) i zrób to w ciągu tego czasu. Otwarcie i zamknięcie okna jest logowane.
- **TFTP:** obsługuje tylko hosta, który wysłał `req_start_ftp`, wyłącza się po 5 min
  bezczynności, wysyłane pliki do 2 MB.
- **PIN-y:** nowe losowe PIN-y z alfabetu A–Z0–9 (~41 bitów).
- **Telnet bez uwierzytelniania:** ogranicz przez `CLU_TELNET_ALLOW` (IP lub CIDR; błędna wartość
  odrzuca wszystkich) albo wyłącz `CLU_TELNET`. Linia z PIN-em jest logowana przed instalacją
  hooka, a przy każdym discovery PIN trafia na `stderr` z pominięciem `ESP_LOG`, więc zostaje
  tylko na UART; hasło WiFi nie jest logowane. Skrypty Lua nadal mogą wypisać
  cokolwiek przez `print`.
- **MQTT nigdy nie wykonuje Lua:** każdy temat odpowiada stałemu wywołaniu obiektu, a JSON surowego
  API jest dekodowany, nigdy nie przechodzi przez `load`. Mimo to przy włączonym
  `CLU_MQTT_OBJECT_API` każdy, kto może publikować pod `<base>/`, steruje każdym obiektem —
  **ogranicz to przez ACL brokera** i używaj osobnego użytkownika dla CLU.
- **OTA tylko z hasłem:** bez hasła (`cfg/ota_pass` / `CLU_OTA_PASSWORD`) serwer HTTP nie startuje.
  Hasło jest porównywane w stałym czasie, a każda błędna próba kosztuje ~2 s (jedno żądanie naraz).
  To zwykły HTTP z Basic auth — **hasło idzie przez sieć jawnym tekstem**, więc aktualizuj z
  zaufanej sieci lokalnej i nie używaj tego hasła nigdzie indziej. Firmware nie jest podpisany:
  kto zna hasło, może wgrać dowolny obraz z tą samą nazwą projektu.
  CORS (`CLU_OTA_CORS_ORIGIN`) wpuszcza tylko jedną stronę i nie zastępuje hasła; puste = wyłączone.
- **Brak połączeń z chmurą Grentona** (zastępczy `CLOUD-PUBLIC.CRT`).

### Ograniczenia wynikające z protokołu Grentona

Nie do naprawienia bez utraty zgodności z OM:

- klucz projektu używa stałego IV, więc przechwycone polecenia można odtworzyć (replay);
- `req_set_clu_ip` wymaga tylko publicznego klucza rozgłoszeniowego i numeru seryjnego (z
  discovery) — ograniczone do okna konfiguracji po starcie (`CLU_SETUP_WINDOW_S`);
- clientRegister może skierować raporty na dowolny adres.

**Trzymaj CLU w zaufanym, odseparowanym segmencie sieci.**

### Dostęp fizyczny

Urządzenie jest otwarte: właściciel może je swobodnie przeprogramować i zmieniać kod. Flash nie
jest szyfrowany, więc klucze, PIN, hasło WiFi i hasło MQTT można odczytać przez USB (esptool).
Chroń fizyczny dostęp do płytki tak samo jak do szafy rozdzielczej.

## Licencje

Kod źródłowy projektu jest objęty licencją [AGPLv3](LICENSE.txt), z wyjątkiem komponentów
zewnętrznych wymienionych niżej.

Lua (`components/lua`) jest objęta licencją MIT (`components/lua/LICENSE`). Komponenty pobierane
przez component manager (`espressif/mqtt`, `espressif/w5500`, `espressif/lan87xx`, `espressif/onewire_bus`) i ESP-IDF mają własne licencje.

Opisy protokołów, na których opiera się firmware, pochodzą z
[opengr8on-node](https://github.com/psobiech/opengr8on-node) (dokumentacja: CC BY-SA 4.0).

### Object Manager

Repozytorium nie zawiera ani nie rozpowszechnia Object Managera, firmware CLU ani innych plików
firmy Grenton. Object Manager jest objęty
[licencją użytkownika końcowego Grentona](https://grenton.pl/om_eula_v1/), która wiąże licencję OM
z zakupionymi urządzeniami Grenton. Użycie OM z CLU działającą na tym firmware może wykraczać poza zakres tej licencji — oceń to samodzielnie przed użyciem. Projekt ten nie reklamuje ani nie zachęca do
używania OM z tym oprogramowaniem.

## Zastrzeżenie prawne

Projekt nie jest popierany przez, bezpośrednio powiązany z, utrzymywany, autoryzowany ani
sponsorowany przez Grenton Sp. z o.o.

Użycie jakichkolwiek nazw handlowych lub znaków towarowych służy wyłącznie celom identyfikacyjnym i
referencyjnym i nie implikuje żadnego związku z właścicielem znaku towarowego ani jego marką
produktową.

Wszelkie nazwy produktów, logotypy, marki i inne znaki towarowe lub obrazy wymienione na tej stronie
stanowią własność ich odpowiednich właścicieli.

Korzystanie z tego oprogramowania — w tym podłączanie urządzenia z tym firmware do magistrali
TF-Bus i modułów Grenton — może naruszać warunki gwarancji urządzeń Grenton. Użytkownik ponosi
wyłączną odpowiedzialność za ocenę zgodności z warunkami gwarancji producenta przed użyciem tego
oprogramowania z urządzeniami objętymi gwarancją.

Firmware steruje fizycznymi urządzeniami (przekaźniki, rolety, oświetlenie). Błędy w
oprogramowaniu, sprzęcie lub konfiguracji mogą spowodować nieoczekiwane załączenie lub wyłączenie
obwodów. Nie używaj go do sterowania obwodami, od których zależy bezpieczeństwo ludzi lub mienia.
Instalację elektryczną powinna wykonywać osoba z odpowiednimi uprawnieniami.

Oprogramowanie jest dostarczane w stanie „takim, jaki jest” (as-is), bez jakichkolwiek gwarancji,
wyraźnych ani dorozumianych, w tym między innymi bez gwarancji przydatności handlowej, przydatności
do określonego celu ani nienaruszania praw osób trzecich. O ile wyraźnie nie zaznaczono inaczej,
osoba, która powiązała utwór z niniejszą adnotacją, nie udziela żadnych gwarancji dotyczących tego
utworu i zrzeka się odpowiedzialności za wszelkie sposoby jego użycia, w najszerszym zakresie
dopuszczalnym przez obowiązujące prawo.

---

### Licenses

Project source code is licensed under [AGPLv3](LICENSE.txt), except for the third-party components
listed below.

Lua (`components/lua`) is MIT-licensed (`components/lua/LICENSE`). Components fetched by the
component manager (`espressif/mqtt`, `espressif/w5500`, `espressif/lan87xx`, `espressif/onewire_bus`) and ESP-IDF carry their own licenses.

Protocol descriptions the firmware is based on come from
[opengr8on-node](https://github.com/psobiech/opengr8on-node) (documentation: CC BY-SA 4.0).

#### Object Manager

This repository does not contain or distribute Object Manager, CLU firmware or any other Grenton
files. Object Manager is covered by
[Grenton's end-user license agreement](https://grenton.pl/om_eula_v1/), which ties the OM license
to purchased Grenton devices. Using OM with a CLU running this firmware may fall outside the scope
of that license — evaluate this yourself before use. Tested OM version: 1.13.x. This project does
not advertise or encourage using OM with this software.

### Disclaimer

This project is not endorsed by, directly affiliated with, maintained, authorized, or sponsored by
Grenton Sp. z o.o.

The use of any trade name or trademark is for identification and reference purposes only and does
not imply any association with the trademark holder or their product brand.

Any product names, logos, brands, and other trademarks or images featured or referred to within this
page are the property of their respective trademark holders.

Use of this software — including connecting a device running this firmware to the TF-Bus and to
Grenton modules — may void the warranty of your Grenton devices. It is solely your responsibility to
evaluate whether using this software with warranted hardware complies with the manufacturer's
warranty terms.

This firmware controls physical equipment (relays, roller shutters, lighting). Bugs in the software,
hardware or configuration may switch circuits on or off unexpectedly. Do not use it to control
circuits on which the safety of people or property depends. Electrical installation work should be
done by a qualified person.

This software is provided "as-is", without warranty of any kind, express or implied, including but
not limited to the warranties of merchantability, fitness for a particular purpose, and
non-infringement. Unless expressly stated otherwise, the person who associated a work with this deed
makes no warranties about the work, and disclaims liability for all uses of the work, to the fullest
extent permitted by applicable law.
