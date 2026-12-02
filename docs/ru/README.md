# AID и головное устройство Delphi MST2

Применимость: AID `5NA920790D`, `SW1701 / HW508`; ГУ Delphi MST2 STD2Plus, `MST2_EU_VW_P0879D / MU0879`. Внутреннюю логику также исследовали на отдельном доноре `5E0920790A / SW1703`; такие результаты отмечены отдельно.

## Пользователю и участнику

- [Установка, обновление, удаление и диагностика](PROJECT-user-guide.md)
- [Участие, новые профили, функции и приёмка изменений](PROJECT-contributing.md)
- [Возможности, фотографии и известные баги](../../README.ru.md)

## Приборная панель

1. [Идентификация и границы доказательства](AID-5NA920790D-01-identification-and-evidence.md)
2. [Блок 17: включение компаса через CarScanner](AID-5NA920790D-02-coding-carscanner.md)
3. [BAP, MOST и условия запуска карты](AID-5NA920790D-03-protocol-and-map-startup.md)
4. [Видеопоток, разрешения, отступы AA и частота кадров](AID-5NA920790D-04-video-and-aa-layout.md)
5. [Как различать причины отсутствия изображения](AID-5NA920790D-05-troubleshooting.md)

## Головное устройство

1. [MU0879: CRC32 и проверка целостности SystemManager](HU-MST2-Delphi-MU0879-01-crc32-and-integrity.md)
2. [Идентификация, заводской variant и регион ПО](HU-MST2-Delphi-MU0879-02-identity-and-variants.md)
3. [Загрузка QNX, VIP, NavSD и RAM-подготовка](HU-MST2-Delphi-MU0879-03-startup-and-navsd.md)
4. [Видео AA, навигационные подсказки и медиа](HU-MST2-Delphi-MU0879-04-aa-video-guidance-and-media.md)
5. [Все файлы проверенного профиля и состав исходников](HU-MST2-Delphi-MU0879-05-package-file-map.md)

## Для разработчика

1. [MCP: аппаратный кодер, буферы и весь видеотракт](HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md)
2. [MOST: вызовы, состояния, пауза и восстановление](HU-MST2-Delphi-MU0879-07-most-session-state-machine.md)
3. [AA: hooks, очереди, ACK, метаданные и обложки](HU-MST2-Delphi-MU0879-08-aa-and-media-internals.md)
4. [Java NavSD: готовность, выбор карты и подсказки](HU-MST2-Delphi-MU0879-09-navsd-and-guidance-internals.md)
5. [Входы сборки, локальная подготовка и проверки](PROJECT-build-inputs.md)
6. [Сборка исходников и побайтовая воспроизводимость](HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)
7. [Практическое руководство переноса профиля](HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)
8. [Внутреннее устройство установщика и раннего помощника](HU-MST2-Delphi-MU0879-12-deployment-and-early-helper-internals.md)

## Профили и проверенная совместимость

- [Схема профиля ГУ и универсальная идентификация](PROJECT-profile-schema.md)
- [Карточки результатов проверок](PROJECT-validation-summary.md)

- [Матрица совместимости ГУ/AID и профилей](PROJECT-compatibility-matrix.md). Конфигурации, результаты и правила добавления поддержки через MR.

В статьях описаны устройство и проверенные механизмы. Это не журнал сборок и не обещание совместимости с произвольной приборкой. Включение пункта меню, получение управляющего ответа и фактическое изображение — разные результаты проверки.

[English](../en/README.md)
