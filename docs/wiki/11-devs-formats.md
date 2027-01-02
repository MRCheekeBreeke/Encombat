# 11 — Форматы файлов (побайтово)

Все форматы — **little-endian**, без выравнивания, без внешних библиотек. Строки с
длиной (`u32 len + байты`) — без NUL-терминатора, если не сказано иное. Запись/чтение:
`tools/make_assets.py` (генерация), `texture.cpp` (`.epk`, `.etx`), `model.cpp` (`.emd`),
`audio.cpp` (`.ews`, `.ehrf`), `world.cpp` (`.elvl`), `game.cpp` (`.edm`),
`config.cpp` (`.ini`).

## 1. `assets.epk` — архив ресурсов (`ENCPAK1\0`)

Читает `Archive::load/read` (`texture.cpp`).

| Смещение | Тип | Поле |
|---|---|---|
| 0 | `char[8]` | magic `ENCPAK1\0` |
| 8 | `u32` | `count` — число записей |
| 12 | `count × 116` | таблица записей: `char[96] name` (NUL-паддинг), `u32 off`, `u32 size` (размер в архиве), `u32 rawSize` (до сжатия), `u32 flags` (бит 0 = payload сжат deflate), `u32 crc` (CRC-32 **распакованных** данных) |
| … | байты | данные записей в порядке таблицы |

- Имена — с префиксами каталогов: `maps/<имя>.elvl`, `models/…emd`, `tex/…etx`,
  `snd/…ews`, `hrtf/sadie_ku100.ehrf`, `scripts/…lua`.
- `Archive::read()` после распаковки проверяет `crc32(out)` == `crc`; несовпадение → «ассета
  нет». Для несжатых записей (`flags & 1 == 0`) `size == rawSize`.
- Рядом с архивом всегда лежат **распакованные** `data/maps/*.map/.elvl`; поиск идёт
  сначала в архиве, потом в файле (`readLevelFile`, `TextureManager::load`, `AudioEngine::load`,
  `ModelManager::loadBinary`) — это позволяет править карту/текстуру без перепаковки.
- Генерация: `tools/make_assets.py` — `zlib.compress(blob, 9)`, если сжатие меньше — флаг 1.
  Текущий архив: **371 запись**, 45 509 448 → 25 739 975 байт тела (285 записей deflate).

## 2. `.elvl` — уровень, версии 1…7 (`ENCELVL1`)

Читает `parseLevel` (`world.cpp:94`). Версии совместимы снизу вверх: v7 = надмножество.

```
char[8]  "ENCELVL1"
u32      version            # 1..7
u32      strCount
         strCount × (u32 len + char[len])      # таблица строк уровня
u32      nameIdx, authorIdx, descriptionIdx    # индексы в таблице строк
u32      skyHex, fogHex                        # 0xRRGGBB
u32      flags                                 # бит 0 night, бит 1 nvAvailable
# --- v2 ---
strIdx   skyTex                                # напр. "tex/sky_day.etx"
f32      fogStart, fogEnd
3×f32    boundsMin, 3×f32 boundsMax            # hasBounds = boundsMax.x > boundsMin.x + 1
# --- v3 ---
u32      hasTerrain
    если 1:
    f32 originX, f32 originZ, f32 cell
    u32 nx, u32 nz                            # 2..512, cell > 0.05
    strIdx texture, strIdx texture2
    f32 tile
    f32 heights[nx*nz]                        # построчно по z
# все версии:
u32 boxCount
  per box: 3×f32 pos, 3×f32 size, 3×f32 color,
           strIdx texture, u32 material, u32 bitFlags (бит0 solid, бит1 invisible),
           [v4+] f32 yaw, [v5+] strIdx topTexture
# --- v5 ---
u32 decoCount
  per deco: 3×f32 pos, f32 scale, f32 yaw, strIdx model
# все версии:
u32 propCount
  per prop: 3×f32 pos, 3×f32 size, strIdx model, strIdx texture,
            f32 mass, u32 material, u32 shape        # 0 box, 1 sphere, 2 cylinder
u32 weaponCount
  per weapon: 3×f32 pos, strIdx defName, strIdx attachments   # "a,b,c" или ""
u32 spawnCount
  per spawn: 3×f32 pos, f32 yaw
u32 targetCount
  per target: 3×f32 pos, 3×f32 size, u32 type
# --- v6 ---
u32 depCount
  per dep: strIdx mapName                           # базовая карта оверлея
u32 scriptCount
  per script: u32 nameLen + char[nameLen],
              u32 srcLen  + char[srcLen]            # текстовая Lua-чанка
# --- v7 ---
u32 enemyCount
  per enemy: 3×f32 pos (точка глаз), f32 yaw        # точки входа врагов (волны с краёв)
u32 playerCount
  per player: 3×f32 pos (точка глаз), f32 yaw       # кооп-спавны игроков (по углам)
```

Семантика, которую важно знать:

- **`spawn` — точка глаз** (позиция камеры), а не ног: `beginPlay` вычитает `1.7` из `y`.
- **Спавн-наборы v7** (`enemySpawns`/`playerSpawns`) — тот же формат `(глаза, yaw)`, что и у
  `spawns`; читаются в `Level::enemySpawns/playerSpawns`, доступны через
  `World::enemySpawns()/playerSpawns()`. `arab_town` несёт 16 вражеских точек по периметру
  (радиус ~50 м) и 4 игровых в углах. Файл без хвоста v7 читается как v6 (поля пустые).
- **Флаги бокса**: `solid` (бит 0) — коллизия; `invisible` (бит 1, в коде `visible = !(bf&2)`)
  — «невидимая стена»: статический коллайдер, не рисуется, материал `-1` (звук/окклюзия его
  игнорируют).
- **`yaw` бокса** (v4) — поворот вокруг Y; для физики берётся описанный AABB.
- **`topTexture`** (v5) — отдельная текстура верхней грани (крыши).
- **`material`** — 0 камень/бетон, 1 бетон, 2 металл, 3 дерево, 4 мишень (звук попадания).
- **Вариант «overlay»**: карта с непустым `depends` (v6) грузит базу первой и сливает
  (`applyOverlay`): база даёт геометрию/пропы/оружие/цели, оверлей **добавляет** свои и
  переопределяет `name/description/author/sky/fog/night/nvAvailable/skyTex/fogStart/fogEnd/
  bounds/terrain/spawns` (спавны заменяются, если оверлей их определил). Скрипты
  добавляются в конец. Цикл зависимостей → ошибка загрузки.
- **Границы игровой зоны**: если `hasBounds`, загруженный бокс только расширяется (никогда
  не сужается) до footprint'а видимых солидных боксов + 8 м; расширение пишет в лог
  `level bounds widened to cover the map`. Если границ нет — они выводятся из footprint'а.
- **Terrain**: `heightAt(x,z)` — билинейно по сетке, за пределами — `-1e9f`. Крутизна
  склона = `1 - n.y`, > 0.30 — «скользко» (см. `phys_slideslope`).
- Скрипты исполняются после загрузки мира, **до** выдачи стартового набора (`runMapScripts`
  в `beginPlay`).

## 3. `.etx` — текстура (`ENCETX1`)

Читает `TextureManager::load` (`texture.cpp`).

```
char[7]  "ENCETX1"
u16      width
u16      height
u8       channels            # 3 (RGB) или 4 (RGBA)
u8       flags               # бит 0 = payload сжат deflate
u24      payloadLen          # 3 байта, little-endian
u8…      payload[payloadLen] # RGB(A) или deflate(RGB(A))
```

- Размер распаковки: `width*height*3` (для `channels=3`) или `*4`. Каналы 3 → в памяти
  разворачиваются в RGBA (`alpha=255`). Присутствие альфы `<255` ставит `hasAlpha`.
- В софт-рендере GL-текстура не создаётся (`createGL` возвращает 0, если
  `g_renderer->softwareMode()`).
- Генератор: `make_etx()` в `make_assets.py` — всегда RGBA, deflate (zlib уровня 9),
  `flags=1`. Всего в архиве 75 `.etx`.

## 4. `.emd` — модель/анимация (`ENCEMD1`, v1/v2)

Читает `ModelManager::loadBinary` (`model.cpp:118`). База — v1 (геометрия), v2-блоки
(`BONE`/`SKIN`/`ANIM`) опциональны и идут подряд после геометрии.

```
char[7]  "ENCEMD1"
u32      submeshCount
per submesh:
    u32 vertCount
    u32 idxCount
    u32 texLen + char texName[texLen]
    vertCount × 11×f32:  pos(3) normal(3) uv(2) colour(3)
    idxCount × u32:      индексы (или 0..vertCount-1, если требуется «плоский» список)
```

Версия 2 (все блоки по порядку, каждый начинается с 4-байтного тега):

```
"BONE" u32 boneCount
  per bone: u32 nameLen + char name[nameLen],
            i32 parent (-1 = корень),
            7×f32: restPos(3), restRot(4: x,y,z,w)
"SKIN" u32 smCount
  per submesh: u32 vertCount + vertCount × u16 boneIndex      # 1 кость на вершину (жёсткий скин)
"ANIM" u32 animCount
  per anim: u32 nameLen + char name[], f32 duration, i32 loop, u32 trackCount
    per track: i32 boneIndex, u32 keyCount
      per key: 8×f32: t, pos(3), rot(4: x,y,z,w)
```

- `SKIN` индексирует **записанный** (дедуплицированный) список вершин; после чтения
  `expandIndexed()` разворачивает индексированные подмеши в плоские списки (`verts[i] =
  old[verts index[i]]`) и переносит `boneIdx` тем же отображением. Пропуск разворота для
  моделей без скелета раньше ломал декорации (см. комментарий в коде).
- `BONE.restRot` нормализуется, `inverseBind` вычисляется в `poseToWorld(restPose)` и
  инвертируется. Анимации: линейная интерполяция позиций, slerp вращений, `loop` зацикливает
  по `duration`.
- Имена клипов, которые использует view-модель: `idle`, `fire`, `reload`, `draw`,
  `melee`, `inspect` (у всех 76 оружейных `.emd` в архиве они есть).
- Дедупликация при записи: если уник. вершин меньше и экономия > 8 байт — пишется
  индексный буфер (`make_emd` в `make_assets.py`). Всего в архиве 146 `.emd`.

## 5. `.ews` — звук (`ENCEWS1`)

Читает `AudioEngine::load` (`audio.cpp:310+`).

```
char[7]  "ENCEWS1"
u32      sampleRate          # 44100
u16      channels            # 1 или 2
u16      bits                # 16
u32      frames              # число кадров (сэмплов на канал)
u32      flags               # бит 0 = payload сжат deflate
i16      pcm[…]              # frames*channels*2 байт (сырой PCM или deflate(PCM))
```

- Проверяется размер **распакованных** данных `frames*channels*2` (старый баг — сверялся
  сжатый размер — делал все сжатые звуки «не найденными»).
- Для микшера кэшируется `mono` (среднее каналов) — 3D-голоса всегда сворачиваются моно,
  музыка/2D идут напрямую.
- Генератор: `make_ews()` — 44.1 кГц, моно, 16 бит, `flags=1`. В архиве 100 `.ews`.

## 6. `.ehrf` — HRTF-набор (`ENCHRF1\0`)

Читает `parseHrtf` (`audio.cpp:189`), пишет `tools/hrtf_pack.py`.

```
char[8]  "ENCHRF1\0"
u32      sampleRate          # 44100
u32      taps                # 48 (<= HrtfBank::kMaxTaps = 64)
u32      evCount             # 13 слоёв высоты, -90..+90°
u32      total               # сумма azCount (1982)
f32      normGain            # makeup (≈1.552)
f32      coefScale           # i16 → float: делить на это
u16      azCount[evCount]    # число азимутов в слое (по часовой от «вперёд»)
f32      delay[total][2]     # (слева, справа), в сэмплах @44100, дробные
i16      coef[total][taps][2]# HRIR-тэпы: (л, п) на каждый тэп
```

- Азимут 0 = прямо вперёд, +90° = вправо; elevation +90° = вверх.
- `HrtfBank::sample(az, el, coefL, coefR, dL, dR)` — билинейный выбор ближайших 4 HRIR
  (по азимуту и слою высоты), с задержками ушей из набора.
- Источник: `tools/hrtf_sadie_ku100.mhr` (OpenAL Soft «Default HRTF», SADIE II D1/KU100),
  48 кГц → ресемплинг в 44.1 кГц (кубический, 4 точки), обрезка до 48 тэпов (>99.5 %
  энергии), квантование i16, нормализация диффузного поля.

## 7. `.edm` — демо-запись (`ENCDEMO1`)

`Game::startRecording/writeDemoFrame/loadDemo` (`game.cpp:1463+`).

```
char[8]   "ENCDEMO1"
char[32]  mapName (NUL-паддинг, обрезается по 31 символу)
кадры до EOF:
    f32 t                       # секунды с начала записи
    f32 x, f32 y, f32 z         # позиция НОГ игрока
    f32 yaw, f32 pitch          # радианы
    f32 unused                  # пишется нулём (резерв)
    i8  stance                  # 0 Stand, 1 Crouch, 2 Prone
    i8  slot                    # активный слот (читается, при воспроизведении не применяется)
```

- Итого 30 байт на кадр (7×f32 + 2×i8). Частота записи — 30 Гц (`step = 1/30`); при
  больших `dt` пишется до 8 кадров за тик.
- Имя файла: `data/demos/<имя>.edm` (суффикс добавляется, если его нет; без имени —
  `demo_YYYYMMDD_HHMMSS`). `demo_play` при необходимости загружает карту из заголовка.
- Воспроизведение: `t` сравнивается с накопленным `demoClock_`, поза между кадрами `i` и
  `i+1` интерполируется (линейно, `k = (clock - a.t)/(b.t - a.t)`), стойка берётся из
  кадра `a`, `slot` игнорируется, `vel` обнуляется.

## 8. `config.ini`

`Config` (простой INI: `[секция]`, `ключ = значение`, `#`/`;` — комментарии).

```ini
# Encombat config
[video]
renderer = auto|gl|software
mode = fullscreen|windowed
[input]
sensitivity = 1.0
[log]
file = encombat.log
[fs]
assets = assets.epk
[audio]
dsp_master = <пресет или spec>
dsp_global = <пресет или spec>
dsp_sound.snd/tts_radio.ews = radio_room
```

| Секция.ключ | Кто читает | Кто пишет |
|---|---|---|
| `video.renderer` | `main.cpp` (`runClientApp`: `auto` → OpenGL с fallback на софт; `software` → сразу CPU) | команда `renderer`, обработчик cvar `r_software` |
| `video.mode` | `Game::init` (`settings_.fullscreen`), `main.cpp` (режим окна) | `saveSettings` (после смены режима) |
| `input.sensitivity` | `Game::init` | `saveSettings` |
| `log.file` | `Game::init` (имя файла журнала) | обработчик `fs_logfile` |
| `fs.assets` | `Game::init` (альтернативный архив) | обработчик `fs_assets` |
| `audio.dsp_master` / `dsp_global` / `dsp_sound.<name>` | `Game::init` (после `audio_.init`) | `persistDsp()` |

`Game::saveSettings`/`persistDsp` возвращаются без записи при `persistConfig_ == false`
(так стартуют тесты: `Game::init(..., readOnlyConfig=true)`). Обработчики cvar-ов
`r_software`/`fs_assets`/`fs_logfile` и команда `renderer` пишут `config.ini` **всегда**
(у них нет проверки `persistConfig_`) — поэтому тесты работают с отдельной копией данных
или не трогают эти cvar-ы. `config save` вызывает `saveSettings` вручную; `config show`
печатает текущие значения. `renderer [auto|gl|software]` пишет `[video] renderer`
немедленно и сообщает «вступает в силу после перезапуска».

## 9. Прочее

- **Lua-скрипты** (`data/scripts/*.lua` и встроенные в `.elvl`) — обычный текст UTF-8.
- **Карты уровня**: `data/maps/<имя>.elvl` — обычные файлы `.elvl` v7 (дубликат из архива).
- **Шрифты**: `data/fonts/*.ttf` (русские Russo One, Tektur Bold, Orbitron) читаются
  `Text::loadFont` через stb_truetype; 3 шрифта загружаются в слоты 0/1/2 (дисплей, HUD,
  цифры).
- **Иконки/арт**: `data/art/*.png` (сплэш, иконка окна), `data/art/encombat.ico` (ресурс
  Windows).
- **`data/CREDITS_sounds.txt`** — лицензии звуков.
