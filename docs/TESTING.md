# Play testing: what to send when something goes wrong

Thanks for testing. The game keeps its own logs and can pack everything we
need into one file, so a report takes one button press and a few words
from you.

## Installing

- **Steam Deck, Steam Machine, Steam Frame (SteamOS) and Mac:** the downloads
  on the Releases page, with the setup steps in the [README](../README.md)
  (and the README inside each SteamOS download). The first launch without
  game files offers to install them from your own disc image or extracted
  folder. In Game Mode, set the shortcut's Properties > General > Game
  Resolution to **Native**.
- **From source:** the README's "Building from source", or
  [scripts/steamos/README.md](../scripts/steamos/README.md) for SteamOS.
- **Windows (a beta build for testers):** unzip the kit somewhere (not
  inside the zip) and run `SpeedBreaker.exe`; its `README-TESTER.txt` has
  the rest. It is made with the `windows-clang-tester` CMake preset (no
  console window: everything goes to the session log; labelled "Windows
  beta") and packed with `scripts/windows/make_zip.py`, which checks that no
  game file, user name or user-folder path goes in.

## The menu

- Keyboard: **F1** (on a Mac also **Cmd+,**).
- Controller: **Back + Start** together (on a Steam Deck: the View and Menu
  buttons on either side of the screen).
- The D-pad picks a row, left/right changes it, A selects, LB/RB switch
  pages, B closes. The game pauses while the menu is open.
- The **Controls** page: choose a row, Left or Right for its first or second key, press A (or
  Enter), then the key you want; Esc or B cancels. Y (Backspace) clears a key, X (Delete) restores
  the row, *Reset page* the whole table.

## When something goes wrong

1. Open the menu, go to the **Advanced** page (LB/RB, or Q/E) and choose
   **Save Bug Report** (A, or Enter).
2. A notice at the bottom of the screen says where the file went:
   `speedbreaker-bug-report-v<version>-<date>_<time>.zip` (a Windows beta adds
   its label: `...-windows-beta-<build date>-<commit>.zip`) on your
   **Desktop** (on SteamOS, `/home/deck/Desktop`: switch to Desktop Mode to
   pick it up; on iPhone and iPad, the Files app's SpeedBreaker folder; on
   Windows, the Desktop Explorer shows, OneDrive's if it backs that up), or,
   if there is no Desktop (or it can't take the file), in the game's data
   folder (below).
3. Send that .zip with a few words: what you were doing, what you expected,
   what happened, and roughly how long into the session (the logs count
   seconds from launch).

With **Smooth Motion** on (Settings > Display, on a Mac's 120 Hz screen, or a 120 or 90 Hz one on
SteamOS or Linux), say so, and for a picture
problem whether it showed in a race, a cutscene or a menu: the log records each step between full
in-between pictures, lighter ones and 60 ("[hfr]" lines), and when.

If the game **crashed**, just launch it again: it says it saved a crash
report, and the next Save Bug Report includes it.

If the game **froze** (no picture change for 20 seconds, outside loading),
it writes a hang report by itself and says so. Open the menu and save a bug
report right there if you can; if you can't, quit (Steam's Exit Game, or
close the window), launch again and save one then: the hang report is kept.

A bug report holds the last five sessions' logs, any crash and hang
reports, your settings.toml, a summary of the machine (OS, CPU, memory, GPU
and driver, display, the settings in effect) and a screenshot of the last
game frame without the menu over it. Paths in your home folder show as `~`
(on Windows, your user folder shows as `%USERPROFILE%`). Nothing is sent
anywhere by the game: you send the file.

## Where the logs live

Each launch writes its own log (the newest five are kept), named after the
date and time it started, next to any `crash-*.txt` and `hang-*.txt`
reports:

- Linux / SteamOS: `~/.local/share/speedbreaker/logs/`
  (`$XDG_DATA_HOME/speedbreaker/logs/` if that is set; in portable mode,
  `data/logs/` in the game's folder, next to `portable.txt`)
- macOS: `~/Library/Application Support/SpeedBreaker/logs/`
- Windows: `%LOCALAPPDATA%\SpeedBreaker\logs\` (paste it into Explorer's
  address bar; in portable mode, `data\logs\` next to `SpeedBreaker.exe`
  and `portable.txt`). Keep `SpeedBreaker.pdb` next to `SpeedBreaker.exe`:
  crash and hang reports take the names of the game's functions from it.

On SteamOS the launcher also leaves the latest session's output in
`last-run.log`, in the game's folder (`~/Games/SpeedBreaker/` for the
download).

The first lines of every log say which build it is
(`[build] SpeedBreaker v<version> (<commit>), built ...`, or for a Windows
beta `[build] SpeedBreaker v<version> Windows beta <date> (<commit>): built
...`, also shown at the bottom of Settings > Advanced), whether this version
is new since the last run (`[version] updated from v<a> to v<b>`, or `first
run`), and describe the machine (`[system] ...`).

## Motion blur integration

Check Graphics > Motion Blur in Original, Off and Per-object modes after a
renderer update. Change Internal Resolution, Shadow Edges, Sharper UI and Movie
Upscaling without changing the blur mode: their shader variants must coexist.
The motion variants keep their velocity texture and sample count while other
variants compile. `shader_patch_test` covers blur statement replacement with
both array registers and the AMD driver workaround's scalar registers.

With Per-object blur selected, change Graphics > Shutter Speed between Short
and Long while driving. It applies live without changing blur mode or requiring
a restart, and is ignored by Original and Off. Short is the default.
Switch Internal Resolution, Shadow Edges and Sharper UI with
each shutter selected; their fallback pipelines must retain the shutter choice.
With Original or Off selected, Shutter Speed must be greyed out: neither the
controller/keyboard nor the mouse arrows may change it. The row stays focusable
to explain why it is unavailable. Select Long, switch to Original and back to
Per-object, and verify Long is retained and editable again. A
`NFSMW_MOTION_BLUR` override must determine availability rather than the stored
menu choice.

The shutter is frame-relative, not a fixed exposure time:

| Shutter Speed | Frame fraction | At 60 fps | At 30 fps |
|---|---:|---:|---:|
| Short (suited to 60 fps) | 0.4 | 6.67 ms (1/150 s) | 13.33 ms (1/75 s) |
| Long (suited to 30 fps) | 0.8 | 13.33 ms (1/75 s) | 26.67 ms (1/37.5 s) |

While the camera's followed car has nitrous engaged, Short rises to 0.6 frames
and Long to 1.2 frames. At 60 fps those are 10/20 ms; at 30 fps, 20/40 ms.
This follows the game's engaged-nitrous state, not the button alone. Verify
both settings while starting/stopping nitrous and holding the button with an
empty tank: the stronger blur must end when nitrous disengages. Opponents'
nitrous must not strengthen the player's blur. No followed car means no boost.
The state travels with each motion picture, not the guest's newest input.

Times assume that many distinct motion pictures per second, not repeated
presentation frames; motion suppression, caps and depth rejection can shorten
the effective blur.

The setting is saved as `video.motion_blur_shutter = "short"` or `"long"`.
Override it for a run with `NFSMW_MOTION_BLUR_SHUTTER=short` or `long`. Long
can increase blur tap counts up to the existing 16-tap limit and cost more GPU
time; motion suppression and the pre-shutter 40-pixel cap remain unchanged.
Keep the same shutter setting throughout each profiling run.

On AMD/Mesa, check Per-object blur in motion with anisotropic filtering at 16x:
shadowed building surfaces and car silhouettes must not gain thin bright seams
or outlines. Compare against Original blur. The per-object colour taps use
explicit LOD sampling to avoid divergent implicit derivatives; scene/shadow
sampler settings and blur tap counts remain unchanged.

After motion-vector optimizations, check car silhouettes, wheels and nearby
scenery with both shutter settings and nitrous, including camera cuts and
30/60 fps changes. Neighbour dilation reuses each velocity texel and only
evaluates object motion; its depth samples stay outside object-dependent
branches. Vehicle matching shares a serial-keyed picture snapshot per draw,
with vehicle inverses cached per publication. `motion_camera_test` checks
reprojection and ownership after repeated publication, singular-matrix recovery
and snapshot-ring overwrite. Re-run the same profiling race to measure gains;
a successful build does not establish a performance improvement.

### Paused per-object blur (USA; PAL port pending)

Per-object mode retains the last adjacent unpaused picture's object-velocity
image together with its camera reprojection and engaged-nitrous state. The
frontend's accepted package push/switch pause requests begin the hold, including
pause, D-pad map/reputation/SMS and contextual results/event-entry screens.
Suppressed/out-of-game operations and standalone loading/error requests cannot
begin it. Nested requests prolong the pause until the last release/reset.
Each picture latches its pause state on its first player-view setup, so newer
frontend events cannot relabel a prepared picture.

The target stays in place and paused scene draws skip its clears/writes and
matching work; no extra GPU image, per-picture copy, pass or wait is added.
This is blur-only presentation state, not current-picture temporal motion. A
raw motion-vector consumer disables holding so its vectors stay current.
Resume, missing metadata, image/picture/event gaps, camera cuts (including
cumulative view changes) and render-scale/blur-mode changes discard held data.
Unavailable holds use the live path rather than resurrecting old motion.

Pause signaling and holding are inactive in Original/Off. Switching modes
resets them at the renderer settings boundary. Enabling Per-object inside an
already open menu does not synthesize a pause request: drive again and reopen
the menu. Live shutter-length changes still apply, using retained nitrous.

Check moving car/camera pauses, stationary pauses (zero motion must stay zero),
pausing during nitrous then releasing its button, and a long pause exceeding
the 16-picture history ring. Exercise Start/Back/Resume, nested Options/Tuning,
D-pad Left/Down/Right and contextual Up results/event dialogs. Accepting an
event, restarting or entering a location can change scenes: no old field should
survive that transition. Check 30 fps/HFR, resolution changes, resume without a
streak, and Per-object -> Off -> Original -> Per-object. The PR build excludes
the experimental F9/F10 and pause tracing; use visual checks and the passive
profiling below. The USA desktop experimental build passed a user play-test;
the PR port still needs its own visual check, and overhead is not yet measured.
The nine new hooks and frontend pause-counter address lack verified mappings
for both PAL releases. The two regional address checks and regional parity
check fail for those entries; PAL-enabled builds are not ready. This port is
published as work in progress until the regional survey inputs are available.

### Measuring motion blur cost

For passive profiling, launch with `NFSMW_MOTION_BLUR_PROFILE=1` (Steam launch
options: `NFSMW_MOTION_BLUR_PROFILE=1 %command%`). This does not change the blur
setting. It enables renderer and presenter GPU timestamps automatically, even
if `NFSMW_GPU_TIMING=0` was set. Leave profiling off for ordinary play: it adds
CPU clocks/counters and GPU timestamp commands, but no extra waits, barriers,
submissions, readbacks, or motion-vector generation.

Use the same build, resolution, display mode, frame-rate cap and race for
Original and Per-object runs, with profiling enabled in both. Warm the shader
cache in both modes first, repeat each run, and avoid changing settings during
the measured race. Keep Smooth Motion off for a simple 60-frame comparison.
The startup lines explicitly say whether GPU timestamps are available.

- `[motion-profile-cpu]` labels each 120-swap frame range and records exact
  nanosecond totals, not the rounded milliseconds in `[perf]`: command-processor
  busy time and its actual thread CPU time, plus host-wall timings/call counts
  for camera/vehicle capture, vector matching/attachment setup, and recording
  the combined blur draw. Capture runs on a game thread; the other phases run
  on the command processor. Phase timings can include preemption, locks and
  driver calls; they are not thread CPU times and must not be summed with the
  command-processor totals. The first thread-CPU window is a baseline
  (`thread_valid=false`); discard it.
- `[motion-profile-gpu]` labels the **completed** matching frame range, counting
  frames only after their present submission retires. `renderer_ns` measures
  timestamp-covered renderer submission intervals, removing overlap between
  consecutive intervals; it is not completion-thread wake-up latency. Presenter
  post-processing is separate, in `[perf]`. `combined_draw_span_ns` times the
  entire motion-blur/bloom/combine draw in both modes, not just its blur math.
  These timestamp spans include pipeline overlap/dependencies: they are not
  isolated shader instruction costs and must not be added to `renderer_ns`.
- `mode_mask` is Original=1, Off=2, Per-object=4; multiple bits mean settings
  changed within that window. Discard mixed windows. GPU logs may arrive after
  the CPU line; join by the frame range, not their position in the file.
- `[motion-profile-presenter]` reports raw post-processing/AA GPU nanoseconds
  over 120 attempted presenter samples, with successful counts and failures.
  These windows are separate from guest-swap windows: the presenter can reuse
  a picture without post-processing it again. Normalize by its own `samples`,
  do not join it to a renderer frame range or add the two per-frame averages.
- Normalize totals by `count` to compare per-frame cost. Compare recorded draw
  counts, vector-attachment draws, moving/marker draws, and call counts too.
  Reject warm-up windows with `pipeline_skipped_draws`, and GPU measurements
  whose `valid` or `frame_valid` flag is false. Query overflow/failures and
  timed/total sample counts are explicit; an unavailable measurement is not a
  zero-cost result.

Vector writes share scene draws' colour attachments. Their **incremental** GPU
cost is therefore the difference between comparable Original and Per-object
runs, not a separately timed vector pass. Profiling overhead is present in these
runs; small differences need repetition rather than treating one run as exact.
The windows count guest swaps (including HFR in-between pictures), not world
simulation steps. The final unfinished window is not included.
Timestamp overlap accounting assumes intervals and gaps are shorter than half
the queue's timestamp range (its valid bits and period are logged at startup).

## Reusing motion vectors

Include `gpu/motion_vector_frame.h` for the renderer's borrowed raw-motion API.
On the command-processor thread, call `gpu::renderer::SetMotionVectorsRequired(true)`
before the pictures your effect needs, independently of the Motion Blur setting.
Call it with `false` when that consumer no longer needs generation; blur and the
experimental vector view retain their own demand. This is one global consumer
flag, not a per-caller reference count.

At your consuming pass, after the scene draws have been recorded, query
`gpu::renderer::GetMotionVectorFrame(frame)`. A failed query clears the output:
the picture's camera or object texture is absent, or generation was just enabled
and needs the next picture. Success describes work recorded so far, not a promise
that the scene is complete. There is no automatic consumer callback.

- `picture` identifies the guest picture, not an independently presented HFR
  interpolation. `cameraSerial` distinguishes camera updates within a picture.
  Reset your history on camera cuts, picture gaps and resolution changes.
- `cameraReprojection` is raw, row-major current-clip-to-previous-clip
  reprojection, using row vectors and guest depth (`z/w`). Divide by the resulting
  `w`; UV displacement is `(previousNdc.xy - currentNdc.xy) * vec2(0.5, -0.5)`.
- `objectImage`/`objectView` are the existing RG16F object overrides, including
  camera motion, not a dense scene-motion image. An object's RG is previous UV
  minus current UV. X below 100 is an object vector; 1000 means reconstruct camera
  motion from depth instead. Other large marker values must not be used as motion.
  Experiments uses 2000 to exclude GPS pixels from blur, not as physical motion.
- Sample the top-left `viewportExtent` area of `textureExtent`: normalized scene
  UV maps to texture UV multiplied by their component-wise ratio. Extents are
  host pixels and include the actual independent X/Y render scales.
- Handles are borrowed. Record appropriately synchronized reads on the renderer's
  queue at your integration point, keep the target in `GENERAL`, and do not cache
  handles across renderer work, resolution changes or shutdown. The query adds
  no barriers, submissions, GPU/CPU waits, readbacks or allocations.

The interface does not add a scene-motion composition pass or apply the blur's
smoothing, knee, shutter scale, clamping or neighbor spreading. With no consumer
request, generation follows the existing blur/view settings; no extra GPU work
is scheduled, and demand is cached rather than adding a per-draw consumer check.
Transparency, missing depth, deforming geometry, split-screen view selection and
HFR-interpolated histories still need consumer-specific handling. This is not a
temporal-upscaler integration. `motion_camera_test` checks raw versus smoothed
camera lookup, cuts, snapshot lifetime and overwritten picture history.
