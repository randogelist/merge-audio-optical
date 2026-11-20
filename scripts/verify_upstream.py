#!/usr/bin/env python3
"""Verify pinned engines; optionally restore proven checkout-only CRLF changes.

Default verification is read-only. No engine code is ever imported or executed.
"""

import argparse
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import sys


PINS = {
    "vendor/audio": ("randogelist/Audio_Engine", "cfefe233bc41c207857f121ff17e72239c54434d"),
    "vendor/optical": ("randogelist/CCD-CACHE-RAM-PCIE-GPU", "59edfd424297730f912c64d6e4f8a63e40c9b35f"),
}


def blob_sha(data):
    return hashlib.sha1(b"blob " + str(len(data)).encode("ascii") + b"\0" + data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--restore-line-endings", action="store_true",
                        help="restore CRLF checkout conversion only when the exact pinned blob hash proves it")
    options = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    manifest = json.loads((root / "upstream-lock.json").read_text(encoding="utf-8"))
    if manifest.get("format") != 1 or not isinstance(manifest.get("files"), list):
        raise ValueError("Unsupported or incomplete upstream-lock.json")
    expected = set()
    counts = {prefix: 0 for prefix in PINS}
    errors = []
    for entry in manifest["files"]:
        path = entry["path"]
        parts = PurePosixPath(path)
        if parts.is_absolute() or ".." in parts.parts or "\\" in path:
            raise ValueError(f"Invalid locked path: {path!r}")
        prefix = "/".join(parts.parts[:2])
        if prefix not in PINS or path in expected or len(parts.parts) < 3:
            raise ValueError(f"Unexpected or repeated locked path: {path!r}")
        if (entry["repository"], entry["commit"]) != PINS[prefix]:
            raise ValueError(f"Pinned upstream identity differs: {path}")
        if entry["upstream_path"] != "/".join(parts.parts[2:]):
            raise ValueError(f"Upstream path differs: {path}")
        if not re.fullmatch(r"[0-9a-f]{40}", entry["sha"]):
            raise ValueError(f"Invalid Git blob SHA: {path}")
        expected.add(path)
        counts[prefix] += 1
        source = root / path
        if any(parent.is_symlink() for parent in (source, *source.parents)):
            errors.append(f"SYMLINK {path}")
            continue
        if not source.is_file():
            errors.append(f"MISSING {path}")
            continue
        data = source.read_bytes()
        actual = blob_sha(data)
        if actual != entry["sha"] and options.restore_line_endings:
            # The upstream .gitattributes requests CRLF for .cmd even though
            # its committed blob is LF. Only restore bytes with the exact
            # original hash; genuine edits are never silently overwritten.
            original = data.replace(b"\r\n", b"\n")
            if original != data and blob_sha(original) == entry["sha"]:
                source.write_bytes(original)
                actual = entry["sha"]
                print(f"RESTORED_CHECKOUT_EOL={path}")
        if actual != entry["sha"]:
            errors.append(f"MODIFIED {path}: expected {entry['sha']}, got {actual}")

    if not all(counts.values()):
        raise ValueError("Both pinned engines must have locked files")
    vendor = root / "vendor"
    actual_files = set()
    for path in vendor.rglob("*"):
        relative = path.relative_to(root).as_posix()
        if path.is_symlink():
            errors.append(f"SYMLINK {relative}")
        elif path.is_file():
            actual_files.add(relative)
    errors.extend(f"UNLOCKED {path}" for path in sorted(actual_files - expected))
    if errors:
        for error in errors:
            print(error, file=sys.stderr)
        print("UPSTREAM_INTEGRITY=FAIL", file=sys.stderr)
        return 1
    print(f"UPSTREAM_INTEGRITY=PASS FILES={len(expected)} BYTE_IDENTICAL=yes")
    for prefix, count in counts.items():
        repository, commit = PINS[prefix]
        print(f"ENGINE={repository} COMMIT={commit} FILES={count}")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (KeyError, OSError, TypeError, ValueError) as exc:
        print(f"UPSTREAM_INTEGRITY=FAIL ERROR={exc}", file=sys.stderr)
        sys.exit(1)
