#!/bin/sh
set -eu

if [ "$#" -lt 4 ] || [ "$#" -gt 5 ]; then
    echo "Usage: $0 JAVA_INPUT_DIRECTORY TARGET_SKIN_IMAGES_RES TARGET_COMMON_CLASSES_JAR J9_NIO_JAR [SKIN_ID]" >&2
    exit 2
fi
inputs=$1
images=$2
literals=$3
nio=$4
skin_id=${5:-1}
test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
source_dir=$test_dir/../../../src/mod-menu
build=$(mktemp -d "${TMPDIR:-/tmp}/menu0879-ui.XXXXXX")
trap 'rm -rf "$build"' EXIT HUP INT TERM
java="$inputs/jdk8/bin"
api="$inputs/mibhmi-0879.jar:$inputs/jdsi.jar:$inputs/dsiifc.jar"

python3 -B "$source_dir/catalog/generate.py" --check
"$java/javac" -source 1.3 -target 1.3 -Xlint:-options -g:none \
    -bootclasspath "$inputs/classes.zip" -classpath "$api" -d "$build" \
    "$source_dir"/java/de/vw/mib/modmenu/*.java
"$java/javac" -source 1.3 -target 1.3 -Xlint:-options -encoding UTF-8 \
    -bootclasspath "$inputs/classes.zip:$nio" -classpath "$build:$api" -d "$build" \
    "$test_dir/MenuUiTest.java"
"$java/java" -Djava.awt.headless=true -Dmenu.test.skin="$skin_id" -cp "$build:$api:$literals" \
    de.vw.mib.modmenu.MenuUiTest "$images" "$source_dir/resources"
