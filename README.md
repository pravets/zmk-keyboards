# zmk-keyboards

Единый репозиторий прошивок ZMK для всех моих клавиатур. Sweep Square, Lapka и Keyatura — **36 клавиш (3×5 + 3 тамб)** на `nice_nano_v2` с одинаковым логическим порядком клавиш, поэтому **раскладка одна на всех** и правится в одном месте. Charybdis — 35 клавиш (3×5 + 3/2 тамба) на `nice_nano_v2` + донгл на XIAO BLE со статус-экраном, у неё своя раскладка.

| Клавиатура | Shield | Конструкция | Central | Studio |
|---|---|---|---|---|
| Sweep Square | `sweep_square_left` / `_right` | сплит, direct GPIO | левая половина | ✅ (left) |
| Lapka | `wellum36_left` / `_right` / `_dongle` | сплит + донгл | донгл | ✅ (dongle) |
| Keyatura | `keyatura` | unibody, матрица + PWM LED | — | ✅ |
| Charybdis 3×5 | `charybdis_left` / `_right` / `_dongle` (+ `dongle_screen`) | сплит + донгл, трекбол PMW3610 | донгл | ✅ (dongle) |

## Как это устроено

```
config/
├── west.yml              # ОДИН пин ZMK (v0.3) + модули для всех клавиатур
├── default.conf          # общие настройки (применяются ко всем сборкам)
├── common/               # ← ЯДРО ПЕРЕИСПОЛЬЗОВАНИЯ
│   ├── behaviors.dtsi    #   HRM (hml/hmr), tap-dance, тюнинг &mt
│   ├── combos.dtsi       #   Х/Ъ, переключение языка, Ctrl+Z/X/C/V
│   ├── macros.dtsi       #   переключение раскладки ОС, space→точка, end→enter
│   └── keymap-36.dtsi    #   все 6 слоёв: en, ru, sym_en, sym_ru, nav, adj
├── sweep_square.keymap   # тонкая обёртка: include common/*
├── wellum36.keymap       # тонкая обёртка
├── keyatura.keymap       # обёртка + оверрайд слоя adj (LED-индикаторы)
├── charybdis.keymap      # своя раскладка: 35 клавиш, не `keymap-36.dtsi`
└── *.conf                # per-family настройки
boards/shields/           # ТОЛЬКО железо (dtsi/overlay/Kconfig), без keymap
build.yaml                # вся матрица сборок
```

**Правило:** правишь раскладку/поведения/комбо в `config/common/` — изменение доезжает до всех клавиатур одним коммитом. Индивидуальные отличия (например, LED-индикаторы Keyatura) — оверрайд нужного слоя в обёртке `config/<family>.keymap`.

ZMK сам подбирает `config/<family>.keymap` для `<family>_left/_right/_dongle` (по имени семейства), а `.conf` складывает слоями: `default.conf` → `<family>.conf` → `<shield>.conf`. Поэтому хаки с workflow не нужны.

## Сборка

### GitHub Actions (основной способ)
Push в любую ветку запускает `.github/workflows/build.yml` → reusable workflow ZMK собирает все цели из `build.yaml`. Артефакты (`.uf2`) — во вкладке Actions каждого запуска. Цели:

- `sweep_square_left` (Studio), `sweep_square_right`
- `wellum36_left`, `wellum36_right`, `wellum36_dongle` (Studio)
- `keyatura` (Studio)
- `charybdis_dongle` на `seeeduino_xiao_ble` + `dongle_screen` (Qube, Studio), `charybdis_dongle` на `nice_nano_v2` (без экрана, Studio), `charybdis_left`, `charybdis_right`
- `settings_reset` (сброс настроек/BT-привязок, обе платформы)

### Локально
Через devcontainer (`.devcontainer/`, образ `zmkfirmware/zmk-dev-arm`) или вручную:

```bash
west init -l config
west update
west zephyr-export
west build -s zmk/app -b nice_nano_v2 -d build/keyatura -- \
  -DZMK_CONFIG="$(pwd)/config" -DSHIELD=keyatura \
  -DCONFIG_ZMK_STUDIO=y -S studio-rpc-usb-uart
# прошивка: build/keyatura/zephyr/zmk.uf2
```

## Прошивка

- **Сплит:** при смене раскладки перепрошивается только **central** (у Sweep — левая, у Lapka — донгл). Половины — один раз.
- **Keyatura:** одна плата.
- Донгл Lapka и левая Sweep несут Studio (`studio-rpc-usb-uart`).
- **Charybdis:** донгл — central, при смене раскладки прошивается только он. Порядок первой прошивки (обязательно): `settings_reset` + прошивка на правую половину → то же на левую → то же на донгл → включить обе половины.

## Зависимости (запинены в west.yml)

- **ZMK** `v0.3` — единая ревизия для всех (HRM-тайминги, Studio, pointing, soft-off, physical-layouts — всё есть).
- **zmk-locales** (crazy-keyboards) — русские keycode'ы `<locale/keys_ru.h>`.
- **zmk-vfx-indicator** (greengrocer98) — LED-индикаторы батареи/соединения (только Keyatura).
- **zmk-pmw3610-driver** (ergohaven, ветка `eh`) — драйвер трекбола PMW3610 (`CONFIG_PMW3610`, `pixart,pmw3610`); ветка совместима с ZMK `v0.3`.
- **ergohaven-zmk-qube** (ergohaven, ветка `eh`) — статус-экран донгла (shields `qube` для E73 и `dongle_screen`, LVGL UI).

## Charybdis 3×5 + донгл (Qube вместо Prospector)

Железо и раскладка портированы из [devpew/charybdis-3-5-dongle-prospector-studio](https://github.com/devpew/charybdis-3-5-dongle-prospector-studio). Донгл собран на **Ergohaven Qube** — это плата Ergohaven **E73 (2G4M08S1C, nRF52840)** с ST7789 240×280, а не XIAO BLE. Поэтому:

| Железо донгла | board | shield |
|---|---|---|
| Ergohaven Qube (покупной) | `ergohaven` | `charybdis_dongle qube dongle_screen` |
| DIY-донгл на XIAO BLE с тем же экраном | `seeeduino_xiao_ble` | `charybdis_dongle dongle_screen` |
| XIAO/nice!nano без экрана | `seeeduino_xiao_ble` / `nice_nano_v2` | `charybdis_dongle` |

Определение платы — по плате, **не по экрану**: `dongle_screen` умеет оба варианта, а `qube` добавляет пины дисплея для E73. Прошивка XIAO-варианта на Qube заливается в UF2-загрузчик, но не запускается: у XIAO `code_partition` начинается с `0x27000`, у E73 — с `0x26000`, и загрузчик Qube прыгает не туда. Симптом: экран чёрный, USB-устройство не появляется.

Определения платы `ergohaven` вендорены в `boards/arm/ergohaven/` (MIT, из `ergohaven/ergohaven-zmk`) — без них board не найти в остальных репозиториях.

Что даёт донгл:

- донгл = central, половины — периферия (батарея половин живёт в разы дольше);
- донгл работает в BIOS и на машинах без Bluetooth;
- статус-экран: слой, модификаторы, батареи половин, WPM, output.

Отличия от остальных клавиатур репозитория:

- **35 клавиш** (тамбы 3 слева / 2 справа), поэтому своя раскладка `config/charybdis.keymap` — `common/keymap-36.dtsi` не подходит по числу биндингов;
- общие `common/behaviors.dtsi`, `common/combos.dtsi`, `common/macros.dtsi` тоже не подключаются: их позиции рассчитаны на 36-клавишную сетку. HRM/комбо Charybdis живут в её keymap-файле;
- трекбол PMW3610 на правой половине, курсор/скролл отдаются на донгл через `zmk,input-split`; кнопки мыши включаются автоматически при движении шара (`auto_mouse_layer`, 1000 мс), прокрутка — на слое Function.

## Добавить новую клавиатуру (той же геометрии 3×5+3)

1. Каталог железа в `boards/shields/<name>/` (dtsi/overlay/Kconfig/zmk.yml), **без keymap**.
2. Обёртка `config/<name>.keymap` (include `common/*`) + `config/<name>.conf`.
3. Строки в `build.yaml`.

Раскладка переиспользуется как есть. Для другой геометрии (пример — Charybdis 3×5) — свой keymap-файл: `common/*.dtsi` рассчитаны на 36-клавишную сетку, поэтому в такой keymap переносится только идея, а не файлы.

## Важно

- **Репо — источник истины.** ZMK Studio пишет правки в память устройства, они не попадают сюда. Удачное из Studio переносить в `common/` и пересобирать.
- Не держать keymap внутри `boards/shields/` — только в `config/`.
