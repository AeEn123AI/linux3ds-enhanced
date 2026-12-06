# Synthetic AGB_FIRM wrapper for `firm_linux_loader`

Adapted from [Igor-Domin/open_agb_firm](https://github.com/Igor-Domin/open_agb_firm)'s
`agb_wrapper` compatibility envelope (GPL-3.0-or-later).

This wraps our safety-checked, read-only `linux3ds_enhanced.firm` (`firm_linux_loader`
ARM9 at `0x08006000` + ARM11 at `0x1FF80000`) inside a synthetic AGB_FIRM envelope
(`agb_o3ds.firm` and `agb_n3ds.firm`) so the Horizon CIA launcher can boot Linux
directly from the HOME Menu via `PMAPP_LaunchFIRMSetParams(0x00000202, ...)` and
Luma3DS's documented `/luma/agb.firm` external FIRM feature — without holding
`START+POWER` and without modifying `/boot.firm`, boot9strap, FIRM0/1, or NAND.

## Verified Luma3DS releases

`validate_agb_wrapper.py` simulates `checkFirm()`, `loadNintendoFirm()`,
`kernel9Loader()`, `getProcess9Info()`, `patchLgySignatureChecks()`, optional
`patchAgbBootSplash()`, `patchLgyK11()`, optional `patchUnitInfoValueSet()`,
and `mergeSection0()` / `patchK11ModuleLoadingLgy()` across all combinations
of `SHOWGBABOOT` and `PATCHUNITINFO` for:

* **Luma3DS v13.3.3** (commit `55d694fb`)
* **Luma3DS v13.4** (commit `b3282131`)
* **Luma3DS v13.5** (commit `a50bf165`)

## Section layout

| Section | Address | Contents |
|---|---|---|
| 0 | `0x080F0200` (size 0) | Empty (no KIP/sysmodule) |
| 1 | `0x1FF80000` | Unchanged `firm_linux_loader` ARM11 (`0x600`) + `0x200` Luma compat pad (`L3DS-AGBW-V1-S1`) |
| 2 | `0x080F0000` | `0x200` Luma Legacy-K11 compat pad (`L3DS-AGBW-V1-S2`) |
| 3 (O3DS) | `0x08006800` | Dummy kernel9/fake-CXI/Process9 pads (`L3DS-AGBW-V1-S3`), 56-byte ARM9 trampoline at `0x0801301C`, embedded `firm_linux_loader` ARM9 at `+0xE000` |
| 3 (N3DS) | `0x08006000` | Same layout at Luma's required N3DS address |

The stackless ARM-state trampoline at `0x0801301C` copies the embedded ARM9
loader (`0x9200` bytes, including zeroed `.bss`) to `0x08006000..0x0800F200`
(strictly below `0x0801301C`), clears `r0`/`r1`, and branches to `0x08006000`.
FCRAM `0x20000000..0x20000FFF` (the firmlaunch parameter page) is never touched
during Luma loading or trampoline execution.

## Cleanup & recovery

Because `firm_linux_loader` is strictly read-only (`check-safety.sh loader`),
`/luma/agb.firm` is cleaned up / restored in three places:

1. Immediately on Linux boot in `/etc/init.d/S05sd` (verifies SHA-256 against
   `/linux/.agb_active`, restores `/luma/agb.firm.linux3ds-old` if present or
   removes `/luma/agb.firm`).
2. Immediately on rollback in the Horizon launcher if `PMAPP_LaunchFIRMSetParams`
   fails.
3. On the next run of the Horizon launcher (and manually via *Logs & Tools →
   Restore /luma/agb.firm*) if Linux was powered off or crashed before `S05sd`.
