# Contributing / Участие в проекте

Contributions can add a verified HU profile, adapt a software interface, improve a shared component or extend the documentation. Start with the guide for your language:

Вкладом может быть проверенный профиль ГУ, адаптация программного интерфейса, улучшение общего компонента или дополнение документации. Начните с руководства на своём языке:

- [English contribution guide](docs/en/PROJECT-contributing.md)
- [Руководство участника на русском](docs/ru/PROJECT-contributing.md)
- [Profile porting / Перенос профиля](docs/en/HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) · [Русский](docs/ru/HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)
- [Source builds / Сборка](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Русский](docs/ru/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

Every proposed profile or feature needs an explanation, suitable tests, English documentation and matching compatibility records. Russian translation is optional; maintainers can provide it. Separate host/stand results from vehicle observations. Changes to shared code require checking existing profiles; a working new device alone does not establish that the existing device still works.

Каждый новый профиль или функция должны сопровождаться объяснением, подходящими тестами, документацией на английском и соответствующими записями совместимости. Перевод на русский необязателен: его могут подготовить мейнтейнеры. Разделяйте результаты хоста/стенда и наблюдения в машине. Изменения общего кода требуют проверки существующих профилей: работа нового устройства сама по себе не подтверждает сохранность старого.

CI checks the tracked file inventory, local documentation links, profile startup files and host tests. After staging your changes and updating `SOURCE_MANIFEST.json`, run `python3 -B tools/check_source_tree.py` from a Git checkout. See the [CI workflow](.github/workflows/ci.yml) for the other commands.

CI проверяет список файлов и хеши, локальные ссылки, файлы запуска профилей и тесты на компьютере. Добавьте изменения в индекс Git, обновите `SOURCE_MANIFEST.json` и запустите `python3 -B tools/check_source_tree.py` из Git-копии проекта. Остальные команды приведены в [настройке CI](.github/workflows/ci.yml).

Do not submit keys, VIN/FEC data, personal backups, proprietary firmware/SDK archives, credentials or unsanitized logs. Use the applicable grant in [LICENSE.md](LICENSE.md), preserve upstream notices and identify any different origin. Contributors retain their rights; a contribution does not authorize maintainers to grant commercial permission on their behalf. Release distribution clearance for excluded/OEM inputs remains separate.

Не присылайте ключи, VIN/FEC, личные бэкапы, архивы закрытых прошивок/SDK, учётные данные или необезличенные журналы. Используйте применимую лицензию из [LICENSE.md](LICENSE.md), сохраняйте чужие уведомления и указывайте другое происхождение. Участники сохраняют свои права; вклад не даёт мейнтейнерам полномочий выдавать коммерческие разрешения от их имени. Право распространять исключённые/OEM-входы полного релиза проверяется отдельно.

By intentionally submitting a contribution for inclusion, you offer the rights you hold under the destination component's documented terms. For a dual-licensed file this means **both alternative grants**, not an NC-only change to a GPL-build dependency. For NC-covered contributions, include the personal-equipment transfer permission in [COMMERCIAL-POLICY.md](COMMERCIAL-POLICY.md) for your contribution. If you cannot grant those terms, clearly identify the exception before submission; it needs separate review and must not silently replace the existing grants. Preserve any pre-existing upstream terms.

Намеренно предлагая вклад для включения в проект, вы предоставляете принадлежащие вам права на документированных условиях целевого компонента. Для файла с двойной лицензией это **обе альтернативные лицензии**, а не только NC для зависимости GPL-сборки. Для NC-покрываемого вклада предоставьте разрешение передачи своего оборудования из [COMMERCIAL-POLICY.md](COMMERCIAL-POLICY.md) в отношении своего вклада. Если вы не можете предоставить эти условия, явно укажите исключение до отправки: оно требует отдельного рассмотрения и не должно молча заменять действующие права. Сохраняйте предсуществующие условия стороннего кода.
