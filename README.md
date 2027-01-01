# Lumenox 0.1.3

Low-latency HDMI preview for Linux. Reference setup is an iMac5,1 with a T7400,
3 GB RAM, RV530 128 MB and a MacroSilicon 345f:2130 on USB 2.0. Use a
single-plane V4L2 MJPG node delivering baseline YCbCr 4:2:2, progressive 16:9.
No recording, source switching during playback or automatic reconnect in 0.1.

## Debian 13 quick start

Close FFplay and other camera users. Run as your desktop user in the extracted folder.

    sh install-debian.sh
    ./build/lumenox --check-gl
    ./build/lumenox --profile 1080p50

The script uses sudo for apt, runs CTest, then installs ~/.local/bin/lumenox.
See below for the other installed files. No service or device rules are installed.
For a manual build with dependencies from install-debian.sh already present, run

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build -j2
    ctest --test-dir build --output-on-failure
    ./build/lumenox --demo --window

## Desktop launcher

Choose Lumenox from the multimedia menu or run `~/.local/bin/lumenox-launcher`.
The launcher uses FLTK 1.3. It scans accessible /dev/videoN nodes for
single-plane streaming capture and MJPG. It excludes metadata-only nodes.
It restores the selected device using a /dev/v4l/by-id symlink where available,
otherwise the node number (which may change). With no saved match it prefers
the USB3.0 Capture card name. Check the selection if multiple cards are attached.
Refresh rescans after connecting a device. Check permissions and close other
viewers if the list is empty. Enumeration cannot guarantee a particular
resolution, frame rate or JPEG subsampling. ALSA device names are editable
and input auto follows the selected USB video device.

Start preview saves the choices to $XDG_CONFIG_HOME/lumenox/settings
(default ~/.config/lumenox/settings) and replaces the launcher process with
the sibling CLI via execv. The launcher needs Linux /proc and a writable
configuration directory. Delete the settings file to reset preferences.
The CLI ignores these preferences, including when launched with no arguments.
Playback hotkeys affect only that session. Run from a terminal for errors
and performance logs. Reopen the launcher to change profiles.

The installer adds bin/lumenox, bin/lumenox-launcher,
share/applications/lumenox.desktop and share/icons/hicolor/scalable/apps/lumenox.svg
under ~/.local. Remove these four files to uninstall. The desktop entry uses
the absolute install prefix. Reinstall after moving. For a CLI-only build
without FLTK, configure with `-DLUMENOX_DESKTOP=OFF` in a separate build directory.

## Playback controls

F toggles fullscreen, B toggles luma filtering, R toggles full/limited range,
C toggles 601/709, Q or Escape exits. Diagnostics go to stderr and the window
title once per second. Use F to see the title during a fullscreen run.
Use --help for switches. Profiles are selected at launch.

    ./build/lumenox --profile 720p60 --vsync
    ./build/lumenox --profile 1080p30 --window --mute
    ./build/lumenox --device /dev/video0 --input plughw:CARD=Capture,DEV=0 --output default --audio-ms 60

Use v4l2-ctl --list-devices and arecord -l (optional v4l-utils and alsa-utils)
if paths change. Check user access and close other clients if busy.
Audio opens 48 kHz stereo S16_LE using ALSA conversion where supported.
Start at low speaker volume. The 40 ms default is a requested buffer per PCM.
Increase for crackling or try 20 for lower delay. The desktop sound server
may buffer further. Stream clocks run independently. Drift can cause xruns
or A/V offset. There is no adaptive resampling or lip-sync adjustment.
Audio setup failure leaves video running. Reopen after unplugging.

## Video path and trade-offs

The worker queues four MMAP buffers, drains up to one pool per poll and
decodes the newest valid completion in place before requeueing. The graphics
thread exchanges ownership of reusable frames through one replaceable slot.
USB and display queues can still add delay. Missing final FF D9 triggers
a scratch copy with EOI appended. This cannot recover lost scan data.
Decoder warnings reject damaged frames. MJPEG with other sampling is rejected.
After startup a stalled feed can leave the last frame on screen.

TurboJPEG uses its runtime SIMD dispatch. The x86-64 build uses baseline
SSE2. Do not add -march=native on a newer build host. Three persistent
GL_LUMINANCE8 textures receive Y, Cb and Cr directly. The compatibility
context uses GLSL 1.20 and defaults to preserving aspect ratio with black bars.
Full-range 601 matches the reported FFmpeg pc/bt470bg stream. Verify using
a known black-to-white ramp and saturated bars. Use --limited only for
studio levels and --709 if the source matrix warrants it. The optional
--bicubic mode uses nine bilinear fetches for Catmull-Rom luma and linear
chroma. It can add ringing near edges. Linear is the default. Vsync is requested off
for latency. Try --vsync for tearing. Drivers can override this choice.

The reported Radeon Textured Video adaptor accepts packed YUY2/UYVY or
planar 4:2:0 I420/YV12. Planar 4:2:2 needs repacking or vertical chroma
reduction plus range validation. XVideo is deferred. This build requires
working desktop GL 2.1, including non-power-of-two textures. If startup
fails, check glxinfo -B and the printed shader log.

## Validation and benchmark

CTest covers generated JPEG decoding, size rejection, missing EOI, stale
frame replacement, invalid profiles and simulated ioctls with real file-backed
mappings, duplicate timestamps, a flagged buffer and buffer return.
Run these additional checks in a graphical session.

    ./build/lumenox --check-gl
    ./build/lumenox --check-gl --bicubic --profile 720p60
    ./build/lumenox --demo --window --seconds 10

The first two read back the centres of eight synthetic bars. Demo repeatedly
decodes a single JPEG and omits USB and audio. For the physical benchmark,
set a 1080p HDMI source, use repeatable scrolling and detailed motion, and run

    for p in 1080p50 720p60 1080p30; do
      ./build/lumenox --profile "$p" --seconds 65 2>"$p.log"
    done

Ignore the first five seconds. Compare in and show rates, skipped and bad
counter changes, mean decode and swap-age. Repeat with --mute and --vsync
separately. Use /usr/bin/time -v if installed for peak RSS. CPU 100% is one
logical core. Divide by two for the T7400 share of total capacity.
Rates count dequeued buffers and returned swaps. Repeated source frames
and compositor drops are invisible. Cumulative skipped combines discarded
valid buffers and overwritten decoded frames. Bad counts flagged buffers
and decode failures. EOI counts repair attempts, ts counts non-increasing
driver times and audio-err counts recovery attempts. Timing uses steady_clock.
Swap-age spans decode start to swap return, excluding earlier queues and
physical scanout. To measure end-to-end delay, film a split HDMI frame
counter on a reference display and the iMac together at high frame rate.
Report median and worst difference over multiple samples, including reference
display uncertainty.

Build validation used Debian 13 amd64, GCC 14.2 and locally staged Debian
development packages. CTest and offscreen llvmpipe Mesa 25.0.7 GL 2.1 /
GLSL 120 bar checks passed. Physical capture, audio, fullscreen timing,
the Radeon shader compiler and iMac performance remain unverified.

## License and references

Original code released under GPL-2.0-or-later, see COPYING. SDL2, ALSA,
OpenGL and libjpeg-turbo are system dependencies under their own licenses.
No OBS sources are bundled or copied. Reviewed the GPL-2.0-or-later headers,
MMAP setup, dequeue/requeue and timestamp handling, and FFmpeg decoder in
[OBS Studio 31.0.3](https://github.com/obsproject/obs-studio/tree/31.0.3/plugins/linux-v4l2)
(v4l2-helpers.c, v4l2-input.c and v4l2-decoder.c). Lumenox uses native ioctls,
TurboJPEG and arrival-based presentation without libobs.


### 0.1.1 checks

The launcher_config test checks settings round-trip, argument generation and
V4L2 capability filtering without opening a display. For the graphical smoke
test run `./build/lumenox-launcher --smoke` on X11. The window should appear
briefly and exit. On a desktop, test with the card disconnected, attach it,
click Refresh, launch 720p60 muted, quit and reopen to verify persistence.
Validate the installed entry with desktop-file-validate from desktop-file-utils.

The Debian 13 build environment passed CTest and the software GL check.
Xvfb could not open its local socket here. Launcher appearance, real device
discovery, menu integration and playback still need a physical desktop test.

### 0.1.2 picture controls

The launcher saves Picture size, Bicubic and Sharpening when starting preview.
Existing settings default to Fit and sharpening off. The B toggle uses the new
Catmull-Rom filter in place of the older soft B-spline. A cycles picture size.
S cycles sharpening from off through 4. Hotkeys affect this session only.

    ./build/lumenox --profile 1080p50 --aspect stretch --bicubic --sharpen 1

The viewport follows the actual drawable on every frame. For a 16:9 source on
1680 x 1050, fit gives 1680 x 945 with black bars, stretch fills the screen
and makes circles about 11% taller, and crop fills while hiding 5% per side.
Use fit for games with controls at the edges. No capture mode changes.

Sharpening adds a bounded four-neighbour luma high-pass. It can exaggerate
JPEG artifacts. Compare text and motion with B and S while watching show fps
and skipped counts. Try linear with light sharpening if the GPU struggles.
The driver may execute both filter paths even when one is disabled.

Debian 13 tests cover viewport geometry, settings round-trip and invalid CLI
options. Offscreen Mesa GL 2.1 passed --check-gl in fit, stretch and crop
with default filtering and with --bicubic --sharpen 2. The check requests
a 960 x 600 window. Actual RV530 speed, picture quality, launcher appearance
and real HDMI playback of this revision remain unverified.

### 0.1.3 audio

Close previous previews first. A running unmuted viewer normally owns the
capture PCM exclusively. Start at low speaker volume, play a known stereo
clip on the HDMI source and run

    ~/.local/bin/lumenox --profile 1080p50 --input auto --audio-ms 100 --volume 35 --meters

Auto finds the first capture PCM under the same physical USB parent in
Linux sysfs. It never falls back to the system microphone. Saved explicit
inputs still win. Enter auto in the launcher to opt into matching after an
upgrade. For manual selection use the ALSA card ID, e.g.
`--input plughw:CARD=Capture,DEV=0`. Output defaults to the system default.

M toggles the two pre-volume input peak bars at lower left (left above
right). Red indicates near full scale. Up/Down change software volume in
5-point steps. Volume 0 still monitors input. Mute disables audio entirely.
Launcher settings persist, playback keys are temporary. Buffers of 20, 40,
60 and 100 ms are available in the launcher. CLI accepts 10 to 500 ms.
After the first decoded frame the worker explicitly starts capture, restarts
after recovery and reopens failed or stalled audio while video remains alive.
Retrying every two seconds cannot restore a disconnected video node.
Continuous silent samples are valid and do not trigger retries.

Look for RUNNING in /proc/asound/card1/pcm0c/sub0/status (adjust card ID)
and around 48000 frames/s per direction in terminal diagnostics. The counters
measure reads and accepted writes, not physical speaker output. If input
peaks stay at zero during a loud clip, check source HDMI audio routing.
If peaks move but speakers are silent, check output selection, mixer and
volume. For independent arecord testing keep video open using --mute.

Debian tests use ALSA null PCMs with the reported 4800-frame start threshold
and 1200-frame avail_min, explicit startup, recovery, sample gain, synthetic
sysfs and a null-to-null worker. Real USB capture, audible output, desktop
appearance and long-run A/V drift require physical testing.
