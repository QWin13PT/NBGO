"""Build analysis/shader_catalog.json from a create-time hash log.

Does not invent shader roles. Input lines look like:
  ps 70cc55834536d145 bytes=596 unique=1
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

LINE_RE = re.compile(
    r"^ps\s+([0-9a-fA-F]+)\s+bytes=(\d+)(?:\s+unique=\d+)?\s*$"
)


def repo_root() -> Path:
    return Path(__file__).resolve().parent.parent


def parse_log(path: Path, evidence: str) -> list[dict[str, object]]:
    rows: list[dict[str, object]] = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        match = LINE_RE.match(line)
        if not match:
            raise SystemExit(f"Unparsed line in {path}: {raw}")
        rows.append(
            {
                "hash": match.group(1).lower(),
                "stage": "ps",
                "bytecode_bytes": int(match.group(2)),
                "role": None,
                "confidence": None,
                "evidence": evidence,
            }
        )
    return rows


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Seed shader_catalog.json from a PS hash log.")
    parser.add_argument(
        "log",
        nargs="?",
        default=str(repo_root() / "analysis" / "frames" / "mgsvcs_ps_hashes_1.0.15.4.txt"),
        help="Hash log path",
    )
    parser.add_argument(
        "-o",
        "--output",
        default=str(repo_root() / "analysis" / "shader_catalog.json"),
        help="Catalog JSON path",
    )
    parser.add_argument("--build", default="1.0.15.4", help="Game exe version for the catalog")
    args = parser.parse_args(argv)

    log_path = Path(args.log)
    if not log_path.is_file():
        print(f"error: missing {log_path}", file=sys.stderr)
        return 1

    root = repo_root()
    try:
        evidence = log_path.resolve().relative_to(root).as_posix()
    except ValueError:
        evidence = log_path.as_posix()
    rows = parse_log(log_path, evidence)
    shaders = {row["hash"]: {k: v for k, v in row.items() if k != "hash"} for row in rows}
    catalog = {
        "game_build": args.build,
        "hash_algo": "fnv1a64 of CreatePixelShader bytecode",
        "note": "PS roles filled in Phase 2A. Invalidate if STATE.md game version changes.",
        "count": len(shaders),
        "shaders": shaders,
    }
    if Path(args.output).is_file():
        try:
            old = json.loads(Path(args.output).read_text(encoding="utf-8"))
            if "compute_shaders" in old:
                catalog["compute_hash_algo"] = old.get("compute_hash_algo")
                catalog["compute_shaders"] = old["compute_shaders"]
        except json.JSONDecodeError:
            pass
    out = Path(args.output)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(catalog, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {len(shaders)} shaders to {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
