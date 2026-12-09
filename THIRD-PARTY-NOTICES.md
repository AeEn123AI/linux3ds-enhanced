# Third-party notices

linux3ds-enhanced itself is GPL-2.0 (see `LICENSE`). Third-party material
shipped in this repository or in its CIA, beyond the sources fetched and
patched by `scripts/fetch-sources.sh` (each under its own licence):

## HOME Menu banner (launcher/assets/banner.cgfx, launcher/banner/)

- **Tux 3D model**: "Tux" by durmieu, made for the game Xdriller.
  Source: <https://opengameart.org/content/tux> (file `xd_tux_0.blend`,
  2010). Licence: dual GPL 3.0 / Creative Commons Attribution 3.0; used here
  under **CC-BY 3.0** (<https://creativecommons.org/licenses/by/3.0/>).
  Changes: converted from `.blend` to glTF (`launcher/banner/tux-durmieu.glb`),
  centred and scaled, texture resized to 256x256 with its blacks lifted to
  dark blue-grey, animated (turning and bobbing), converted to CGFX.
- **Tux design**: Tux was drawn by Larry Ewing (lewing@isc.tamu.edu) with
  The GIMP. "Permission to use and/or modify this image is granted provided
  you acknowledge me lewing@isc.tamu.edu and The GIMP if someone asks."
- **pycgfx** (<https://github.com/skyfloogle/pycgfx>, MIT, by skyfloogle):
  converts the glTF scene to CGFX. Fetched at a pinned commit by
  `launcher/banner/build.sh`; not stored in this repository.

The hardware rules the banner follows were learned from the ClouDS Music FA
(MIT), 3dsDL and 3ds-d2 projects' notes on real-console tests; no code was
taken from them.
