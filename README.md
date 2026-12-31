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

Консоль: `Tab` — дополнение, `↑/↓` — история, `Ctrl+C`/`Ctrl+V` — копирование/вставка,
длинные строки переносятся по ширине окна. Полезные команды: `map`, `nvg 1`, `fx`, `screenshot`,
`give`, `god`, `noclip`, `teleport`, `r_fullscreen`, `r_windowed`, `r_apply`, `sensitivity`,
`logfile`, `module`, `help`.

## Карты и рельеф

Уровни `.elvl` версии 4: `city_block` — плотный городской квартал (асфальт, парк, машины,
скайлайн), `forest_mountain` и `winter_base` — **рельеф местности** (heightfield-сетка
5 м: холмы, северный склон/горный вал, скальные текстуры на крутых склонах; физика, капсула
игрока, пули и миникарта учитывают высоты), `proving_ground` и `night_proving_ground` —
плоский тир без рельефа. Примитивы: боксы со свободным поворотом вокруг Y (`yaw`),
процедурные деревья/валуны/кусты на склонах.

## Логи

Сессия пишется в `data/encombat.log` (предыдущая — `encombat.log.previous`), ошибки и
предупреждения дублируются бейджем `ЖУРНАЛ` в HUD.
