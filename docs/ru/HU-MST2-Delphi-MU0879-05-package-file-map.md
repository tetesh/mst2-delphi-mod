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
| `release.json` | Версия пакета для установки и обновления |
| `MANIFEST.json` | Идентификаторы включённых профилей, пути файлов и их SHA-256 |
| `SHA256SUMS` | Контрольные суммы файлов внутри пакета. SHA-256 всего ZIP публикуется отдельно на странице релиза. |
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

Фоновый журнал создаёт `/persistence/mst2-delphi-mod/recovery-0.txt` и `recovery-1.txt` по мере необходимости. В них хранятся короткие сводки ошибок для последующего чтения. Файлы не входят в пакет. [Журнал восстановления](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md#persistent-recovery-record)

## Откуда берутся файлы пакета

`profiles/<ID>/build.json` выбирает адаптер ГУ и карту компонентов. Для MU0879 используется `src/platform/delphi/mu0879-std2plus/`, для MU0883 — `src/platform/delphi/mu0883-std2plus/`, в том числе в профиле NAR → EU. Таблицы ниже охватывают все поставляемые файлы ГУ и SD. [Карта компонентов](../../src/components.json) · [Сборщик профиля](../../tools/build.py) · [Упаковщик SD](../../tools/package_sd.py) · [Руководство сборки](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

### Устанавливаемые файлы ГУ

В первом столбце указаны пути назначения на ГУ. В ZIP они находятся под `profiles/<ID>/payload/`, без начального `/`. Исходные текстовые файлы адаптера находятся под его `runtime/` по тем же относительным путям.

| Файлы пакета | Исходники и входы сборки |
|---|---|
| `/extbin/apps/hmi/HMI/jar/mst2-delphi-mod.jar` | Java-исходники и генераторы в `src/navigation/`, сборка — `tools/build_java.py`. Используются внешний Java API штатного HMI и отдельные преобразованные штатные классы. Привязка профиля включает необязательный компас только для NAR → EU MU0883/17264. |
| `/extbin/apps/bin/.aa-second-probe-live-r1/probe.so` | Исходники AA-probe в `src/android-auto/`; сборка — `tools/build_aa_media.py` и `tools/aa_media_probe.py` с входами выбранной версии ПО. |
| `/extbin/apps/lib/aavideo.so` | Исходники отправителя в `src/most/sender/` и общие модули MOST; сборка — `tools/build_video.py`. |
| `/extbin/apps/bin/.aa-companion-media-r1/libaa-companion-cs.so` | C-исходники в `src/media/`; сборка — `tools/build_aa_media.py` с настройками выбранной версии ПО. |
| `/extbin/apps/hmi/HMI/jar/aidnav-clock.so` | `src/navigation/clock/nav_clock_jni.c` и заголовки совместимости; сборка — `tools/build_helpers.py`. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-live-codec` | Исходники в `src/video/codec/`, `src/video/hardware/` и `src/video/transport/` с общими модулями. Декодер использует FFmpeg из закреплённых внешних исходников. Сборка — `tools/build_video.py`. |
| `/extbin/apps/bin/gfxclient`<br>`/extbin/apps/bin/.aa-live-permanent-r1/gfxclient` | Исходники в `src/most/client/` с модулями отправителя и общими модулями MOST. `tools/build_video.py` создаёт один результат, который устанавливается по двум путям. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa-hwve-worker` | C-исходники аппаратного видеопомощника в `src/video/hardware/`; сборка — `tools/build_video.py`. |
| `/extbin/aavideo/ready-observer` | C-исходники в `src/most/observer/`; сборка — `tools/build_video.py`. |
| `/extbin/apps/bin/.aa-live-permanent-r1/aa0879-util`<br>`/extbin/apps/hmi/HMI/jar/aidnav-util` | `src/common/util/qnx_aa_util.c` и `entry.S`; сборка — `tools/build_helpers.py`. Один бинарник поставляется под двумя именами. |
| `/ffs/sbin/navsd-cold-early` | C-исходники и ассемблер в `src/platform/delphi/common/early/`, `early/` и `overlay/` выбранного адаптера. Сборка — `tools/build_helpers.py` и `tools/build_overlay.py`. Профиль NAR → EU MU0883/17264 использует вместо этой сборки закреплённый внешний помощник с компасом; оба EU-профиля сохраняют сборку из исходников. [Входы профиля](../../profiles/delphi-mst2-eu-vw-p0883d-std2plus-nar2eu-variant-17264/README.build.md). |
| `/extbin/apps/bin/AndroidAuto`<br>`/extbin/apps/bin/Most`<br>`/extbin/apps/bin/ClusterServices` | C-исходники в `src/launchers/`; сборка — `tools/build_aa_media.py`. Заголовки конфигурации и хеши зависимостей формируются из выбранных штатных входов и результатов сборки. |
| `/extbin/aavideo/test.ts`<br>`/extbin/aavideo/test.meta`<br>`/extbin/apps/bin/.aa-live-permanent-r1/ts-tables.bin` | `tools/build_video.py` создаёт клип из заставки в `src/video/slate/` для выбранного видеопрофиля, вычисляет метаданные и извлекает таблицы MPEG-TS. |
| `/extbin/apps/bin/AndroidAuto.aa0879.orig`<br>`/extbin/apps/bin/.aa-companion-media-r1/ClusterServices.original`<br>`/extbin/apps/lib/libautoreceiver.so.1` | Копии штатных `AndroidAuto`, `ClusterServices` и `libautoreceiver.so.1` из локального `oem_dirs` для выбранной версии ПО. Это входы из прошивки, а не результаты компиляции исходников проекта. |
| `/extbin/apps/hmi/HMI/runHMI.sh`<br>`/ffs/etc/rc`<br>`/ffs/etc/procman_core.cfg` | Подготовленные текстовые файлы из `runtime/` выбранного адаптера, по тем же относительным путям. Штатная сборка копирует их с проверкой ожидаемых хешей, размеров и CRC там, где они заданы профилем. |
| `/extbin/apps/bin/.aa-live-permanent-r1/rc.early`<br>`/extbin/apps/bin/.aa-live-permanent-r1/rc.parent`<br>`/ffs/sbin/navsd-cold-state/rc.parent` | Подготовленные текстовые копии из соответствующих путей `runtime/` выбранного адаптера. Обе копии `rc.parent` поставляются явно. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.sh` | Готовый shell-скрипт из соответствующего пути `runtime/` выбранного адаптера; копируется сборщиком. |
| `/extbin/apps/bin/.aa-live-permanent-r1/runtime.pins.sh` | Шаблон из `runtime/` выбранного адаптера. `tools/build.py` обновляет записи для пересобранных компонентов выбранного видеопрофиля. |
| `/extbin/apps/bin/.aa-live-permanent-r1/owner.txt`<br>`/extbin/apps/bin/.aa-live-permanent-r1/enabled`<br>`/extbin/apps/bin/.aa-live-permanent-r1/protocol.mode` | Исходные служебные данные из соответствующих путей `runtime/` выбранного адаптера; копируются в пакет. Это не сгенерированные журналы. |
| `/ffs/etc/navsd-cold-parent.ready`<br>`/ffs/sbin/navsd-cold-state/.owner` | Подготовленные файлы состояния и идентичности из соответствующих путей `runtime/` выбранного адаптера; входят в исходный payload. |

### Общие файлы SD и описания профилей

Пути в этой таблице отсчитываются от корня `mst2-delphi-mod-<версия>/` внутри ZIP. Все перечисленные здесь файлы создаются или копируются `tools/package_sd.py`; четыре нативных помощника предварительно компилируются.

| Файлы пакета | Исходники и входы сборки |
|---|---|
| `delphi.sh`<br>`installer/entry.sh` | Копии `installer/delphi.sh` и `installer/entry.sh` из репозитория. |
| `installer/installer-engine` | C-исходники `installer/install_engine.c` и `installer/sha256.c`; сборка — `tools/build_installer.py`. |
| `installer/identity-reader` | `installer/identity_reader.c`, заголовки установщика и zlib из QNX SDK; сборка — `tools/build_installer.py`. |
| `installer/package-io` | `installer/package_io.c` и `installer/sha256.c`; сборка — `tools/build_installer.py`. |
| `installer/diag-collector` | `installer/diagnostics.c` и `installer/sha256.c`; сборка — `tools/build_installer.py`. |
| `installer/diagnostics-default.json` | Копия `installer/diagnostics-default.json` из репозитория. |
| `installer/unpack_diagnostics.py` | Копия `tools/unpack_diagnostics.py` из репозитория, переименованная только по пути назначения. |
| `config.ini` | `tools/package_sd.py` использует `installer/config.ini`. В полном пакете явно задано `video_profile=aid-10`; пакет только с альтернативой выбирает включённый базовый профиль. Комментарии описывают размер AID в дюймах и экспериментальный статус `aid-12`. Пользовательский пакет с разными defaults для разных ГУ сохраняет выбор `auto` по профилю ГУ. |
| `release.json` | `tools/package_sd.py` записывает версию, переданную параметром `--version`. |
| `MANIFEST.json`<br>`SHA256SUMS` | `tools/package_sd.py` формирует опись из фактических файлов и выбранных профилей. `SHA256SUMS` включает хеш `MANIFEST.json`, но не самого себя. |
| `profiles/<ID>/profile.json` | Основа — `profiles/<ID>/profile.json` из репозитория. Сборщик подставляет хеши пересобранных компонентов. Упаковщик добавляет выбранное видео и хеши альтернативных файлов. |
| `profiles/<ID>/diagnostics.json` | Копия `profiles/<ID>/diagnostics.json`, если такой исходный файл задан. Иначе `tools/package_sd.py` создаёт его из `installer/diagnostics-default.json`, добавляя идентификатор профиля. |
| `docs/RUNBOOK_RU.md`<br>`docs/RUNBOOK_EN.md` | `tools/package_sd.py` берёт `docs/ru/PROJECT-user-guide.md` и `docs/en/PROJECT-user-guide.md`. Ссылки на вложенные документы сохраняются локальными, остальные переносятся на тег выпуска. |
| `docs/PROFILE_SCHEMA_RU.md`<br>`docs/PROFILE_SCHEMA_EN.md` | Аналогично формируются из `docs/ru/PROJECT-profile-schema.md` и `docs/en/PROJECT-profile-schema.md` с переносом ссылок. |

### Дополнительные файлы AID 12

Для каждого профиля ГУ полный пакет содержит шесть альтернативных файлов под `profiles/<ID>/payload/video/aid-12/`. В пакете с CarPlay седьмым файлом добавляется `extbin/apps/lib/libcp111-hooks.so` для 800×480. Лаунчер CarPlay общий для обоих видеопрофилей. Пути в таблице отсчитываются от этого каталога. Это результаты отдельной сборки с настройками `video-profiles/aid-12.json`. Остальные файлы общие с основным видеопрофилем. `profile.json` содержит хеши замен, по которым установщик выбирает нужные байты.

| Файлы пакета | Исходники и входы сборки |
|---|---|
| `extbin/aavideo/test.ts` | Отдельный клип из той же заставки, созданный `tools/build_video.py` для геометрии `aid-12`. |
| `extbin/apps/bin/.aa-live-permanent-r1/aa-live-codec` | Те же исходники кодека и FFmpeg, собранные с настройками `video-profiles/aid-12.json`. |
| `extbin/apps/bin/.aa-live-permanent-r1/runtime.pins.sh` | Тот же шаблон адаптера с контрольными суммами компонентов сборки `aid-12`. |
| `extbin/apps/bin/.aa-second-probe-live-r1/probe.so` | Те же исходники AA-probe, пересобранные с параметрами `aid-12`. |
| `extbin/apps/bin/AndroidAuto`<br>`extbin/apps/bin/Most` | Те же C-исходники лаунчеров, пересобранные с хешами зависимостей `aid-12`. |

Штатные файлы извлекаются из прошивки нужной версии. Точные места и проверки входов перечислены в чек-листе. Условия распространения сторонних материалов описаны отдельно. [Чек-лист входов](PROJECT-build-inputs.md) · [Сведения о сторонних материалах](../../THIRD_PARTY_NOTICES.md)

[Загрузка](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md) · [Видео, подсказки, медиа](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
