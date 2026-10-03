"""Fetch the pinned NVIDIA DLSS SDK headers + import library into third_party/dlss-sdk/.

ADR-0024. Files come from NVIDIA's official GitHub at one immutable commit and are checked
against SHA-256 values (list taken from the Nexus 2615 developer package lock file).
The SDK is NVIDIA-licensed (third_party/dlss-sdk/LICENSE.txt): never commit it (gitignored).

Usage:  python tools/fetch_dlss_sdk.py [--lock <dependencies.lock.json>]
"""
import argparse
import hashlib
import json
import pathlib
import sys
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
DEST = ROOT / "third_party" / "dlss-sdk"
LOCK = ROOT / "reference" / "prior_art" / "dlss_sdk.lock.json"
REPO_HOST = "https://raw.githubusercontent.com/NVIDIA/DLSS/"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--lock", type=pathlib.Path, default=LOCK)
    args = ap.parse_args()
    lock = json.loads(args.lock.read_text(encoding="utf-8"))
    sdk = next(c for c in lock["components"] if c["name"] == "NVIDIA DLSS SDK")
    failures = 0
    for f in sdk["files"]:
        url, rel, want = f["url"], f["path"], f["sha256"]
        if not url.startswith(REPO_HOST + sdk["revision"] + "/"):
            print(f"refuse (not the pinned NVIDIA commit): {url}")
            failures += 1
            continue
        out = DEST / rel
        if out.exists() and hashlib.sha256(out.read_bytes()).hexdigest() == want:
            print(f"ok (cached) {rel}")
            continue
        data = urllib.request.urlopen(url, timeout=60).read()
        got = hashlib.sha256(data).hexdigest()
        if got != want:
            print(f"HASH MISMATCH {rel}: {got}")
            failures += 1
            continue
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data)
        print(f"ok {rel} ({len(data)} bytes)")
    print("done" if not failures else f"{failures} file(s) failed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
