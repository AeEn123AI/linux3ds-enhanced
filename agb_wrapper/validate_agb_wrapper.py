#!/usr/bin/env python3
"""Validate and simulate Luma3DS v13.3.3/v13.4/v13.5 patching of linux3ds AGB wrappers."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path
import struct
import sys

from wrapper_format import (
    EXHEADER_TEXT_ADDRESS_FIELD,
    FAKE_CXI_SIZE,
    FIRM_HEADER_SIZE,
    FIRM_LAUNCH_PARAMETER_END,
    FIRM_LAUNCH_PARAMETER_START,
    FIRM_SECTION_TABLE_OFFSET,
    FIRM_STAGING_ADDRESS,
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
    WRAPPER_ARM9_ENTRY,
    FirmImage,
    LoaderPayload,
    align_up,
    extract_loader_payload,
    find_all,
    find_all_aligned_u16,
    find_all_aligned_u32,
    pad_to,
    parse_firm,
    read_u32,
    sha256,
)
from build_agb_wrapper import build_arm9_trampoline


MAX_EXTERNAL_FIRM_SIZE = 0x400000 + FAKE_CXI_SIZE + 0x200
MIN_EXTERNAL_FIRM_SIZE = FAKE_CXI_SIZE + 0x200 + 1
ALLOWED_DESTINATION_RANGES = (
    (0x08000000, 0x08100000),
    (0x18000000, 0x18600000),
    (0x1FF00000, 0x1FFFFC00),
    (0x20000000, 0x28000000),
)


class ValidationError(ValueError):
    pass


@dataclass(frozen=True)
class PatchWrite:
    offset: int
    size: int
    region: str
    description: str


@dataclass(frozen=True)
class ValidationReport:
    model: str
    luma_profile: str
    show_gba_boot: bool
    unitinfo_patch: bool
    process9_file_offset: int
    kernel9_size: int
    writes: tuple[PatchWrite, ...]


@dataclass(frozen=True)
class StructuralLayout:
    image: FirmImage
    model: str
    arm9_padded: bytes
    arm11_padded: bytes
    section1_compat_file_offset: int
    process9_file_offset: int
    process9_size: int
    kernel9_size: int


def _fail(message: str) -> None:
    raise ValidationError(message)


def _overlaps_inclusive(as_: int, ae: int, bs: int, be: int) -> bool:
    return (as_ <= bs <= ae) or (bs <= as_ <= be)


def _overlaps_half_open(as_: int, ae: int, bs: int, be: int) -> bool:
    return as_ < be and bs < ae


def _inside_allowed_destination(address: int, end: int) -> bool:
    return any(
        address >= start and end <= stop for start, stop in ALLOWED_DESTINATION_RANGES
    )


def _require_unique(matches: list[int], description: str) -> int:
    if len(matches) != 1:
        rendered = ", ".join(f"0x{offset:x}" for offset in matches) or "none"
        _fail(f"{description}: expected exactly one match, found {rendered}")
    return matches[0]


def _validate_luma_check_firm(image: FirmImage) -> None:
    data = image.data
    if len(data) < MIN_EXTERNAL_FIRM_SIZE:
        _fail(
            f"external FIRM is 0x{len(data):x} bytes, below Luma's minimum > 0x{FAKE_CXI_SIZE + 0x200:x}"
        )
    if len(data) > MAX_EXTERNAL_FIRM_SIZE:
        _fail(
            f"external FIRM is 0x{len(data):x} bytes, above Luma's 0x{MAX_EXTERNAL_FIRM_SIZE:x} limit"
        )
    if image.arm9_entry == 0:
        _fail("ARM9 entrypoint is zero")

    luma_size = FIRM_HEADER_SIZE + sum(section.size for section in image.sections)
    if len(data) < luma_size:
        _fail("file is smaller than 0x200 plus declared section sizes")

    arm9_entry_found = False
    arm11_entry_found = image.arm11_entry == 0
    staging_end = FIRM_STAGING_ADDRESS + luma_size
    occupied: list[tuple[int, int, int]] = []

    for index, section in enumerate(image.sections):
        if section.size == 0:
            continue
        if section.offset < FIRM_HEADER_SIZE:
            _fail(f"section {index} starts inside FIRM header")
        if section.address + section.size > 0xFFFFFFFF:
            _fail(f"section {index} destination overflows u32")
        if section.address & 3:
            _fail(f"section {index} destination is not 4-byte aligned")
        if section.offset & 0x1FF or section.size & 0x1FF:
            _fail(f"section {index} source offset/size is not 0x200-aligned")
        if section.end_offset > len(data):
            _fail(f"section {index} extends beyond file")
        if _overlaps_inclusive(
            section.address, section.end_address, FIRM_STAGING_ADDRESS, staging_end
        ):
            _fail(f"section {index} overlaps Luma FIRM staging buffer")
        if not _inside_allowed_destination(section.address, section.end_address):
            _fail(f"section {index} destination 0x{section.address:08x} is outside permitted ranges")
        if sha256(image.section_data(index)) != section.digest:
            _fail(f"section {index} SHA-256 mismatch")

        for oidx, ostart, oend in occupied:
            if _overlaps_half_open(section.offset, section.end_offset, ostart, oend):
                _fail(f"sections {oidx} and {index} overlap in file")
        occupied.append((index, section.offset, section.end_offset))

        if section.address <= image.arm9_entry < section.end_address:
            arm9_entry_found = True
        if section.address <= image.arm11_entry < section.end_address:
            arm11_entry_found = True

    if not arm9_entry_found:
        _fail("ARM9 entrypoint is not inside a nonempty section")
    if not arm11_entry_found:
        _fail("ARM11 entrypoint is not inside a nonempty section")


def validate_structure(
    data: bytes, model_name: str, payload: LoaderPayload
) -> StructuralLayout:
    if model_name not in MODELS:
        _fail(f"unsupported model {model_name!r}")
    try:
        image = parse_firm(data)
    except ValueError as exc:
        raise ValidationError(str(exc)) from exc
    model = MODELS[model_name]

    _validate_luma_check_firm(image)
    if len(data) != FIRM_HEADER_SIZE + sum(s.size for s in image.sections):
        _fail("wrapper has trailing data or non-contiguous size accounting")
    if image.arm11_entry != payload.arm11_entry:
        _fail(f"unexpected ARM11 entrypoint 0x{image.arm11_entry:08x}")
    if image.arm9_entry != WRAPPER_ARM9_ENTRY:
        _fail(f"unexpected ARM9 entrypoint 0x{image.arm9_entry:08x}")

    section0, section1, section2, section3 = image.sections
    for index, section in enumerate(image.sections):
        if section.size and _overlaps_half_open(
            section.address,
            section.end_address,
            FIRM_LAUNCH_PARAMETER_START,
            FIRM_LAUNCH_PARAMETER_END,
        ):
            _fail(f"section {index} overwrites the FIRM launch parameter page")

    if section0.size != 0 or section0.offset != 0:
        _fail("section 0 must be empty")
    if section0.address != SECTION0_DUMMY_ADDRESS:
        _fail("section 0 does not use dummy address")
    if section1.offset != FIRM_HEADER_SIZE:
        _fail("section 1 does not start at 0x200")
    if section2.offset != section1.end_offset or section3.offset != section2.end_offset:
        _fail("sections are not contiguous")
    if section1.address != payload.arm11_addr:
        _fail("section 1 address does not match loader ARM11 address")
    if section2.address != SECTION2_DUMMY_ADDRESS or section2.size != SECTION2_SIZE:
        _fail("section 2 dummy compatibility pad has unexpected address/size")
    if section3.address != model.section3_address:
        _fail(f"section 3 address 0x{section3.address:08x} fails {model_name} gate")

    arm11_padded = pad_to(payload.arm11_data, 0x200)
    if section1.size != len(arm11_padded) + SECTION1_COMPAT_SIZE:
        _fail("section 1 size mismatch")
    sec1_data = image.section_data(1)
    if sec1_data[: len(payload.arm11_data)] != payload.arm11_data:
        _fail("section 1 ARM11 binary mismatch")
    if any(sec1_data[len(payload.arm11_data) : len(arm11_padded)]):
        _fail("section 1 ARM11 alignment padding is non-zero")
    if sec1_data[len(arm11_padded) + 0x80 : len(arm11_padded) + 0x80 + len(MARKER_S1)] != MARKER_S1:
        _fail("section 1 missing ownership marker")

    sec2_data = image.section_data(2)
    if sec2_data[0x80 : 0x80 + len(MARKER_S2)] != MARKER_S2:
        _fail("section 2 missing ownership marker")

    arm9_padded = pad_to(payload.arm9_data, 0x200)
    expected_s3 = align_up(SECTION3_EMBEDDED_ARM9_OFFSET + len(arm9_padded), 0x200)
    if section3.size != expected_s3:
        _fail("section 3 size mismatch")
    sec3_data = image.section_data(3)
    if sec3_data[0x20 : 0x20 + len(MARKER_S3)] != MARKER_S3:
        _fail("section 3 missing ownership marker")
    embedded = sec3_data[
        SECTION3_EMBEDDED_ARM9_OFFSET : SECTION3_EMBEDDED_ARM9_OFFSET + len(arm9_padded)
    ]
    if embedded != arm9_padded:
        _fail("section 3 embedded ARM9 binary mismatch")

    if read_u32(sec3_data, SECTION3_DECRYPTED_SENTINEL_OFFSET) not in (
        0x47704770,
        0xB0862000,
    ):
        _fail("section 3 missing kernel9Loader decrypted sentinel")

    ncch_matches = find_all(sec3_data, b"NCCH", 0, len(sec3_data))
    if not ncch_matches or ncch_matches[0] != SECTION3_FAKE_CXI_OFFSET + NCCH_MAGIC_OFFSET:
        _fail("getProcess9Info would not select synthetic CXI")
    fake_cxi = ncch_matches[0] - NCCH_MAGIC_OFFSET
    exefs_offset = read_u32(sec3_data, fake_cxi + NCCH_EXEFS_OFFSET_FIELD)
    exefs_size = read_u32(sec3_data, fake_cxi + NCCH_EXEFS_SIZE_FIELD)
    if exefs_size <= 1:
        _fail("fake NCCH ExeFS size underflows")
    process9_rel = fake_cxi + (exefs_offset + 1) * 0x200
    process9_size = (exefs_size - 1) * 0x200
    if process9_rel != SECTION3_PROCESS9_OFFSET or process9_size != SECTION3_PROCESS9_SIZE:
        _fail("fake NCCH resolves to unexpected Process9 slab")
    if read_u32(sec3_data, fake_cxi + EXHEADER_TEXT_ADDRESS_FIELD) != 0x08000000:
        _fail("unexpected fake Process9 text address")

    kernel9_size = process9_rel - FAKE_CXI_SIZE - 0x200
    if kernel9_size <= 0 or SECTION3_UNITINFO_PATTERN_OFFSET + 4 > kernel9_size:
        _fail("UnitInfo pattern outside computed Kernel9 range")

    source_addr = section3.address + SECTION3_EMBEDDED_ARM9_OFFSET
    expected_tramp = build_arm9_trampoline(
        payload.arm9_addr, source_addr, len(arm9_padded), payload.arm9_entry
    )
    toff = model.trampoline_offset
    if sec3_data[toff : toff + len(expected_tramp)] != expected_tramp:
        _fail("ARM9 trampoline bytes/literals mismatch")
    if section3.address + toff != WRAPPER_ARM9_ENTRY:
        _fail("trampoline is not at 0x0801301C")

    copied_end = payload.arm9_addr + len(arm9_padded)
    if copied_end > WRAPPER_ARM9_ENTRY or copied_end > source_addr:
        _fail("trampoline copy would overwrite itself or source payload")
    if _overlaps_half_open(
        payload.arm9_addr, copied_end, FIRM_LAUNCH_PARAMETER_START, FIRM_LAUNCH_PARAMETER_END
    ):
        _fail("trampoline restore overlaps FIRM launch parameter page")

    return StructuralLayout(
        image=image,
        model=model_name,
        arm9_padded=arm9_padded,
        arm11_padded=arm11_padded,
        section1_compat_file_offset=section1.offset + len(arm11_padded),
        process9_file_offset=section3.offset + process9_rel,
        process9_size=process9_size,
        kernel9_size=kernel9_size,
    )


class PatchSimulator:
    def __init__(self, layout: StructuralLayout):
        self.data = bytearray(layout.image.data)
        s1 = layout.image.sections[1]
        s2 = layout.image.sections[2]
        s3 = layout.image.sections[3]
        self.allowed_regions = (
            ("FIRM ARM9 entry field", 0x0C, 0x10),
            ("FIRM section-0 size field", FIRM_SECTION_TABLE_OFFSET + 8, FIRM_SECTION_TABLE_OFFSET + 12),
            ("section-1 compat pad", layout.section1_compat_file_offset, s1.end_offset),
            ("section-2 compat pad", s2.offset, s2.end_offset),
            ("section-3 UnitInfo word", s3.offset + SECTION3_UNITINFO_PATTERN_OFFSET, s3.offset + SECTION3_UNITINFO_PATTERN_OFFSET + 4),
            ("section-3 Process9 pad", layout.process9_file_offset, layout.process9_file_offset + layout.process9_size),
        )
        self.writes: list[PatchWrite] = []

    def _region_for(self, offset: int, size: int) -> str:
        end = offset + size
        for name, start, stop in self.allowed_regions:
            if offset >= start and end <= stop:
                return name
        _fail(f"simulated Luma write 0x{offset:x}..0x{end:x} escapes compatibility pads")
        raise AssertionError("unreachable")

    def write_bytes(self, offset: int, payload: bytes, desc: str) -> None:
        region = self._region_for(offset, len(payload))
        self.data[offset : offset + len(payload)] = payload
        self.writes.append(PatchWrite(offset, len(payload), region, desc))

    def write_u16(self, offset: int, value: int, desc: str) -> None:
        self.write_bytes(offset, struct.pack("<H", value & 0xFFFF), desc)

    def write_u32(self, offset: int, value: int, desc: str) -> None:
        self.write_bytes(offset, struct.pack("<I", value & 0xFFFFFFFF), desc)


def simulate_patch_agb_firm(
    layout: StructuralLayout,
    luma_profile: str,
    show_gba_boot: bool,
    unitinfo_patch: bool,
) -> ValidationReport:
    if luma_profile not in ("v13.3.3", "v13.4/v13.5"):
        _fail(f"unknown Luma profile {luma_profile!r}")
    sim = PatchSimulator(layout)
    _, s1, s2, s3 = layout.image.sections

    if layout.model == "n3ds":
        sentinel = read_u32(sim.data, s3.offset + SECTION3_DECRYPTED_SENTINEL_OFFSET)
        if sentinel not in (0x47704770, 0xB0862000):
            _fail("kernel9Loader would attempt decryption")
        sim.write_u32(0x0C, WRAPPER_ARM9_ENTRY, "forced N3DS ARM9 entry")

    p9_start = layout.process9_file_offset
    p9_end = p9_start + layout.process9_size

    sig = _require_unique(
        find_all(sim.data, b"\x47\xC1\x17\x49", p9_start, p9_end),
        "patchLgySignatureChecks",
    )
    sim.write_u16(sig + 1, 0x2000, "sigcheck mov")
    sim.write_u16(sig + 3, 0xB04E, "sigcheck stack")
    sim.write_u16(sig + 5, 0xBD70, "sigcheck pop")

    if show_gba_boot:
        splash = _require_unique(
            find_all(sim.data, b"\x00\x00\x01\xEF", p9_start, p9_end),
            "patchAgbBootSplash",
        )
        sim.write_bytes(splash + 2, b"\x26", "splash SWI")

    # patchLgyK11 (common to v13.3.3, v13.4, v13.5)
    tls = _require_unique(
        find_all_aligned_u32(sim.data, 0xE0100000, s1.offset, s1.end_offset),
        "patchLgyK11 TLS descriptor",
    )
    desc_val = (read_u32(sim.data, tls + 4) & ~0x231) | 0x030
    sim.write_u32(tls + 4, desc_val, "TLS permissions")

    uexc = _require_unique(
        find_all_aligned_u32(sim.data, 0x0100021F, s2.offset, s2.end_offset),
        "patchLgyK11 user-exception pointers",
    )
    sim.write_u32(uexc + 4, 0xFFFF0F00, "exception ptr 1")
    sim.write_u32(uexc + 8, 0xFFFF0F04, "exception ptr 2")

    disp = _require_unique(
        find_all_aligned_u16(sim.data, (0xDB1F, 0x4915), s2.offset, s2.end_offset),
        "patchLgyK11 dispatch check",
    )
    sim.write_u16(disp, 0xE01A, "dispatch bypass")

    # Extra patchLgyK11 patterns introduced in Luma v13.4 (unchanged in v13.5)
    if luma_profile == "v13.4/v13.5":
        panic = _require_unique(
            find_all_aligned_u16(sim.data, (0x481D, 0xB570), s1.offset, s1.end_offset),
            "patchLgyK11 kernelpanic",
        )
        sim.write_u16(panic + 4, 0x2001, "kernelpanic devunit bypass")

        alloc = _require_unique(
            find_all_aligned_u16(sim.data, (0xB570, 0x2200), s1.offset, s1.end_offset),
            "patchLgyK11 config-page alloc",
        )
        sim.write_u16(alloc, 0x4770, "alloc early return")

    if unitinfo_patch:
        ui = _require_unique(
            find_all(sim.data, b"\x01\x10\xA0\x13", s3.offset, s3.offset + layout.kernel9_size),
            "patchUnitInfoValueSet",
        )
        sim.write_bytes(ui, b"\x01", "unitinfo retail value")
        sim.write_bytes(ui + 3, b"\xE3", "unitinfo opcode")

    # mergeSection0(AGB_FIRM, 0, true) -> patchK11ModuleLoadingLgy
    mcopy = _require_unique(
        find_all_aligned_u16(sim.data, (0x06C9, 0x0600), s1.offset, s1.end_offset),
        "patchK11ModuleLoadingLgy",
    )
    old_sz_off = mcopy + 14
    if old_sz_off & 3:
        _fail("patchK11ModuleLoadingLgy old-size field is unaligned")
    old_kip_sz = read_u32(sim.data, old_sz_off)
    sim.write_u32(old_sz_off, 0, "first KIP size = 0")
    dup = _require_unique(
        find_all_aligned_u32(sim.data, old_kip_sz, old_sz_off + 4, s1.end_offset),
        "patchK11ModuleLoadingLgy duplicate old-size",
    )
    sim.write_u32(dup, 0, "second KIP size = 0")
    sim.write_u32(FIRM_SECTION_TABLE_OFFSET + 8, 0, "clear section-0 size")

    return ValidationReport(
        model=layout.model,
        luma_profile=luma_profile,
        show_gba_boot=show_gba_boot,
        unitinfo_patch=unitinfo_patch,
        process9_file_offset=p9_start,
        kernel9_size=layout.kernel9_size,
        writes=tuple(sim.writes),
    )


def validate_all_configurations(
    data: bytes, model_name: str, payload: LoaderPayload
) -> tuple[ValidationReport, ...]:
    layout = validate_structure(data, model_name, payload)
    reports: list[ValidationReport] = []
    for profile in ("v13.3.3", "v13.4/v13.5"):
        for show_gba_boot in (False, True):
            for unitinfo_patch in (False, True):
                reports.append(
                    simulate_patch_agb_firm(layout, profile, show_gba_boot, unitinfo_patch)
                )
    return tuple(reports)


def infer_model(data: bytes) -> str:
    image = parse_firm(data)
    addr = image.sections[3].address
    matches = [name for name, m in MODELS.items() if m.section3_address == addr]
    if len(matches) != 1:
        _fail(f"cannot infer model from section-3 address 0x{addr:08x}")
    return matches[0]


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firm", type=Path, required=True, help="source linux3ds_enhanced.firm")
    parser.add_argument("--model", choices=sorted(MODELS))
    parser.add_argument("wrappers", type=Path, nargs="+")
    args = parser.parse_args(argv)
    try:
        payload = extract_loader_payload(args.firm.read_bytes())
        for wpath in args.wrappers:
            data = wpath.read_bytes()
            model = args.model or infer_model(data)
            reports = validate_all_configurations(data, model, payload)
            counts = "/".join(str(c) for c in sorted({len(r.writes) for r in reports}))
            print(
                f"valid {model}: {wpath.name} ({len(reports)} Luma v13.3.3/v13.4/v13.5 "
                f"config combinations, {counts} writes, params 0x20000000..0x20000fff preserved)"
            )
    except (OSError, ValidationError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
