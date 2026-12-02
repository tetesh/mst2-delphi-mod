#!/bin/sh
# Installed late service. It only prepares the next boot and publishes this
# boot's arm signals after its independent early proof is available.
# Shared implementation rendered into both entry points.
LC_ALL=C
export LC_ALL
set -f
umask 077

init_paths() {
    if [ -z "$ROOT" ]; then
        PATH=/proc/boot:/bin:/usr/bin:/sbin:/usr/sbin:/extbin/apps/bin:/extbin/apps/usr/bin:/ffs/sbin
        export PATH
    fi
    INSTALL=$ROOT/extbin/apps/bin/.aa-live-permanent-r1
    SHM=$ROOT/dev/shmem
    PREFIX=$SHM/aa-permanent-native-
    LOCK=$SHM/aa-permanent-mutation.lock
    BOOT_RECEIPT=$SHM/aa-permanent-boot.identity
    LAUNCHING=$SHM/aa-permanent-launching
    EARLY_PROOF=$SHM/aa-permanent-early.proof
    RC=$ROOT/ffs/etc/rc
    READY=$ROOT/ffs/etc/navsd-cold-parent.ready
    EARLY_STATE=$ROOT/ffs/sbin/navsd-cold-state
    DISABLED=$INSTALL/disabled
    NONCE=1425a9ed85ac9366
    TOKEN=$SHM/aidnav-$NONCE-armed
    ARM_LINE="navsd $NONCE"
    OWNER=AA_LIVE_PERMANENT_R1
    PARENT_PIN='3867753589 2901'
    EARLY_PIN='3028543026 2901'
    EARLY_OWNER_PIN='1901492037 24'
    LOCK_HELD=no
}

host_root() {
    if [ '0' != 1 ]; then
        [ "${AA_PERMANENT_TEST:-}" = 1 ] && [ "${HW_TEST:-}" = 1 ] &&
        [ "${AIDNAV_TEST_ROOT:-}" = "$1" ] || return 1
    fi
    case "$1" in
        /*) ;;
        *) return 1 ;;
    esac
    case "$1/" in
        //|*//*|*/./*|*/../*) return 1 ;;
    esac
    [ -d "$1/dev/shmem" ] && [ ! -L "$1" ] || return 1
    ROOT=$1
}

select_utility() {
    U=$1
    [ -n "$ROOT" ] || return 0
    if [ -z "${AA_PERMANENT_TEST_UTIL:-}" ]; then
        [ '0' = 1 ]
        return $?
    fi
    case "$AA_PERMANENT_TEST_UTIL" in /*) ;; *) return 1 ;; esac
    regular "$AA_PERMANENT_TEST_UTIL" && [ -x "$AA_PERMANENT_TEST_UTIL" ] || return 1
    U=$AA_PERMANENT_TEST_UTIL
}

utility() {
    if [ -n "$ROOT" ] && [ "${AA_PERMANENT_HOST_HELPER:-1}" = 0 ]; then
        command "$@"
    else
        "$U" "$@"
    fi
}

absent() {
    [ ! -e "$1" ] && [ ! -L "$1" ]
}

regular() {
    [ -f "$1" ] && [ ! -L "$1" ]
}

directory() {
    [ -d "$1" ] && [ ! -L "$1" ]
}

pin_of() {
    regular "$1" || return 1
    file_pin=$(utility cksum "$1") || return 1
    set -- $file_pin
    [ "$#" -ge 2 ] || return 1
    echo "$1 $2"
}

pinned() {
    [ "$(pin_of "$1")" = "$2" ]
}

same_asset() {
    pinned "$1" "$3" && regular "$2" && utility cmp -s "$1" "$2"
}

file_size() {
    size_raw=$(utility wc -c <"$1") || return 1
    set -- $size_raw
    [ "$#" = 1 ] || return 1
    case "$1" in
        ''|*[!0-9]*) return 1 ;;
    esac
    SIZE=$1
}

bounded_line() {
    regular "$1" && file_size "$1" || return 1
    [ "$SIZE" -le "$2" ] && [ "$SIZE" -gt 1 ] || return 1
    {
        IFS= read -r LINE &&
        [ "$(( ${#LINE} + 1 ))" = "$SIZE" ] &&
        ! IFS= read -r trailing &&
        [ -z "$trailing" ]
    } <"$1"
}

line_is() {
    bounded_line "$1" 128 && [ "$LINE" = "$2" ]
}

exclusive_text() {
    absent "$1" && (set -C; echo "$2" >"$1") 2>/dev/null
}

exclusive_empty() {
    absent "$1" && (set -C; : >"$1") 2>/dev/null
}

valid_identity() {
    bounded_line "$BOOT_RECEIPT" 17 || return 1
    [ "${#LINE}" = 16 ] || return 1
    case "$LINE" in
        *[!0-9a-f]*|0000000000000000) return 1 ;;
    esac
    BOOT=$LINE
}

lock_release() {
    if [ "$LOCK_HELD" = yes ] && line_is "$LOCK" "$OWNER $$"; then
        rm -f "$LOCK"
    fi
}

lock_acquire() {
    lock_remaining=$1
    while ! exclusive_text "$LOCK" "$OWNER $$"; do
        [ "$lock_remaining" -gt 0 ] || return 1
        lock_remaining=$((lock_remaining - 1))
        sleep 1 || return 1
    done
    LOCK_HELD=yes
    trap 'lock_release' 0
    trap 'exit 1' HUP INT TERM
}

rc_payload_ok() {
    pinned "$1/rc.parent" "$PARENT_PIN" && pinned "$1/rc.early" "$EARLY_PIN"
}

ready_ok() {
    absent "$READY" || same_asset "$READY" "$1/rc.parent" "$PARENT_PIN"
}

rc_known() {
    ready_ok "$1" || return 1
    same_asset "$RC" "$1/rc.parent" "$PARENT_PIN" ||
    same_asset "$RC" "$1/rc.early" "$EARLY_PIN"
}

stage_identity() {
    echo "$OWNER STAGED ${1##*/} $2"
}

stage_check() {
    if absent "$1.owner"; then
        absent "$1"
    else
        line_is "$1.owner" "$(stage_identity "$1" "$2")" &&
        { absent "$1" || regular "$1"; }
    fi
}

stage_clear() {
    stage_check "$1" "$2" || return 1
    absent "$1.owner" && return 0
    if ! absent "$1"; then
        rm -f "$1" && sync || return 1
    fi
    rm -f "$1.owner" && absent "$1" && absent "$1.owner"
}

write_pinned() {
    # Persist ownership before the copy can leave a partial file. A receipt
    # belongs to this precise scratch path and payload pin.
    stage_check "$4" "$2" || return 1
    if absent "$4.owner"; then
        exclusive_text "$4.owner" "$(stage_identity "$4" "$2")" || return 1
    fi
    sync && stage_check "$4" "$2" || return 1
    # Always recreate scratch. This also avoids chmod/cp through an existing
    # hard link, even if its bytes happen to match the payload.
    if ! absent "$4"; then rm -f "$4" || return 1; fi
    exclusive_empty "$4" && cp "$1" "$4" &&
    same_asset "$4" "$1" "$2" && chmod "$5" "$4" || return 1
    case "$6" in
        require-enabled) absent "$DISABLED" || return 1 ;;
    esac
    mv "$4" "$3" && sync && same_asset "$3" "$1" "$2" &&
    stage_clear "$4" "$2"
}

verified_early_owner() {
    directory "$EARLY_STATE" && pinned "$EARLY_STATE/.owner" "$EARLY_OWNER_PIN" &&
    same_asset "$EARLY_STATE/rc.parent" "$1/rc.parent" "$PARENT_PIN"
}

rearm() {
    rc_payload_ok "$INSTALL" && verified_early_owner "$INSTALL" &&
    rc_known "$INSTALL" &&
    stage_check "$READY.aa-permanent.rearm.tmp" "$PARENT_PIN" &&
    stage_check "$RC.aa-permanent.rearm.tmp" "$EARLY_PIN" || return 1

    absent "$DISABLED" || return 1
    if absent "$READY"; then
        write_pinned "$INSTALL/rc.parent" "$PARENT_PIN" "$READY" "$READY.aa-permanent.rearm.tmp" 777 require-enabled || return 1
    else
        stage_clear "$READY.aa-permanent.rearm.tmp" "$PARENT_PIN" || return 1
    fi
    sync && same_asset "$READY" "$INSTALL/rc.parent" "$PARENT_PIN" || return 1

    absent "$DISABLED" || return 1
    if ! same_asset "$RC" "$INSTALL/rc.early" "$EARLY_PIN"; then
        same_asset "$RC" "$INSTALL/rc.parent" "$PARENT_PIN" &&
        write_pinned "$INSTALL/rc.early" "$EARLY_PIN" "$RC" "$RC.aa-permanent.rearm.tmp" 777 require-enabled || return 1
    else
        stage_clear "$RC.aa-permanent.rearm.tmp" "$EARLY_PIN" || return 1
    fi
    sync && same_asset "$READY" "$INSTALL/rc.parent" "$PARENT_PIN" &&
    same_asset "$RC" "$INSTALL/rc.early" "$EARLY_PIN"
}


status() {
    if absent "${PREFIX}runtime.status" || regular "${PREFIX}runtime.status"; then
        echo "boot=$BOOT state=$1 end=1" >"${PREFIX}runtime.status"
    fi
}

failure() {
    status "$1" || :
    exclusive_text "${PREFIX}first-failure" "boot=$BOOT state=$1 end=1" || :
    return 1
}

proof_pid() {
    case "$1" in
        ''|0*|*[!0-9]*) return 1 ;;
    esac
    [ "${#1}" -le 10 ]
}

current_early_proof() {
    bounded_line "$EARLY_PROOF" 128 || return 1
    set -- $LINE
    [ "$#" = 2 ] && [ "$LINE" = "$1 $2" ] || return 1
    case "$1" in
        CANDIDATE_RELEASED|RETAINED_RUNNING) ;;
        *) return 1 ;;
    esac
    case "$2" in
        R1:*:*) ;;
        *) return 1 ;;
    esac
    proof_ids=${2#R1:}
    proof_pid "${proof_ids%%:*}" && proof_pid "${proof_ids#*:}"
}

drop_signal() {
    if line_is "$1" "$2"; then rm -f "$1"; fi
}

publish_arm() {
    for arm_path in "${PREFIX}run-binding.txt" "$TOKEN" "${PREFIX}armed" "${PREFIX}armed.ready"; do
        absent "$arm_path" || return 1
    done
    exclusive_text "${PREFIX}run-binding.txt" "$NONCE" || return 1
    token_written=no
    arm_written=no
    if exclusive_text "$TOKEN" "$ARM_LINE"; then
        token_written=yes
        if exclusive_text "${PREFIX}armed" "$ARM_LINE"; then
            arm_written=yes
        fi
    fi
    if [ "$arm_written" = yes ] &&
       line_is "${PREFIX}run-binding.txt" "$NONCE" &&
       line_is "$TOKEN" "$ARM_LINE" &&
       line_is "${PREFIX}armed" "$ARM_LINE" &&
       absent "$DISABLED" && exclusive_empty "${PREFIX}armed.ready"; then
        return 0
    fi
    # There is no rename in QNX shmem. The exclusive, empty ready name is the
    # publication point; a consumer cannot read any stage before it exists.
    if [ "$arm_written" = yes ]; then drop_signal "${PREFIX}armed" "$ARM_LINE"; fi
    if [ "$token_written" = yes ]; then drop_signal "$TOKEN" "$ARM_LINE"; fi
    drop_signal "${PREFIX}run-binding.txt" "$NONCE"
    return 1
}

boot() {
    directory "$INSTALL" && [ -x "$U" ] && regular "$U" &&
    [ "$("$U" version 2>/dev/null)" = 'aa0879-util v1' ] &&
    line_is "$INSTALL/owner.txt" "$OWNER" &&
    line_is "$INSTALL/enabled" "$OWNER" &&
    regular "$INSTALL/runtime.pins.sh" && valid_identity || return 1

    absent "$DISABLED" || return 0
    lock_acquire 24 || return 1
    absent "$DISABLED" || return 0

    if line_is "${PREFIX}boot.once" "$BOOT"; then return 0; fi
    if ! rearm; then
        if ! absent "$DISABLED"; then status DISABLED; return 0; fi
        failure REARM_FAILED
        return 1
    fi
    absent "$DISABLED" || { status DISABLED; return 0; }
    if ! current_early_proof; then
        status EARLY_NOT_PREPARED_THIS_BOOT
        return $?
    fi
    exclusive_text "${PREFIX}boot.once" "$BOOT" || { failure BOOT_CLAIM_REFUSED; return 1; }
    if ! publish_arm; then
        if ! absent "$DISABLED"; then status DISABLED; return 0; fi
        failure ARM_FAILED
        return 1
    fi
    status ARMED_THIS_BOOT
}

ROOT=
if [ "${1:-}" = --host ]; then
    host_root "${2:-}" || exit 64
    shift 2
fi
[ "$#" = 1 ] && [ "$1" = boot ] || exit 64
init_paths
select_utility "$INSTALL/aa0879-util" || exit 64
boot
