#!/bin/sh
# Shared entry. Configuration is read as data by the bundled helper.
set -f
umask 077
SD=${1%/}
[ -n "$SD" ] || exit 2
case "$SD" in /*) ;; *) exit 2 ;; esac
ROOT=/
SHM=/dev/shmem
if [ "${MST2_ENTRY_TEST:-}" = 1 ]; then
    ROOT=${MST2_TEST_ROOT:?}
    SHM=${MST2_TEST_SHM:-$ROOT/dev/shmem}
fi
ROOT=${ROOT%/}
ENGINE=$SD/installer/installer-engine
IO=$SD/installer/package-io
READER=$SD/installer/identity-reader
COLLECTOR=$SD/installer/diag-collector
DIAGNOSTICS=off
DIAG_ATTEMPTED=no
DIAG_FUNCTIONS_READY=no
DIAG_MANIFEST=
SELECTED=
STATE=$ROOT/extbin/mst2-delphi-nav-state
RUNTIME=$ROOT/extbin/apps/bin/.aa-live-permanent-r1
ENTRY_LOCK=$SHM/mst2-delphi-nav-entry.lock
ENTRY_OWNER="MST2_DELPHI_NAV_ENTRY $$"
ENTRY_HELD=no
MUTATION_LOCK=$SHM/aa-permanent-mutation.lock
MUTATION_OWNER="AA_LIVE_PERMANENT_R1 $$"
MUTATION_HELD=no
COLD=$SHM/mst2-delphi-nav-uninstalling
COLD_OWNER=MST2_DELPHI_NAV_UNINSTALL_V1

absent() { [ ! -e "$1" ] && [ ! -L "$1" ]; }
exclusive_text() { absent "$1" && (set -C; echo "$2" >"$1") 2>/dev/null; }

volatile_failure() {
    # First failure wins for this boot. Never replace a foreign object; SHM
    # does not support rename/fsync, so publish one bounded regular line.
    case "$1" in ''|*[!A-Z0-9_]*) return 1 ;; esac
    exclusive_text "$SHM/mst2-delphi-mod-diagnostics.failure" "MST2_DIAGNOSTICS_FAILURE_V1 $1"
}

release_mutation() {
    [ "$MUTATION_HELD" = yes ] || return 0
    "$IO" release-lock "$MUTATION_LOCK" "$MUTATION_OWNER" || return 1
    MUTATION_HELD=no
}

release_entry() {
    [ "$ENTRY_HELD" = yes ] || return 0
    "$IO" release-lock "$ENTRY_LOCK" "$ENTRY_OWNER" || return 1
    ENTRY_HELD=no
}

finish() {
    code=$?
    trap - 0
    release_mutation || code=1
    release_entry || code=1
    exit "$code"
}

acquire_mutation() {
    retries=24
    while ! exclusive_text "$MUTATION_LOCK" "$MUTATION_OWNER"; do
        [ "$retries" -gt 0 ] || return 1
        retries=$((retries - 1))
        sleep 1 || return 1
    done
    MUTATION_HELD=yes
}

if [ "${MST2_ENTRY_TEST:-}" != 1 ]; then
    mount -uw "$SD" || { volatile_failure SD_NOT_WRITABLE || :; echo SD_NOT_WRITABLE >&2; exit 1; }
fi
[ ! -L "$SD/result" ] || { volatile_failure SD_RESULT_UNSAFE || :; echo SD_RESULT_UNSAFE >&2; exit 1; }
mkdir -p "$SD/result" || { volatile_failure SD_RESULT_UNWRITABLE || :; echo SD_RESULT_UNWRITABLE >&2; exit 1; }
seq=0
while :; do
    RUN=$SD/result/run-$$-$seq
    mkdir "$RUN" 2>/dev/null && break
    seq=$((seq + 1))
    [ "$seq" -lt 100 ] || { volatile_failure SD_RESULT_UNWRITABLE || :; echo SD_RESULT_UNWRITABLE >&2; exit 1; }
done
: > "$RUN/entry.log" || { volatile_failure SD_LOG_UNWRITABLE || :; echo SD_LOG_UNWRITABLE >&2; exit 1; }
exec > "$RUN/entry.log" 2>&1

status() {
    if ! echo "$1" > "$RUN/entry.status"; then
        volatile_failure SD_STATUS_UNWRITABLE || :
        return 1
    fi
    echo "$1" || { volatile_failure SD_LOG_UNWRITABLE || :; return 1; }
}

fail() {
    failure=$1
    status "$failure"
    # A diagnostic failure must not replace the original install/recovery error.
    if [ "$ACTION" = install ] && [ "$DIAGNOSTICS" != off ] && [ "$DIAG_ATTEMPTED" = no ] && [ "$DIAG_FUNCTIONS_READY" = yes ] &&
       [ "$MUTATION_HELD" = no ] && hint_profile; then
        diag_wait=1
        diagnostic_capture identity_unverified >/dev/null 2>&1 || :
        status "$failure"
    fi
    exit 1
}

SETTINGS=$RUN/projection-settings.conf
if ! config=$("$IO" read-config "$SD/config.ini" "$SETTINGS"); then
    status CONFIG_INVALID
    exit 2
fi
ACTION=${config%%:*}
config=${config#*:}
PROFILE=${config%%:*}
config=${config#*:}
DIAGNOSTICS=${config%%:*}
config=${config#*:}
DIAG_WAIT=${config%%:*}
config=${config#*:}
DIAG_DURATION=${config%%:*}
VIDEO_PROFILE=
case "$config" in
    *:*) VIDEO_PROFILE=${config#*:} ;;
esac
echo "action=$ACTION"

# QNX shmem exposes regular files but does not support mkdir.
exclusive_text "$ENTRY_LOCK" "$ENTRY_OWNER" || fail ENTRY_BUSY_REBOOT_IF_INTERRUPTED
ENTRY_HELD=yes
trap 'finish' 0
trap 'exit 1' HUP INT TERM

call_engine() {
    operation=$1
    shift
    if [ "$operation" = install ]; then
        set -- --settings "$SETTINGS" "$@"
        if [ -n "$VIDEO_PROFILE" ]; then
            set -- --video-profile "$VIDEO_PROFILE" "$@"
        fi
    fi
    if [ -e "$SD/shared/payloads.json" ] || [ -L "$SD/shared/payloads.json" ]; then
        set -- --shared-payloads "$SD/shared/payloads.json" "$@"
    fi
    "$ENGINE" --package "$SD/profiles/$SELECTED" --release "$SD/release.json" \
        --root "${ROOT:-/}" --identity "$RUN/identity.json" --action "$operation" \
        --result "$RUN/engine.result.json" --log "$RUN/engine.log" \
        --profile "$SELECTED" "$@"
}

result() {
    IFS= read -r engine_line < "$RUN/engine.result.json"
}

optional_backup() {
    if [ -d "$STATE" ]; then
        "$IO" backup "$STATE" "$RUN/backup" || echo SD_BACKUP_WARNING
    fi
}

finish_uninstall() {
    if ! call_engine uninstall; then
        result || fail UNINSTALL_FAILED_SEE_ENGINE_RESULT
        case "$engine_line" in
            *'"error":"STATE_CLEANUP"'*) fail UNINSTALL_STATE_CLEANUP_FAILED ;;
            *'"error":"FOREIGN_RUNTIME_GUARD"'*) fail UNINSTALL_GUARD_REFUSED ;;
            *) fail UNINSTALL_FAILED_SEE_ENGINE_RESULT ;;
        esac
    fi
    status "$1"
}

begin_deactivation() {
    if absent "$COLD"; then
        exclusive_text "$COLD" "$COLD_OWNER" || fail UNINSTALL_BOOT_GUARD_FAILED
    else
        "$IO" match-lock "$COLD" "$COLD_OWNER" || fail UNINSTALL_BOOT_GUARD_FAILED
    fi
    if ! call_engine uninstall --defer-uninstall true; then
        result || fail UNINSTALL_DEACTIVATION_FAILED_SEE_ENGINE_RESULT
        case "$engine_line" in
            *'"error":"FOREIGN_RUNTIME_GUARD"'*|*'"error":"RUNTIME_GUARD_CREATE"'*) fail UNINSTALL_DISABLE_FAILED ;;
            *) fail UNINSTALL_DEACTIVATION_FAILED_SEE_ENGINE_RESULT ;;
        esac
    fi
    result || fail UNINSTALL_DEACTIVATION_FAILED_SEE_ENGINE_RESULT
    case "$engine_line" in
        *'"status":"ALREADY_UNINSTALLED"'*)
            finish_uninstall ALREADY_UNINSTALLED || exit 1
            "$IO" release-lock "$COLD" "$COLD_OWNER" || fail UNINSTALL_BOOT_GUARD_FAILED
            ;;
        *'"status":"UNINSTALL_PENDING_REBOOT"'*)
            # Read back the restored hooks while their mutation lock is held.
            call_engine status || fail UNINSTALL_DEACTIVATION_FAILED_SEE_ENGINE_RESULT
            result || fail UNINSTALL_DEACTIVATION_FAILED_SEE_ENGINE_RESULT
            case "$engine_line" in
                *'"status":"UNINSTALL_PENDING_REBOOT"'*) status UNINSTALL_PENDING_REBOOT_SAME_SD ;;
                *) fail UNINSTALL_DEACTIVATION_FAILED_SEE_ENGINE_RESULT ;;
            esac
            ;;
        *) fail UNINSTALL_DEACTIVATION_FAILED_SEE_ENGINE_RESULT ;;
    esac
}

# These functions only recognize an already completed installation. They never
# admit new files and do not claim installed/backup byte integrity.
probe_diagnostic_state() {
    metadata_profile=$1
    shift
    if [ "$ACTION" = install ]; then
        set -- --settings "$SETTINGS"
        if [ -n "$VIDEO_PROFILE" ]; then
            set -- --video-profile "$VIDEO_PROFILE" "$@"
        fi
    fi
    if [ -e "$SD/shared/payloads.json" ] || [ -L "$SD/shared/payloads.json" ]; then
        set -- --shared-payloads "$SD/shared/payloads.json" "$@"
    fi
    # A component boot can briefly hold the journal writer lock while finishing
    # a menu transaction. Retry only that transient read-lock failure.
    diag_probe_attempt=0
    while :; do
        if "$ENGINE" --package "$SD/profiles/$metadata_profile" --release "$SD/release.json" \
            --root "${ROOT:-/}" --action diagnostic-state --profile "$metadata_profile" \
            --result "$RUN/diagnostic-state.json" --log "$RUN/diagnostic-state.log" "$@"; then
            break
        fi
        IFS= read -r diag_line < "$RUN/diagnostic-state.json" || return 1
        case "$diag_line" in *'"error":"STATE_LOCK"'*) ;; *) return 1 ;; esac
        [ "$diag_probe_attempt" -lt 5 ] || return 1
        diag_probe_attempt=$((diag_probe_attempt + 1))
        sleep 1 || return 1
    done
    IFS= read -r diag_line < "$RUN/diagnostic-state.json" || return 1
    case "$diag_line" in *'"status":"DIAGNOSTIC_STATE_ONLY"'*) ;; *) return 1 ;; esac
    diag_sha=${diag_line#*'"state_sha256":"'}
    diag_sha=${diag_sha%%'"'*}
    case "$diag_sha" in ''|*[!0-9a-f]*) return 1 ;; esac
    [ "${#diag_sha}" = 64 ] || return 1
    diag_version=${diag_line#*'"version":"'}
    diag_version=${diag_version%%'"'*}
    case "$diag_version" in ''|*[!0-9A-Za-z._-]*) return 1 ;; esac
    DIAG_RECEIPT=$SD/result/diag-ready-$metadata_profile-$diag_sha
    DIAG_RECEIPT_TEXT="MST2_DIAG_READY_V1 $diag_version"
}

use_diagnostic_profile() {
    DIAG_PROFILE=$1
    DIAG_MANIFEST=$SD/profiles/$DIAG_PROFILE/diagnostics.json
}

hint_profile() {
    # Installed metadata and manifest hints apply only to read-only diagnostics.
    if [ -n "$SELECTED" ] && [ -f "$SD/profiles/$SELECTED/diagnostics.json" ]; then
        use_diagnostic_profile "$SELECTED"
        return 0
    fi
    hinted=
    installed_hint=
    hints=0
    installed_hints=0
    set +f
    for directory in "$SD"/profiles/*; do
        set -f
        [ -d "$directory" ] && [ -f "$directory/diagnostics.json" ] || continue
        candidate=${directory##*/}
        case "$candidate" in ''|*[!0-9A-Za-z._-]*) continue ;; esac
        [ "$PROFILE" = auto ] || [ "$PROFILE" = "$candidate" ] || continue
        hints=$((hints + 1))
        hinted=$candidate
        if probe_diagnostic_state "$candidate"; then
            installed_hints=$((installed_hints + 1))
            installed_hint=$candidate
        fi
    done
    set -f
    # Refresh the metadata report for the unique installed profile.
    if [ "$installed_hints" = 1 ] && probe_diagnostic_state "$installed_hint"; then
        use_diagnostic_profile "$installed_hint"
        return 0
    fi
    if [ "$installed_hints" = 0 ] && [ "$hints" = 1 ]; then
        use_diagnostic_profile "$hinted"
        return 0
    fi
    DIAG_PROFILE=identity-unverified
    DIAG_MANIFEST=$SD/installer/diagnostics-default.json
    [ -f "$DIAG_MANIFEST" ] && [ ! -L "$DIAG_MANIFEST" ]
}

diagnostic_capture() {
    DIAG_ATTEMPTED=yes
    [ "$MUTATION_HELD" = no ] || return 1
    release_entry || return 1
    validation=$1
    mode=$DIAGNOSTICS
    [ "$mode" != off ] || mode=basic
    echo "profile=$DIAG_PROFILE validation=$validation mode=$mode" > "$RUN/diagnostics.context" || {
        volatile_failure SD_CONTEXT_UNWRITABLE || :
        return 1
    }
    "$COLLECTOR" --manifest "$DIAG_MANIFEST" \
        --root "${ROOT:-/}" --shm "$SHM" --output "$SD/result/diagnostics" \
        --mode "$mode" --wait-sec "${diag_wait:-$DIAG_WAIT}" \
        --duration-sec "$DIAG_DURATION" --result "$RUN/diagnostics.result.json"
    diag_rc=$?
    case "$diag_rc" in
        0) status DIAGNOSTICS_OK_READY_REMOVE_SD ;;
        2) status DIAGNOSTICS_PARTIAL_READY_REMOVE_SD ;;
        *) volatile_failure DIAGNOSTICS_FAILED || :; status DIAGNOSTICS_FAILED; return 1 ;;
    esac
}

DIAG_FUNCTIONS_READY=yes

if [ "$ACTION" = install ] && [ "$DIAGNOSTICS" != off ] &&
   absent "$COLD" && absent "$RUNTIME/disabled"; then
    matches=0
    set +f
    for directory in "$SD"/profiles/*; do
        set -f
        [ -d "$directory" ] || continue
        candidate=${directory##*/}
        case "$candidate" in ''|*[!0-9A-Za-z._-]*) continue ;; esac
        [ "$PROFILE" = auto ] || [ "$PROFILE" = "$candidate" ] || continue
        if probe_diagnostic_state "$candidate" && "$IO" match-lock "$DIAG_RECEIPT" "$DIAG_RECEIPT_TEXT"; then
            matches=$((matches + 1))
            diag_selected=$candidate
        fi
    done
    set -f
    # Bind the report and receipt to the chosen profile after scanning all profiles.
    if [ "$matches" = 1 ] && probe_diagnostic_state "$diag_selected" &&
       "$IO" match-lock "$DIAG_RECEIPT" "$DIAG_RECEIPT_TEXT"; then
        use_diagnostic_profile "$diag_selected"
        # No mutation lock, payload rehash, AP query or backup copying here.
        diagnostic_capture metadata_only
        exit $?
    fi
fi

if [ "$ACTION" = collect ]; then
    hint_profile || fail DIAGNOSTIC_PROFILE_NOT_UNIQUE
    diag_wait=1
    diagnostic_capture identity_unverified
    exit $?
fi

BOARD=$RUN/board.txt
if [ "${MST2_ENTRY_TEST:-}" = 1 ]; then
    BOARD=${MST2_TEST_BOARD:?}
else
    APUpdateLight -i > "$BOARD" || fail IDENTITY_QUERY_FAILED
fi
"$READER" --database "$ROOT/persistence/vip_sys_db.sql.gz" \
    --board-info "$BOARD" --output "$RUN/identity.json" || fail IDENTITY_FAILED
"$IO" select-profile "$SD/profiles" "$RUN/identity.json" "$RUN/selected.profile" || \
    fail PROFILE_NOT_UNIQUE_OR_UNSUPPORTED
IFS= read -r SELECTED < "$RUN/selected.profile" || exit 1
if [ "$PROFILE" != auto ] && [ "$PROFILE" != "$SELECTED" ]; then
    fail REQUESTED_PROFILE_MISMATCH
fi
echo "profile=$SELECTED"

case "$ACTION" in
status)
    call_engine status || fail STATUS_FAILED
    status STATUS_OK
    exit $?
    ;;
uninstall)
    optional_backup
    ;;
esac

if [ "${MST2_ENTRY_TEST:-}" != 1 ]; then
    mount -uw /ffs && mount -uw /extbin || fail TARGET_NOT_WRITABLE
fi
acquire_mutation || fail RUNTIME_MUTATION_BUSY

case "$ACTION" in
install)
    # Resume installation through the journal, but leave a pending uninstall to its own action.
    absent "$COLD" && absent "$RUNTIME/disabled" || fail UNINSTALL_OR_OLD_RESTORE_INCOMPLETE
    call_engine install || fail INSTALL_FAILED_SEE_ENGINE_RESULT
    result || fail INSTALL_FAILED_SEE_ENGINE_RESULT
    release_mutation || fail RUNTIME_MUTATION_RELEASE_FAILED
    "$IO" backup-current "$STATE" "$SD/result" || fail INSTALL_HU_OK_SD_BACKUP_FAILED
    case "$engine_line" in
        *'"status":"ALREADY_INSTALLED"'*) install_status=ALREADY_INSTALLED ;;
        *'"status":"INSTALL_OK"'*|*'"status":"UPDATE_OK"'*) install_status=INSTALL_OK_REBOOT_WITHOUT_CARD ;;
        *) fail INSTALL_FAILED_SEE_ENGINE_RESULT ;;
    esac
    if [ "$DIAGNOSTICS" != off ]; then
        probe_diagnostic_state "$SELECTED" || fail INSTALL_HU_OK_DIAGNOSTIC_RECEIPT_FAILED
        # If the first read raced a component writer, the install path may have
        # waited for it. Reuse an existing receipt only after ALREADY_INSTALLED;
        # a new or changed package still needs its normal diagnostic boot.
        if [ "$install_status" = ALREADY_INSTALLED ] &&
           "$IO" match-lock "$DIAG_RECEIPT" "$DIAG_RECEIPT_TEXT"; then
            use_diagnostic_profile "$SELECTED"
            diagnostic_capture metadata_only
            exit $?
        fi
        "$IO" publish-line "$DIAG_RECEIPT" "$DIAG_RECEIPT_TEXT" || fail INSTALL_HU_OK_DIAGNOSTIC_RECEIPT_FAILED
        if [ "$install_status" = ALREADY_INSTALLED ]; then
            status ALREADY_INSTALLED_REBOOT_SAME_SD_FOR_DIAGNOSTICS
        else
            status INSTALL_OK_REBOOT_SAME_SD_FOR_DIAGNOSTICS
        fi
    else
        status "$install_status"
    fi
    ;;
rollback)
    # A pending first install may already have published startup hooks. Only
    # uninstall deactivates them and waits for a cold boot before removal.
    call_engine status
    result || fail ROLLBACK_STATE_FAILED
    case "$engine_line" in
        *'"status":"NOT_INSTALLED"'*|*'"status":"INSTALLED"'*|*'"error":"TRANSACTION_PENDING"'*|*'"error":"INSTALLED_INTEGRITY"'*) ;;
        *) fail ROLLBACK_STATE_FAILED ;;
    esac
    case "$engine_line" in
        *'"version":""'*) fail ROLLBACK_REQUIRES_INSTALLED_UPDATE_USE_UNINSTALL ;;
    esac
    optional_backup
    call_engine rollback || fail ROLLBACK_FAILED_SEE_ENGINE_RESULT
    status ROLLBACK_OK_REBOOT_WITHOUT_CARD
    ;;
uninstall)
    # A pending transaction or changed installed payload can still have a valid base backup.
    call_engine status
    result || fail UNINSTALL_STATE_FAILED
    case "$engine_line" in
        *'"status":"NOT_INSTALLED"'*)
            finish_uninstall ALREADY_UNINSTALLED
            ;;
        *'"status":"UNINSTALL_PENDING_REBOOT"'*|*'"status":"UNINSTALL_PENDING_CLEANUP"'*)
            if absent "$COLD"; then
                finish_uninstall UNINSTALL_OK_REBOOT_WITHOUT_CARD
            else
                "$IO" match-lock "$COLD" "$COLD_OWNER" || fail UNINSTALL_BOOT_GUARD_FAILED
                status UNINSTALL_PENDING_REBOOT_SAME_SD
            fi
            ;;
        *'"error":"FOREIGN_RUNTIME_GUARD"'*) fail UNINSTALL_GUARD_REFUSED ;;
        *'"status":"INSTALLED"'*|*'"error":"TRANSACTION_PENDING"'*|*'"error":"INSTALLED_INTEGRITY"'*|*'"error":"DEACTIVATION_INTEGRITY"'*)
            begin_deactivation
            ;;
        *) fail UNINSTALL_STATE_FAILED ;;
    esac
    ;;
esac
