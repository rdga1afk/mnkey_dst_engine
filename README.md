---
id: kb-engine-readme
type: reference
status: active
date: 2026-05-14
updated: 2026-12-31
repo: engine
tags: [engine, readme, kenshi, sdl-gpu, terrain, public-repo]
summary: "Public engine README (EN + UA): native Linux engine that renders Kenshi's world from the player's own install; status, goals 2026–2028, build, KENSHI_DIR, mods, architecture, module map, legal"
---

# monkey_dust Engine

**A native Linux C++17 engine for [Kenshi](https://lofigames.com/) — not a mod, no Wine/Proton. It renders the game's world from your own installed copy of Kenshi and is aimed at weak integrated GPUs (test platform: Intel HD 520).**

Not related to the Dust rendering mod for Kenshi on Windows.

[English](#english) · [Українською](#українською) · Project page: https://rdga1afk.github.io/mnkey_dst_engine/ · Game & tools: [mnkey_dst_tools](https://github.com/rdga1afk/mnkey_dst_tools)

---

## English

> ### You need Kenshi
> This engine contains **no Kenshi data** and never will. It reads the game's files (FCS `.base`/`.mod`, heightmap, maps, later meshes and textures) at startup from **your own legal copy** of Kenshi (Steam or GOG), the same way [OpenMW](https://openmw.org/) works with Morrowind. Nothing is copied into this repository and the engine never writes to the Kenshi folder.

### What this is
- A **rendering engine for Kenshi's world on Linux**, native (no Wine/Proton at runtime), SDL3 + SDL_GPU (Vulkan).
- Its niche is **weak hardware**: the Intel HD 520 laptop iGPU is the test platform (the 60 FPS goal and its gates are in Status below).
- Content is edited with Kenshi's own editor, the **Forgotten Construction Set (FCS)**. Mods load in Kenshi's own order.

### What this is not (yet)
- **Not a playable game yet.** The first game systems are being written from facts read in Kenshi's own code: a squad that can be selected and moved, saving and loading in Kenshi's own save format, town residents appearing from the game's data, and the melee hit rule. They are off by default and there is no game UI, trade or dialogue yet. An earlier prototype game layer was removed on 2026-10-17.
- **Not a Kenshi replacement or a remake.** Kenshi is © Lo-Fi Games. This is an independent, unofficial engine.
- **There is nothing to download and play yet.** The game's source code is public in [`mnkey_dst_tools`](https://github.com/rdga1afk/mnkey_dst_tools) (GPL-3.0-or-later) and builds on its own from source (game, editor, tests); its Releases hold prebuilt editor and tool builds, not a game build yet. This repository is the engine library.

### Status (2026-12-31)

| Area | State |
|---|---|
| **Study of the original** | **Finished (December 2026).** 39 805 of 39 873 target functions of the game and its plugins have a written description, in our own words. A description is not a proof: each one is checked again when its function is written in our code, and the longest ones still have known errors. |
| **Game logic in our code** | **About 190 functions so far**; the original has an estimated 5 600. This is the main work of 2027. |
| **World** | Terrain, towns, plants, water, sky and weather fog are drawn from the player's own install, with the game's own shader programs compiled at start. |
| **Performance, 1080p, HD 520** | **60 FPS is not reached yet.** Today's default (0.67 render scale while moving), median frame: street 16.8 ms, town 18.5 ms, long flight 22.3 ms. Earlier 60 FPS figures on this page were for one fixed route with fewer things drawn. |
| **New renderer** | **In progress.** One pass instead of many, made for slow laptop memory. At full resolution it takes 11–17 ms where the present one takes 29–71 ms, but it does not draw everything yet (sky, water, characters and some rocks are missing), so these numbers will grow. |
| **Playable parts** | Squad selection, move orders and movement exist as a test, off by default. No AI, combat, trade, dialogue or game UI yet. |
| **Editor and game data** | Our own reader and writer of the game's data files (`.base` / `.mod`) re-creates every installed file byte for byte; a character editor and a data editor are in the tools repository. |

### Goals

| When | What |
|---|---|
| 2026 (done) | descriptions of the original's functions |
| now | the new renderer, up to its final measurements |
| by 31.03.2027 | a playable core: a squad you control, the game's own AI, simple combat, town residents, saves |
| by 31.12.2027 | goal: a full replacement for vanilla Kenshi, from a new start to the late game |
| 2028 | mods with their own scripts, importing saves of the original |

The 2027 dates are goals, not promises: the real pace of writing the game logic will be measured in the first months of the year.

### How we work

Parity with the original first, new features later. Every part of the game goes the same way:

1. **Read** the original function and describe it in our own words.
2. **Prove** the description: the original function runs in an emulator, its inputs and results are recorded.
3. **Write** our own code from the description. No decompiled text is copied.
4. **Check** by machine: the recorded pairs become the test. Speed and picture are compared between two variants in one run.
5. **List** every deliberate difference from the original.

### Requirements
| | Minimum (target) |
|---|---|
| OS | Linux (developed on Arch Linux) |
| GPU | Vulkan, Intel HD 520 (Skylake Gen9) or better; Mesa ANV is the reference driver |
| CPU | x86-64 with AVX2 |
| RAM | the game process uses about 540 MB at a terrain point (13.10.2026); towns and foliage will add to it |
| Kenshi | Any legal install (Steam / GOG). Only its data files are read |

### Build
```bash
# Engine library (this repository)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build monkey_dust_engine
ninja -C build md_tests            # small smoke tests
```
Dependencies: SDL3, gaia-ecs, ozz-animation, Jolt Physics, miniaudio, Lua 5.4, AMD FSR 1 (vendored or via CMake). Recast/Detour is vendored for the planned character movement.
Shaders (GLSL → SPIR-V) live in the game repository; the library loads pre-compiled SPIR-V at runtime, from disk or from a table compiled into the game binary (`RegisterEmbeddedSpirv`).

### Pointing the engine at Kenshi
```bash
export KENSHI_DIR="$HOME/.local/share/Steam/steamapps/common/Kenshi"   # the folder that contains data/gamedata.base
```
- `md::KenshiDir()` returns `$KENSHI_DIR` (an empty value disables the install on purpose).
- `md::KenshiLandFile(name, fallback)` returns `<KENSHI_DIR>/data/newland/land/<name>` if it exists, else the fallback; the choice is logged once.
- Without `KENSHI_DIR` the game looks for the folder itself (saved choice, then Steam native / Flatpak, `libraryfolders.vdf`) and asks on the first start; `--choose-kenshi-folder` asks again.
- Tests that need real game data run only when `KENSHI_DIR` is set.

### Mods
Mods are read exactly as Kenshi reads them: `data/mods.cfg` order, then `mods/` and Steam Workshop folders; records are merged in load order (`monkey_dust/io/fcs_gamedata.h`). Edit content with Kenshi's FCS. Workshop mods are not yet verified on real data.

### How we got here: problems and fixes
An honest log of what went wrong, what we tried and what the numbers said is on the docs site: [Project history: problems and how we solved them](https://rdga1afk.github.io/mnkey_dst_engine/#history). In short:
- **Ground looked unlike Kenshi** → we stopped guessing and ported Kenshi's own terrain shader logic, using facts from code and data, not screenshots.
- **30 ms frames at 1080p** → footprint-based mips (shimmer 4.9 → 0.5), GPU occlusion culling, dynamic resolution only while moving, and reuse of the ground shading across frames: route p99 30 → 15 ms. A ring-shaped ground cache **lost** and was shelved.
- **One-file release** → a static binary with embedded shaders. Kenshi data is read from the player's install. Along the way we found a misaligned-store bug in the ECS library, which its author fixed upstream.
- **A loud laptop fan** → we now measure watts, not only milliseconds. Lesson: on a fully loaded GPU, savings turn into extra frames, not fewer watts, so we compare at a frame cap both variants hold.
  - Kept: a restructured early exit in the ground shader, a stencil split (−5 % energy per frame, same picture), longer reuse of the previous frame (≈ −20 %), 10 FPS when paused.
  - Dropped, with numbers: a far-ground shortcut, tile lists, a one-biome variant.
- **Can the ground cost half as much? (28.10–01.11)** → we studied the published Total War terrain design and timed equivalent shaders on the HD 520: their per-pixel cost is only 1.2–1.6× below ours, the gap is architecture. Per-cell shaders, a per-frame material / light split and a separate cache pass all lost; a cache inside our reuse pass gave −8 % but blurs the near ground. «Half» was not reached; the cheap sharpening setting gave −7.2 % energy.
- **Bugs found by the owner, not by tests** → behaviour is now taken from Kenshi's code, and tests click like a user at two resolutions; deterministic replays hash the game state every tick.
- **How much of the original must we understand?** → about 15 900 functions to describe (≈ 8 000 non-trivial). Library code is recognised with signatures built by the same 2010 compiler; machine-drafted notes are checked by hand.
- **A development system instead of visual runs (10–11.11)** → Tracy, GFXReconstruct replay, FLIP, a scene library, CTest tiers, a CPU (lavapipe) gate, `perf_ab` statistics, a robust frame-time model (IRLS with the Huber loss); cheap checks run first in the gates.
- **Kenshi's own programs instead of translations (12–14.11)** → the install's HLSL runs at run time through a thin glue; ground, light, exposure, fog, water, sky and NPC bodies are drawn by Kenshi's own code; the translated shaders are retired.
- **Pink blocks and a «jelly» shimmer on the far ground (13–14.11)** → after days of guessing by eye we adopted a fixed debug protocol (compare with OGRE / ogre-next / Dagor first, then measure). Causes found in code: a wrong blend-map channel in 523 of 1024 cells and light / fog rays from a float32 inverse of the absolute camera; camera-relative rays cut the zone flicker 0.212 → 0.070.
- **Upscalers and dynamic resolution (14–15.11)** → 0.5 + SGSR 1 is worse than 0.67 (FLIP 0.105 vs 0.073), FSR 1 costs +4 ms; dynamic resolution v3 (GPU time from a waiter thread, an IRLS-Huber model, Dagor's controller) misses 0–0.1 % of frames instead of 0.3–0.6 % (behind a switch).
- **Engine audit against OGRE 1.9, ogre-next and Dagor (15.11)** → 19 subsystems compared; mesh LOD and occlusion for all objects gave no gain in the open Hub streets (measured, kept off); grass placement ported from the exe.
- **Next:** the new renderer up to its final measurements, then the game's own AI together with automatic testing.

### Architecture

**Three repositories:**

| Repository | Visibility | Licence | Contents |
|---|---|---|---|
| [`mnkey_dst_engine`](https://github.com/rdga1afk/mnkey_dst_engine) (this) | public | GPL-3.0-or-later | Engine library: Kenshi data readers, renderer, world, ECS, physics |
| [`mnkey_dst_tools`](https://github.com/rdga1afk/mnkey_dst_tools) | public | GPL-3.0-or-later | Game source (`game/`), editor, QA/measurement scripts, offline converters; **Releases: early Linux builds of the game** (planned, date not set yet) |
| `mnkey_dst` | private | — | Research, documents, pixel gates and reference frames; includes the two above as submodules |

**Data flow at startup:**
```
Kenshi install (read-only, KENSHI_DIR)
 ├─ data/gamedata.base, *.mod, mods.cfg ─► io/fcs, io/fcs_gamedata ─► world/BiomeRegistry (biomes, merged with mods)
 ├─ data/newland/land/fullmap.tif ───────► io/tiff ─► world/TerrainAtlas (3.6 m) + world/TerrainLodTree (1.8 m window near the camera)
 └─ data/newland/land/*.png, textures ───► io/kenshi_dir (KenshiLandFile, lookup by file name) ─► terrain maps and layers
                                                │
        render: terrain LOD → 8-byte G-buffer → ground resolve (Kenshi's ground shader) ─► SDL_GPU / Vulkan
```

**Module map** (`include/monkey_dust/<module>/`):

| Module | What it does |
|---|---|
| `io/` | **Kenshi data:** FCS reader and merge (`fcs`, `fcs_gamedata`), uncompressed TIFF (`tiff`), install lookup (`kenshi_dir`) |
| `world/` | Terrain atlas and queries (`TerrainQuery`), terrain LOD tree (`TerrainLodTree`, Kenshi's screen-space error rule), terrain streaming, biomes, feature scatter, weather |
| `render/` | GPU HAL over SDL_GPU, terrain LOD renderer and 8-byte terrain G-buffer, deferred lighting, cascaded shadows (off by default), HZB occlusion culling, dynamic resolution, FSR 1, SSAO, bloom, GPU skinning, materials, per-pass on/off switch (`RenderPassGraph`) for measurement, RenderDoc in-app capture hook |
| `ecs/`, `components/` | gaia-ecs behind the `MdRegistry`/`MdEntity` facade; POD components (transform hierarchy, renderable, animator, morphs) |
| `physics/` | Jolt Physics (`JoltWorld`, `CharacterVirtual`), ragdoll |
| `scripting/`, `audio/` | Lua 5.4 sandbox (measurement and test scenarios), miniaudio |
| `platform/` | Window/input/timing, job graph, INI/CVar, logging, AVX2 helpers |

Conventions: C++17; POD components; `gpu_pipeline_safety_check.h` rejects pipeline layouts known to crash the Intel Gen9 ANV driver before they are created. The full subsystem reference is on the [docs site](https://rdga1afk.github.io/mnkey_dst_engine/).

### Repository layout
```
include/monkey_dust/   public headers, one folder per module (table above)
src/                   implementation, same folders
tests/                 small plain-C++ smoke tests (the full GTest suite is in the private game repo)
third_party/           vendored libraries, each with its own licence
index.html             documentation site (GitHub Pages)
```

### Legal and third-party code
- **Kenshi** is a trademark of Lo-Fi Games. This project is not affiliated with or endorsed by Lo-Fi Games. No game files are distributed; you need your own copy.
- Third-party code and its licences: [THIRD_PARTY.md](THIRD_PARTY.md).
- Kenshi's own code (shaders, executable) is never copied. Where parity is needed, behaviour is ported from compatibly licensed open-source code (attributed in [THIRD_PARTY.md](THIRD_PARTY.md)) or re-implemented from facts.
- **Licence:** GPL-3.0-or-later, see [LICENSE](LICENSE) (GPL-3.0 text; "or any later version" applies). MIT until 17.11.2026; copies taken before that keep MIT. The game's source code is in the tools repository, under the same licence.

---

## Українською

> ### Потрібна Kenshi
> Рушій **не містить даних Kenshi** і не міститиме. Під час запуску він читає файли гри (FCS `.base`/`.mod`, карту висот, карти, згодом моделі й текстури) з **вашої власної легальної копії** Kenshi (Steam або GOG), так само як [OpenMW](https://openmw.org/) працює з Morrowind. Нічого не копіюється в цей репозиторій, і рушій нічого не пише в теку Kenshi.

### Що це
- **Рушій, що рендерить світ Kenshi під Linux**, нативно (без Wine/Proton під час роботи), SDL3 + SDL_GPU (Vulkan).
- Ніша — **слабке залізо**: вбудована Intel HD 520 — тестова платформа (ціль 60 FPS і її ворота — у розділі «Стан» нижче).
- Контент редагується власним редактором Kenshi, **Forgotten Construction Set (FCS)**. Моди вантажаться в порядку Kenshi.

### Чим це (поки) не є
- **Це ще не гра, в яку можна грати.** Перші ігрові системи пишемо за фактами, прочитаними в коді самої Kenshi: загін, який можна виділити й вести, збереження й завантаження у власному форматі Kenshi, поява жителів міст із даних гри, правило удару в ближньому бою. Вони за замовчуванням вимкнені; ігрового інтерфейсу, торгівлі й діалогів поки немає. Ранній прототип ігрового шару видалено 17.10.2026.
- **Це не заміна і не ремейк Kenshi.** Kenshi © Lo-Fi Games. Це незалежний неофіційний рушій.
- **Завантажити й зіграти поки нічого.** Код гри публічний у [`mnkey_dst_tools`](https://github.com/rdga1afk/mnkey_dst_tools) (GPL-3.0-or-later) і збирається самостійно з коду (гра, редактор, тести); у його релізах — готові збірки редактора й інструментів, збірки гри ще немає. Тут — бібліотека рушія.

### Стан (31.12.2026)

| Напрям | Стан |
|---|---|
| **Вивчення оригіналу** | **Завершено (грудень 2026).** 39 805 з 39 873 функцій гри та її плагінів мають опис нашими словами. Опис — ще не доказ: кожен звіряється ще раз, коли функція пишеться в нашому коді, а в найдовших описах є відомі помилки. |
| **Логіка гри в нашому коді** | **Поки близько 190 функцій**; в оригіналі їх орієнтовно 5 600. Це головна робота 2027 року. |
| **Світ** | Земля, міста, рослини, вода, небо й туман малюються з копії гравця, власними шейдерними програмами гри, які збираються під час запуску. |
| **Швидкодія, 1080p, HD 520** | **60 FPS поки не досягнуто.** Зараз за замовчуванням (масштаб 0,67 у русі), медіана кадру: вулиця 16,8 мс, місто 18,5 мс, довгий політ 22,3 мс. Попередні числа про 60 FPS на цій сторінці стосувалися одного маршруту, де малювалося менше. |
| **Новий рендер** | **У роботі.** Один прохід замість багатьох, для повільної пам'яті ноутбука. На повній роздільності — 11–17 мс там, де теперішній потребує 29–71 мс, але він малює ще не все (немає неба, води, персонажів і частини скель), тож ці числа зростуть. |
| **Ігрові частини** | Вибір загону, накази й рух є як проба, вимкнена за замовчуванням. ШІ, бою, торгівлі, діалогів та інтерфейсу гри ще немає. |
| **Редактор і дані гри** | Власне читання й запис файлів даних гри (`.base` / `.mod`) відтворює кожен встановлений файл байт у байт; редактор персонажа й редактор даних — у репозиторії інструментів. |

### Мета

| Коли | Що |
|---|---|
| 2026 (зроблено) | описи функцій оригіналу |
| зараз | новий рендер, до підсумкових замірів |
| до 31.03.2027 | ядро, у яке можна грати: керований загін, власний ШІ гри, простий бій, жителі міст, збереження |
| до 31.12.2027 | мета: повна заміна ванільної Kenshi, від нового старту до пізньої гри |
| 2028 | моди з власними скриптами, імпорт збережень оригіналу |

Дати 2027 року — це мета, а не обіцянка: справжній темп перенесення логіки гри виміряємо в перші місяці року.

### Як ми працюємо

Спершу відповідність оригіналу, нові можливості потім. Кожна частина гри йде одним шляхом:

1. **Прочитати** функцію оригіналу й описати своїми словами.
2. **Довести** опис: функція оригіналу виконується в емуляторі, її входи й результати записуються.
3. **Написати** власний код за описом. Декомпільований текст не копіюється.
4. **Перевірити** машиною: записані пари стають тестом. Швидкість і картинка порівнюються між двома варіантами в одному запуску.
5. **Записати** кожну свідому відмінність від оригіналу.

### Вимоги
| | Мінімум (ціль) |
|---|---|
| ОС | Linux (розробка на Arch Linux) |
| GPU | Vulkan, Intel HD 520 (Skylake Gen9) або краща; еталонний драйвер Mesa ANV |
| CPU | x86-64 з AVX2 |
| ОЗП | процес гри займає близько 540 МБ у точці ландшафту (13.10.2026); міста й рослини додадуть |
| Kenshi | Будь-яка легальна інсталяція (Steam / GOG). Читаються лише файли даних |

### Збірка
```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build monkey_dust_engine
ninja -C build md_tests
```
Залежності: SDL3, gaia-ecs, ozz-animation, Jolt Physics, miniaudio, Lua 5.4, AMD FSR 1. Recast/Detour лежить у `third_party` для запланованого руху персонажів.
Шейдери (GLSL → SPIR-V) лежать у репозиторії гри; бібліотека вантажить готовий SPIR-V під час роботи.

### Як вказати теку Kenshi
```bash
export KENSHI_DIR="$HOME/.local/share/Steam/steamapps/common/Kenshi"   # тека, де лежить data/gamedata.base
```
- `md::KenshiDir()` повертає `$KENSHI_DIR` (порожнє значення навмисно вимикає інсталяцію).
- `md::KenshiLandFile(name, fallback)` повертає `<KENSHI_DIR>/data/newland/land/<name>`, якщо файл є, інакше запасний шлях; вибір пишеться в лог один раз.
- Тести, яким потрібні справжні дані, запускаються лише з `KENSHI_DIR`.

### Моди
Моди читаються так само, як у Kenshi: порядок з `data/mods.cfg`, далі теки `mods/` і Steam Workshop; записи зливаються в порядку завантаження (`monkey_dust/io/fcs_gamedata.h`). Контент редагується у FCS. Моди з Workshop на справжніх даних ще не перевірені.

### Як ми сюди дійшли: проблеми й рішення
Чесний журнал (що йшло не так, що ми пробували і що показали цифри) — на сайті документації: [Історія проєкту: проблеми й рішення](https://rdga1afk.github.io/mnkey_dst_engine/#history). Коротко:
- **Ґрунт не був схожий на Kenshi** → перестали вгадувати й перенесли логіку шейдера землі самої Kenshi, за фактами з коду й даних, а не зі скріншотів.
- **Кадри по 30 мс у 1080p** → mip за слідом пікселя (мерехтіння 4,9 → 0,5), відсікання невидимого на GPU, динамічна роздільність лише в русі й повторне використання освітлення ґрунту між кадрами: p99 маршруту 30 → 15 мс. Кільцевий кеш ґрунту **програв** і відкладений.
- **Реліз одним файлом** → статичний бінарник з вбудованими шейдерами. Дані Kenshi читаються з інсталяції гравця. Дорогою знайшли помилку вирівнювання в бібліотеці ECS, яку автор виправив.
- **Гучний вентилятор ноутбука** → тепер міряємо вати, а не лише мілісекунди. Урок: на повністю завантаженому GPU економія йде в додаткові кадри, а не в менші вати, тож порівнюємо на стелі кадрів, яку тримають обидва варіанти.
  - Лишили: іншу форму раннього виходу в шейдері ґрунту, розділення трафаретом (−5 % енергії на кадр, та сама картинка), довше повторне використання минулого кадру (≈ −20 %), 10 FPS на паузі.
  - Відкинули з цифрами: спрощення далекої землі, списки плиток, варіант на один біом.
- **Чи може ґрунт коштувати вдвічі менше? (28.10–01.11)** → вивчили опублікований дизайн ландшафту Total War і виміряли аналогічні шейдери на HD 520: їхня вартість на піксель лише в 1,2–1,6 раза нижча, розрив в архітектурі. Шейдери на клітинку, розділення матеріалу й світла щокадру та окремий прохід кешу програли; кеш усередині нашого повторного використання дав −8 %, але розмиває ґрунт поблизу. «Вдвічі» не досягнуто; дешевша різкість дала −7,2 % енергії.
- **Вади знаходив власник, а не тести** → поведінку тепер беремо з коду Kenshi, а тести клацають як користувач при двох роздільностях; детерміновані повтори хешують стан гри на кожному такті.
- **Скільки оригіналу треба зрозуміти?** → близько 15 900 функцій до опису (≈ 8 000 нетривіальних). Код бібліотек розпізнаємо сигнатурами, зібраними тим самим компілятором 2010 року; машинні чернетки перевіряємо вручну.
- **Система розробки замість візуальних прогонів (10–11.11)** → Tracy, відтворення GFXReconstruct, FLIP, бібліотека сцен, рівні CTest, ворота на CPU (lavapipe), статистика `perf_ab`, робастна модель часу кадру (IRLS з втратою Huber); у воротах спершу дешеві перевірки.
- **Власні програми Kenshi замість перекладів (12–14.11)** → HLSL з інсталяції працює під час гри через тонкий клей; ґрунт, світло, експозицію, туман, воду, небо й тіла NPC малює код самої Kenshi; перекладені шейдери прибрано.
- **Рожеві блоки й «желе» на далекій землі (13–14.11)** → після днів вгадування на око ввели чіткий протокол налагодження (спершу порівняння з OGRE / ogre-next / Dagor, потім заміри). Причини знайдено в коді: хибний канал карти змішування в 523 з 1024 клітинок і промені світла / туману з float32-оберненої матриці абсолютної камери; промені відносно камери зменшили мерехтіння зони 0,212 → 0,070.
- **Апскейлери й динамічна роздільність (14–15.11)** → 0,5 + SGSR 1 гірше за 0,67 (FLIP 0,105 проти 0,073), FSR 1 коштує +4 мс; динамічна роздільність v3 (час GPU з окремого потоку, модель IRLS-Huber, регулятор Dagor) пропускає 0–0,1 % кадрів замість 0,3–0,6 % (за перемикачем).
- **Аудит рушія проти OGRE 1.9, ogre-next і Dagor (15.11)** → порівняно 19 підсистем; LOD мешів і відсікання для всіх об'єктів у відкритих вулицях Хабу виграшу не дали (виміряно, вимкнено); розміщення трави перенесено з exe.
- **Далі:** новий рендер до підсумкових замірів, потім власний ШІ гри разом з автоматичним тестуванням.

### Архітектура

**Три репозиторії:**

| Репозиторій | Доступ | Ліцензія | Вміст |
|---|---|---|---|
| [`mnkey_dst_engine`](https://github.com/rdga1afk/mnkey_dst_engine) (цей) | публічний | GPL-3.0-or-later | Бібліотека рушія: читачі даних Kenshi, рендер, світ, ECS, фізика |
| [`mnkey_dst_tools`](https://github.com/rdga1afk/mnkey_dst_tools) | публічний | GPL-3.0-or-later | Код гри (`game/`), редактор, скрипти замірів і QA, офлайн-конвертери; **релізи: ранні збірки гри для Linux** (заплановано, дату ще не визначено) |
| `mnkey_dst` | приватний | — | Дослідження, документи, піксельні ворота й еталонні кадри; містить два репо вище як підмодулі |

**Потік даних під час запуску:** див. схему в англійському розділі вище: інсталяція Kenshi (лише читання) → `io/` → `world/` (атлас 3,6 м + вікно 1,8 м біля камери) → `render/` (LOD → 8-байтовий G-буфер → шейдер ґрунту Kenshi) → SDL_GPU / Vulkan.

**Модулі** (`include/monkey_dust/<модуль>/`):

| Модуль | Що робить |
|---|---|
| `io/` | **Дані Kenshi:** читач і злиття FCS, TIFF без стиснення, пошук інсталяції |
| `world/` | Атлас висот і запити (`TerrainQuery`), дерево LOD ландшафту (`TerrainLodTree`, правило екранної похибки Kenshi), підвантаження ландшафту, біоми, розстановка об'єктів, погода |
| `render/` | GPU HAL над SDL_GPU, рендер LOD ландшафту й 8-байтовий G-буфер землі, відкладене освітлення, каскадні тіні (за замовчуванням вимкнено), відсікання невидимого HZB, динамічна роздільність, FSR 1, SSAO, bloom, скінінг на GPU, матеріали, вмикання/вимикання проходів (`RenderPassGraph`) для замірів, хук захоплення RenderDoc |
| `ecs/`, `components/` | gaia-ecs за фасадом `MdRegistry`/`MdEntity`; POD-компоненти (ієрархія трансформацій, рендер, аніматор, морфи) |
| `physics/` | Jolt Physics, ragdoll |
| `scripting/`, `audio/` | Пісочниця Lua 5.4 (сценарії замірів і тестів), miniaudio |
| `platform/` | Вікно, ввід, час, граф задач, INI/CVar, лог, AVX2 |

### Правове
- **Kenshi** — торгова марка Lo-Fi Games. Проєкт не пов'язаний з Lo-Fi Games і не схвалений ними. Файли гри не поширюються; потрібна власна копія.
- Сторонній код і його ліцензії: [THIRD_PARTY.md](THIRD_PARTY.md).
- Власний код Kenshi (шейдери, виконуваний файл) не копіюється. Де потрібен паритет, поведінка переноситься з відкритого коду зі сумісною ліцензією (атрибуція в [THIRD_PARTY.md](THIRD_PARTY.md)) або відтворюється за фактами.
- **Ліцензія:** GPL-3.0-or-later, див. [LICENSE](LICENSE) (текст GPL-3.0; діє «або будь-яка пізніша версія»). MIT — до 17.11.2026; копії, взяті раніше, лишаються під MIT. Код гри — в репозиторії tools, під тією ж ліцензією.
