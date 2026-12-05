#!/usr/bin/env python3
"""Shared binary-format definitions for the synthetic linux3ds AGB_FIRM wrapper.

Adapted from Igor-Domin/open_agb_firm's home-menu AGB_FIRM compatibility envelope
(GPL-3.0-or-later) for Peugeot205GTI/firm_linux_loader.
"""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import struct
from typing import Iterable


FIRM_HEADER_SIZE = 0x200
FIRM_STRUCT_SIZE = 0x100
FIRM_SECTION_COUNT = 4
FIRM_SECTION_TABLE_OFFSET = 0x40
FIRM_SECTION_RECORD_SIZE = 0x30

# Default addresses for firm_linux_loader (verified dynamically against input FIRM)
DEFAULT_ARM11_ADDR = 0x1FF80000
DEFAULT_ARM11_ENTRY = 0x1FF80000
DEFAULT_ARM9_ADDR = 0x08006000
DEFAULT_ARM9_ENTRY = 0x08006000

# Luma3DS forces ARM9 entry to 0x0801301C when patching N3DS AGB_FIRM.
WRAPPER_ARM9_ENTRY = 0x0801301C

FIRM_STAGING_ADDRESS = 0x20001000
FIRM_LAUNCH_PARAMETER_START = 0x20000000
FIRM_LAUNCH_PARAMETER_END = 0x20001000
FIRM_LAUNCH_REQUEST_OFFSET = 0x800

SECTION0_DUMMY_ADDRESS = 0x080F0200
SECTION2_DUMMY_ADDRESS = 0x080F0000
SECTION2_SIZE = 0x200
SECTION1_COMPAT_SIZE = 0x200

SECTION3_EMBEDDED_ARM9_OFFSET = 0xE000
SECTION3_UNITINFO_PATTERN_OFFSET = 0x400
SECTION3_DECRYPTED_SENTINEL_OFFSET = 0x800
SECTION3_FAKE_CXI_OFFSET = 0x1000
SECTION3_PROCESS9_OFFSET = 0x1C00
SECTION3_PROCESS9_SIZE = 0x200

# Ownership markers embedded inside the non-executed compatibility pads.
MARKER_S1 = b"L3DS-AGBW-V1-S1\x00"
MARKER_S2 = b"L3DS-AGBW-V1-S2\x00"
MARKER_S3 = b"L3DS-AGBW-V1-S3\x00"
MARKER_P9 = b"L3DSP9PD"

FAKE_CXI_SIZE = 0xA00
NCCH_MAGIC_OFFSET = 0x100
NCCH_EXEFS_OFFSET_FIELD = 0x1A0
NCCH_EXEFS_SIZE_FIELD = 0x1A4
EXHEADER_TEXT_ADDRESS_FIELD = 0x210

# Verified official Luma3DS releases whose checkFirm/loadNintendoFirm/patchAgbFirm/
# patchLgyK11 paths match this compatibility envelope.
SUPPORTED_LUMA_RELEASES = (
    ("v13.3.3", "55d694fbdd3ef457bd2a9e063e914cfa5a4b7ee1"),
    ("v13.4", "b3282131c4c091cfa9a57d59c1b6fc67f08a3a3f"),
    ("v13.5", "a50bf165f04f91c1bcf8a9384f773d4855cf50e1"),
)


@dataclass(frozen=True)
class ModelSpec:
    name: str
    section3_address: int

    @property
    def trampoline_offset(self) -> int:
        return WRAPPER_ARM9_ENTRY - self.section3_address


MODELS = {
    "o3ds": ModelSpec("o3ds", 0x08006800),
    "n3ds": ModelSpec("n3ds", 0x08006000),
}


@dataclass(frozen=True)
class FirmSection:
    offset: int
    address: int
    size: int
    copy_method: int
    digest: bytes

    @property
    def end_offset(self) -> int:
        return self.offset + self.size

    @property
    def end_address(self) -> int:
        return self.address + self.size


@dataclass(frozen=True)
class FirmImage:
    data: bytes
    arm11_entry: int
    arm9_entry: int
    sections: tuple[FirmSection, FirmSection, FirmSection, FirmSection]

    def section_data(self, index: int) -> bytes:
        section = self.sections[index]
        if section.size == 0:
            return b""
        return self.data[section.offset : section.end_offset]


@dataclass(frozen=True)
class LoaderPayload:
    arm9_data: bytes
    arm9_addr: int
    arm9_entry: int
    arm11_data: bytes
    arm11_addr: int
    arm11_entry: int


def align_up(value: int, alignment: int) -> int:
    if alignment <= 0 or alignment & (alignment - 1):
        raise ValueError("alignment must be a positive power of two")
    return (value + alignment - 1) & -alignment


def pad_to(data: bytes, alignment: int, fill: int = 0) -> bytes:
    if not 0 <= fill <= 0xFF:
        raise ValueError("fill must be a byte")
    padded_size = align_up(len(data), alignment)
    return data + bytes([fill]) * (padded_size - len(data))


def sha256(data: bytes) -> bytes:
    return hashlib.sha256(data).digest()


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def read_u16(data: bytes | bytearray, offset: int) -> int:
    return struct.unpack_from("<H", data, offset)[0]


def read_u32(data: bytes | bytearray, offset: int) -> int:
    return struct.unpack_from("<I", data, offset)[0]


def write_u16(data: bytearray, offset: int, value: int) -> None:
    struct.pack_into("<H", data, offset, value & 0xFFFF)


def write_u32(data: bytearray, offset: int, value: int) -> None:
    struct.pack_into("<I", data, offset, value & 0xFFFFFFFF)


def parse_firm(data: bytes) -> FirmImage:
    if len(data) < FIRM_HEADER_SIZE:
        raise ValueError("file is smaller than the 0x200-byte FIRM header")
    if data[:4] != b"FIRM":
        raise ValueError("missing FIRM magic")

    arm11_entry, arm9_entry = struct.unpack_from("<II", data, 0x08)
    sections: list[FirmSection] = []
    for index in range(FIRM_SECTION_COUNT):
        record_offset = FIRM_SECTION_TABLE_OFFSET + index * FIRM_SECTION_RECORD_SIZE
        offset, address, size, copy_method = struct.unpack_from(
            "<IIII", data, record_offset
        )
        digest = data[record_offset + 0x10 : record_offset + 0x30]
        sections.append(FirmSection(offset, address, size, copy_method, digest))

    return FirmImage(
        data=data,
        arm11_entry=arm11_entry,
        arm9_entry=arm9_entry,
        sections=tuple(sections),  # type: ignore[arg-type]
    )


def extract_loader_payload(firm_bytes: bytes) -> LoaderPayload:
    """Extract and hash-verify ARM9 and ARM11 sections from firm_linux_loader.firm."""
    image = parse_firm(firm_bytes)
    nonempty = [(i, s) for i, s in enumerate(image.sections) if s.size > 0]
    if len(nonempty) != 2:
        raise ValueError(
            f"expected exactly 2 nonempty FIRM sections in loader, found {len(nonempty)}"
        )

    arm9_sec: tuple[int, FirmSection] | None = None
    arm11_sec: tuple[int, FirmSection] | None = None
    for idx, sec in nonempty:
        raw = image.section_data(idx)
        if len(raw) != sec.size:
            raise ValueError(f"loader section {idx} is truncated")
        if sha256(raw) != sec.digest:
            raise ValueError(f"loader section {idx} SHA-256 mismatch")
        if sec.address <= image.arm9_entry < sec.end_address:
            arm9_sec = (idx, sec)
        elif sec.address <= image.arm11_entry < sec.end_address:
            arm11_sec = (idx, sec)
        else:
            raise ValueError(f"loader section {idx} at 0x{sec.address:08x} holds neither entry")

    if arm9_sec is None or arm11_sec is None:
        raise ValueError("loader FIRM must contain distinct ARM9 and ARM11 sections")

    return LoaderPayload(
        arm9_data=image.section_data(arm9_sec[0]),
        arm9_addr=arm9_sec[1].address,
        arm9_entry=image.arm9_entry,
        arm11_data=image.section_data(arm11_sec[0]),
        arm11_addr=arm11_sec[1].address,
        arm11_entry=image.arm11_entry,
    )


def find_all(data: bytes | bytearray, pattern: bytes, start: int, end: int) -> list[int]:
    if not pattern:
        raise ValueError("empty search pattern")
    matches: list[int] = []
    position = start
    while position <= end - len(pattern):
        position = data.find(pattern, position, end)
        if position < 0:
            break
        matches.append(position)
        position += 1
    return matches


def find_all_aligned_u16(
    data: bytes | bytearray, values: Iterable[int], start: int, end: int
) -> list[int]:
    values_tuple = tuple(values)
    packed = struct.pack("<" + "H" * len(values_tuple), *values_tuple)
    return [
        offset
        for offset in range(start, end - len(packed) + 1, 2)
        if data[offset : offset + len(packed)] == packed
    ]


def find_all_aligned_u32(
    data: bytes | bytearray, value: int, start: int, end: int
) -> list[int]:
    packed = struct.pack("<I", value)
    return [
        offset
        for offset in range(start, end - 3, 4)
        if data[offset : offset + 4] == packed
    ]
