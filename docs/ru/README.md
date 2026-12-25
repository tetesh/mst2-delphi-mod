# Документация Delphi MST2 STD2Plus и AID


## Установка и совместимость

- [Матрица совместимости по ГУ, AID и версии мода](PROJECT-compatibility-matrix.md)
- [CarPlay на Delphi MST2](PROJECT-carplay.md)
- [Установка, обновление, удаление и диагностика](PROJECT-user-guide.md)
- [Выпуск 1.0.5: изменения и проверки](PROJECT-release-1.0.5.md)
- [Выпуск 1.0.3: изменения и проверки](PROJECT-release-1.0.3.md)
- [Выпуск 1.0.2](PROJECT-release-1.0.2.md)
- [Заметки о выпуске 0.0.7](PROJECT-release-0.0.7.md)
- [Изменения в 0.0.6](PROJECT-release-0.0.6.md)
- [Изменения в 0.0.4](PROJECT-release-0.0.4.md)
- [Отчёты о проверках](PROJECT-validation-summary.md)
- [Возможности, фотографии и известные проблемы](../../README.ru.md)

## nextGet toolbox

- [Указатель документов SD-пакета](PROJECT-sd-package.md)
- [Меню mst2-delphi-mod на ГУ](PROJECT-mod-menu.md)
- [Настройки проекции в меню](PROJECT-projection-settings.md)
- [Разработка модулей, адаптеров, действий и просмотр в QEMU](PROJECT-mod-menu-development.md)
- [Внутренние форматы конфигурации и протоколов](PROJECT-projection-settings-internals.md)


## Общая архитектура и разработка

- [Маршрут разработчика: сборка, новый профиль и адаптер](PROJECT-developer-workflow.md).
- [Как устроена интеграция CarPlay](PROJECT-carplay-internals.md).
- [Обзор STD2Plus, общие компоненты и адаптеры прошивок](HU-MST2-Delphi-STD2Plus-overview.md)
- [Подготовить и проверить локальные входы сборки](PROJECT-build-inputs.md)
- [Собрать из исходников и упаковать SD ZIP](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)
- [Перенести мод на другой профиль](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) и [посмотреть схему профиля](PROJECT-profile-schema.md)
- [Внести изменение и оформить результаты проверок](PROJECT-contributing.md)

## Справочник по ГУ с MU0879

Эталонное ГУ работает на `MST2_EU_VW_P0879D`, MU `0879`, с заводским вариантом `17263` (EU). В некоторых главах также описаны общие компоненты или приведено сравнение с адаптером MU0883.

1. [CRC32 и проверка целостности SystemManager](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md)
2. [Как определить своё ГУ: производитель, класс, ПО и заводской Variant](PROJECT-hu-identification.md)
3. [Загрузка QNX, VIP, NavSD и RAM-подготовка](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md)
4. [Видео Android Auto, навигационные подсказки и медиа](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
5. [Файлы эталонного профиля и их исходники](HU-MST2-Delphi-MU0879-05-package-file-map.md)
6. [MCP, аппаратный кодер, буферы и видеотракт](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)
7. [MOST, вызовы, состояния, пауза и восстановление](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)
8. [Android Auto, перехват событий, очереди, подтверждения кадров и обложки](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md)
9. [Java NavSD, готовность, выбор карты и подсказки](HU-MST2-Delphi-MU0879-09-navsd-and-guidance-internals.md)
10. [Устройство общего установщика и ранний помощник MU0879](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md)

## Справочник по приборной панели 5NA920790D

Эталонная AID — `5NA920790D` (SW `1701`, HW `508`). Наблюдения на отдельной исследовательской приборке `5E0920790A` (SW `1703`) отмечены в статьях.

1. [Идентификация и границы доказательства](AID-5NA920790D-01-identification-and-evidence.md)
2. [Включить компас в блоке 17 через CarScanner](AID-5NA920790D-02-coding-carscanner.md)
3. [BAP, MOST и условия запуска карты](AID-5NA920790D-03-protocol-and-map-startup.md)
4. [Видеопоток, разрешения, отступы Android Auto и частота кадров](AID-5NA920790D-04-video-and-aa-layout.md)
5. [Как различать причины отсутствия изображения](AID-5NA920790D-05-troubleshooting.md)

## Сборка отдельных компонентов

- [Сборка Java-оверлея](../../src/navigation/README.ru.md)
- [Привязка Java для MU0883 и границы проверки](../../src/platform/delphi/mu0883-std2plus/java/README.ru.md)
- [Патчи FFmpeg/NEON, их происхождение и порядок применения](../../src/video/ffmpeg/neon/README.ru.md)

## Лицензии и происхождение материалов

- [Область действия лицензий](../../LICENSE.ru.md) и [тексты лицензий](../../LICENSES/README.ru.md)
- [Коммерческое использование и передача личного оборудования](../../COMMERCIAL-POLICY.ru.md)
- [Сторонние материалы](../../THIRD_PARTY_NOTICES.ru.md)

[English](../en/README.md)
