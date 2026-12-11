# Матрица совместимости ГУ и AID

Найдите слева свой профиль ГУ по установленному software train, MU, заводскому variant и региону. Затем откройте результат в колонке версии мода из вашего SD-пакета. Список входящих в пакет профилей сохранён в `MANIFEST.json`. [Как определить ГУ](HU-MST2-Delphi-MU0879-02-identity-and-variants.md)

## Результаты по версиям мода

| Профиль ГУ | Установленное ПО / MU | Класс | Видео по умолчанию | `0.0.6` | `0.0.4` | `0.0.3` |
|---|---|---|---|---|---|---|
| [EU 17263 · MU0879](../../profiles/delphi-mst2-eu-vw-p0879d-std2plus-variant-17263/profile.json) | `MST2_EU_VW_P0879D` / `0879` | STD2Plus | [1010 × 376](#video-1010x376) | ✅ [Однопрофильная сборка с `aid-10` проверена в автомобиле](PROJECT-validation-summary.md#compat-0012) | ✅ [Проверено в автомобиле с `5NA920790D` (`aid-10`)](PROJECT-validation-summary.md#compat-0009) | ✅ [Установка, автодиагностика и запуск с `5NA920790D`](PROJECT-validation-summary.md#compat-0006) |
| [EU 17263 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-variant-17263/profile.json) | `MST2_EU_VW_P0883D` / `0883` | STD2Plus | [1010 × 376](#video-1010x376) | 🧪 [Проверки на хосте и стенде](PROJECT-validation-summary.md#compat-0013) | 🧪 [Хостовые проверки](PROJECT-validation-summary.md#compat-0010) | 🧪 [Проверки на стенде](PROJECT-validation-summary.md#compat-0004) |
| [NAR → EU 17264 · MU0883](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/profile.json) | `MST2_EU_VW_P0883D` / `0883` | STD2Plus | [1010 × 376](#video-1010x376) | 🧪 [Проверки на хосте и стенде](PROJECT-validation-summary.md#compat-0014) | 🧪 [Хостовые проверки](PROJECT-validation-summary.md#compat-0011) | ✅ [Проверено в автомобиле](PROJECT-validation-summary.md#compat-0005) |

- **✅** — испытано в автомобиле на этой версии. В ячейке указан объём проверки.
- **🧪** — есть результаты проверок на хосте или стенде для этой версии.
- **↗** — ссылка на испытание в автомобиле на предыдущем публичном выпуске.
- **❌** — воспроизведён сбой. Сценарий и условия указаны в карточке.
- **—** — в матрице для этой версии нет результата.

В названии строки указаны заводской регион и variant. `NAR → EU` означает, что на плате с заводским регионом NAR установлено ПО региона EU. Ссылка из строки открывает точный JSON профиля.

## Видеопрофили и проверенные AID

В переносимых сборках `MANIFEST.json` хранит доступные ID видео для каждого профиля ГУ. Полный пакет 0.0.6 предлагает экспериментальный `aid-12` в дополнение к `aid-10` по умолчанию. Модель и ПО проверенной AID и версию мода сверяйте по карточке результата. [Заметки о выпуске 0.0.6](PROJECT-release-0.0.6.md)

Числа в названиях обозначают класс диагонали приборки в дюймах. `aid-10` рассчитан на 10-дюймовый класс, `aid-12` — на 12,3-дюймовую `3G0920791D`. У каждого видеопрофиля своя фиксированная геометрия. Установщик автоматически определяет ГУ, а видеопрофиль можно выбрать в `config.ini`. Перед выбором сверяйте модель и ПО приборки с таблицами ниже. [Выбор видео](PROJECT-user-guide.md#configuration)

По номерам приборок других ревизий см. [кандидатов для проверки геометрии](#aid-geometry-candidates).

<a id="video-1010x376"></a>

### AID 10″ · 1010 × 376 · Android Auto

Видеопрофиль [`aid-10`](../../video-profiles/aid-10.json) задаёт кодированный кадр **1024 × 384** и видимую область **1010 × 376**.

| Модель AID | ПО / HW | На чём проверено |
|---|---|---|
| `5NA920790D` | SW `1701` / HW `508` | EU 17263 · MU0879, [выпуск `0.0.3`](PROJECT-validation-summary.md#compat-0006), [выпуск `0.0.4`](PROJECT-validation-summary.md#compat-0009) и [однопрофильная сборка `0.0.6`](PROJECT-validation-summary.md#compat-0012) |
| `17A920790D` | Не сообщены | NAR → EU 17264 · MU0883, [выпуск `0.0.3`](PROJECT-validation-summary.md#compat-0005) и [прогон тестовой сборки](PROJECT-validation-summary.md#compat-0007) |

Установщик выбирает профиль по данным ГУ. Список AID показывает, на каких приборках уже проверяли этот формат видео. За подтверждением конкретной связки ГУ, AID и версии мода обращайтесь к карточке результата.

<a id="video-800x480"></a>

### AID 12,3″ · 800 × 480 · Android Auto · экспериментальный профиль

Видеопрофиль [`aid-12`](../../video-profiles/aid-12.json) задаёт кодированный кадр и видимую область **800 × 480** для 12,3-дюймовой `3G0920791D`, SW `4191`. Испытание этого видеопрофиля в автомобиле с 0.0.6 ещё предстоит. [Выбор видео](PROJECT-user-guide.md#configuration)

<a id="aid-geometry-candidates"></a>

### Кандидаты для проверки геометрии

Список собран по исследованиям MIB2 High. Источники описывают вход карты или родство приборок. Для совместимости с модом Delphi требуется отдельно проверить конкретную связку ГУ, номер и ПО AID.

| Какой профиль проверить | Дополнительные AID | Основание |
|---|---|---|
| `aid-10` · 1010 × 376 | `5E0920790A` | Во внешнем референсе измерена штатная область карты 1010 × 376 для SW `1691` / HW `508`. [Измерения области карты](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/research/firmware/MIB2_CLUSTER_DISPLAY_TRANSPORT_KNOWLEDGE_BASE.md#capability-matrix) |
| `aid-10` · 1010 × 376 | `5F0920790A`, `565920790A` | Родственные приборки Continental FPK Entry. Геометрию входа карты для этих номеров ещё нужно подтвердить. [Семейства приборок](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/testing/COMPATIBILITY_MATRIX.md#cluster-family-capability-summary) |
| `aid-12` · 800 × 480 | Другие суффиксы `3G0920791`, семейства `5NA920791` и `5G1920791` | 800 × 480 — референс сообщества для раннего семейства Continental FPK. Геометрию и приём H.264 по MOST нужно проверить на конкретной ревизии. [Семейства приборок](https://github.com/harman-f/mhi2_altscreen_carplay/blob/main/docs/testing/COMPATIBILITY_MATRIX.md#cluster-family-capability-summary) |

[Как добавить профиль или результат](PROJECT-contributing.md#compatibility-evidence) · [Карточки проверок](PROJECT-validation-summary.md) · [Содержание](README.md) · [English](../en/PROJECT-compatibility-matrix.md)
