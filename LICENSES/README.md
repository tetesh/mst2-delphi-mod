# License texts and scope

[Русский](README.ru.md)

These texts do not apply indiscriminately to every file. [LICENSE.md](../LICENSE.md), the scope inventory and existing upstream notices determine the applicable grants. No project license grants rights that belong exclusively to third parties.

| Text | Source | Application |
|---|---|---|
| [PolyForm Noncommercial 1.0.0](PolyForm-Noncommercial-1.0.0.md) | [Official PolyForm license text](https://github.com/polyformproject/polyform-licenses/blob/1.0.0/PolyForm-Noncommercial-1.0.0.md) | Specified project-owned NC contributions, with the separate personal-equipment permission |
| [GNU GPL version 2](GPL-2.0-or-later.txt) | `COPYING.GPLv2` in the pinned FFmpeg 6.1.5 source archive | The project codec-source grant specifies version 2 or later; the text here is the unmodified version-2 license |
| [GNU LGPL version 2.1](LGPL-2.1-or-later.txt) | `COPYING.LGPLv2.1` in the pinned FFmpeg 6.1.5 source archive | Upstream FFmpeg files where their existing notices specify this license; not an NC restriction |
| [GNU GPL version 3](../src/video/ffmpeg/neon/COPYING.GPLv3) | AMDFX60 donor license | Applies to the donor NEON patches used by the 0.0.4 FFmpeg build |

The PolyForm text was obtained from the official tagged license source. The GNU texts were copied byte-for-byte from the verified upstream FFmpeg archive. Upstream files retain their applicable notices and licenses. Including a license text does not claim that its requirements for a particular assembled binary have already been fulfilled.

FFmpeg's dependency build configuration and output composition are documented in the [video internals](../docs/en/HU-MST2-Delphi-MU0879-06-mcp-and-video-internals.md). The current custom codec registry excludes libx264; a configure flag is not an inventory of linked objects.
