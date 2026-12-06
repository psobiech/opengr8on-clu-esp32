# LuaLS (lua-language-server)

Definicje dla [lua-language-server](https://luals.github.io/) (rozszerzenie VS Code `sumneko.lua`,
także Neovim, IntelliJ EmmyLua2 i inne edytory z LSP): podpowiedzi, opisy i sprawdzanie typów w
skryptach CLU oraz statyczne sprawdzanie Lua samego firmware.

## Skrypty CLU (OM.LUA, USER.LUA)

[`luals/library/opengr8on-clu.lua`](../luals/library/opengr8on-clu.lua) (`---@meta`) opisuje to,
co firmware daje skryptom poza standardowym Lua 5.3:

- model obiektów: `OBJECT:new` / `get` / `set` / `execute` / `add_event`, `GATE`, `SYSTEM.Init` /
  `Loop` / `Wait`, `checkAlive`;
- log: `logDebug`, `logInfo`, `log`, `logWarning`, `logError`, `print`;
- `MQTT.*` (`expose` z opcjami encji, `hide`, `publish`, `connected`, `root`), zob.
  [MQTT / Home Assistant](../README.md#mqtt--home-assistant);
- `MySensors.*` ze stałymi `C` / `S` / `V` / `I`, zob. [MYSENSORS.md](MYSENSORS.md).

Obiektów projektu (`DOU1234`, `CLU221010155`, …) i ich cech / metod tu nie ma: zależą od projektu.
Generuje je [opengr8on-vscode](https://github.com/psobiech/opengr8on-vscode) (`.opengr8on/luals`).

W katalogu projektu skryptów `.luarc.json`:

```json
{
  "runtime.version": "Lua 5.3",
  "workspace.library": ["/ścieżka/do/opengr8on-clu-esp32/luals/library"]
}
```

Przy opengr8on-vscode dopisz ścieżkę do `workspace.library` obok `.opengr8on/luals`. Plik można też
skopiować do projektu; wersja powinna odpowiadać firmware na CLU.

## Lua firmware

[`.luarc.json`](../.luarc.json) w katalogu głównym repozytorium ustawia Lua 5.3 i ładuje
[`luals/firmware/firmware.lua`](../luals/firmware/firmware.lua): `__clu` (strona C), `__req_from`,
`setVar` / `getVar` z OM.LUA oraz lokalne części MQTT (`components/clu_mqtt/lua`), które są
sklejane w jeden fragment, więc każda część używa lokalnych z poprzednich. Nowa lokalna
współdzielona między częściami MQTT trafia tam, inaczej sprawdzenie zgłosi `undefined-global`.
`luals/library` nie jest tu ładowane: te same nazwy definiuje `prelude.lua`.

Wyłączone dla całego repozytorium: `lowercase-global` (firmware celowo tworzy globalne `__objects`,
`log`, …) i `need-check-nil` (fałszywe alarmy przy warunkach sprawdzanych gdzie indziej).

## Sprawdzanie

```bash
make -C test/host luals    # lua-language-server w PATH (albo LUALS=/ścieżka/bin/lua-language-server)
```

Dwa przebiegi; każde ostrzeżenie kończy się błędem:

1. całe repozytorium z `.luarc.json` (Lua komponentów, testy hosta, emulatora);
2. [`test/luals/user.lua`](../test/luals/user.lua): przykładowy USER.LUA używający całego API,
   sprawdzany tylko z `luals/library` — błąd w definicjach wychodzi tutaj.

CI (`firmware.yml`, zadanie `luals`) uruchamia to samo z przypiętą wersją lua-language-server.
Po zmianie API skryptów (prelude, `MQTT.*`, `MySensors.*`) zaktualizuj `luals/library` i
`test/luals/user.lua`.
