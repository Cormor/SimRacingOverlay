#!/usr/bin/env python3
"""Deterministic guard verifying the bundled Electron binary is branded to SimRacingOverlay."""
from pathlib import Path
import ctypes
import json
import sys

EXPECTED_EXE = 'SimRacingOverlay.exe'
EXPECTED_PRODUCT = 'SimRacingOverlay'
EXPECTED_DESCRIPTION = 'SimRacingOverlay'
EXPECTED_INTERNAL = 'SimRacingOverlay'
EXPECTED_COMPANY = '\u783a\u884c'
LEGACY_FILES = {'electron.exe', 'electron_wer.dll'}


def _read_win32_version_strings(exe_path: Path) -> dict[str, str]:
    version_dll = ctypes.WinDLL('version', use_last_error=True)
    version_dll.GetFileVersionInfoSizeW.argtypes = [ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_uint)]
    version_dll.GetFileVersionInfoSizeW.restype = ctypes.c_uint
    version_dll.GetFileVersionInfoW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p]
    version_dll.GetFileVersionInfoW.restype = ctypes.c_int
    version_dll.VerQueryValueW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(ctypes.c_uint)]
    version_dll.VerQueryValueW.restype = ctypes.c_int

    path_str = str(exe_path.resolve())
    handle = ctypes.c_uint(0)
    size = version_dll.GetFileVersionInfoSizeW(path_str, ctypes.byref(handle))
    if size == 0:
        raise RuntimeError(f'Missing PE version info on {exe_path}')
    buf = ctypes.create_string_buffer(size)
    if not version_dll.GetFileVersionInfoW(path_str, 0, size, buf):
        raise RuntimeError(f'Failed to read PE version info on {exe_path}')
    ptr = ctypes.c_void_p()
    length = ctypes.c_uint()
    lang_codepage = '040904b0'
    if version_dll.VerQueryValueW(buf, r'\VarFileInfo\Translation', ctypes.byref(ptr), ctypes.byref(length)) and length.value >= 4:
        lang, codepage = ctypes.cast(ptr, ctypes.POINTER(ctypes.c_ushort * 2)).contents
        lang_codepage = f'{lang:04x}{codepage:04x}'
    result: dict[str, str] = {}
    for field in ('FileDescription', 'ProductName', 'OriginalFilename', 'InternalName', 'CompanyName', 'FileVersion', 'ProductVersion'):
        sub = f'\\StringFileInfo\\{lang_codepage}\\{field}'
        p = ctypes.c_void_p()
        n = ctypes.c_uint()
        if version_dll.VerQueryValueW(buf, sub, ctypes.byref(p), ctypes.byref(n)) and n.value > 0:
            result[field] = ctypes.wstring_at(p, n.value).rstrip('\x00')
    return result


def _read_pe_version_utf16_fallback(exe_path: Path) -> dict[str, str]:
    data = exe_path.read_bytes()
    marker = 'VS_VERSION_INFO\0'.encode('utf-16-le')
    pos = data.rfind(marker)
    if pos < 6:
        raise RuntimeError(f'Missing VS_VERSION_INFO resource in {exe_path}')
    block_start = pos - 6
    block_len = int.from_bytes(data[block_start:block_start + 2], 'little')
    window = data[block_start:block_start + max(block_len, 4096)]
    result: dict[str, str] = {}
    for field in ('FileDescription', 'ProductName', 'OriginalFilename', 'InternalName', 'CompanyName', 'FileVersion', 'ProductVersion'):
        key = (field + '\0').encode('utf-16-le')
        idx = window.find(key)
        if idx < 6:
            continue
        entry_start = idx - 6
        val_wchars = int.from_bytes(window[entry_start + 2:entry_start + 4], 'little')
        val_start = idx + len(key)
        # Align relative to VS_VERSION_INFO block start (4-byte DWORD boundary).
        rem = val_start & 3
        if rem:
            val_start += 4 - rem
        if val_wchars == 0:
            result[field] = ''
            continue
        raw = window[val_start:val_start + val_wchars * 2]
        result[field] = raw.decode('utf-16-le', errors='replace').rstrip('\x00')
    return result


def verify_electron_runtime(electron_dir: Path, expected_version: str | None = None) -> dict[str, str]:
    electron_dir = Path(electron_dir)
    if not electron_dir.is_dir():
        raise RuntimeError(f'Electron runtime directory not found: {electron_dir}')
    for entry in electron_dir.iterdir():
        if entry.name.lower() in LEGACY_FILES:
            raise RuntimeError(f'Unbranded legacy Electron binary must not be packaged: {entry}')
    target = electron_dir / EXPECTED_EXE
    if not target.is_file():
        raise RuntimeError(f'Branded Electron executable missing: {target}. Run tools/build.ps1 or tools/rebrand-electron.ps1 first.')
    info = _read_win32_version_strings(target) if sys.platform == 'win32' else _read_pe_version_utf16_fallback(target)
    if info.get('FileDescription') != EXPECTED_DESCRIPTION:
        raise RuntimeError(f'Invalid PE FileDescription on {target}: {info.get("FileDescription")!r} (expected {EXPECTED_DESCRIPTION!r})')
    if info.get('ProductName') != EXPECTED_PRODUCT:
        raise RuntimeError(f'Invalid PE ProductName on {target}: {info.get("ProductName")!r} (expected {EXPECTED_PRODUCT!r})')
    if info.get('CompanyName') != EXPECTED_COMPANY:
        raise RuntimeError(f'Invalid PE CompanyName on {target}: {info.get("CompanyName")!r} (expected {EXPECTED_COMPANY!r})')
    if info.get('OriginalFilename', '').lower() != EXPECTED_EXE.lower():
        raise RuntimeError(f'Invalid PE OriginalFilename on {target}: {info.get("OriginalFilename")!r} (expected {EXPECTED_EXE!r})')
    if info.get('InternalName') != EXPECTED_INTERNAL:
        raise RuntimeError(f'Invalid PE InternalName on {target}: {info.get("InternalName")!r} (expected {EXPECTED_INTERNAL!r})')
    if expected_version and info.get('FileVersion') != expected_version:
        raise RuntimeError(f'PE FileVersion mismatch on {target}: {info.get("FileVersion")!r} (expected {expected_version!r})')
    if expected_version and info.get('ProductVersion') != expected_version:
        raise RuntimeError(f'PE ProductVersion mismatch on {target}: {info.get("ProductVersion")!r} (expected {expected_version!r})')
    return info


if __name__ == '__main__':
    root = Path(__file__).resolve().parents[1]
    target_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else root / 'runtime' / 'electron'
    ver = (root / 'VERSION').read_text(encoding='utf-8').strip() if (root / 'VERSION').exists() else None
    print(json.dumps(verify_electron_runtime(target_dir, ver), ensure_ascii=True))
