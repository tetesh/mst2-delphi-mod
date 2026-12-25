"""Verify recovery journal reasons independently of the recovery stage."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
WRITER = ROOT / "src/most/sender/src-mapped/recovery_fault_writer.c"
FIXTURE = r"""
#include "recovery_fault_writer.c"
#include <assert.h>

static void check_record(const struct recovery_fault_record *record,
                         const char *reason, const char *stage)
{
    char text[AA_RECOVERY_FAULT_LIMIT];
    uint64_t sequence = 0;
    size_t size = encode(text, record, 1);
    assert(size > 0);
    assert(aa_recovery_fault_validate((const unsigned char *)text, size, &sequence));
    assert(sequence == 1);
    assert(strstr(text, reason));
    assert(strstr(text, stage));
}

int main(void)
{
    struct recovery_fault_record record = {.origin_control = 4, .stage = REC_FAULT_REVOKED};
    check_record(&record, "\nreason=video_session_revoked origin_media=0 origin_control=4 ",
                 "\nstage=revoked ");

    record.stage = REC_FAULT_SLATE;
    check_record(&record, "\nreason=video_session_revoked origin_media=0 origin_control=4 ",
                 "\nstage=slate_submitted ");

    record.origin_media = 1;
    check_record(&record, "\nreason=media_fault origin_media=1 origin_control=4 ",
                 "\nstage=slate_submitted ");

    record.origin_media = 0;
    record.origin_leg = 0;
    record.origin_control = REC_STARTUP_SPAWN;
    record.stage = REC_FAULT_STARTUP_RETRY;
    check_record(&record, "\nreason=startup_spawn origin_media=0 origin_control=20 ",
                 "\nstage=startup_retry ");
    record.stage = REC_FAULT_STARTUP_READY;
    check_record(&record, "\nreason=startup_spawn ", "\nstage=startup_ready ");
    record.origin_control = REC_CONTROL_IO_UNAVAILABLE;
    record.stage = REC_FAULT_STARTUP_BLOCKED;
    check_record(&record, "\nreason=control_io_unavailable ", "\nstage=startup_blocked ");

    record.origin_control = 0;
    record.stage = REC_FAULT_WAIT_CLEANUP;
    check_record(&record, "\nreason=unresolved_cleanup origin_media=0 origin_control=0 ",
                 "\nstage=wait_cleanup ");
    return 0;
}
"""


class RecoveryFaultWriterTest(unittest.TestCase):
    def test_control_revoke_reason_survives_recovery_progress(self):
        compiler = shlex.split(os.environ.get("CC", "cc"))
        with tempfile.TemporaryDirectory() as work:
            fixture = Path(work) / "fixture.c"
            fixture.write_text(FIXTURE)
            probe = Path(work) / "recovery-fault-writer"
            subprocess.run(
                compiler + ["-std=c11", "-Wall", "-Wextra", "-Werror", "-pthread",
                            f"-I{WRITER.parent}", str(fixture), "-o", str(probe)],
                check=True,
            )
            subprocess.run([probe], check=True, timeout=15)


if __name__ == "__main__":
    unittest.main()
