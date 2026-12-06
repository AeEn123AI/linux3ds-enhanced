#!/usr/bin/env python3
"""Build model-specific synthetic AGB_FIRM wrappers around firm_linux_loader.

Adapted from Igor-Domin/open_agb_firm (GPL-3.0-or-later). Produces:
  - agb_o3ds.firm (for Old 3DS / Old 3DS XL / Old 2DS)
  - agb_n3ds.firm (for New 3DS / New 3DS XL / New 2DS XL)
  - manifest.json (hashes, layout, Luma compatibility metadata)

Nothing in these images writes to NAND or contains Nintendo code; the wrappers
contain only synthetic search patterns required by Luma3DS's patchAgbFirm().
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import struct
import sys
from typing import Any

from wrapper_format import (
    FAKE_CXI_SIZE,
    FIRM_HEADER_SIZE,
    FIRM_LAUNCH_PARAMETER_END,
    FIRM_LAUNCH_PARAMETER_START,
    FIRM_LAUNCH_REQUEST_OFFSET,
    FIRM_SECTION_RECORD_SIZE,
    FIRM_SECTION_TABLE_OFFSET,
    MARKER_P9,
    MARKER_S1,
    MARKER_S2,
    MARKER_S3,
    MODELS,
    NCCH_EXEFS_OFFSET_FIELD,
    NCCH_EXEFS_SIZE_FIELD,
    NCCH_MAGIC_OFFSET,
    SECTION0_DUMMY_ADDRESS,
    SECTION1_COMPAT_SIZE,
    SECTION2_DUMMY_ADDRESS,
    SECTION2_SIZE,
    SECTION3_DECRYPTED_SENTINEL_OFFSET,
    SECTION3_EMBEDDED_ARM9_OFFSET,
    SECTION3_FAKE_CXI_OFFSET,
    SECTION3_PROCESS9_OFFSET,
    SECTION3_PROCESS9_SIZE,
    SECTION3_UNITINFO_PATTERN_OFFSET,
    SUPPORTED_LUMA_RELEASES,
    WRAPPER_ARM9_ENTRY,
    LoaderPayload,
    ModelSpec,
    align_up,
    extract_loader_payload,
    pad_to,
    sha256,
    sha256_hex,
    write_u16,
    write_u32,
)


OUTPUT_NAMES = {
    "o3ds": "agb_o3ds.firm",
    "n3ds": "agb_n3ds.firm",
}


def _put(data: bytearray, offset: int, payload: bytes) -> None:
    end = offset + len(payload)
    if offset < 0 or end > len(data):
        raise ValueError(f"payload at 0x{offset:x}..0x{end:x} exceeds buffer")
    data[offset:end] = payload


def build_arm9_trampoline(
    dest_address: int,
    source_address: int,
    copy_size: int,
    entry_address: int,
) -> bytes:
    """Return a stackless ARM-state word-copy trampoline placed at 0x0801301C.

    Luma enters at 0x0801301C with ARM9 caches and MPU off.

        0x00: ldr   r0, [pc, #32]   ; dest_address literal (+0x28)
        0x04: ldr   r1, [pc, #32]   ; source_address literal (+0x2C)
        0x08: ldr   r2, [pc, #32]   ; word_count literal (+0x30)
        0x0C: ldr   r3, [r1], #4
        0x10: str   r3, [r0], #4
        0x14: subs  r2, r2, #1
        0x18: bne   0x0C
        0x1C: mov   r0, #0          ; argc = 0 (firmlaunch indicator)
        0x20: mov   r1, #0          ; argv = NULL
        0x24: ldr   pc, [pc, #8]    ; entry_address literal (+0x34)
        0x28: .word dest_address
        0x2C: .word source_address
        0x30: .word copy_size / 4
        0x34: .word entry_address
    """
    if copy_size == 0 or copy_size & 3:
        raise ValueError("ARM9 copy size must be nonzero and word-aligned")
    if dest_address & 3 or source_address & 3 or entry_address & 3:
        raise ValueError("ARM9 trampoline addresses must be word-aligned")

    instructions = (
        0xE59F0020,  # ldr r0, [pc, #0x20]  -> 0x00+8+0x20 = 0x28
        0xE59F1020,  # ldr r1, [pc, #0x20]  -> 0x04+8+0x20 = 0x2C
        0xE59F2020,  # ldr r2, [pc, #0x20]  -> 0x08+8+0x20 = 0x30
        0xE4913004,  # ldr r3, [r1], #4
        0xE4803004,  # str r3, [r0], #4
        0xE2522001,  # subs r2, r2, #1
        0x1AFFFFFB,  # bne 0x0C
        0xE3A00000,  # mov r0, #0
        0xE3A01000,  # mov r1, #0
        0xE59FF008,  # ldr pc, [pc, #0x08]  -> 0x24+8+0x08 = 0x34
    )
    literals = (
        dest_address,
        source_address,
        copy_size // 4,
        entry_address,
    )
    return struct.pack("<14I", *(instructions + literals))


def build_section1(payload: LoaderPayload) -> tuple[bytes, int]:
    if not (
        payload.arm11_addr
        <= payload.arm11_entry
        < payload.arm11_addr + len(payload.arm11_data)
    ):
        raise ValueError("ARM11 binary does not contain its entrypoint")

    padded = pad_to(payload.arm11_data, 0x200)
    compat_offset = len(padded)
    compat = bytearray([0xA5] * SECTION1_COMPAT_SIZE)
    _put(compat, 0x80, MARKER_S1)

    # patchLgyK11: TLS descriptor (v13.3.3+) and two extra code patterns (v13.4+).
    write_u32(compat, 0x00, 0xE0100000)
    write_u32(compat, 0x04, 0xFFFFFFFF)
    write_u16(compat, 0x10, 0x481D)
    write_u16(compat, 0x12, 0xB570)
    write_u16(compat, 0x14, 0xDEAD)  # patched to 0x2001 on v13.4+
    write_u16(compat, 0x20, 0xB570)
    write_u16(compat, 0x22, 0x2200)  # patched to 0x4770 on v13.4+

    # patchK11ModuleLoadingLgy: signature starts 2 mod 4 so signature+14 is aligned.
    write_u16(compat, 0x32, 0x06C9)
    write_u16(compat, 0x34, 0x0600)
    old_kip_size = 0x6B8B4567
    write_u32(compat, 0x40, old_kip_size)
    write_u32(compat, 0x44, old_kip_size)

    return padded + bytes(compat), compat_offset


def build_section2() -> bytes:
    compat = bytearray([0x5A] * SECTION2_SIZE)
    _put(compat, 0x80, MARKER_S2)

    write_u32(compat, 0x00, 0x0100021F)
    write_u32(compat, 0x04, 0)
    write_u32(compat, 0x08, 0)
    write_u16(compat, 0x10, 0xDB1F)
    write_u16(compat, 0x12, 0x4915)
    return bytes(compat)


def build_section3(model: ModelSpec, payload: LoaderPayload) -> tuple[bytes, int]:
    padded_arm9 = pad_to(payload.arm9_data, 0x200)
    section_size = align_up(
        SECTION3_EMBEDDED_ARM9_OFFSET + len(padded_arm9), 0x200
    )
    section = bytearray(section_size)
    _put(section, 0x20, MARKER_S3)

    # Optional UnitInfo patch target inside the computed dummy Kernel9 range.
    _put(section, SECTION3_UNITINFO_PATTERN_OFFSET, b"\x01\x10\xA0\x13")

    # kernel9Loader() returns immediately without decrypting when present.
    write_u32(section, SECTION3_DECRYPTED_SENTINEL_OFFSET, 0x47704770)

    # Minimal synthetic CXI (only fields read by Luma's getProcess9Info).
    fake_cxi = SECTION3_FAKE_CXI_OFFSET
    _put(section, fake_cxi + NCCH_MAGIC_OFFSET, b"NCCH")
    write_u32(section, fake_cxi + NCCH_EXEFS_OFFSET_FIELD, 5)
    write_u32(section, fake_cxi + NCCH_EXEFS_SIZE_FIELD, 2)
    write_u32(section, fake_cxi + 0x210, 0x08000000)

    process9 = SECTION3_PROCESS9_OFFSET
    _put(section, process9, MARKER_P9)
    # temp+1 must be halfword-aligned for patchLgySignatureChecks.
    _put(section, process9 + 0x21, b"\x47\xC1\x17\x49")
    _put(section, process9 + 0x40, b"\x00\x00\x01\xEF")

    if process9 + SECTION3_PROCESS9_SIZE > len(section):
        raise ValueError("dummy Process9 slab exceeds section 3")
    if fake_cxi + FAKE_CXI_SIZE > process9:
        raise ValueError("fake CXI overlaps dummy Process9 code")

    source_address = model.section3_address + SECTION3_EMBEDDED_ARM9_OFFSET
    trampoline = build_arm9_trampoline(
        payload.arm9_addr, source_address, len(padded_arm9), payload.arm9_entry
    )
    trampoline_offset = model.trampoline_offset
    if trampoline_offset + len(trampoline) > SECTION3_EMBEDDED_ARM9_OFFSET:
        raise ValueError("ARM9 trampoline overlaps embedded payload")
    _put(section, trampoline_offset, trampoline)
    _put(section, SECTION3_EMBEDDED_ARM9_OFFSET, padded_arm9)

    copied_end = payload.arm9_addr + len(padded_arm9)
    trampoline_address = model.section3_address + trampoline_offset
    if copied_end > trampoline_address:
        raise ValueError(
            f"restored ARM9 image ends at 0x{copied_end:08x}, past trampoline 0x{trampoline_address:08x}"
        )
    if copied_end > source_address:
        raise ValueError("restored ARM9 image would overwrite its embedded source")

    return bytes(section), len(padded_arm9)


def pack_firm(
    model: ModelSpec, payload: LoaderPayload
) -> tuple[bytes, dict[str, Any]]:
    section1, section1_compat_offset = build_section1(payload)
    section2 = build_section2()
    section3, padded_arm9_size = build_section3(model, payload)

    payloads = (b"", section1, section2, section3)
    addresses = (
        SECTION0_DUMMY_ADDRESS,
        payload.arm11_addr,
        SECTION2_DUMMY_ADDRESS,
        model.section3_address,
    )
    copy_methods = (0, 1, 0, 0)

    offsets = [0, FIRM_HEADER_SIZE]
    offsets.append(offsets[-1] + len(section1))
    offsets.append(offsets[-1] + len(section2))
    if any(offset & 0x1FF for offset in offsets[1:]):
        raise AssertionError("internal section offsets are not 0x200-aligned")

    header = bytearray(FIRM_HEADER_SIZE)
    header[:4] = b"FIRM"
    write_u32(header, 0x08, payload.arm11_entry)
    write_u32(header, 0x0C, WRAPPER_ARM9_ENTRY)
    header[0x100:0x200] = bytes([0xAA]) * 0x100

    sections_manifest: list[dict[str, Any]] = []
    for index, sec_data in enumerate(payloads):
        record = FIRM_SECTION_TABLE_OFFSET + index * FIRM_SECTION_RECORD_SIZE
        offset = offsets[index] if index else 0
        digest = sha256(sec_data) if sec_data else bytes(0x20)
        struct.pack_into(
            "<IIII32s",
            header,
            record,
            offset,
            addresses[index],
            len(sec_data),
            copy_methods[index],
            digest,
        )
        sections_manifest.append(
            {
                "index": index,
                "offset": offset,
                "address": addresses[index],
                "size": len(sec_data),
                "copy_method": copy_methods[index],
                "sha256": digest.hex(),
            }
        )

    firm = bytes(header) + section1 + section2 + section3
    metadata = {
        "model": model.name,
        "arm11_addr": payload.arm11_addr,
        "arm11_entry": payload.arm11_entry,
        "arm9_orig_addr": payload.arm9_addr,
        "arm9_orig_entry": payload.arm9_entry,
        "arm9_entry": WRAPPER_ARM9_ENTRY,
        "section1_compat_offset": section1_compat_offset,
        "section3_trampoline_offset": model.trampoline_offset,
        "section3_embedded_arm9_offset": SECTION3_EMBEDDED_ARM9_OFFSET,
        "embedded_arm9_padded_size": padded_arm9_size,
        "sections": sections_manifest,
    }
    return firm, metadata


def build_all(firm_path: Path, output_dir: Path) -> dict[str, Any]:
    firm_bytes = firm_path.read_bytes()
    payload = extract_loader_payload(firm_bytes)
    output_dir.mkdir(parents=True, exist_ok=True)

    manifest: dict[str, Any] = {
        "schema": 1,
        "supported_luma": [
            {"tag": tag, "commit": commit}
            for tag, commit in SUPPORTED_LUMA_RELEASES
        ],
        "launch_abi": {
            "firm_tid_low": 0x00000202,
            "parameter_buffer_size": 0x1000,
            "request_offset": FIRM_LAUNCH_REQUEST_OFFSET,
            "physical_start": FIRM_LAUNCH_PARAMETER_START,
            "physical_end": FIRM_LAUNCH_PARAMETER_END,
        },
        "source_firm": {
            "name": firm_path.name,
            "size": len(firm_bytes),
            "sha256": sha256_hex(firm_bytes),
            "arm9_addr": f"0x{payload.arm9_addr:08x}",
            "arm9_entry": f"0x{payload.arm9_entry:08x}",
            "arm9_size": len(payload.arm9_data),
            "arm9_sha256": sha256_hex(payload.arm9_data),
            "arm11_addr": f"0x{payload.arm11_addr:08x}",
            "arm11_entry": f"0x{payload.arm11_entry:08x}",
            "arm11_size": len(payload.arm11_data),
            "arm11_sha256": sha256_hex(payload.arm11_data),
        },
        "outputs": {},
    }

    for model_name, model in MODELS.items():
        wrapped, metadata = pack_firm(model, payload)
        out_path = output_dir / OUTPUT_NAMES[model_name]
        out_path.write_bytes(wrapped)
        metadata.update(
            {
                "name": out_path.name,
                "size": len(wrapped),
                "sha256": sha256_hex(wrapped),
            }
        )
        manifest["outputs"][model_name] = metadata

    (output_dir / "manifest.json").write_text(
        json.dumps(manifest, indent=2, sort_keys=True) + "\n"
    )
    return manifest


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--firm",
        type=Path,
        required=True,
        help="path to safety-checked linux3ds_enhanced.firm",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        required=True,
        help="output directory for agb_o3ds.firm, agb_n3ds.firm and manifest.json",
    )
    parser.add_argument("--skip-validation", action="store_true")
    args = parser.parse_args(argv)

    try:
        manifest = build_all(args.firm, args.output_dir)
        if not args.skip_validation:
            from validate_agb_wrapper import validate_all_configurations

            payload = extract_loader_payload(args.firm.read_bytes())
            for model_name in MODELS:
                out_path = args.output_dir / OUTPUT_NAMES[model_name]
                validate_all_configurations(out_path.read_bytes(), model_name, payload)
        for model_name in MODELS:
            meta = manifest["outputs"][model_name]
            print(
                f"built {model_name}: {args.output_dir / meta['name']} "
                f"({meta['size']} bytes, sha256 {meta['sha256'][:16]}...)"
            )
    except (OSError, ValueError, AssertionError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
