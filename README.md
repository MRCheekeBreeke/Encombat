# Encombat — ENCOMBAT // 2082

Тактический FPS на C++17: собственная физика, Lua-скрипты оружия, собственная геометрия уровней
(`.elvl`), упакованные ассеты (`assets.epk`), программный растеризатор (GDI-презентация) и
аппаратный путь OpenGL 3.3 с автопадением на софт-рендер.

## Сборка (Linux / хост)

```bash
make -j2              # build/encombat, build/encombat_server, build/encombat_tests
python3 tools/make_assets.py --out data   # пересобрать ассеты, уровни и assets.epk
./build/encombat_tests --data data        # 55 проверок
```

## Кросс-сборка под Windows x64 (zig)

```bash
rm -f build-win64/*.o build-win64/*.res
ZIG=/path/to/zig bash tools/build_win64.sh   # build-win64/encombat.exe (+ .ico/.rsrc)
python3 tools/package_win64.py               # dist/encombat-win64.zip
```

`encombat.exe` собирается с подсистемой GUI (без консольного окна), иконка
(`tools/make_icon.py` → `data/art/encombat.ico`) встроена ресурсом, окно получает её же из
`data/art/icon.png`.

## Запуск

```
encombat.exe --data data [--software|--gl] [--windowed|--fullscreen|--borderless]
             [--width N --height N] [--exec "map city_block"]
```

По умолчанию — полноэкранный режим. Настройки: `data/config.ini`
(`[video] renderer = auto|gl|software`, `mode`, `width`, `height`; `[input] sensitivity`).
Рендерер по умолчанию — аппаратный OpenGL 3.3; если драйвер его не запускает, игра
автоматически переходит на программный рендерер (причина пишется в `data/encombat.log`).

## Управление

WASD — движение, Space — прыжок, Shift — бег, C — присед, Z — лёжа, мышь — обзор/огонь,
ПКМ — прицел, R — перезарядка, E — удар, G — граната, Q — светошумовая, F — подобрать,
N — ПНВ (ночные карты), 1/2 — оружие, **3 — подствольный модуль** (дробовик/гранатомёт/огнемёт:
переключает триггер между оружием и модулем; модуль сам заряжается, индикатор — в HUD и на
модели оружия), `~` — консоль, F1 — тест уровней, F3 — FPS,
Esc — пауза/меню, Alt+Enter — полноэкранный режим.

### Консоль (в стиле Source)

`~` — открыть/закрыть, `Shift+~` — верхняя полоса-строка, `Esc` — закрыть.
Редактор строки: `←/→` — каретка (по UTF-8, `Ctrl+←/→` — по словам), `Home/End`,
`Del`, `Backspace`, `Shift+стрелки` — выделение, `Ctrl+A` — выделить всё, `Ctrl+C/V/X` —
копировать/вставить/вырезать, `↑/↓` — история, `Tab` — дополнение (команды, cvar-ы,
аргументы; повторный `Tab` перебирает варианты). Длинная строка ввода прокручивается,
каретка всегда видна.

**Мышь:** клик по строке ввода ставит каретку; перетаскивание в строке ввода выделяет
текст; перетаскивание по журналу выделяет строки вывода (копия — `Ctrl+C`). Колесо мыши
и `PgUp/PgDn` — прокрутка журнала (бейдж `↑ N стр`).

**Цвета и источник.** Каждое сообщение окрашено по ситуации: команда — светлая,
обычный вывод — зелёная, предупреждение — жёлтая, ошибка — красная, системное/инфо —
голубая, отладка — серая, успех — ярко-зелёная. Строки журнала движка получают бейдж
источника: **`[CLI]`** (голубой, клиент) или **`[SRV]`** (оранжевый, сервер) и метку
категории `[net]`, `[world]`, `[render]`, `[game]`… — клиентские и серверные сообщения
различимы с первого взгляда.

**Команды (110+).** Полезные: `help`, `search/find <текст>`, `cvarlist`, `set`, `unset`,
`toggle`, `cvar_inc/dec`, `exec <file.cfg>`, `alias`, `bind`, `map`, `restart`, `give`,
`attach/detach`, `weapons`, `ammo`, `stance`, `god`, `noclip`, `hurt`, `heal`, `pos`,
`setpos`, `setang`, `getpos`, `trace`, `ent_list`, `ent_count`, `ent_clear`, `spawn`, `fx`,
`sound`, `sounds`, `stopsound`, `fps`, `r_stats`, `r_res`, `r_fov`, `screenshot`, `stats`,
`log_stats`, `log_level`, `log_dump`, `log_console <cat>`, `log_filter <cat>`,
`sv_start/sv_stop/sv_status`, `net_status`, `lua`, `module`, `quit`.

**Cvar-ы (74).** `r_*` (fov, quality, vsync, fullscreen, vignette…), `cl_*`
(sensitivity, fov, crosshair…), `sv_*` (gravity, cheats, port, maxclients…), `bot_*`,
`phys_*`, `net_*`, `ai_*`, `fx_*`, `mat_*`, `snd_*`, `fs_*`. Читаются/пишутся прямо в
консоли: `sv_gravity`, `sv_gravity 500`, `sv_gravity +`/`-`, `clamp` по диапазону.
Синтаксис как в Source: `;` разделяет команды в одной строке, кавычки группируют слова.

## Карты и рельеф

Уровни `.elvl` версии 4: `city_block` — плотный городской квартал (асфальт, парк, машины,
скайлайн), `forest_mountain` и `winter_base` — **рельеф местности** (heightfield-сетка
5 м: холмы, северный склон/горный вал, скальные текстуры на крутых склонах; физика, капсула
игрока, пули и миникарта учитывают высоты), `proving_ground` и `night_proving_ground` —
плоский тир без рельефа. Примитивы: боксы со свободным поворотом вокруг Y (`yaw`),
процедурные деревья/валуны/кусты на склонах.

## Логи

Сессия пишется в `data/encombat.log` (предыдущая — `encombat.log.previous`). Формат строки:
`время [УРОВЕНЬ] [источник: client|server] [категория] сообщение` — источник помечает
клиентские (`client`) и серверные (`server`) сообщения; в консоли они дополнительно
получают цветные бейджи `[CLI]`/`[SRV]`. Ошибки и предупреждения дублируются бейджем
`ЖУРНАЛ: N` в HUD; в консоли — `log_stats`, `log_level`, `log_dump`, `log_console`,
`log_filter`.
