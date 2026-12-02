# Delphi MU0879: карта файлов проверенного профиля

Карта описывает профиль `delphi-mst2-eu-vw-p0879d-std2plus-variant-17263`. Статус проверки на машине зависит от выпуска, ГУ и модели AID. [Матрица совместимости](PROJECT-compatibility-matrix.md)

## Как читать размещение

Файлы профиля находятся на SD в `profiles/<ID>/payload/`, сохраняя относительную иерархию путей ГУ. Например, `payload/ffs/etc/rc` устанавливается в `/ffs/etc/rc`. Поля `profile.json` содержат точные пути, SHA256, режимы и необходимые SystemManager CRC32/размеры. Эта статья объясняет роли; источником машинных значений остаётся профиль.

Перед первой заменой установщик сохраняет фактические байты, наличие и поддерживаемые метаданные назначения. При полном удалении существовавший до установки файл возвращается, добавленный удаляется. Обновления сохраняют первый бэкап. Поэтому слово «original» в имени runtime-копии не означает, что именно ею нужно восстанавливать исходную систему: восстановление делает установщик по бэкапу пользователя.

## Все 35 поставляемых файлов ГУ

В строке «ELF» обозначен нативный исполняемый файл или библиотека ARM/QNX; происхождение кода указано в описании. «Shell» включает таблицы переменных в shell-синтаксисе. Данные не становятся программой из-за выставленного executable-бита.

| Путь на ГУ | Формат | Назначение и потребитель |
|---|---|---|
| `/extbin/apps/bin/AndroidAuto.aa0879.orig` | ELF | Штатная программа AndroidAuto. Собственный launcher запускает эту сохранённую OEM-копию. |
| `/extbin/apps/bin/.aa-companion-media-r1/ClusterServices.original` | ELF | Штатная программа ClusterServices. Обёртка запускает её с нашим media-preload. |
| `/extbin/apps/bin/.aa-companion-media-r1/libaa-companion-cs.so` | ELF | Собственная библиотека подключения обложек к ClusterServices; загружается обёрткой службы. |
| `/extbin/apps/lib/libautoreceiver.so.1` | ELF | Штатная библиотека GAL для AndroidAuto. |
| `/extbin/apps/lib/aavideo.so` | ELF | Библиотека MOST-видеопередачи: подключается launcher Most, обслуживает поток и сеанс. |
| `/extbin/apps/bin/gfxclient` | ELF | Клиент управления видеоресурсами и согласованием; используется рабочим трактом. |
| `/extbin/apps/bin/.aa-second-probe-live-r1/probe.so` | ELF | Библиотека AA: отдельный видеопоток, структурированные подсказки/медиа и согласование протокола. |
| `/extbin/apps/bin/.aa-live-permanent-r1/owner.txt` | Данные | Идентификатор комплекта runtime, сверяемый AA/MOST-компонентами; это данные, не программа. |
| `/extbin/apps/bin/.aa-live-permanent-r1/rc.early` | Shell | Подготовленная копия раннего rc для следующей загрузки; используется механизмом повторного взведения. |
| `/extbin/apps/bin/.aa-live-permanent-r1/rc.parent` | Shell | Подготовленная копия исходного rc, с которой сверяется механизм повторного взведения. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.sh` | Shell | Поздняя подготовка постоянного режима и следующего запуска; shell-скрипт runtime. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.pins.sh` | Shell | Таблица пинов комплектующих в синтаксисе shell-переменных; текущий runtime проверяет файл, это не самостоятельная служба. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa0879-util` | ELF | Узкий помощник файловых операций позднего runtime; не универсальный набор системных команд. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-live-codec` | ELF | Процесс обработки видео: CPU-декодирование AA, подготовка кадра, аппаратное кодирование и упаковка. |
| `/extbin/apps/bin/.aa-live-permanent-r1/ts-tables.bin` | Данные | Двоичные таблицы MPEG-TS для видеотракта; не исполняемый файл. |
| `/extbin/apps/bin/.aa-live-permanent-r1/gfxclient` | ELF | Закреплённая совместимая копия gfxclient в каталоге runtime. Наличие копии не означает отдельный второй сеанс. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-hwve-worker` | ELF | Закреплённый аппаратный видеопомощник совместимости. Не следует считать его наличие доказательством запуска отдельного worker в каждом сеансе. |
| `/extbin/apps/bin/.aa-live-permanent-r1/protocol.mode` | Данные | Совместимые данные со значением AA 1.7. Активный тракт не использует этот файл для выбора режима; это не переключатель двух версий AA. |
| `/extbin/apps/hmi/HMI/jar/aidnav-clock.so` | ELF | JNI-библиотека монотонного времени для Java-таймеров сеанса. |
| `/extbin/apps/hmi/HMI/jar/mst2-delphi-mod.jar` | JAR | Собственные Java-классы NavSD, карты, подсказок и медиа; подключаются runHMI через boot classpath. |
| `/extbin/apps/hmi/HMI/jar/aidnav-util` | ELF | Узкий файловый/checksum helper; HMI shell-лаунчер runHMI.sh проверяет им JAR и JNI-библиотеку. |
| `/extbin/aavideo/test.meta` | Данные | Длительность и скорость подачи тестового клипа для отправителя. |
| `/extbin/aavideo/test.ts` | Данные | Клип для тестового режима отправителя, сгенерированный из заставки проекта. Заставка обычного режима встроена в кодек. |
| `/extbin/aavideo/ready-observer` | ELF | Необязательный помощник ручной диагностики готовности; не условие обычного показа карты. |
| `/ffs/sbin/navsd-cold-early` | ELF | Ранний нативный помощник подготовки NavSD в RAM; вызывается из rc. |
| `/ffs/sbin/navsd-cold-state/.owner` | Данные | Идентичность раннего комплекта, проверяемая ранним и поздним помощниками. |
| `/ffs/sbin/navsd-cold-state/rc.parent` | Shell | Сохранённая копия исходного rc для проверок раннего состояния и повторного запуска. |
| `/ffs/etc/navsd-cold-parent.ready` | Shell | Рабочая копия исходного rc: ранний hook возвращает её на штатный путь; поздний runtime готовит следующий цикл. |
| `/ffs/etc/procman_core.cfg` | Данные | Конфигурация procman; запускает службы и задаёт ширину видеобуферов ConnectMCP 1024 при сохранённых высотах480. |
| `/extbin/apps/hmi/HMI/runHMI.sh` | Shell | Штатный HMI-лаунчер с подключением нашего JAR/JNI и параметров; сохранён контракт размера/CRC32. |
| `/extbin/apps/bin/Most` | ELF | Собственный C-launcher Most: подключает aavideo.so перед штатным /ifs2/Most. |
| `/extbin/apps/bin/ClusterServices` | ELF | Собственный C-launcher ClusterServices: запускает OEM-копию с libaa-companion-cs.so. |
| `/extbin/apps/bin/AndroidAuto` | ELF | Собственный C-launcher AndroidAuto: проверяет зависимости и запускает OEM-копию с AA-probe. |
| `/extbin/apps/bin/.aa-live-permanent-r1/enabled` | Данные | Разрешение запуска постоянного режима, потребляемое launcher-компонентами; изменяемое состояние. |
| `/ffs/etc/rc` | Shell | Ранний загрузочный hook с вызовом NavSD-помощника. Это изменяемый файл рабочего цикла, а не новый постоянный bootloader. |

## Общие файлы на SD

Эти файлы не являются дополнительными компонентами видеотракта на ГУ.

| Путь на SD | Назначение |
|---|---|
| `delphi.sh` | Вход SD-запуска; передаёт управление общему установщику |
| `config.ini` | Действие, выбор профиля и режим диагностики; это данные, не shell-команды |
| `release.json` | Версия пакета и метаданные выпуска |
| `MANIFEST.json` | Список поставляемых файлов и их SHA256 |
| `SHA256SUMS` | Текстовый список контрольных сумм |
| `installer/entry.sh` | Организация выбора профиля, установки/обновления/удаления и автодиагностики |
| `installer/identity-reader` | C-программа чтения фактов ГУ; не содержит список разрешённых variant |
| `installer/package-io` | C-помощник выбора профиля, файловых операций SD и публикации результатов/бэкапов |
| `installer/installer-engine` | C-движок транзакций, бэкапа, обновления, rollback и полного удаления |
| `installer/diag-collector` | C-сборщик ограниченной диагностики; отказ одного источника не отменяет остальные |
| `installer/diagnostics-default.json` | Общий набор источников для диагностического fallback без подтверждённого профиля |
| `installer/unpack_diagnostics.py` | Python-инструмент распаковки диагностического bundle на компьютере; на ГУ не требуется Python |
| `profiles/<ID>/profile.json` | Условия допуска, payload, пути и метаданные установки |
| `profiles/<ID>/diagnostics.json` | Источники диагностики и критерии локальной готовности данного профиля |
| `docs/RUNBOOK_RU.md`, `docs/RUNBOOK_EN.md` | Инструкция установки/обновления/удаления на двух языках |
| `docs/PROFILE_SCHEMA_RU.md`, `docs/PROFILE_SCHEMA_EN.md` | Схема декларативной идентификации профиля |

## Что появляется во время работы

`managed_paths` в JSON перечисляет runtime-файлы: журналы подготовки NavSD, файлы состояния и rearm temporary/owner. Они не поставляются отдельным payload и не являются набором независимых журналов установщика. `directories` объявляет необходимые каталоги, а `deactivate_paths` задаёт файлы первой фазы удаления. `runtime_guard_path` отдельно задаёт `/extbin/apps/bin/.aa-live-permanent-r1/disabled`: запрет нового запуска на время двухфазного удаления. Он не включён в `managed_paths` и удаляется при завершающей очистке. Подробности и судьба предсуществующих файлов описаны в [схеме профиля](PROJECT-profile-schema.md).

Видеокольца и оперативные статусы используют `/dev/shmem`; после ребута они не сохраняются. Дополнительные результаты диагностики и копии бэкапов располагаются на SD. Основной журнал и бэкап установщика на ГУ относятся к механизму установки, а не к передаче кадров.

## Откуда берутся файлы пакета

`build.json` каждого профиля выбирает адаптер ГУ и карту компонентов. Карта указывает, какие файлы собираются из исходников, какие берутся из штатной прошивки, а какие предусмотрены в `runtime/` адаптера. [Карта компонентов](../../src/components.json) · [Руководство сборки](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

| Файлы пакета | Исходники и входы сборки |
|---|---|
| `mst2-delphi-mod.jar` | Java-исходники и генераторы в `src/navigation/`. Сборка использует внешний Java API штатного HMI и преобразует отдельные штатные классы. |
| `probe.so`, `aavideo.so`, `libaa-companion-cs.so`, `aidnav-clock.so` | `src/android-auto/`, `src/most/`, `src/media/` и `src/navigation/` соответственно. |
| `aa-live-codec`, `gfxclient` и нативные помощники | `src/video/`, `src/most/` и адаптер в `src/platform/delphi/`. Для декодера используется FFmpeg. |
| Лаунчеры `AndroidAuto`, `Most`, `ClusterServices` | C-исходники в `src/launchers/`. Сборщик формирует конфигурацию из входов выбранного профиля. |
| Четыре помощника установщика | C-исходники в `installer/`. |
| `test.ts`, `test.meta`, `ts-tables.bin` | Сборщик генерирует тестовый клип из заставки проекта и извлекает таблицы MPEG-TS. |
| `AndroidAuto.aa0879.orig`, `ClusterServices.original`, `libautoreceiver.so.1` | Сборщик копирует штатные файлы `AndroidAuto`, `ClusterServices` и `libautoreceiver.so.1` из локального каталога `oem_dirs` для выбранной версии ПО. |

Штатные файлы извлекаются из прошивки нужной версии. Точные места и проверки входов перечислены в чек-листе. Условия распространения сторонних материалов описаны отдельно. [Чек-лист входов](PROJECT-build-inputs.md) · [Сведения о сторонних материалах](../../THIRD_PARTY_NOTICES.md)

[Загрузка](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md) · [Видео, подсказки, медиа](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
