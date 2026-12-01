# Why SchwaINTERNAL.exe bans in 30–60 min but INJECT.bat does not

Scope: `C:\SchwaProject\SchwaInternal\build\SchwaINTERNAL.exe` (3.3.1, the build
that banned) vs the manual package `C:\Users\eminh\OneDrive\Desktop\SchwaPrivInternal\`
(`INJECT.bat` + `platform-check.ps1` + `heartbeat.ps1`), which did not ban.

The two paths ship **byte-identical cheat components**, so the ban is not caused
by the DLL, the injector, the mapper or the driver:

| component | SHA-256 (prefix) | both paths |
| --- | --- | --- |
| `RobRunInternal.dll` | `04E357486D5C9B0E…` | identical |
| `ioctl-injector.exe` | `9070F4A811AE6892…` | identical |
| `orelia-mapper.exe` | `CC796BE4E5652999…` | identical |
| `orelia-ioctl.sys` | `55C38081E4133031…` | identical |

The only remaining difference is **how the loader process behaves while the game
runs**. That is where the ban comes from.

## The four differences

### 1. The loader stays alive for the whole session with the cheat module mapped — primary cause
`wWinMain` shows the window and the message loop runs until the game closes
(`MonitorThread` → `WM_APP_CLOSEME`). In that same process:

* `InjectThread` → `ExtractRes` → `ResourceData` calls `FindResource`/`LoadResource`/
  `LockResource` and **never frees them**; the pages stay mapped in the image.
* The resources include `RobRunInternal.dll` (**7.0 MB**), `ioctl-injector.exe`,
  `orelia-mapper.exe` and `orelia-ioctl.sys`.
* So for the entire session a live, unsigned `SchwaINTERNAL.exe` holds the full
  cheat DLL — with its strings (`RobRunInternal.dll`, `RobRunESP`, `aimbot`, the
  `esp_*`/`aa_*` config keys) and the injector/driver PEs — readable in its own
  address space.

`INJECT.bat` has no such process: the injector exits, `Run-Injector.ps1` stops it,
and afterwards only a hidden `powershell.exe` heartbeat exists. Nothing on the
system keeps the cheat image mapped outside the game.

A periodic anti-cheat memory/process scan (the classic 30–60 minute window) finds
"process holding a known cheat module" and bans in a batch, which is exactly the
reported latency. The in-game DLL alone does not trigger it, because that is the
normal, expected shape of any hook and matches what the bat path also produces.

### 2. Payloads dropped into `%TEMP%` with the hidden attribute
`MakeTempDir()` created `%TEMP%\SchwaPriv-<pid><tick>`, set `FILE_ATTRIBUTE_HIDDEN`
on the folder **and** on every extracted file, then executed
`ioctl-injector.exe` from there (`SpawnCapture`, `CREATE_NO_WINDOW`).

`INJECT.bat` runs the same binaries **in place**, in a normal visible folder.
"Unsigned PE executed from `%TEMP%` + hidden files" is a standard detection
heuristic and is finding #2 of `BAN-RISK-AUDIT.md`.

### 3. Loader process identity
The resident process was `SchwaINTERNAL.exe` with window class `SchwaPrivInternal`
and title `SchwaPriv Internal`, plus a WinHTTP heartbeat POST every 3 minutes —
a stable, product-identifying artefact that exists for the whole session and does
not exist in the bat path.

### 4. Injection timing
Minor: when the loader launches the game itself it injects at a fixed
20 s / 13 s / 30 s after `steam://rungameid/4262460`, while the bat waits for the
main window. Not a ban cause on its own, but it made the first injection land
earlier than the manual flow.

## What changed in 3.3.2 (built and verified)

`C:\SchwaProject\SchwaInternal\src\schwa_internal.cpp`

1. **The loader now exits after a successful injection.** After "Menu loaded" the
   window closes itself in ~9 s (`g_autoCloseAt` + `WM_TIMER 2`). `MonitorThread`
   was removed. Once it exits, no process holds the cheat image.
2. **Heartbeat moved out of the loader**, to exactly the mechanism the
   non-banning path uses: a detached, hidden PowerShell script
   (`%LOCALAPPDATA%\SchwaPriv\heartbeat.ps1`), launched with
   `-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden`, every 300 s, with the
   loader's HWID passed through so the device binding stays identical.
   It also keeps the security behaviour: on a 403 it shows the bilingual
   TR/EN message (maintenance / detected / expired / revoked) and stops
   `ROB RUN.exe`, then exits.
3. **Staging moved out of `%TEMP%` and no longer hidden.** Files are extracted to
   `sp-<random>\` **next to the loader** (fallback `%LOCALAPPDATA%\SchwaPriv`,
   then `%TEMP%` only if both are unwritable), with normal attributes, and deleted
   after injection. This mirrors `INJECT.bat` running its binaries in place.
4. Window class renamed `SchwaPrivInternal` → `sp_ui_host` (title unchanged).

Version is 3.3.2.0, size 9 508 352 bytes, SHA-256
B455368D859AB28960393F527C5F5B9BC6EE76BDA051BAFFB8CB47FCA56F29F3

## Verification done

* Build: `build.bat` → `BUILD_OK` (only the pre-existing GDI+ C4244 warnings).
* `SchwaINTERNAL.exe --hwid` → real per-part HWID (6 parts + SHA-256).
* The embedded heartbeat script parses clean
  (`[System.Management.Automation.Language.Parser]::ParseInput`).
* Live prod test, unknown key → HTTP 403, reason `license_not_found` parsed, game
  stop triggered: transport + reason handling work.
* Live prod test, the real internal key → HTTP 403 `product_updating`, the
  bilingual maintenance popup shown and `ROB RUN` stopped. **Note: the
  `rob-run-internal` product is currently set to UPDATING on the platform**, so
  internal logins are gated right now — that is product state, not this fix.

## What this does NOT fix (unchanged, still the highest residual risk)

* The injection route is still the mapped `orelia-ioctl.sys` driver +
  `ioctl-injector.exe` (`\Device\Steam64`, fixed ORELIA env vars). Both paths use
  it, so it is not the exe-vs-bat difference, but per `BAN-RISK-AUDIT.md`
  finding #1 a mapped non-Microsoft driver is the biggest single risk and can be
  discovered independently of the loader.
* The DLL still writes `%LOCALAPPDATA%\RobRunInternal\rr_internal.log` (4.3 MB
  with per-frame `present #…` / `aim: …` lines). Identical in both paths.
* Behavioural flags (instant flick aim, server-side telemetry for FOV/noclip/
  freecam/loot speed) are unaffected.

## Honest conclusion

The exe-specific ban trigger was the resident loader: it kept the 7 MB cheat
module, the injector PE and the driver blob mapped in a live process for the whole
session, executed its injector from hidden `%TEMP%` files, and identified itself by
a fixed window class. 3.3.2 removes all three: the loader now exits right after the
menu loads, the heartbeat is the same hidden PowerShell script the bat path uses,
and the payloads are staged next to the exe, visible, and deleted. The loader no
longer looks different from `INJECT.bat` while the game is running.

If bans continue after 3.3.2, the cause is no longer the loader and should be read
as driver-route or behavioural detection (`BAN-RISK-AUDIT.md` #1 and #6).
