"""Reproduce the Java overlay's archive layout and compare release references."""
import hashlib
import json
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def file_sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def write_jar(path, layout, members):
    groups = json.loads(layout.read_text(encoding="utf-8"))
    names = [name for group in groups for name in group["members"]]
    if set(members) != set(names) or len(names) != len(set(names)):
        missing = sorted(set(names) - members.keys())
        extra = sorted(members.keys() - set(names))
        duplicates = len(names) - len(set(names))
        raise ValueError(f"JAR inventory mismatch: missing={missing}, extra={extra}, duplicates={duplicates}")
    with ZipFile(path, "x") as archive:
        for group in groups:
            for name in group["members"]:
                info = ZipInfo(name, tuple(group["date_time"]))
                info.compress_type = ZIP_DEFLATED
                info.create_system = 3
                info.external_attr = group["mode"] << 16
                archive.writestr(info, members[name])


def compare_jar(built, reference):
    with ZipFile(built) as actual, ZipFile(reference) as expected:
        names = actual.namelist()
        reference_names = expected.namelist()
        if len(set(reference_names)) != len(reference_names):
            raise ValueError(f"Duplicate JAR members in reference {reference}")
        actual_set = set(names)
        expected_set = set(reference_names)
        unchanged = []
        changed = []
        for name in sorted(actual_set & expected_set):
            (unchanged if actual.read(name) == expected.read(name) else changed).append(name)
    return {
        "reference": str(reference),
        "reference_sha256": file_sha256(reference),
        "whole_file_equal": built.read_bytes() == reference.read_bytes(),
        "member_order_equal": names == reference_names,
        "equal_classes": sum(name.endswith(".class") for name in unchanged),
        "equal_resources": sum(not name.endswith(".class") for name in unchanged),
        "changed_entries": changed,
        "missing_entries": sorted(expected_set - actual_set),
        "extra_entries": sorted(actual_set - expected_set),
    }
