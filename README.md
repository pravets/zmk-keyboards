# zmk-keyboards

Единый репозиторий прошивок ZMK для всех моих клавиатур. Все три — **36 клавиш (3×5 + 3 тамб)** на `nice_nano_v2`, с одинаковым логическим порядком клавиш, поэтому **раскладка одна на всех** и правится в одном месте.

| Клавиатура | Shield | Конструкция | Central | Studio |
|---|---|---|---|---|
| Sweep Square | `sweep_square_left` / `_right` | сплит, direct GPIO | левая половина | ✅ (left) |
| Lapka | `wellum36_left` / `_right` / `_dongle` | сплит + донгл | донгл | ✅ (dongle) |
| Keyatura | `keyatura` | unibody, матрица + PWM LED | — | ✅ |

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
- `settings_reset` (сброс настроек/BT-привязок)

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

## Зависимости (запинены в west.yml)

- **ZMK** `v0.3` — единая ревизия для всех (HRM-тайминги, Studio, pointing, soft-off, physical-layouts — всё есть).
- **zmk-locales** (crazy-keyboards) — русские keycode'ы `<locale/keys_ru.h>`.
- **zmk-vfx-indicator** (greengrocer98) — LED-индикаторы батареи/соединения (только Keyatura).

## Добавить новую клавиатуру (той же геометрии 3×5+3)

1. Каталог железа в `boards/shields/<name>/` (dtsi/overlay/Kconfig/zmk.yml), **без keymap**.
2. Обёртка `config/<name>.keymap` (include `common/*`) + `config/<name>.conf`.
3. Строки в `build.yaml`.

Раскладка переиспользуется как есть. Для другой геометрии — свой keymap-файл, но поведения/комбо/макросы из `common/` всё равно общие.

## Важно

- **Репо — источник истины.** ZMK Studio пишет правки в память устройства, они не попадают сюда. Удачное из Studio переносить в `common/` и пересобирать.
- Не держать keymap внутри `boards/shields/` — только в `config/`.
