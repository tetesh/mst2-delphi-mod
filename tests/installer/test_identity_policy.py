"""Exercise the same profile declarations through both native entry points."""
from copy import deepcopy
import hashlib
import json
import os
import platform
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


WORKSPACE = Path(__file__).resolve().parents[2]
PROFILE = "sample-nar2eu"
EU_TYPE = "STD2Plus_EU_VW"
NAR_TYPE = "STD2Plus_NAR_VW"
COMPONENTS = ("IPL", "BOOT1", "BOOT2", "VIP1", "VIP2", "STDB", "STDF")
EU_TARGET = {
    "manufacturer": "Delphi",
    "family": "MST2",
    "firmware_train": "MST2_EU_VW_P0883D",
    "mu_version": "0883",
    "variant_class": "STD2Plus",
    "factory_variant_id": "17263",
    "region": "EU",
    "brand": "VW",
}
CONVERTED_TARGET = {**EU_TARGET, "factory_variant_id": "17264", "factory_region": "NAR"}
CONVERTED_COMPONENTS = {**dict.fromkeys(COMPONENTS, EU_TYPE), "IPL": NAR_TYPE}


class IdentityPolicyTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        binaries = tempfile.TemporaryDirectory()
        cls.addClassCleanup(binaries.cleanup)
        path = Path(binaries.name).resolve()
        cls.selector = path / "package-io"
        cls.engine = path / "installer-engine"
        flags = shlex.split(os.environ.get("CC", "cc"))
        flags += ["-std=c99", "-D_XOPEN_SOURCE=700", "-Wall", "-Wextra", "-Werror", "-pedantic"]
        flags += shlex.split(os.environ.get("IDENTITY_POLICY_CFLAGS", ""))
        if platform.system() == "Darwin":
            flags.append("-D_DARWIN_C_SOURCE")
        for source, output in (
            ("installer/package_io.c", cls.selector), ("installer/install_engine.c", cls.engine),
        ):
            extra = [WORKSPACE / "src/most/common/process_identity.c"] if source.endswith("install_engine.c") else []
            subprocess.run(
                [*flags, WORKSPACE / source, WORKSPACE / "installer/sha256.c", *extra, "-o", output],
                check=True,
            )

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name).resolve()
        self.profiles = self.work / "profiles"
        self.identity = self.work / "identity.json"
        self.receipt = self.work / "selected"
        self.root = self.work / "device"
        self.destination = self.root / "extbin/example"
        self.destination.parent.mkdir(parents=True)
        self.destination.write_bytes(b"original")
        self.result = self.work / "engine-result.json"
        self.log = self.work / "engine.log"
        self.write_facts()
        self.package, self.profile = self.create_profile(PROFILE)

    def write_facts(self, facts=None):
        if facts is None:
            facts = {**CONVERTED_TARGET, "component_types": CONVERTED_COMPONENTS}
        self.identity.write_text(json.dumps(facts))

    def create_profile(self, name, target=None, components=None):
        path = self.profiles / name
        path.mkdir(parents=True)
        payload = b"fixture payload"
        (path / "payload").write_bytes(payload)
        (path / "release.json").write_text(json.dumps({"version": "1.0.2"}))
        value = {
            "id": name,
            "target": CONVERTED_TARGET if target is None else target,
            "component_types": CONVERTED_COMPONENTS if components is None else components,
            "files": [{
                "path": "/extbin/example",
                "payload": "payload",
                "mode": "0644",
                "sha256": hashlib.sha256(payload).hexdigest(),
            }],
        }
        self.write_profile(value, path)
        return path, value

    def write_profile(self, value, package=None):
        path = (package or self.package) / "profile.json"
        path.write_text(json.dumps(value))

    def select(self):
        self.receipt.unlink(missing_ok=True)
        return subprocess.run(
            [self.selector, "select-profile", self.profiles, self.identity, self.receipt],
            capture_output=True, text=True, timeout=10,
        )

    def run_engine(self, action="install", package=None, with_identity=True):
        command = [
            self.engine, "--package", package or self.package, "--root", self.root,
            "--action", action, "--result", self.result, "--log", self.log,
        ]
        if with_identity:
            command.extend(("--identity", self.identity))
        self.result.unlink(missing_ok=True)
        process = subprocess.run(command, capture_output=True, text=True, timeout=10)
        self.assertTrue(self.result.is_file(), process.stderr)
        return process.returncode, json.loads(self.result.read_text())

    def assert_selected(self, profile):
        process = self.select()
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(self.receipt.read_text(), profile + "\n")

    def assert_refused(self, selector_error, engine_error, detail=None):
        with self.subTest(entrypoint="selector"):
            process = self.select()
            self.assertEqual(process.returncode, 1, process.stderr)
            self.assertIn(selector_error, process.stderr)
            self.assertFalse(self.receipt.exists())
            if detail is not None:
                self.assertIn(detail, process.stderr)
        with self.subTest(entrypoint="engine"):
            code, result = self.run_engine()
            self.assertEqual(code, 1, result)
            self.assertEqual(result["error"], engine_error, result)
            if detail is not None:
                self.assertEqual(result["path"], detail)
            self.assertEqual(self.destination.read_bytes(), b"original")
            self.assertFalse((self.root / "extbin/mst2-delphi-nav-state").exists())

    def test_selects_normal_eu_and_converted_board_and_installs_converted(self):
        eu_target = {**EU_TARGET, "factory_region": "EU"}
        eu_components = dict.fromkeys(COMPONENTS, EU_TYPE)
        eu_package, _ = self.create_profile("sample-eu", eu_target, eu_components)
        self.write_facts({**eu_target, "component_types": eu_components})
        self.assert_selected("sample-eu")
        code, result = self.run_engine("status", eu_package)
        self.assertEqual((code, result["status"]), (0, "NOT_INSTALLED"), result)
        self.write_facts()
        self.assert_selected(PROFILE)
        code, result = self.run_engine()
        self.assertEqual((code, result["status"]), (0, "INSTALL_OK"), result)
        self.assertEqual(self.destination.read_bytes(), b"fixture payload")

    def test_requires_matching_factory_region_even_when_legacy_fields_match(self):
        for wrong in ("EU", "Unknown", "", None, 1):
            with self.subTest(wrong=wrong):
                self.write_facts({
                    **CONVERTED_TARGET, "factory_region": wrong,
                    "component_types": CONVERTED_COMPONENTS,
                })
                self.assert_refused("NO_MATCHING_PROFILE", "IDENTITY_MISMATCH", "factory_region")

    def test_requires_matching_ipl_type_even_when_legacy_fields_match(self):
        for wrong in (EU_TYPE, "STD2Plus_OTHER_VW", "", None, ["STD2Plus_NAR_VW"]):
            with self.subTest(wrong=wrong):
                self.write_facts({
                    **CONVERTED_TARGET, "component_types": {**CONVERTED_COMPONENTS, "IPL": wrong},
                })
                self.assert_refused("NO_MATCHING_PROFILE", "IDENTITY_MISMATCH", "component_types.IPL")

    def test_rejects_missing_vip_even_with_unrelated_component_facts(self):
        incomplete = dict(CONVERTED_COMPONENTS, FUTURE=EU_TYPE)
        del incomplete["VIP2"]
        self.write_facts({**CONVERTED_TARGET, "component_types": incomplete})
        self.assert_refused("NO_MATCHING_PROFILE", "IDENTITY_MISMATCH", "component_types.VIP2")

    def test_full_policy_cannot_use_identity_json_from_the_legacy_reader(self):
        self.write_facts({**EU_TARGET, "factory_variant_id": "17264"})
        self.assert_refused("NO_MATCHING_PROFILE", "IDENTITY_MISMATCH", "factory_region")

    def test_requires_an_observed_component_map(self):
        for value in (None, {}, []):
            with self.subTest(value=value):
                self.write_facts({**CONVERTED_TARGET, "component_types": value})
                self.assert_refused("NO_MATCHING_PROFILE", "IDENTITY_MISMATCH", "component_types.IPL")

    def test_selects_between_policies_with_identical_legacy_fields(self):
        self.create_profile("sample-same-base", components=dict.fromkeys(COMPONENTS, EU_TYPE))
        self.assert_selected(PROFILE)
        self.write_facts({**CONVERTED_TARGET, "component_types": dict.fromkeys(COMPONENTS, EU_TYPE)})
        self.assert_selected("sample-same-base")

    def test_unknown_base_facts_do_not_select_any_profile(self):
        self.write_facts({
            **CONVERTED_TARGET, "factory_variant_id": "77331", "component_types": CONVERTED_COMPONENTS,
        })
        self.assert_refused("NO_MATCHING_PROFILE", "IDENTITY_MISMATCH")

    def test_unknown_extra_fact_is_not_a_required_component(self):
        self.write_facts({
            **CONVERTED_TARGET, "component_types": {**CONVERTED_COMPONENTS, "FUTURE": EU_TYPE},
        })
        self.assert_selected(PROFILE)
        code, result = self.run_engine("status")
        self.assertEqual((code, result["status"]), (0, "NOT_INSTALLED"), result)

    def test_old_eight_fields_match_legacy_and_full_facts(self):
        legacy = deepcopy(self.profile)
        legacy["target"] = EU_TARGET
        del legacy["component_types"]
        self.write_profile(legacy)
        for facts in (
            EU_TARGET,
            {**EU_TARGET, "factory_region": "EU", "component_types": dict.fromkeys(COMPONENTS, EU_TYPE)},
        ):
            with self.subTest(facts=facts):
                self.write_facts(facts)
                self.assert_selected(PROFILE)
                code, result = self.run_engine("status")
                self.assertEqual((code, result["status"]), (0, "NOT_INSTALLED"), result)

    def test_rejects_partial_or_malformed_policy_even_in_metadata_only_mode(self):
        without_components = deepcopy(self.profile)
        del without_components["component_types"]
        cases = [
            without_components,
            {**self.profile, "target": {**EU_TARGET, "factory_variant_id": "17264"}},
            {**self.profile, "target": {**CONVERTED_TARGET, "factory_region": 1}},
            {**self.profile, "target": {**CONVERTED_TARGET, "other_requirement": "X"}},
        ]
        cases.extend({**self.profile, "component_types": value} for value in (
            None, [], {}, {"IPL": ""}, {"IPL": 5}, {"IPL": "A" * 64}, {"TYPO": EU_TYPE},
        ))
        for profile in cases:
            with self.subTest(profile=profile):
                self.write_profile(profile)
                self.assert_refused("INVALID_PROFILE", "INVALID_PROFILE")
                code, result = self.run_engine("diagnostic-state", with_identity=False)
                self.assertEqual((code, result["error"]), (1, "INVALID_PROFILE"), result)

    def test_selector_validates_policy_even_if_its_base_fields_do_not_match(self):
        bad, _ = self.create_profile(
            "bad-profile", {**CONVERTED_TARGET, "factory_variant_id": "99888"}, {"TYPO": EU_TYPE},
        )
        process = self.select()
        self.assertEqual(process.returncode, 1, process.stderr)
        self.assertIn("INVALID_PROFILE bad-profile", process.stderr)
        self.assertFalse(self.receipt.exists())
        code, result = self.run_engine(package=bad)
        self.assertEqual((code, result["error"]), (1, "INVALID_PROFILE"), result)

    def test_misplaced_factory_region_cannot_fall_back_to_legacy(self):
        profile = deepcopy(self.profile)
        profile["factory_region"] = profile["target"].pop("factory_region")
        del profile["component_types"]
        self.write_profile(profile)
        self.assert_refused("INVALID_PROFILE", "INVALID_PROFILE", "target.factory_region")

    def test_rejects_duplicate_component_keys_after_json_unescaping(self):
        profile_path = self.package / "profile.json"
        text = profile_path.read_text()
        profile_path.write_text(text.replace('"VIP1":', r'"V\u0049P1": "duplicate", "VIP1":'))
        self.assert_refused("INVALID_PROFILE", "INVALID_PROFILE")

    def test_metadata_only_accepts_structurally_valid_full_policy_without_identity(self):
        self.identity.unlink()
        code, result = self.run_engine("diagnostic-state", with_identity=False)
        self.assertEqual((code, result["status"]), (0, "NOT_INSTALLED"), result)
