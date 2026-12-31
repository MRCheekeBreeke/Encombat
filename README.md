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
N — ПНВ (ночные карты), 1/2 — оружие, `~` — консоль, F1 — тест уровней, F3 — FPS,
Esc — пауза/меню, Alt+Enter — полноэкранный режим.

Консоль: `Tab` — дополнение, `↑/↓` — история, `Ctrl+C`/`Ctrl+V` — копирование/вставка,
длинные строки переносятся по ширине окна. Полезные команды: `map`, `nvg 1`, `fx`, `screenshot`,
`give`, `god`, `noclip`, `teleport`, `r_fullscreen`, `r_windowed`, `r_apply`, `sensitivity`,
`logfile`, `help`.

## Логи

Сессия пишется в `data/encombat.log` (предыдущая — `encombat.log.previous`), ошибки и
предупреждения дублируются бейджем `ЖУРНАЛ` в HUD.
