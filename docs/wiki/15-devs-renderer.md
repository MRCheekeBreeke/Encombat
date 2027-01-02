# 15 — Рендерер: два бэкенда, проходы, батчи, счётчики

`src/core/renderer.hpp` + `src/core/renderer.cpp` (**2405 строк** — самый большой файл
проекта). Один класс `enc::Renderer` с **двумя бэкендами** за общим API:

- **OpenGL 3.3 core** (`init(false)`) — обычный путь клиента, шейдеры GLSL 330 core;
- **Software** (`init(true)`, `--software` или fallback при недоступном GL) — CPU-растеризатор
  в RGBA8-фреймбуфер **1280×720** (`w_ = 1280, h_ = 720` по умолчанию), без окна;
  используется тестами (`encombat_tests`), сервером и как аварийный режим.

Выбор бэкенда — `src/main.cpp` (`runClientApp`) по `[video] renderer=auto|gl|software`
(команда `renderer`, cvar `r_software`): `auto` пробует GL и при отказе уходит в софт;
`software` — сразу CPU. GL-контекст и окно даёт `third_party/gl_headless`/платформенный
слой (`g_window`), сам рендерер окна не знает.

## 1. Публичный API (`renderer.hpp`)

### 1.1 Жизненный цикл кадра

| Метод | Что делает |
|---|---|
| `init(software)` | софт: выделяет `fb_` (W·H·4 = 255), `zbuf_`; GL: `glEnable(DEPTH_TEST)`, **выключает `GL_CULL_FACE`** (меши боксов/моделей имеют смешанный обход), включает `GL_BLEND` (SRC_ALPHA/ONE_MINUS_SRC_ALPHA), `setupShaders()`, VAO/VBO/UBO-подобные буферы `vbo_/ebo_/uvbuf_/nbuf_/vcbuf_`, `resolveUniforms()` (все `glGetUniformLocation` один раз), лог `renderer initialised (OpenGL <версия>)` или `renderer initialised (software framebuffer 1280x720)` |
| `resize(w,h)` | меняет размеры, пересоздаёт буферы |
| `beginFrame(clear)` | обнуляет `stats_`, `pass_=0`, `tris_.clear()`, считает 6 плоскостей фрустума в `frustum_`; софт → `cpuSky(clear)` (небо/градиент), GL → `glClear` + кэш `viewMat_/projMat_` + отрисовка скай-панорамы `progSky_`, если задана `setSky(texId)` (equirect 2:1, глубина выключена) |
| `beginPass(id)` | `0` — мир; `1` — модель оружия (view model): софт — `flushTriangles()` и при `id==1` очистка `zbuf_`, GL — `glClear(GL_DEPTH_BUFFER_BIT)` (у оружия свой диапазон глубины, оно никогда не режется стеной/частицами) |
| `flushPass(id)` | закрывает батч теней, софт — `flushTriangles()` |
| `endFrame()` | софт: `flushTriangles()`, гамма-LUT (`pow(v, 1/gamma)`), пост-эффекты (ПНВ → `applyNightVisionPost`, `damageFlash_`, `vignette_`, `blur_`), всё по `fb_`; GL: пост-эффекты через шейдер/униформы (`uNightGain`, `setDamageFlash`/`setVignette` униформы) |

`stats()` возвращает `RenderStats { drawCalls, triangles, textures }` — счётчики за кадр
(сбрасываются в `beginFrame`); печатает их консольная команда `r_stats`
(`drawCalls=… tris=… textures=… size=1280x720 mode=software|gl`).

### 1.2 Текстуры и id

Текстуры адресуются непрозрачным `unsigned texId` в трёх пространствах (одно и то же
пространство имён для GL и софта):

- индексы `TextureManager` (`ENCETX1`, см. [11](11-devs-formats.md));
- **GL-обёртки** `registerRawGLTexture(glId)` → id из диапазона `0x90000000+`;
- **софт-поверхности** `registerSoftSurface(w, h, rgba, alphaMask)` → id из `0x80000000+`
  (атласы шрифтов — A8-маски, `alphaMask = true`).

`glTexture(texId)` разворачивает id в имя GL-текстуры (0, если у текстуры нет GL-объекта);
`setCurrentTexture(texId)` — «текущая» текстура для софтверной заливки (`cpuTexId_`).

### 1.3 3D-примитивы

| Метод | Назначение |
|---|---|
| `setCamera(cam)` | камера кадра (`Camera{pos,yaw,pitch}`, `view()`, `proj(aspect)`) |
| `drawMesh(verts, vc, uvs, nm, model, tint, texId, textured)` | «сырой» меш: позиции (3 f32), UV, нормали, матрица модели, оттенок |
| `drawMeshVC(..., cols, ...)` | то же с **по-вершинными цветами** (3 f32 на вершину) — «полимер/сталь/дерево» в одном `.emd`-сабмеше, и для батчей |
| `drawMeshCard(...)` | двусторонняя альфа-карточка (листва, баннеры): дискорт низкой альфы, мягкая тень (`twoSided`) |
| `drawMeshCached(...)` | **кэшированный** меш: на GL VAO/VBO загружаются один раз по адресу массива вершин (`meshCache_`, ключ — `const void* verts`), в кадре только униформы. Не кэшируется, если адрес в `dynamicVerts_`/`dynamicVertsCols_` (пер-кадровый scratch скиннинга — см. `setDynamicVertexSource`) |
| `drawBox(center,size,color,tex,textured)` | AABB-бокс с UV в мировых единицах |
| `drawBoxRot(..., yaw, ...)` | бокс, повёрнутый вокруг Y (деревья/брёвна/камни на террейне) |
| `drawBoxTex(..., yaw, color, texId, textured, BoxTex{side,top,bottom}, uvScale)` | три материала на грани (стена/верх/низ), `uvScale` по умолчанию 0.5 |
| `drawBoxModel(localCenter,size,model,color,tex,textured)` | бокс в пространстве модели (модули на оружии следуют за вьюмоделью) |
| `drawShadowPoly3D(pts, count, strength, feather?)` | проекция выпуклого полигона на землю (через `pushShadowPoly`): multiply-бленд без записи глубины |
| `drawBoxGroundShadow(center,size,yaw,strength,feather?)` | контактная тень бокса через `pushShadowPoly` (ядро + кольцо пера) |
| `Renderer::ShadowMesh` + `buildShadowSilhouette(tris, n, toSun, groundY, strength, feather, res)` | **настоящий силуэт произвольной геометрии**: каждый треугольник проецируется вдоль ключевого света на плоскость `y = groundY`, объединение проекций растеризуется в сетку занятости (≤64×64), размывается tent-ядром (перо в метрах) и превращается в квад-меш с `shade = 1 − strength·field` по вершинам |
| `pushShadowMesh(mesh)` | добавляет готовый силуэт в открытый батч теней (кэшируется по модели: деревья/кусты/лампы строятся один раз на карту, тела — каждый кадр) |
| `pushShadowPoly(pts, count, strength, feather=0.45)` | **мягкая тень**: выпуклый полигон разбивается на веер от центроида (вершины цвета `1-strength`) + внешнее кольцо пера (цвет 1.0), вершины сдвинуты наружу на `feather` м; в GL каждый вершина несёт `uShadow`, в софте — множитель `dk` по строке |
| `shadowBatchVertexCount()` / `shadowBatchShadeRange(lo,hi)` | диагностика батча теней для тестов (число вершин и разброс затемнения) |
| `drawLine(a,b,color)` | линия (дебаг, лазеры) |
| `drawQuad3D(center,right,up,w,h,color,tex)` | билборд |
| `drawQuad3DUV(...,u0,v0,u1,v1,...)` | билборд — подпрямоугольник атласа (варианты дыма/огня) |
| `drawQuad3DAdd(...,u0,v0,u1,v1,color,tex)` | аддитивный билборд (огонь, искры, вспышка) |
| `billboardAxes(center, roll, camRight, camUp, outR, outU)` | оси билборда с креном вокруг луча зрения (клубы дыма) |
| `frustumPlanes(out)` / `frameFrustum()` / `sphereInFrame(c,r)` | 6 плоскостей (уже нормализованных) и тест сферы для отсечения декора/тел |

### 1.4 Батчи (почему это важно для производительности)

Три независимых батч-механизма; открываются/закрываются явно, порядок вызовов
сохраняется:

1. **Гео-батч** (`beginGeoBatch()` / `flushGeoBatch()`): пока открыт, `drawBox`/`drawBoxTex`/
   `drawBoxRot` не рисуют, а копят **мировые** вершины в `geoBatch_` — `std::map<texId, GeoBucket{pos,uv,nrm,col}>`.
   `flushGeoBatch()` отправляет **по одному `drawMeshVC`** на текстуру (цвет — по-вершинный,
   так что оттенок не дробит бакет). Городской блок — ~420 боксов (6 граней = ~2500
   вызовов старого пути) теперь 1–3 вызова.
2. **Батч теней** (`beginShadowBatch()` / `flushShadowBatch()`): копит полигоны/квады теней
   (`shadowBatchPos_/Col_/Nrm_`), один `drawMeshVC` с `shadowPass_ = true` (multiply, без
   записи глубины; в софте — обычные треугольники в общем проходе).
3. **2D-батч** (`beginBatch2D()` / `flushBatches2D()`): один поток вершин
   `x,y,u,v,r,g,b,a` (8 f32) + список прогонов `Run2D{tex, first, count, kind}` и
   `batch2DQuads_` (исходные x/y/w/h/u/v каждого квада). Пока открыт, `drawRect2D`,
   `drawImageUV2D`, `drawPoly2D`, `drawRectOutline2D` копятся; **GL** рисует прогоны
   (по одному draw на текстуру), **софт** переигрывает операции через те же примитивы
   (`cpuRect`/`cpuImage`/`cpuTriangle`) с исходными координатами — результат **побитово
   совпадает** с небатчевой отрисовкой (это важно для скриншот-тестов). HUD и меню —
   сотни глифов — были сотнями `glBufferData` + draw, стали единицами.

### 1.5 2D-оверлей

`drawRect2D`, `drawRectOutline2D`, `drawImage2D`, `drawImageUV2D(x,y,w,h,texId,u0,v0,u1,v1,tint)`,
`drawGradient2D(top→bottom)`, `drawGradientH2D(left→right)`, `drawPoly2D(pts,count,color)`.
Координаты — пиксели экрана, начало в левом верхнем углу.

### 1.6 Пост-эффекты и флаги (cvar → метод в `Game::applyCvars`)

| cvar | метод | что даёт |
|---|---|---|
| `r_nightvision` | `setNightVision(bool)` / `player_.nightVision` | ПНВ: в софте — полноценный пост (см. §4), в GL — униформа ночного усиления |
| `r_nvg_gain` | `setNightVisionGain(g)` (0.1…4) | усиление «трубки» |
| `r_gamma` | `setGamma(g)` (0.4…3) | софт: LUT-пасс в `endFrame`; GL: множитель тона тумана/неба (униформы гаммы нет) |
| `r_wireframe` | `setWireframe(on)` | софт: рёбра вместо заливки (`SoftTri::wire`); GL: полупрозрачная подсветка рёбер (в headless GL нет `glPolygonMode`) |
| `r_drawdistance` | `setDrawDistance(m)` | 0 = авто (по дальности тумана уровня), иначе — дальность отсечения; `farDistance(fallback)` |
| `r_models` | `setModelsVisible(on)` | если 0 — `ModelManager` ничего не рисует |
| `mat_fog` | `setFogEnabled(on)` | туман (в GL — униформа `uFogOn`) |
| `mat_bumpmap` | `setBumpMap(on)` | рельефное затенение |
| `mat_picmip` | `setPicmip(0..3)` | софт: брать каждый 1/2/4/8-й тексель (`picmipMask_`) |
| `mat_fullbright` | `setFullbright(on)` | масштаб ключевого света 1.0 (уровень сохраняется в `rawLightScale_`) |
| `r_vignette` | `setVignette(0..1)` | затемнение краёв (пост) |
| — | `setBlur(on)` | **не подключено**: поле `blur_` и установщик есть, но ни один пост-пасс его не читает (размытия в кадре нет), cvar-а `r_blur` тоже нет, из Lua не вызывается |
| — (скрипт `set_damage_flash`, урон игрока) | `setDamageFlash(0..1)` | красная вспышка (пост: `r*(1-0.45df)+0.55df`, `g,b*(1-0.72df)`); cvar-а `r_damageflash` **нет** |
| — | `setFog(color, start, end)` | параметры тумана уровня |
| — | `setLightDir(dir)`, `setLightScale(s)`, `setPointLights(posRadius, color)` | ключевой свет/солнце и до **8** точечных (вспышки, взрывы, фонари) — `kMaxPointLights = 8` |
| — | `setSky(texId)` | панорама неба |

Сверка с полным списком cvar-ов рендера (`r_*`, `mat_*`, `cl_*`):

- **подключены** (через `Game::applyCvars` или cvar-обработчики `commands.cpp:1178-1211`):
  `r_nightvision`, `r_nvg_gain` (0.5…3), `r_gamma` (0.8…2.5), `r_wireframe`, `r_drawdistance`,
  `r_models`, `mat_fog`, `mat_bumpmap`, `mat_picmip`, `mat_fullbright`, `r_vignette`,
  `r_fov` (↔ `cl_fov`), `r_zoom`, `r_shadows` (тени солнца, `sunShadow_`), `r_vsync`
  (`g_window->setVSync`), `r_fullscreen`, `r_software`, `r_showfps` (↔ `showfps`), `cl_hud`,
  `cl_hudscale`, `cl_crosshair`, `cl_showtime`, `cl_autoreload`, `cl_sprinttoggle`,
  `cl_freeze`, `cl_thirdperson`, `cl_sensitivity`, `cl_consolecolor`, `cl_consolefilter`;
- **не подключены** (есть в списке cvar-ов, но ни рендерер, ни игра их не читают):
  `r_quality` (команда `quality` пишет cvar, эффекта нет), `cl_showpos` (команда `showpos`
  переключает cvar, оверлей позиции не рисуется), `cl_teamchat` (чата нет).

## 2. Внутренность GL-пути

- Шейдеры: `VS3D/FS3D_DEFAULT` (меш: `uModel/uView/uProj/uTint/uUseVC/uTextured/uTex/uLightDir/`
  `uLightColor/uCamPos/uFogColor/uFogRange/uFogOn/uBumpMap/uCard/uNightGain`, до 8 точечных),
  `VS2D/FS2D` (прямоугольники/изображения, `uRes/uColor/uColor2/uGradient/uTextured/uTex/uUseVC`),
  `VS_SKY/FS_SKY` (панорама: `uInvVP/uTint/uHorizon/uCamPos/uSky/uNightGain`).
- `makeProgram(vs, fs, linked)`: компилирует GLSL 330 core; если стадия не собралась —
  **один повтор** после `glslToES()` (кросс-компиляция в GLSL ES 3.00: убирает
  `layout(location=N)`, добавляет `precision`, заменяет `in/out` и т.п. — для драйверов,
  отдающих 3.3-core, но принимающих только ES-шейдеры, напр. ANGLE/виртуальные GPU).
  Программа принимается только если собрались и слинковались **обе** стадии; ошибки —
  `LOGC_E("render", "shader compile: …")` / `program link: …`.
- Все локации униформ кэшированы один раз в `resolveUniforms()` (раньше
  `glGetUniformLocation` со строкой вызывался на каждый draw).
- Меши боксов/моделей рисуются через один VAO (`vao_`) и потоковые VBO; кэш `meshCache_`
  (см. `drawMeshCached`) хранит `CachedMesh{vao,vbo,uvb,nb,cb,count}`. **Память кэша**:
  `clearMeshCache()` вызывается при перезагрузке модели/смене карты, иначе адреса
  (ключи) становятся невалидными; `meshCacheSize()` — для тестов «кэш не растёт».
  Указатели-ключи валидны только пока `Model` живёт в `ModelManager::models_` (`std::map`,
  вставка не двигает существующие элементы).
- `glStatesCached_` — состояние (глубина/бленд) выставляется не каждый вызов.

## 3. Внутренность софтверного растеризатора

- Фреймбуфер: `fb_` — `std::vector<uint8_t>` RGBA8 сверху вниз (строка 0 — верх),
  `zbuf_` — `std::vector<float>` (1.0 = далеко). Доступ: `framebufferRGBA()` (nullptr в GL).
- **Отложенная растеризация**: треугольники 3D не рисуются сразу, а кладутся в `tris_`
  (`SoftTri`: 3 `SoftVert` — экранные x/y/z, `1/w`, UV, освещённость, нормаль, цвет; указатель
  на пиксели текстуры, её размер, флаги `mask/hasAlpha/opaque/shadow/twoSided/additive/wire`,
  `pass`, `tint`). В `endFrame()`/`flushPass()`/`beginPass()` вызывается `flushTriangles()`.
- **Перспективно-корректная** интерполяция (атрибуты делятся на w), z-буфер, отсечение
  фрустумом (треугольники, чей AABB не пересекает экран, отбрасываются в `queueTriangle3D`).
- **Многопоточность**: `BandPool` — постоянный пул воркеров `std::thread` (живёт всё время
  жизни `Renderer`; раньше потоки создавались/уничтожались на каждый flush). `parallelRows(bands, fn)`
  делит высоту кадра на `bands` горизонтальных полос (по умолчанию `threads*2`, `threads = min(hardware_concurrency, 8)`;
  при 1 ядре / `h < 64` / одной полосе — вызов инлайн). Используется для заливки неба
  (`cpuSky` — градиент горизонта зенит/дымка + ночной вариант с `lum*0.92/0.30`), для
  `flushTriangles()` и других построчных проходов. Полосы пишут в непересекающиеся строки —
  результат побитово тот же, что при одном потоке.
- Z-буфер: `SoftVert::screen.z` (после деления на w) сравнивается с `zbuf_[y*w+x]`;
  при `opaque` — запись, при `hasAlpha`/`additive`/`shadow` — чтение без записи (порядок
  задан очередью `tris_`; это artist-сортировка, а не попиксельная — как и в GL с
  включённым блендом без записи глубины).
- `rasterizeTri(t, yFrom, yTo)` — заполнение софт-треугольника в диапазоне строк;
  `cpuRect/cpuGradient/cpuGradientH/cpuImage/cpuTriangle/cpuClear/cpuBlitSky` — 2D-примитивы.
- `bindSurface(SoftTri&, texId)` выбирает пиксели: soft-поверхность (атлас шрифта, A8-маска),
  декодированный `Texture` (RGBA) или «белая» 1×1 для не-текстурированных.
- Заливка/блендинг: `opaque` — запись с z-тестом; `hasAlpha` — альфа-микс; `twoSided`
  (карточки) — альфа-бленд, мягкое затенение; `additive` — `+=`; `shadow` — multiply без
  z-записи; `wire` — только рёбра.

## 3b. Декали (`ParticleSystem`, `particles.hpp/.cpp`)

Декали — следы пуль и копоть взрывов — рисуются `renderDecals()` в pass 0 (после трассеров,
перед 3D-частицами) без записи глубины (альфа-бленд).

- **Структура `Decal`**: `pos`, `normal`, `size`, `material`, `age`, `alpha`, `texId`, а также
  привязка к динамическому телу `bodyKind` / `bodyId` / `bodyInv` (обратная матрица тела на
  момент попадания). След на бочке/ящике «ездит» вместе с телом: вершины пересчитываются
  через `bodyInv`, `renderDecals()` умножает их на текущую матрицу тела.
- **Поверхность**: `renderDecals` строит сетку **3×3** вокруг `pos` и каждую вершину
  проецирует на геометрию через колбэк `surfaceQuery_` (`Game::init` ставит его на
  `traceSegment`): декаль **обтекает** цилиндр бочки/угол — это не плоский квадрат.
  Если вершина не попала в поверхность (луч не нашёл геометрию в пределах 0.20 м), она
  остаётся в плоскости касания.
- `addDecal(pos, normal, size, material, bodyKind=-1, bodyId=0, bodyXform=nullptr)` —
  позиция приподнята на `normal * 0.006`, чтобы не z-файтиться со стеной.
- `addScorch(pos, size, normal)` — копоть взрыва (материал 6 → `tex/decal_scorch.etx`):
  мягкое тёмное пятно, генерируемое `make_assets.py` (`scorch_fn`). `Game::onExplosion`
  трассирует 6 направлений вниз/в стороны и ставит копоть на **первую найденную
  поверхность** (поэтому наземный и воздушный взрыв одинаково оставляют пятно на полу,
  а не в воздухе). Старый квадратный `spawnExplosion`-scorch удалён.
- **Текстуры**: `decalTex(material)` — 1/5 → `tex/decal_concrete.etx`, 2 →
  `tex/decal_metal.etx`, 3 → `tex/decal_wood.etx`, 6 → `tex/decal_scorch.etx`,
  по умолчанию → `tex/decal_hole.etx` (все — RGBA с альфа-каналом).
- **Альфа-глубина (софт)**: в программном растеризаторе альфа-бленд **пишет `zbuf_` только
  при `alpha > 0.004`** — раньше он писал `z` даже для полностью прозрачных углов декали и
  «вырезал» квадрат из того, что нарисовано за ним. Это и убирало «квадратные декали».
- **Привязка к телу**: `Ballistics` при попадании передаёт `body->ownerKind/ownerId` и
  `body->transform()` в `spawnImpact`; `PhysicsWorld::addBody` авто-выдаёт уникальный
  `ownerId` (ownerKind 0), если оба поля нулевые — поэтому у каждой бочки/ящика есть
  стабильный id для привязки декалей.
- `kMaxDecals = 96`, срок жизни — `decalLife_` (cvar `fx_decal_life`, по умолчанию cvar 30 с,
  внутренний дефолт 12 с); последние 30% жизни — плавное затухание `alpha`.
- Тестовые/консольные помощники: `clearDecals()`, `decalCount()`, `decalAt(i)`.

## 4. Пост-обработка

**ПНВ (софт, `applyNightVisionPost`, `renderer.cpp:633+`)** — не «зелёный фильтр», а модель
ЭОП: NIR-взвешенная яркость `0.38R + 0.50G + 0.12B`; гистограмма 64 корзины → чёрная точка
(поднятие до истинно чёрного) и медиана → автоусиление так, чтобы медиана легла на средний
серый; далее «фосфор» (зелёный P43: `lum*0.92, lum*0.30` и т.д., масштаб `nvgGain_`),
шум трубки и круглая виньетка. Ночное небо остаётся тёмным, а не выбеливается.

**Прочие посты (`endFrame`, софт)** — идут цепочкой по `fb_`: гамма-LUT → ПНВ → вспышка
урона → виньетка. Порядок фиксирован кодом. Отдельного размытия в цепочке нет
(`blur_` не используется — см. §1.6).

**GL-путь** — ПНВ/вспышка/виньетка передаются униформами (часть эффектов в шейдере не
реализована так же детально, как в софте — это осознанное упрощение; скриншоты для тестов
делаются в софт-режиме).

## 5. Скриншоты (`screenshot(path)`)

`renderer.cpp:2394`:
- софт: `stbi_write_png(path, w_, h_, 4, fb_.data(), w_*4)` — фреймбуфер уже сверху вниз;
- GL: `glReadPixels(0,0,w,h,GL_RGBA,...)` (снизу вверх) → построчный `memcpy` с переворотом →
  `stbi_write_png`.
Возвращает `bool`. Команда консоли `screenshot [имя]` пишет в `fs_shots` (по умолчанию
`data/screenshots/`, см. [07](07-players-console.md)). Тесты сравнивают пиксели
`framebufferRGBA()` (лучи/цвет/ПНВ/виньетка/батчи 2D — побитовое совпадение с
небатчевым путём).

## 6. Отсечение и порядок отрисовки (как устроен кадр `Game::render`)

1. `beginFrame(clear)` — небо/фон, фрустум кадра.
2. `beginPass(0)` — **мир**: гео-батч (`beginGeoBatch` … `flushGeoBatch`) для статики
   уровня/декора; террейн (сетка `drawMesh` чанками); пропсы/тела/оружие на земле;
   модели (`drawMeshCached`); частицы (`drawQuad3D*`); тени (`beginShadowBatch` … `flushShadowBatch`,
   отсечение по `farDistance`).
3. `flushPass(0)`, `beginPass(1)` — **вьюмодель**: модель оружия от первого лица, модули
   (`drawBoxModel`), вспышка (`drawQuad3DAdd`), руки; отдельная глубина.
4. `flushPass(1)`, затем сразу `endFrame()`. Важно: на **экране загрузки** (`loadingView`)
   после `endFrame()` рисуется только `menus_.renderLoading(...)` и функция выходит;
   `renderScriptOverlay` (подписи скриптовой карты) рисуется только при
   `levelFreePlayer_` и в обычных картах заменяет HUD.
5. 2D: `beginBatch2D()` → HUD (или подписи скрипта) → `particles_.render2D` → FPS
   (`r_showfps`/`showfps`, правый верх) → время сессии `T+mm:ss` (`cl_showtime`, под FPS) →
   меню паузы → `flushBatches2D()`.
6. Пост-обработка уже прошла в `endFrame()` (п.4).

Отсечение по фрустуму: `sphereInFrame(center, radius)` для декора/тел/теней; по дальности —
`farDistance(fogEnd)`. `r_models 0` — модели не рисуются вовсе.

## 7. Шрифты и текст

`src/core/text.cpp` растрирует глифы из TTF (stb_truetype, 3 шрифта: `russo-one`,
`tektur-bold`, `orbitron`; `glyphs=369` в логе) в атласы-софт-поверхности (A8) и кэширует;
`Text::draw` в батче 2D — по кваду на глиф. В GL-режиме атласы загружаются как GL-текстуры
(`registerRawGLTexture`), в софте используются как `SoftSurface` с `alphaMask`.
Размеры подписей в скриптовых картах: основная `62·s` на высоте `H·0.40`, подпись `18·s`
на `+80·s` (см. `renderScriptOverlay` в `game.cpp:603` и [12](12-devs-lua.md)).

## 8. Проверки рендерера в тестах

- Софт-кадр: чёткость/контраст, цвет неба/тумана, ПНВ (зелёный канал доминирует, тёмное
  небо не выбелено), вспышка урона, виньетка, `r_gamma`, `r_wireframe` (рёбра ≠ заливка).
- Батчи 2D **побитово** совпадают с небатчевым путём (сравнение хешей `framebufferRGBA`).
- Гео-батч: число `drawCalls` в `stats()` меньше, картинка та же; тени-батч аналогично.
- **Тени-силуэты декора** (`World::buildDecoShadows`): для `tree*`/`bush`/`lamp`/`watchtower`
  из `level().decos` собираются непрозрачные треугольники модели (альфа-карточки листвы
  пропускаются — их ограничивающий квад спроецировался бы в огромный квадрат), модель
  умножается на `translate·yaw·scale`, плоскость земли — террейн под объектом. Результат
  кэшируется в `decoShadows_` и перестраивается только при смене направления света
  (квантовано по 1/32). Тени деревьев, кустов и ламп **больше не блоб** (`drawBoxGroundShadow`
  остался только как fallback для боксов-тел без модели).
- Пропадание тени у движущейся бочки: `Game::renderSunShadows` теперь строит силуэт из
  `rb.model` в `rb.transform()` каждый кадр (резолюция 14), поэтому тень едет вместе с
  катящейся бочкой; старый hull от AABB остался fallback'ом для `box`-тел.
- `clearMeshCache()` обнуляет `meshCacheSize()` (тест «GPU-кэш мешей не растёт при смене карт»).
- `screenshot()` пишет валидный PNG (заголовок) в софте и в GL (если контекст есть).
