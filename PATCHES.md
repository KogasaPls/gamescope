# Patches in this fork

This fork carries a patch stack on top of upstream
[gamescope](https://github.com/ValveSoftware/gamescope). Most of the patches
target the nested Wayland backend, that is, gamescope running as a window on a
wlroots compositor such as sway. The DRM and OpenVR backends are not tested
here.

Branches:

- `patched/full-stack` is upstream plus every patch below, in order.
- `topic/<name>` is one patch applied to upstream together with the patches
  it depends on. Bug fixes and carried upstream pull requests come first in
  the stack and depend only on each other, so their topics are suitable for
  an upstream pull request; a local patch's topic may carry other patches.
- `master` is the upstream commit the stack is based on, plus this page and
  the README note that links to it.

Each patch is one of five kinds:

- **nested**: behaviour of gamescope nested under a Wayland host.
- **compat**: a workaround for a specific piece of software (lsfg-vk, GTK3).
- **feature**: a new command-line option.
- **fix**: an upstream bug, in shared code or in one backend.
- **build**: build system and test infrastructure.

This page is generated from the `Patch-*` trailers of each commit on
`patched/full-stack`, so it describes the stack as published.

The stack has 50 patches on upstream commit `8a180a3f (2026-12-02, wlserver: remove the clipboard selection listener on shutdown)`.

## Index

| # | Patch | Kind | Source |
|---|-------|------|--------|
| 01 | [`patch-tests`](#patch-tests) | build | this fork |
| 02 | [`rendervulkan-private-booleans`](#rendervulkan-private-booleans) | fix | [#2247](https://github.com/ValveSoftware/gamescope/issues/2247) (Hans-Kristian Arntzen) |
| 03 | [`held-button-focus`](#held-button-focus) | fix | this fork |
| 04 | [`confine-region`](#confine-region) | fix | this fork |
| 05 | [`presentation-feedback-cancel`](#presentation-feedback-cancel) | fix | this fork |
| 06 | [`modifier-forwarding`](#modifier-forwarding) | fix | [#2273](https://github.com/ValveSoftware/gamescope/issues/2273) (bjornmp), with follow-up fixes |
| 07 | [`format32-long`](#format32-long) | fix | this fork |
| 08 | [`fullscreen-null-connector`](#fullscreen-null-connector) | fix | this fork |
| 09 | [`fast-math-scope`](#fast-math-scope) | fix | [#1494](https://github.com/ValveSoftware/gamescope/issues/1494) (sharkautarch), reworked |
| 10 | [`icon-validation`](#icon-validation) | fix | this fork |
| 11 | [`atomic-output-globals`](#atomic-output-globals) | fix | this fork |
| 12 | [`null-fb-present`](#null-fb-present) | fix | this fork |
| 13 | [`subsurface-scale`](#subsurface-scale) | fix | this fork |
| 14 | [`image-description-leak`](#image-description-leak) | fix | this fork |
| 15 | [`image-description-ready`](#image-description-ready) | fix | this fork |
| 16 | [`pipewire-capture-pacing`](#pipewire-capture-pacing) | fix | this fork |
| 17 | [`wayland-client-buffer`](#wayland-client-buffer) | fix | Same bounded buffer adjustment as https://github.com/swaywm/sway/pull/8532 and https://github.com/labwc/labwc/pull/3400 |
| 18 | [`modifier-max-extent`](#modifier-max-extent) | fix | [#2049](https://github.com/ValveSoftware/gamescope/issues/2049) (njdom24), reworked |
| 19 | [`ewmh-maximize-desktop`](#ewmh-maximize-desktop) | compat | [#2533](https://github.com/ValveSoftware/gamescope/issues/2533) (eerii), the part upstream's 7d957c51 left out |
| 20 | [`cursor-surface-scale`](#cursor-surface-scale) | nested | [#2441](https://github.com/ValveSoftware/gamescope/issues/2441) (connormclaud), reworked |
| 21 | [`pipewire-reconnect`](#pipewire-reconnect) | fix | [#2522](https://github.com/ValveSoftware/gamescope/issues/2522) (unsound-mint), reworked |
| 22 | [`pipewire-failed-buffers`](#pipewire-failed-buffers) | fix | [#2460](https://github.com/ValveSoftware/gamescope/issues/2460) (Danielslay86), reworked |
| 23 | [`pipewire-shutdown`](#pipewire-shutdown) | fix | this fork |
| 24 | [`proc-stat-parse`](#proc-stat-parse) | fix | [#2498](https://github.com/ValveSoftware/gamescope/issues/2498) (connormclaud), in part |
| 25 | [`ordered-shutdown`](#ordered-shutdown) | fix | [#2498](https://github.com/ValveSoftware/gamescope/issues/2498) (connormclaud), reworked |
| 26 | [`wayland-error-shutdown`](#wayland-error-shutdown) | nested | [#2393](https://github.com/ValveSoftware/gamescope/issues/2393) (adamsjo95), reworked |
| 27 | [`wsi-flagged-queues`](#wsi-flagged-queues) | fix | https://github.com/Joshua-Ashton/vkroots/pull/17 |
| 28 | [`adaptive-sync-fifo-cap`](#adaptive-sync-fifo-cap) | fix | this fork |
| 29 | [`color-manager-gate`](#color-manager-gate) | nested | this fork |
| 30 | [`content-driven-hdr`](#content-driven-hdr) | nested | this fork |
| 31 | [`track-app-size`](#track-app-size) | feature | this fork |
| 32 | [`output-ring-gate`](#output-ring-gate) | nested | this fork |
| 33 | [`keep-toplevel-mapped`](#keep-toplevel-mapped) | nested | this fork |
| 34 | [`exit-when-empty`](#exit-when-empty) | feature | this fork |
| 35 | [`tearing-hints`](#tearing-hints) | nested | this fork |
| 36 | [`content-type`](#content-type) | nested | this fork |
| 37 | [`pointer-focus-churn`](#pointer-focus-churn) | nested | this fork |
| 38 | [`host-selection-sync`](#host-selection-sync) | nested | this fork |
| 39 | [`host-xtest-mouse`](#host-xtest-mouse) | nested | this fork |
| 40 | [`adaptive-sync-launch-tag`](#adaptive-sync-launch-tag) | nested | this fork |
| 41 | [`pipewire-capture-limits`](#pipewire-capture-limits) | feature | this fork |
| 42 | [`pipewire-device-local`](#pipewire-device-local) | feature | this fork |
| 43 | [`pipewire-async-capture`](#pipewire-async-capture) | feature | this fork |
| 44 | [`hdr-offer-from-host`](#hdr-offer-from-host) | nested | this fork |
| 45 | [`capture-tonemap`](#capture-tonemap) | feature | this fork |
| 46 | [`nested-scanout-feedback`](#nested-scanout-feedback) | nested | this fork |
| 47 | [`nested-feedback-content-plane`](#nested-feedback-content-plane) | nested | this fork |
| 48 | [`confine-forced-grab`](#confine-forced-grab) | nested | this fork |
| 49 | [`nested-host-syncobj`](#nested-host-syncobj) | nested | this fork |
| 50 | [`nested-host-frame-log`](#nested-host-frame-log) | nested | this fork |

## Runtime switches

Patches not listed here have no switch and change behaviour unconditionally.

| Switch | Effect | Patch |
|--------|--------|-------|
| `shutdown_grace_period_ms=<ms>` | how long a terminating signal waits for the launched processes before killing them (10000 by default); 0 shuts down at once | [`ordered-shutdown`](#ordered-shutdown) |
| `--track-app-size` | opt-in | [`track-app-size`](#track-app-size) |
| `track_app_size_debug=1` | logs viewport changes | [`track-app-size`](#track-app-size) |
| `wayland_output_ring_backpressure=0` | disables the gate | [`output-ring-gate`](#output-ring-gate) |
| `--exit-when-empty[=seconds]` | opt-in; the default grace period is 30 seconds | [`exit-when-empty`](#exit-when-empty) |
| `GAMESCOPE_WAYLAND_XTEST_MOUSE=1` | opt-in, read at startup | [`host-xtest-mouse`](#host-xtest-mouse) |
| `--adaptive-sync` | tag the outer Wayland toplevel at creation. | [`adaptive-sync-launch-tag`](#adaptive-sync-launch-tag) |
| `--pipewire-capture-size WIDTHxHEIGHT` | bound the advertised capture size while preserving aspect ratio. | [`pipewire-capture-limits`](#pipewire-capture-limits) |
| `--pipewire-capture-fps FPS` | cap the capture cadence without changing display refresh. | [`pipewire-capture-limits`](#pipewire-capture-limits) |
| `gamescope_pipewire_device_local=1` | prefer device-local PipeWire DMA-BUF capture textures. | [`pipewire-device-local`](#pipewire-device-local) |
| `capture_sdr_white_nits` | luminance in nits shown as white (default 500). | [`capture-tonemap`](#capture-tonemap) |
| `capture_hdr_peak_nits` | source peak for the BT.2390 roll-off; 0 disables it. | [`capture-tonemap`](#capture-tonemap) |
| `capture_tonemap_operator` | 1 luma, 2 independent, 3 max channel (default). | [`capture-tonemap`](#capture-tonemap) |
| `--force-grab-cursor` | confines the host pointer to the window while the app shows a cursor, locks it in relative mode | [`confine-forced-grab`](#confine-forced-grab) |
| `wayland_explicit_sync` | enable host DRM syncobj when available (default on) | [`nested-host-syncobj`](#nested-host-syncobj) |
| `GAMESCOPE_HOST_FRAME_LOG` | create a CSV at this new path | [`nested-host-frame-log`](#nested-host-frame-log) |

## Nested Wayland backend

### cursor-surface-scale

Patch 20, [`f7a4e10c`](https://github.com/KogasaPls/gamescope/commit/f7a4e10c954d01bff5b4596dda56b96e1b301342): WaylandBackend: reuse the cursor surface and scale it to the host's fractional scale

Releases cursor buffers on the host's release event and reuses the nested cursor surface, scaling it with a viewport so it stays sharp at fractional scales.

- **Source:** [#2441](https://github.com/ValveSoftware/gamescope/issues/2441) (connormclaud), reworked.
- **Upstream issues:** [#2428](https://github.com/ValveSoftware/gamescope/issues/2428), [#2432](https://github.com/ValveSoftware/gamescope/issues/2432).
- **Depends on:** [`subsurface-scale`](#subsurface-scale).
- **Standalone branch:** [`topic/cursor-surface-scale`](https://github.com/KogasaPls/gamescope/tree/topic/cursor-surface-scale).

### wayland-error-shutdown

Patch 26, [`c9d68dc6`](https://github.com/KogasaPls/gamescope/commit/c9d68dc6d0438e85cf5321a505d02415c8984aa1): WaylandBackend: shut down instead of aborting on host Wayland errors

Raises SIGTERM and stops the input thread when the host Wayland connection fails or hangs up, instead of aborting with a core dump, so the launched game is asked to exit before Xwayland goes away. The buffers the dead host held are released, so clients keep presenting during the grace period.

- **Source:** [#2393](https://github.com/ValveSoftware/gamescope/issues/2393) (adamsjo95), reworked.
- **Depends on:** [`ordered-shutdown`](#ordered-shutdown).
- **Standalone branch:** [`topic/wayland-error-shutdown`](https://github.com/KogasaPls/gamescope/tree/topic/wayland-error-shutdown).

### color-manager-gate

Patch 29, [`fe74f5e0`](https://github.com/KogasaPls/gamescope/commit/fe74f5e03d97298e88effbf9cacb2553529812a1): WaylandBackend: gate wp_color_manager features individually

Checks each wp_color_manager_v1 feature where it is used instead of requiring all of them up front, which disables nested HDR on hosts such as sway 1.13 that implement only part of the protocol. Also guards two requests that are fatal protocol errors on such hosts.

- **Obsolete when:** wlroots implements set_primaries, set_luminances, extended_target_volume and windows_scrgb, and sway enables them.
- **Depends on:** [`patch-tests`](#patch-tests), [`icon-validation`](#icon-validation), [`image-description-ready`](#image-description-ready), [`cursor-surface-scale`](#cursor-surface-scale).
- **Standalone branch:** [`topic/color-manager-gate`](https://github.com/KogasaPls/gamescope/tree/topic/color-manager-gate).

### content-driven-hdr

Patch 30, [`8fc32a41`](https://github.com/KogasaPls/gamescope/commit/8fc32a4189c5fd9e1a3c12b5acf0a3b64714a8df): steamcompmgr: drive the nested output's HDR from content without a remake

Opts the nested Wayland output into upstream's content-driven HDR. On every backend without a Vulkan swapchain, an HDR switch forces a frame rather than reallocating the output images.

- **Standalone branch:** [`topic/content-driven-hdr`](https://github.com/KogasaPls/gamescope/tree/topic/content-driven-hdr).

### output-ring-gate

Patch 32, [`22be1f8f`](https://github.com/KogasaPls/gamescope/commit/22be1f8ff954c5332cc38307af04659161224c49): WaylandBackend: gate the output ring on host buffer ownership

By default composites only into output buffers the host has released. Without it a nested session under GPU load renders into a buffer the host is still displaying, which shows as coloured corruption on AMD hardware with DCC.

- **Upstream issues:** [#1636](https://github.com/ValveSoftware/gamescope/issues/1636), [#1739](https://github.com/ValveSoftware/gamescope/issues/1739), [#1820](https://github.com/ValveSoftware/gamescope/issues/1820), [#2033](https://github.com/ValveSoftware/gamescope/issues/2033).
- **Switch:** `wayland_output_ring_backpressure=0`: disables the gate.
- **Depends on:** [`subsurface-scale`](#subsurface-scale), [`content-driven-hdr`](#content-driven-hdr), [`track-app-size`](#track-app-size), [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/output-ring-gate`](https://github.com/KogasaPls/gamescope/tree/topic/output-ring-gate).

### keep-toplevel-mapped

Patch 33, [`b9d3470c`](https://github.com/KogasaPls/gamescope/commit/b9d3470c772138e75a2c75723745494022aab49c): WaylandBackend: keep the toplevel mapped when there is nothing to show

Shows a black frame when no window has focus instead of unmapping the nested window, so a tiling host does not reflow its layout on every hide and show.

- **Depends on:** [`track-app-size`](#track-app-size).
- **Standalone branch:** [`topic/keep-toplevel-mapped`](https://github.com/KogasaPls/gamescope/tree/topic/keep-toplevel-mapped).

### tearing-hints

Patch 35, [`1c80190f`](https://github.com/KogasaPls/gamescope/commit/1c80190fa1702b963e3024be9b04dbb4e5d764a2): WaylandBackend: forward tearing hints to the host

Forwards gamescope's tearing decision to the host through wp_tearing_control_v1, so --immediate-flips works when nested. Tearing is reported only while the window is fullscreen, because sway honours the hint only then.

- **Depends on:** [`image-description-leak`](#image-description-leak), [`color-manager-gate`](#color-manager-gate), [`track-app-size`](#track-app-size).
- **Standalone branch:** [`topic/tearing-hints`](https://github.com/KogasaPls/gamescope/tree/topic/tearing-hints).

### content-type

Patch 36, [`7b020395`](https://github.com/KogasaPls/gamescope/commit/7b020395eb99e3e46116d78d345611551e3b0a4c): WaylandBackend: label the toplevel as game content

Marks the nested window as game content through wp_content_type_v1, which a host may use for scheduling or VRR policy.

- **Depends on:** [`tearing-hints`](#tearing-hints).
- **Standalone branch:** [`topic/content-type`](https://github.com/KogasaPls/gamescope/tree/topic/content-type).

### pointer-focus-churn

Patch 37, [`7a00a44d`](https://github.com/KogasaPls/gamescope/commit/7a00a44d12b9d6233e39ebde2da96c66b7fcd6b7): WaylandBackend: keep pointer input alive across host focus churn

Keeps pointer motion flowing after the host releases the pointer lock on focus loss, and releases held buttons and keys when the host pointer or keyboard leaves. Without it the cursor froze until the lock was re-established.

- **Depends on:** [`held-button-focus`](#held-button-focus), [`presentation-feedback-cancel`](#presentation-feedback-cancel), [`wayland-error-shutdown`](#wayland-error-shutdown), [`output-ring-gate`](#output-ring-gate), [`content-type`](#content-type).
- **Standalone branch:** [`topic/pointer-focus-churn`](https://github.com/KogasaPls/gamescope/tree/topic/pointer-focus-churn).

### host-selection-sync

Patch 38, [`951b2146`](https://github.com/KogasaPls/gamescope/commit/951b214661a3c7c366532f71d8e95f8c99ad1a91): WaylandBackend: sync host selections into the nested session

Syncs the clipboard and primary selection between the host and the nested session through ext-data-control-v1 or wlr-data-control; host offers are read eagerly. A host without data control keeps upstream's outbound seat path. Host clipboard copies also reach gamescope's Wayland clients. Text only. Raises the wayland-protocols requirement to 1.39.

- **Depends on:** [`patch-tests`](#patch-tests), [`content-type`](#content-type).
- **Standalone branch:** [`topic/host-selection-sync`](https://github.com/KogasaPls/gamescope/tree/topic/host-selection-sync).

### host-xtest-mouse

Patch 39, [`0995b619`](https://github.com/KogasaPls/gamescope/commit/0995b619d14568d46638026c39f520295fdffbc6): WaylandBackend: bridge host XTEST mouse and keyboard input

Experimental opt-in host XTEST mouse and keyboard bridge for external Steam Input on the Wayland backend. Captures XTEST devices while focused and forwards relative motion and held keys, with a composited cursor for ungrabbed mouse movement.

- **Switch:** `GAMESCOPE_WAYLAND_XTEST_MOUSE=1`: opt-in, read at startup.
- **Depends on:** [`patch-tests`](#patch-tests), [`modifier-forwarding`](#modifier-forwarding), [`wayland-client-buffer`](#wayland-client-buffer), [`pointer-focus-churn`](#pointer-focus-churn), [`host-selection-sync`](#host-selection-sync).
- **Standalone branch:** [`topic/host-xtest-mouse`](https://github.com/KogasaPls/gamescope/tree/topic/host-xtest-mouse).

### adaptive-sync-launch-tag

Patch 40, [`71a176aa`](https://github.com/KogasaPls/gamescope/commit/71a176aad3d0350567cde8de8e4cc3acae4d0ac3): WaylandBackend: tag adaptive-sync launches

Tag native Wayland toplevels with adaptive-sync when adaptive sync is enabled at window creation, letting compositor rules opt in only requesting launches. Runtime preference changes do not retag the window.

- **Switch:** `--adaptive-sync`: tag the outer Wayland toplevel at creation..
- **Depends on:** [`host-selection-sync`](#host-selection-sync).
- **Standalone branch:** [`topic/adaptive-sync-launch-tag`](https://github.com/KogasaPls/gamescope/tree/topic/adaptive-sync-launch-tag).

### hdr-offer-from-host

Patch 44, [`51d71546`](https://github.com/KogasaPls/gamescope/commit/51d71546f934bb57f42c053d9a60ab006f89c5a7): WaylandBackend: offer HDR to clients from the host's capability

Offers HDR to clients, through the WSI layer's feedback property and DXVK_HDR, whenever --hdr-enabled is set and the nested host accepts HDR10, instead of from the host's first preferred image description, which can describe SDR for the first second.

- **Depends on:** [`patch-tests`](#patch-tests), [`format32-long`](#format32-long), [`color-manager-gate`](#color-manager-gate), [`host-xtest-mouse`](#host-xtest-mouse).
- **Standalone branch:** [`topic/hdr-offer-from-host`](https://github.com/KogasaPls/gamescope/tree/topic/hdr-offer-from-host).

### nested-scanout-feedback

Patch 46, [`77f8af1e`](https://github.com/KogasaPls/gamescope/commit/77f8af1e812c2ba00f3b2b587f62dc077380ab7a): wayland: offer nested clients the host's scanout tranche

Passes the host's per-surface scanout tranche on to the client whose buffer a plane shows, so a fullscreen game allocates buffers the host can scan out directly instead of compositing them. Binds linux-dmabuf version 4 on the host for it.

- **Depends on:** [`confine-region`](#confine-region), [`hdr-offer-from-host`](#hdr-offer-from-host), [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/nested-scanout-feedback`](https://github.com/KogasaPls/gamescope/tree/topic/nested-scanout-feedback).

### nested-feedback-content-plane

Patch 47, [`5ced89f8`](https://github.com/KogasaPls/gamescope/commit/5ced89f88d9531beaa95a71a3978a05f9282960a): wayland: request presentation feedback on the content plane

Requests presentation feedback on the plane that shows the app, so letterboxed and upscaled nested windows still report presentation. This turns on host-VRR detection for those windows, and with it the adaptive-sync FIFO cap and VRR frame timing.

- **Depends on:** [`host-xtest-mouse`](#host-xtest-mouse), [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/nested-feedback-content-plane`](https://github.com/KogasaPls/gamescope/tree/topic/nested-feedback-content-plane).

### confine-forced-grab

Patch 48, [`ff964219`](https://github.com/KogasaPls/gamescope/commit/ff964219b87c53fdbfe7ca79bea9771456791d63): wayland: confine the host cursor under --force-grab-cursor

Makes --force-grab-cursor on the Wayland backend confine the host pointer to the window while the app shows a cursor and lock it only for relative mouse mode, so the host draws the cursor on its cursor plane and can scan the game out directly instead of compositing a gamescope cursor subsurface.

- **Switch:** `--force-grab-cursor`: confines the host pointer to the window while the app shows a cursor, locks it in relative mode.
- **Depends on:** [`host-xtest-mouse`](#host-xtest-mouse).
- **Standalone branch:** [`topic/confine-forced-grab`](https://github.com/KogasaPls/gamescope/tree/topic/confine-forced-grab).

### nested-host-syncobj

Patch 49, [`7c20678b`](https://github.com/KogasaPls/gamescope/commit/7c20678bd11bc56288e9ace54fb285ecb805226f): wayland: pass frame readiness and retirement to the host with DRM syncobjs

Gives the host compositor a frame-specific acquire fence and keeps each attached image in use until its host release point signals.

- **Switch:** `wayland_explicit_sync`: enable host DRM syncobj when available (default on).
- **Depends on:** [`keep-toplevel-mapped`](#keep-toplevel-mapped), [`adaptive-sync-launch-tag`](#adaptive-sync-launch-tag), [`nested-scanout-feedback`](#nested-scanout-feedback), [`nested-feedback-content-plane`](#nested-feedback-content-plane).
- **Standalone branch:** [`topic/nested-host-syncobj`](https://github.com/KogasaPls/gamescope/tree/topic/nested-host-syncobj).

### nested-host-frame-log

Patch 50, [`f3f65ec2`](https://github.com/KogasaPls/gamescope/commit/f3f65ec2e0a02417409e19913593f3cfd8499484): wayland: log host presentation feedback for frame timing measurements

Pairs each host presentation result with its root commit timestamp for measuring frame intervals and submission-to-display delay.

- **Switch:** `GAMESCOPE_HOST_FRAME_LOG`: create a CSV at this new path.
- **Depends on:** [`nested-host-syncobj`](#nested-host-syncobj).
- **Standalone branch:** [`topic/nested-host-frame-log`](https://github.com/KogasaPls/gamescope/tree/topic/nested-host-frame-log).

## Compatibility with specific software

### ewmh-maximize-desktop

Patch 19, [`48ff8110`](https://github.com/KogasaPls/gamescope/commit/48ff8110537f31137c4edbd0521df7fe16bab8b1): steamcompmgr: fill the output with maximized desktop windows

Makes maximized desktop windows (no app ID) that set size hints fill the output, as upstream already does for windows with an app ID.

- **Source:** [#2533](https://github.com/ValveSoftware/gamescope/issues/2533) (eerii), the part upstream's 7d957c51 left out.
- **Standalone branch:** [`topic/ewmh-maximize-desktop`](https://github.com/KogasaPls/gamescope/tree/topic/ewmh-maximize-desktop).

## New options

### track-app-size

Patch 31, [`dcbe5988`](https://github.com/KogasaPls/gamescope/commit/dcbe598807d346d2178e9c29841e5d42a19eba67): WaylandBackend: add --track-app-size

Adds --track-app-size, which resizes the nested window to follow the focused app's window instead of letterboxing the app inside a fixed output. Meant for apps whose window changes size, such as RuneLite, on a host that lets the window float. Implies --max-scale 1.

- **Switch:** `--track-app-size`: opt-in.
- **Switch:** `track_app_size_debug=1`: logs viewport changes.
- **Depends on:** [`patch-tests`](#patch-tests), [`null-fb-present`](#null-fb-present), [`pipewire-shutdown`](#pipewire-shutdown).
- **Standalone branch:** [`topic/track-app-size`](https://github.com/KogasaPls/gamescope/tree/topic/track-app-size).

### exit-when-empty

Patch 34, [`d7570dd8`](https://github.com/KogasaPls/gamescope/commit/d7570dd8036e2ec9ba1dc7759342527edac4f8d4): steamcompmgr: exit after a grace period with no client window

Adds --exit-when-empty, which exits once every connector has lacked a displayable focus window for a grace period. Launchers such as Battle.net keep helper processes running after their window closes, which otherwise leaves an empty gamescope window open.

- **Switch:** `--exit-when-empty[=seconds]`: opt-in; the default grace period is 30 seconds.
- **Depends on:** [`patch-tests`](#patch-tests), [`ordered-shutdown`](#ordered-shutdown), [`track-app-size`](#track-app-size), [`keep-toplevel-mapped`](#keep-toplevel-mapped).
- **Standalone branch:** [`topic/exit-when-empty`](https://github.com/KogasaPls/gamescope/tree/topic/exit-when-empty).

### pipewire-capture-limits

Patch 41, [`635a7141`](https://github.com/KogasaPls/gamescope/commit/635a714126da666f18afc1cc653e8dc3e5930a14): pipewire: add opt-in capture size and rate limits

Adds launch limits for PipeWire capture size and rate independently of game resolution and refresh.

- **Switch:** `--pipewire-capture-size WIDTHxHEIGHT`: bound the advertised capture size while preserving aspect ratio..
- **Switch:** `--pipewire-capture-fps FPS`: cap the capture cadence without changing display refresh..
- **Depends on:** [`pipewire-capture-pacing`](#pipewire-capture-pacing), [`pipewire-shutdown`](#pipewire-shutdown), [`track-app-size`](#track-app-size).
- **Standalone branch:** [`topic/pipewire-capture-limits`](https://github.com/KogasaPls/gamescope/tree/topic/pipewire-capture-limits).

### pipewire-device-local

Patch 42, [`f4eb0c7c`](https://github.com/KogasaPls/gamescope/commit/f4eb0c7c831c96e9416ad34819d63620d6660c2d): pipewire: restore opt-in device-local capture buffers

Allows direct PipeWire DMA-BUF capture to use device-local memory with a host-visible fallback.

- **Switch:** `gamescope_pipewire_device_local=1`: prefer device-local PipeWire DMA-BUF capture textures..
- **Depends on:** [`pipewire-failed-buffers`](#pipewire-failed-buffers), [`pipewire-capture-limits`](#pipewire-capture-limits).
- **Standalone branch:** [`topic/pipewire-device-local`](https://github.com/KogasaPls/gamescope/tree/topic/pipewire-device-local).

### pipewire-async-capture

Patch 43, [`b34f0dab`](https://github.com/KogasaPls/gamescope/commit/b34f0dab2676abf168dcf747536d0a00d1029526): pipewire: publish capture after GPU completion without blocking display

Lets the PipeWire worker publish completed capture frames while the compositor continues processing display events.

- **Depends on:** [`pipewire-capture-limits`](#pipewire-capture-limits).
- **Standalone branch:** [`topic/pipewire-async-capture`](https://github.com/KogasaPls/gamescope/tree/topic/pipewire-async-capture).

### capture-tonemap

Patch 45, [`f417e8ef`](https://github.com/KogasaPls/gamescope/commit/f417e8efd5a020be86175d87ec4d1797ef33a4d0): steamcompmgr: make HDR to SDR capture tone mapping configurable

Makes the HDR to SDR mapping of PipeWire capture and SDR screenshots configurable: the luminance shown as white, and an optional BT.2390 roll-off of highlights from a given peak instead of clipping above 500 nits.

- **Switch:** `capture_sdr_white_nits`: luminance in nits shown as white (default 500)..
- **Switch:** `capture_hdr_peak_nits`: source peak for the BT.2390 roll-off; 0 disables it..
- **Switch:** `capture_tonemap_operator`: 1 luma, 2 independent, 3 max channel (default)..
- **Depends on:** [`patch-tests`](#patch-tests), [`hdr-offer-from-host`](#hdr-offer-from-host), [`pipewire-reconnect`](#pipewire-reconnect), [`pipewire-device-local`](#pipewire-device-local).
- **Standalone branch:** [`topic/capture-tonemap`](https://github.com/KogasaPls/gamescope/tree/topic/capture-tonemap).

## Bug fixes

### rendervulkan-private-booleans

Patch 02, [`0ca1692e`](https://github.com/KogasaPls/gamescope/commit/0ca1692e347fcb712d87ca7eb4698d1396451bdc): rendervulkan: Add missing private booleans.

Declares the fields Mesa reads from its private WSI structs, so RADV no longer reads uninitialised bytes that can turn on implicit sync for imported buffers.

- **Source:** [#2247](https://github.com/ValveSoftware/gamescope/issues/2247) (Hans-Kristian Arntzen).
- **Standalone branch:** [`topic/rendervulkan-private-booleans`](https://github.com/KogasaPls/gamescope/tree/topic/rendervulkan-private-booleans).

### held-button-focus

Patch 03, [`050734ee`](https://github.com/KogasaPls/gamescope/commit/050734ee892e7dd995e11db2b401a8e32dbd7fa9): wlserver: hold pointer focus while a button is held

Defers a pointer focus change until the last held mouse button is released, as an implicit grab. wlroots forgets held buttons when focus moves and drops their release, which left clients with a stuck button.

- **Standalone branch:** [`topic/held-button-focus`](https://github.com/KogasaPls/gamescope/tree/topic/held-button-focus).

### confine-region

Patch 04, [`64b60b4c`](https://github.com/KogasaPls/gamescope/commit/64b60b4c40bc93a7c3c74bd34f7815d6810f7763): wlserver: canonicalize the confine region and clamp inside it

Initialises the pointer confine region and ignores zero-area regions, which pixman reports as non-empty and which froze the pointer until the window was resized. Also keeps the activation warp and motion that starts outside the region inside it.

- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/confine-region`](https://github.com/KogasaPls/gamescope/tree/topic/confine-region).

### presentation-feedback-cancel

Patch 05, [`48a565b6`](https://github.com/KogasaPls/gamescope/commit/48a565b62a8e60f8fde6420f8fd6c1e46a179d7d): WaylandBackend: cancel presentation feedback with its plane

Destroys a plane's pending presentation feedback with the plane, so late feedback events no longer reference freed memory.

- **Standalone branch:** [`topic/presentation-feedback-cancel`](https://github.com/KogasaPls/gamescope/tree/topic/presentation-feedback-cancel).

### modifier-forwarding

Patch 06, [`936b4900`](https://github.com/KogasaPls/gamescope/commit/936b4900e77fdace53d8c4c8f146777ab228a944): wlserver: apply host modifiers through the group keyboard

Applies host modifiers through the group's keyboard and maps modifiers and layouts by name across host and nested keymaps.

- **Source:** [#2273](https://github.com/ValveSoftware/gamescope/issues/2273) (bjornmp), with follow-up fixes.
- **Upstream issues:** [#1740](https://github.com/ValveSoftware/gamescope/issues/1740), [#2032](https://github.com/ValveSoftware/gamescope/issues/2032).
- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/modifier-forwarding`](https://github.com/KogasaPls/gamescope/tree/topic/modifier-forwarding).

### format32-long

Patch 07, [`bee771b7`](https://github.com/KogasaPls/gamescope/commit/bee771b7a5d3eba20d5fdbf4269dd7e7f49e97aa): steamcompmgr: write format-32 properties from long arrays

Supplies Xlib format-32 properties as arrays of long, correcting array stride and scalar overreads on LP64.

- **Standalone branch:** [`topic/format32-long`](https://github.com/KogasaPls/gamescope/tree/topic/format32-long).

### fullscreen-null-connector

Patch 08, [`5cc92837`](https://github.com/KogasaPls/gamescope/commit/5cc92837e791916003b6382575579b4865c1266f): WaylandBackend: skip the fullscreen toggle with no current connector

Ignores the fullscreen hotkey when no connector is current, instead of dereferencing null on the input thread.

- **Standalone branch:** [`topic/fullscreen-null-connector`](https://github.com/KogasaPls/gamescope/tree/topic/fullscreen-null-connector).

### fast-math-scope

Patch 09, [`5b849900`](https://github.com/KogasaPls/gamescope/commit/5b849900b25c834d960fbf49629d68bf9c5df4f4): build: scope fast math to color_helpers.cpp

Builds only color_helpers.cpp with -ffast-math, and without LTO, instead of the whole project, so the compositor and renderer use IEEE floating point without slowing the colour LUT rebuild. The float sanitising guards are widened to cover -ffinite-math-only by testing the value of __FINITE_MATH_ONLY__, which GCC and Clang always define.

- **Source:** [#1494](https://github.com/ValveSoftware/gamescope/issues/1494) (sharkautarch), reworked.
- **Standalone branch:** [`topic/fast-math-scope`](https://github.com/KogasaPls/gamescope/tree/topic/fast-math-scope).

### icon-validation

Patch 10, [`88d86057`](https://github.com/KogasaPls/gamescope/commit/88d86057475d746ecfcc45371ad2ee849b66dd2f): backends: validate _NET_WM_ICON records before uploading an icon

Checks _NET_WM_ICON dimensions against the property's length and format before reading it, so a malformed icon cannot make a backend read past the buffer. Picks the largest icon up to 1024x1024 rather than the first.

- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/icon-validation`](https://github.com/KogasaPls/gamescope/tree/topic/icon-validation).

### atomic-output-globals

Patch 11, [`a015cd08`](https://github.com/KogasaPls/gamescope/commit/a015cd08273887753aaef51aafbb891706da4774): main: make the output size and HDR flag atomic

Makes the output size, refresh rate and HDR flag atomic. They are written on one thread and read on the input, capture and vblank threads, which is a data race.

- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/atomic-output-globals`](https://github.com/KogasaPls/gamescope/tree/topic/atomic-output-globals).

### null-fb-present

Patch 12, [`faf87392`](https://github.com/KogasaPls/gamescope/commit/faf87392b07f362c9a37d36a7e8bc7a291f6dcea): WaylandBackend: present no buffer for a texture without an fb

Composites a frame whose layer has no backend framebuffer, such as an override blit image in a format the backend cannot scan out, and presents no buffer for such a texture instead of dereferencing null.

- **Standalone branch:** [`topic/null-fb-present`](https://github.com/KogasaPls/gamescope/tree/topic/null-fb-present).

### subsurface-scale

Patch 13, [`8c59708a`](https://github.com/KogasaPls/gamescope/commit/8c59708a73744b7be0b9fa18b4af8d895532da93): WaylandBackend: scale subsurface positions as signed values

Scales subsurface positions as signed values, so a layer placed left of or above the nested output is no longer sent to the host as a large positive position. The fractional-scale conversions move into a tested helper with 64-bit arithmetic.

- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/subsurface-scale`](https://github.com/KogasaPls/gamescope/tree/topic/subsurface-scale).

### image-description-leak

Patch 14, [`9ded7767`](https://github.com/KogasaPls/gamescope/commit/9ded776738cac5898f51b05b64a1ab826a1d17c2): WaylandBackend: release the current image description with its plane

Destroys a plane's current wp_image_description_v1 when the plane is torn down, which leaked.

- **Standalone branch:** [`topic/image-description-leak`](https://github.com/KogasaPls/gamescope/tree/topic/image-description-leak).

### image-description-ready

Patch 15, [`5282d149`](https://github.com/KogasaPls/gamescope/commit/5282d1493a1274cffcfeb64e32e27809a29f6e86): WaylandBackend: wait for image descriptions to become ready

Waits for a wp_image_description_v1's ready event before setting it on a surface or querying it, as wp_color_management_v1 requires, and presents without one when the host answers failed instead of raising a fatal protocol error.

- **Standalone branch:** [`topic/image-description-ready`](https://github.com/KogasaPls/gamescope/tree/topic/image-description-ready).

### pipewire-capture-pacing

Patch 16, [`f8ab0d74`](https://github.com/KogasaPls/gamescope/commit/f8ab0d742156de8e335adcc8d425847857ead128): pipewire: pace capture to the negotiated framerate

Paces video capture to the consumer's negotiated framerate, independently of display refresh, and logs skipped capture attempts at debug severity when no buffer is free.

- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/pipewire-capture-pacing`](https://github.com/KogasaPls/gamescope/tree/topic/pipewire-capture-pacing).

### wayland-client-buffer

Patch 17, [`32def89b`](https://github.com/KogasaPls/gamescope/commit/32def89bbd86ee96518786d53d38d6bd2aeafab0): wlserver: allow bounded Wayland event bursts up to 1 MiB

Allow bounded input-event bursts up to 1 MiB so a temporarily busy nested Xwayland is not disconnected at the 4 KiB default limit.

- **Source:** Same bounded buffer adjustment as https://github.com/swaywm/sway/pull/8532 and https://github.com/labwc/labwc/pull/3400.
- **Obsolete when:** Upstream configures a suitable bounded Wayland client event buffer.
- **Standalone branch:** [`topic/wayland-client-buffer`](https://github.com/KogasaPls/gamescope/tree/topic/wayland-client-buffer).

### modifier-max-extent

Patch 18, [`ee3f2a91`](https://github.com/KogasaPls/gamescope/commit/ee3f2a91f3ca4bd934c3accfe6ca356d0dabda3e): rendervulkan: skip modifiers whose max extent is smaller than the image

Skip modifiers whose maximum image extent is smaller than the image when allocating flippable images, so a 4K nested output on RDNA no longer goes black with a modifier the driver cannot use at that size. Fail the allocation with an error when no modifier fits.

- **Source:** [#2049](https://github.com/ValveSoftware/gamescope/issues/2049) (njdom24), reworked.
- **Upstream issues:** [#1977](https://github.com/ValveSoftware/gamescope/issues/1977), [#2013](https://github.com/ValveSoftware/gamescope/issues/2013).
- **Standalone branch:** [`topic/modifier-max-extent`](https://github.com/KogasaPls/gamescope/tree/topic/modifier-max-extent).

### pipewire-reconnect

Patch 21, [`46ea4d10`](https://github.com/KogasaPls/gamescope/commit/46ea4d10dff8f0a7511b7ea6a273ef4ee7d0eae7): pipewire: reconnect the stream instead of exiting when it goes away

Reconnects the PipeWire stream when its node is destroyed or the stream errors, so consumers that find the node by name can capture again (a PipeWire daemon restart and clients holding the node id from gamescope_pipewire are not covered), and closes the races between steamcompmgr's buffer dequeue and buffer removal.

- **Source:** [#2522](https://github.com/ValveSoftware/gamescope/issues/2522) (unsound-mint), reworked.
- **Upstream issues:** [#2508](https://github.com/ValveSoftware/gamescope/issues/2508).
- **Depends on:** [`pipewire-capture-pacing`](#pipewire-capture-pacing).
- **Standalone branch:** [`topic/pipewire-reconnect`](https://github.com/KogasaPls/gamescope/tree/topic/pipewire-reconnect).

### pipewire-failed-buffers

Patch 22, [`2bda9189`](https://github.com/KogasaPls/gamescope/commit/2bda9189369ecffd261ef6d73398e2f70a59e00f): pipewire: don't crash when add_buffer fails

Keeps capture running when a PipeWire buffer fails to initialize, withholding that buffer from the consumer instead of dereferencing its missing state.

- **Source:** [#2460](https://github.com/ValveSoftware/gamescope/issues/2460) (Danielslay86), reworked.
- **Depends on:** [`pipewire-reconnect`](#pipewire-reconnect).
- **Standalone branch:** [`topic/pipewire-failed-buffers`](https://github.com/KogasaPls/gamescope/tree/topic/pipewire-failed-buffers).

### pipewire-shutdown

Patch 23, [`9e0f3604`](https://github.com/KogasaPls/gamescope/commit/9e0f3604eb6f2bb5be13291228cd0579564deb09): pipewire: stop the stream thread before the backend is destroyed

Stops the PipeWire stream thread before the backend is deleted at exit, so a stream renegotiation at that moment no longer calls into a destroyed backend.

- **Depends on:** [`pipewire-reconnect`](#pipewire-reconnect).
- **Standalone branch:** [`topic/pipewire-shutdown`](https://github.com/KogasaPls/gamescope/tree/topic/pipewire-shutdown).

### proc-stat-parse

Patch 24, [`29b0d89a`](https://github.com/KogasaPls/gamescope/commit/29b0d89a4e97ba25dd17be441108a9b9c131745f): Process: parse /proc stat after the command name and skip zombies

Parses /proc/<pid>/stat after the last ')' of the command name, so a child whose name contains a space is still found and signalled, and skips zombie children, which have already exited, while keeping a process whose main thread exited but other threads still run.

- **Source:** [#2498](https://github.com/ValveSoftware/gamescope/issues/2498) (connormclaud), in part.
- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/proc-stat-parse`](https://github.com/KogasaPls/gamescope/tree/topic/proc-stat-parse).

### ordered-shutdown

Patch 25, [`5d7df171`](https://github.com/KogasaPls/gamescope/commit/5d7df171bdf7edeec0bd48e2c3c2a52b32a34a9d): main: signal children first and keep the display alive on SIGTERM

On SIGTERM, SIGINT, SIGHUP or SIGQUIT, asks the launched processes to exit first and keeps Xwayland running until they have or a grace period passes, then kills what is left and shuts down; a second signal forces it. Closing the nested window over a Proton game no longer pulls the X server out from under it.

- **Source:** [#2498](https://github.com/ValveSoftware/gamescope/issues/2498) (connormclaud), reworked.
- **Upstream issues:** [#885](https://github.com/ValveSoftware/gamescope/issues/885).
- **Switch:** `shutdown_grace_period_ms=<ms>`: how long a terminating signal waits for the launched processes before killing them (10000 by default); 0 shuts down at once.
- **Depends on:** [`patch-tests`](#patch-tests), [`proc-stat-parse`](#proc-stat-parse).
- **Standalone branch:** [`topic/ordered-shutdown`](https://github.com/KogasaPls/gamescope/tree/topic/ordered-shutdown).

### wsi-flagged-queues

Patch 27, [`20afc18c`](https://github.com/KogasaPls/gamescope/commit/20afc18cb860647bdacaa5b883a96e1b5a6618d5): layer: backport flag-aware queue dispatch to Gamescope's vkroots header

Builds the WSI layer with the flagged-queue fix applied to Gamescope's selected vkroots header. This keeps Vulkan clients such as mpv from losing the queue dispatch on their first present.

- **Source:** https://github.com/Joshua-Ashton/vkroots/pull/17.
- **Obsolete when:** Gamescope pins vkroots with flag-aware queue registration and teardown.
- **Standalone branch:** [`topic/wsi-flagged-queues`](https://github.com/KogasaPls/gamescope/tree/topic/wsi-flagged-queues).

### adaptive-sync-fifo-cap

Patch 28, [`6d04d5b6`](https://github.com/KogasaPls/gamescope/commit/6d04d5b61e8be0e01f7dd7388a1705116eae4143): steamcompmgr: hold FIFO commits to one latch per refresh with adaptive sync

Holds a window's FIFO commits to one latch per refresh cycle while adaptive sync is active. Without it a vsync'd client runs far above the refresh rate, and lsfg-vk's generated frames are not paced at all.

- **Depends on:** [`patch-tests`](#patch-tests).
- **Standalone branch:** [`topic/adaptive-sync-fifo-cap`](https://github.com/KogasaPls/gamescope/tree/topic/adaptive-sync-fifo-cap).

## Build and tests

### patch-tests

Patch 01, [`6370022f`](https://github.com/KogasaPls/gamescope/commit/6370022f4a576ee6cec7643661f5fe8800c21dbc): tests: add the patch-stack test target

Adds a gamescope_patch_tests executable built from every tests/patch/test_*.cpp, so the header-only helpers the other patches add are unit tested without any patch editing tests/meson.build. Also adds a startup test that runs the built gamescope with --version, which catches defects that exist only in the linked binary, such as a log scope registered twice aborting before main.

- **Standalone branch:** [`topic/patch-tests`](https://github.com/KogasaPls/gamescope/tree/topic/patch-tests).
