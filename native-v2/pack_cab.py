import os, glob, subprocess, sys

ROOT = r"C:\Users\12984\Documents\AI\SimRacingOverlay"
OUT = os.path.join(ROOT, "native-v2", "build")
os.makedirs(OUT, exist_ok=True)
ddf_path = os.path.join(OUT, "payload.ddf")

files = []
# Add SimRacingBridge.exe and its small native managed dependencies from installed runtime
rt_dir = r"C:\Users\12984\Documents\AI\Apps\SimRacingOverlay\runtime"
for bin_name in ("SimRacingBridge.exe", "SharpDX.dll", "SharpDX.DirectInput.dll", "OverlayLifecycle.dll"):
    p = os.path.join(rt_dir, bin_name)
    if os.path.exists(p):
        files.append((p, "bin\\" + bin_name))

# Add root web assets (*.html, *.js, *.css, settings.json) excluding desktop-* and test*
for ext in ("*.html", "*.js", "*.css"):
    for p in sorted(glob.glob(os.path.join(ROOT, ext))):
        name = os.path.basename(p)
        if name.startswith("desktop-") or name.startswith("test"):
            continue
        files.append((p, name))

settings_json = os.path.join(ROOT, "settings.json")
if os.path.exists(settings_json):
    files.append((settings_json, "settings.json"))

lines = [
    ".OPTION EXPLICIT",
    f'.Set CabinetNameTemplate=payload.cab',
    f'.Set DiskDirectoryTemplate="{OUT}"',
    ".Set CompressionType=LZX",
    ".Set CompressionMemory=21",
    ".Set Cabinet=on",
    ".Set Compress=on",
    ".Set MaxDiskSize=0",
]
for src, dst in files:
    lines.append(f'"{src}" "{dst}"')

with open(ddf_path, "w", encoding="ascii", errors="ignore") as f:
    f.write("\n".join(lines) + "\n")

print(f"Packing {len(files)} files into payload.cab...")
rc = subprocess.call(["makecab.exe", "/V0", "/F", ddf_path])
sys.exit(rc)
