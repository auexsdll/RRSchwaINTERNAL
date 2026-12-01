# Ban-risk audit — SchwaINTERNAL 3.3.0 / External 2.4.0

Scope: `C:\SchwaProject\SchwaInternal\src\schwa_internal.cpp`,
`C:\SchwaProject\RRTool_Public_NoKey\2_src_port\*` (launcher, overlay, driver
loader) and the shipped binaries. Two account bans are the reason for this audit.
Findings are ordered by how likely they are to be the cause, not by how easy they
are to fix.

## Ranked findings

### 1. Mapped vulnerable driver (`kd2.exe` → `WmPort`) — highest risk
`SchwaINTERNAL.exe` unpacks `kd2.exe` and maps `wm_signed.sys`, which exposes
`\Device\WmPort` with `WM_IO_ALLOC`, `WM_IO_WRITE`, `WM_IO_PROTECT`, `WM_IO_EXEC`,
`WM_IO_VEIL` (`aio_launcher.c`, `rr_mem.c`, `rr_spawn.c`).

Why it bans:
- The game explicitly refuses `OpenProcess` / `VirtualAllocEx` /
  `WriteProcessMemory` / `CreateRemoteThread` (see the header of `rr_inject.c`).
  That is a strong hint the game already looks for exactly this bypass.
- A driver loaded through `kd2.exe` is not in the loaded-module list of the
  system in the normal way; PatchGuard and anti-cheat drivers check for
  non-Microsoft driver objects and for the `WmPort` device name.
- `WM_IO_VEIL` unlinks the process from the active-process list. The project's
  own `RobRunAIO.ini` already records that this "is cross-checked by PatchGuard
  on this build and bugchecks 0x109".

Mitigation state: `hide_launcher=0` is the shipped default and IAT fallback is
off. The driver path is still the primary injection route for the internal build.

Recommendation: treat the mapped-driver route as detected. Move the internal
build to the same injection path the external build uses in its primary mode
(driver-less, no executable page allocation), or accept that the internal build
is a ban-on-sight product and label it accordingly on the site.

### 2. Dropped public injector `ioctl-injector.exe` — high risk
`schwa_internal.cpp` extracts `IDR_INJECTOR` to
`%TEMP%\SchwaPriv-<random>\ioctl-injector.exe` and launches it. The name, the
embedded PE, and the temp folder are all stable strings that any scanner can
match. The file is deleted afterwards, but a scanner that watches process
creation sees it before deletion.

Recommendation: do not ship a named public injector. If the driver route is
kept, perform the load in-process, or randomise the dropped name and clean the
USN journal footprint (still not a guarantee).

### 3. Named pipe `\\.\pipe\SchwaPriv-RobRun-Items-<pid>` — high risk
`rr_item_agent.c` and `menu_webview.cpp` use a fixed pipe prefix. Anti-cheat can
enumerate named pipes cheaply and flag the prefix without reading memory.

Recommendation: derive the pipe name from a per-session random token that is
passed to the agent at load time, so the prefix differs on every run, or move
the agent RPC to a less enumerable channel.

### 4. IAT hooking of timing imports — medium (currently off)
`rr_inject.c` can redirect `Sleep`, `GetTickCount*`, `QueryPerformanceCounter`,
`GetSystemTimeAsFileTime`, `GetCurrentThreadId`. The source comment says this is
"the fingerprint that got players kicked". It is opt-in (`RR_IAT_FALLBACK=1` /
`iat_fallback=1`) and off by default.

Recommendation: remove the code path entirely; a hidden opt-in is still a
support-ticket risk because a user can enable it.

### 5. `WriteProcessMemory` + `CreateRemoteThread` fallback — medium
`rr_spawn.c` falls back to `OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_WRITE
| PROCESS_VM_OPERATION)` + `WriteProcessMemory` + `CreateRemoteThread` when the
driver is unavailable. Those are the exact API rights the game denies.

Recommendation: fail closed instead of falling back, so a driver failure never
turns into a detectable handle.

### 6. Game-memory writes: freecam, FOV, noclip, item moves — medium
`rr_esp.c` / `rr_game.c` write the camera FOV, freecam transform, noclip
position and item moves into the game. Signatures may not catch this, but
server-side telemetry can: impossible FOV values, camera positions outside the
map, noclip through collision, and loot moves faster than the animation.

Recommendation: clamp FOV to the game's legal range, rate-limit freecam/noclip
teleports, and keep `instant_search` at the 50 ms floor (already the minimum).

### 7. Overlay window class/title strings — low/medium
The overlay and WebView2 host use visible strings (`SchwaPriv`, `ROB RUN`,
menu HTML containing "aimbot", "wallhack", "ESP"). The overlay runs as its own
process, so a game-side memory scan of the game does not see them, but a
process/window enumeration does.

Recommendation: window titles are already neutral in the shipped build; keep the
menu HTML out of any process the game can enumerate where possible.

### 8. Human-behaviour flags — low/medium
`aa_smooth=0` produces an instant flick; aim lock ignores reaction time. This is
behavioural detection, not signature detection.

Recommendation: default smoothing to a non-zero value and document that 0 is
riskier.

## What changed in this release

- `instant_search` added to the external menu; it only shortens fast-loot to the
  existing 50 ms minimum, no new memory writes.
- `aa_skip_civilian` added; it filters by the replicated role name in
  `rr_aim_pick`, no extra reads.
- Internal updater now looks at `auexsdll/RRSchwaINTERNAL` first, then
  `auexsdll/schwa-update`.
- No change to the injection method in this release.

## Honest conclusion

The most probable cause of the two bans is the driver route (finding 1), followed
by the dropped public injector (finding 2) and the fixed pipe name (finding 3).
Menu features alone rarely produce an instant ban; a mapped `WmPort` driver and
a known injector do. Until the internal build stops using the mapped driver, it
should be sold as high-risk.
