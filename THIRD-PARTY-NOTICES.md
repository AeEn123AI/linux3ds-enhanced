# Third-party notices

linux3ds-enhanced itself is GPL-2.0 (see `LICENSE`). Third-party material
shipped in this repository or in its CIA, beyond the sources fetched and
patched by `scripts/fetch-sources.sh` (each under its own licence):

## HOME Menu banner (launcher/assets/banner.cgfx, launcher/banner/)

- **Tux**: originally drawn by Larry Ewing (lewing@isc.tamu.edu) with The
  GIMP, re-illustrated in vector by Garrett LeSage using Inkscape, refined and
  cleaned up by IFo Hancroft. Source: <https://github.com/garrett/Tux>
  (`tux.svg`, commit `ecd40de64250ea2b24c849e901c3297ad01e54f6`, kept as
  `launcher/banner/source/tux.svg`). Licence: public domain,
  **CC0 1.0** (<https://creativecommons.org/publicdomain/zero/1.0/>), "but, if
  anyone asks: Tux was originally made by Larry Ewing in the Gimp,
  re-illustrated in vector by Garrett LeSage, using Inkscape and refined and
  cleaned up by IFo Hancroft." The Linux kernel's
  `Documentation/images/COPYING-logo` asks the same: the SVG is "freely
  usable as long as you acknowledge Larry, Garrett and IFo". Larry Ewing's own
  terms: "Permission to use and/or modify this image is granted provided you
  acknowledge me lewing@isc.tamu.edu and The GIMP if someone asks."
  Changes: split into its colour regions and inflated into a 3D model
  (`launcher/banner/tux-svg.glb`, by `launcher/banner/source/tux_svg_model.py`),
  rendered as its texture with the blacks lifted to dark grey, animated
  (swaying and bobbing), converted to CGFX.
- **pycgfx** (<https://github.com/skyfloogle/pycgfx>, MIT, by skyfloogle):
  converts the glTF scene to CGFX. Fetched at a pinned commit by
  `launcher/banner/build.sh`; not stored in this repository.

The hardware rules the banner follows were learned from the ClouDS Music FA
(MIT), 3dsDL and 3ds-d2 projects' notes on real-console tests; no code was
taken from them.
