# 01 — Сборка, запуск, конфигурация (игроку)

## Сборка

### Linux / хост-система

```bash
make -j4                                   # build/encombat, build/encombat_server, build/encombat_tests
python3 tools/make_assets.py --out data    # пересобрать ассеты, уровни, assets.epk (~150 с)
./build/encombat_tests --data data         # 573 проверки, ~13 с
./build/encombat --data data               # игра
```

- `make` собирает три бинарника из одних и тех же объектов: клиент (`src/app_main.cpp`),
  выделенный сервер (`src/server_main.cpp`) и тесты (`src/tests.cpp`).
- Требуется `g++` с C++17. Внешних библиотек нет: glm, Lua 5.4 (onelua), miniz, minimp3,
  stb_image/stb_truetype/stb_image_write лежат в `third_party/`.
- На Linux GUI-окно компилируется в «headless»-режиме, если не задан `-DENCOMBAT_X11`
  (окно создаётся заглушкой; см. раздел 15).
- `make assets` = `python3 tools/make_assets.py --out data`; `make test` / `make run` /
  `make run_server` — цели-обёртки; `make clean` удаляет `build/`.

### Windows x64 (кросс-сборка zig)

```bash
rm -f build-win64/*.o build-win64/*.res
ZIG=/path/to/zig bash tools/build_win64.sh   # build-win64/encombat.exe + encombat_server.exe
python3 tools/package_win64.py               # dist/encombat-win64.zip
```

`encombat.exe` собирается с подсистемой GUI (`-mwindows`, без консольного окна), иконка
(`tools/make_icon.py` → `data/art/encombat.ico`) встроена ресурсом, окно получает её же из
`data/art/icon.png`. В zip лежит `run.bat` (`start "" encombat.exe --data data %*`) и
`server.bat`, а также `README.txt` с краткой шпаргалкой.

## Запуск

```
encombat.exe --data data [--software|--gl] [--windowed|--fullscreen|--borderless]
             [--width N --height N] [--exec "map city_block"]
```

| Аргумент | Смысл |
|---|---|
| `--data <dir>` | Каталог данных (по умолчанию `data`): там `assets.epk`, `config.ini`, `encombat.log`, `fonts/`, `music/`, `demos/`, `shots/` |
| `--gl` | Аппаратный OpenGL 3.3 (приоритетный путь) |
| `--software` | Принудительно CPU-растеризатор (медленно; для старых ПК/ВМ) |
| `--fullscreen` / `--windowed` / `--borderless` | Режим окна (перекрывает `config.ini`) |
| `--width N --height N` | Разрешение окна (по умолчанию 1280×720, минимум 320×200) |
| `--exec "<cmd>"` | Выполнить консольную команду при старте (можно несколько через `;`) |
| `--port N` | Порт для выделенного сервера (`encombat_server`) |
| `--headless` | Флаг разбора (окно-заглушка) |
| `--help` / `-h` | Печать справки |

**Рендерер по умолчанию — OpenGL 3.3.** Если драйвер не может его запустить (нет GL 3.3,
GDI Generic, ошибка шейдера), клиент **сам перезапускает сессию на CPU-растеризаторе** и
пишет причину в `data/encombat.log`. Выбор запоминается в `config.ini` (`[video] renderer =
auto|gl|software`); устаревший ключ `software=true` намеренно игнорируется.

Alt+Enter — полноэкранный/оконный режим, `~` — консоль, Esc — пауза.

### Выделенный сервер

```bash
./build/encombat_server --data data [--port 27015] [--exec "map snd_test; sv_start 27015"]
```

- Консольный процесс, такт 60 Гц; сам запускает первую карту и `sv_start <port>` (если не
  задан `--exec`). Пишет свой лог `data/server.log` и эхо-выводит команды в терминал.
- Слушает UDP (по умолчанию 27015 = cvar `sv_port`), отвечает на `Query` строкой
  `ENCOMBAT|<map>|<clients>` — это видно в списке серверов (см. раздел 11).

## config.ini

`data/config.ini` — локальный, в git не попадает (`.gitignore`). Секции:

| Секция | Ключ | Значение |
|---|---|---|
| `[video]` | `renderer` | `auto` (по умолчанию), `gl`, `software` |
| `[video]` | `mode` | `fullscreen` (по умолчанию), `windowed`, `borderless` |
| `[video]` | `width`, `height` | разрешение окна (по умолчанию 1280×720) |
| `[input]` | `sensitivity` | чувствительность мыши (0.1…5.0) |
| `[log]` | `file` | имя файла журнала (по умолчанию `encombat.log`) |
| `[fs]` | `assets` | имя архива относительно каталога данных (по умолчанию `assets.epk`) |
| `[audio]` | `dsp_master` | DSP-цепочка мастера (пресет или spec) |
| `[audio]` | `dsp_global` | DSP-цепочка всех голосов |
| `[audio]` | `dsp_sound.<имя>` | правило: цепочка для конкретного звука |
| `[cvars]` | `<cvar> = <значение>` | всё, что менялось в экране настроек (и любой cvar через `set`/консоль): применяется на старте после `applyCvars()` |

Файл создаётся/переписывается, когда что-то из этого меняется из консоли (например
`sensitivity 1.2`, `renderer software`, `dsp_master master_punch`) или из экрана настроек
(«Настройки» в меню, `F2`), — команда `config save` сохраняет настройки вручную,
`config show` печатает. В тестовом прогоне конфиг не пишется (read-only сессия), поэтому
`renderer` из консоли сообщает «config not saved».

## Звук и вывод

- **Windows** — WinMM `waveOutOpen`, 44100 Гц стерео, четыре буфера по 1024 сэмпла в отдельном
  потоке. Если устройства нет — «silent», но микшер продолжает работать (`dump_audio`).
- **Linux** — первый доступный «сток»: `pacat --raw --format=s16le --rate=44100 --channels=2`
  → `aplay -q -t raw -f S16_LE -r 44100 -c 2` → `pw-cat --playback ...`.
- Громкость: `snd_volume` (0…1), `snd_musicvolume` (0…1), `snd_sfxvolume` (0…2),
  `snd_mute` (0/1), команды `volume`, `music_volume`, `sfx_volume`, `sound_pitch`.

## Первый запуск за 30 секунд

1. Игра стартует в главное меню (сплэш с тремя плитками).
2. **F1** (или кнопка «ТЕСТ УРОВНЕЙ» в правом верхнем углу) → меню тестовых уровней →
   цифры `1…6` выбирают карту. Список берётся из `data/maps/` + архива и сортируется по
   алфавиту: `city_block`, `forest_mountain`, `night_proving_ground`, `proving_ground`,
   `snd_test`, `winter_base`.
3. Или консоль (`~`): `map proving_ground`.
4. Консоль: `give "AK-M82"` (или подойти к стенду с оружием и нажать `F`).
