# FW 2.03: leaving `snapshot` and macOS operating notes

Field notes from one retail ZV-E10 (Gen 1, firmware 2.03, `warm.mode=2`, `warm.ignore_drop=1`) driven from an Apple Silicon Mac, English prebuilt plugin. Everything here is **one device, one run**. "Verified" means observed on that unit. "Not verified" means exactly that. `nflasha5` was never written. On this unit the plugin file in `/log` and `/setting/kemco.txt` were written outside `probe_zve10_runtime.py` (see section 5); the documented tool path was not what produced the result below.

Read `SKILL.md` first. This page only adds what it does not say.

## 1. Operating rules on macOS

| Rule | Why |
|---|---|
| Run camtool as `sudo -H uv run ...` | libusb access needed root on macOS in these runs; `-H` was used with it each time. |
| One short command per run (`cam.py sh -t 20 "<cmd>"`) | A second connection right after the first often loses the camera. Long `sh` commands (about 35 s or more) time out. |
| After every session the camera falls back to Playback. Unplug USB, replug, and wait until `ioreg -p IOUSB -l \| rg idProduct` shows `3477` (0x0D95), about 30 s. **Do not switch the camera off and on for this** | This is normal, not a fault, and the camera is still running. Running the next command before it re-enumerates fails. Power-cycle only when a step below asks for it (section 3 and the cold boot after install); each extra off/on is a suspend or reboot that proves nothing and can change the boot state you are trying to read. |
| Insert the SD card first | The plugin gate needs a card; removing it is also the kill switch. |
| Do not run two USB commands at once | Same as `AGENTS.md` guardrail 2. |

The camera shell is minimal. There is no `command`, `printf`, `wc`, `tr` or `head`, and `dd` lacks `conv=notrunc` (a `dd` write can truncate the target). Call tools as `busybox <tool>` (for example `busybox md5sum`, `busybox sed`, `busybox dmesg`). Do not use `dd` to patch files.

## 2. Read-only baseline (verified)

Run each line as its own command:

```sh
cat /proc/cmdline
cat /proc/ssboot/state; pidof im.elf
busybox dmesg | busybox grep -i -E 'WARMBOOT|liro resume'
```

How to read it:

- `ssboot` state `snapshot`, a constant `im.elf` PID across power cycles, and `liro resume (WBI)` in dmesg mean the camera is resuming a memory image. `bootin.elf` and `preload` do not run, so the plugin will not load.
- `idle` means a normal cold start. The plugin can load.
- On this unit: `warm.mode=2`, `warm.ignore_drop=1`, `snapshot`, PID 157, and `WARMBOOT` / `liro resume (WBI)` lines.
- `warm.ignore_drop=1` was **not** the blocker. Units with this flag and `idle` load the plugin (issues #16 and #27 report this).

## 3. Leaving `snapshot` without writing flash (verified once)

Sequence that worked:

1. `echo 1 > /sys/power/image_drop` (write-only; `cat` of it prints nothing).
2. Power off with the **power switch** (normal shutdown). Wait for the lamp to go out, then 15 s more.
3. Unplug USB, remove the battery for **10 s**, reinsert, power on.
4. Check section 2 again. Expected: `idle`, a new PID (157 became 151 here), small uptime.

What did **not** work on the same unit: `echo 0 > /sys/power/image_mode` and pulling the battery while the camera was running. It came back `snapshot`, same PID, `image_mode` back at 2.

Why this order: the drop request has to be present when the camera shuts down normally, and the battery pull then forces a real cold boot. I did not isolate which part is the deciding one. I only know that the sequence with a normal shutdown worked and the one without it did not. Issue #45 reports a similar sequence on 2.02.

Do not write `nflasha5` or run `ud_wbi_drop.elf` for this. Without a Pico there is no tested way back if the WBI header is damaged.

## 4. A power-switch shutdown is only a suspend

After a normal switch-off the camera suspends; uptime keeps counting and `preload` is not re-applied. Only pulling the battery gives a real cold boot. Compare timestamps (camera `uptime` against your own clock) instead of trusting that an uptime is small. I once wrongly concluded "persistence passed" from an uptime without checking the clock.

## 5. Timeouts and Playback drops on macOS (what was observed)

Use `tools/probe_zve10_runtime.py` for stage, enable and uninstall, as `SKILL.md` says. This section only records what went wrong on this Mac, so you know what to expect and when to stop.

- `probe_zve10_runtime.py --check` step 1/3 passed (`ZVP_CAM_OK`). The later long `sh` steps of `--check` and of `--preload-status` timed out or dropped the camera to Playback. That run used the Astra camtool `7e459aa` and a probe from before the longer timeouts in `9fc4cda`. Those newer timeouts were **not** tried on this Mac.
- With the public camtool `8b5db24`, `info` worked on macOS, but a second `sh` right after it lost the camera.
- After a timeout, the probe killed `uv` but its Python child kept running as root for about a minute. Check with `ps aux | rg cam.py` and wait for it to exit before the next USB command, or the next run fails for no visible reason.
- What to do: replug the USB cable (not the camera's power), wait for `3477` (section 1), run **one** command, replug again. If a long step keeps timing out, stop and report it instead of working around it.

On this unit the plugin file and `warm.mode=0` were put in place with short manual commands because of those timeouts, with the owner's explicit approval. That path skips the tool's anchor check, SHA-256 rollback, backup, `/tmp/jiritsu` cleanup and `zvp_boot_guard` reset, so it is not documented here and not recommended. Whether the current `main` probe commands run to completion on a Mac is **not verified**.

### 5.1 Second unit: FW 2.02, probe with USB wait (verified once)

On a second ZV-E10 (Gen 1, FW 2.02, `warm.mode=2`, `warm.ignore_drop=1`, Apple Silicon Mac, English prebuilt) `probe_zve10_runtime.py` now waits on macOS until the camera is back on USB (`ioreg`, PID `0D95` or `0336`) before every `cam.py` call, and asks you to replug the cable if it does not come back within 20 s. With that, `--check`, `--stage-tmp`, `--enable-preload`, `--enable-coldboot` and `--preload-status` ran to completion through the tool, including the kemco backup and SHA-256 readback. Each step needed one to five replugs. Commands were run as `sudo -H uv run ...` in Terminal.app.

A battery pull alone did not leave `snapshot` on this unit. The sequence from section 3 (`image_drop`, power switch off, battery out) did, and the plugin loaded.

## 6. Success check (verified)

After the final cold boot: `ssboot` `idle`; `cat /proc/cmdline` shows `warm.mode=0` if you enabled cold boot; the plugin library appears in `/proc/<im.elf PID>/maps`; `/log/zve10plugin.log` exists. `im.elf` had `PPid=1` here and the plugin still loaded, so `PPid=1` alone does not mean "not injected" (cf. #37).

## 7. Not verified

- Whether `warm.mode=0` is needed at all once the unit is `idle`. I wrote it and installed the plugin in the same boot and did not test `idle` + `warm.mode=2` + plugin.
- Whether the next normal shutdown with `warm.mode=2` writes a new WBI image and returns the unit to `snapshot`.
- The statement in `SKILL.md` that a normal shutdown after the first cold start keeps the plugin in the new snapshot.
- Anything on 2.02, or on a unit without `warm.ignore_drop=1`.
- `--stage-tmp`, `--enable-preload` and `--enable-coldboot` from current `main` on a Mac (section 5).

## 8. Remove

- Kill switch: take out the SD card (no card, plugin off).
- Uninstall: `probe_zve10_runtime.py --uninstall` (or `--disable-preload` to restore stock `dmode=3` and empty `preload` only). Alternatively create an empty `ZVP_UNINSTALL` file in the SD card root and boot once, as `SKILL.md` describes. Afterwards check with `cat /setting/mode/dmode`; it should print `3`.
- Return to stock warm boot: `probe_zve10_runtime.py --restore-warmboot`.
- Do not select "Full 2K (Mode 10)" on the Gate page (issue #31, boot loop).
