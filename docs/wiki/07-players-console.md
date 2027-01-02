# 07 — Консоль: команды и cvar-ы (игроку)
## Открытие и работа с консолью

| Действие | Клавиша |
|---|---|
| Открыть/закрыть полную консоль | `~` (тильда/ё) |
| Верхняя полоса-строка (strip) | `Shift+~` |
| Закрыть | `Esc` |
| Выполнить | `Enter` (в strip-режиме после выполнения закрывается) |

Редактор строки: `←/→` — каретка (UTF-8), `Ctrl+←/→` — по словам, `Home/End`, `Del`,
`Backspace`, `Shift+стрелки` — выделение, `Ctrl+A` — выделить всё, `Ctrl+C/V/X` —
копировать/вставить/вырезать, `↑/↓` — история, `Tab` — автодополнение (команды, cvar-ы,
аргументы; повторный `Tab` перебирает варианты). Длинная строка прокручивается, каретка
всегда видна.

Мышь: клик по строке ввода ставит каретку; перетаскивание в строке выделяет текст;
перетаскивание по журналу выделяет строки (копия — `Ctrl+C`); ПКМ копирует выделение или
слово под курсором; колесо и `PgUp/PgDn` — прокрутка журнала (бейдж «↑ N стр»).

Цвета: команда — светлая, вывод — зелёная, предупреждение — жёлтая, ошибка — красная,
системное/инфо — голубая, отладка — серая, успех — ярко-зелёная. Строки журнала движка
получают бейдж источника `[CLI]` (голубой) / `[SRV]` (оранжевый) и метку категории
`[net]`, `[world]`, `[render]`, `[game]`… `cl_consolecolor 0` / `cl_consolefilter 1` —
менять цвета и скрывать DEBUG/TRACE.

Синтаксис: `;` разделяет команды в одной строке; кавычки группируют слова
(`give "AK-M82" "sup_tac1,prism_4x"`). Cvar-ы читаются/пишутся прямо: `sv_gravity`,
`sv_gravity 500`, `sv_gravity +` / `-`; значения clamp-ятся по диапазону. `alias name cmd...`,
`bind key cmd...` (таблица привязок общая с `bind_list`/`unbind`/`unbindall`).
`exec file.cfg` выполняет файл построчно; есть и команда `config` (see ниже).

## Все 258 команд

Формат: `имя` — описание (из справки движка).

### Базовые и навигация

- `help` — help [cmd] — список команд или справка по команде
- `search` — search <текст> — поиск по командам и cvar-ам
- `find` — find <текст> — синоним search
- `version` — version — версия сборки
- `clear` — clear — очистить вывод консоли
- `cls` — cls — синоним clear
- `quit` — quit — выход
- `exit` — exit — выход
- `echo` — echo <текст> — вывести текст в консоль
- `wait` — wait <секунды> — пауза (для скриптов)
- `status` — status — состояние игры/сервера
- `whoami` — whoami — что за процесс (клиент/сервер)
- `commands` — commands — число зарегистрированных команд и cvar-ов
- `history` — history [n] — последние команды из истории
- `repeat` — repeat <n> <cmd...> — выполнить команду n раз
- `nick` — nick [name] — задать/показать ник
- `color` — color [r g b] — цвет игрока/модели (0..1) или показать
- `time` — time — игровое время и реальное время с момента старта
- `timestamp` — timestamp — текущее системное время (локальное)
- `uptime` — uptime — сколько секунд идёт сессия
- `sleep` — sleep <sec> — приостановить обработку скриптов (виртуально)
### Карты и режимы

- `maps` — maps — список карт
- `map` — map <name> — загрузить уровень
- `restart` — restart — перезапустить текущую карту
- `menu` — menu <splash\|specops\|campaign\|multiplayer>
- `leave` — leave — выйти с карты в меню (мир выгружается, звук карты стихает)
- `map_list` — map_list — список доступных карт
- `map_info` — map_info — информация о текущей карте
### Оружие, боезапас, модули

- `give` — give <weapon> [attachment,attachment...] — выдать оружие
- `weapons` — weapons [class] — список оружия
- `attachments` — attachments [weapon] — список модулей
- `attach` — attach <attachment> — навесить модуль на активное оружие
- `detach` — detach <attachment\|all> — снять модуль
- `module` — module [reload] — переключить триггер на подствольный модуль (клавиша 3) / перезарядить его
- `ammo` — ammo [count] — боезапас (включая отдельные пулы подствольных модулей)
- `ammo_reserve` — ammo_reserve <ammo\|all> <n> — задать запас патронов по типу
- `ammo_fill` — ammo_fill — пополнить запас всех патронов
- `ammo_dump` — ammo_dump — сбросить запас патронов в ноль
- `ammo_set` — ammo_set <type> <n> — задать запас конкретного типа
- `switch` — switch — сменить оружие в руках (как клавиши 1 и 2), старое остаётся в слоте
- `switchdrop` — switchdrop — выбросить текущее оружие и взять другое (как старая клавиша 1/2)
- `drop` — drop — бросить текущее оружие как предмет
- `reload` — reload — перезарядка
- `fire_mode` — fire_mode — показать режим огня текущего оружия
- `burst` — burst [n] — выстрелить очередью (по умолчанию 3)
- `shot` — shot — один выстрел из текущего оружия
- `melee` — melee — удар прикладом/ножом
- `throw_frag` — throw_frag — бросить осколочную гранату
- `throw_flash` — throw_flash — бросить светошумовую
- `underbarrel` — underbarrel — переключить подствольный модуль
- `weapon_info` — weapon_info — подробности текущего оружия
- `weapon_next` — weapon_next — следующее оружие в руках
- `weapon_clear` — weapon_clear — убрать всё оружие из рук
- `autoreload` — autoreload — переключить автоперезарядку
### Игрок: стойки, перемещение, состояние

- `stance` — stance <stand\|crouch\|prone>
- `stance_toggle` — stance_toggle — переключить стойку (стоя/присед)
- `prone` — prone — лечь
- `crouch` — crouch — присесть
- `stand` — stand — встать
- `god` — god — бессмертие (требует sv_cheats 1)
- `notarget` — notarget — выключить реакцию ИИ/мишеней
- `hurt` — hurt [amount] — нанести себе урон
- `heal` — heal — восстановить здоровье
- `pos` — pos — координаты игрока
- `setpos` — setpos <x> <y> <z> — переместить игрока
- `teleport` — teleport <x> <y> <z>
- `tp` — tp <x> <y> <z>
- `setang` — setang <yaw> <pitch> — задать углы обзора (градусы)
- `getpos` — getpos — позиция и углы одной строкой
- `health` — health [n] — здоровье (без аргумента показать)
- `maxhealth` — maxhealth [n] — максимальное здоровье
- `stamina` — stamina [f] — запас сил 0..1
- `speed` — speed <factor> — множитель скорости бега (1 = норма)
- `noclipspeed` — noclip_speed [n] — скорость полёта в noclip (синоним noclip_speed)
- `noclip_speed` — noclip_speed <n> — скорость полёта в noclip
- `fov` — fov [deg] — угол обзора
- `sensitivity` — sensitivity [0.1..5] — чувствительность мыши
- `sensitivity_cmd` — sensitivity_cmd [v] — чувствительность мыши
- `thirdperson` — thirdperson — переключить вид от третьего лица (камера отодвинута)
- `autojump` — autojump — автопрыжок при удержании Space
- `bunny` — bunny — прыжок с сохранением импульса (bhop)
- `freeze` — freeze — заморозить игрока (движение заблокировано)
- `unfreeze` — unfreeze — снять заморозку
- `kill` — kill — убить игрока
- `respawn` — respawn — возродить на точке спавна
- `eyeheight` — eyeheight — текущая высота глаз
- `velocity` — velocity — вектор скорости игрока
- `grounded` — grounded — стоит ли игрок на земле
- `look_at` — look_at <x> <y> <z> — повернуть взгляд на точку
- `hold_breath` — hold_breath — задержать дыхание (обнулить разброс на 3 с)
- `crouch_h` — crouch_h — высота капсулы в текущей стойке
- `teleport_to` — teleport_to <x> <z> — телепорт на координаты с поиском пола
- `respawn_all` — respawn_all — сбросить мишени и подобрать оружие на карте
- `relocate_props` — relocate_props — вернуть динамические тела на их исходные места (домашние позиции)
- `noclip` — noclip — полёт (W/S — по взгляду, Space — вверх, Ctrl — вниз, Shift — ускорение; требует sv_cheats 1)
- `nvg` — nvg [0\|1] — прибор ночного видения
- `nightvision` — nightvision — переключить ПНВ
- `nvg_gain` — nvg_gain [v] — усиление ПНВ (0.5..3)
- `frag` — frag [n] — гранаты
- `flash` — flash [n] — светошумовые
- `wind` — wind <x> <y> <z> — ветер для баллистики
- `gravity` — gravity <y> — гравитация
- `sprint_toggle` — sprint_toggle — переключить спринт (по умолчанию Shift)
### Мир, эффекты, цели, свет

- `spawn` — spawn <prop\|weapon\|smoke\|fire\|explosion\|grenade> ... — тестовый спавн
- `fx` — fx <count> <smoke\|fire\|spark\|explosion> — эффекты
- `clear_decals` — clear_decals — стереть следы пуль
- `clear_fx` — clear_fx — стереть частицы и экранные эффекты
- `ent_list` — ent_list — список физических тел
- `ent_count` — ent_count — счётчики сущностей
- `ent_clear` — ent_clear [bodies\|projectiles\|all] — очистить динамические сущности
- `impulse` — impulse <n> — импульс (сгенерировать эффект)
- `targets` — targets — счётчик мишеней
- `targets_reset` — targets_reset — сбросить прогресс по мишеням
- `trace` — trace [x y z] — луч от глаз по взгляду
- `lights_count` — lights_count — сколько источников света в кадре
- `lights_clear` — lights_clear — убрать динамические источники света
- `light_add` — light_add [r] — добавить лампу перед игроком (радиус r, по умолчанию 16)
- `light_attach` — light_attach — прикрепить движущийся свет к игроку (фонарь-маяк)
- `shadow_toggle` — shadow_toggle — включить/выключить спроецированные тени солнца
- `lightdir` — lightdir [x y z] — направление света (к солнцу) или показать текущее
- `lightscale` — lightscale [v] — общий множитель освещения (день=1, ночь=0.22)
- `flash_light` — flash_light — включить/выключить фонарь (точечный источник у камеры)
- `fw` — fw — сбросить настройки видео
### Физика (phys_*)

- `physinfo` — physinfo — сводка по физическому миру и игроку
- `phys_dump` — phys_dump — список динамических тел (позиция, скорость, сон)
- `phys_clear` — phys_clear — убрать все динамические тела
- `phys_wake` — phys_wake — разбудить все спящие тела
- `phys_kick` — phys_kick [force] — толкнуть ближайшие динамические тела
- `phys_rain` — phys_rain [n] — сбросить n тел (по умолчанию 8) сверху
- `phys_step_quality` — phys_step_quality [n] — число подшагов физики (1..8, 0 = авто)
- `phys_timescale` — phys_timescale [s] — масштаб времени физики
- `phys_gravity` — phys_gravity [g] — гравитация мира в м/с²
- `phys_jump` — phys_jump [v] — скорость прыжка в м/с
- `phys_playergravity` — phys_playergravity [g] — гравитация игрока (м/с²)
- `phys_friction` — phys_friction [m] — множитель трения (0..2)
- `phys_airspeed` — phys_airspeed [v] — сопротивление воздуха (0..200)
- `phys_stepheight` — phys_stepheight [m] — максимальная высота шага на ступеньку
- `phys_runspeed` — phys_runspeed [v] — скорость бега (м/с)
- `phys_sprintspeed` — phys_sprintspeed [v] — скорость спринта (м/с)
- `phys_accel` — phys_accel [v] — ускорение на земле
- `phys_airaccel` — phys_airaccel [v] — ускорение в воздухе
- `phys_aircontrol` — phys_aircontrol [v] — управление в воздухе
- `phys_playerfriction` — phys_playerfriction [v] — сцепление игрока с землёй
- `phys_slideslope` — phys_slideslope [v] — скольжение по крутым склонам
- `phys_box` — phys_box [sx sy sz] — поставить ящик перед игроком (динамическое тело)
- `phys_sphere` — phys_sphere [r] — бросить шар перед игроком
- `phys_cyl` — phys_cyl [r] [h] — поставить цилиндр перед игроком
- `phys_cone` — phys_cone [n] — конус из тел (пирамида) перед игроком
- `phys_wind` — phys_wind [x y z] — ветер для баллистики (синоним wind)
### Звук и DSP

- `sound` — sound <name> — проиграть звук (например sound snd/rifle_556.ews)
- `sound_at` — sound_at <name> <x> <y> <z> — проиграть звук в точке мира (3D)
- `audio_status` — audio_status — состояние звукового движка
- `dsp_status` — dsp_status — состояние DSP-цепочек (master/global/правила/голоса)
- `dsp_types` — dsp_types — список типов эффектов с параметрами (имя по умолчанию мин..макс)
- `dsp_presets` — dsp_presets — список встроенных DSP-пресетов
- `dsp_preset_help` — dsp_preset_help <preset> — из чего собран пресет (spec и описание)
- `dsp` — dsp <target> <preset\|spec> — задать DSP-цепочку (target: master \| global \| voice:<id> \| sound:<name>); без значения — показать
- `dsp_master` — dsp_master [preset\|spec\|off] — DSP-цепочка на мастере (весь микс)
- `dsp_global` — dsp_global [preset\|spec\|off] — DSP-цепочка, копируемая каждому голосу без своей
- `dsp_voice` — dsp_voice <id> [preset\|spec\|off] — DSP-цепочка на конкретном голосе
- `dsp_sound` — dsp_sound <sound> [preset\|spec\|off] — правило: все голоса звука получают цепочку при старте
- `dsp_preset` — dsp_preset <preset> [target] — применить встроенный пресет (target по умолчанию master)
- `dsp_clear` — dsp_clear [target\|all] — снять DSP-цепочку (без аргумента — все)
- `dsp_rules` — dsp_rules — правила sound:* и память DSP-буферов
- `audio_probe` — audio_probe <x> <y> <z> — показать 3D-параметры (громкость/панорама/ITD/допплер/задержка) для точки
- `music` — music <name\|off> — включить/выключить музыку (mus_menu_main, mus_menu_so, mus_menu_mp, mus_menu_sp)
- `stopsound` — stopsound — остановить все звуки
- `sounds` — sounds — список звуков
- `dump_audio` — dump_audio <path.wav> — смикшировать звук в WAV
- `volume` — volume [0..2] — громкость
- `music_volume` — music_volume [0..2] — громкость музыки
- `sfx_volume` — sfx_volume [0..2] — громкость эффектов
- `music_pause` — music_pause — пауза текущей музыки
- `sound_list` — sound_list [prefix] — список звуков в архиве
- `sound_pitch` — sound_pitch [v] — множитель высоты тона звуковых эффектов
- `sound_at_me` — sound_at_me <name> — проиграть звук на позиции игрока
- `ambient` — ambient [0\|1] — фоновые звуки/эмбиент
- `env_status` — env_status — акустическое окружение слушателя: зона (`open`/`corridor`/`room`/`hall`), wet (доля реверба), утечка уличного фона через проёмы (`leak`), панорама утечки (`leakPan`), потолок, доля открытого неба (`open`), глубина помещения (`depth`) и значение `snd_env`
### Lua-скрипты

- `lua` — lua <code> — выполнить Lua
- `script` — script <path.lua> — загрузить Lua-файл
- `hooks` — hooks — список Lua-хуков
### Ресурсы и статистика

- `stats` — stats — статистика ресурсов
- `dump_assets` — dump_assets — список ресурсов из архива
- `dump_assets_all` — dump_assets_all — все ресурсы архива
### Рендер, видео, HUD, ввод

- `screenshot` — screenshot [path.png] — скриншот (по умолчанию в fs_shots)
- `r_fov` — r_fov <degrees> — угол обзора (синоним cl_fov)
- `r_fullscreen` — r_fullscreen [0\|1] — полноэкранный режим
- `r_borderless` — r_borderless — безрамочное окно
- `r_windowed` — r_windowed — оконный режим
- `renderer` — renderer [auto\|gl\|software] — выбрать рендерер (вступает в силу после перезапуска)
- `r_apply` — r_apply — применить настройки видео
- `r_res` — r_res <w> <h> — разрешение окна
- `r_stats` — r_stats — статистика рендера за кадр
- `r_texlist` — r_texlist — загруженные текстуры
- `r_models` — r_models — загруженные модели
- `fps` — fps — показать/скрыть FPS
- `crosshair` — crosshair — переключить прицел
- `vignette` — vignette [v] — сила виньетки 0..1
- `gamma` — gamma [v] — гамма-коррекция (0.8..2.5)
- `drawdistance` — drawdistance [m] — дальность прорисовки
- `quality` — quality [0..3] — качество графики
- `zoom` — zoom [f] — зум камеры 0.3..4
- `wireframe` — wireframe — переключить каркасный режим (r_wireframe)
- `showmodels` — showmodels [0\|1] — показать/скрыть модели
- `showfps` — showfps — переключить счётчик FPS
- `showpos` — showpos — переключить показ позиции
- `showtime` — showtime — переключить показ времени
- `hud` — hud — переключить HUD
- `hudscale` — hudscale [v] — масштаб HUD 0.5..2
- `debug_fps` — debug_fps — показать FPS и нагрузку рендера
### Логи

- `logfile` — logfile — путь к файлу журнала
- `log_stats` — log_stats — статистика журнала (ошибки/предупреждения)
- `log_level` — log_level [debug\|info\|warn\|error] — порог журнала
- `log_dump` — log_dump [n] — последние N строк журнала (по умолчанию 30)
- `log_console` — log_console <категория> — вывести строки журнала категории
- `log_filter` — log_filter [категория] — фильтр вывода журнала в консоли
### Сеть

- `sv_start` — sv_start [port] — запустить сервер (по умолчанию sv_port)
- `sv_stop` — sv_stop — остановить сервер
- `sv_status` — sv_status — статус сервера
- `sv_map` — sv_map [name] — карта сервера (см. sv_status)
- `connect` — connect <ip> [port] — подключиться к LAN-серверу
- `disconnect` — disconnect — отключиться
- `net_status` — net_status — состояние сетевого клиента
- `net_send` — net_send <команда> — отправить команду серверу
- `net_ping` — net_ping — отправить ping на сервер
- `lan_status` — lan_status — состояние сети (локальная сессия)
- `ping_me` — ping_me — локальный пинг (0 мс)
### Консоль: конфиг, привязки, cvar-ы

- `exec` — exec <file.cfg> — выполнить файл консольных команд
- `alias` — alias <name> [command...] — создать/показать/удалить псевдоним
- `unalias` — unalias <name> — удалить псевдоним
- `bind` — bind <key> [command...] — привязать клавишу к команде (показывается в bind_list)
- `unbind` — unbind <key> — снять привязку клавиши
- `bind_list` — bind_list — список привязок клавиш
- `unbindall` — unbindall — снять все привязки
- `cvarlist` — cvarlist [фильтр] — список всех cvar-ов со значениями
- `set` — set <name> <value> — установить cvar
- `unset` — unset <name> — сбросить cvar к значению по умолчанию
- `toggle` — toggle <cvar> [default] — переключить 0/1 или сбросить cvar к значению по умолчанию
- `cvar_get` — cvar_get <name> — значение cvar
- `cvar_inc` — cvar_inc <name> [step] — увеличить числовой cvar
- `cvar_dec` — cvar_dec <name> [step] — уменьшить числовой cvar
- `config` — config [show\|save] — показать/сохранить config.ini
### Демо

- `rec` — rec [on\|off\|имя] — запись демо (поза игрока 30 Гц в data/demos/*.edm)
- `demo_list` — demo_list — список записанных демо (data/demos)
- `demo_play` — demo_play <имя> — воспроизвести демо (при необходимости загружает карту)
- `demo_stop` — demo_stop — остановить воспроизведение/запись демо
### Математика и скриптовые хелперы

- `sin` — sin <deg> — синус угла в градусах
- `cos` — cos <deg> — косинус угла в градусах
- `tan` — tan <deg> — тангенс угла в градусах
- `sqrt` — sqrt <x> — квадратный корень
- `abs` — abs <x> — модуль числа
- `min` — min <a> <b> — минимум
- `max` — max <a> <b> — максимум
- `clamp` — clamp <x> <lo> <hi> — ограничить значение
- `lerp` — lerp <a> <b> <t> — линейная интерполяция
- `rand` — rand [lo] [hi] — случайное число

Итого: **258** команд в сессии: **257** уникальных имён из `commands.cpp` (там 258 регистраций — `drop` объявлена дважды, остаётся последняя) + `lua_version`, которую регистрирует `data/scripts/init.lua` через `register_command`. В логе старта: `registered 258 commands and 109 cvars`, в консоли `commands` → `commands=258 cvars=109`.

## Все 109 cvar-ов

| Cvar | По умолчанию | Описание |
|---|---|---|
| `r_fov` | `угол обзора по умолчанию` | 75 |
| `r_fullscreen` | `полноэкранный режим (0/1)` | 0 |
| `r_vsync` | `вертикальная синхронизация (0/1)` | 1 |
| `r_drawdistance` | `дальность прорисовки (м)` | 650 |
| `r_quality` | `качество графики (0..3)` | 2 |
| `r_software` | `программный рендерер (0/1)` | 0 |
| `r_showfps` | `показывать FPS (0/1)` | 0 |
| `r_nightvision` | `ночное видение (0/1)` | 0 |
| `r_vignette` | `сила виньетки 0..1` | 0.0 |
| `r_zoom` | `зум камеры 0.3..4` | 1.0 |
| `cl_fov` | `угол обзора клиента` | 75 |
| `cl_sensitivity` | `чувствительность мыши` | 1.0 |
| `cl_crosshair` | `прицел (0/1)` | 1 |
| `cl_showpos` | `показывать позицию (0/1)` | 0 |
| `cl_showtime` | `показывать время сессии (0/1)` | 0 |
| `cl_autoreload` | `автоперезарядка (0/1)` | 0 |
| `cl_sprinttoggle` | `спринт по нажатию (0/1)` | 0 |
| `cl_thirdperson` | `вид от третьего лица (0/1)` | 0 |
| `cl_hud` | `показ HUD (0/1)` | 1 |
| `cl_hudscale` | `масштаб HUD 0.5..2` | 1.0 |
| `cl_freeze` | `заморозить игрока (0/1)` | 0 |
| `phys_autojump` | `автопрыжок при удержании Space (0/1)` | 0 |
| `r_gamma` | `гамма-коррекция 0.8..2.5` | 1.0 |
| `r_wireframe` | `каркасный режим (0/1)` | 0 |
| `r_nvg_gain` | `усиление ПНВ 0.5..3` | 1.0 |
| `snd_pitch` | `множитель тона 0.5..2` | 1.0 |
| `snd_sfxvolume` | `громкость эффектов 0..2` | 1.0 |
| `snd_ambient` | `эмбиент (0/1)` | 1 |
| `snd_env` | `DSP окружения: реверб помещения и уличный фон через проёмы (0/1)` | 1 |
| `r_shadows` | `спроецированные тени солнца (0/1)` | 1 |
| `r_models` | `рисовать модели (0/1)` | 1 |
| `cl_teamchat` | `командный чат (0/1)` | 0 |
| `cl_consolecolor` | `цвета консоли по уровню (0/1)` | 1 |
| `cl_consolefilter` | `фильтр консоли по категории (0/1)` | 0 |
| `cl_fovscale` | `масштаб FOV` | 1.0 |
| `sv_port` | `порт сервера` | 27015 |
| `sv_maxclients` | `максимум клиентов` | 16 |
| `sv_gravity` | `гравитация сервера (усл. ед.)` | 800 |
| `sv_cheats` | `разрешить читы (0/1)` | 1 |
| `sv_friendlyfire` | `огонь по своим (0/1)` | 0 |
| `sv_timelimit` | `лимит времени матча (мин)` | 20 |
| `sv_fraglimit` | `лимит фрагов` | 30 |
| `sv_lan` | `LAN-режим (0/1)` | 1 |
| `sv_allowconsole` | `разрешить удалённую консоль (0/1)` | 1 |
| `sv_map` | `карта по умолчанию` | proving_ground |
| `sv_bots` | `число ботов` | 0 |
| `bot_stop` | `остановить ботов (0/1)` | 0 |
| `bot_difficulty` | `сложность ботов (0..3)` | 1 |
| `bot_quota` | `квота ботов` | 0 |
| `bot_freeze` | `заморозить ботов (0/1)` | 0 |
| `bot_prefix` | `префикс имён ботов` | Bot |
| `phys_gravity` | `гравитация мира (м/с²)` | 9.81 |
| `phys_timescale` | `масштаб времени физики` | 1.0 |
| `phys_friction` | `трение (множитель)` | 0.8 |
| `phys_airspeed` | `сопротивление воздуха` | 30 |
| `phys_substeps` | `подшаги физики (0 = авто по dt)` | 0 |
| `phys_playergravity` | `гравитация игрока (м/с²)` | 15.0 |
| `phys_jump` | `скорость прыжка (м/с)` | 5.4 |
| `phys_runspeed` | `скорость бега (м/с)` | 4.8 |
| `phys_sprintspeed` | `скорость спринта (м/с)` | 7.2 |
| `phys_crouchspeed` | `скорость на кортах (м/с)` | 3.0 |
| `phys_pronespeed` | `скорость лёжа (м/с)` | 1.5 |
| `phys_accel` | `ускорение на земле` | 12 |
| `phys_airaccel` | `ускорение в воздухе` | 3 |
| `phys_playerfriction` | `сцепление с землёй` | 1.0 |
| `phys_aircontrol` | `управление в воздухе` | 1.0 |
| `phys_stepheight` | `высота шага на ступеньку (м)` | 0.45 |
| `phys_slideslope` | `скольжение по крутым склонам` | 1.0 |
| `net_rate` | `частота обновления (Гц)` | 30 |
| `net_maxpacket` | `макс. размер пакета (байт)` | 1400 |
| `net_timeout` | `таймаут соединения (с)` | 10 |
| `net_interp` | `интерполяция (0/1)` | 1 |
| `net_compress` | `сжатие пакетов (0/1)` | 1 |
| `ai_thinkrate` | `частота мышления ИИ (Гц)` | 10 |
| `ai_accuracy` | `точность ИИ 0..1` | 0.6 |
| `ai_aggression` | `агрессия ИИ 0..1` | 0.5 |
| `ai_visionrange` | `дальность зрения ИИ (м)` | 60 |
| `fx_maxparticles` | `максимум частиц` | 2000 |
| `fx_tracer` | `трассеры (0/1)` | 1 |
| `fx_muzzlelight` | `вспышка от дула (0/1)` | 1 |
| `fx_decal_life` | `время жизни следов (с)` | 30 |
| `fx_explosionscale` | `масштаб взрывов` | 1.0 |
| `mat_fullbright` | `полная яркость (0/1)` | 0 |
| `mat_bumpmap` | `рельеф (0/1)` | 1 |
| `mat_picmip` | `понижение текстур 0..3` | 0 |
| `mat_fog` | `туман (0/1)` | 1 |
| `fs_assets` | `файл ассетов (относительно каталога данных)` | assets.epk |
| `fs_logfile` | `файл журнала` | encombat.log |
| `fs_shots` | `каталог скриншотов` | shots |
| `snd_volume` | `громкость 0..1` | 1.0 |
| `snd_musicvolume` | `громкость музыки 0..1` | 0.5 |
| `snd_mute` | `выключить звук (0/1)` | 0 |
| `snd_channels` | `максимум голосов` | 64 |
| `snd_3d` | `3D-звук (0/1)` | 1 |
| `snd_hrtf` | `бинауральный HRTF: измеренные HRIR вместо панорамы (0/1)` | 1 |
| `snd_doppler` | `эффект Доплера (0/1)` | 1 |
| `snd_occlusion` | `окклюзия звука стенами (0/1)` | 1 |
| `snd_speed_of_sound` | `задержка звука на скорости 343 м/с (0/1)` | 1 |
| `snd_dsp` | `обработка звука DSP-цепочками (0/1)` | 1 |
| `snd_dsp_master` | `DSP-цепочка мастера (пресет или spec; пусто = сухой микс)` |  |
| `snd_dsp_global` | `DSP-цепочка всех голосов (пресет или spec; пусто = нет)` |  |
| `developer` | `режим разработчика (0/1)` | 1 |
| `debug` | `отладка (0/1)` | 0 |
| `showfps` | `показывать FPS (0/1)` | 0 |
| `testmode` | `тестовый режим (0/1)` | 0 |
| `coop` | `кооператив (0/1)` | 0 |
| `in_developer` | `отладочные сообщения ввода (0/1)` | 1 |
| `input_sensitivity` | `чувствительность ввода` | 1.0 |
| `sensitivity` | `чувствительность мыши (дубль cl_sensitivity)` | 1.0 |

> **Что реально подключено к движку** (проверено тестами): `mat_fog`/`mat_bumpmap`/`mat_picmip`/
> `mat_fullbright` → рендерер; `fx_tracer` → трассеры; `r_vsync` → интервал GL-обмена и
> пейсер 60 Гц для софт-рендера; `r_software`/`fs_assets`/`fs_logfile` → сохраняются в
> `config.ini` и применяются при следующем запуске; `developer` → уровень журнала;
> `in_developer` → отладочный лог движений мыши (батчами по 250 мс);
> `cl_consolefilter` → скрывает DEBUG/TRACE в консоли; `net_rate` → период серверной
> рассылки состояний; `net_maxpacket`/`sv_maxclients`/`net_timeout` → ограничения сервера;
> `sv_cheats` → блокировка `god`/`noclip` при 0; `input_sensitivity` ↔ `cl_sensitivity` ↔
> `sensitivity` → одна чувствительность.
> **Не подключены** (нет подсистем): `bot_*`, `ai_*`, `sv_bots/fraglimit/timelimit/
> friendlyfire/lan/allowconsole`, `coop`, `cl_teamchat`, `net_interp`, `net_compress`,
> `testmode`. Их можно читать/писать в консоли, но эффекта они не дают.

## Полезные шпаргалки

**Загрузить карту и выдать всё сразу**

```
map proving_ground; give "AK-M82" "sup_tac1,prism_4x,ext_2,grip_vert,ub_gl40"; ammo_fill
```

**Быстрая проверка звука**

```
audio_status
sound snd/rifle_556.ews
sound_at snd/amb_plane.ews 30 25 -40
audio_probe 10 7 0
dsp_master master_punch
dsp_preset cathedral master
dsp_rules
```

**Отладка физики**

```
physinfo
phys_rain 12
phys_dump
phys_kick 4
phys_box 0.6 0.6 0.6
phys_sphere 0.4
```

**Быстро к чистому экрану без HUD**

```
hud 0          # или cl_hud 0
crosshair 0    # или cl_crosshair 0
showfps
```
