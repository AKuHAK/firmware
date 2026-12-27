# OpenGate — встроенный загрузчик PS2 для sd2psx-firmware

OpenGate — встроенная в прошивку RP2040 (`sd2psXtd` / `ReNavi`) виртуальная 64 МБ карта памяти для ранней загрузки пользовательского `BOOT.ELF` на PlayStation 2 без отдельного `FreeMcBoot` на карте.

Данная ветка (`opengate`) синхронизирована с форком **ReNavi** (`sd2psx-firmware`) и переработана по сравнению с оригинальным `amxcs/OpenGate`: удалены жёсткие таблицы привязки к `ROMVER`, добавлен динамический поиск всех системных адресов в памяти IOP/EE, вычищены отладочные SD-логи по умолчанию и значительно сокращён объём Flash.

---

## 1. Ключевые отличия от `amxcs/OpenGate`

| Параметр | `amxcs/OpenGate` | Текущая реализация |
| --- | --- | --- |
| Зависимость от `ROMVER` | Таблицы смещений, профили и пробы под конкретные версии BIOS | **Без проверок `ROMVER`**: адреса находятся динамически по сигнатурам |
| Размер `opengate_builtin_data.inc` | 1 468 страниц (~483 КБ blob) | **97 страниц (~22 КБ blob)** — экономия ~460 КБ Flash |
| Размер `boot.irx` | 16 821 байт | **11 221 байт** |
| Отладочные логи на SD | `OGLOG.TXT` / `GATEB/OB2*.BIN` включены | Выключены по умолчанию (`OPENGATE_DEBUG_LOGS=OFF` → `OPENGATE_QUIET=1`) |
| Потокобезопасность флагов | Обычные переменные | `__atomic_load_n` / `__atomic_store_n` для `opengate_active` и `opengate_pending` |
| Синхронизация с ReNavi | Старая база `sd2psXtd` | Слияние с `renavi/main` (`06af472`) |

---

## 2. Архитектура и схема загрузки

```mermaid
flowchart TD
    A["PS2 BootROM (OSDSYS / XMCMAN / MCMAN)"] -->|"Чтение виртуальной 64 МБ карты"| B["RP2040: opengate_builtin.c"]
    B -->|"Страницы 0..254 (201 = ECC-триггер)"| C["stage1.S @ 0x00008FE0 (sysclib)"]
    C -->|"Поиск sysmem (0x41c00000 + 'sysmem') -> AllocSysMemory"| D["stage2_trampoline.S (стр. 59550..59553)"]
    D -->|"Восстановление 0x8FE0 из стр. 59540..59541"| D
    D -->|"Поиск mcman_initcache (0x2409ffff, 0x24080023) -> DESCRIPTORS/BUFFERS"| D
    D -->|"Обход LOADCORE GetLibraryEntryTable()"| D
    D -->|"Поиск ROMDIR -> KERNEL -> SyscallTable"| E["ee_handoff.S @ 0x01EF0000 / 0x81EF0020"]
    D -->|"Загрузка boot.irx (стр. 59490..)"| F["boot.irx (IOP)"]
    E -->|"Перехват первого user-space syscall (пропуск ISR EPC >= 0x80000000)"| G["mini_loader @ 0x00084000"]
    F -->|"MMCE (XSIO2MAN >= 0x102) или raw fallback (стр. 60000+)"| H["Загрузка BOOT.ELF"]
    F -->|"Чтение стр. 59999 (OPENGATE_HANDOVER_PAGE)"| I["RP2040 переключает слот на обычную карту памяти"]
    G --> H
```

---

## 3. Карта страниц виртуальной карты памяти (64 МБ)

| Страницы | Назначение |
| --- | --- |
| `0..254` | Минимальная файловая система карты памяти (superblock, FAT, директория) |
| `201` | Триггер ECC-коррекции (специальные байты spare `[9..11] = 0x70, 0x84, 0xFB`) |
| `254` | Таблица перенаправления кеша `MCMAN` на адрес `0x00008FE0` (`sysclib`) |
| `57926..57927` | `stage1.bin` (1 024 байт) |
| `59490..` | `boot.irx` (IOP-модуль передачи `BOOT.ELF`) |
| `59540..59541` | Резервная копия оригинальных 1 024 байт `sysclib` (`IOP 0x8FE0..0x93DF`) |
| `59550..59553` | `stage2_trampoline.bin` (до 2 048 байт) |
| `59999` | `OPENGATE_HANDOVER_PAGE` — сигнал RP2040 для возврата к обычной карте памяти |
| `60000+` | Содержимое `BOOT.ELF` (до `OPENGATE_MAX_ELF_SIZE = 29 МБ`) |

---

## 4. Описание компонентов

### 4.1. `ps2_boot/stage1.S`
- Размещается в `0x00008FE0` (`sysclib`).
- Принимает адрес возврата вызывающего кода `$t1` в диапазоне `0x00040000..0x0007FFFF` (покрывает `MCMAN 1.00/1.01` и стандартные `1.10–2.50`, DEX и DESR).
- Читает адрес функции чтения страниц прямо из инструкции вызова `jal`, а не из таблицы `ROMVER`.
- Динамически находит таблицу экспортов `sysmem` по сигнатуре `0x41c00000` + `"sysmem\0\0"` и вызывает `AllocSysMemory` (ordinal 4).

### 4.2. `ps2_boot/stage2_trampoline.S`
- Считывает `boot.irx` со страниц `59490..` и резервную копию `0x8FE0` со страниц `59540..59541`.
- Восстанавливает оригинальные 1 024 байт `sysclib` по адресу `0x8FE0`.
- Ищет `mcman_initcache` по паре инструкций `0x2409ffff, 0x24080023` и декодирует адреса `DESCRIPTORS` и `BUFFERS` (36 записей кеша).
- Обходит `LOADCORE` `GetLibraryEntryTable()` для получения активных `intrman`, `sifman`, `sifcmd`, `modload`.
- Сохраняет обработчик `0x80000003` из `sifcmd` (ordinal 11).
- Сканирует `ROMDIR -> KERNEL -> SyscallTable` и копирует по DMA в память EE код `ee_handoff` и 5 срезов `SyscallTable` (`+0x010, +0x050, +0x0A0, +0x130, +0x190`).

### 4.3. `ps2_boot/boot_irx/src/ee_handoff.S`
- `_start` расположен по адресу `0x01EF0000`, `kernel_syscall_hook` — по `0x81EF0020`.
- При прерываниях из ядра (`EPC >= 0x80000000`) передаёт управление дальше без вмешательства.
- На первом системном вызове из user-space восстанавливает `SyscallTable` и делает `eret` на `0x01EF0000`.
- Содержит чистый ассемблерный `mini_loader` по адресу `0x00084000` (без внешнего блоба `sdk_loader.bin`).

### 4.4. `ps2_boot/boot_irx/src/main.c`
- Загружает `BOOT.ELF` через MMCE (`XSIO2MAN >= 0x102`) с fallback на сырое чтение страниц `60000+`.
- По завершении читает `OPENGATE_HANDOVER_PAGE` (`59999`), сообщая RP2040 о необходимости переключить слот обратно на обычную виртуальную карту памяти.

### 4.5. Сторона RP2040 (`src/ps2/`)
- `opengate_builtin.{c,h}`: отдаёт страницы встроенной карты, `boot.irx` и `BOOT.ELF` потоково без хранения 64 МБ в RAM.
- `ps2_cardman.c`: атомарные флаги `opengate_active` и `opengate_pending`.
- `card_emu/ps2_mc_data_interface.c`: увеличен таймаут ожидания данных с `500000U` до `5000000U`.
- Опции CMake:
  - `OPENGATE_BIOS220_AUTH_RESET=ON` — поддержка двухфазного сброса на новых BIOS.
  - `OPENGATE_DEBUG_LOGS=OFF` — отключает запись `OGLOG.TXT` / `GATEB/OB2*.BIN` на SD-карту.

---

## 5. Сборка

### 5.1. Генерация данных OpenGate (`ps2_boot/`)
Сборка выполняется через контейнер `ghcr.io/ps2homebrew/ps2homebrew:v1.0` (для `ee-as` / `iop-gcc` / `iop-as`) и системный `python3`:

```sh
python3 ps2_boot/gen_builtin_data.py src/ps2/opengate_builtin_data.inc
```

### 5.2. Сборка прошивки RP2040 (`sd2psx.uf2`)
```sh
podman run --rm -v "$PWD":/src -w /src ghcr.io/sd2psxtd/sd2psxtd-dev:latest sh -c \
  'cmake -B /tmp/fw-build -DCMAKE_BUILD_TYPE=Release -DVARIANT=SD2PSX -G "Unix Makefiles" && cmake --build /tmp/fw-build -j4'
```

### 5.3. Host unit-тесты
```sh
sh tests/ps1/run_tests.sh && sh tests/mca/run_tests.sh && sh tests/extent_map/run_tests.sh
```

---

## 6. Тестирование в PCSX2

Физическая карта памяти и аппаратный `sd2psx` **не нужны**. Для тестов генерируется виртуальный 64 МБ образ `.ps2` (528 байт на страницу: 512 байт данных + 16 байт ECC/spare):

```sh
python3 ps2_boot/make_pcsx2_mcd.py path/to/BOOT.ELF "$HOME/Library/Application Support/PCSX2/memcards/opengate_test.ps2"
```

### Замечание про DEX BootROM (`DTL-H30002.BIN`)
- Сборка `PCSX2-magicgate-arm64.app` в `CDVD.cpp:1270` жёстко использует `readAndDecryptKeyStore(1)` (retail **CEX** keystore).
- BootROM `DTL-H30002.BIN` (`0120ED`, **DEX/TEST**) запрашивает `AuthKeySelect(0)` (`dex_key`), поэтому в `PCSX2-magicgate-arm64.app` аутентификация карты завершается с ошибкой `Invalid response1` ещё до чтения страницы 0.
- На реальном железе `DTL-H30002` и `sd2psx` (с `keystore.c`) DEX-ключи поддерживаются штатно.
