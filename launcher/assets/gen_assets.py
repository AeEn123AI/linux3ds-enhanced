#!/usr/bin/env python3
"""Generate crisp homebrew icon (48x48), HOME Menu banner (256x128), and chime WAV."""

from __future__ import annotations

import math
from pathlib import Path
import struct
import wave

from PIL import Image, ImageDraw, ImageFont


ASSETS_DIR = Path(__file__).resolve().parent


def _load_font(size: int) -> ImageFont.ImageFont:
    for path in (
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Bold.ttf",
    ):
        if Path(path).is_file():
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def make_icon(out_path: Path) -> None:
    """48x48 icon: dark rounded terminal tile with Tux-inspired motif, prompt, and WiFi arcs."""
    img = Image.new("RGBA", (48, 48), (15, 23, 42, 255))
    d = ImageDraw.Draw(img)

    # Subtle vertical slate gradient background
    for y in range(48):
        t = y / 47.0
        r = int(17 + t * 14)
        g = int(24 + t * 20)
        b = int(39 + t * 28)
        d.line([(0, y), (47, y)], fill=(r, g, b, 255))

    # Rounded inner bezel + glowing teal/green border
    d.rounded_rectangle([2, 2, 45, 45], radius=8, fill=(15, 23, 42, 255), outline=(52, 211, 153, 255), width=2)

    # Terminal title bar
    d.rounded_rectangle([5, 5, 42, 13], radius=4, fill=(30, 41, 59, 255))
    d.rectangle([5, 10, 42, 13], fill=(30, 41, 59, 255))
    # Window dots
    d.ellipse([8, 7, 11, 10], fill=(248, 113, 113, 255))
    d.ellipse([13, 7, 16, 10], fill=(251, 191, 36, 255))
    d.ellipse([18, 7, 21, 10], fill=(52, 211, 153, 255))

    # Stylized minimal penguin silhouette on right side
    # Body
    d.ellipse([26, 17, 40, 39], fill=(226, 232, 240, 255))
    d.ellipse([27, 16, 39, 27], fill=(15, 23, 42, 255), outline=(148, 163, 184, 255), width=1)
    # Belly
    d.ellipse([29, 25, 37, 37], fill=(248, 250, 252, 255))
    # Eyes
    d.point([(31, 20), (35, 20)], fill=(255, 255, 255, 255))
    # Beak & feet (amber)
    d.polygon([(31, 22), (35, 22), (33, 25)], fill=(251, 191, 36, 255))
    d.rectangle([28, 38, 32, 40], fill=(251, 191, 36, 255))
    d.rectangle([34, 38, 38, 40], fill=(251, 191, 36, 255))

    # Prompt ">_" on left side
    d.line([(8, 22), (13, 26), (8, 30)], fill=(52, 211, 153, 255), width=2)
    d.rectangle([15, 29, 22, 31], fill=(52, 211, 153, 255))

    # WiFi arcs above prompt (cyan)
    cx, cy = 15, 39
    d.ellipse([cx - 1, cy - 1, cx + 1, cy + 1], fill=(56, 189, 248, 255))
    d.arc([cx - 5, cy - 5, cx + 5, cy + 5], start=220, end=320, fill=(56, 189, 248, 255), width=1)
    d.arc([cx - 8, cy - 8, cx + 8, cy + 8], start=220, end=320, fill=(56, 189, 248, 255), width=1)

    img.save(out_path)


def make_banner(out_path: Path) -> None:
    """256x128 HOME Menu top-screen banner image."""
    img = Image.new("RGBA", (256, 128), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    # Dark rounded floating card with emerald/cyan accent
    d.rounded_rectangle([8, 14, 247, 113], radius=14, fill=(15, 23, 42, 245), outline=(52, 211, 153, 255), width=2)
    # Header bar
    d.rounded_rectangle([10, 16, 245, 36], radius=12, fill=(30, 41, 59, 255))
    d.rectangle([10, 28, 245, 36], fill=(30, 41, 59, 255))
    d.ellipse([20, 22, 28, 30], fill=(248, 113, 113, 255))
    d.ellipse([33, 22, 41, 30], fill=(251, 191, 36, 255))
    d.ellipse([46, 22, 54, 30], fill=(52, 211, 153, 255))

    font_sm = _load_font(10)
    font_lg = _load_font(26)
    font_sub = _load_font(12)

    d.text((66, 20), "root@nintendo3ds:~#", fill=(148, 163, 184, 255), font=font_sm)
    d.text((26, 42), "linux3ds", fill=(248, 250, 252, 255), font=font_lg)
    d.text((28, 70), "enhanced", fill=(52, 211, 153, 255), font=font_sub)
    d.text((27, 86), "Linux 7.3.7  |  WiFi  |  Desktop", fill=(125, 211, 252, 255), font=font_sm)
    d.text((27, 99), "NAND-locked  |  Seamless Boot", fill=(148, 163, 184, 255), font=font_sm)

    # WiFi badge on right side (beside the title, clear of subtitle)
    cx, cy = 212, 70
    d.ellipse([cx - 3, cy - 3, cx + 3, cy + 3], fill=(56, 189, 248, 255))
    for r, col in ((10, (56, 189, 248, 255)), (17, (52, 211, 153, 255)), (24, (125, 211, 252, 210))):
        d.arc([cx - r, cy - r, cx + r, cy + r], start=220, end=320, fill=col, width=3)

    img.save(out_path)


def make_audio(out_path: Path) -> None:
    """Gentle 0.6s terminal-chime stereo 22050 Hz WAV for the HOME Menu banner."""
    sr = 22050
    dur = 0.60
    n = int(sr * dur)
    frames = bytearray()
    for i in range(n):
        t = i / sr
        env = math.exp(-t * 6.5) * min(1.0, t / 0.015)
        # Soft two-note ascending fifth (C5 -> G5)
        f = 523.25 if t < 0.14 else 783.99
        if t >= 0.14:
            t2 = t - 0.14
            env = math.exp(-t2 * 6.0) * min(1.0, t2 / 0.012)
        s = int(max(-1.0, min(1.0, 0.22 * env * math.sin(2.0 * math.pi * f * t))) * 32767)
        frames += struct.pack("<hh", s, s)
    with wave.open(str(out_path), "wb") as wf:
        wf.setnchannels(2)
        wf.setsampwidth(2)
        wf.setframerate(sr)
        wf.writeframes(bytes(frames))


if __name__ == "__main__":
    # icon.png now comes from gen_tux.py (Tux on the dark tile)
    make_banner(ASSETS_DIR / "banner.png")
    make_audio(ASSETS_DIR / "audio.wav")
    print("generated banner.png, audio.wav in", ASSETS_DIR)
