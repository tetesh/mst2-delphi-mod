# MU0883 Java binding

[Русский](README.ru.md)

The EU 17263 and NAR-to-EU 17264 profiles use the
[shared Java source and build](../../../../navigation/README.md). Their
`mst2-delphi-mod.jar` is byte-identical to the MU0879 artifact. MU0879 OEM compile
inputs supply the types and original classes for the release's generated
overlay. The MU0883 head unit supplies its own factory runtime MIBHMI and DSI.

A substituted QNX/J9 component check loaded the MU0883 `MIBHMI.jxe` with
POSIX checksum `1354185515 41728905` and the exact shared release JAR. The check
covered default data handling, stock and projected media paths, CoverArt
ownership and handoff to the OEM PNG decoder. It retained startup, DSI and
service/coding fixtures from the existing stand. Full MU0883 startup, a complete
NavSD/MOST session and physical AID behavior remain unverified by that check.
