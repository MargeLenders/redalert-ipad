#!/usr/bin/env python3
"""
Extract Command & Conquer: Red Alert expansion discs (Counterstrike & The Aftermath)
from raw Mode 1/2352 .bin images, 2048-byte .iso images, or mounted directories.

Also unpacks:
  - EXPAND.MIX from SETUP/INSTALL/CSTRIKE.RTP (Counterstrike)
  - EXPAND2.MIX, HIRES1.MIX, LORES1.MIX from SETUP/INSTALL/PATCH.RTP (Aftermath)
  - CSTRIKE.PKT and AFTMATH.PKT multiplayer/skirmish mission lists from MAIN.MIX
"""

import argparse
import hashlib
import os
import re
import shutil
import struct
import sys


class IsoImageReader:
    """Reads an ISO9660 filesystem from either a 2048-byte ISO or 2352-byte Mode 1 BIN."""

    def __init__(self, path: str):
        self.path = path
        self.fp = open(path, "rb")
        self.sector_size, self.data_offset = self._detect_geometry()

    def _detect_geometry(self):
        # Check standard 2048-byte ISO9660 PVD at LBA 16
        self.fp.seek(16 * 2048)
        pvd_2048 = self.fp.read(8)
        if pvd_2048[1:6] == b"CD001":
            return 2048, 0

        # Check Mode 1 / 2352-byte BIN PVD at LBA 16 (16-byte sync/header)
        self.fp.seek(16 * 2352 + 16)
        pvd_2352 = self.fp.read(8)
        if pvd_2352[1:6] == b"CD001":
            return 2352, 16

        # Check Mode 2 Form 1 / 2352-byte BIN PVD at LBA 16 (24-byte header)
        self.fp.seek(16 * 2352 + 24)
        pvd_mode2 = self.fp.read(8)
        if pvd_mode2[1:6] == b"CD001":
            return 2352, 24

        raise ValueError(f"Unsupported disc image format (no ISO9660 PVD found): {self.path}")

    def read_sector(self, lba: int) -> bytes:
        self.fp.seek(lba * self.sector_size + self.data_offset)
        return self.fp.read(2048)

    def extract_file(self, lba: int, size: int, dest_path: str):
        os.makedirs(os.path.dirname(dest_path), exist_ok=True)
        rem = size
        cur = lba
        with open(dest_path, "wb") as out:
            while rem > 0:
                chunk = self.read_sector(cur)
                if not chunk:
                    break
                take = min(len(chunk), rem)
                out.write(chunk[:take])
                rem -= take
                cur += 1

    def extract_selected(self, dest_dir: str, include_pred=None):
        pvd = self.read_sector(16)
        root_record = pvd[156:190]
        root_lba = struct.unpack("<I", root_record[2:6])[0]
        root_len = struct.unpack("<I", root_record[10:14])[0]

        def walk_dir(lba: int, length: int, rel_prefix: str = ""):
            data = bytearray()
            sectors = (length + 2047) // 2048
            for s in range(sectors):
                data.extend(self.read_sector(lba + s))
            pos = 0
            while pos < length:
                rec_len = data[pos]
                if rec_len == 0:
                    pos = ((pos // 2048) + 1) * 2048
                    continue
                ext_lba = struct.unpack_from("<I", data, pos + 2)[0]
                ext_len = struct.unpack_from("<I", data, pos + 10)[0]
                flags = data[pos + 25]
                name_len = data[pos + 32]
                name = data[pos + 33 : pos + 33 + name_len].decode("ascii", "ignore")
                if name not in ("\x00", "\x01"):
                    clean_name = name.split(";")[0].rstrip(".")
                    rel_path = f"{rel_prefix}/{clean_name}" if rel_prefix else clean_name
                    is_dir = bool(flags & 2)
                    if is_dir:
                        walk_dir(ext_lba, ext_len, rel_path)
                    else:
                        if include_pred is None or include_pred(rel_path.upper()):
                            target = os.path.join(dest_dir, rel_path)
                            self.extract_file(ext_lba, ext_len, target)
                pos += rec_len

        walk_dir(root_lba, root_len)

    def close(self):
        self.fp.close()


def extract_rtp_add_files(rtp_path: str, wanted_files: set, dest_dirs: list):
    """
    Extracts verbatim ADD records (tag 'A$') from a Pocket Soft RTPatch (.RTP) file.
    Verifies MIX header signatures and SHA-1 digests for digest-enabled MIX files.
    """
    with open(rtp_path, "rb") as f:
        data = f.read()

    # Locate all record boundaries ('A$' or 'A4' followed by 10 zero bytes and 0x01)
    rec_positions = [m.start() for m in re.finditer(rb"A[\x24\x34]\x00{10}\x01", data)]
    # End of records is 2 bytes before EOF (0x00 0x10 terminator)
    rec_positions.append(len(data) - 2)

    extracted = {}
    for i in range(len(rec_positions) - 1):
        pos = rec_positions[i]
        next_pos = rec_positions[i + 1]
        if data[pos : pos + 2] != b"A$":
            continue
        size1, size2 = struct.unpack_from("<II", data, pos + 13)
        name_end = data.find(b"\x00", pos + 21)
        if name_end == -1 or size1 != size2:
            continue
        fname = data[pos + 21 : name_end].decode("ascii", "ignore").upper()
        if fname not in wanted_files:
            continue

        payload_start = next_pos - size1
        payload = data[payload_start:next_pos]
        if len(payload) != size1:
            raise RuntimeError(f"Truncated RTP payload for {fname} in {rtp_path}")

        # Verify Westwood MIX header
        first, second = struct.unpack_from("<hh", payload, 0)
        if first == 0 and (second & 0x01):
            # Has trailing 20-byte SHA-1 digest; verify integrity
            target_digest = payload[-20:]
            matched = False
            for ds in range(84, min(4096, len(payload) - 20), 8):
                if hashlib.sha1(payload[ds:-20]).digest() == target_digest:
                    matched = True
                    break
            if not matched:
                raise RuntimeError(f"SHA-1 digest verification failed for {fname}")

        for d in dest_dirs:
            os.makedirs(d, exist_ok=True)
            out_path = os.path.join(d, fname)
            with open(out_path, "wb") as out:
                out.write(payload)
        extracted[fname] = len(payload)

    missing = wanted_files - set(extracted.keys())
    if missing:
        raise RuntimeError(f"Failed to find {sorted(missing)} in {rtp_path}")
    return extracted


def is_aftermath_mission_name(name: str) -> bool:
    name_up = name.upper()
    if not name_up.startswith("SCM"):
        return False
    if len(name_up) > 5 and name_up[5].isdigit():
        return False
    if len(name_up) > 4 and (not name_up[3].isdigit() or not name_up[4].isdigit()):
        return True
    return False


def is_counterstrike_mission_name(name: str) -> bool:
    name_up = name.upper()
    if not name_up.startswith("SCM"):
        return False
    if is_aftermath_mission_name(name_up):
        return False
    m = re.match(r"^SCM(\d+)", name_up)
    if not m:
        return False
    return int(m.group(1)) > 24


def extract_pkt_files_from_main_mix(main_mix_path: str, kind: str, dest_dirs: list):
    """
    Scans the embedded GENERAL.MIX region inside MAIN.MIX for [Missions] INI blocks
    and writes CSTRIKE.PKT (for Counterstrike) or AFTMATH.PKT (for Aftermath).
    """
    with open(main_mix_path, "rb") as f:
        # GENERAL.MIX sits in the first 25 MB of MAIN.MIX
        data = f.read(25 * 1024 * 1024)

    cs_entries = []
    am_entries = []

    pos = 0
    while True:
        idx = data.find(b"[Missions]\r\n", pos)
        if idx == -1:
            break
        chunk = data[idx : idx + 8192].decode("latin1", "ignore")
        lines = chunk.splitlines()
        for line in lines[1:]:
            s = line.strip()
            if not s or s.startswith(";"):
                continue
            if s.startswith("["):
                break
            if "=" not in s:
                break
            key, val = s.split("=", 1)
            key = key.strip().upper()
            if not re.match(r"^SCM[A-Z0-9]+\.INI$", key):
                break
            if is_aftermath_mission_name(key):
                am_entries.append(f"{key}={val.strip()}")
            elif is_counterstrike_mission_name(key):
                cs_entries.append(f"{key}={val.strip()}")
        pos = idx + 12

    if kind == "counterstrike" and cs_entries:
        content = "[Missions]\r\n" + "\r\n".join(cs_entries) + "\r\n"
        for d in dest_dirs:
            os.makedirs(d, exist_ok=True)
            with open(os.path.join(d, "CSTRIKE.PKT"), "wb") as out:
                out.write(content.encode("latin1"))

    if kind == "aftermath" and am_entries:
        content = "[Missions]\r\n" + "\r\n".join(am_entries) + "\r\n"
        for d in dest_dirs:
            os.makedirs(d, exist_ok=True)
            with open(os.path.join(d, "AFTMATH.PKT"), "wb") as out:
                out.write(content.encode("latin1"))


def resolve_input_source(source_path: str):
    """Returns ('image', file_path) or ('dir', dir_path)."""
    if os.path.isfile(source_path):
        return "image", source_path
    if os.path.isdir(source_path):
        # Check if it's already an extracted disc directory with MAIN.MIX
        for entry in os.listdir(source_path):
            if entry.upper() == "MAIN.MIX":
                return "dir", source_path
        # Otherwise look for a .bin or .iso file inside the directory
        candidates = []
        for entry in sorted(os.listdir(source_path)):
            if entry.lower().endswith((".bin", ".iso")):
                candidates.append(os.path.join(source_path, entry))
        if candidates:
            return "image", candidates[0]
    raise FileNotFoundError(f"Could not find expansion disc image or directory at: {source_path}")


def prepare_expansion(kind: str, source_path: str, asset_root: str):
    mode, resolved = resolve_input_source(source_path)
    target_dir = os.path.join(asset_root, kind)
    target_install = os.path.join(target_dir, "INSTALL")
    allies_install = os.path.join(asset_root, "allies", "INSTALL")

    os.makedirs(target_install, exist_ok=True)
    os.makedirs(allies_install, exist_ok=True)

    wanted_iso_files = {
        "MAIN.MIX",
        "SIZZLE.VQA",
        "SIZZLE.VQP",
        "SIZZLE2.VQA",
        "SIZZLE2.VQP",
        "README.TXT",
        "SETUP/AUD.MIX",
        "SETUP/SETUP.MIX",
        "SETUP/INSTALL/CSTRIKE.RTP",
        "SETUP/INSTALL/PATCH.RTP",
        "SETUP/INSTALL/PATCH.INI",
    }

    if mode == "image":
        reader = IsoImageReader(resolved)
        try:
            reader.extract_selected(
                target_dir,
                include_pred=lambda rel: rel in wanted_iso_files or rel.endswith(".MIX") or rel.endswith(".RTP"),
            )
        finally:
            reader.close()
    else:
        for root, _, files in os.walk(resolved):
            rel_root = os.path.relpath(root, resolved)
            for f in files:
                rel_file = f if rel_root == "." else f"{rel_root}/{f}"
                rel_up = rel_file.replace("\\", "/").upper()
                if rel_up in wanted_iso_files or rel_up.endswith((".MIX", ".RTP", ".PKT", ".INI")):
                    src_file = os.path.join(root, f)
                    dst_file = os.path.join(target_dir, rel_file)
                    os.makedirs(os.path.dirname(dst_file), exist_ok=True)
                    if os.path.abspath(src_file) != os.path.abspath(dst_file):
                        shutil.copy2(src_file, dst_file)

    main_mix = os.path.join(target_dir, "MAIN.MIX")
    if not os.path.isfile(main_mix):
        raise RuntimeError(f"Missing MAIN.MIX after extracting {kind} from {resolved}")

    dest_dirs = [target_install, allies_install]

    if kind == "counterstrike":
        rtp_path = os.path.join(target_dir, "SETUP", "INSTALL", "CSTRIKE.RTP")
        if os.path.isfile(rtp_path):
            extract_rtp_add_files(rtp_path, {"EXPAND.MIX"}, dest_dirs)
        extract_pkt_files_from_main_mix(main_mix, "counterstrike", dest_dirs)
        # Clean up temporary RTP file after unpacking EXPAND.MIX
        shutil.rmtree(os.path.join(target_dir, "SETUP", "INSTALL"), ignore_errors=True)
    elif kind == "aftermath":
        rtp_path = os.path.join(target_dir, "SETUP", "INSTALL", "PATCH.RTP")
        if os.path.isfile(rtp_path):
            extract_rtp_add_files(rtp_path, {"EXPAND2.MIX", "HIRES1.MIX", "LORES1.MIX"}, dest_dirs)
        extract_pkt_files_from_main_mix(main_mix, "aftermath", dest_dirs)
        shutil.rmtree(os.path.join(target_dir, "SETUP", "INSTALL"), ignore_errors=True)

    print(f"Prepared {kind} expansion assets in {target_dir}")


def main():
    parser = argparse.ArgumentParser(description="Extract Red Alert Counterstrike and Aftermath expansion assets.")
    parser.add_argument("--asset-root", required=True, help="Path to assets/redalert directory")
    parser.add_argument("--counterstrike", help="Path to Counterstrike .bin/.iso image or directory")
    parser.add_argument("--aftermath", help="Path to Aftermath .bin/.iso image or directory")
    args = parser.parse_args()

    if args.counterstrike:
        prepare_expansion("counterstrike", args.counterstrike, args.asset_root)
    if args.aftermath:
        prepare_expansion("aftermath", args.aftermath, args.asset_root)


if __name__ == "__main__":
    main()
