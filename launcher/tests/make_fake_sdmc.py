#!/usr/bin/env python3
"""Create realistic fake SDMC test fixtures (CFG WiFi slots, boot logs, Luma config)
for testing linux3ds_launcher in Azahar/Citra without touching real NAND or secrets."""

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import struct
import subprocess
import sys


def crc16_arc(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = ((crc >> 1) ^ 0xA001) if (crc & 1) else (crc >> 1)
    return crc


def build_cfg_slot(
    *,
    ssid: str,
    security: int,
    passphrase: str = "",
    from_wps: bool = False,
    compute_psk: bool = True,
    dhcp: bool = True,
    auto_dns: bool = True,
    ip: tuple[int, int, int, int] = (0, 0, 0, 0),
    gw: tuple[int, int, int, int] = (0, 0, 0, 0),
    mask: tuple[int, int, int, int] = (0, 0, 0, 0),
    dns1: tuple[int, int, int, int] = (0, 0, 0, 0),
    dns2: tuple[int, int, int, int] = (0, 0, 0, 0),
    proxy_host: str = "",
    proxy_port: int = 8080,
    proxy_user: str = "",
    proxy_pass: str = "",
    mtu: int = 1400,
) -> bytes:
    blk = bytearray(0xC00)
    off = 0xAC if from_wps else 0x04
    ssid_b = ssid.encode("utf-8")[:32]
    pass_b = passphrase.encode("utf-8")[:64]

    blk[off + 0x00] = 1  # is_set
    blk[off + 0x01] = 1  # use
    blk[off + 0x02] = 1 if from_wps else 0
    blk[off + 0x04 : off + 0x04 + len(ssid_b)] = ssid_b
    blk[off + 0x24] = len(ssid_b)
    blk[off + 0x25] = security
    blk[off + 0x28 : off + 0x28 + len(pass_b)] = pass_b
    if compute_psk and security >= 4 and 8 <= len(pass_b) <= 63:
        psk = hashlib.pbkdf2_hmac("sha1", pass_b, ssid_b, 4096, dklen=32)
        blk[off + 0x68 : off + 0x88] = psk

    blk[0x340] = 1 if dhcp else 0
    blk[0x341] = 1 if auto_dns else 0
    blk[0x344:0x348] = bytes(ip)
    blk[0x348:0x34C] = bytes(gw)
    blk[0x34C:0x350] = bytes(mask)
    blk[0x350:0x354] = bytes(dns1)
    blk[0x354:0x358] = bytes(dns2)

    if proxy_host:
        blk[0x368] = 1
        ph = proxy_host.encode("ascii")[:47]
        blk[0x36C : 0x36C + len(ph)] = ph
        struct.pack_into("<H", blk, 0x36A, proxy_port)
        if proxy_user:
            blk[0x369] = 1
            pu = proxy_user.encode("ascii")[:31]
            pp = proxy_pass.encode("ascii")[:31]
            blk[0x3D0 : 0x3D0 + len(pu)] = pu
            blk[0x3F0 : 0x3F0 + len(pp)] = pp

    struct.pack_into("<H", blk, 0x412, mtu)
    struct.pack_into("<H", blk, 0x002, crc16_arc(bytes(blk[0x004:0x414])))
    return bytes(blk)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("sdmc_dir", type=Path, help="target emulated SDMC root directory")
    ap.add_argument("--with-nwm", action="store_true", help="include synthetic nwm.app")
    args = ap.parse_args()

    linux_dir = args.sdmc_dir / "linux"
    luma_dir = args.sdmc_dir / "luma"
    log_dir = linux_dir / "logs" / "001"
    ssh_dir = linux_dir / "ssh"
    for d in (linux_dir, luma_dir, log_dir, ssh_dir):
        d.mkdir(parents=True, exist_ok=True)

    # 3 realistic fake CFG WiFi slots
    (linux_dir / "cfg_slot0.bin").write_bytes(
        build_cfg_slot(
            ssid="AlfieHome-2.4G",
            security=7,  # WPA2-AES
            passphrase="FakeDemoPassword1",
            dhcp=True,
            mtu=1500,
        )
    )
    (linux_dir / "cfg_slot1.bin").write_bytes(
        build_cfg_slot(
            ssid="WorkshopLAN",
            security=6,  # WPA-AES
            passphrase="WorkshopFakeKey22",
            dhcp=False,
            auto_dns=False,
            ip=(192, 168, 10, 42),
            gw=(192, 168, 10, 1),
            mask=(255, 255, 255, 0),
            dns1=(1, 1, 1, 1),
            dns2=(9, 9, 9, 9),
            proxy_host="proxy.lan",
            proxy_port=8080,
            proxy_user="alfie",
            proxy_pass="FakeProxySecret99",
            mtu=1492,
        )
    )
    (linux_dir / "cfg_slot2.bin").write_bytes(
        build_cfg_slot(
            ssid="OldRouter-WPS",
            security=1,  # WEP-64
            passphrase="0123456789",
            from_wps=True,
            compute_psk=False,
            dhcp=True,
            mtu=1400,
        )
    )

    # Fake Luma config.ini
    (luma_dir / "config.ini").write_text(
        "[boot]\nenable_external_firm_and_modules = 1\n"
    )

    # Fake last boot logs (including a secret test line to confirm UI redaction)
    (linux_dir / "logs" / "counter.txt").write_text("1\n")
    (linux_dir / "logs" / "latest.txt").write_text("/mnt/sd/linux/logs/001\n")
    (log_dir / "summary.txt").write_text(
        "kernel=7.3.7-00085-g0f5e89b8b961\n"
        "sdio=0x0271:0x0201\n"
        "firmware=ok\n"
        "wlan0=ok\n"
        "scan=6\n"
        "assoc=COMPLETED\n"
        "dhcp=192.168.1.42\n"
        "ping_gw=ok\n"
        "ping_inet=ok\n"
        "dns=ok\n"
        "http=ok\n"
    )
    (log_dir / "wifi.log").write_text(
        "[2.14] ===== linux3ds-wifi test =====\n"
        "[2.20] SDIO card found: 0x0271:0x0201\n"
        "[2.85] NWM newer literal pool at .code+0x001240\n"
        "[3.12] wlan0 is up: aa:bb:cc:xx:xx:11\n"
        "[5.40] scan OK: 6 networks visible\n"
        "[5.41] your network 'AlfieHome-2.4G' is visible\n"
        "[7.90] psk=\"FakeShouldBeHidden\" (redaction test line)\n"
        "[8.01] wpa_state=COMPLETED after 2s\n"
        "[9.15] got IP address 192.168.1.42\n"
        "[10.42] internet OK (DNS + HTTP)\n"
        "[10.45] ssh root@192.168.1.42 (port 22)\n"
    )
    (ssh_dir / "ed25519_host_key").write_bytes(b"DEMO_SYNTHETIC_HOST_KEY_NOT_REAL")
    (linux_dir / "authorized_keys").write_text("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5DEMO alfie@laptop\n")

    if args.with_nwm:
        repo = Path(__file__).resolve().parent.parent.parent
        fw_script = repo / "tools" / "ar6014-fwextract" / "test_fwextract.py"
        tmp_fw = args.sdmc_dir / ".tmp-expected-fw.bin"
        subprocess.run(
            [sys.executable, str(fw_script), "--make-sample", str(linux_dir / "nwm.app"), str(tmp_fw)],
            check=True,
        )
        tmp_fw.unlink(missing_ok=True)

    print(f"Populated fake SDMC fixtures in {args.sdmc_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
