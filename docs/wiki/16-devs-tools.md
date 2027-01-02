# 16 — Инструменты (`tools/`) и сборка

Всё, что не является рантаймом, лежит в `tools/` (**9 618 строк Python/bash** + исходный
`.mhr` на 1 486 строк) и `Makefile`. Важная черта: игра **не генерирует** контент при запуске — оружие, карты,
текстуры, звуки, HRTF и модели собираются офлайн в `data/assets.epk`; рантайм только читает.

```
Makefile
  make            -> build/encombat, build/encombat_server, build/encombat_tests
  make assets     -> python3 tools/make_assets.py --out data     (~150 с)
  make test       -> encombat_tests --data data  (после assets)
  make run        -> build/encombat --data data  (после assets)
  make run_server -> build/encombat_server --data data
  make clean      -> rm -rf build
tools/
  make_assets.py     2706 строк   главный офлайн-компилятор ассетов
  sound_src.py       1641        .ews из CC0-записей (реальный каталог звуков)
  gen_tex.py         1513        процедурные текстуры (фасады, земля, оружие, небо)
  gunmodels.py       1776        меши 76 оружий + 38 модулей + «кости» и клипы
  gunparts.py         631        библиотека деталей оружия (v2, по материалам)
  meshgen.py          524        примитивы мешей (боксы со скосами, цилиндры, сферы)
  hrtf_pack.py        176        OpenAL Soft .mhr -> .ehrf (48 taps, 44.1 кГц)
  sndtest_tts.py      218        нарезка TTS-фраз -> sndtest_*.ews + орбитальный тон
  make_icon.py        214        data/art/icon.png / encombat.ico
  pngutil.py           85        мини-PNG (без PIL/numpy)
  encombat.rc          31        ресурс Windows: иконка + версия 1.9.461.2082
  build_win64.sh       42        кросс-сборка x64 под Windows через zig
  package_win64.py     61        dist/encombat-win64.zip (+ run.bat/server.bat/README)
  hrtf_sadie_ku100.mhr 1486      исходные HRIR OpenAL Soft (Apache-2.0, SADIE II KU100)
```

Зависимости инструментов: Python 3 (`zlib`, `struct`, `math`, `random`, `hashlib`,
`json`, `zipfile`, `glob`) — и **только** `hrtf_pack.py`/`sndtest_tts.py` требуют `numpy`
(импортируется внутри; если numpy нет — `make_assets.py` печатает
`hrtf_pack unavailable (...); binaural path falls back to the pan law` и продолжает без HRTF).
Компилятора `cmake` нет — только `Makefile` + `g++ -std=c++17`.

## 1. `tools/make_assets.py` — офлайн-компилятор

Порядок работы (`main()`):

1. `write_lua()` — перегенерирует `data/scripts/weapons.lua` (76), `attachments.lua` (38),
   `init.lua`, `ambient_*.lua` из таблиц `WEAPON_ROWS`/`ATTACH_ROWS`.
2. Считает имена оружий из `weapons.lua`, утверждает `assert len(wnames) == 76`.
3. Эффект-спрайты (`make_fx_sprites`, `make_ice_variant`) из `data/src_tex/`.
4. **Текстуры**: 44 фотографических PNG из `data/src_tex/` (`tex_sources`) → `tex/*.etx` (ресайз 256×256,
   для тёмных источников — гамма-подъём таблицей `tex_gain`: `metal 1.55`, `rust 1.35`,
   `rock 1.30`, `cliff_rock 1.25`, `forest_ground 1.35`, `mossy_rock 1.30`,
   `asphalt_cracked 1.15`, `damaged_concrete 1.15`, `mud 1.25`, `dirt 1.12`, `snow_rock 1.1`).
   Затем ~65 процедурных (512/384/256/128 px) из `gen_tex`: фасады, крыши, бетон, асфальт,
   металл оружия, полимер, дерево, камуфляж, руки/перчатки/форма, листва.
   **Арабский набор** (сессия 13, всё процедурное): `stucco_sand/white/rose` (штукатурка,
   384), `facade_arab_sand/white/rose` (двухэтажные фасады 512: окна, ставни-жалюзи,
   вига-карниз, торговый низ), `sand_ground`, `sand_street`, `ground_tiles` (512),
   `zellige_dome` (384, бирюзовая мозаика купола), `roof_flat` (384), `shutter`,
   `metal_painted`, `light_metal`, `canvas`, `kilim` (килим-орнамент), `water_dark`,
   `sign_teal/cream/weave` (глиф-кит арабских вывесок, 256), `awning_green/cloth/red`
   (`tex_awning_cloth(..., green=)` — цвет задан явно, не чётностью seed),
   `car_paint_sand` (краска джипа), `foliage_palm` (+ непрозрачная сердцевина
   `foliage_palm_core`), `palm_trunk`.
   Отсутствующий PNG → `missing texture source: …` и заглушка (серый 4×4 либо `concrete.png`).
5. **Небо**: 6 панорам 768×384 equirect (`sky_day`, `sky_dusk`, `sky_night`, `sky_winter`,
   `sky_forest`, `sky_desert`) — fbm-облака + свечение солнца (`gen_tex.tex_sky(kind, w, h,
   seed)`). У `desert` свой профиль: синий купол до самого горизонта (степень 3.2 вместо
   квадрата), разреженные перистые облака (порог 0.585) и узкая пыльная полоса у линии
   горизонта.
6. **Звук**: `_catalog()` — 80 имён: 58 прямо перечисленных (выстрелы, взрывы, механизмы,
   эмбиент, падения) + 22 шага `step_*` в циклах. Для каждого имени сначала пробуется
   `sound_src.build_catalog()[k]()` (реальные CC0-записи — есть ровно для 58 имён),
   иначе — синтезатор внутри `make_assets.py` (22 шага синтезируются всегда).
   Печатает `sounds built from recordings: 58 / 80`.
7. **TTS-фразы**: `sndtest_tts.build_blobs()` → 19 `snd/sndtest_*.ews` + `sndtest_orbit.ews`;
   печатает `sound-test phrases: N (X с total)`.
8. **HRTF**: `hrtf_pack.build_blob()` → `hrtf/sadie_ku100.ehrf`;
   печатает `HRTF: 1982 directions, 48 taps, norm 1.552 (396458 bytes)` — распакованный
   размер `.ehrf` (в архиве он сжат до 322 321 Б).
9. **Модели `.emd`**: 76 `models/weapon_<slug>.emd` (v2: мультиматериал, кости, клипы;
   плюс 8 алиасов `models/weapon_<класс>.emd`), 3 `models/c_arms_<skin>.emd`
   (`marine`, `desert`, `dark`, кости `hand_r`/`hand_l`), `crate/barrel/soldier`,
   38 `models/attach_<slug>.emd` + заглушка `models/attach.emd`, 22 пропса
   (`tree_conifer`, `tree_conifer_b`, `tree_broadleaf`, `tree_broadleaf_b`, `bush`, `boulder`,
   `boulder_b`, `car_sedan`, `car_van`, `car_truck`, `street_lamp`, `watchtower`, `log`,
   `mountain_a/b/snow/small`), плюс арабский набор: `tree_palm_a/b` (лист-карточки
   `tex/foliage_palm.etx` + непрозрачная сердцевина `tex/foliage_palm_core.etx`, ствол
   `tex/palm_trunk.etx`), `dome_big` (купол-зеллидж `tex/zellige_dome.etx`, барабан
   `tex/stucco_white.etx`, шпиль `tex/metal.etx`), `minaret`, `arch_gate`, `sat_dish`,
   `antenna`, `utility_pole`, `ac_unit`, `jeep`, `pallet`, `crate_stack`.
10. **Уровни `.elvl` v7**: 7 карт (`proving_ground`, `night_proving_ground`,
    `city_block`, `forest_mountain`, `winter_base`, `arab_town`, `snd_test`); `level_meta`
    задаёт небо, `fog_start/fog_end`:

    | файл | имя в игре | sky | туман | зависит от | скрипты |
    |---|---|---|---|---|---|
    | `proving_ground.elvl` | Полигон | `sky_day` | 90…760 | — | `ambient_day.lua` |
    | `night_proving_ground.elvl` | Ночной полигон | `sky_night` | 40…420 | `proving_ground` | `ambient_nature.lua` |
    | `city_block.elvl` | Участок города | `sky_dusk` | 110…900 | — | `ambient_day.lua` |
    | `forest_mountain.elvl` | Лесной-горный ландшафт | `sky_forest` | 55…430 | — | `ambient_day.lua` |
    | `winter_base.elvl` | Военная база | `sky_winter` | 60…460 | — | `ambient_day.lua` |
    | `arab_town.elvl` | Арабский город | `sky_desert` | 105…620 | — | `ambient_day.lua` |
    | `snd_test.elvl` | Тест 3D-звука | `sky_day` | 90…760 | — | `snd_test.lua` |

    `night_proving_ground` — **оверлей** (флаг 3 = ночь + ПНВ, `depends=['proving_ground']`):
    собственных боксов у него 2 (база `proving_ground` — 110), движок накладывает их на базу (см.
    [11](11-devs-formats.md), `applyOverlay`). Полигон получает все 76 оружий на столах-витринах
    на шести столах-витринах (`[-28+col*10, 1.9, 20+(row%4)*1.4]`, по 13 на стол; полка стола 3.6×6.6 м на y=1.42). `bounds` карты считаются
    из её боксов (`level_bounds`). Декор леса/базы — в `DECOS` (деревья, камни, машины).
    `arab_town` — 685 боксов / 23 пропа / ~100 декораций: мечеть, базар, аптека, форт, кафе,
    гараж, четыре дома, канал с тоннелем, 4 спавна; строится хелперами `slab`/`deco_box`/
    `add_house` внутри `level_arab_town()` (периметр, двери-проёмы с перемычками, зубчатые
    парапеты, перегородки). `level_bounds` пропускает узкие высокие боксы (столбы, фонари):
    иначе провод-перетяжка растягивал игровые границы на длину пролёта.
11. **Упаковка `data/assets.epk`** (`ENCPAK1\0`, см. [11](11-devs-formats.md), §1):
    каждая запись сортируется по имени, `zlib.compress(blob, 9)`; если сжатие не меньше
    исходника — `flags = 0` (хранится как есть); имя `char[96]`; `crc32` распакованного;
    смещения считаются от начала файла (`hdr_size = 12 + N*(96+20)`).
    Печатает `packed N resources -> …/assets.epk <байт>` и словарь `levels` со счётчиками
    (число боксов/пропсов/террейн/декор) — эти же счётчики видно в логе загрузки карт.
12. Раскладывает `maps/*.elvl` отдельными файлами в `data/maps/` (рядом с архивом).
    Также `data/scripts/*.lua` и `data/fonts/*.ttf`, `data/art/*` (включая `loading_<карта>.png` — фоны экрана загрузки для всех 7 карт, `mode_survival/mode_tasks/mode_zombies.png` — ПОЛНОЦВЕТНЫЕ фоны баннеров плитки режимов (в покое рисуются серой копией, цвет возвращается под курсором), `tile_specops/tile_campaign/tile_multiplayer.png` — задники плиток сплэша, ч/б + акцент своего типа игры; задники меню `specops_bg/campaign_bg/multiplayer_bg.png` — тоже ч/б + акцент; прежние `icon_*.png` удалены) остаются «россыпью»
    (шрифты и арт — внешние входы, не генерируются).

Ожидаемый вывод (последние строки):

```
sounds built from recordings: 58 / 80        # 58 записей + 22 синтезированных шага step_*
sound-test phrases: 20 (… s total)            # 19 фраз + sndtest_orbit.ews
HRTF: 1982 directions, 48 taps, norm 1.552 (396458 bytes)   # в архиве: 322321 Б
packed 371 resources -> …/data/assets.epk 25783023 bytes
levels: {'proving_ground': (110, 7, 'flat', 526), …}
```

Как получается **100 `.ews`** в архиве: `_catalog()` даёт 80 имён (58 с записями +
22 шага `step_concrete1..4`, `step_metal1..4`, `step_wood1..4`, `step_gravel1..4`,
`step_grass1..3`, `step_snow1..3` — синтез), плюс 20 записей `sndtest_*` (19 фраз
`sndtest_00_front` … `sndtest_18_done` и `sndtest_orbit`) = 100. В игре 18 «реплик направлений» + финальная
(см. [12](12-devs-lua.md), скрипт `snd_test`).

## 2. `tools/sound_src.py` — звуковой каталог

Документирует все источники (CC0): Free Firearm Sound Library (86 кГц/24 бит, поле),
Kenney Impact Sounds, Fantozzi Footsteps, Kenney RPG Audio, «bb - Smol Mechanisms»,
«100 CC0 SFX» — список и лицензии в шапке файла и в `data/CREDITS_sounds.txt`.
`build_catalog()` возвращает словарь `{имя_без_расширения: функция() -> float-сэмплы}`;
`make_ews(samples, rate=44100)` делает из них `ENCEWS1` (zlib PCM). Имена `k` дают
`data/assets.epk`-записи `snd/<k>.ews` (58 имён из `sound_src.py`; см. выше про 100
записей `.ews` в архиве).

## 3. `tools/gen_tex.py`, `meshgen.py`, `gunmodels.py`, `gunparts.py`

- **`gen_tex.py`** — чистая процедурная генерация (без PIL/numpy), детерминированные
  периодические шумы; `Img` (RGBA-буфер), `tex_facade_soviet`, `tex_facade_panel`,
  `tex_plaster`, `tex_roof_tiles`, `tex_corrugated`, `tex_concrete`, `tex_asphalt`,
  `tex_ground_moss`, `tex_ground_grass`, `tex_bark`, `tex_metal_dark`, `tex_glass_dark`,
  `tex_rubber`, `tex_car_paint`, `tex_gun_*`, `tex_skin`, `tex_glove_black`,
  `tex_uniform_urban`, `tex_combat_sleeve`, `tex_sweater_green`, `tex_camo_sleeve`,
  `tex_foliage*`, `tex_sky(kind, w, h, seed)`. Все текстуры тайлятся по обеим осям.
- **`meshgen.py`** — примитивы в формате `.emd`: вершина = `(pos3, normal3, uv2, color3)`,
  вершины идут тройками на треугольник (последовательная таблица индексов).
  Боксы со скосами (chamfer), цилиндры, сферы с деформацией — чтобы пропсы и оружие не
  были «сырыми кубами». Замкнутость проверяется счётом рёбер: `sphere`/`rock` — 0 открытых
  рёбер (полюсные кольца дают веер, `lump=1` на полюсах), `ridge` (горы `mountain_*`)
  закрывается веером-«юбкой» к центру под ободом. Любая правка примитивов — прогнать
  `python3 -c` со счётом рёбер (`Counter` по квантованным концам), 1 ребро = дыра.
- **`gunmodels.py`** — **76 оружий**, у каждого собственный меш и собственные точки
  крепления (`mounts` из `weapons.lua` генерируются отсюда); `vmodel_emd(wname, wcls, row)`
  возвращает (сабмеши, якоря, риг) для вида от первого лица (кости + клипы
  idle/fire/reload/melee/draw/inspect), `weapon_emd` — мир-версию; `arms_emd(skin)` — руки
  (кости `hand_r`/`hand_l`); `attach_emd(name, cat, ub)` — 38 модулей (оптики — настоящие
  трубки/рамки с линзами). Пространство оружия: `+X` вправо, `+Y` вверх, `-Z` вперёд (дуло
  в `-Z`), начало — центр ствольной коробки, метры.
- **`gunparts.py`** — библиотека деталей v2: `Mesh`-аккумулятор раскладывает треугольники
  по «банкам» материалов (сталь, воронение, полимер, tan-полимер, орех, камуфляж, резина);
  каждый банк = сабмеш `.emd` со своей текстурой.
- **`pngutil.py`** — `read_png`/`write_png`/`resize_rgba` (8-бит RGB/RGBA) — чтобы
  инструменты работали без PIL. `resize_rgba` — **билинейный** ресемплинг с предвычисленными
  весами по столбцам/строкам (раньше был nearest: 512→256 терял 3 из 4 пикселей, и скалы
  террейна `cliff_rock`/`forest_ground` читались как цветные квадраты).

## 4. `tools/hrtf_pack.py` — упаковка HRTF

Вход: `tools/hrtf_sadie_ku100.mhr` — `MinPHR03` (OpenAL Soft «Default HRTF», набор SADIE II,
KU100, University of York, Apache-2.0). Инструмент: читает лево-канальные HRIR (правое ухо —
зеркальный азимут), пересемплирует 48 → **44.1 кГц** 4-точечной кубической интерполяцией,
обрезает до **48 тэпов** (>99.5 % энергии), квантует в `int16` с общим масштабом
(`coefScale`), пишет задержки ушей как дробные сэмплы 44.1 кГц и компенсационный
`normGain` (равная громкость с панорамным путём). Выход `data/hrtf/sadie_ku100.ehrf` —
формат в [11](11-devs-formats.md) §7; `build_blob()` возвращает (байты, словарь
`total/taps/norm_gain/…`). Запуск отдельно:
`python3 tools/hrtf_pack.py` (пишет `data/hrtf/sadie_ku100.ehrf`).
Нужен `numpy` (в `make_assets.py` импорт обёрнут в `try/except`: без numpy HRTF не
собирается, а микшер уходит на панорамный путь — игра при этом работает).

## 5. `tools/sndtest_tts.py` — фразы для `snd_test`

Вход: `data/snd/tts/p01.wav … p10.wav` (нейро-TTS, 22.05 кГц моно). Таблица `PHRASES` —
19 пар (slug, файл-дубль, индекс фразы в дубле):
`sndtest_00_front` («Спереди»), `01_front_right`, `02_right`, `03_right_up`, `04_right_down`,
`05_right_back`, `06_back`, `07_left_back`, `08_left`, `09_left_up`, `10_left_down`,
`11_left_front`, `12_front_up`, `13_front_down`, `14_back_up`, `15_back_down`, `16_up`,
`17_down`, `18_done` («Тест завершён»).
Нарезка по тишине, обрезка `LEAD_IN = 0.03 с` до атаки и `TAIL_OUT = 0.12 с` после,
нормализация RMS к `TARGET_RMS = 0.16` (−16 дБFS), кодирование в `.ews` 22.05 кГц моно.
Здесь же синтезируется `sndtest_orbit.ews` — 6 гармоник, каждая за 2 с делает целое число
периодов (бесшовный луп). Запуск отдельно: `python3 tools/sndtest_tts.py --loose data` —
пишет `data/snd/sndtest_*.ews` россыпью.

## 5b. `data/art/mode_{survival,tasks,zombies}.png` — фоны баннеров плитки режимов

Три PNG 1024×144 для строк плитки «ВЫБЕРИТЕ РЕЖИМ ИГРЫ»: выживание (солдат на крыше над
разрушенным арабским городом, вертолёты, ч/б), оперативные задачи (ночной рейд: двое с
ПНВ в горящем городе, прожекторы) и зомби (карантин: толпа в тумане между брошенными
машинами). Исходники — ИИ-генерация 1568×672 в стилистике фонов главного меню
(`data/shots/gen2_mode_*.png`, каталог в `.gitignore`), из них `convert -crop 1568x220`
по центру замысла и `-resize 1024x144!` (пропорции полосы 7.1:1, без искажения по
вертикали). Кода-генератора в репозитории нет. Файлы читает `Menus::init`
(`loadArt("mode_*.png")`), `renderModePlate` рисует их целиком во всю строку; если файла
нет — баннер откатывается на обрезанный кусок фона меню.

## 6. `tools/make_icon.py`, `encombat.rc`

`make_icon.py` рисует иконку (оливковая плашка, компас, оранжевая стрелка на север — как
на миникарте) и пишет `data/art/icon.png` (256×256), `data/art/encombat.ico`
(16/32/48/64/128/256), `icon_16.png`, `icon_32.png`. `encombat.rc` — иконка + `VERSIONINFO`
1.9.461.2082 (компилируется `zig rc` в `build_win64.sh`, результат — `build-win64/encombat.res`).

## 7. Кросс-сборка Windows x64 (`tools/build_win64.sh`)

Требуется `zig` (`ZIG=/path/to/zig`). Цели `x86_64-windows-gnu`:

- C: `miniz.c`, `miniz_tdef.c`, `miniz_tinfl.c` → `zig cc`;
- Lua: `third_party/lua/onelua.cpp` с `-DLUA_LIB`;
- GL-загрузчик: `third_party/gl_api.cpp` (WGL `wglGetProcAddress`);
- все `src/core/*.cpp`, затем `main.cpp`, `app_main.cpp`, `server_main.cpp`;
- `zig rc tools/encombat.rc build-win64/encombat.res` (если нет `data/art/encombat.ico` —
  предупреждение и сборка без иконки);
- линковка: клиент — `-mwindows -Wl,--subsystem,windows` (без консольного окна), библиотеки
  `user32 gdi32 opengl32 ws2_32 shell32 winmm`; сервер — без `-mwindows` и без `app_main.o`.
  Выход: `build-win64/encombat.exe`, `build-win64/encombat_server.exe`.

## 8. Упаковка (`tools/package_win64.py`)

`dist/encombat-win64.zip` (deflate 9): `encombat-win64/encombat.exe`,
`encombat-win64/encombat_server.exe`, каталог `data/` (из него берутся `assets.epk`,
`CREDITS_sounds.txt`, `art/`, `fonts/`, `maps/`, `scripts/`, `music/` — если есть),
а также текстовые `README.txt` (справка по ключам командной строки, клавишам,
рендерерам и `[input] sensitivity`), `run.bat` (`start "" "encombat.exe" --data data %*` —
без висящего cmd-окна), `server.bat`. Печатает `wrote … <байт>`.

## 9. Внешние зависимости (`third_party/`)

| Каталог/файл | Что это |
|---|---|
| `glm` | математика (vec/mat/quat) |
| `lua/onelua.cpp` | Lua 5.4.7 одним файлом (сборка через `-DLUA_LIB`) |
| `miniz*.c` | deflate/zlib (архив `.epk`, `.etx`, `.ews`) |
| `minimp3` | декодер mp3 (музыка меню) |
| `stb_image*`, `stb_truetype`, `stb_image_write` | PNG/декод текстур, шрифты, скриншоты PNG |
| `gl_headless/`, `gl_api.cpp`, `gl_stub.cpp` | заголовки GL и загрузчик (Linux — заглушки/EGL-подобный путь, Windows — WGL) |

## 10. Что проверить после правки инструментов

1. `python3 tools/make_assets.py --out data` — должен закончиться `packed 371 resources`,
   `weapons defined: 76` (ассерт), без `missing texture source`.
2. `git status data/` — перегенерированный `assets.epk` ~20.9 МБ и `maps/*.elvl`; если
   менялись только тексты — не перегенерируйте архив зря (см. `git checkout -- data`).
3. `make test` → `573/573 checks passed` (в частности `load map snd_test`, HRTF, оружие,
   модели, уровни — все опираются на содержимое архива).
