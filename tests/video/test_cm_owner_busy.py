"""CM mutex and terminal contract. Native boundaries are substituted on host."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


TESTS = Path(__file__).resolve().parent
MOST = TESTS.parents[1] / "src/most"
SENDER = MOST / "sender/src-mapped"
CLIENT = MOST / "client/src"


class CmOwnerBusyTest(unittest.TestCase):
    def run_fixture(self, directory, source, additional_sources=()):
        exe = directory / "probe"
        subprocess.run(
            ["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-g", "-pthread",
             "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
             "-I", str(directory), "-I", str(MOST / "common"), "-I", str(SENDER), "-I", str(CLIENT),
             str(TESTS / source),
             *(str(MOST / "common" / name) for name in additional_sources), "-o", str(exe)],
            check=True,
        )
        subprocess.run([exe], cwd=directory, check=True, timeout=15)

    def test_native_decisions_with_real_pthread_contention(self):
        source = (SENDER / "cm_owner_native.c").read_text()
        # This port leaves enter/leave, caller results and service mutations intact.
        source = re.sub(r"^_Static_assert\(.*$", "", source, flags=re.MULTILINE)
        source = re.sub(r"__attribute__\(\(naked\)\) (static void cmown_\w+_entry\(void\))\n.*",
                        r"\1 {}", source)
        source = re.sub(r"^#define GOT_LOCK .*", "#define GOT_LOCK (&got_lock)", source, flags=re.MULTILINE)
        source = re.sub(r"^#define GOT_UNLOCK .*", "#define GOT_UNLOCK (&got_unlock)", source, flags=re.MULTILINE)
        source = re.sub(r"^#define READ8\(a\) .*", "#define READ8(a) read_native(a)", source, flags=re.MULTILINE)
        source = re.sub(r"static enum cmown_result registration\(const struct cmoc_record \*id\)\n\{.*?\n}",
                        "static enum cmown_result registration(const struct cmoc_record *id)\n"
                        "{ (void)id; return CMOWN_DONE; }", source, flags=re.DOTALL)
        source = source.replace("((unsigned(*)(uint8_t))(uintptr_t)0x135dc0u)", "lower_retire")
        source = source.replace("((unsigned(*)(struct native_message*))(uintptr_t)0x13c528u)", "lower_ack")
        source = source.replace("((void(*)(uint16_t))(uintptr_t)0x13db6cu)", "lower_wake")
        with tempfile.TemporaryDirectory() as work:
            directory = Path(work)
            source = source.replace('"cm_allocator_observer.inc"', '"cm_allocator_host.inc"')
            allocator = (SENDER / "cm_allocator_observer.inc").read_text()
            allocator = re.sub(r"^#define CMOWN_MANAGER .*", "#define CMOWN_MANAGER manager_address",
                               allocator, flags=re.MULTILINE)
            allocator = re.sub(r"^#define CMOWN_APP .*", "#define CMOWN_APP app_address",
                               allocator, flags=re.MULTILINE)
            allocator = re.sub(r"static uint32_t lookup_pair\(.*?\n}", "static uint32_t lookup_pair("
                               r"uint32_t manager, uint16_t key)\n"
                               "{ assert(manager==manager_address && key==4); return native_pair; }",
                               allocator, flags=re.DOTALL)
            allocator = re.sub(r"static int same_pair\(.*?\n}", "static int same_pair(uint32_t pair)\n"
                               "{ return pair && pair==allocation.pair; }",
                               allocator, flags=re.DOTALL)
            (directory / "cm_allocator_host.inc").write_text(allocator)
            (directory / "cm_owner_native_host.inc").write_text(source)
            client = (CLIENT / "cm_owner_client.inc").read_text()
            state = re.search(r"static struct \{.*?\} ns_owner;", client, flags=re.DOTALL).group()
            functions = [re.search(r"^static \w+ " + name + r"\(.*?^}", client,
                                   flags=re.MULTILINE | re.DOTALL).group()
                         for name in ("ns_owner_new_request", "ns_owner_publish",
                                      "ns_owner_close_leg", "ns_owner_close_ready")]
            abort = "static void ns_owner_abort(unsigned reason){client_error=reason;ns_owner.fault=1;}"
            (directory / "cm_owner_client_fixture.inc").write_text("\n".join([state, abort] + functions) + "\n")
            self.run_fixture(directory, "test_cm_owner_busy.c", ("cm_owner_channel.c",))

    def test_bridge_retains_stages_and_close_terminal(self):
        with tempfile.TemporaryDirectory() as work:
            self.run_fixture(Path(work), "test_cm_reset_channel.c",
                             ("cm_owner_channel.c", "cm_owner_posix.c"))


if __name__ == "__main__":
    unittest.main()
