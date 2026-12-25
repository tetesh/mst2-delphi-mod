# Матрица совместимости ГУ и AID

Найдите свой профиль по заводскому Variant и региону, классу и версии установленного ПО. Затем откройте результат для нужной версии мода. Список входящих в пакет профилей сохранён в `MANIFEST.json`. [Как определить своё ГУ](PROJECT-hu-identification.md)

## Поддерживаемые конфигурации ГУ

Поддерживаются только **MU0879 и MU0883** в перечисленных ниже конфигурациях. **MU0879 рекомендуем как наиболее стабильную версию.** MU0883 — самая новая в рассматриваемой ветке, но имеет отдельные проблемы. Номера MU не задают хронологию выпусков. [Порядок версий ПО](PROJECT-hu-identification.md#firmware-versions)

Перечисленные конфигурации **Delphi MST2 STD2 Plus** поддерживают Android Auto и Apple CarPlay. STD2 Standard и STD2 Nav не входят в список поддерживаемых конфигураций. [Подробнее о CarPlay](PROJECT-carplay.md)

| Профиль ГУ | Заводской Variant | Заводской регион | Класс ПО | Регион ПО | Установленный Train / MU |
|---|---|---|---|---|---|
| [EU 17263 · MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | **17263** | EU | **STD2 Plus** | EU | `MST2_EU_VW_P0879D` / **0879** |
| [EU 17263 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | **17263** | EU | **STD2 Plus** | EU | `MST2_EU_VW_P0883D` / **0883** |
| [NAR → EU 17264 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | **17264** | NAR | **STD2 Plus** | EU | `MST2_EU_VW_P0883D` / **0883** |

Для выбора профиля должны совпадать все перечисленные поля. Установщик дополнительно сверяет типы программных компонентов. Наличие профиля означает, что для этой конфигурации предусмотрена сборка; результаты испытаний в автомобиле указаны отдельно ниже.

`NAR → EU` означает, что на плате с заводским регионом NAR установлено ПО региона EU. Видеопрофиль по умолчанию для всех трёх конфигураций — [`aid-10`, 1010 × 376](#video-1010x376).

<a id="результаты-android-auto-по-версиям-мода"></a>

## Проверки по версиям мода

**Apple CarPlay добавлен в [1.0.1](PROJECT-release-1.0.1.md)** для всех трёх профилей ГУ и входит в последующие полные пакеты. В таблице приведены результаты проверок каждой версии.

| Профиль ГУ | `1.0.5` | `1.0.3` | `1.0.2` | `1.0.1` | `0.0.7` | `0.0.6` | `0.0.4` | `0.0.3` |
|---|---|---|---|---|---|---|---|---|
| [EU 17263 · MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | ✅ [Совместимость с `aid-10` подтверждена](PROJECT-validation-summary.md#vehicle-105-eu0879-aid10) | ✅ [AA, CarPlay и nextGet toolbox с `aid-10`](PROJECT-validation-summary.md#vehicle-103-eu0879-aid10) | ✅ [AA и CarPlay с `aid-10`](PROJECT-validation-summary.md#vehicle-102-eu0879-aid10) | ✅ [AA и CarPlay с `aid-10`](PROJECT-validation-summary.md#vehicle-101-eu0879-aid10) | ✅ [Проверено в автомобиле с `aid-10`](PROJECT-validation-summary.md#compat-0015) | ✅ [Проверено в автомобиле](PROJECT-validation-summary.md#compat-0012) | ✅ [Проверено в автомобиле с `5NA920790D` (`aid-10`)](PROJECT-validation-summary.md#compat-0009) | ✅ [Установка, автодиагностика и запуск с `5NA920790D`](PROJECT-validation-summary.md#compat-0006) |
| [EU 17263 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | 🧪 [Сборки и компоненты; проверка в авто предстоит](PROJECT-validation-summary.md#release-105-validation) | 🧪 [Сборка и проверки пакета; проверка в авто предстоит](PROJECT-validation-summary.md#release-103-validation) | 🧪 [Сборка и тесты компонентов прошли. Автомобильная проверка предстоит](PROJECT-validation-summary.md#release-102-validation) | 🧪 [Сборки/хост; автомобильная проверка предстоит](PROJECT-validation-summary.md#carplay-validation) | 🧪 [Хост и сборка для ГУ](PROJECT-validation-summary.md#compat-0015)<br>🚗 Проверка предстоит | 🧪 [Проверки на хосте и стенде](PROJECT-validation-summary.md#compat-0013) | 🧪 [Хостовые проверки](PROJECT-validation-summary.md#compat-0010) | 🧪 [Проверки на стенде](PROJECT-validation-summary.md#compat-0004) |
| [NAR → EU 17264 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | ✅ [Совместимость с `aid-10` подтверждена](PROJECT-validation-summary.md#vehicle-105-nar2eu0883) | 🧪 [Сборка и проверки пакета; проверка в авто предстоит](PROJECT-validation-summary.md#release-103-validation) | ✅ [AA, CarPlay и компас](PROJECT-validation-summary.md#vehicle-102-nar2eu0883) | ✅ [AA, CarPlay и компас](PROJECT-validation-summary.md#vehicle-101-nar2eu0883) | 🧪 [Хост и сборка для ГУ](PROJECT-validation-summary.md#compat-0015)<br>🚗 Проверка предстоит | ✅ [Проверено в автомобиле](PROJECT-validation-summary.md#compat-0014) | 🧪 [Хостовые проверки](PROJECT-validation-summary.md#compat-0011) | ✅ [Проверено в автомобиле](PROJECT-validation-summary.md#compat-0005) |


- **✅** — испытано в автомобиле на этой версии. В ячейке указан объём проверки.
- **🧪** — есть результаты проверок на хосте, сборки для ГУ или стендовых испытаний. Уровень проверки указан в карточке.
- **↗** — ссылка на испытание в автомобиле на предыдущем публичном выпуске.
- **❌** — воспроизведён сбой. Сценарий и условия указаны в карточке.
- **—** — в матрице для этой версии нет результата.

## Видеопрофили и проверенные AID

В переносимых сборках `MANIFEST.json` хранит доступные ID видео для каждого профиля ГУ. Полный пакет предлагает экспериментальный `aid-12` в дополнение к `aid-10` по умолчанию. Модель и ПО проверенной AID и версию мода сверяйте по карточке результата.

ID сохранены для совместимости. `aid-10` рассчитан на AID 10.25 дюйма, `aid-12` — на 12,3-дюймовую `3G0920791D`. Раскладку определяет выбранный видеопрофиль. Установщик автоматически определяет ГУ. В полном пакете toolbox `config.ini` выбирает AID только при первой установке; после установки выбор меняется в nextGet toolbox на ГУ, а обновление его сохраняет. Перед выбором сверяйте модель и ПО приборки с таблицами ниже. [Выбор видео](PROJECT-user-guide.md#configuration)

По номерам приборок других ревизий см. [кандидатов для проверки геометрии](#aid-geometry-candidates).

<a id="video-1010x376"></a>

### AID 10.25 дюйма · 1010 × 376 · Android Auto

Видеопрофиль [`aid-10`](../../video-profiles/aid-10.json) задаёт кодированный кадр **1024 × 384** и видимую область **1010 × 376**. Этот видеопрофиль использует общую раскладку для всех трёх профилей ГУ. Боковые панели навигации и музыки предусмотрены для полноэкранного вида карты. В остальных режимах раскладку определяет AID. Результаты проверки каждой связки указаны выше. [Раскладки видео](AID-5NA920790D-04-video-and-aa-layout.md)

| Модель AID | ПО / HW | На чём проверено |
|---|---|---|
| `5NA920790D` | SW `1701` / HW `508` | EU 17263 · MU0879, [выпуск `0.0.3`](PROJECT-validation-summary.md#compat-0006), [выпуск `0.0.4`](PROJECT-validation-summary.md#compat-0009), [выпуск `0.0.6`](PROJECT-validation-summary.md#compat-0012) и [выпуск `0.0.7`](PROJECT-validation-summary.md#compat-0015) |
| `17A920790D` | Не сообщены | NAR → EU 17264 · MU0883, [выпуск `0.0.3`](PROJECT-validation-summary.md#compat-0005) и [прогон тестовой сборки](PROJECT-validation-summary.md#compat-0007) |

Установщик выбирает профиль по данным ГУ. Список AID показывает, на каких приборках уже проверяли этот формат видео. За подтверждением конкретной связки ГУ, AID и версии мода обращайтесь к карточке результата.

CarPlay на `aid-10` принимает H.264 с кодированным растром 1024×384 и видимой областью 1010×376. Мод передаёт исходный H.264 телефона без перекодирования. [Геометрия CarPlay](PROJECT-carplay.md)

<a id="video-800x480"></a>

### AID 12.3 дюйма · 800 × 480 · экспериментальный профиль

Видеопрофиль [`aid-12`](../../video-profiles/aid-12.json) задаёт кодированный кадр и видимую область **800 × 480** для 12,3-дюймовой `3G0920791D`, SW `4191`. Android Auto использует весь кадр телефона 800×480 и перекодирует его. CarPlay использует тот же растр для отдельного потока H.264, который передаётся по MOST без перекодирования. [Выбор видео](PROJECT-user-guide.md#configuration) · [Геометрия CarPlay](PROJECT-carplay.md)

> AID 12.3 дюйма — экспериментальная поддержка. На физической приборке не проверена ни с Android Auto, ни с Apple CarPlay. Стендовые проверки перечислены отдельно.

<a id="aid-geometry-candidates"></a>

### Кандидаты для проверки геометрии

Список собран по исследованиям MIB2 High. Источники описывают вход карты или родство приборок. Для совместимости с модом Delphi требуется отдельно проверить конкретную связку ГУ, номер и ПО AID.

| Какой профиль проверить | Дополнительные AID | Основание |
|---|---|---|
| `aid-10` · 1010 × 376 | `5E0920790A` | Во внешнем референсе измерена штатная область карты 1010 × 376 для SW `1691` / HW `508`. [Измерения области карты](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/research/firmware/MIB2_CLUSTER_DISPLAY_TRANSPORT_KNOWLEDGE_BASE.md#capability-matrix) |
| `aid-10` · 1010 × 376 | `5F0920790A`, `565920790A` | Родственные приборки Continental FPK Entry. Геометрию входа карты для этих номеров ещё нужно подтвердить. [Семейства приборок](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/testing/COMPATIBILITY_MATRIX.md#cluster-family-capability-summary) |
| `aid-12` · 800 × 480 | Другие суффиксы `3G0920791`, семейства `5NA920791` и `5G1920791` | 800 × 480 — референс сообщества для раннего семейства Continental FPK. Геометрию и приём H.264 по MOST нужно проверить на конкретной ревизии. [Семейства приборок](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/testing/COMPATIBILITY_MATRIX.md#cluster-family-capability-summary) |

## Исходная конфигурация проекта

На этой связке проект изначально разрабатывался и проверялся в автомобиле.

| Компонент | Конфигурация |
|---|---|
| ГУ | Delphi MST2 STD2 Plus Volkswagen |
| Установленное ПО (train / MU) | `MST2_EU_VW_P0879D` / `0879` |
| Заводская идентичность | variant `17263`, EU |
| AID | `5NA920790D`, SW `1701` / HW `508` |
| Телефон | Android Auto |

[Как добавить профиль или результат](PROJECT-contributing.md#compatibility-evidence) · [Карточки проверок](PROJECT-validation-summary.md) · [Содержание](README.md) · [English](../en/PROJECT-compatibility-matrix.md)
