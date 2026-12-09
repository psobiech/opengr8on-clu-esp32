# GATE ALARM: Satel

Obiekty Satel łączą urządzenie z centralą alarmową Satel INTEGRA przez moduł ETHM-1 / ETHM-1 Plus
(protokół integracji po TCP, opcjonalnie szyfrowany). Pozwalają czytać stan stref, wejść i wyjść
oraz uzbrajać i rozbrajać strefy i przełączać wyjścia.

Przy `Device type` (`CLU_DEVICE`) = `GATE ALARM` Object Manager widzi urządzenie jako
**Grenton GATE ALARM**: hwType 0x12, hwVer 2, fwType 2, firmware `1.4.2-2346`, fwApiVer 0x578.
OM wybiera wtedy interfejs `clu_GATE_ALARM_ft00000002_fv00000578_ht00000012_hv00000002.xml` i
oferuje obiekty Satel. GATE ALARM zachowuje się poza tym jak [GATE HTTP](GATE_HTTP.md): nie ma
magistrali, cechy obiektu GATE mają te same indeksy, MAIN.LUA działa tak samo. Obiektów HTTP
OM na GATE ALARM nie oferuje.

Obiekty Jablotron interfejsu GATE ALARM nie są obsługiwane.

Gotowy obraz: preset `gate-alarm` (dowolna płytka ESP32-S3, 16 MB flash / 8 MB PSRAM, WiFi; płytka
`Custom` w menuconfig, bez RTC: czas z SNTP), w wydaniach
`opengr8on-custom-esp32s3-gate-alarm-N16R8-<wersja>.bin` / `…-ota.bin` / `.zip`.

## Konfiguracja (menuconfig)

`OpenGr8on ESP32 CLU` → `Device type` = `GATE ALARM`. Podmenu `GATE ALARM objects (Satel)`:

| Opcja | Domyślnie | Opis |
|---|---|---|
| `CLU_SATEL` | y przy GATE ALARM | obiekty Satel, SatelZone, SatelInput i SatelOutput |

`CLU_SATEL` można włączyć przy każdym typie urządzenia, np. na CLU_ZWAVE_2 z własnym plikiem
interfejsu, który wymienia obiekty Satel, albo z obiektami zadeklarowanymi ręcznie w skrypcie:

```lua
SAT1 = GATE:new(103, "SAT1")
SAT2 = GATE:new(100, "SAT2")
```

## Obiekty

W terminologii Satel obiekt SatelZone to **strefa** (partycja), a SatelInput to **wejście**
(czujka, w protokole „zone”).

| Klasa | Obiekt | Cechy | Metody | Zdarzenia |
|---|---|---|---|---|
| 103 | Satel (jeden na urządzenie) | 0 State, 1 LastError, 2 IP, 3 Port (7094), 4 AdminPassword (1111), 5 UpdateTime (1000 ms), 6 EncryptionEnabled (0), 7 EncryptionKey („satel”) | ustawianie cech 2–7 | 0 OnConnected, 1 OnDisconnected, 2 OnError |
| 100 | SatelZone | 0 Value, 1 Nr (1–32), 2 UserPassword („_”) | 0 ArmZone, 1 DisarmZone | 0 OnChange, 1 OnArm, 2 OnDisarm |
| 101 | SatelInput | 0 Value, 1 Nr (1–256) | — | 0 OnChange, 1 OnSwitchOn, 2 OnSwitchOff |
| 102 | SatelOutput | 0 Value, 1 Nr (1–256), 2 UserPassword („_”) | 0 SwitchOn, 1 SwitchOff | 0 OnChange, 1 OnSwitchOn, 2 OnSwitchOff |

- **Satel:**
  - Drugi obiekt Satel kończy się błędem Lua `Satel: already exists`.
  - Ustawienia trafiają do połączenia przy następnym `SYSTEM.Loop`, czyli po OnInit. Zmiana IP,
    portu albo szyfrowania łączy od nowa.
  - Błędny adres IP jest pomijany.
- **State:**
  - 1 od pierwszej poprawnej odpowiedzi centrali, 0 po zerwaniu połączenia.
  - OnConnected i OnDisconnected odpowiadają tym zmianom.
- **LastError:**
  - Kod wyniku polecenia zwrócony przez centralę, np. 1 = nieznany kod użytkownika.
  - Przy niezerowym wyniku wywoływane jest OnError.
  - Każda następna odpowiedź centrali zeruje LastError.
- **Value** obiektów SatelZone, SatelInput i SatelOutput:
  - 1 albo 0: strefa uzbrojona, wejście naruszone, wyjście załączone.
  - -1, gdy połączenia z centralą nie ma.
- **Hasła:**
  - Hasło to do 16 cyfr, uzupełnianych do 16 znakiem `f`, tak jak kod w protokole Satel.
  - Dłuższe hasło kończy się błędem Lua `Satel: password too long`.
  - Błędne AdminPassword kończy się błędem `Satel: invalid admin code`.
  - UserPassword `_` albo inne niebędące cyframi oznacza hasło administratora; odczyt zwraca
    wtedy `default`.
- **Nr** jest zapamiętywany w jednym bajcie: 257 daje 1, a 0 daje 256.
- **ArmZone** uzbraja w trybie 0 z wymuszeniem, czyli mimo naruszonych wejść.
  - Strefa o numerze powyżej 32 nie jest wysyłana, w logu jest wpis.

## Zdarzenia zmian

Po każdej odpowiedzi centrali obiekt, którego bit się zmienił, dostaje najpierw OnChange, potem
OnArm / OnSwitchOn (bit 1) albo OnDisarm / OnSwitchOff (bit 0).

Stan początkowy to same zera, więc po starcie zdarzenia dostają tylko wejścia, strefy i wyjścia
już ustawione. Po ponownym połączeniu stan nie jest zerowany: zdarzenia dostają tylko faktyczne
zmiany.

## Połączenie

Firmware łączy się z modułem ETHM, gdy obiekt Satel ma ustawione IP i port.

1. Co `UpdateTime` odpytuje kolejno:
   - naruszenia wejść (`00`, 256 wejść),
   - uzbrojone strefy (`0A`, 32 strefy),
   - stan wyjść (`17`, 256 wyjść).
2. Polecenia ze skryptów idą, gdy żadna odpowiedź nie jest oczekiwana. Dla jednego obiektu liczy
   się tylko ostatnie polecenie.
3. Wynik 0 polecenia od razu odświeża stan.
4. Brak odpowiedzi przez 4 s albo uszkodzona ramka zamyka połączenie. Ponowna próba następuje po
   2 s.

Przy `EncryptionEnabled` = 1 połączenie jest szyfrowane (ETHM-1 Plus): AES-192 z kluczem
z pierwszych 12 znaków `EncryptionKey`, uzupełnionych spacjami. Klucz musi być taki sam jak
„klucz integracji” w module.

Przeładowanie skryptów (wgranie projektu, miękki reset) zamyka połączenie i zapomina stan; nowy
projekt łączy się od nowa.

## Bezpieczeństwo

Bez szyfrowania (EncryptionEnabled = 0) hasła użytkowników i administratora idą siecią jawnym
tekstem przy każdym poleceniu. Hasła i klucz integracji są też zapisane jawnie w OM.LUA na
urządzeniu. Używaj szyfrowania i osobnego użytkownika centrali z uprawnieniami tylko do
potrzebnych stref i wyjść.

## Testy

`make -C test/host test`:
- `test_proto`: ramki, suma kontrolna, kody.
- `test_crypto`: szyfrowanie ETHM-1 Plus na wektorach.
- `test_satel.lua`: obiekty, zdarzenia, polecenia.
- `test_satelc`: połączenie (zadanie C) z udawanym ETHM-1: kolejność odpytywania, UpdateTime, polecenia
  i ich kody, wyniki, zerwanie połączenia i ponowne łączenie, zmiana ustawień, stop, szyfrowanie.
- `test_main_alarm`: tożsamość GATE ALARM i start.

Połączenie z prawdziwą centralą nie jest testowane automatycznie.
