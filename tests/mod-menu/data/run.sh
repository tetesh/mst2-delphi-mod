#!/bin/sh
set -eu

if [ "$#" -ne 3 ]; then
    echo "usage: $0 JDK8_DIR FOUNDATION_CLASSES_ZIP OEM_HMI0879_JAR" >&2
    exit 2
fi
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
tests=$root/tests/mod-menu/data
output=$(mktemp -d)
trap 'rm -rf "$output"' EXIT
cd "$root"

"${CC:-cc}" -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -I src/common \
    "$tests/normalize.c" -o "$output/normalize"
"$output/normalize" > "$output/settings"
"$output/normalize" coding > "$output/settings-with-coding"
mkdir "$output/classes"
"$1/bin/javac" -Xlint:-options -source 1.3 -target 1.3 -bootclasspath "$2" \
    -classpath "$3" -sourcepath '' -d "$output/classes" \
    src/mod-menu/java/de/vw/mib/modmenu/MenuInformation.java \
    src/mod-menu/java/de/vw/mib/modmenu/MenuDiagnostics.java \
    src/mod-menu/java/de/vw/mib/modmenu/MenuSettings.java \
    src/mod-menu/java/de/vw/mib/modmenu/MenuReboot.java \
    src/mod-menu/java/de/vw/mib/modmenu/MenuBootReboot.java \
    src/mod-menu/java/de/vw/mib/modmenu/MenuService.java \
    src/mod-menu/java/de/vw/mib/modmenu/MenuProcessProbe.java
"$1/bin/javac" -classpath "$output/classes:$3" -sourcepath '' -d "$output/classes" \
    "$tests/MenuInformationTest.java"
"$1/bin/javac" -Xlint:-options -source 1.3 -target 1.3 -bootclasspath "$2" \
    -classpath "$output/classes:$3" -sourcepath '' -d "$output/classes" \
    "$tests/MenuBootRebootTest.java" \
    "$tests/MenuServiceTest.java" \
    "$tests/MenuProcessProbeTest.java"
"$1/bin/java" -classpath "$output/classes:$3" de.vw.mib.modmenu.MenuInformationTest "$output"
"$1/bin/java" -classpath "$output/classes:$3" de.vw.mib.modmenu.MenuBootRebootTest "$output"
"$1/bin/java" -classpath "$output/classes:$3" de.vw.mib.modmenu.MenuServiceTest
"$1/bin/java" -classpath "$output/classes:$3" de.vw.mib.modmenu.MenuProcessProbeTest
