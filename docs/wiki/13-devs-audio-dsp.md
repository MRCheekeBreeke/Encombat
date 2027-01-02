# 13 — Звук: микшер, HRTF и DSP (внутренности)

Два файла: `src/core/audio.hpp` + `src/core/audio.cpp` (1449 строк) — микшер,
HRTF, реверб, музыка и потоковый вывод; `src/core/dsp.hpp` + `src/core/dsp.cpp`
(1324 строки) — граф эффектов (23 типа, 38 пресетов) без всякой привязки к файлам.

## 1. Формат и блок

- Частота микса — **44.1 кГц**, стерео int16 на выходе.
- **Блок 1024 кадра** (~23.2 мс): ровно столько просит устройство вывода (`block = 1024`)
  и ровно столько получает `mix()` из тестов (`dump_audio`, `mix(pcm, 1024)`).
- Пространственные параметры каждого голоса пересчитываются **один раз на блок** и
  сглаживаются экспоненциально (`k = 0.35` на блок) для `gain/panL/panR/lpL/lpR/itd/wet/doppler`.
  HRIR-пара выбирается раз в блок; при смене направления первые **48 сэмплов** блока
  кроссфейдятся из предыдущей пары HRIR + предыдущих задержек ушей в новую (в начале следующего блока).
- Реверб-шина и DSP-master работают блоками `frames` (тот же блок).

## 2. Голос (`ActiveVoice`)

Поля (см. `audio.hpp:40-100`): `name`, указатель `sound`, `id`, `gain/pitch/loop`,
`spatial`, `lastPos`, `vel`, `occ` (0…1), текущие сглаженные `gainCur/panLCur/panRCur/`
`lpLCur/lpRCur/itdCur/wetCur/dopplerCur`, `hpCur` (DC-блокер 1.0), `delay` (секунды
задержки «скорость звука», расходуется по блокам), `pos` (дробная позиция в моно-буфере
источника), состояние HRTF: `hrtfActive`, `lpMonoCur/lpMonoState`, `hCoefL/R`,
`hCoefL/RPrev`, `hDelayL/R`, `hDelayL/RPrev`, кольца `hIn/hDelL/hDelR[264]` и `hPos`,
кольцо ITD `itdBuf[64]` + `itdIdx`, DSP-вставка `dsp` + флаги `dspExplicit`/`tracksGlobal`.

`pushVoiceLocked()`: выдаёт `id = nextVoiceId_++` (после переполнения int — сброс на 1);
если голосов больше `maxVoices_` (**64** по умолчанию, cvar `snd_channels`, диапазон 1…256), вытесняется
**самый старый** (`voices_.erase(begin())`). `playAt`/`playAtVel` не создают голос, если
начальная громкость `<= 0.0005` (источник за 250 м или тише).

## 3. Пространственная модель (`computeSpatial`, `audio.cpp:519-657`)

Единая функция для голоса и для проб (`probe3D`/`probeHrtf`). Константы:

| Константа | Значение | Комментарий |
|---|---|---|
| `minDist` | 6 м | внутри — без затухания |
| `maxDist` | 250 м | дальше — 0; последние 15 м линейный фейд к нулю |
| `rolloff` | 0.11 | `att = 1 / (1 + max(0, d-6) * 0.11)` |
| множитель | `1.25` | общий (компенсация equal-power) |
| `kSpeedOfSound` | 343 м/с | задержка `d / 343` (cvar `snd_speed_of_sound`) |
| `kItdMaxSamples` | 32 | ≈0.73 мс, только в pan-law пути |
| `kItdMax` в HRTF | — | ITD берётся из данных `.ehrf` (разница задержек ушей) |

Базис слушателя: при `yaw = 0` камера смотрит в `-Z` (`Camera::forward`), `+X` — вправо;
`right = (cos yaw, 0, -sin yaw)`. Источник раскладывается на `flatRel`, `horiz`, `u = dot(rel/d, up)`,
`front = dot(flatRel/horiz, flatFwd)`, `behind = clamp(-front)`, `elevation = asin(u)`,
`az = dot(flatRel/horiz, right)` (синус азимута, −1 слева … +1 справа).

### 3.1 Pan-law путь (бины выкл. или нет `.ehrf`)

- `elevScale = 1 - 0.45*|sin(elevation)|` (источник над головой сжимается к центру),
  `a = az * elevScale`, `theta = (a*0.5+0.5) * π/2`, `panL = cos θ`, `panR = sin θ`
  (в центре 0.7071/0.7071).
- ITD: `itd = clamp(-a * 32, ±32)` сэмплов, `+` = правое ухо опаздывает (источник слева);
  линия задержки — кольцо из 64 сэмплов с линейной интерполяцией (`itdRead`).
- Фильтры ear-independent: `airHz = 20000 * 0.30^clamp((d-10)/110)` при `d > 10 м`;
  `rearHz = lerp(20000, 5200, behind)`; `elevHz = 20000→17000` сверху (`u > 0.12`)
  или `20000→4800` снизу (`u < -0.12`); `elevGain = 1→1.18` сверху / `1→0.72` снизу;
  `occHz = lerp(20000, 900, occ)`, `occGain = 1 - 0.74*occ`;
  `dirGain = elevGain * (1 - 0.10*behind)`.
- Громкость: `common = gain * occGain`; pan-law `gain = common * dirGain` (порог 0.0004 → 0);
  оба уха получают `nearHz = min(airHz, rearHz, elevHz, occHz)`, дальнее ухо дополнительно
  `shadowHz = lerp(20000, 3600, |az|*0.85)`, `farHz = min(nearHz, shadowHz)`.
- `hp = 0.9995` — однополюсный DC-блокер перед всем остальным (одинаков для обоих путей).

### 3.2 Биноральный путь (HRTF)

Если `binauralOn_` (`snd_hrtf 1`) и `hrtf_.loaded`:
- направление в системе слушателя: `fwd3(-sy*cp, sp, -cy*cp)`, `right3(cy,0,-sy)`,
  `up3 = cross(right3, fwd3)`, `azRad = atan2(dx, dz)`, `elRad = asin(dy)`;
- `monoHz = min(airHz, occHz)` — одна однополюсная ФНЧ на моно-сигнал (воздух + окклюзия);
- громкость — только `common` (направленный уровень уже внутри HRIR: «над головой громче,
  сзади глуше» из измерений, а не из синтетических поправок);
- `wet` (посыл в реверб) считается и для бины: `clamp(d/120) * 0.35 * (0.35 + 0.65*behind)`.

Доплер (оба пути, `snd_doppler`): `ratio = (c + vL) / max(c*0.25, c + vS)` по направлению
на источник, зажат в **0.55 … 1.6**; `vL = dot(listenerVel_, dir)`, `vS = dot(srcVel, dir)`.

## 4. HRTF-банк (`HrtfBank`, `.ehrf`)

Загрузка: `AudioEngine::init()` → `loadHrtf("sadie_ku100")` — ищет `hrtf/<имя>.ehrf` в
архиве (`archive().read`) → распакованный файл `data/hrtf/<имя>.ehrf` → при отсутствии
предупреждение `HRTF data set not found: hrtf/sadie_ku100.ehrf (falling back to pan law)`.
Формат файла — в [11-devs-formats.md](11-devs-formats.md), раздел 7.

Что важно:

- **48 тэпов** на ухо (максимум `kMaxTaps = 48`), **1982 направления** (13 слоёв по высоте,
  `azCount[]`), `normGain = 1.552058`, `coefScale` — шаг квантования i16→float.
- `HrtfBank::sample(azRad, elRad, coefL, coefR, delayL, delayR)` — **билинейная** интерполяция:
  дробный индекс слоя по высоте (`evCount-1` слоёв между −90° и +90°), внутри слоя —
  дробный индекс по азимуту (`azNorm * n`, циклически), веса умножаются; задержки ушей —
  линейно (f32, в сэмплах при 44.1 кГц).
- Конволюция в `mix()`: моно-поток пишется в кольцо `hIn[264]` (`kRing = 128`, `kRing2 = 264`,
  `mask = kRing-1`), затем для каждого уха читается с задержкой `hDelayL/R` (целая +
  дробная часть, линейная интерполяция) в `hDelL/hDelR`, и сворачивается с реверсированными
  коэффициентами (`hCoefL[t] * hDelL[w-t]`, `t = 0..47`). Выход умножается на
  `gainCur * normGain * masterGain * sfxGain`.
- **Кроссфейд 48 сэмплов** (`kFade = 48`): для `i < 48` параллельно считается выход старой
  пары (`hCoef*Prev`, старая задержка) и линейно смешивается `a = i/48`.
- Диагностика: `probeHrtf(pos)` возвращает `HrtfProbe` (энергия L/R в дБ, ITD в мс, задержки
  ушей в сэмплах, «яркость» = энергия первой разности / энергия обеих сторон — полочный
  признак, по которому тесты отличают фронт/тыл и верх/низ); `hrirEnergyDb(az, el, …)` — по
  сетке направлений. Тестами проверено, что фронт ярче тыла, верх отличается от низа,
  левый/правый баланс и знак ITD правильные.

## 5. Порядок обработки одного голоса в `mix()`

```
1) computeSpatial() → новые параметры, сглаживание (k=0.35)
2) выбор HRIR (если binaural) → hCoefL/R, hDelayL/R (+ Prev для кроссфейда)
3) delay: блок «скорости звука» — голос молчит, пока wavefront не дошёл
4) источник: дробное чтение s.mono[pos] с шагом
   step = (sampleRate/44100) * (pitch * dopplerCur) * pitchScale_
   и DC-блокер hpCur
5) DSP-вставка голоса (моно!): v.dsp.process(dspScratch, nGen, 1)
6) 3D-стадия:
   • binaural: ФНЧ lpMono → кольцо → задержки ушей → свёртка с HRIR → acc L/R
     (+ посыл в реверб sendAcc)
   • pan-law: ITD-кольцо → per-ear ФНЧ lpL/lpR → acc L/R (+ посыл)
7) (после цикла голосов) реверб-шина: два комба (613 и 709 сэмплов, feedback 0.42,
   выход 0.30), вклад только от пространственных голосов
8) музыка (2D, mp3/minimp3, инкрементально) — мимо пространства и реверба
9) master-DSP (стерео): masterChain_.process(acc, frames, 2)
10) мягкий лимитер: |x| > 0.75 → 0.75 + 0.25*tanh((|x|-0.75)*4), затем int16 (round(x*32767))
```

Важно для авторов эффектов и скриптов: **DSP голоса работает до 3D/HRTF** — «радио» на
реплике всё равно потом размещается в пространстве. **Master** — после всего, включая музыку.

## 6. DSP-граф (`dsp.hpp` / `dsp.cpp`)

### 6.1 Типы и параметры (23)

`DspType`: `Gain, Biquad, Distortion, Compressor, Limiter, Gate, Bitcrush, RingMod, Tremolo,
Delay, Reverb, Chorus, Flanger, Phaser, Vibrato, PitchShift, Formant, Noise, AutoWah, Comb,
StereoWidth, Haas, Crossfeed` (последние три помечены `stereoOnly` — **пропускаются в
моно-цепочке голоса**, работают только в master). Параметров на узел до 8, у каждого есть
`def/min/max`, `prepare()` зажимает значения в диапазон. Полный список имён/диапазонов
печатает консольная команда `dsp_types` (или `lua` `dsp_types()`), пример строки:

```
  biquad — биквад: kind=lp|hp|bp|notch|peak|ls|hs; freq(Гц), q, gain(дБ)  (kind=0 [0..6], freq=1000 [15..20000], q=0.707 [0.05..24], gain=0 [-36..36])
```

| Тип | Параметры (по умолчанию) |
|---|---|
| `gain` | `gain` (0 дБ) |
| `biquad` | `kind`(lp=0…hs=6), `freq` 1000, `q` 0.707, `gain` 0 |
| `distortion` | `mode`(soft/hard/tube/fold/fuzz), `drive` 4, `mix` 1, `tone` 8000, `output` 0, `bias` 0 |
| `compressor` | `threshold` −18, `ratio` 4, `attack` 10, `release` 120, `knee` 6, `makeup` 0, `mix` 1 |
| `limiter` | `threshold` −1, `attack` 1, `release` 60, `makeup` 0 |
| `gate` | `threshold` −45, `attack` 1, `release` 80, `hold` 10, `range` −60 |
| `bitcrush` | `bits` 8, `downsample` 4, `mix` 1 |
| `ringmod` | `freq` 440, `depth` 1, `mix` 1, `mode`(sine/square/noise) |
| `tremolo` | `rate` 5, `depth` 0.6, `shape`(sine/square/tri), `phase` 0, `stereo` 0 |
| `delay` | `time` 250 мс, `feedback` 0.35, `mix` 0.35, `pingpong` 0, `tone` 6000, `offset` 0 |
| `reverb` | `size` 0.6, `damp` 0.4, `mix` 0.35, `predelay` 15 мс, `width` 0.8 |
| `chorus` | `rate` 0.8, `depth` 3 мс, `delay` 18 мс, `mix` 0.5 |
| `flanger` | `rate` 0.4, `depth` 2.5, `feedback` 0.6, `delay` 3, `mix` 0.5 |
| `phaser` | `rate` 0.5, `depth` 0.8, `feedback` 0.3, `stages` 6 (2..8), `center` 700, `mix` 0.5 |
| `vibrato` | `rate` 5.5, `depth` 2 мс, `mix` 1 |
| `pitchshift` | `semitones` 0 (−24..24), `window` 40 мс, `mix` 1 |
| `formant` | `semitones` 0, `q` 6, `mix` 1 |
| `noise` | `level` −40 дБ, `type`(white/pink/brown), `stereo` 0 |
| `autowah` | `low` 300, `high` 2500, `sens` 2, `attack` 5, `release` 80, `q` 4, `mix` 1 |
| `comb` | `freq` 200, `feedback` 0.6, `damp` 5000, `mix` 0.5 |
| `stereowidth` [stereo] | `width` 1.5, `bassmono` 120 |
| `haas` [stereo] | `delay` 14 мс, `side` 1, `level` 0, `mix` 1 |
| `crossfeed` [stereo] | `level` −9 дБ, `cut` 700 Гц, `mix` 1 |

Псевдонимы типов (при разборе spec): `eq`/`filter`→biquad, `dist`/`overdrive`/`fuzz`→distortion,
`comp`→compressor, `crush`/`bitcrusher`→bitcrush, `ring`/`ringmodulator`→ringmod,
`echo`→delay, `rev`→reverb, `pitch`/`transpose`→pitchshift, `width`→stereowidth,
`wah`→autowah, `lfo`→tremolo.
Псевдонимы параметров: `thr`/`thresh`→threshold, `fb`→feedback, `att`→attack, `rel`→release,
`mk`/`make`→makeup, `wet`→mix, `hz`→freq, `db`→gain, `out`→output, `lvl`→level.
Перечисления: biquad `kind`: lp|lowpass|low, hp|highpass|high, bp|bandpass|band, notch|br|bandstop,
peak|peaking|bell, ls|lowshelf|loshelf, hs|highshelf|hishelf; distortion `mode`: soft, hard|clip,
tube|warm, fold|wavefold, fuzz; tremolo `shape`: sine|sin, square|sq, tri|triangle; ringmod `mode`:
sine|sin, square|sq, noise|s&h|sh; noise `type`: white, pink, brown|red.

### 6.2 Спецификация цепочки (spec)

```
biquad kind=hp freq=300 q=0.9 | distortion mode=hard drive=6 mix=0.55 output=-2 | limiter threshold=-1.5
```

- Узлы разделяются `|` или переводом строки; пустая строка, `none`, `off`, `dry` → пустая
  цепочка (выключить).
- Узел: `[!|-]тип параметр=значение …`. Ведущий `!` или `-` (слитно с типом или отдельным
  токеном) создаёт узел **выключенным** (`enabled = false` — он остаётся в графе, но не
  обрабатывает сэмплы; удобно для экспериментов, `dsp_describe` его показывает).
- Числовые значения разбираются `strtof`; нечисловые — через таблицу перечислений выше.
  Ошибка: `unknown effect 'x'`, `expected key=value`, `bad value 'x' for kind`,
  `unknown parameter 'x' for biquad`; при ошибке цепочка **не меняется**, а `dsp_set`
  возвращает `false, err`.
- `DspChain::spec()` сериализует граф обратно в строку (не все параметры, только изменённые
  и не равные умалчиванию); `describe()` даёт `0 biquad(kind=1 freq=300 q=0.7) -> 1 distortion(...)`.

### 6.3 Реализация (`prepare` / `process`)

- Узел хранит до 8 параметров `p[8]`, 24 коэффициента `coef[24]`, скалярное состояние
  `st[2][16]` и целочисленное `ix[2][16]` на канал, плюс delay-буферы `buf[2]`.
  `dirty` → `prepare()` пересобирает коэффициенты и (пере)выделяет буферы **на потоке
  вызывающего** (консоль/игра), не на аудио-потоке.
- Биквад — RBJ cookbook, transposed direct form II (`runBiquad`), 7 видов; для фильтров
  частота зажимается в 15…19845 Гц, Q ≥ 0.05.
- Реверб — Schroeder: 4 комба с базовыми длинами `{1116, 1188, 1277, 1356}` + `k*37`
  и 2 оллпаса `{556, 441}`, масштаб `0.45 + 1.45*size`, предзадержка до 120 мс,
  буферы — единый вектор с офсетами.
- Шум — детерминированный LCG на узел (не трогает общий `randf()`).
- Перегрузки (`distortion`) — без оверсэмплинга; `pitchshift`/`formant` — гранулярные
  задержки (на больших интервалах «плавают»); лимитер — без look-ahead; всё блочное (~23 мс).
  Это заявленные ограничения (см. комментарий в `dsp.hpp`).
- **Все эффекты работают на 44.1 кГц** (`kRate = 44100` в `dsp.cpp`).

### 6.4 Куда цепочка прикрепляется (приоритет)

`attachVoiceDspLocked(v)` (вызывается при создании голоса, смене global/правил):

1. если `v.dspExplicit` (поставлено `setVoiceChain`) — ничего не меняем;
2. `soundChains_[v.name]` (правило по имени файла) → **клон** цепочки, `tracksGlobal = false`;
3. `globalChain_` не пуст → **клон** глобальной, `tracksGlobal = true` (следует за сменой
   `setGlobalChain`: при смене global все голоса без своего/правила переклонируются);
4. иначе `v.dsp.clear()` — голос сухой.

Целевые адреса (`setChain`/`clearChain`/`describeChain`): `master` (синонимы `mix`,`bus`),
`global` (`voices`,`all` — но в `clearChain` `all` = «сбросить глобальную», а `level` = `clearLevelDsp()`),
`voice:<id>`, `sound:<имя>`. `setChain` с `target="reset"` (в Lua-обёртке `dsp_set`) = `resetDsp()`.

| Функция | Что делает |
|---|---|
| `resetDsp()` (`dsp_reset`) | чистит master, global, правила, голосовые; сбрасывает имена |
| `clearLevelDsp()` (`dsp_clear("level")`) | правила `sound:*` + явные голосовые цепочки; master/global остаются |
| `dspMemoryBytes()` | байты всех delay-буферов (для `dsp_status`) |
| `dspChainCount()` | число непустых цепочек (master/global/правила/голоса) |
| `dspSummary()` | `dsp=on master=radio(7) global=dry rules=0 voices_with_fx=3/12` |

**Когда снимается уровень:** `Game::endMapSession()` вызывает `audio_.clearLevelDsp()`
(до этого `on_level_end`), поэтому правила и голосовые цепочки карты не переживают выход
в меню, а `master`/`global` переживают. `dsp_master`/`dsp_global` сохраняются в `config.ini`
(`[audio] dsp_master`, `[audio] dsp_global`, `[audio] dsp_sound.<имя>=…`) через `persistDsp`;
`setChain` из Lua **не** вызывает `persistDsp`.

### 6.5 Пресеты (38)

`presetNames()` печатает `dsp_presets`. Голосовые/пространственные: `none`, `radio`, `walkie`,
`telephone`, `megaphone`, `pa_system`, `helmet`, `lofi`, `vinyl`, `tape`, `vhs`, `underwater`,
`muffled`, `small_room`, `room`, `hall`, `cave`, `canyon`, `warehouse`, `cathedral`,
`radio_room`, `robot`, `alien`, `chorus_wide`, `flange_jet`, `phaser_sweep`, `tremolo_deep`,
`bit_arcade`, `dist_metal`, `overdrive`, `autowah_funk`, `ambient_swell`, `voice_comm`.
Мастер-шина: `master_punch`, `master_loud`, `master_tape`, `master_wide`, `master_radio`.

Полные spec-строки и справки — в таблице `kPresets[]` в `dsp.cpp:1221-1290` и в выводе
`dsp_presets` / `dsp_preset <имя>`. Пример (`radio`):

```
biquad kind=hp freq=300 q=0.9 | biquad kind=lp freq=3400 q=0.9 | distortion mode=hard drive=6 mix=0.55 output=-2 |
biquad kind=peak freq=1500 q=1.2 gain=3 | compressor threshold=-20 ratio=5 attack=4 release=90 makeup=4 |
noise level=-42 type=white | limiter threshold=-1.5
```

Master-пресеты рассчитаны на стерео (в них есть `stereowidth`/`crossfeed` в `master_wide`).
Пресет `none` — пустая цепочка (то же, что `off`).

## 7. Реверб-шина (в микшере, не в DSP-графе)

Отдельный простой стерео-комб: кольца по 4096 сэмплов, задержки 613 (L) и 709 (R) сэмплов
(13.9 и 16.1 мс), `feedback = 0.42`, выход `× 0.30`. Вход — `sendAcc` (сумма посылов
пространственных голосов: и pan-law, и binaural). Музыка и 2D-звуки в реверб **не** посылаются.
После реверба — master-DSP (то есть реверб проходит через master-цепочку).

### 7.1 Акустика окружения (`Environment`, cvar `snd_env`)

Вторая, более длинная реверб-ступень — по **зоне слушателя**. Её параметры считает `Game::updateEnvironment(dt)`
(10 раз в секунду, см. `game.cpp`), а рендерит микшер (`mix()`) до общего master-DSP:

| Поле `AudioEngine::Environment` | Смысл | open | corridor | room | hall |
|---|---|---|---|---|---|
| `wet` | доля сухого сигнала в посыл | 0.00 | 0.32 | 0.50 | 0.62 |
| `tail` | время затухания (гребёнки) | 0.30 | 0.46 | 0.60 | 0.80 |
| `damp` | приглушение высоких в петле | 0.65 | 0.42 | 0.52 | 0.30 |
| `size` | размер (длины гребёнок/оллпасов) | 0.40 | 0.34 | 0.56 | 0.92 |
| `lowCut` | ФНЧ-обрез входа («стены») | 0.25 | 0.55 | 0.30 | 0.12 |
| `brightness` | яркость возврата | 0.80 | 1.20 | 0.95 | 1.05 |
| `predelay` (мс) | задержка первого отражения | — | 5 | 9 | 22 |
| `roomTone` | процедурный «тон помещения» | 0.00 | 0.18 | 0.34 | 0.22 |

- Зона определяется 8 горизонтальными рейкастами (60 м) и лучом вверх: `ceiling` в 1.6…18 м
  считается крышей; `hall` — крыша ≥ 4.2 м и глубина ≥ 9 м; `corridor` — ≥ 4 пристеночных
  луча и глубина ≤ 7 м; иначе `room`; вне `boundsMin/Max` — `open`.
- `roomSend` пространственного голоса (0.30…1.00) зависит от дистанции: дальние голоса
  посылают больше. `envGain` — громкость сухого пути.
- Сетка: на канал 4 гребёнки (`29.7/37.1/41.1/43.7` мс × `0.62 + 0.9·size`) и 2 оллпаса
  (`5.0/1.7` мс), стерео-детюн правого канала 0.9, вход × `lowCut` HP, предзадержка до 180 мс.
  Возврат: `wet·1.15` в общий аккумулятор **до** master-цепочки.
- **Утечка уличного фона** (`leak`, 0..1) — `clamp(0.16 + 0.62·openFrac, 0.10, 0.85)`; в открытом
  месте = 1.0, в открытой подворотне 0.72. Амбиентный голос (`playAmbience`, не spatial)
  идёт в мастер с гейном `envLeakCur_` и панорамой `leakPanCur_` (проекция направления
  открытого неба на правую ось слушателя: дверь справа → фон слышен справа).
- `setEnvironmentEnabled(false)` (cvar `snd_env 0`) полностью выключает ступень: ни реверба,
  ни тона, ни приглушения амбиента.
- Диагностика: `env_status` в консоли (`zone=room wet=50% leak=24% leakPan=100% …`).

## 8. Музыка (`playMusic`/`openMusic`, `minimp3`)

- Ищет файл: `data/music/<имя>.mp3` → `data/<имя>.mp3` → `.txt` → без расширения, в
  `data/music/` и `data/`. ID3v2-тег пропускается.
- Инкрементальный декодер `MusicDec`: `mix()` дозакачивает PCM в кольцо `ring` (голова
  сдвигается без erase до исчерпания половины буфера); стерео сводится в моно; частота
  ресемплируется дробной позицией (`resamplePos`). Фейд-ин ~1.8 с (`musicFade_ += frames/44100*0.55`).
- Громкость: `musicGain_` (0.5 по умолчанию, cvar `snd_musicvolume`), далее общий `masterGain_` (`snd_volume`, обнуляется `snd_mute 1`).
- `stopMusic()` — `music_.clear()` + сброс декодера; `musicName()`/`musicPlaying()` для HUD/консоли.
- Если файла нет: `LOGW_C("audio", "music file not found: <имя>")` и тишина. Сейчас в
  `data/music/` может не быть mp3 — меню тогда играет тихо (это не ошибка).

## 9. Устройство вывода (`AudioDevice`, `audio.cpp:37-150`)

- Поток устройства создаётся `startAudioOutput(&audio_)` (в клиенте, не в тестах/сервере).
- **Windows**: WinMM `waveOutOpen` + 4 буфера по 1024 кадра (`WAVE_FORMAT_PCM`, 44.1 кГц,
  стерео, 16 бит), опрос `WHDR_DONE` каждые 2 мс (сон при отсутствии готовых буферов).
  Не удалось открыть — `LOGW_C("audio", "no audio output device (waveOutOpen failed) - silent")`.
- **POSIX**: `popen` первой доступной команды — `pacat --raw --format=s16le --rate=44100
  --channels=2 --latency-msec=40`, затем `aplay -q -t raw -f S16_LE -r 44100 -c 2`, затем
  `pw-cat --playback --format=s16 --rate 44100 --channels 2 --raw -`; первый тихий блок
  проверяет, что труба жива; если не нашлось — предупреждение про pulseaudio/pipewire/alsa-utils.
- Пока активен поток устройства, `deviceActive_ = true`, и `update(dt)` не двигает голоса
  (ими владеет только `mix()` в аудио-потоке). В тестах устройство не стартует — `mix()`
  вызывается вручную.
- `dump_audio <файл> [секунды]` — `dumpWav()`: `mix()` нужного числа кадров и запись WAV
  (RIFF, PCM 16 бит стерео 44.1 кГц); работает и без устройства.

## 10. Что проверяют тесты (блоки 8/9)

- 8: HRTF загружен (`48 taps/1982 dirs/13 elev`), фронт/тыл/верх различаются по пробе,
  ITD и баланс ушей согласованы, падение громкости с расстоянием, гейт по `maxDist`,
  доплер (знак/границы), задержка «скорости звука», окклюзия (`refreshOcclusion`),
  `probe3D`/`probeHrtf`, переполнение голосов (`maxVoices`), `dumpWav`.
- 9c/9d: таблица типов (23), пресеты (38), разбор spec/ошибки, `dsp_set/clear/describe`,
  приоритет правил/global/voice, `clearLevelDsp` vs `resetDsp`, персист в конфиг,
  память буферов, master-цепочка на миксе (dry ≠ wet по RMS).
- `refreshOcclusion` вызывается из `Game::tick` примерно 20 раз в секунду
  (таймер накопления, см. `game.cpp:1132`), а не из аудио-потока — иначе физика/мир
  гонялись бы с микшером.
- В `applyCvars` (`game.cpp:210-224`) настройки звука перекладываются в движок:
  `snd_volume`/`snd_mute` → master, `snd_musicvolume` → музыка, `snd_channels` → maxVoices,
  `snd_3d`, `snd_hrtf`, `snd_doppler`, `snd_occlusion`, `snd_speed_of_sound`, `snd_dsp`, `snd_env`.
  Дополнительно `game.cpp:246-248`: `snd_pitch` → `setPitchScale` (0.25…4 в `applyCvars`,
  cvar объявлен 0.5…2) и `snd_sfxvolume` → `setSfxGain` (0…2; действует на все
  не-музыкальные голоса, в том числе в бинауральном пути: `gBin = gainCur*normGain*mg*sfxGain_`).
