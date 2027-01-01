# 06 — Звук: HRTF, 3D, DSP, музыка (игроку)

## Что слышно в игре

- **Оружие** — у каждого ствола свой выстрел из каталога CC0-записей (5.56/5.45/5.8/7.62,
  пистолеты 9 мм/.45/5.7/.50, дробовик, ПП, пулемёт, снайперки). Глушитель подменяет
  выстрел тихим `snd/suppressed.ews`.
- **Попадания** — по материалу поверхности: бетон, металл, дерево, камень (+ 22 % рикошет
  по камню), щиты-мишени (хит-маркер).
- **Взрывы** — три размера (`explosion_40mm`, `explosion_frag`, `explosion_rpg`),
  `explosion_flash` для светошумовой.
- **Гранаты** — `pin_pull` (выдёргивание чеки), `grenade_bounce` (отскок), взрыв.
- **Механика** — `dry_fire`, магазин/затвор/помпа/патрон/переключение, `pickup`,
  `weapon_drop`, `melee`, `step_<поверхность>1..4` (поверхности: `concrete`, `metal`,
  `wood`, `gravel`, `grass`, `snow`; у grass/snow по 3 варианта), `land`, `jump`.
- **Атмосфера** — зацикленные `amb_wind`/`amb_city`/`amb_forest` под карту + точечные
  `amb_crickets`, `amb_plane` из скриптов атмосферы.
- **Ракеты** — летящие ракеты держат зацикленный `rocket_loop` как движущийся 3D-голос
  (`playAtVel/updateVoice`), поэтому слышно пролёт и доплер.

Всего в архиве **100 `.ews`**: 80 звуков мира, 20 — тест 3D-звука (19 реплик TTS + орбита).
Плюс HRTF-набор `hrtf/sadie_ku100.ehrf`. Источники и лицензии — `data/CREDITS_sounds.txt`
(Free Firearm Sound Library, Kenney, Fantozzi, bb Smol Mechanisms, Warfork, 100 CC0 SFX —
всё CC0/PD; TTS-реплики — синтез речи).

## 3D-звук: бинауральный HRTF (по умолчанию `snd_hrtf 1`)

Каждый пространственный голос сворачивается с **измеренной парой HRIR** (импульсных откликов
головы) из набора **SADIE II KU100** (`data/hrtf/sadie_ku100.ehrf`; в архиве
`hrtf/sadie_ku100.ehrf`):

- 44100 Гц, **1982 направления** = 13 слоёв высоты × до 180 азимутов, **48 тэпов**,
  нормализационный гейн 1.552 (чтобы диффузное поле по громкости совпадало с панорамой).
- Направление источника в системе слушателя (с учётом **yaw и pitch** камеры) билинейно
  выбирает HRIR: левое и правое ухо получают настоящие спектральные вырезы ушной раковины
  — поэтому **«спереди/сзади» и «сверху/снизу» различаются тембром**, а не громкостью
  (центроид «спереди» ~11.2 кГц против ~5.8 кГц «сзади», тень головы на 90° ~16 дБ,
  межушная задержка до ~0.8 мс берётся из задержек ушей в наборе).
- Свёртка покаскадная в кольцевом буфере, дробные задержки ушей — линейная интерполяция,
  смена направления — 48-сэмпловым кроссфейдом (без щелчков).
- `snd_hrtf 0` (или отсутствие набора) — прежняя панорамная модель (константная мощность +
  ITD + тень дальнего уха + зад/верх/низ темброво).

Общие свойства обоих путей:

| Свойство | Значение |
|---|---|
| Дистанция | `1/(1 + 0.11·(d − 6 м))`; слышно до 250 м с плавным затуханием |
| Поглощение воздухом | срез ФНЧ входного моно-сигнала падает с расстоянием (10 м → 20 кГц, 120 м → ~6 кГц) |
| Окклюзия (`snd_occlusion`, 20 Гц) | луч «слушатель → источник» (2 рейкаста): до −74 % громкости и глухой ФНЧ ~900 Гц |
| Допплер (`snd_doppler`) | `c = 343 м/с`, `f' = f·(c+v_слуш)/(c+v_ист)` |
| Скорость звука (`snd_speed_of_sound`) | событие слышно через `d / 343` с (выстрел в 200 м — через 0.58 с) |
| Реверб | короткая стерео-шина (задержки 14/16 мс), питается только посылом пространственных голосов (дальние/фронтальные/позади); музыка и 2D-звуки её не тратят |

**Ограничения честно:** одна стерео-пара (лучше всего в наушниках; на колонках эффект
слабее), без персональной калибровки ушей; задержка/окклюзия — поблочные (~23 мс); реверб —
простая шина без трассировки отражений.

### Как проверить направление

1. `map snd_test` — тест сам проведёт вас через 18 направлений, орбиту с Доплером и
   финальную фразу с DSP.
2. `audio_probe <x> <y> <z>` — консоль покажет громкость, панораму, ITD, ФНЧ, Допплер,
   задержку, а для HRTF ещё баланс ушей (дБ), ITD (мс), задержки ушей (сэмплы), яркость и
   энергию HRIR.
3. `snd_hrtf 0` / `snd_hrtf 1` — сравнить бинауральный и панорамный пути на слух.
4. `sound_at snd/amb_plane.ews 10 8 -10` — проиграть звук в точке (без скрипта).

## DSP: эффекты в рантайме (без перегенерации файлов)

DSP-цепочки обрабатывают сэмплы в момент воспроизведения. Один и тот же файл можно
проиграть «сухой», «по рации», «по телефону», «из собора» или «под водой».

### Куда вешается цепочка (target)

| target | Что обрабатывает | Канал |
|---|---|---|
| `master` | итоговый микс: все голоса + шина реверба + музыка, до soft-limiter | стерео |
| `global` | все голоса без своей цепочки (копия на каждый) | моно |
| `sound:<имя>` | правило: каждый голос данного звука (напр. `sound:snd/tts_radio.ews`) | моно |
| `voice:<id>` | один живой голос (id из `play_at_vel` / Lua) | моно |

Голосовые (mono) цепочки стоят **после DC-фильтра и до 3D/HRTF-этапа** — рация/телефон на
голосе всё равно позиционируется бинаурально. `master` — уже после HRTF/панорамы и реверба.
Стерео-эффекты (`stereowidth`, `haas`, `crossfeed`) на голосах пропускаются.

### Пресеты (38) — быстрый выбор

Команда `dsp_presets` печатает список, `dsp_preset_help <имя>` — из чего собран пресет,
`dsp_preset <имя> [target]` — применить (по умолчанию на `master`).

| Категория | Пресеты |
|---|---|
| Связь/голос | `radio`, `walkie`, `telephone`, `megaphone`, `pa_system`, `helmet`, `voice_comm`, `radio_room` |
| Лоу-фай/винтаж | `lofi`, `vinyl`, `tape`, `vhs`, `bit_arcade` |
| Помещения | `small_room`, `room`, `hall`, `cave`, `canyon`, `warehouse`, `cathedral`, `ambient_swell`, `underwater`, `muffled` |
| Творческие | `robot`, `alien`, `chorus_wide`, `flange_jet`, `phaser_sweep`, `tremolo_deep`, `dist_metal`, `overdrive`, `autowah_funk` |
| Мастер-цепочки | `master_punch`, `master_loud`, `master_tape`, `master_wide`, `master_radio` |
| Пустой | `none` |

Примеры (полные спеки — в `dsp_preset_help <имя>` и в разделе 13):

- `radio`: `biquad kind=hp freq=300 q=0.9 | biquad kind=lp freq=3400 q=0.9 | distortion
  mode=hard drive=6 mix=0.55 output=-2 | biquad kind=peak freq=1500 q=1.2 gain=3 |
  compressor threshold=-20 ratio=5 attack=4 release=90 makeup=4 | noise level=-42 type=white
  | limiter threshold=-1.5`
- `cathedral`: `reverb size=1.0 damp=0.2 mix=0.55 predelay=45 width=1.0 | biquad kind=hp
  freq=100 q=0.7`
- `robot`: `pitchshift semitones=-7 window=28 | ringmod freq=52 depth=0.85 mix=0.7 | phaser
  rate=0.8 depth=0.7 feedback=0.3 stages=6 center=900 mix=0.35 | biquad kind=hp freq=110 q=0.7`

### Свой spec вместо пресета

Одна строка, узлы через `|` (или `\n`); `key=value`; `!`/`-` перед именем выключает узел;
enum-значения — словами (`kind=hp`, `mode=hard`, `shape=sine`, `type=pink`):

```
dsp master "biquad kind=hp freq=300 q=0.9 | distortion mode=hard drive=6 mix=0.55 | compressor threshold=-20 ratio=5 makeup=4 | limiter threshold=-1"
dsp sound snd/tts_p01.ews radio_room
dsp global "biquad kind=lp freq=4000 q=0.7"
dsp_clear master
dsp_clear all
```

### Типы эффектов (23, `dsp_types`)

`gain`, `biquad` (lp/hp/bp/notch/peak/ls/hs), `distortion` (soft/hard/tube/fold/fuzz),
`compressor`, `limiter`, `gate`, `bitcrush`, `ringmod`, `tremolo`, `delay` (ping-pong,
tone, offset), `reverb` (Schroeder: 4 комба + 2 оллпаса/канал), `chorus`, `flanger`,
`phaser` (2–8 стадий), `vibrato`, `pitchshift`, `formant`, `noise` (white/pink/brown),
`autowah`, `comb`, `stereowidth`*, `haas`*, `crossfeed*` (*только стерео).
Полные таблицы параметров с диапазонами — в разделе 13.

### Команды и cvar-ы DSP

| Команда | Что делает |
|---|---|
| `dsp <target> [preset|spec]` | задать цепочку (пусто — показать) |
| `dsp_master [preset|spec|off]` | цепочка на мастере (синоним `dsp master`) |
| `dsp_global [preset|spec|off]` | цепочка на всех голосах по умолчанию |
| `dsp_voice <id> [preset|spec|off]` | цепочка на конкретном голосе |
| `dsp_sound <sound> [preset|spec|off]` | правило: цепочка на все голоса звука |
| `dsp_preset <preset> [target]` | применить пресет |
| `dsp_clear [target|all|level]` | снять цепочку (`level` — только правила и голосовые) |
| `dsp_presets`, `dsp_preset_help <name>`, `dsp_types` | справка |
| `dsp_rules` | правила `sound:*` + память DSP-буферов |
| `dsp_status` | сводка: мастер/глобал/правила/голоса |

Cvar-ы: `snd_dsp` (1 — DSP включён; 0 — байпас всех цепочек, сами цепочки сохраняются),
`snd_dsp_master`, `snd_dsp_global` (строка пресета или spec).

**Сохранение:** цепочки `master`/`global`/`sound:*` пишутся в `data/config.ini` (секция
`[audio]`: `dsp_master`, `dsp_global`, `dsp_sound.<имя>`) и восстанавливаются при старте до
первой карты. При смене карты сбрасываются только правила и голосовые цепочки уровня
(`clearLevelDsp`), чтобы эффекты карты не «протекали» в следующую; `dsp_reset`/`dsp_clear
all` снимает всё.

**Lua (скрипты карт):** `dsp_set(target, preset_or_spec) -> ok, err`, `dsp_clear(target |
"all" | "level")`, `dsp_describe(target)`, `dsp_presets()`, `dsp_types()`,
`dsp_preset_help(name)`, `dsp_reset()`.

### Ограничения DSP (честно)

- 44.1 кГц, без оверсэмплинга вокруг нелинейностей (драйв на высоких `drive` может алиасить).
- `pitchshift`/`formant` — гранулярные (задержка с окном), на больших интервалах «плавают»;
  независимого сохранения питча и формантов нет.
- Реверб — Schroeder без ранних отражений; `width` огрубляет ширину всего узла.
- Лимитер без look-ahead; обработка блоками 1024 сэмпла (~23 мс), как весь микшер.
- Голосовые цепочки моно; стерео — только на `master`.

## Музыка меню

`data/music/mus_menu_main.mp3` (сплэш), `mus_menu_so.mp3` («Спецоперации»),
`mus_menu_mp.mp3` («Мультиплеер»), `mus_menu_sp.mp3` («Кампания»). Декодируется
инкрементально через minimp3 прямо в микшере (буфер ~2 с, без фризов). В игре музыка
выключается — остаётся атмосфера карты. Громкость `snd_musicvolume` (0.5), команды `music
<трек|off>`, `music_pause`, `music_volume`.

## `snd_test` и DSP — что происходит в тесте

- Реплики 18 направлений — **сухие** (без DSP), чтобы сравнивать чистое направление.
- Орбитальный тон — **из Lua** на живой голос ставится `ringmod + biquad(HP 120) +
  pitchshift(-5)` → «робот», но всё ещё бинаурально (цепочка моно, до HRTF).
- «Тест завершён» — пресет `radio` на этот голос.
- На выходе — `dsp_clear("level")`; в лог пишется `sound test: orbit DSP on (…)`,
  `sound test: closing line DSP …`.

## Переключатели звука (cvar-ы)

| Cvar | По умолч. | Смысл |
|---|---|---|
| `snd_volume` | 1.0 | мастер-громкость |
| `snd_musicvolume` | 0.5 | музыка |
| `snd_sfxvolume` | 1.0 | эффекты (0…2) |
| `snd_mute` | 0 | полное выключение |
| `snd_channels` | 64 | максимум голосов |
| `snd_3d` | 1 | пространственный путь |
| `snd_hrtf` | 1 | измеренные HRIR вместо панорамы |
| `snd_doppler` | 1 | Допплер |
| `snd_occlusion` | 1 | окклюзия стенами |
| `snd_speed_of_sound` | 1 | задержка `d/343` |
| `snd_pitch` | 1.0 | общий множитель тона (0.5…2) |
| `snd_ambient` | 1 | эмбиент карты |
| `snd_dsp` | 1 | DSP-цепочки |
| `snd_dsp_master` / `snd_dsp_global` | — | цепочки (spec/пресет) |

Диагностика: `audio_status`, `audio_probe <x y z>`, `sound_list [префикс]`, `sounds`,
`sound <имя>`, `sound_at <имя> <x y z>`, `sound_at_me <имя>`, `stopsound`,
`dump_audio <path.wav>` (смикшировать в WAV), `sound_pitch [v]`, `volume`,
`music_volume`, `sfx_volume`.
