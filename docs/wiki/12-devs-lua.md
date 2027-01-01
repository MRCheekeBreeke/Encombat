# 12 — Lua API: оружие, модули и уровни

Движок содержит один Lua-стейт (`Script`, `src/core/script.cpp`, Lua 5.4 вкомпилирована
как onelua). Lua используется в двух местах:

1. **Каталог** — `data/scripts/*.lua`, загружаются при `Script::init(dataDir)` в
   `Game::init` в **неопределённом порядке** (`std::filesystem::directory_iterator`), все
   `.lua` из каталога `data/scripts/`. Сейчас там `attachments.lua`, `init.lua`,
   `weapons.lua`.
2. **Скрипты карт** — Lua-чанки внутри `.elvl` v6 (`LevelScript`): исполняются в
   `beginPlay` после загрузки мира (базовый слой → оверлеи), могут управлять звуком,
   подписями, игроком и уходом с карты.
3. **Консоль** — `lua <код>` выполняет чанк (`evalToResult`: если код не компилируется
   как чанк, он оборачивается в `return …`; результат печатается, `nil` → «ok»).
   `script <path.lua>` грузит файл.

## Глобальные функции (мост)

Устанавливаются в `Script::init()` до загрузки `data/scripts/*.lua`:

| Глобал | Сигнатура | Что делает |
|---|---|---|
| `print(...)` | любые значения | склеивает через пробел и пишет в лог категорией `script`, тегом `[lua]` |
| `register_command(name, fn, help)` | `fn(args...)` → строка | регистрирует консольную команду в реальной консоли игры (аргументы передаются строками; возвращаемое значение печатается в консоли). **Использует общий `enc::g_console`**; регистрация работает только после `Game::init` (порядок: `g_console = &console_` → `script_.init()`). Ошибка Lua в обработчике → текст ошибки в консоль |
| `hook(name, fn \| source)` | `fn(...)`, либо строка с Lua-кодом | добавляет обработчик хука в **стек** (несколько обработчиков на одно имя допустимы — базовый слой и оверлей не перетирают друг друга). Строковый вариант компилируется в чанк (`luaL_loadstring`) |
| `define_weapon(name, spec)` | `spec` — строка `ключ=значение;…` | складывает определение в `Script::weaponDefs[name]`; `WeaponLibrary::init` парсит их после загрузки скриптов |
| `define_attach(name, spec)` | то же | `Script::attachDefs[name]` |

### Хуки движка

| Хук | Когда вызывается | Аргументы |
|---|---|---|
| `on_map_load` | конец `beginPlay` (после выдачи набора, до первого тика) | `name` (строка) |
| `on_level_start` | в `beginPlay`, только если карта скриптовая (`mapScripted_`), после `runMapScripts` | `name` |
| `on_level_tick` | каждый тик: и в скриптовой карте (`levelFreePlayer_`), и в обычной (в конце игровой ветки) | `dt` (число, секунды) |
| `on_level_end` | в `endMapSession` **до** снятия хуков карты и **до** `clearLevelDsp()` | нет |

`init.lua` регистрирует пустой `on_map_load` — это гарантирует, что хук существует
(`hooks` в консоли показывает `on_map_load`). Обработчики, добавленные обычным картам,
живут до `dropHooksFrom(hookMark_)` в `endMapSession`; глобальные (загруженные из
`data/scripts`) — всю сессию.

## API уровня (29 глобальных функций)

Устанавливаются `installLevelApi()`; реализация — колбэки `Script::LevelApi`, которые Game
заполняет в `installScriptApi()` (`game.cpp:468`). Все функции доступны и в скриптах карт,
и из консольного `lua`.

### Звук

| Функция | Возвращает | Описание |
|---|---|---|
| `play_at(sound, gain=1, pitch=1, x, y, z, loop=false)` | — | 3D-голос в точке (позиционный, HRTF/панорама) |
| `play_at_vel(sound, gain=1, pitch=1, x, y, z, vx=0, vy=0, vz=0, loop=false)` | `id` (int) | 3D-голос с вектором скорости для Допплера; id нужен для `update_voice`/`stop_voice`/`dsp_set("voice:<id>", …)` |
| `update_voice(id, x, y, z, vx=0, vy=0, vz=0)` | — | двигает живой голос (орбита в `snd_test`, ракеты) |
| `stop_voice(id)` | — | останавливает голос |
| `sound_duration(sound)` | секунды (number) | длительность `.ews` (0, если нет) |
| `play_2d(sound, gain=1, pitch=1, loop=false)` | — | нелокализованный стерео/моно-звук |
| `dsp_set(target, preset_or_spec)` | `ok` (bool), `err` (string\|nil) | цепочка DSP: `master`, `global`, `sound:<имя>`, `voice:<id>`; значение — имя пресета или spec |
| `dsp_clear(target="all")` | `ok` (bool) | снять цепочку; `"all"` — всё, `"level"` — только правила `sound:*` и голосовые (`clearLevelDsp`) |
| `dsp_describe(target="master")` | строка (`"тип(парам) -> …"`) | активная цепочка, пусто — нет |
| `dsp_presets()` | строка | список 38 пресетов |
| `dsp_types()` | строка | список 23 типов |
| `dsp_preset_help(name)` | строка | из чего собран пресет |
| `dsp_reset()` | — | снять все цепочки (master/global/rules/voices); то же, что `dsp_reset` в консоли |

### Слушатель и игрок

| Функция | Возвращает | Описание |
|---|---|---|
| `listener()` | `x, y, z, yaw, pitch` | позиция глаз камеры и углы (радианы) |
| `player_pos()` | `x, y, z` | позиция **ног** игрока |
| `set_player_pos(x, y, z)` | — | жёстко переставить игрока (ноги) |
| `freeze_player(on)` | — | заморозить слушателя/игрока (в `snd_test` — `true`; включает `levelFreePlayer_`: тик игры не симулирует игрока, HUD/модель скрываются скриптом) |
| `set_night_vision(on)` | — | включить ПНВ (рендер-эффект) |
| `set_damage_flash(v)` | — | установить красную вспышку урона (0…1) |

### Подача и управление кадром

| Функция | Описание |
|---|---|
| `set_caption(text)` | большая подпись по центру (62·s на H·0.40, шрифт 0), рисуется **вместо HUD** в скриптовых картах |
| `set_caption_sub(text)` | малая строка под подписью (18·s, +80·s по вертикали) |
| `set_hud_visible(bool)` | скрывает/показывает HUD |
| `set_viewmodel_visible(bool)` | скрывает/показывает модель оружия от первого лица |
| `set_ambience(sound)` | сменить фоновую «постель» (путь к `.ews`; пусто — выключить) |
| `leave_level()` | запросить выход из карты → `leaveToMenu()` **после текущего тика** (`deferLeave_`) |
| `script_log(...)` | запись в лог категорией `level` (или `[lua]`) |
| `fsin(x)`, `fcos(x)`, `fsqrt(x)` | математика (дублёр `math.*` для скриптов без библиотек) |

### Что именно делает `installScriptApi` (связи)

- `playAt/playAtVel/updateVoice/stopVoice/play2D/soundDuration` → `audio_` (голоса микшера).
- `dsp*` → `audio_.setChain(target, …)` / `clearChain` / `clearLevelDsp` / `describeChain` /
  `presetList` / `typeList` / `presetHelp` / `resetDsp`. Особые target: `"reset"` в
  `dsp_set` = `resetDsp()`, `"all"` и `"level"` в `dsp_clear` = `resetDsp()` /
  `clearLevelDsp()`. **`dsp_set` из Lua не пишет config.ini** (персистентность висит только
  на cvar-обработчиках `snd_dsp_master`/`snd_dsp_global` и командах `dsp_master`/
  `dsp_global`/`dsp_preset`); правила и голосовые цепочки уровня и так снимаются при
  выгрузке карты (`clearLevelDsp`).
- `freezePlayer(true)` → `player_.frozen = true; levelFreePlayer_ = true;` (HUD и модель
  оружия скрипт прячет сам через `set_hud_visible(false)`/`set_viewmodel_visible(false)` —
  так делает `snd_test`). Стартовый набор не выдаётся, потому что `beginPlay` проверяет
  `levelFreePlayer_` **после** `runMapScripts`.
- `setNightVision` → `player_.nightVision = on` + `g_renderer->setNightVision(on)`.
- `setDamageFlash` → `g_renderer->setDamageFlash(v)` (не трогает `player_.damageFlash`).
- `setCaption/setCaptionSub` → `caption_/captionSub_` (рендер `renderScriptOverlay`).
- `setAmbience` → `ambSound_` (перезапуск постели в `updateAmbience`).
- `leaveLevel` → `deferLeave_ = true` (тик доигрывается, потом `leaveToMenu`).
- `log` → `LOGI_C("level", msg)`.
- `setPlayerPos` → `player_.pos` (ноги) + сброс скорости.
- `getListener` → `player_.camera().pos/yaw/pitch`; `getPlayerPos` → `player_.pos`.

## `define_weapon`: ключи спецификации

`define_weapon("Имя", "class=…;caliber=…;…")` — значения через `;`, пары `ключ=значение`.
Разбор — `WeaponLibrary::init` (`weapons.cpp:80+`).

| Ключ | Тип | По умолч. | Смысл |
|---|---|---|---|
| `class` | `pistol\|machine_pistol\|pdw\|assault_rifle\|shotgun\|sniper\|lmg\|launcher` | `assault_rifle` | класс |
| `caliber` | f32 мм | 5.56 | калибр (для формул баллистики/рикошетов) |
| `velocity` | f32 м/с | 850 | начальная скорость |
| `mass` | f32 г | 4 | масса пули/снаряда |
| `drag` | f32 | 0.0012 | коэффициент сопротивления |
| `penetration` | f32 | 1 | (резерв, читается в `AmmoType`) |
| `damage` | f32 | 35 | урон (для гранат — урон взрыва) |
| `mag` | int | 30 | магазин (до модулей) |
| `pellets` | int | 1 | дробин за выстрел |
| `rpm` | int | 700 | темп (одиночн. — 60/rpm) |
| `reload` | f32 с | 2.0 | время перезарядки |
| `spread`, `ads_spread`, `recoil` | f32 рад | 0.008/0.002/0.02 | разброс стоя/в прицеле, отдача |
| `auto` | 0/1 | 1 | автоматический огонь |
| `explosive` | 0/1 | 0 | (флаг; реальные взрывы — через `fire_mode`/класс launcher) |
| `radius` | f32 м | 0 | радиус взрыва (перекрывает шаблон) |
| `fire_mode` | `rocket\|grenade\|flash\|projectile` | — | способ запуска снаряда |
| `template` | имя оружия | — | чей `AmmonType` (скорость/масса/калибр/урон) использовать для снаряда |
| `sound` | путь `.ews` | `snd/rifle_556.ews` | звук выстрела (глушитель заменяет на `snd/suppressed.ews`) |
| `model`, `texture` | путь | `models/weapon_generic.emd`, `tex/metal.etx` | модель/текстура |
| `muzzle`, `optic`, `ext_mag`, `grip`, `underbarrel` | списки через `,` | пусто | разрешённые модули по слотам |
| `mounts` | `muzzle:x,y,z\|optic:…\|mag:…\|grip:…\|underbarrel:…` | — | точки крепления модулей в пространстве оружия (сгенерированы `tools/gunmodels.py`) |

`ammo` — имя типа патрона (`5.56x45`, `9x19`, `.45ACP`, `12ga`, `40mm`, …): им
индексируется резерв игрока (`reserve[ammoName]`).

## `define_attach`: ключи спецификации

| Ключ | Тип | По умолч. | Смысл |
|---|---|---|---|
| `category` | строка (`suppressor`, `flash_hider`, `compensator`, `red_dot`, `holo`, `prismatic`, `hybrid`, `thermal`, `ext_mag`, `grip`, `underbarrel`) | — | категория |
| `slot` | `Muzzle\|Optic\|Mag\|Grip\|Underbarrel` | — | слот (по нему же запрещается второй модуль) |
| `spread` | множитель | 1 | × разброс (и в прицеле) |
| `recoil` | множитель | 1 | × отдача |
| `ads_time` | множитель | 1 | × время вскидывания |
| `velocity` | множитель | 1 | × начальная скорость |
| `mag` | множитель | 1 | × ёмкость магазина |
| `zoom` | int | 1 | кратность оптики |
| `thermal`, `suppressed` | 0/1 | 0 | флаги |
| `underbarrel` | `shotgun\|grenade\|flamethrower` | пусто | тип подствольного модуля |
| `model`, `texture` | путь | — | визуал (на модели оружия) |

`WeaponLibrary::effective(w, stowedSlot)` перемножает множители всех надетых модулей на
базовые значения оружия: `spread` и `adsSpread` × `spread`, `recoil` × `recoil`,
`adsTimeMult` × `ads_time`, `velocityMult` × `velocity`, `magSize = int(magSize * mag)`
(последовательное целочисленное усечение!), `zoom = max`, `suppressed/thermal = ИЛИ`,
`underbarrel` — последний непустой. `stowedSlot` (снятый с «3» модуль) исключается.

## Скрипты карт: как устроен `snd_test`

`data/maps/snd_test.lua` → текст встраивается в `snd_test.elvl` при сборке ассетов
(`scripts=[('snd_test', snd_script)]`). В `beginPlay`:

```
runMapScripts():  для каждого скрипта слоя Script::runString(source)
                  (ошибка → LOGE_C("script", "lua error in <map>:<name>") ... продолжает)
если mapScripted_ (скрипт вызвал freeze_player(true) / set_hud_visible(false) и т.п.)
    on_level_start(name)
```

Скрипт `snd_test` (полный текст — в `data/maps/snd_test.lua`):

- читает `listener()`/`player_pos()`, при необходимости ставит `set_player_pos`,
- `freeze_player(true)`, `set_hud_visible(false)`, `set_viewmodel_visible(false)`,
  `set_ambience("")`, `set_night_vision(false)`,
- планирует 18 реплик направлений (`play_at` на сфере R=4.5 м; `sound_duration` для
  пауз), `set_caption`/`set_caption_sub` с названием стороны,
- орбиту: `play_at_vel("snd/sndtest_orbit.ews", ..., loop=true)` → `id`;
  `dsp_set("voice:"..id, "ringmod freq=52 depth=0.8 mix=0.6 | biquad kind=hp freq=120 q=0.7 | pitchshift semitones=-5 window=30")`;
  каждый `on_level_tick(dt)` вызывает `update_voice(id, x, y, z, vx, vy, vz)` по овалу,
- финальную фразу стерео/центр: `play_at_vel(..., 0,0,0,false)` и `dsp_set("voice:"..id, "radio")`,
- `leave_level()`; в `on_level_end` → `dsp_clear("level")`.

Проверки (блок 8d тестов) вызывают `game.mapScriptNumbers("snd_state()")` — `Script::evalToResult`
возвращает числа, которые скрипт выкладывает в глобалы/таблицу (например `state = {t=…, idx=…}`).

## Скрипты `data/scripts/`

- **`weapons.lua`** — 76 строк `define_weapon(...)` (76 КБ; одно определение в строке).
- **`attachments.lua`** — 38 строк `define_attach(...)` (8 КБ).
- **`init.lua`** — печатает «Encombat Lua 5.4 ready // 2082 protocols loaded», ставит
  пустой `on_map_load` и регистрирует `lua_version` (`return "Lua 5.4.7 / Encombat bridge v1"`).

> Порядок загрузки `data/scripts/*.lua` не определён — не полагайтесь на то, что
> `init.lua` выполнится после `weapons.lua` (сейчас он последний по алфавиту, но это
> совпадение). Хуки и команды всё равно работают в любом порядке.

## Ограничения и подводные камни

- Lua-стейт один и не потокобезопасен: все вызовы — из игрового потока (включая
  `on_level_tick`). Аудио-поток Lua не трогает.
- В `installLevelApi` **нет** `print`-подмены для скриптов карт, кроме глобала `print` из
  `Script::init` — он пишет в лог, а не в консоль.
- Ошибки в скриптах не роняют игру: `runString`/`runFile` логируют `lua error …` и
  продолжают; ошибка в обработчике команды возвращается строкой в консоль.
- `register_command` из Lua не отменяется при выгрузке карты (команда остаётся в консоли
  до конца сессии) — для карт предпочтительно использовать хуки.
- `Script::hookMark()`/`dropHooksFrom(mark)` — стек хуков: `startMap` запоминает отметку
  **после** глобальных скриптов (`hookMark_ = script_.hookMark()` в `Game::init`), а в
  `endMapSession` освобождает всё, что накопили слои карты.
- `lua` в консоли: несколько возвращаемых значений печатаются через табуляцию; таблица →
  «table»; `nil` → «ok».
