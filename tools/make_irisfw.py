#!/usr/bin/env python3
"""Build an unsigned ESP-Mosaico IDEA system-update bundle (.irisfw).

The bundle follows the official product contract (mosaico-retained-test-2m-v2):
partition table at 0x8000, a single application component written to main_app
at 0x210000, no bootloader or recovery images. The actual archive is produced
by the installed esp_iris component tool so the manifest/zip format matches
what mosaico.ai / Vibe Mode expect.
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import json
import shutil
import subprocess
import sys
from pathlib import Path

PARTITION_TABLE_OFFSET = 0x8000
PARTITION_TABLE_REGION_BYTES = 4096
FLASH_SIZE = 16 * 1024 * 1024
MINIMUM_RECOVERY_VERSION = "0.3.0"
CHIP_ID = 0x20

IMMUTABLE_LAYOUT = {
    "otadata": ("data", "ota", 0x9000, 0x2000, ""),
    "phy_init": ("data", "phy", 0xB000, 0x1000, ""),
    "sysmeta": ("data", "nvs", 0xC000, 0x14000, ""),
    "vibe_mode": ("app", "test", 0x20000, 0x1C0000, ""),
    "coredump": ("data", "coredump", 0x1E0000, 0x20000, ""),
}


def parse_int(value: str) -> int:
    value = value.strip()
    if value.upper().endswith("K"):
        return int(value[:-1].strip(), 0) * 1024
    return int(value, 0)


def read_layout(path: Path) -> dict[str, tuple[str, str, int, int, str]]:
    rows = {}
    with path.open(encoding="utf-8", newline="") as handle:
        reader = csv.reader(line for line in handle if not line.lstrip().startswith("#"))
        for row in reader:
            if not row or not row[0].strip():
                continue
            if len(row) < 5:
                raise ValueError(f"invalid partition row: {row!r}")
            name = row[0].strip()
            if name in rows:
                raise ValueError(f"duplicate partition name: {name}")
            rows[name] = (
                row[1].strip().lower(),
                row[2].strip().lower(),
                parse_int(row[3]),
                parse_int(row[4]),
                row[5].strip().lower() if len(row) > 5 else "",
            )
    return rows


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project-dir", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--release", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--partition-table", type=Path)
    parser.add_argument("--application", type=Path)
    parser.add_argument("--esp-iris-tools", type=Path)
    args = parser.parse_args()

    project_dir = args.project_dir.resolve()
    build_dir = args.build_dir.resolve()
    partition_table = (args.partition_table or build_dir / "partition_table" / "partition-table.bin").resolve()
    application = (args.application or build_dir / "espdroid.bin").resolve()
    tools_dir = (args.esp_iris_tools or project_dir / "managed_components" / "espressif__esp_iris" / "tools").resolve()
    bundle_tool = tools_dir / "system_update_bundle.py"

    layout = read_layout(project_dir / "partitions.csv")
    for name, expected in IMMUTABLE_LAYOUT.items():
        if layout.get(name) != expected:
            raise ValueError(f"unexpected {name} layout: {layout.get(name)!r}, expected {expected!r}")
    app_part = layout.get("main_app")
    if not app_part or app_part[:3] != ("app", "ota_0", 0x210000) or app_part[4]:
        raise ValueError(f"main_app must be a writable app/ota_0 partition at 0x210000: {app_part!r}")

    if not partition_table.is_file() or partition_table.stat().st_size == 0:
        raise ValueError(f"partition table image is missing: {partition_table}")
    if partition_table.stat().st_size > PARTITION_TABLE_REGION_BYTES:
        raise ValueError("partition table image exceeds its 4 KiB sector")
    if not application.is_file() or application.stat().st_size == 0:
        raise ValueError(f"application image is missing: {application}")
    if application.stat().st_size > app_part[3]:
        raise ValueError(f"application image is too large for main_app: {application.stat().st_size} > {app_part[3]}")
    if not bundle_tool.is_file():
        raise ValueError(f"esp_iris bundle tool not found: {bundle_tool}")

    layout_bytes = partition_table.read_bytes().ljust(PARTITION_TABLE_REGION_BYTES, b"\xff")
    stage_dir = build_dir / "system-update"
    if stage_dir.exists():
        shutil.rmtree(stage_dir)
    stage_dir.mkdir(parents=True)
    shutil.copyfile(partition_table, stage_dir / "partition-table.bin")
    shutil.copyfile(application, stage_dir / "ota_0.bin")

    manifest = {
        "schema": "esp-iris-system-update/0.2",
        "release": args.release,
        "minimum_recovery_version": MINIMUM_RECOVERY_VERSION,
        "target": {"chip_id": CHIP_ID, "flash_size": FLASH_SIZE},
        "target_layout_sha256": hashlib.sha256(layout_bytes).hexdigest(),
        "components": [
            {"id": 1, "kind": "partition_table", "target_offset": PARTITION_TABLE_OFFSET, "file": "partition-table.bin"},
            {"id": 2, "kind": "application", "target_offset": app_part[2], "file": "ota_0.bin"},
        ],
    }
    manifest_path = stage_dir / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    command = [
        sys.executable,
        str(bundle_tool),
        str(manifest_path),
        "--component-root",
        str(stage_dir),
        "--target-layout",
        str(partition_table),
        "--output",
        str(args.output),
    ]
    subprocess.run(command, check=True)
    print(f"IDEA bundle ready: {args.output}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"make_irisfw: {error}", file=sys.stderr)
        raise SystemExit(1)
