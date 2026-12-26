# BlockLauncher 1.1.5 Modern (ARM64 Host)

> **Запуск оригинального 32-битного Minecraft: Pocket Edition 1.1.5 и BlockLauncher (ModPE `.js` скрипты + `.ptpatch` патчи) на современных 64-битных Android-смартфонах (ARM64-only, Android 8–17) — без root и без виртуальных машин.**
>
> **Run original 32-bit Minecraft: Pocket Edition 1.1.5 and BlockLauncher (ModPE `.js` scripts + `.ptpatch` patches) natively on modern 64-bit-only ARM64 Android devices (Android 8–17) — no root, no VM.**

---

**Автор / Author:** wwew — Telegram: **[@wew0wx](https://t.me/wew0wx)** (`@wew0wx | wwew`)

---

## Как это работает / How It Works

Современные смартфоны (Snapdragon 8 Gen 3 / 8 Elite, Dimensity 9300–9500, Pixel 7–10 и др.) аппаратно убрали поддержку 32-битных `armeabi-v7a` приложений (`32-bit ABIs: []`), поэтому оригинальные MCPE 1.1.5 и BlockLauncher на них просто не устанавливаются.

**BlockLauncher 1.1.5 Modern** решает эту проблему внутри одного нативного 64-битного APK (`arm64-v8a`) через встроенный user-space транслятор:

- **ARM32 → ARM64 JIT ([Dynarmic](https://github.com/azahar-emu/dynarmic)):** компилирует машинный код ARMv7 / Thumb-2 в нативный код ARM64 прямо на лету.
- **Свой ELF32-загрузчик:** загружает в 32-битную виртуальную память оригинальные `libfmod.so`, `libminecraftpe.so` (38 МБ, 147 561 релокация, 2 046 C++-конструкторов) и 32-битный стек BlockLauncher (`libgnustl_shared.so`, `libmcpelauncher_tinysubstrate.so`, `libmcpelauncher.so`).
- **Прямой проброс железа (Thunking):** OpenGL ES / EGL (видеочип телефона), FMOD / AudioTrack (звук), `libandroid` / ALooper / AInputQueue / AAssetManager (ввод и ресурсы) и POSIX / LevelDB (сохранение миров) работают напрямую на хосте — игра идёт плавно (~100–120 FPS).
- **Двусторонний 64↔32 JNI-мост:** 200+ автогенерированных трамплинов связывают 64-битную Java (ART, Android 11–17, Rhino JS) с 32-битным C++ кодом MCPE и BlockLauncher.
- **Поддержка 4 КБ и 16 КБ страниц памяти:** совместимо как с классическими ядрами (4 KiB), так и с новыми Android 15–17 устройствами с 16 KiB страницами (Pixel 9/10 и др.).

---

## Возможности / Features

- Полноценный **Minecraft PE 1.1.5** (3D-графика, звук, миры LevelDB, ввод текста / клавиатура Android 11–17).
- **ModPE скрипты (`.js`, `.modpkg`)** на движке Rhino (`newLevel`, `modTick`, `useItem`, `procCmd`, `attackHook`, `Entity`, `Player`, `Level`, `ModPE` и др.).
- **Патчи `.ptpatch`** без лимита на 3 патча + встроенный **TinySubstrate** (`MSHookFunction`, расширение ID предметов до 4096).
- **Безопасный режим (Safe Mode)** — запуск чистой MCPE 1.1.5 без модов одной галочкой.
- **Импорт APK через системный проводник (SAF)** — не требует root и установки отдельного пакета `com.mojang.minecraftpe`.
- **Доступ к `/sdcard` (All Files Access)** одной кнопкой для скриптов, читающих конфиги и ресурсы с памяти телефона.
- **Встроенная диагностика («Скопировать лог»)** — сохраняет нативные и Java-логи для быстрой отладки на любых устройствах.

---

## Установка и запуск / Installation

> **Важно / Legal Notice:** Этот репозиторий **не содержит** APK-файл или ресурсы Minecraft: Pocket Edition (собственность Mojang / Microsoft). Вы должны предоставить собственный легальный APK **MCPE 1.1.5.x (`armeabi-v7a`)**.

1. Скачайте последний APK со страницы **[Releases](../../releases)** (или из артефактов вкладки **Actions**).
2. Установите **BlockLauncher 1.1.5 Modern** на смартфон (Android 8.0+, `arm64-v8a`).
3. Нажмите **«Выбрать APK 1.1.5»** и укажите ваш файл `Minecraft PE 1.1.5 (armeabi-v7a).apk` — лаунчер сам распакует нужные библиотеки во внутреннее хранилище.
4. *(По желанию, для скриптов с доступом к `/sdcard`)* Нажмите **«Выдать доступ к файлам (/sdcard)»** и разрешите доступ.
5. *(По желанию)* Добавьте свои скрипты в **«Скрипты ModPE (.js)»** или нажмите **«+ Тест-скрипт ModPE»** для проверки (в мире напишите `/sword` в чат или тапните по блоку).
6. Нажмите **«Запустить BlockLauncher (MCPE 1.1.5)»**!

---

## Совместимость / Compatibility

| Параметр | Статус |
|---|---|
| Архитектура | `arm64-v8a` (включая чистые 64-bit-only устройства без `armeabi-v7a`) |
| Версия Android | Android 8.0 – 17 (API 26 – 37) |
| Размер страниц ядра | 4 KiB и 16 KiB (включая Pixel 9/10 и новые Android 15–17) |
| Проверено вживую | **vivo X300** (`V2515`, Dimensity / `k6993v1_64`, **Android 17 API 37**, `32-bit ABIs: []`) |
| Версия игры | Minecraft: Pocket Edition **1.1.5.0 / 1.1.5.1 (`armeabi-v7a`)** |

> **Примечание для GrapheneOS / кастомных прошивок:** для работы JIT-транслятора (`mmap(RWX)`) включите *Exploit protection compatibility mode* в настройках приложения.
>
> **Примечание по ModPE-скриптам:** движок Rhino в BlockLauncher использует **ES5 JavaScript** (`var`, `function()`). Скрипты с синтаксисом ES6+ (`let`, `const`, стрелочные функции `=>`, шаблонные строки) нужно переписать в ES5.

---

## Нашли баг на своём устройстве? / Reporting Issues

Нажмите в главном окне лаунчера кнопку **«Скопировать лог»** и отправьте его:
- в **[GitHub Issues](../../issues)**, или
- в Telegram: **[@wew0wx](https://t.me/wew0wx)** (`@wew0wx | wwew`).

---

## Сборка из исходников / Building from Source

Полная автоматическая сборка настроена в [`.github/workflows/build-apk.yml`](.github/workflows/build-apk.yml):
1. **32-битный гостевой стек BlockLauncher** (`assets/bl_arm32/*.so`) собирается через Android NDK r16b скриптом `scripts/build_native.sh`.
2. **64-битный хост + Dynarmic A32 JIT** (`jniLibs/arm64-v8a/libblhost.so`) собирается через современный Android NDK (r25+, C++20, `-Wl,-z,max-page-size=16384`) скриптом `scripts/build_host_arm64.sh`.
3. **APK** собирается через Gradle 8.7 (`gradle assembleDebug`) с постоянным ключом подписи для бесшовных обновлений поверх старых версий.

При добавлении новых `native`-методов в `ScriptManager.java` перегенерируйте 64→32 трамплины командой:
```bash
python3 host_arm64/tools/gen_bl_jni_trampolines.py
```

---

## Благодарности / Credits

- **wwew ([@wew0wx](https://t.me/wew0wx))** — инициатор, тестирование и выпуск **BlockLauncher 1.1.5 Modern (ARM64)**.
- **[zhuowei / MCPELauncher](https://github.com/zhuowei/MCPELauncher)** — оригинальный код BlockLauncher.
- **[azahar-emu / dynarmic](https://github.com/azahar-emu/dynarmic)** — ARM32 → ARM64 JIT-рекомпилятор Dynarmic.
- **Mozilla Rhino**, **aFileChooser** (Paul Burke), **PTPatchTool** (Snowbound), **Cydia Substrate / TinySubstrate**.
