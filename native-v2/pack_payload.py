#!/usr/bin/env python3
"""Pack SimRacingOverlay payload into a solid LZMA1 SRO2 archive (cross-platform Python stdlib)."""
import argparse
import hashlib
import json
import lzma
import struct
from pathlib import Path


def collect_files(root: Path, staged_runtime: Path, exclude_media: bool) -> list[tuple[Path, str]]:
    entries: list[tuple[Path, str]] = []
    seen: set[str] = set()

    def add(src: Path, rel: str):
        rel_norm = rel.replace("\\", "/")
        if rel_norm in seen:
            return
        if not src.is_file():
            raise FileNotFoundError(f"Required payload file missing: {src}")
        seen.add(rel_norm)
        entries.append((src, rel_norm))

    # 1. Verify pinned LixingComponents web assets via release.json SHA-256
    comp_dir = root / "src" / "vendor" / "lixing-components"
    comp_lock = json.loads((comp_dir / "release.json").read_text(encoding="utf-8"))
    for name, expected_sha in comp_lock["files"].items():
        fp = comp_dir / name
        actual_sha = hashlib.sha256(fp.read_bytes()).hexdigest()
        if actual_sha != expected_sha:
            raise RuntimeError(f"Shared LixingComponents hash mismatch for {name}: {actual_sha} != {expected_sha}")
        add(fp, f"src/vendor/lixing-components/{name}")
    add(comp_dir / "release.json", "src/vendor/lixing-components/release.json")
    if (comp_dir / "LICENSE").is_file():
        add(comp_dir / "LICENSE", "src/vendor/lixing-components/LICENSE")

    # 2. Root web assets (all HTML/JS/CSS/LUA + VERSION + LICENSE; excluding Electron-only desktop-* & test*)
    exclude_root = {
        "Install.ps1", "Install.cmd", "Uninstall.ps1",
        "Start-Overlay.ps1", "Stop-Overlay.ps1",
        "ui-tokens.css", "ui-foundation.css",
        "tray-wheel-icon.js", "wheel-store.js", "component-host.js",
        "fh6-capture.js",
        # Unused legacy algorithm & clock files (keep legacy-chassis-response.js & assets/telemetry-probe.js!)
        "tyre-response.js", "steering-advisor.js", "reserve.js", "grip.js",
        "sampling-clock.js",
    }
    for pattern in ("*.html", "*.js", "*.css", "*.lua", "VERSION", "LICENSE"):
        for src in sorted(root.glob(pattern)):
            if not src.is_file():
                continue
            name = src.name
            if name in exclude_root or name.startswith("desktop-") or name.startswith("test"):
                continue
            add(src, name)

    # 3. Defaults & examples
    for name in ("desktop.json", "layout.json", "settings.json"):
        add(root / "defaults" / name, f"defaults/{name}")
    for rel in (
        "examples/pedal-motion.component.json",
        "examples/component-package/manifest.json",
        "examples/component-package/plugin.js",
    ):
        p = root / rel
        if p.is_file():
            add(p, rel)

    # 4. Assets (optionally excluding wheel.png & support/* QR images for net-size audit)
    for src in sorted((root / "assets").rglob("*")):
        if not src.is_file():
            continue
        rel = src.relative_to(root).as_posix()
        if rel == "assets/layout.json" or "wheel-packs" in src.parts or "modules" in src.parts or "components" in src.parts:
            continue
        if exclude_media and (rel == "assets/wheel.png" or rel.startswith("assets/support/")):
            continue
        add(src, rel)

    # 5. Native runtime binaries (SimRacingVrHost is merged into SimRacingOverlay.exe --vr-host)
    fresh_bins = [
        "SimRacingBridge.exe",
        "OverlayLifecycle.dll",
        "SimRacingHorizonLocalCopy.exe",
        "SimRacingOpenXR.dll",
        "SimRacingOpenXR.json",
    ]
    for name in fresh_bins:
        p = staged_runtime / name
        if p.is_file():
            add(p, f"runtime/{name}")
        else:
            add(root / "runtime" / name, f"runtime/{name}")

    for name in ("SharpDX.dll", "SharpDX.DirectInput.dll"):
        add(root / "runtime" / name, f"runtime/{name}")
    simhub = staged_runtime / "SimRacingOverlay.SimHub.dll"
    if not simhub.is_file():
        simhub = root / "runtime" / "SimRacingOverlay.SimHub.dll"
    if simhub.is_file():
        add(simhub, "runtime/SimRacingOverlay.SimHub.dll")

    return entries


def build_archive(entries: list[tuple[Path, str]], out_file: Path, report_file: Path | None):
    # Group similar file types together so LZMA1 dictionary matches maximize across JS/CSS/HTML and PE binaries
    def sort_key(item: tuple[Path, str]):
        rel = item[1].lower()
        ext = Path(rel).suffix
        group = {".js": 0, ".html": 1, ".css": 2, ".json": 3, ".lua": 4, "": 5,
                 ".dll": 6, ".exe": 7, ".png": 8, ".ico": 9}.get(ext, 10)
        return (group, rel)

    entries = sorted(entries, key=sort_key)
    buf = bytearray()
    buf.extend(struct.pack("<I", len(entries)))
    total_raw = 0
    file_report = []
    for src, rel in entries:
        rel_bytes = rel.encode("utf-8")
        data = src.read_bytes()
        total_raw += len(data)
        buf.extend(struct.pack("<H", len(rel_bytes)))
        buf.extend(rel_bytes)
        buf.extend(struct.pack("<I", len(data)))
        buf.extend(data)
        file_report.append({"path": rel, "bytes": len(data)})

    archive_bytes = bytes(buf)
    sha = hashlib.sha256(archive_bytes).digest()
    compressed = lzma.compress(
        archive_bytes,
        format=lzma.FORMAT_ALONE,
        filters=[{
            "id": lzma.FILTER_LZMA1,
            "dict_size": 1 << 24,
            "lc": 3,
            "lp": 0,
            "pb": 0,
            "mode": lzma.MODE_NORMAL,
            "nice_len": 273,
            "mf": lzma.MF_BT4,
        }],
    )

    header = b"SRO2" + struct.pack("<IQ", 2, len(archive_bytes)) + sha
    out_file.parent.mkdir(parents=True, exist_ok=True)
    out_file.write_bytes(header + compressed)

    print(
        f"Packed {len(entries)} files -> {out_file.name}: "
        f"raw={total_raw/1024:.1f} KB, lzma1={len(compressed)/1024:.1f} KB ({len(header)+len(compressed)} B)"
    )
    if report_file:
        report = {
            "fileCount": len(entries),
            "rawBytes": total_raw,
            "archiveBytes": len(archive_bytes),
            "compressedBytes": len(compressed),
            "totalPayloadBytes": len(header) + len(compressed),
            "sha256": sha.hex(),
            "files": file_report,
        }
        report_file.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", type=Path, required=True)
    ap.add_argument("--staged-runtime", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--report", type=Path, default=None)
    ap.add_argument("--exclude-media", action="store_true")
    args = ap.parse_args()

    entries = collect_files(args.root, args.staged_runtime, args.exclude_media)
    build_archive(entries, args.output, args.report)


if __name__ == "__main__":
    main()
