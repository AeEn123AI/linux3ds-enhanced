# CI and release builds

Releases are built by GitHub Actions from this repository plus pinned public
sources. Nothing comes from a developer machine, and no Nintendo firmware,
keys or console data is used anywhere (the WiFi firmware is still dumped
from the user's own console at runtime, see [HW_TEST.md](HW_TEST.md)).

## Workflows

| workflow | trigger | what it does | time |
|---|---|---|---|
| [`ci.yml`](../.github/workflows/ci.yml) | push to `main` / `seamless`, every PR, manual | host unit tests; NAND safety gates (`scripts/check-safety.sh`) on the ARM9 loader, arm9linuxfw, AGB wrappers, SD template, kernel `.config` + DTBs, launcher ELF/source/RSF; the 3D HOME Menu banner (`launcher/assets/banner.cgfx` rebuilt from source with pinned pycgfx and compared byte for byte, then validated by `cgfx_check.py`) | ~15 min (kernel job 13.5 min cold) |
| [`release.yml`](../.github/workflows/release.yml) | tag push `v*` (manual run = build only, no release) | full build → `linux3ds-enhanced-sd.zip`, `linux3ds-enhanced-cia.zip`, `SHA256SUMS` attached to a **pre-release** for the tag | 78 min cold, ~35 min with warm caches |
| [`qemu-tests.yml`](../.github/workflows/qemu-tests.yml) | manual only | full build, then the four QEMU tests (`run-test.sh`, `run-browser-test.sh`, `run-desktop-test.sh xfce` / `icewm`) in parallel; logs + screenshots as artifacts | build (64 min cold, 54 min warm) + 5-9 min per test |

The QEMU tests are manual because they need the full buildroot rootfs
(Xorg, GTK 3, Xfce, NetSurf), which takes about an hour cold and 30-50
minutes with warm caches. That is too slow for every push, but far inside the
6-hour job limit. The four tests then run on separate runners.

Measured on `ubuntu-24.04` (4 vCPU) for the first test runs:

| step | cold | warm caches |
|---|---|---|
| fetch-sources (git clones) | 3.4 min | 2.8 min |
| 3DS kernel | 5.3 min | 19 s |
| buildroot rootfs + squashfs | 49 min | 26-42 min (60% ccache hits) |
| loader + arm9linuxfw + make-package | < 10 s | < 10 s |
| CIA job (incl. building makerom/bannertool) | 1 min | 1 min |
| whole release workflow | 78 min | ~35 min |

Disk: the build uses about 16 GB. The current `ubuntu-24.04` image has a
145 GB root disk with ~88 GB free, so space is not tight. The job still
removes the preinstalled SDKs and uses `/mnt` when that is a separate disk
with > 40 GB free, in case GitHub goes back to the older 14 GB-free layout.

### Build environment

* **Kernel, buildroot rootfs/squashfs, firm_linux_loader, arm9linuxfw, SD
  package:** [`ci/Dockerfile.debian`](../ci/Dockerfile.debian), Debian 12
  `bookworm-20261123` pinned by digest. Packages come from
  [`ci/debian-packages.sh`](../ci/debian-packages.sh), and the versions that
  go into the binaries are printed in the log. This job runs on the host
  runner with `docker run` (not as a `container:` job) so it can free disk
  space and use the runner's big `/mnt` disk first.
  * The ARM9 bits are built here, **not** in the devkitARM image. Upstream
    firm_linux_loader links with `nano.specs` (newlib-nano), which devkitARM
    does not ship. Debian's `gcc-arm-none-eabi` 12.2 is also the compiler
    that built the hardware-tested v0.4.x loader. With it the loader and
    arm9linuxfw come out bit-for-bit the same as the v0.4.1 release files
    (`linux3ds_enhanced.firm` sha256 `bf22b463…`, `arm9linuxfw.bin` `fa8f9a14…`).
* **CIA launcher:** `devkitpro/devkitarm:20260610` pinned by digest
  (devkitARM r68 / libctru 2.7). `makerom` 0.18.4 and `bannertool` 1.2.3 are
  built from pinned commits by [`ci/build-3ds-tools.sh`](../ci/build-3ds-tools.sh).
  These are the same versions the v0.4.x CIAs were made with.
* All third-party actions are pinned to commit SHAs (the version tag is in a
  comment next to each one).

### Sources (all pinned)

[`scripts/fetch-sources.sh`](../scripts/fetch-sources.sh): Linux v7.3.7
(tag checked against its commit), the 81 3DS commits of
Peugeot205GTI/linux-3DS up to `bea91bcc5b`, firm_linux_loader `e5046868`,
arm9linuxfw `95474297`, buildroot 2026.11 (checked against `fdd5941e`), and
firmtool `fdc7085c` + pycryptodome 4.7.0. On top of those come `patches/`
from this repo. Buildroot checks every download against its `.hash` files
(this includes the Bootlin toolchain). The QEMU test hostapd tarball and
the NetSurf tarball used by the unit tests are checked against a sha256 in
the scripts. The HOME Menu banner is converted with pycgfx at commit `6c2e0cd5`
(`launcher/banner/build.sh`) in `python:3.12-slim-bookworm` pinned by digest,
with the Python packages pinned in `launcher/banner/requirements.txt`.

Nothing needed from a developer machine is missing. The only optional
input that CI leaves out is the 3dslinux.org reference `extract_wifi.py`
for `test_fwextract.py`. Without it the test still runs all of its own
synthetic cases. It only skips the "byte-identical to the reference
extractor" comparison.

## Caching

| cache | key | contents |
|---|---|---|
| `br-dl-<hash>` | hash of `fetch-sources.sh` + `rootfs/br2-external/{configs,package}` | buildroot `dl/` (source tarballs, Bootlin toolchain), ~0.7 GB |
| `ccache-linux-<run>` | new each run, restores the newest `ccache-linux-*` | ccache for the 3DS/QEMU kernels (1 GB cap) and for buildroot (`BR2_CCACHE`, 3 GB cap); ~250 MB compressed after a cold build |
| `ccache-kernel-ci-<run>` | new each run | kernel ccache for the `ci.yml` safety build |

ccache only makes the build faster. A cache hit gives the same object file
the compiler would produce. GitHub only lets a run restore caches from its
own branch/tag or from the default branch (`main`). So a new tag starts
cold unless `main` has caches. **Running "QEMU tests" on `main` before
tagging warms them**, and you also get the QEMU results for that commit.

## Verifying a release

1. Open the release. Its notes link the workflow run that built it and name
   the commit.
2. In that run's log, the *Check SD package layout and print checksums*
   step (job "Kernel, rootfs, …") and the *Check CIA package layout* step
   (job "Horizon CIA launcher") print the `sha256sum` of each zip. The
   *Collect assets* step of the release job prints `SHA256SUMS`.
   The same zips are also kept as the run's `linux` / `cia` artifacts.
3. Download and compare:

   ```
   gh release download vX.Y.Z -R AeEn123AI/linux3ds-enhanced
   sha256sum -c SHA256SUMS
   ```

   The hashes must match the ones in the workflow log.
4. Inside the zips, `linux/BUILD-INFO.txt` lists the sha256 of every file
   on the SD card, plus the kernel/loader/repo revisions.
   `BUILD-INFO-CIA.txt` lists the RomFS manifest (sha256 of every file the
   CIA installs) and the launcher ELF hash.
5. The workflow itself checks the zip layout against
   [`ci/layout-sd.txt`](../ci/layout-sd.txt) / [`ci/layout-cia.txt`](../ci/layout-cia.txt)
   (the v0.4.1 layout), and every NAND safety gate runs during the build, as
   it does locally.

Steps 2 and 3 show that the files are the ones that public workflow built
from that public commit. To go further you can rebuild it yourself (below).

## How reproducible is it?

`SOURCE_DATE_EPOCH` is set to the commit time of the built commit. The
build scripts then pin the kernel build timestamp/user/host, the "built"
lines in the BUILD-INFO files, the squashfs timestamps (mksquashfs reads
`SOURCE_DATE_EPOCH`) and the zip entries (sorted, fixed mtimes, no extra
attributes). `fetch-sources.sh` gives its cherry-picks/`git am` commits a
fixed committer date, so the kernel release string
(`7.3.7-00089-g<hash>`) is the same on every fresh fetch.

Measured by building the same commit twice on GitHub (cold, then warm
caches). These came out **bit-for-bit identical**:

* `linux3ds_enhanced.firm`, `arm9linuxfw.bin` (also identical to v0.4.1)
* `zImage`
* `xfce.sqfs`
* `config.txt`, `wpa_supplicant.conf.example`, the GM9 script, README
* the launcher ELF (also checked with two local rebuilds)

Not bit-for-bit (yet):

* **`initramfs.cpio.gz` and `desktop.sqfs`:** buildroot's
  `BR2_REPRODUCIBLE` is off, so a few files in these differ between builds
  (mtimes and embedded build dates). Turning it on is the next step, but it
  changes the rootfs and needs a QEMU + hardware test round first.
* **The DTBs** only differ because `make-package.sh` writes the initramfs
  size into `/chosen/linux,initrd-end`. They follow the initramfs.
* **The `.cia` wrapper:** makerom puts some random bytes in each CIA it
  builds (about 600 bytes differ between two runs with identical inputs).
  Compare the launcher ELF hash and the RomFS manifest in
  `BUILD-INFO-CIA.txt` instead.
* Because of those two, the zips' own hashes differ between rebuilds.
  Compare `BUILD-INFO.txt` file by file.
* Debian packages are installed from the live bookworm archive (versions
  printed in the log). bookworm is a stable release, so the compilers do
  not change version, but this is not a snapshot.debian.org pin.

## Rebuilding locally the same way

```
ci/run-in-debian.sh /some/big/dir ci/build-linux.sh release   # needs docker, ~25 GB
# then the CIA, in the devkitARM image or with devkitPro installed:
ci/build-3ds-tools.sh /tmp/tools/bin && PATH=/tmp/tools/bin:$PATH scripts/build-launcher.sh
```

Set `SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)` first to match CI.

## Repository settings this needs

* Actions enabled (they are). The default `GITHUB_TOKEN` permission can stay
  **read-only**: only the release job asks for `contents: write`.
* Pushing a `v*` tag publishes a pre-release. If you want to write the
  release notes first, create a **draft** release for the tag before
  pushing it. The workflow then only uploads the assets to that draft, and
  you publish it when ready. It refuses to touch an already published
  release.
