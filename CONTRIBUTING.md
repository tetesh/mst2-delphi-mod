# Contributing / Участие в проекте

Contributions can add a verified HU profile, adapt a software interface, improve a shared component or extend the documentation. Start with the guide for your language:

Вкладом может быть проверенный профиль ГУ, адаптация программного интерфейса, улучшение общего компонента или дополнение документации. Начните с руководства на своём языке:

- [Developer workflow / Маршрут разработчика](docs/en/PROJECT-developer-workflow.md) · [Русский](docs/ru/PROJECT-developer-workflow.md)
- [English contribution guide](docs/en/PROJECT-contributing.md)
- [Руководство участника на русском](docs/ru/PROJECT-contributing.md)
- [Profile porting / Перенос профиля](docs/en/HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md) · [Русский](docs/ru/HU-MST2-Delphi-MU0879-11-porting-a-new-profile.md)
- [Source builds / Сборка](docs/en/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md) · [Русский](docs/ru/HU-MST2-Delphi-MU0879-10-source-build-and-reproducibility.md)

Include an explanation, relevant tests and English documentation for a proposed profile or feature. Follow the [compatibility evidence guide](docs/en/PROJECT-contributing.md#compatibility-evidence) for matrix rows, release results and test reports. Separate host and bench results from vehicle tests. For changes to shared code, check existing profiles for regressions. Maintainers can add Russian translations.

Для нового профиля или функции приложите объяснение, подходящие тесты и документацию на английском. Правила добавления строк матрицы, результатов релизов и карточек испытаний описаны в [руководстве участника](docs/ru/PROJECT-contributing.md#compatibility-evidence). Разделяйте проверки на хосте и стенде и испытания в машине. При изменении общего кода проверьте существующие профили на регрессии. Русский перевод могут подготовить мейнтейнеры.

CI checks the tracked file inventory, local documentation links, profile startup files and host tests. After staging your changes and updating `SOURCE_MANIFEST.json`, run `python3 -B tools/check_source_tree.py` from a Git checkout. See the [CI workflow](.github/workflows/ci.yml) for the other commands.

For source builds, place the verified external inputs in the ignored `inputs/` directory and run `python3 -B tools/build_release.py --check-inputs --experimental-carplay111`. Record the selected HU and video IDs when reporting a result. [Build inputs](docs/en/PROJECT-build-inputs.md)

CI проверяет список файлов и хеши, локальные ссылки, файлы запуска профилей и тесты на компьютере. Добавьте изменения в индекс Git, обновите `SOURCE_MANIFEST.json` и запустите `python3 -B tools/check_source_tree.py` из Git-копии проекта. Остальные команды приведены в [настройке CI](.github/workflows/ci.yml).

Для сборки из исходников положите проверенные входы в исключённый из Git каталог `inputs/` и выполните `python3 -B tools/build_release.py --check-inputs --experimental-carplay111`. В результатах укажите выбранные ID ГУ и видео. [Входы сборки](docs/ru/PROJECT-build-inputs.md)

Do not submit keys, VIN/FEC data, personal backups, proprietary firmware/SDK archives, credentials or unsanitized logs. Use the applicable grant in [LICENSE.md](LICENSE.md), preserve upstream notices and identify any different origin. Contributors retain their rights; a contribution does not authorize maintainers to grant commercial permission on their behalf. Release distribution clearance for excluded/OEM inputs remains separate.

Не присылайте ключи, VIN/FEC, личные бэкапы, архивы закрытых прошивок/SDK, учётные данные или необезличенные журналы. Используйте применимую лицензию из [LICENSE.md](LICENSE.md), сохраняйте чужие уведомления и указывайте другое происхождение. Участники сохраняют свои права; вклад не даёт мейнтейнерам полномочий выдавать коммерческие разрешения от их имени. Право распространять исключённые/OEM-входы полного релиза проверяется отдельно.

By intentionally submitting a contribution for inclusion, you offer the rights you hold under the destination component's documented terms. For a dual-licensed file this means **both alternative grants**, not an NC-only change to a GPL-build dependency. For NC-covered contributions, include the personal-equipment transfer permission in [COMMERCIAL-POLICY.md](COMMERCIAL-POLICY.md) for your contribution. If you cannot grant those terms, clearly identify the exception before submission; it needs separate review and must not silently replace the existing grants. Preserve any pre-existing upstream terms.

Намеренно предлагая вклад для включения в проект, вы предоставляете принадлежащие вам права на документированных условиях целевого компонента. Для файла с двойной лицензией это **обе альтернативные лицензии**, а не только NC для зависимости GPL-сборки. Для NC-покрываемого вклада предоставьте разрешение передачи своего оборудования из [COMMERCIAL-POLICY.md](COMMERCIAL-POLICY.md) в отношении своего вклада. Если вы не можете предоставить эти условия, явно укажите исключение до отправки: оно требует отдельного рассмотрения и не должно молча заменять действующие права. Сохраняйте предсуществующие условия стороннего кода.
