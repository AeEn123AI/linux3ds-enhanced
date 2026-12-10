# HOME Menu banner: spinning 3D Tux

When linux3ds-enhanced is selected on the HOME Menu, the top screen shows its
banner. It is a real 3D model: Tux, turning
about once every 5 seconds and bobbing gently, lit from the upper left, looping
seamlessly. (The HOME Menu turns every banner by itself, about once in 8
seconds; our own turn, once in 12 seconds, goes the same way and adds to it.)
The banner sound is unchanged (`assets/audio.wav`).

![frames of the banner](preview-frames.png)

(Rendered from the finished `banner.cgfx` by `banner3d/preview.py`, an
approximation of the 3DS GPU with the HOME Menu's fixed banner camera.)

## Building

`make cia` packs `../assets/banner.cgfx` with `bannertool makebanner -ci`.
The old flat banner is one variable away:

```sh
make -C launcher cia ...               # BANNER=3d, the default: the 3D Tux
make -C launcher cia BANNER=static ... # the old picture, assets/banner.png
make -C launcher banner BANNER=...     # just launcher/linux3ds_launcher.bnr
```

`banner.cgfx` is generated and committed, so building the CIA needs no extra
tools. To regenerate it (needs git and podman or docker):

```sh
launcher/banner/build.sh            # rebuild launcher/assets/banner.cgfx
launcher/banner/build.sh --check    # rebuild and compare (CI runs this)
launcher/banner/build.sh --preview  # also preview.gif / preview-frames.png here
```

| File | What it is |
| --- | --- |
| `tux-durmieu.glb` | The Tux model (see Credits), converted once from its `.blend`: 666 triangles, one 512x512 texture. |
| `tux_scene.py` | Centres and scales Tux for the banner camera, shrinks the texture to 256x256 and lifts pure black to dark blue-grey (so the lighting shows the body's shape), and writes the animated scene `banner.glb` plus `banner-config.json`. |
| `banner3d/gltfw.py`, `gltfr.py` | Minimal glTF writer / reader. |
| `banner3d/build_cgfx.py` | glTF to CGFX with [pycgfx](https://github.com/skyfloogle/pycgfx) (MIT, pinned commit, fetched at build time), then the fixes and checks listed below. |
| `banner3d/cgfx_check.py` | Independent reader and validator for CGFX and `.bnr` (CBMD) files, standard library only. CI runs it. |
| `banner3d/preview.py` | Renders a CGFX / `.bnr` as the banner camera sees it (numpy + Pillow). |
| `source/` | The one-off conversion from the `.blend` (Blender 4.2 LTS script + `tux_source_glb.py`). |
| `requirements.txt` | Pinned Python packages for `build.sh`. |

## How the CGFX is made, and the rules it keeps

A HOME Menu banner (`ExeFS:/banner`) is a CBMD container: an LZ11-compressed
CGFX scene (model `COMMON`, at most 0x80000 bytes decompressed) and a BCWAV
(stereo, at most 3 s). The HOME Menu draws model `COMMON` with a fixed camera
at (0, 1, 44.786) looking down -z with a 30 degree vertical field of view (on
the plane z = 0 the top screen shows x -20..20, y -11..13) and plays its
`COMMON` skeletal animation in a loop. bannertool only makes a flat textured
quad, so the model is converted with pycgfx and passed with `-ci`.

A banner the real HOME Menu cannot handle freezes or crashes it as soon as
the title is selected, even when an emulator shows it fine. The rules below
come from banners that were bisected on real consoles (the
[ClouDS Music FA](https://github.com/Epic0522/ClouDS-Music-FA) banner and the
GBAtemp guide written from it, [3dsDL](https://github.com/ankushKun/3dsDL)'s
`resources/banner`, [3ds-d2](https://github.com/exsilium/3ds-d2)'s
`packaging/cia/banner_cgfx.py`), plus the texture alignment below, which crashed our own
first build. `build_cgfx.py` applies or enforces them and refuses to write a file
that breaks one; `cgfx_check.py` checks the bytes again.

- Rigid node animation only (no skinning, no bone index/weight streams), as
  ordinary Transform tracks; every animated node carries its own mesh. Here:
  one node, Tux, one mesh, one material, one 256x256 RGBA4 texture,
  666 triangles, 156 KiB.
- Every mesh names its node (pycgfx leaves `mesh_node_name` blank: that
  crashed the HOME Menu in hardware tests).
- Every DICT's Patricia tree resolves every name the way the console looks
  it up (pycgfx re-sorts bones without rebuilding the tree: a null-pointer
  crash in hardware tests).
- Nothing scales to (nearly) zero; no alpha blending; matte materials with an
  ambient fill and a key light from the upper left.
- The full turn is written as Euler keys 0 to -2 pi (pycgfx's per-key
  quaternion to Euler conversion jumps at +-90 degrees).
- **Texture data starts on a 0x80-byte boundary of the file.** The HOME Menu
  loads the CGFX at a 0x80-aligned address and uses the texture where it is.
  pycgfx only aligns to 0x10, so adding or renaming anything moves the
  texture. Our first build (texture at 0x20 past a boundary) crashed the HOME
  Menu of a New 3DS XL as soon as the title was selected, and so did another
  banner made the same way (0x70 past). The fix itself still needs its console
  test. Someone else's bisect on a New 3DS XL
  ([pycgfx issue 2](https://github.com/skyfloogle/pycgfx/issues/2)) found the
  same: 0 past a boundary worked, 0x30 and 0x70 froze. Azahar does not
  show it.
- Details pycgfx leaves out, matched to the HOME Menu's own CGFX files: each
  Transform track marks its unused rotation-W slot as inexistent (flag bit
  22), and the IMAG block size includes its 8-byte header.

Checks done on this banner (see `cgfx_check.py`): every pointer, offset and
alignment; every DICT lookup; the bone tree; mesh / shape / material / bone
cross-references; vertex and index streams; animation curves and loop; the
texture data length; CBMD offsets, LZ11 round trip and CWAV format. The
first build was also read with SPICA (bones, meshes, vertex bounds, texture,
all 81 animation keys agree with `cgfx_check.py`), its structure was
compared with the hardware-tested ClouDS and 3dsDL banners, and the texture
decoded from the final `.bnr` equals the source picture at RGBA4.

The banner was also run in the real EUR HOME Menu in Azahar (which needs a
console's own system files): it loads, animates and survives moving the
cursor on and off, with no bad memory access logged. That does **not** prove
it safe: the first, crashing build ran there just as well. A console is the
only real test.
`docs/HW_TEST.md` has the steps, and what to do if the HOME Menu misbehaves.

## Credits

- **Tux 3D model**: "Tux" by **durmieu**, made for the game Xdriller,
  <https://opengameart.org/content/tux>, dual-licensed GPL 3.0 / **CC-BY 3.0**;
  used under CC-BY 3.0. Changes: converted from `.blend` to glTF, centred
  and scaled, texture resized to 256x256 with its blacks lifted, animated.
- **Tux** himself was drawn by **Larry Ewing** (lewing@isc.tamu.edu) with
  **The GIMP**. His terms: "Permission to use and/or modify this image is
  granted provided you acknowledge me lewing@isc.tamu.edu and The GIMP if
  someone asks."
- **pycgfx** by skyfloogle (MIT) converts the model; it is fetched at a
  pinned commit at build time and not stored here.

See also `THIRD-PARTY-NOTICES.md` at the top of the repository.
