# 10 — Архитектура (разработчику)

## Общая картина

Encombat — один исполняемый движок (`src/core/*.cpp` + `*.hpp`, 53 файла, 25 204 строки; весь `src/` — 28 420) и три
тонких входа: клиент (`src/app_main.cpp`), сервер (`src/server_main.cpp`), тесты
(`src/tests.cpp`, 2905 строк). Никаких сторонних SDK: OpenGL 3.3 объявлен руками
(`third_party/gl_api.cpp` + `third_party/gl_headless/GL/gl.h` для сборки без GL), Lua 5.4
(onelua), glm, miniz (deflate), minimp3, stb_image / stb_image_write / stb_truetype — всё
лежит в `third_party/`.

```
src/
  main.cpp, main.hpp        main(): разбор аргументов, runClientApp(), runDedicatedServer()
  app_main.cpp              main() клиента → runClientApp(...)
  server_main.cpp           main() сервера → runDedicatedServer(...)
  tests.cpp                 автономный набор проверок (573)
  core/
    common.hpp              Vec3/Mat4/Quat/Color (на glm), clampf/lerpf/randf, split/trim/lower
    globals.hpp/.cpp        «глобальные» указатели подсистем (g_renderer, g_audio, g_physics,
                            g_particles, g_ballistics, g_console, g_script, g_game, g_window, …)
    game.hpp/.cpp           Game: композиция ВСЕХ подсистем + логика сессии/карты/тика/рендера
    console.hpp/.cpp        Console: команды, cvar-ы, редактор строки, вывод, стили
    commands.cpp            Game::registerCommands(): 258 регистраций команд + 109 cvar-ов
    config.hpp/.cpp         Config: INI-парсер (read/write/keys)
    log.hpp/.cpp            Log: уровни, файл сессии, ротация, краш-хендлеры, повторные строки
    window.hpp/.cpp         Window: Win32 / X11 / headless, ввод, клавиатура/мышь, курсор
    input.hpp/.cpp          Input: состояние клавиш/мышей, текст, press/release/down/pressed
    renderer.hpp/.cpp       Renderer: OpenGL 3.3 + программный растеризатор, батчи, света, тени
    texture.hpp/.cpp        Archive (.epk), TextureManager (.etx → GL/soft)
    model.hpp/.cpp          ModelManager (.emd: вершины, кости, скины, анимации)
    text.hpp/.cpp           Text: ttf через stb_truetype, кэш глифов, draw/drawCentered/…
    audio.hpp/.cpp          AudioEngine: микшер, HRTF, окклюзия, реверб, музыка (minimp3)
    dsp.hpp/.cpp            DSP: граф эффектов (23 типа), парсер spec, 38 пресетов
    physics.hpp/.cpp        PhysicsWorld: 6-DOF тела, широкофазная сетка, сон, капсула vs AABB
    ballistics.hpp/.cpp     Ballistics: пули, гранаты, ракеты (интегратор + колбэки)
    world.hpp/.cpp          World: загрузка .elvl (v7), рельеф, трейсы, капсула, рендер мира
    weapons.hpp/.cpp        WeaponDef/WeaponInstance/WeaponLibrary/AttachmentDef, effective()
    player.hpp/.cpp         Player: движение, стойки, оружие, view-модель, гранаты
    particles.hpp/.cpp      ParticleSystem: частицы, декали, 3D-квады, screen-effects
    lights.hpp/.cpp         LightSystem: статические и динамические точечные источники
    hud.hpp/.cpp            HUD: компас, миникарта, оптика, патроны, промпты
    menus.hpp/.cpp          Menus: сплэш, подменю, плитка режимов, пауза, загрузка, настройки, F1-тест уровней
    net.hpp/.cpp            NetServer/NetClient: UDP, ENC1-пакеты, Query/Info
    script.hpp/.cpp         Script: Lua-мост (глобалы, API уровня, хуки, weaponDefs)
```

### Потоки данных (кто кого знает)

- `Game` владеет **всеми** подсистемами как членами (Console, Script, World, Player,
  WeaponLibrary, ParticleSystem, LightSystem, HUD, Menus, AudioEngine, NetServer, NetClient).
  Инициализация — `Game::init()`: `g_console = &console_`, `g_script = &script_`, `g_game = this`,
  `Log::init`, `script_.init(dataDir_)` (грузит `data/scripts/*.lua`), `weaponLib_.init(...)`,
  `registerCommands()`, создаёт `PhysicsWorld`/`Ballistics` с колбэками в Game, `TextureManager`
  (читает `assets.epk` или отдельные файлы).
- **Синглтоны-указатели** (`globals.hpp`) — компромисс: `physics`, `ballistics`, `particles`
  создаются через `new`, а остальные живут внутри `Game`; указатели работают только после
  `Game::init()`. В тестах `Game` создаётся на стеке и в конце `shutdown()` обнуляет все
  указатели. **Не сохраняйте** эти указатели между сессиями.
- `AudioEngine` и микшер работают в отдельном потоке (WinMM или popen-pipe на Linux);
  с игровым потоком общаются через мьютекс (`AudioEngine::lock` — внутри) и атомарные
  флаги. `setListener`, `playAt`, `refreshOcclusion`, `update` вызываются из игрового потока.
- `Script` (Lua) — глобальные `g_script`/`g_console`; сам Lua-стейт не потокобезопасен и
  вызывается только из игрового потока.
- `Renderer` — единственный, кто знает про OpenGL; на софт-режиме те же вызовы идут в
  CPU-растеризатор (`software_`), поэтому игровой код один.

## Поток кадра

### Клиент (`main.cpp::runClientApp`)

```
Log::init(data/encombat.log)
Window::create (--gl → OpenGL, иначе --software; при неудаче fallback GL→software)
Game::init(dataDir, dedicated=false, softwareRenderer, readOnlyConfig=false)
showMenu(Splash); menus.refresh(); музыка меню
--exec "<cmd>" (опционально; может загрузить карту)
startAudioOutput()
while (!wantsQuit):
    dt = min(dt, 0.05)
    input.poll (window)
    game.handleInput(input)      # консоль, меню, пауза, Esc, F3
    game.tick(dt)                # логика (см. ниже)
    game.render()                # мир, view-модель, HUD, меню, консоль
    presentSoftware() / swapBuffers()
    vsync-пауза для софт-рендера (16667 мкс) при r_vsync=1
shutdown → Log::shutdown → saveSettings
```

Важно: `--exec` выполняется **до** запуска звука и первого тика; поэтому `--exec "map X"`
уже даёт карту, а `--exec "dsp_master radio"` — цепочку до первой карты.

### `Game::tick(dt)` по шагам

1. FPS-счётчик (окно 0.5 с), сервис буфера обмена (Ctrl+C/V консоли).
2. **Dedicated-ветка**: `now_ += dt`, `physics->step`, `ballistics->update`, запись демо
   (30 Гц), `server_.pump()`, статус раз в 30 с → `return`.
3. **Загрузка** (`loading_`): тикает таймер загрузки, `loadProgress_`, по концу
   `finishMapLoad()` → `beginPlay()` → `return` (мир уже отрисован под оверлеем).
4. **Пауза**: `particles_.update(0)`, `return`.
5. `now_ += dt`, `lights_.update`, `physics->step(dt)`, `particles_.update(dt)`.
6. Аудио: `setListener(camera.pos, yaw, pitch)`, `setListenerVel(vel)`; **окклюзия** каждые
   0.05 с (`refreshOcclusion` с колбэком-трейсом: 0 — чисто, 0.5 — одна сторона открыта,
   1.0 — перекрыто); `updateAmbience(dt)`; `audio_.update(dt)` (тикает музыка, DSP-цепи).
7. `g_ballistics->update(dt)`; голоса ракет (`rocket_loop`) — `playAtVel`/`updateVoice`,
   остановка исчезнувших.
8. **Игровая ветка**:
   - если `levelFreePlayer_` (скриптовая карта, `snd_test`): только `on_level_tick(dt)`;
   - иначе: выбор поверхности шагов по полу под игроком (металл/дерево/гравий/трава/снег → иначе
     рельеф → иначе `concrete`), `player_.update(...)` (ввод разрешён только если консоль
     закрыта: `!fullOpen && !stripOpen`), взрыв гранаты в руке (`grenadeBlowupPending`),
     `updateGrenades`, `updatePickup`, демо-воспроизведение/запись, `server_.pump()`,
     `client_.pump()`, рассылка состояния сервера с частотой `net_rate`, `F` →
     `interactPickup()`, `N` → ПНВ (если `nightVisionReady_`), `setNightVision`/`setDamageFlash`
     в рендере, `on_level_tick(dt)` для скриптов обычных карт.
9. Отложенный выход из карты (`deferLeave_` от `leave_level()`): `leaveToMenu()`.

### `Game::render()`

```
если dedicated или нет рендерера → return
если inGame или loading:
    камера игрока, туман/небо карты, setLightScale(night ? 0.22 : 1.0), lightDir (солнце/луна)
    syncLights (выбор и загрузка ближайших источников), setSky
    beginFrame(sky)
    pass 0: world.render (боксы, декор, пропы, рельеф), renderSunShadows (проецируемые тени),
            оружие на полу (из RigidBody или покой), гранаты (LED), трассеры (fx_tracer),
            декали, 3D-частицы; flushPass(0)
    pass 1: view-модель игрока (свой depth-буфер) — если не loading и viewModelVisible_;
            flushPass(1)
    endFrame()
    если loading: renderLoading (арт карты loading_<map>.png или живой кадр, градиент, имя, полоса) → return
    beginBatch2D: HUD (или caption скриптового уровня), 2D-частицы, FPS/время, пауза
    flushBatches2D()
иначе (меню):
    фон-камера (0,1.7,10), тёмный цвет, beginFrame → endFrame, beginBatch2D, menus_.render
консоль: attachText, wrapWidth = width/8.2; полная/полоса; flushBatches2D
бейдж «ЖУРНАЛ: N ( ~ )» если есть непрочитанные предупреждения
```

## Жизненный цикл карты

```
requestMap(name, 0.6)      # из меню/консоли: endMapSession() → world_.load() → loading_=true,
                           # камера на spawnPos(0), menus_.showLoading(name, tex) → арт loading_<name>.png, stopMusic()
  tick: loadRemain_ -= dt → по нулю finishMapLoad()
finishMapLoad() → beginPlay(name)
beginPlay(name):
    сброс inGame_/paused_/loading_, меню None, музыка off, player_ = Player{}
    pos = spawnPos(0) - (0,1.7,0) (спавн — точка глаз), yaw = spawnYaw(0)
    колбэки игрока: onFootstep (лог), onSwitchRequest (switchWeapon), onMuzzleFlash (свет)
    вызов runMapScripts() — Lua-скрипты из .elvl (базовый слой → оверлеи), они могут:
        freeze_player, hide_hud, hide_viewmodel, set_caption, dsp_set, play_at, leave_level
    если mapScripted_ → on_level_start(name)
    стартовый набор (если !levelFreePlayer_): AK-M82 (слот 0, резерв 5.45x39 = 180) +
        Kestrel .45 (слот 1, .45ACP = 72)
    очистка частиц/гранат/баллистики, spawnGroundWeapons(), server_.setMapName
    nightVisionReady_ = level.nvAvailable (флаг 2)
    spawnMapLights() — лампы из декоров
    предзагрузка звуков (эмбиент + фолио) чтобы не было фризов
    hud_.setMessage("MAP: ..."), on_map_load(name), лог «spawned on ... at x,y,z»
startMap(name)  — то же без экрана загрузки (консоль, тесты)
endMapSession() — полная выгрузка: физика (clear), свет, фонарь, оружие на полу, гранаты,
    частицы, баллистика, world_.unload(), audio_.stopAll(), on_level_end →
    dropHooksFrom(hookMark_) → clearLevelDsp() → сброс caption/loading/frozen/inGame
leaveToMenu()   — endMapSession + showMenu(returnScreen_) (Спецоперации/Кампания/МП/Сплэш)
```

## Консоль и cvar-ы

- `Console::registerCommand(name, fn, help)` — команда это `std::function<std::string(const
  std::vector<std::string>&)>`; возвращаемая строка печатается как вывод (вывод — зелёный).
  Ошибки — исключение → «Error: …».
- `Console::setCvar(name, value, fire=true)` — изменение вызывает обработчик, если он задан
  (`setCvarHandler`), именно так `phys_*`, `snd_*`, `r_*` применяются на лету через
  `Game::applyCvars()`. `applyCvars()` идемпотентен: читает cvar-ы и раздаёт значения в
  player/audio/renderer/particles.
- Разбор строки: `;` разделяет команды (вне кавычек), кавычки `"…"` группируют слова,
  `$cvar` и `+`/`-` поддерживаются для числовых cvar-ов, `alias` расширяется при вызове.
- История (`history`), автодополнение (`complete`), `exec file.cfg` — построчно.
- **`g_console` один для всего**: `script.cpp` использует общий `enc::g_console` из
  `globals.hpp` (раньше там был свой `static g_console`, из-за чего `register_command` из Lua
  молча ничего не регистрировал — исправлено; теперь в логе `registered 258 commands`).
  Аналогично `g_script` — общий указатель из `globals.hpp`, `Script::init()` его больше не
  затеняет.

## Карта соответствий: «где что искать»

| Хочу изменить | Файл | Ключевые места |
|---|---|---|
| Консольную команду / cvar | `src/core/commands.cpp` | `C("имя", "справка", lambda)`; cvar — `Cvar("имя", "значение", "справка", min, max)` |
| Поведение при изменении cvar-а | `commands.cpp` (обработчик) + `Game::applyCvars` (`game.cpp:176`) | |
| Старт карты / загрузка | `game.cpp:366` (`startMap`), `:380` (`beginPlay`), `:668` (`requestMap`) | |
| Выгрузка карты | `game.cpp:619` (`endMapSession`), `:656` (`leaveToMenu`) | |
| Тик и рендер | `game.cpp:1068` (`tick`), `:1647` (`render`) | |
| Скриптовый оверлей/caption | `game.cpp:603` (`renderScriptOverlay`) | `caption_`, `captionSub_` |
| Ввод (клавиши игры) | `game.cpp:1913` (`handleInput`), `:1789` (`handleConsoleInput`) | |
| Ввод (внутриигровые действия) | `player.cpp:390+` (`Player::update`) | |
| Стрельба/модули/гранаты | `player.cpp:187` (`fireModule`), `:233` (`fire`), `:343` (`startGrenadeHold`), `:358` (`releaseGrenade`) | |
| View-модель и анимации | `player.cpp:880+` (`viewPose`, `renderViewModel`) | клипы idle/inspect/draw/reload/fire/melee |
| Подбор/выброс | `game.cpp:999` (`interactPickup`), `:1040` (`updatePickup`), `:806` (`giveWeaponDropping`) | |
| Взрывы/попадания | `game.cpp:862` (`onExplosion`), `:933` (`onBulletImpact`) | |
| Определения оружия/модулей | `data/scripts/weapons.lua`, `attachments.lua` + `weapons.cpp` (парсинг ключей) | |
| Эффективность модулей | `weapons.cpp:180` (`WeaponLibrary::effective`) | |
| Тексты HUD/компаса/оптики | `hud.cpp` | |
| Меню/сплэш/пауза/загрузка | `menus.cpp` | |
| Звук/DSP | `audio.cpp`, `dsp.cpp`, `dsp.hpp` | см. раздел 13 |
| Физика | `physics.cpp` | см. раздел 14 |
| Баллистика | `ballistics.cpp` | см. раздел 14 |
| Рендер GL/софт | `renderer.cpp` | см. раздел 15 |
| Форматы | `texture.cpp` (epk/etx), `model.cpp` (emd), `audio.cpp` (ews/ehrf), `world.cpp` (elvl) | см. раздел 11 |
| Lua-API | `script.cpp` | см. раздел 12 |
| Тесты | `tests.cpp` | см. раздел 17 |
| Генерация ассетов | `tools/make_assets.py` и др. | см. раздел 16 |

## Где хранится состояние сессии

- `Game`: `now_`, `fps_`, `loading_/loadRemain_/loadTotal_/pendingMap_`, `paused_`,
  `returnScreen_`, `noclip_/god_/showFps_/nightVisionReady_`, `mapScripted_`,
  `levelFreePlayer_`, `hudVisible_`, `viewModelVisible_`, `caption_/captionSub_`, `hookMark_`,
  `settings_`, `persistConfig_`, `netRate_/netTimer_`, состояние демо (`rec*`, `demo*`),
  `ambSound_/ambTimer_`, `occTimer_`, `rocketVoices_`, `fx*` тюнинги.
- `Player`: позиция/скорость/углы, стойка, `stamina/exhausted`, `slots[2]`+`reserve`,
  `fragCount/flashCount`, `grenadeHeld/cookFuse`, `wModuleAmmo/moduleReloading`,
  `reloading/reloadTactical/reloadAnimLen`, `adsBlend/adsZoomSmooth/sprintFovBlend`,
  `inspectTimer/idleTime`, `damageFlash/health/deaths`, `noclip`, `nightVision`.
- `World`: `level_` (структуры уровня, включая `scripts`, `deps`, `terrain`, `nvAvailable`),
  `current_`, `bounds`, `hitTargets_`, кэш текстур/моделей.

## Правила, которые стоит помнить при правках

1. **Никаких «магических» имён карт в движке**: карта может всё через Lua-API уровня;
   исключения — только выбор эмбиент-звука по имени карты (`beginPlay`) да `snd_test`
   в тестах.
2. **Все изменения cvar-ов должны применяться через обработчик** (или `applyCvars`), и
   сохраняемые — через `saveSettings`/`persistDsp`, с проверкой `persistConfig_`.
3. **Тесты создают `Game` с `readOnlyConfig=true`** — никакой записи в `data/config.ini`.
   Демо-каталог у тестов тот же (`data/demos/`), поэтому демо-блок пишет
   `demo_selftest.edm` и **удаляет** его в конце (`tests.cpp:1712`); новый демо-тест обязан
   делать так же, чтобы не оставлять файл в поставке.
4. **Логи — через макросы** `LOGC_I/LOGC_W/LOGE_C/LOGD_C(category, msg)` (клиент) и
   `LOGS_*` (сервер). Не `std::cout`.
5. **Время** — только `dt`/`now_` из тика; реальное время (`std::chrono`) — только в
   `main.cpp` для пейсера и в аудиопотоке.
6. **Поток аудио** не трогает игровые структуры: ему отдают копии/указатели под мьютексом.

## Процесс запуска сервера

`runDedicatedServer` (`main.cpp`): `Game::init(dataDir, dedicated=true, software=true,
readOnlyConfig=false)`, затем `setLogPath(data/server.log)` до init, команда `map <map>`
(по умолчанию из `sv_map`), `sv_start <port>`, цикл 60 Гц (`tick(1/60)`), чтение stdin
(`select`/`ReadFile` построчно → `console.execute`), `status` раз в 30 с, `quit` — выход.
`encombat_server` не создаёт окно и не рендерит (`dedicated_` → `render()` пуст).
