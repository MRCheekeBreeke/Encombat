# 14 — Физика: тела, статическая геометрия, контроллер игрока

Три файла: `src/core/physics.hpp` (205 строк) + `src/core/physics.cpp` (698 строк) —
твёрдые тела и статические коллайдеры; `src/core/player.cpp` (1286) + `player.hpp` (179) —
ходьба/капсула/шаг/склоны. Мир (`world.cpp`) даёт капсуле запросы `moveCapsule`,
`overlapsSolid`, `floorBelow` и рейкасты.

## 1. Две сущности

- **Dynamic** (`BodyKind::Dynamic`, `RigidBody`): ящики, бочки, выпавшее оружие, обломки,
  гильзы/гранаты — 6 степеней свободы: позиция, кватернион, скорость, угловая скорость,
  импульсы, трение, упругость, сон.
- **Static** (`StaticBox` / `AABB` в `staticGeometry_`): геометрия карты, террейн-прокси,
  твёрдые пропсы. Не участвуют в решателе, только запросы.

Формы тела (`BodyShape`): `Box`, `Sphere`, `Cylinder` (все — вертикальный цилиндр с
плоскими крышками). Масса: `setMass(m)` → `invMass = 1/m`, `dynamic = invMass>0 && kind==Dynamic`,
`updateInertia()` пересчитывает локальный и мировой тензор инерции:

| Форма | Инерция |
|---|---|
| Sphere | `I = 0.4 * m * r²` |
| Cylinder | `Ixz = m(3r² + h²)/12`, `Iy = 0.5 m r²` |
| Box | `Ix = m/12 (y²+z²)`, `Iy = m/12 (x²+z²)`, `Iz = m/12 (x²+y²)` (x,y,z — полные размеры) |

Мировая инерция: `invInertia = R * invInertiaLocal * Rᵀ` (обновляется каждый подшаг после
интеграции ориентации).

Поля тела (кроме стандартных): `restitution = 0.20`, `friction = 0.70`,
`linearDamping = 0.06`, `angularDamping = 0.14`, `sleeping`, `sleepTimer`,
`homePos`/`sleepPos`/`prevPos`, `prevWorldHalfExtents`, `collidesStatics`, `contacts`,
`grounded`, `ownerKind`/`ownerId` (владелец — для выпавшего оружия/гранат:
`removeBodyById(ownerId, ownerKind)`), `boundsWarned`.

`worldHalfExtents()` — проекция повёрнутого бокса на оси мира (`|R|·he`). `supportRadius()`
— `|halfExtents|` для бокса, `max(radius, halfExtents.y)` иначе (используется в
`raycastBodies` как сфера `0.95·r`).

## 2. Гравитация и глобальные ручки (`cvars phys_*`)

`Game::applyCvars` (`game.cpp:185-192`):

```cpp
float g = -getF("phys_gravity", 9.81f);
if (console_.hasCvar("sv_gravity")) g = -getF("sv_gravity", 800.0f) / 100.0f;   // 800 -> 8.0 м/с²
g_physics->setGravity(Vec3(0, g, 0));
g_physics->setFrictionScale(getF("phys_friction", 0.8f));
g_physics->setAirScale(getF("phys_airspeed", 30.0f) / 30.0f);
g_physics->setSubsteps(getI("phys_substeps", 0));
g_physics->setTimeScale(getF("phys_timescale", 1.0f));
```

> **Внимание:** `sv_gravity` (по умолчанию 800, «усл. ед.») **перекрывает** `phys_gravity`,
> потому что cvar `sv_gravity` зарегистрирован всегда. Фактическое ускорение свободного
> падения тел мира по умолчанию — `800/100 = 8.0 м/с²`, а не 9.81. `phys_gravity` начнёт
> действовать, только если убрать `sv_gravity` (сейчас — никак) или задать `sv_gravity 981`.
> У игрока своя гравитация — `phys_playergravity` = 15 м/с² (см. §5).

| cvar | умолч. | диапазон | что делает |
|---|---|---|---|
| `sv_gravity` | 800 | 0…3000 | делится на 100 → м/с²; **перекрывает** `phys_gravity` |
| `phys_gravity` | 9.81 | 0…30 | запасной, если `sv_gravity` нет |
| `phys_timescale` | 1.0 | 0.1…5 | `step(dt)` умножает `dt`; таймеры игры не трогает |
| `phys_friction` | 0.8 | 0…2 | множитель трения (статик, пара тел, террейн) |
| `phys_airspeed` | 30 | 0…200 | делится на 30 → множитель линейного/углового демпфирования |
| `phys_substeps` | 0 | 0…8 | 0 = авто (`ceil(dt/7мс)`, зажато 3…8) |

## 3. Широкофазный (broadphase) uniform-грид по статике

`rebuildBroadphase()` (= `buildGrid()`) вызывается после загрузки карты и спавна пропсов;
`addStaticBox` при уже построенном гриде вставляет бокс инкрементально и **будит все
динамические тела** (новая плита под спящим телом должна с ним разрешиться).

- Ячейка `gridCell_ = 8.0 м` (стартовое значение); грид растёт от `mn - cell` до `mx`,
  число ячеек капится `262144` — если больше, ячейка домножается на 1.5 и пересчитывается.
- Строка лога: `[physics] broadphase grid 27x9x31 cell=8.000000 statics=131`.
- `gridInsert(idx, box)` кладёт индекс бокса во **все** пересечённые ячейки (бокс в
  нескольких ячейках — норма).
- `gridQuery(q, out)` — **обязательно сбрасывает `out`** (`out.clear()` в начале!).
  Это исправление бага «становится тем медленнее, чем дольше играешь»: общий `scratch_`
  не чистился вызывающим, и список статиков рос с каждым подшагом каждого тела.
  При правке не убирайте `clear()` и не полагайтесь на очистку снаружи.
- `queryStatics(q, out)` — `gridQuery` + sort + unique; без грида — линейный проход.
- `raycastStatic(origin, dir, maxDist, hit, normal)` — slab-тест AABB по кандидатам из
  грида, отсечение по `AABB` отрезка (3D-DDA не по шагам, а через список ячеек);
  возвращает ближайшее пересечение и нормаль грани.

## 4. Решатель (`PhysicsWorld::step(float dt)`)

```
dt *= timeScale_
if (!gridBuilt_) buildGrid()
dt = min(dt, 0.05)                         // защита от «спайка» при подвисании
substeps = substeps_ > 0 ? clamp(substeps_, 1, 8) : clamp(ceil(dt / 0.007), 3, 8)
h = dt / substeps
for s in substeps:
    for each body:
        пропуск Static / !dynamic
        если sleeping:
            |pos - sleepPos| > 0.02 → разбудить
            иначе проверить опору под телом в статике (окно ±2 м, допуск |bottom - top| < 0.25)
            либо в террейне (|bottom - g| < 0.25); нет опоры → разбудить
            всё ещё спит → continue
        v += g * h; v *= max(0, 1 - linearDamping*airScale*h); w *= ... 
        clamp |v| ≤ 40 м/с, |w| ≤ 40 рад/с
        prevPos = pos; prevWorldHalfExtents = worldHalfExtents()
        pos += v*h; orient = normalize(q + 0.5*h*Quat(w,0)*q)
        invInertia = R * invLocal * Rᵀ
        contacts = 0; grounded = false
        если collidesStatics:
            gridQuery(AABB(pos ± he ± 0.05), scratch_)
            снимок pBefore; resolveStatic для всех кандидатов
            если тело сдвинулось > 1e-4 — второй проход (угол на двух гранях)
            resolveTerrain(body)
        clampToBounds(body)
    // пары тел (O(n²) с отсечением: если НИ ОДНО не может двигаться — пропуск)
    для i<j: если (i динамич. && !спит) || (j динамич. && !спит): resolvePair
    // сон
    для каждого динамического неспящего:
        still = |v| < 0.08 && |w| < 0.35
        supported = contacts > 0 || grounded || |v.y| < 0.08
        if still && supported: sleepTimer += h; if > 0.45 → sleeping = true, v=w=0, sleepPos = pos
        else sleepTimer = 0
```

Детали, которые легко упустить при правке:

- **Сон 0.45 с**: порог `|v| < 0.08 м/с`, `|w| < 0.35 рад/с`; условие опоры включает
  `|v.y| < 0.08`, потому что решатель выталкивает тело на `depth + 0.0005` каждый подшаг,
  и на следующем подшаге `contacts` может быть 0 (контакт уже «разведён»).
- **Триггер пробуждения `applyImpulse`**: `dv = |J|·invMass > 0.25 м/с` — только тогда
  `sleeping = false, sleepTimer = 0`. Опорный импульс покоя ≈ `g·h ≈ 0.05 м/с`, поэтому
  порог 0.25 его не задевает (иначе покоящиеся тела никогда не засыпали). Любой внешний
  вызов `applyImpulse` с меньшим `dv` тело не будит — для гарантированного пробуждения
  используйте `phys_wake` или удар > 0.25 м/с.
- **`prevPos`/`prevWorldHalfExtents`** нужны для выбора грани входа бокса в статику.
- **Террейн**: `resolveTerrain` берёт высоту в 4 углах footprint, поднимает тело на
  максимум, обнуляет `v.y < 0`, гасит горизонтальную скорость
  `fr = max(0, 1 - friction*frictionScale*0.55)`, `w *= 0.90`, ставит `grounded`.
- **Статистика** `lastStats()`: `substeps`, `contacts`, `pairTests`, `awake` — печатается
  `phys_dump`/диагностикой.

### 4.1 Контакт со статикой

- **Сфера** (`contactStatic`): ближайшая точка бокса к центру, нормаль `(c - q)/|c-q|`,
  глубина `r - dist`; если центр внутри — выход через ближайшую грань.
- **Цилиндр**: вертикальный отрезок `[pos.y - hh, pos.y + hh]` радиусом `r`; кандидаты —
  верхняя/нижняя крышки (`box.max.y - yLo`, `yHi - box.min.y`) и бок
  (`r - hd`, где `hd` — расстояние в XZ до бокса); побеждает минимальная глубина.
- **Бокс**: 6 глубин по осям; если на предыдущем подшаге тело было отделено по оси —
  выбирается **эта ось** («вход»), иначе минимальная глубина; коррекция `pos += n*(d+0.0005)`.
  Точка контакта — центроид опорных углов (8 углов в мире, проекция на `n`, те, что в
  пределах `minProj + 0.01`).
- Импульс: `e = restitution` только при `vn < -1.6 м/с`, иначе 0 (нет дребезга на покое);
  трение Кулона `μ = friction * frictionScale_`, зажим `|jt| ≤ j·μ`.
  Дополнительно: для сфер `w *= 0.985`, для цилиндров `w *= 0.93` при `n.y > 0.5`,
  при `|v| < 0.06` — `v *= 0.90`; для боксов `w *= 0.90` при трении,
  `|v| < 0.14 → v *= 0.90`, `|w| < 0.7 → w *= 0.82`.
- Между телами (`resolvePair`, AABB-приближение, минимальная ось перекрытия): импульс
  `e = 0.15` при `vn < -1.2`, трение `μ = 0.45 * frictionScale_`; массы делят позиционную
  коррекцию пропорционально `invMass`.

### 4.2 Границы мира (`clampToBounds`)

Если карта задала `setBounds(min, max)` и тело вышло за `x/z` или `y < min.y`:
- тело возвращается в `homePos` (или, если `homePos` вне бокса, зажимается в бокс и
  «пере-домляется» с предупреждением **один раз** — `boundsWarned`);
- сбрасываются `orient = identity`, `v = w = 0`, `sleeping = false`, `invInertia = invInertiaLocal`;
- `respawnCount_++` (`PhysicsWorld::respawns()`; видно в `phys_dump`).
Каждое возвращение пишет `[physics] body N left the level, restored to spawn`.

## 5. Игрок (`src/core/player.cpp`)

`Player::pos` — **ноги**; камера `pos + (0, eyeBlend + landDip, 0)`; капсула занимает
`[pos.y, pos.y + stanceHeight()]` с радиусом **0.34 м** во всех стойках.

| Стойка | `eyeHeight` | `stanceHeight` | скорость (cvar) |
|---|---|---|---|
| Stand | 1.68 | 1.80 | `phys_runspeed` 4.8 / `phys_sprintspeed` 7.2 |
| Crouch | 1.10 | 1.15 | `phys_crouchspeed` 3.0 |
| Prone | 0.42 | 0.60 | `phys_pronespeed` 1.5 |

`eyeBlend` сглаживает высоту глаз (`dt*12`), `landDip` даёт просадку камеры при
приземлении (`|vel.y| > 3` → до 0.10 м, затухает `dt*10`).

### 5.1 Движение (порядок в `Player::update`)

1. **Желаемая скорость**: `wish = normalize(±fwd ± right) * speed`, где `speed` зависит от
   стойки/спринта, при прицеливании `×0.6`. `fwd = (-sin yaw, 0, -cos yaw)`,
   `right = (cos yaw, 0, -sin yaw)`.
2. **Тяга/ускорение**: `accel = onGround ? moveAccel * friction : airAccel * airControl`;
   `vel.xz = lerp(vel.xz, wish.xz, min(1, dt*accel))` (в воздухе — Quake-образное сохранение
   импульса; `phys_friction` здесь — сцепление с землёй, не путать с `phys_playerfriction`).
3. **Скользкий склон**: если `onGround && world.hasTerrain()`, `steep = 1 - normal.y`;
   при `steep > 0.30 && slideSlope > 0` добавляется `downhill * (steep-0.30) * 34 * slideSlope * dt`,
   спринт сбрасывается. (`phys_slideslope`, умолч. 1.0.)
4. **Прыжок**: `jumpBuffer = 0.12 с` по нажатию Space; прыжок только при
   `onGround && stance != Prone && vel.y <= 0.01`; `vel.y = phys_jump` (5.4);
   `phys_autojump 1` — удержание Space перепрыгивает сразу при касании земли.
5. **Гравитация**: `vel.y -= phys_playergravity(15) * dt`, предел `-terminalVel = -55`.
6. **Интеграция с капсулой**: `world.moveCapsule(feet, feet + vel*dt, 0.34, stanceHeight(), resolved)`.
7. **Шаг вверх** (ступеньки/бордюры/ящики ≤ `phys_stepheight` = 0.45 м): если на земле и
   горизонтально тело остановлено > 0.02 м — пробуем с позиции `feet + (0, stepHeight, 0)`:
   `overlapsSolid` → `moveCapsule` → `floorBelow(..., stepHeight + 0.05, fy)`;
   если `fy` в пределах `[nextFeet.y + 0.02, nextFeet.y + stepHeight + 0.02]` — встаём на
   `(upRes.x, fy, upRes.z)`, `stepSmooth = gain` (сглаживает камеру).
8. **Земля**: `floorBelow(resolved - (0 или 0.12), capR, 0.25, lastFloorY)`; `onGround` =
   `floorExists && vel.y <= 0.01 && (resolved.y - lastFloorY) < 0.06`, или шаг вверх.
   Снап на пол, если `resolved.y < lastFloorY`; при `vel.y < 0` — обнулить; при падении
   `vel.y < -3` — `landDip`.
9. **Потолок**: если `vel.y > 0` и `resolved.y < nextFeet.y` — `vel.y = 0`.
10. **Защита от провала**: `pos.y < -30` → `pos = world.spawnPos(id)`, `vel = 0`.

`noclip` (проход сквозь стены): `vel = желаемая скорость` без гравитации, скорость
`14 * noclipSpeed`, Shift ×2.5 (`player.cpp:608-621`); капсула не используется.

### 5.2 Капсула против AABB (`capsuleVsAABB`, `physics.hpp:86-136`)

Вертикальная капсула = отрезок `[foot.y + r, foot.y + height - r]` + радиус `r`.
Считаются `dx, dz` (расстояние центра до footprint бокса) и `dy` (до отрезка по высоте);
если `sqrt(dx²+dy²) ≥ r` — нет контакта. Иначе выталкивание по направлению ближайшей
точки, при полном перекрытии — по грани с минимальным проникновением из шести.
`World::moveCapsule` (`world.cpp:703-735`) делает до **4 итераций**: по кандидатам из
`queryStatics` выталкивания + «ноги не ниже террейна» (`resolved.y = max(resolved.y, heightAt)`).

**Игрок против динамических тел.** После статики тот же `moveCapsule` проходит по
`g_physics->bodiesMut()` (только `dynamic && collidesBodies`): отбраковка по сфере
(`supportRadius + r`) и по высоте, затем `capsuleVsAABB` и выталкивание капсулы; на тело
прикладывается импульс `applyImpulseAt` по горизонтальной проекции толчка
(`dir * (playerMass * mass * 0.55)`, доля поглощения `min(0.85, 9/max(1,mass))` — лёгкая
бочка (12 кг) едет, тяжёлый ящик почти стоит), спящее тело будится. Без этого прохода бочки
и ящики были для игрока призраками: сквозь них проходили, хотя пули и гранаты их видели.
Результат проверяется в `tests.cpp` (блок 8-overlay3: «player shoves a barrel by walking into it»).

### 5.3 Запросы мира (`world.cpp`)

| Метод | Что делает |
|---|---|
| `moveCapsule(from, to, r, h, resolved)` | 4 итерации `capsuleVsAABB` + террейн; возвращает `collided` |
| `overlapsSolid(foot, r, h)` | есть ли пересечение с любым статиком (`any`) |
| `floorBelow(foot, r, maxDrop, floorY)` | максимум `b.max.y` среди статиков, пересекающих footprint по XZ и `b.max.y ≤ foot.y + 0.02`, не ниже `foot.y - maxDrop`; также учитывает террейн `heightAt` (см. `world.cpp:749+`) |
| `traceSegment(p0, p1, …)` / `raycast` | луч по статике (и телам), для пуль/окклюзии/взаимодействия |

## 6. Производительность и тест «долгая сессия»

`tests.cpp:1420-1445` (блок «long-session»): 60 единиц выпавшего оружия роняются на кучу,
60·8 тиков — засыпают (проверяется `sleeping >= dynamicCount - 5`), затем **600 тиков** по
куче: замер печатает `long-session: 600 ticks over 67 dropped bodies in 43.18 ms`
(реальный вывод прогона 456/456 на этой машине) и проверка требует **< 600 мс**
(10 с симуляции < 0.6 с CPU). То есть ≈0.07 мс на тик при 67 динамических телах.
Регрессии, которые этот тест ловит: рост `scratch_` в `gridQuery`, мёртвый сон из-за
`contacts > 0`, пересчёт пар между спящими телами, второй проход резолва без изменения позиции.

## 7. Что изменено относительно «наивной» физики (история фиксов)

Комментарии в коде подробно объясняют три бага, которые уже исправлены; полезно знать,
чтобы не вернуть:

1. **`gridQuery` без `out.clear()`** → `scratch_` рос без предела, время тика линейно росло
   с длительностью сессии (см. §3).
2. **Сон, сбрасываемый опорным импульсом** → покоящиеся тела не засыпали (см. §4,
   порог `dv > 0.25` в `applyImpulse`).
3. **Тело вне границ с `homePos` тоже вне границ** → тысячи предупреждений в секунду;
   теперь тело паркуется в ближайшую точку бокса и предупреждает один раз (см. §4.2).
4. **Половина кучи тел «гуляет» на 0.5 мм** из-за `depth + 0.0005` → условие сна включает
   `grounded || |v.y| < 0.08` (см. §4).
