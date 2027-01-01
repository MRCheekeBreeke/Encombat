# 08 — Демо-записи, скриншоты и журналы (игроку)

## Демо-запись

Демо — это запись **позы игрока** (камера от первого лица), а не полного состояния мира.
Формат `.edm` (раздел 11): заголовок `ENCDEMO1` (8 байт) + имя карты (32 байта с нулями) +
кадры по **30 байт**: `float t, x, y, z, yaw, pitch` (24 б) + `float unused` (4 б, пишется
нулём) + `int8 stance, slot` (2 б). Кадры пишутся с частотой **30 Гц** (`step = 1/30`), время
`t` — секунды с момента начала записи.

| Команда | Что делает |
|---|---|
| `rec` | без аргумента — **тумблер**: начать запись, а если уже идёт — остановить и сохранить |
| `rec <имя>` | начать запись с заданным именем (`<имя>.edm`, суффикс добавляется сам) |
| `rec on` / `rec off` | явно начать / остановить (также `start/stop`, `1/0`, `true/false`, `yes/no`) |
| `demo_list` | список `.edm` в `data/demos/` с размерами в байтах (или «no demos recorded») |
| `demo_play <имя>` | воспроизвести; при необходимости **сам загрузит карту** из заголовка демо |
| `demo_stop` | остановить воспроизведение и/или запись («demo stopped» / «nothing to stop») |

Имя по умолчанию — `demo_<ГГГГММДД>_<ЧЧММСС>.edm` в `data/demos/` (каталог создаётся сам).

Поведение: пока идёт воспроизведение, управление игроком отключено, позиция/взгляд/стойка
каждый тик берутся из кадров демо с **линейной интерполяцией** между соседними кадрами;
слот оружия в кадре **читается, но при воспроизведении не применяется** (переключения
модели 1/2, стрельбы, гранат и подборов в записи нет). В конце — «demo playback finished:
<имя>», возврат к управлению. `startRecording` при активной записи сначала останавливает
предыдущую; `demo_play` во время записи останавливает её. Запись работает и на выделенном
сервере (там сэмплируется поза заспавненного игрока).

Ограничение: кадр на диске — 30 байт, так что 30 секунд записи = ~27 КБ; частота
сэмплирования фиксирована (30 Гц), длительность ограничена только диском.

Каталог `data/demos/` в git не попадает (`.gitignore`).

## Скриншоты

- `screenshot [path.png]` — сохраняет текущий кадр **как есть** (после HUD) в PNG через
  `stb_image_write`. Без аргумента — `<каталог данных>/<fs_shots>/screenshot.png`, где
  `fs_shots` по умолчанию `shots` → `data/shots/screenshot.png`. **Имя фиксированное**
  (перезаписывается); свой путь/имя передавайте аргументом. Каталог должен существовать.
- На **софт-рендере** пишется внутренний RGBA-буфер, на **OpenGL** — `glReadPixels` с
  переворотом строк (изображение совпадает с тем, что на экране).
- Ответ команды: «saved <path>» либо «failed»; в журнале — `screenshot saved to <path>`.
- Каталог `data/shots/` в git не попадает (`.gitignore`).

## Журнал (`data/encombat.log`)

- Создаётся при старте: путь = `<каталог данных>/<fs_logfile>` (по умолчанию
  `encombat.log`; `fs_logfile` — cvar). Полный путь печатает команда `logfile`.
- **Шапка файла** (при новой сессии):
  ```
  ============================================================
   ENCOMBAT // 2082 - session log
   started: 2027-01-01 11:45:16
   renderer: software
  ============================================================
  ```
- **Формат строки**: `<дата> <время>.<мс> [LEVEL] [client|server] [категория] текст`,
  например `2027-01-01 11:45:18.174 [INFO] [client] [world] loaded map 'Полигон' …`.
  Уровни: `DEBUG`, `INFO`, `WARN`, `ERROR`. Категории: `core`, `input`, `video`, `script`,
  `weapons`, `console`, `render`, `audio`, `world`, `physics`, `level`, `game`, `net`,
  `config`, `crash` и др.
- Одинаковые подряд идущие строки схлопываются: `[physics] (previous message repeated N
  more time(s))`.
- **Ротация и размер**: файл ограничен 16 МиБ на сессию (`Log::maxFileBytes_`). Если файл
  уже был и `Log::init` вызван для **другого** пути — старый уходит в `<файл>.previous`;
  повторный `Log::init` для того же пути (перезапуск сессии после fallback GL→софт)
  **дописывает** тот же файл, чтобы причина fallback не потерялась.
- **Краши**: обработчики ставятся при инициализации. На Linux SIGSEGV пишет `fatal signal 11`
  + символизированный backtrace (`bt: …`, до 48 кадров). На Windows — `unhandled exception:
  exception 0x… (<расшифровка: access violation, integer division by zero, stack overflow,
  stack buffer overrun, heap corruption, breakpoint, unhandled C++ exception>)`, адрес
  сбойной инструкции, имя модуля, параметры, затем `process terminated after unhandled
  exception` и `Log::shutdown()`.
- **Команды**: `logfile` (путь), `log_stats` (счётчики ошибок/предупреждений сессии),
  `log_level [debug|info|warn|error]`, `log_dump [n]` (последние N строк, по умолчанию 30),
  `log_console <категория>` (строки категории), `log_filter [категория]`, `echo`.
- В консоли строки движка помечаются бейджем источника `[client]`/`[server]`;
  `cl_consolefilter 1` прячет DEBUG/TRACE.
- **Read-only сессия** (тесты вызывают `Game::init(..., readOnlyConfig=true)`) не создаёт файл
  и не сохраняет `config.ini`; `config save` в ней отвечает `config not saved`.

### Что реально пишется при старте (из `data/encombat.log`)

```
 ENCOMBAT // 2082 - session log
 started: 2027-01-01 11:45:16
 renderer: software
2027-01-01 11:45:16.438 [INFO] [client] [core] Encombat starting (dedicated=no, renderer=software)
2027-01-01 11:45:16.438 [INFO] [client] [input] sensitivity = 1.000000
2027-01-01 11:45:16.438 [INFO] [client] [video] window mode = windowed
2027-01-01 11:45:16.453 [INFO] [client] [script] [lua] Encombat Lua 5.4 ready // 2082 protocols loaded
2027-01-01 11:45:16.455 [INFO] [client] [weapons] arsenal: 76 weapons, 38 attachments
2027-01-01 11:45:16.464 [INFO] [client] [console] registered 256 commands and 108 cvars
2027-01-01 11:45:17.014 [INFO] [client] [render] archive loaded: data/assets.epk (328 entries)
2027-01-01 11:45:17.021 [INFO] [client] [audio] HRTF loaded: hrtf/sadie_ku100.ehrf (1982 directions, 48 taps, 13 elevations, norm gain 1.552058)
2027-01-01 11:45:17.024 [INFO] [client] [render] renderer initialised (software framebuffer 1280x720)
2027-01-01 11:45:17.161 [INFO] [client] [render] font loaded: data/fonts/russo-one.ttf glyphs=369
2027-01-01 11:45:17.203 [INFO] [client] [render] font loaded: data/fonts/tektur-bold.ttf glyphs=369
2027-01-01 11:45:17.225 [INFO] [client] [render] font loaded: data/fonts/orbitron.ttf glyphs=369
2027-01-01 11:45:17.317 [INFO] [client] [core] init complete
```

(В этом файле — сессия самотеста клиента: после `init complete` она прогрузила все карты,
прогнала команды и вышла с `[core] shutdown complete`; в обычной игре дальше идёт
`screen: splash` с музыкой меню.)

### Загрузка карты

```
2027-01-01 11:45:18.174 [WARN] [client] [world] level bounds widened to cover the map: -48.500000..48.500000 x -48.500000..48.500000
2027-01-01 11:45:18.174 [INFO] [client] [physics] broadphase grid 12x8x12 cell=8.000000 statics=39
2027-01-01 11:45:18.174 [INFO] [client] [world] loaded map 'Полигон' terrain=no boxes=110 props=7 weapons=76 spawns=2 targets=12 layers=1 scripts=1 bounds=-48.500000..48.500000 x -48.500000..48.500000
2027-01-01 11:45:18.174 [INFO] [client] [level] ran 1 map script(s): ambience
2027-01-01 11:45:18.174 [INFO] [client] [level] day ambience script armed (birds + aircraft)
2027-01-01 11:45:18.174 [INFO] [client] [render] map lights: 16
2027-01-01 11:45:18.198 [INFO] [client] [game] spawned on proving_ground at 0.000000,0.000000,32.000000
```

Оверлей (`night_proving_ground`) отличают `layers=2 scripts=2`, `boxes=112`,
две строки `ran 2 map script(s): ambience, night_ambience` и
`night ambience script armed (crickets + distant aircraft)`. У `snd_test`:
`ran 1 map script(s): snd_test`, `sound test ready: 18 directions, orbit at 25.160000127554s,
end at 37.38000010848s`, `map lights: 0 (no decos)`, `spawned on snd_test at
0.000000,5.320000,0.000000`. У карт с рельефом: `terrain=49x49` / `terrain=45x45`.

### Тест 3D-звука и DSP в журнале

```
2027-01-01 11:45:24.523 [INFO] [client] [level] sound test: orbit DSP on (voice:34: 0 ringmod(freq=52 depth=0.8 mix=0.6 mode=0) -> 1 biquad(kind=1 freq=120 q=0.7 gain=0) -> 2 pitchshift(semitones=-5 window=30 mix=1))
2027-01-01 11:45:24.586 [INFO] [client] [level] sound test: closing line DSP voice:35: 0 biquad(kind=1 freq=300 q=0.9 gain=0) -> 1 biquad(kind=0 freq=3400 q=0.9 gain=0) -> 2 distortion(mode=1 drive=6 mix=0.55 tone=8000 output=-2 bias=0) -> 3 biquad(kind=4 freq=1500 q=1.2 gain=3) -> 4 compressor(threshold=-20 ratio=5 attack=4 release=90 knee=6 makeup=4 mix=1) -> 5 noise(level=-42 type=0 stereo=0) -> 6 limiter(threshold=-1.5 attack=1 release=60 makeup=0)
2027-01-01 11:45:24.874 [INFO] [client] [level] sound test complete, leaving the level
```

(`kind=0` = lowpass, `kind=1` = highpass, `kind=4` = peak; `mode=0` — синус у `ringmod`,
`mode=1` — hard у `distortion`; `type=0` — белый шум. Полные таблицы соответствий — в
разделе 13.)

### Демо, взрывы, выход

```
2027-01-01 11:45:26.097 [INFO] [client] [game] recording demo data/demos/demo_selftest.edm
2027-01-01 11:45:26.099 [INFO] [client] [game] demo recorded: data/demos/demo_selftest.edm (30 frames)
2027-01-01 11:45:26.099 [INFO] [client] [game] demo playback: demo_selftest (30 frames)
2027-01-01 11:45:26.584 [DEBUG] [client] [game] explosion r=6.000000 at -0.000000,14.306440
2027-01-01 11:45:26.584 [DEBUG] [client] [game] grenade detonated at -0.000000,14.306440
2027-01-01 11:45:26.589 [INFO] [client] [core] shutdown complete
```

Другие видимые в логе события: `given <оружие> uid=<N>`, `dropped <оружие> as body #<N>`,
`scavenged N rounds of <калибр>`, `left map '<имя>' -> menu (world unloaded)`,
`music stream open: data/music/mus_menu_*.mp3 (<KB> KB, 44100 Hz)`, `footstep on concrete`
(DEBUG), `cvar <имя> = <значение>` (DEBUG, при каждой записи cvar — в т.ч. из скриптов
теста), `broadphase grid AxBxC cell=8.000000 statics=N` (перестроение широкофазной сетки).

### Журналы сервера и клиента

- Клиент пишет `<данные>/encombat.log`; сервер (`encombat_server`) — по умолчанию свой
  `server.log` в том же каталоге (пишутся строки с `[server]`), плюс эхо команд в stdout
  с префиксом `> `.
- Сетевые события: `net: client connected host:port id=N`, таймаут соединения
  (`net_timeout`, 10 с), «server full» при `sv_maxclients` (16).

## Шпаргалка по разбору проблем

| Симптом | Куда смотреть |
|---|---|
| Игра не стартует / упала при создании окна | `<данные>/encombat.log`, хвост: `[core]`/`[render]`; запустить с `--software` |
| Чёрный экран, «renderer init failed» | тот же лог: строка fallback в софт-рендер; `r_stats` |
| Карта не грузится | `log_dump 50` (ошибки `world`/`fs`); `dump_assets` — есть ли `maps/<имя>.elvl`; `map_info` |
| Нет звука | `audio_status` (вывод «silent» + подсказка про `pacat`/`aplay`); `snd_mute`, `volume`; `sound_list` |
| Не работает 3D-позиционирование | `snd_hrtf`, `snd_3d`, `audio_probe`; проверить на `map snd_test`; наушники |
| Скрипт карты не работает | `lua "print(1)"`, `hooks`, `script data/maps/<файл>.lua`; категория `script`/`level` в логе |
| FPS низкий | софт-рендер (`renderer`), `r_quality 0`, `r_drawdistance 150`, `r_wireframe 1` |
| Приложить лог к отчёту | `log_dump 100` из консоли или сам файл `encombat.log` (+ `encombat.log.previous` при смене файла) |
