#!/usr/bin/env python3
"""Host unit tests for the synthetic linux3ds AGB_FIRM wrapper."""

from __future__ import annotations

import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

from build_agb_wrapper import build_all, build_arm9_trampoline, pack_firm
from validate_agb_wrapper import ValidationError, validate_all_configurations
from wrapper_format import (
    DEFAULT_ARM11_ADDR,
    DEFAULT_ARM11_ENTRY,
    DEFAULT_ARM9_ADDR,
    DEFAULT_ARM9_ENTRY,
    FIRM_SECTION_TABLE_OFFSET,
    MODELS,
    SECTION3_EMBEDDED_ARM9_OFFSET,
    LoaderPayload,
    parse_firm,
    sha256,
)


def _rehash_section(raw: bytearray, index: int) -> bytes:
    img = parse_firm(bytes(raw))
    sec = img.sections[index]
    rec = FIRM_SECTION_TABLE_OFFSET + index * 0x30
    raw[rec + 0x10 : rec + 0x30] = sha256(bytes(raw[sec.offset : sec.end_offset]))
    return bytes(raw)


def _make_dummy_payload(arm9_sz: int = 0x2000, arm11_sz: int = 0x400) -> LoaderPayload:
    arm9 = bytes((i * 17 + 3) & 0xFF for i in range(arm9_sz))
    arm11 = bytes((i * 31 + 7) & 0xFF for i in range(arm11_sz))
    return LoaderPayload(
        arm9_data=arm9,
        arm9_addr=DEFAULT_ARM9_ADDR,
        arm9_entry=DEFAULT_ARM9_ENTRY,
        arm11_data=arm11,
        arm11_addr=DEFAULT_ARM11_ADDR,
        arm11_entry=DEFAULT_ARM11_ENTRY,
    )


class AgbWrapperTests(unittest.TestCase):
    def test_dummy_roundtrip_both_models_and_determinism(self) -> None:
        payload = _make_dummy_payload()
        for name, spec in MODELS.items():
            w1, _ = pack_firm(spec, payload)
            w2, _ = pack_firm(spec, payload)
            self.assertEqual(w1, w2)
            reports = validate_all_configurations(w1, name, payload)
            self.assertEqual(len(reports), 8)  # 2 Luma profiles * 2 splash * 2 unitinfo

    def test_wrong_model_rejected(self) -> None:
        payload = _make_dummy_payload()
        o3ds, _ = pack_firm(MODELS["o3ds"], payload)
        with self.assertRaises(ValidationError):
            validate_all_configurations(o3ds, "n3ds", payload)

    def test_corrupted_hash_rejected(self) -> None:
        payload = _make_dummy_payload()
        n3ds, _ = pack_firm(MODELS["n3ds"], payload)
        bad = bytearray(n3ds)
        bad[-1] ^= 0xFF
        with self.assertRaises(ValidationError):
            validate_all_configurations(bytes(bad), "n3ds", payload)

    def test_rehashed_missing_pattern_rejected(self) -> None:
        payload = _make_dummy_payload()
        n3ds, _ = pack_firm(MODELS["n3ds"], payload)
        bad = bytearray(n3ds)
        img = parse_firm(n3ds)
        s2 = img.sections[2]
        bad[s2.offset : s2.offset + 4] = b"\x00\x00\x00\x00"
        with self.assertRaises(ValidationError):
            validate_all_configurations(_rehash_section(bad, 2), "n3ds", payload)

    def test_duplicate_pattern_in_arm11_rejected(self) -> None:
        arm11 = struct.pack("<I", 0xE0100000) + bytes(0x3FC)
        payload = LoaderPayload(
            arm9_data=bytes(0x1000),
            arm9_addr=DEFAULT_ARM9_ADDR,
            arm9_entry=DEFAULT_ARM9_ENTRY,
            arm11_data=arm11,
            arm11_addr=DEFAULT_ARM11_ADDR,
            arm11_entry=DEFAULT_ARM11_ENTRY,
        )
        n3ds, _ = pack_firm(MODELS["n3ds"], payload)
        with self.assertRaises(ValidationError):
            validate_all_configurations(n3ds, "n3ds", payload)

    def test_trampoline_tampering_rejected(self) -> None:
        payload = _make_dummy_payload()
        n3ds, _ = pack_firm(MODELS["n3ds"], payload)
        bad = bytearray(n3ds)
        s3 = parse_firm(n3ds).sections[3]
        toff = MODELS["n3ds"].trampoline_offset
        bad[s3.offset + toff] ^= 1
        with self.assertRaises(ValidationError):
            validate_all_configurations(_rehash_section(bad, 3), "n3ds", payload)

    def test_oversized_arm9_rejected(self) -> None:
        # 0x08006000 + 0xD200 = 0x08013200 > 0x0801301C trampoline
        payload = _make_dummy_payload(arm9_sz=0xD200)
        with self.assertRaises(ValueError):
            pack_firm(MODELS["n3ds"], payload)

    def test_trampoline_disassembly_with_objdump(self) -> None:
        tramp = build_arm9_trampoline(0x08006000, 0x08014000, 0x9200, 0x08006000)
        self.assertEqual(len(tramp), 56)
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "tramp.bin"
            p.write_bytes(tramp)
            res = subprocess.run(
                [
                    "arm-none-eabi-objdump",
                    "-D",
                    "-b",
                    "binary",
                    "-m",
                    "arm",
                    "--adjust-vma=0x0801301c",
                    str(p),
                ],
                capture_output=True,
                text=True,
                check=True,
            )
            out = res.stdout
            self.assertIn("ldr\tr0, [pc, #32]", out)
            self.assertIn("0x8013044", out)
            self.assertIn("ldr\tr1, [pc, #32]", out)
            self.assertIn("0x8013048", out)
            self.assertIn("ldr\tr2, [pc, #32]", out)
            self.assertIn("0x801304c", out)
            self.assertIn("bne\t0x8013028", out)
            self.assertIn("ldr\tpc, [pc, #8]", out)
            self.assertIn("0x8013050", out)

    def test_real_linux3ds_firm_if_present(self) -> None:
        firm_path = Path(
            os.environ.get(
                "LINUX3DS_FIRM",
                os.path.expanduser("~/linux3ds-build/boot/linux3ds_enhanced.firm"),
            )
        )
        if not firm_path.is_file():
            self.skipTest(f"{firm_path} not built")
        with tempfile.TemporaryDirectory() as td:
            out_dir = Path(td)
            manifest = build_all(firm_path, out_dir)
            self.assertIn("o3ds", manifest["outputs"])
            self.assertIn("n3ds", manifest["outputs"])
            # Also verify no absolute host paths leaked into manifest
            raw_json = (out_dir / "manifest.json").read_text()
            self.assertNotIn("/home/", raw_json)
            self.assertNotIn(str(out_dir), raw_json)
            from wrapper_format import extract_loader_payload

            payload = extract_loader_payload(firm_path.read_bytes())
            for model in ("o3ds", "n3ds"):
                data = (out_dir / f"agb_{model}.firm").read_bytes()
                reports = validate_all_configurations(data, model, payload)
                self.assertEqual(len(reports), 8)
                # Embedded ARM9 fits cleanly before trampoline
                self.assertLess(
                    payload.arm9_addr + len(payload.arm9_data),
                    MODELS[model].section3_address + MODELS[model].trampoline_offset,
                )
                self.assertLess(
                    MODELS[model].trampoline_offset + 56,
                    SECTION3_EMBEDDED_ARM9_OFFSET,
                )


if __name__ == "__main__":
    unittest.main()
