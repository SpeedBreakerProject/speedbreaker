# Changelog

What changed in each SpeedBreaker release, newest first. Each release's notes on GitHub start from
its entry here, and the game shows the entry once, the first time a new version starts (offline:
it's built into the game).

## v0.2.12

### What's new

- **Update from inside the game** (GitHub issue #165, asked for by HunterAshen1), on Mac, SteamOS,
  Linux and Windows: when a newer version is out, the settings have an **Update to v...** button.
  **Update Now** downloads the new version and checks it, and **Restart Now** restarts the game into
  it. Nothing is installed without your press, and your saves, settings and installed game stay.
  v0.2.12 itself is still installed by hand; the version after it is the first one the game can
  fetch itself. On iPhone and iPad the button opens the download page, as before.
- **Go Back**: after an update the version before it is kept, and Settings > Advanced > Go Back
  restarts the game as that one. If a new version fails to start twice, the one before it comes back
  by itself.
- **Only real updates**: the game installs an update only if it is signed by the SpeedBreaker
  project and every file in it is whole.
- **Keys for each menu** (pull request #162 by SOHAM4884): Settings > Controls now has rows of their
  own for menus and shops, for the garage and Showcase, and for the World Map, for the keyboard and
  the controller. Some keys are new: on the World Map the arrow keys move the cursor and Q and E
  switch the tabs; in shops Q and E switch the tabs (before: W and S) and R opens the Showcase
  (before: E). Keys you chose yourself stay.
- **The next song in free roam** (pull request #163 by SOHAM4884): with Settings > Fixes > Skip EA
  Trax In-Game on, a click of the left stick, or Z on the keyboard, plays the next song in free roam
  as well as in a race. Settings > Controls > Next Song changes the button and the key.
- **The bus depot's glass** (pull request #166 by SOHAM4884): the windows of Rosewood's bus depot no
  longer glare white from inside. The original game has the glare too; to get it back, set
  Settings > Fixes > Fix Bus Depot Glass to Off. The footbridges over the highway in Downtown
  Rockport have the same glass, so they change too.
- **Bug reports on Windows** say how fast the processor runs, which shows when a laptop slows itself
  down.

## v0.2.11

### What's new

- **Much less work for the processor**: the game's own code runs in a faster form, and scenery that
  doesn't change stays on the graphics chip instead of being copied for every picture (not on
  Android). On a Steam Machine a race takes about a quarter less processor work at the same 60 fps.
  On a laptop with Intel UHD 620 graphics (Windows) the processor is 17% busy in a race instead of
  42%, and at the title screen it runs about 35 degrees Celsius cooler.
- **Faster on Intel's built-in graphics and at high resolutions**: on the same laptop a Quick Race
  runs at about 36 fps at 1x instead of 33, and at 45 instead of 39 at 0.75x. On an M1 Pro Mac at 3x
  it's 59 instead of 51.
- **Faster on Android phones with an ARM Mali graphics chip**: on a warmed-up Pixel 7 Pro a race
  runs at about 48 fps instead of 44.
- **Achievements** (pull request #143 by Tormilet): the 15 of the Xbox 360 game, one for each
  Blacklist rival, with the names and pictures from your own disc. The game awards them itself, as
  on the console. Settings > Achievements lists them, and Sync from Career adds those for the rivals
  you've already beaten.
- **Keys and buttons by what they do** (pull request #146 by SOHAM4884): Settings > Controls has a
  row for each action, such as Accelerate, Nitrous or World Map, with two keys and two controller
  buttons, for driving and for the menus. Keys you changed before are carried over.
- **Per-object motion blur** (pull request #128 by krittinen): an experimental third choice under
  Settings > Graphics > Motion Blur. It blurs each car along its own movement, and Shutter Speed
  sets how long the trails are. It costs a slow graphics chip about a seventh of its frames.
  Original stays the default.
- **Vibration Strength** and **Test Vibration** (pull request #147 by Tormilet), under Settings >
  Input.
- **Bug reports on Linux** say how fast the graphics chip runs and how much power it takes, which
  power profile is set, and which memory modules are in the machine.

### Fixed

- **A freeze after the sound went silent** (GitHub issues #20 and #57, reported by Omega3komma3 and
  Astrax2005): now and then the game's sound stopped for good, and minutes later the game froze, for
  example at the start of a race. The cause is in the original game's own sound code: if it was held
  up for a moment, it lost track of a piece of sound and waited for it forever. Every earlier
  version could do this, on every system.
- **Fix Timebug and the scenes** (GitHub issue #156, reported by SecularSteve): with this option on,
  scripted scenes got out of step the longer you played without a loading screen. After half an
  hour, Earl's car fell from the sky onto the start grid of his race.
- **Fix Speed Camera Signs** (GitHub issue #159, reported by SecularSteve), under Settings > Fixes:
  two of the milestones' speed camera signs can't be seen in the original game, one under a road and
  one above a tunnel. With this on, both stand on the road.
- **A rare crash while driving** (GitHub issue #46, reported by Petar132): the game looked up a
  spoken line, such as the police radio's, that it has no record of.
- **Light and dark**: the picture gets used to a brighter or darker place at the Xbox 360's pace
  again, for example when you drive into a tunnel or out of one. At 60 fps it did so twice as fast.
- The World Map: during a pursuit, the police cars' lights flash at the Xbox 360's pace again. At 60
  fps they were twice as fast.
- Mac: the wired Redgear Pro controller works (GitHub issue #123, reported by safwanchapz2025-hub).
  It was listed, but nothing it sent arrived.
- Android: Internal Resolution at 1x or 0.75x costs no more than Auto. On a phone's wide screen, 1x
  took the graphics chip up to two and a half times as much work.
- If the saved shaders are damaged, the game builds them again instead of loading them.
- The settings open over the one-time hint that says how to open them. Its own key did nothing while
  it showed.
- Windows: Check for Updates (Settings > Advanced) says which beta you have.

## v0.2.10

### What's new

- **Faster on Intel's built-in graphics, with the same picture**: on a laptop with Intel UHD 620
  graphics (Windows), the career's first race runs at about 37 fps at 1x instead of 30, and a busier
  Quick Race at 34 to 37 instead of 20 to 22. Every object was drawn with steps that only flat
  rectangles need, and Intel's chips paid most for them. Other graphics chips have less work too: in
  that Quick Race about 15% less on a Steam Frame, and 8% on an M1 Pro Mac at 2x.
- **A shorter wait before the first race after installing or updating**: the game builds its shaders
  then, once. That now takes about 12 seconds instead of 24 on the same laptop, 1 instead of 2 on a
  Steam Machine, and 7 instead of 8 on an M1 Pro Mac.
- **Internal Resolution 0.75x**: Settings > Graphics > Internal Resolution has a step below 1x, for
  slow graphics chips. The picture is a little softer. On the same laptop it makes the menus about
  25% faster and races about 15%; on an iPhone 18 Pro Max the graphics chip has 20% less work.
- **Android: Back opens the settings** (GitHub issue #150, asked for by EFIShell0): the phone's Back
  button or gesture opens SpeedBreaker's settings and closes them again. With the gesture it takes
  two swipes: the first only brings up Android's own bars. Tapping with three fingers still works.

### Fixed

- **A rare freeze as a race loads**: about one race in 2,500 in our tests never started. The game
  stopped for good on the way into it and had to be closed. The cause is in the original game's own
  file loading: now and then it missed that a file was ready, and waited for it forever. Every
  earlier version could do this, on every system.
- **Android: the game closed when Internal Resolution was set to 1x or higher.** It happened every
  time on the Pixel 7 Pro: the phone's graphics driver crashed on a shader that sharpens the menus
  and movies.
- **Android: the game closed or froze as it started on a Moto g55 5G** (GitHub issue #154, reported
  by MadDevilBR). The driver of its PowerVR graphics chip fails when the game hands over textures in
  the usual way, and it can hang once the game has loaded the finished shaders saved at an earlier
  start. On PowerVR chips SpeedBreaker now hands over textures in an older way and prepares its
  shaders anew at each start, which takes a little longer. With both done by hand, the game started
  five times in a row on MadDevilBR's phone.
- **Android: some controllers weren't recognized** (GitHub issue #154, reported by MadDevilBR).
  Android may list a controller as a keyboard if it can also send a keyboard's keys. SpeedBreaker
  ignored such a controller: its A button acted as Start, and its sticks did nothing. Now every
  device with A, B, X and Y buttons and a stick counts as a controller, and triggers that are plain
  buttons work too. So far we've tested this with simulated controllers, not with MadDevilBR's.
- **The World Map on 16:10 and 4:3 screens** (GitHub issue #137, reported by SecularSteve): its dark
  background stopped short of the top and bottom of the screen, which left a bright strip at both.
  It now covers the whole screen.
- **The mini-map's roads meet** (GitHub issue #145, found by TheDomTron): where two pieces of the
  mini-map join, roads jumped by up to one and a half pixels at 720p, and more at higher
  resolutions. The original game trims half a pixel of texture off each piece's edges. SpeedBreaker
  now draws the pieces whole.
- **RecompLauncher on Linux** (GitHub issues #144 and #148, reported by alexhuendemon and
  Zillaspok038): it started the program in `lib/`, which can't run on its own. The Linux downloads
  now tell it to start `speedbreaker.sh`.

## v0.2.9

### What's new

- **Android (beta)** (GitHub issue #7, asked for by abhayap): SpeedBreaker for Android 10 or later,
  on 64-bit phones and tablets with Vulkan 1.2 graphics, as `SpeedBreaker-android-arm64.apk`. You
  install the game from your own disc image, picked in Android's file picker, and play with a
  controller. It aims for 60 fps; a phone that can't keep up runs it at a lower frame rate, at the
  game's normal speed. It's a beta, tested on one phone so far: a Pixel 7 Pro, at about 45 fps
  at first and about 30 once the phone is hot. Newer phones are expected to get closer to 60.
- **Catch Up** (PR #122 by Bl4ckH4nd-87): Settings > Game > Catch Up sets how much the AI catches
  up. 100%, the default, is the game's own; 50% weakens it. It changes at once.
- **Motion Blur Off** (GitHub issue #110, asked for by Billabong1985; from krittinen's PR #128):
  Settings > Graphics > Motion Blur has Original, the default, and Off. Off removes the game's
  screen-wide blur at speed and while boosting, and keeps the rest of the picture.
- **Intel integrated graphics on Linux run lighter** (#121, reported by YALdysse): they now get the
  fewer render passes and lighter shadow work Windows already uses there. In a race on the laptop
  in #121, about 51 fps instead of 46.
- Settings > Graphics: Internal Resolution is now the first row.
- A one-time note says how to open the settings, until you've opened them yourself.

### Fixed

- **The sound on Windows with stereo speakers or headphones** (reported by RoberMC in GitHub
  issue #117): the game played about 10 dB quieter than it should, so it needed the Windows
  volume turned up well past other games'. The game mixes its sound in 5.1, and the stereo
  mixdown SpeedBreaker left to its audio library turned it down to about a third. SpeedBreaker
  now mixes it down itself, at the game's own level, the way macOS does, with a limiter that
  keeps the loudest moments from distorting. If you turned the Windows volume up for
  SpeedBreaker, you can turn it back down. On a Mac, iPhone, iPad, Steam Deck or other SteamOS
  device, and with 5.1 or 7.1 speakers (7.1 Speakers on or off), the sound is unchanged.
- **Black pictures at the start of the first race after installing**: a Quick Race could begin with
  several seconds of black or incomplete pictures while its shaders were built (4 to 6 seconds on a
  Mac). The game now waits for them instead, once: about 8 seconds on that Mac, about 25 seconds on
  a slow Windows laptop.
- **Zstandard 1.6.0, for texture mods** (from feelbadinc's PR #109): the decoder that unpacks
  texture mods' `.zst` files is updated from 1.5.7 to 1.6.0, which fixes CVE-2026-124851 (streaming
  decompression of a malformed file could expose uninitialized memory). Texture mods are its only
  use, so nothing else in the game changes.
- A single picture could come out black, with only the dials on it, the first time in a session the
  game changed how it draws a race. It showed on a phone; on other systems it mostly fell into the
  race's opening fade. Windows had most of this fix already.
- Windows: an install into a folder you choose now puts a SpeedBreaker shortcut to SpeedBreaker.exe
  in it, and the last installer page says where SpeedBreaker.exe is, with a button for a desktop
  shortcut (#141).
- Mac: Cmd+, opens and closes the settings again. Since v0.2.0 one press did both at once, so
  nothing seemed to happen.
- A game copy set up by hand (game/files, or Documents/game/files on iPhone and iPad) with files
  missing or cut short is no longer started, where it crashed: the game says the copy is incomplete
  and the log names the files.
- SteamOS: the launcher deletes the libraries an update unpacked over the old folder left in `lib/`.
- SteamOS: if the system is too old for the download, the launcher now says so ("SpeedBreaker needs
  a newer SteamOS.") instead of closing with no message.

## v0.2.8

### What's new

- **Controller remapping** (GitHub issue #27, asked for by m9cy884mv6-a11y): Settings > Controls >
  Controller has a row for each driving action, under the keyboard's rows. Press A on a row, then
  the button you want for it: any button, a trigger, a stick click, a push of the right stick or
  the D-pad. The action that had that button takes the row's old one. Start cancels, X puts a row
  back, and Reset to Default puts them all back to the game's own controls. A change applies at
  once, even in a race, and the game's own controls pictures, on the loading screens and in
  Options > Controls, show your buttons. Steering stays on the left stick, the menus keep A and B,
  and the keyboard and a racing wheel keep the game's own bindings. It builds on feelbadinc's work
  in PR #109.
- **Settings > Fixes** (from feelbadinc's PR #109): fifteen rows for bugs in the original game and
  for choices it never offered. Each starts at what the original game does, so nothing changes
  until you change one. To fit the new page, the Settings tabs are a little wider and each page
  shows one row fewer.
- **The bug fixes there**: Fix Timebug (the race clock drifts over a long session: after 5 hours of
  play it runs about 5 % fast), Fix Stuck Weather (weather a cutscene set and never cleared), Fix
  Busted Scenes (heat levels 2 and 3 play the busted scenes meant for them, not those of level 4
  and up), Fix Leaderboard Refresh (the race leaderboard switches between names and gaps every 3.1
  seconds at 60 fps, as it does at 30), Fix Cop Spoiler Damage (Sgt. Cross's Corvette and the
  unmarked Corvettes show damage on their spoilers) and Fix Pursuit Crashes (two crashes during
  pursuits).
- **The choices there**: Intro Videos (which ones play at start), Subtitles (the story movies'
  subtitles: Auto, Force On or Force Off), Skip EA Trax™ In-Game (in a race, D-pad Up skips to the
  next song and the standings move to D-pad Down), Percent Complete in 1-Lap Races (the COMPLETE %
  meter of Sprint races instead of LAP 1/1), Main Menu Quit (B on the main menu quits the game; not
  on iPhone and iPad), Hide Xbox Live Entry, Hide ESRB Disclaimer (on the USA disc), Mirror in Chase
  Cams (Hidden takes the rear-view mirror out of the two chase cameras) and Tips on Loading Screens
  (Hidden shows neither a tip nor the gamepad layout while loading).
- **Less power on a Mac, iPhone and iPad** (PR #93 by Simonxdd): the game's command processor and
  its waits for the GPU and for the next frame now sleep until there's work, instead of checking
  again and again. It's on by default on Apple's systems. On our iPhone 18 Pro Max, in 33-minute
  races at Frame Rate 60 on the charger, the phone stayed at iOS's coolest heat level the whole
  way, where without it the phone reached "serious" in 8 to 14 minutes, and the game's CPU drew
  0.24 W in a race instead of 1.36 W. On a Mac the CPU wakes about 80 % less often. Other systems
  keep the old waits until they're measured there. To wait the old way, start the game with
  `NFSMW_EFFICIENCY=cpspin,gpuwait,sleep0,lateguard`.
- **Faster shadows on three kinds of machine, with the same picture**: on the Steam Frame, about
  0.6 ms (6 %) less GPU time a frame at 1x; on a Steam Deck, 0.4 ms (3.6 %) less in handheld mode;
  on Windows with an Intel integrated GPU, 1.3 ms less a frame in a race and about 1 fps more on a
  ThinkPad T14 (UHD 620). The game's own check found the shadows identical, texel for texel. To
  turn it off, start the game with `NFSMW_SHADOW_DEFER=0` (the Frame and the Deck) or
  `NFSMW_SHADOW_COPY=0` (Windows).
- **Linux with an Intel integrated GPU** (GitHub issue #121, reported by YALdysse): Internal
  Resolution's Auto now picks 1x there, as it does on Windows. It picked 2x, and the laptop in #121
  raced at 26 to 32 fps with it. An Internal Resolution you set yourself still wins. On Windows and
  Linux, Auto's 1x on a screen taller than 16:9 now renders 1x's own rows (1280x800 on a 1920x1200
  screen) instead of 1280x720 stretched to fit.

### Fixed

- **Polish text in the save messages** (from feelbadinc's PR #109): with the game's language set
  to Polish, the save system's messages read "LANGUAGE NOT SUPPORTED". They're now in Polish, and
  six other Polish texts were corrected.
- **Steam Frame on SteamOS 0.5.11**: the game crashed about 47 seconds after it started, every
  time, and v0.2.7 does too. The graphics driver that came with that update (Mesa 27) fails on the
  way the game's shaders write the Xbox 360's multiply. On the Frame, SpeedBreaker now writes it
  another way, with the same picture. Other devices are unchanged.

## v0.2.7

### What's new

- **Black Edition content** (GitHub issue #100): Settings > Game > Black Edition (off by default)
  turns on the Black Edition content the original disc already holds, with no mod: ten more bonus
  cars, a circuit, two sprints and the Black Edition Challenge. It takes effect the next time the
  game starts. A save made with it on still loads with it off; that content is hidden again.
  Thanks to tuhana, whose research and Xenia patch found the switch.
- **Steam Frame: faster drawing.** The launcher asks the Frame's graphics driver to draw straight
  to memory instead of through the chip's tile memory: on our Frame about 1 ms less GPU time a
  frame at the default size and 3 ms at 2x, with the same picture. To leave the driver its own
  choice, start the game with `NFSMW_TURNIP_SYSMEM=0`.

### Fixed

- **The bloom's dark fringe beside thin poles and wires** (GitHub issue #106, reported by
  krittinen): at Internal Resolution 2x and up it showed as blocky patches, and in motion it
  flickered on and off as things moved. The game draws its bloom into small pictures that stay
  at the Xbox 360's size, and the first of them sampled only a quarter of the scene. It now reads
  the whole scene everywhere, so the fringe holds steady, and from 2x up the small pictures are
  read through a smoother filter, so the fringe is smooth instead of blocky. The glow keeps the
  360's size and softness. A Steam Deck gets the steady fringe without the smoother filter, which
  would cost it 2 to 3 fps at 1080p. To see the old picture, start the game with `NFSMW_BLOOM=off`.
- **The installer says when a file isn't the disc** (GitHub issue #108): an .iso that isn't an
  Xbox 360 game's image was left out of the installer's list without a word. When the installer
  finds nothing it can install, it now lists such a file in grey, as "Not an Xbox 360 disc" or
  "Unsupported format", and says which disc SpeedBreaker needs: the USA or the European (PAL,
  Spanish) Xbox 360 disc of Need for Speed: Most Wanted. A file picked with Browse for image gets
  the same sentence.
- **The update dialog's download address**: the address of a Windows beta numbered 10 or higher
  didn't fit beside "Download page:" and was cut off at the dialog's edge. From this version on it
  goes on a line of its own when it doesn't fit, and shows whole.
- **What's new breaks lines only between words**: this note could break a line inside a folder's
  path, between a number and its unit, or between a setting's name and its value in parentheses.
  It now keeps those together.
- **The World Map's cursor at the Xbox 360's speed** (GitHub issue #14, reported by telmotrooper):
  the game moves the cursor a fixed step every frame, and the Xbox 360 runs it at 30 frames a
  second, so at Frame Rate 60 it moved twice as fast. The step is now halved at 60, so the cursor
  moves at the 360's speed and still moves every frame. To get the old speed back, start the game
  with `NFSMW_MAP_CURSOR=0`.

## v0.2.6

### What's new

- **Bringing in a save** (GitHub issues #83 and #105, reported by ferarucatalin124 and ashdask):
  a save from an Xbox 360 or from another install now comes into the game. Quit SpeedBreaker,
  put the save in the save folder, and start the game again. It takes an Xbox 360 save package,
  the save file taken out of one, a save's folder copied without the small file that goes beside
  it, and the 454107D9 folder the Xenia emulator keeps its saves in. A save comes in only if it
  passes the game's own checks, the ones it runs on its own saves. What you put in moves to an
  `imported` folder inside the save folder, a save that's already there under the same name is
  never replaced, and `import-log.txt` there says what came in and what didn't. The save folder
  is `~/Library/Application Support/SpeedBreaker/save` on a Mac, `%LOCALAPPDATA%\SpeedBreaker\save`
  on Windows, and `~/.local/share/speedbreaker/save` on Linux and the Steam Deck. On iPhone and
  iPad, put it in the Files app under On My iPhone (or On My iPad) > SpeedBreaker instead, where
  the game's files go; the `imported` folder and `import-log.txt` are there too, and the log also
  says why a file there wasn't taken.
- **Sharper shadows for less work on a Mac**: where Shadow Resolution's Auto picked 2x (Internal
  Resolution at 2x or more), a Mac now gets a wider 3600x1600 shadow map instead of 3200x3200.
  It gives back nearly all the detail across the picture that v0.2.2's fix for shadows missing at
  the sides (#81) took away, and on an M1 Pro MacBook Pro it takes 1.5 to 1.7 ms less GPU time a
  frame in a race than 2x, and about 190 MB less memory. The row shows "Auto (3600x1600)". Other
  graphics cards keep 2x, and Steam Deck and Steam Frame keep 1x (GitHub issue #90).
- **A gentler Frame Rate Auto on iPhone, iPad and Mac** (GitHub issue #71): Auto no longer drops
  to 30 just because the system reports the device as hot ("serious") while the game still holds
  60. It keeps 60 for as long as the game holds it, and drops to 30 when it can't, or at once at
  "critical", the last step before the system starts shutting things down. At 30 it tries 60
  again after a few minutes, even while the device is still warm, instead of waiting for it to
  cool all the way down, which can take half an hour on a phone; a try that doesn't hold waits
  longer before the next. Frame Rate's default is still 60.

### Fixed

- **The rear-view mirror and the reflections on the car**: their picture had stair-stepped edges at
  every setting, because SpeedBreaker drew the car's surroundings with one sample a pixel where the
  game asks for four. Now they get four (drawn at twice the size each way and averaged), so the
  mirror's edges and lamp posts are smooth, close to the Xbox 360's. It costs about 0.4 ms of GPU
  time a frame in a race on a Steam Deck, and nothing measurable on an M1 Pro Mac (GitHub
  issue #89, reported by dregomz).
- Shadow Resolution above 1x: the game checked the whole shadow map for changes at every draw that
  uses it, and now checks again only after new data is written. On a Steam Deck, measured with the
  3600x1600 map, that takes about 1 ms a frame off the render thread, and the busiest city stretch
  we test runs at about 57 fps instead of 52. 1.5x and 2x went through the same check, so if you
  chose one of them yourself, it runs lighter too.
- iPhone, iPad, Mac, Steam Deck and Steam Machine: the game spends less of the CPU waiting, with
  the same picture and frame rate (GitHub issue #71). Threads that wait for the GPU, for new work
  or for their next turn now check less often and go to sleep sooner, and one late wake-up no
  longer makes a thread spin for a whole second. In a race on an iPhone 18 Pro Max that's 6 to 16 %
  less CPU and 9 to 21 % less CPU energy (13 to 42 % less in the menus), and on an M1 Pro Mac 4 to
  12 % less CPU power, at the same 60 fps. On a Steam Deck only the wait for new work and the late
  wake-up fix are on, because the other two cost frames in the busiest scenes there: about 8 % less
  CPU in a race and 13 % less in the menus, also at 60 fps. On a Steam Machine all but the wait for
  the GPU are on, because that one costs frames in the busiest scenes there: about 12 to 14 % less
  CPU in a race and 9 to 15 % less in the menus, also at 60 fps. Thanks to Simonxdd for pointing at
  the busy waits.
- When the graphics driver stops answering and the system resets the GPU (reported with Intel
  graphics on Windows: GitHub issues #57, #99 and #101, from Astrax2005, AhmadAbd9843 and
  swifty-tekno), the game now closes within a few seconds and writes a crash report. Before, it
  could also freeze for good, with no report. The resets themselves aren't fixed yet; the report
  now says more about where they happen.
- Sharper UI: where its last pass has nothing to do (the picture isn't enlarged, or is enlarged by
  a whole number, as at a Mac's default), the game no longer prepares that pass every frame. On an
  M1 Pro Mac that's about 0.2 to 0.45 ms less GPU time a frame, with the same picture.
- On an iPhone, at 16:9 and on ultrawide screens, the menus' graffiti tags now start at the top
  edge of the screen, as they do on a 16:10 Mac since v0.2.3 (GitHub issue #87).

### More about it

- NFSMW_CUBE_AA=off draws the mirror's surroundings the old way, for comparing.
- With a German or Spanish PAL disc, saves are in `save-pal-de` or `save-pal-es` instead of
  `save`, and that's where a save to bring in goes.
- NFSMW_EFFICIENCY=0 makes the game wait the v0.2.5 way, and NFSMW_AUTO_FPS=classic gives Frame
  Rate's Auto its v0.2.5 rules, for comparing. NFSMW_CPU_LOG=<seconds> (iPhone, iPad, Mac, Linux
  and the Steam Deck) adds a line to the log with each thread's CPU use, and on iPhone, iPad and
  Mac the CPU energy.
- NFSMW_GPU_MARKERS=1 (or 2, for every draw) marks the GPU's progress through each frame, so the
  crash report after a reset says which part of the picture it had finished and which it was
  drawing. It's off by default: on Intel graphics it costs about 0.5 to 1.5 ms of GPU time a frame.
  On Windows, the log also lists the GPU resets Windows recorded in the last 14 days.
- NFSMW_UI_MASK_LAZY=0 prepares Sharper UI's last pass every frame, as v0.2.5 did.

## v0.2.5

### What's new

- **7.1 Speakers** (Settings > Audio, off by default): the game's sound is 5.1, so on a 7.1
  speaker system one pair of surround speakers stays silent. On, the two surround channels play
  on both the side and the rear pair, each a little quieter so the total stays the same. It
  changes nothing on outputs that aren't 7.1, and the line under the setting says whether yours
  is (GitHub issue #91, suggested and tested by Igor4276).
- **Shadow Edges** (Settings > Graphics): smoother sun shadows. Smooth softens the stair steps
  along the edges of car, building and pole shadows; Classic keeps the edges as the Xbox 360 drew
  them. Auto is Smooth everywhere except the Steam Deck, where the busiest city scenes would
  otherwise drop an occasional frame; you can still choose Smooth there. The change takes effect
  at once, without a restart (GitHub issue #90).
- Shadow Resolution's Auto shows the shadow map size it picked, for example "Auto (3200x3200)".

### Fixed

- Steam Machine on a 3440x1440 screen at Internal Resolution 3x: the pause menu over a race holds
  60 fps instead of about 52, and so does the busy start of a race, which dipped now and then.
  Above 1x, the game now copies parts of the picture a cheaper way, a few times each frame; a Mac
  at 4K and 2x runs as before.
- The What's new note no longer shows a line that starts with an issue number, such as "#90", as
  a heading.

### More about it

- NFSMW_SPEAKERS_71=0/1 and NFSMW_SHADOW_EDGES=auto/smooth/classic override the two settings.
- NFSMW_SCALED_HOST=1 makes those copies the v0.2.4 way at every Internal Resolution, for
  comparing (0: the new way at every one, 1x included).
- For builders: the five Cops setup hooks of Quick Race are plain hooks now, so the region address
  scan (runtime/region/hook_addresses.py) finds them and a regenerated region table keeps them.
  Nothing changes in play. Thanks to HungryManticore (pull request #82).

## v0.2.4

### What's new

- **Shadow Resolution Auto** (Settings > Graphics), the new default: 2x when Internal Resolution
  renders at 2x or more, otherwise 1x. Car and road shadows are sharper on 1440p and 4K screens,
  and on a 1080p screen where Internal Resolution's Auto renders at 2x (a dedicated GPU, or a Mac).
  Where Internal Resolution stays at 1x, so do the shadows: Intel integrated graphics on Windows,
  iPhone and iPad. Steam Deck and Steam Frame keep 1x shadows at any resolution, docked too, where
  2x would cost too much speed. After the update, a Shadow Resolution of 1x from an earlier version
  becomes Auto, once; 1.5x and 2x are kept, and so is a 1x you choose from now on (GitHub
  issue #90, reported by deus-ex-machine).
- **Player 1 follows the controller you last pressed**: with more than one controller connected,
  pressing a button, a trigger or a stick on any of them makes it player 1, with no setting
  needed. A docked Steam Deck in Desktop Mode now answers the pad in your hands instead of its
  own controls, and a pad connected after the game starts works at once. Drift and a resting
  trigger never count. The settings menu follows player 1 too. In split screen, player 1 keeps
  the controller used before split screen began, and player 2 joins as before (GitHub issue #66,
  suggested by krittinen).
- **Updates at startup**: once at each launch, SpeedBreaker asks GitHub whether a newer version is
  out. If so, a short notice says so, and Settings offers "Update to v0.x.y", which shows what's
  new and the download page (in your browser, or as a QR code to read with a phone). Only the
  question goes out, with the version you run: nothing about you or this device. Turn it off with
  Settings > Advanced > Check for Updates at Startup; Check for Updates still works by hand.
- **Intel Macs** (build from source, community-tested): SpeedBreaker now builds and runs on an
  Intel Mac with macOS 15 or later and a CPU with AVX2, using MoltenVK 1.4.2. There's no Intel
  Mac download; the README's "Building from source" has the steps. A player runs it with an AMD
  Radeon RX 6600 XT; we have no Intel Mac to test on, and Intel graphics haven't been tried.
  Thanks to vorno-crole (pull request #58).
- **Cops in Quick Race** (Quick Race > Custom Race, in the race options): a new Cops row, Off by
  default, puts the police in Circuit, Sprint, Lap Knockout and Speedtrap races. It's offered in
  single player only (not in Drag races or split screen). Thanks to HungryManticore (pull
  request #82).
- **The German (PAL) disc, in builds from source.** A build with its code (README, Building from
  source, step 2) plays it like the Spanish one: its own code, German movies and police radio, and
  German as the Language row's default. It installs beside a USA or Spanish install, with its saves
  in their own folder (save-pal-de/). The downloads don't include it yet: their installer refuses
  the German disc up front, saying it needs a build with its code. Thanks to JokerGermany (pull
  request #88).

### More about it

- NFSMW_QUICK_RACE_COPS=0 removes the Cops row.
- For builders: ppc-pal-de/ from config/pal-de/ (-DSB_PAL_DE=OFF leaves it out).
  survey/func_map.py and survey/region_map.py --region pal-de made its tables, and do the same for
  another region (docs/REGION_PAL_DE.md).

## v0.2.3

### What's new

- **Sharper UI** (Settings > Graphics, on by default): above 1x Internal Resolution, the menus'
  and the HUD's text, icons and panels are enlarged with a sharper filter instead of a blur, so
  they look crisper on 1440p and 4K screens. Where the finished picture is then enlarged to the
  screen by an uneven factor (for example 1440p to 4K), the UI's pixels also take FSR 1's
  edge-aware upscale instead of the bicubic one and skip the anti-aliasing pass, which had
  softened and dimmed them, at every screen shape (16:10 and ultrawide included). The art,
  layout and colors are the game's own; only the enlarging changes. Off is exactly as before
  (GitHub issue #85, suggested by The-RiVaL).
- **Movie Upscaling** (Settings > Graphics, Sharper by default): the game's 720p movies (the
  intro and the cutscenes) are enlarged with a sharper, edge-aware filter: FSR 1's upscale where
  the movie reaches the screen at 1x, the same filter as Sharper UI above 1x, and a Lanczos
  filter on iPhone and iPad at 1x. Colors and brightness are unchanged. Original keeps the
  movies as before.
- Anisotropic Filtering's Auto is 16x on a Mac rendering at 1x Internal Resolution (was 4x on
  Macs with integrated graphics): roads and lane markings ahead stay sharper, at no measurable
  cost. Above 1x, and on other devices, Auto is unchanged.
- Mac: the game uses a little less CPU in races and in the menus, with the same frame rate: the
  part that stands in for the Xbox 360's graphics command processor goes to sleep sooner while it
  has no work.

### Fixed

- Menu edges on screens taller than 16:9 (a 16:10 MacBook, the Steam Deck, an iPad) with Aspect
  Ratio on Fill Screen (GitHub issue #87, reported by DoubleDips): the black graffiti header of the
  Options screens no longer ends in a straight cut with the 3D scene showing above it (the game
  draws it a little past the top of a 16:9 picture; on a taller screen its top part is now drawn a
  little taller so it reaches the screen's edge), and the graffiti tags that drip into view on the
  Options menu now start at the top of the screen instead of a little below it. 16:9 pictures are
  unchanged. The dim behind a dialog ("Loading a new alias", "No aliases were found") now reaches
  the top row of the screen.
- The Rap Sheet's black page now fills the whole screen at every screen shape, 16:9 included,
  instead of leaving a thin frame of the scene behind it (as the Blacklist bios already do since
  v0.1.6). The dialog dim's top rows are dimmed at 16:9 too.

### More about it

- NFSMW_SHARP_UI=0/1 and NFSMW_MOVIE_UPSCALE=original/sharper override the two settings.
  NFSMW_UI_MASK=0 keeps Sharper UI but turns off the UI's FSR 1 pass at the screen (it never
  runs with HDR Output on, at 1x, or when the picture is enlarged by a whole number).
- Mac: NFSMW_CP_IDLE_SPIN_US sets how long the command processor waits for new work before it
  sleeps, in microseconds: 500 on a Mac now; 2000, as before, on iPhone, iPad, Linux, SteamOS
  and Windows.
- NFSMW_EDGE_PIECES=0 turns off the taller-screen fixes for the Options screens' graffiti header
  and tags above, for comparing with the earlier picture.

## v0.2.2

### Fixed

- Distant grass on the roadside verges still turned black on AMD Radeon RX 6000 cards under
  Windows (#67, #54): v0.2.1's fix was aimed at the wrong thing. AMD's Windows driver picked the
  close-up row of lighting values in the shader that draws the far part of the verge, so the far
  band came out at about a fifth of its brightness. On AMD's own driver, pixel shaders now keep the
  Xbox 360's registers as separate variables, which it compiles correctly; other GPUs and drivers
  run the same shaders as before. Reported by siddharthkuradia and agustinlopez9; thanks to
  siddharthkuradia and ZeroDarlingxx for the RenderDoc captures and for testing the fix.
- The sun's shadows now reach the left and right edges of the picture at every screen shape,
  16:9 included. The game fits its shadow map to a narrower view than the one it draws, so the
  picture's sides came out unshadowed: on an ultrawide screen (Aspect Ratio on Fill Screen) by a
  wide margin, and at 16:9 near the camera, where the original game on the Xbox 360 also left
  these gaps. The shadow map now covers the whole view, so its shadows are a little softer than on
  the 360; Shadow Resolution 1.5x or 2x sharpens them again (GitHub issue #81, reported by
  Nelson340; krittinen spotted it at 16:9 too).
- With HDR Output on, the game seen through the settings overlay looks as it does in SDR: it no
  longer brightens under the panel when HDR comes on, and bright highlights, such as the shine on
  a car's hood in the menus, no longer show through the window.
- Windows (beta): the sun's shadows cost the graphics chip less each frame, with the same picture,
  as in Windows beta 4 (the Mac, iPhone and iPad have done this since v0.2.0).

### More about it

- Shadows: NFSMW_SHADOW_FIT=view (the default) fits the shadow map to the view's own projection;
  =aspect widens the game's fit with the screen only (a no-op at 16:9), and =game keeps the
  original fit, for comparison.
- AMD: the log's "[renderer] shader registers:" line says which shaders use separate variables
  ("variables in pixel shaders" on AMD's own driver, "array" elsewhere). NFSMW_SCALAR_REGS=0 turns
  it off, 1 uses them in vertex shaders only, 2 in pixel shaders only (the default there), 3 in
  both. Testers found that only the pixel shaders matter: 2 and 3 fixed the grass, 0 and 1 didn't.
- Windows: the log's "[renderer] deferred shadow resolves" line says the shadow map is sampled in
  place; NFSMW_SHADOW_DEFER=0 turns it off. Linux and SteamOS are unchanged.

## v0.2.1

### What's new

- **HDR output** (Settings > Display > HDR Output, off by default) on a Mac with an HDR display,
  on SteamOS and the Steam Deck OLED with HDR on, and on Linux and Windows PCs whose system is in
  HDR: the game's highlights — the sun, headlights, lit signs — reach the display's extended
  range. This settings overlay stays at standard brightness; the game's own front end and HUD are
  part of the picture, so their whites follow the highlights too. HDR Strength sets how far
  highlights go above white: 2x by default, up to 4x. HDR Paper White sets how bright ordinary
  white is in HDR10; Auto matches the system (400 nits on SteamOS and the Steam Deck, 200 on
  Windows and Linux, 100 on a Mac). A mostly white frame is dimmed toward SDR, so a boot flash or a
  full-screen logo doesn't become a 4x flash. On a Mac, HDR Format chooses Auto, Extended Linear,
  or HDR10 (PQ). Implemented by @danielgpinheiro, from @DoubleDips's idea (GitHub issue #25).
- **Shadow Resolution** (Settings > Graphics): draws the sun's shadows at 1.5x or 2x for sharper
  edges, at some GPU time and memory. 1x, the default, is as on the Xbox 360. Thanks to krittinen
  (pull request #52).
- **Cooler Colors** (Settings > Display, off by default): a cooler picture with less of the
  game's yellow, over the whole game picture. Off keeps the game's own colors, as on the Xbox 360.
  Thanks to Namiidev (pull request #50).

### Fixed

- Distant grass on the roadside verges turned black on AMD Radeon RX 6000 cards under Windows
  (#67, #54). Shaders that look up their lighting per pixel now read it the way every driver
  handles; other GPUs show the same picture as before (NFSMW_CONST_REL_RING=0: the old read).
- Anisotropic Filtering at 8x or 16x drew a light outline round dirt-road decals in shadow (#70):
  the sun's shadow map keeps the game's own filtering, whatever the setting.
- iPhone and iPad builds from source: scripts/ios/build.sh no longer stops silently after the
  compile when the optional PAL (Spanish) code isn't built. Thanks to logicsandbox (pull request
  #72).

### More about it

- HDR Output uses either a 16-bit-float swapchain in extended linear sRGB (macOS EDR) or a 10-bit
  swapchain in HDR10/PQ with static metadata (everywhere else, and on a Mac by choice); the log
  says "swapchain: HDR" or "swapchain: HDR10" with the choice. Outside macOS it's offered where the
  surface lists an HDR10 format, which a system in HDR (or gamescope with its HDR output on) does;
  otherwise the picture stays standard range. The game renders into its usual 8-bit SDR surfaces
  first, and the composite expands by Rec.709 luma rather than each channel, so bright colours
  keep their hue. White is 1.0 in EDR and HDR Paper White's nits in HDR10; HDR Strength picks the
  peak above it, and a frame-average limiter, measured on the GPU in the same frame, lowers the
  peak toward white when the scene is mostly white, keeping MaxFALL at paper white. A local limit
  does the same for large bright areas (tyre smoke, the sun's halo): each part of the screen adds
  at most a tenth of white above SDR, so smoke no longer glows as a flat blob while small lights
  keep the full peak (NFSMW_HDR_LOCAL_BUDGET=0 turns it off). EDR's current headroom follows the
  display every frame, and the log notes when it changes. Bug-report screenshots and NFSMW_CHECK_PRESENT_SEC
  captures stay standard-range; the PPM decodes PQ from BT.2020 back to Rec.709. NFSMW_HDR=1,
  NFSMW_HDR_FORMAT=auto|edr|hdr10, NFSMW_HDR_STRENGTH=2x|3x|4x and
  NFSMW_HDR_PAPER_WHITE=auto|100|200|300|400 set them for a run; iOS and Android don't offer them.

## v0.2.0

### What's new

- **The European (PAL) Spanish disc is supported.** One app plays either disc: the PAL one starts
  in Spanish, with its Spanish movies and police radio (Settings > Game > Language still switches
  the menus and race text). Installing it beside a USA install keeps both, each with its own saves.
  The USA disc plays exactly as before.
- **Smooth Motion on SteamOS and Linux PCs** (Settings > Display): up to 120 fps on a 120 Hz
  screen, and 90 on a 90 Hz one. It drops to an even 60 whenever pictures can't be shown on time.
  Not on the Steam Deck, which stays at a steady 60.
- **Cheaper shadows on Macs and iPhones**: the sun's shadows cost the graphics chip less each frame,
  and look the same.
- **Lower CPU use on Macs**: the game waits instead of spinning while it has nothing to do. Thanks
  to Simonxdd (pull request #48).
- **Settings... in the Mac menu bar** (Cmd+,). Thanks to SOHAM4884 (pull request #47).
- **Internal Resolution names the real size**: each entry shows what it renders on your screen
  (a Steam Deck with Fill Screen shows 1x (1280x800)), and Auto shows what it picked.
- **A new app icon.**

### More about it

- The installer tells the two discs apart, says which one it found, and checks every file against
  that disc's list. Other regions (German and the other PAL discs) can't install yet.
- The game is about twice the size it was: each disc's code is built in.
- Split screen renders at most what Auto would for your screen (3440x1440 at Internal Resolution
  3x: 3440x1440), so it holds 60 fps where it dipped now and then; single player keeps your setting.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.9

### What's new

- **Nine more languages** (Settings > Game > Language): French, German, Italian, Spanish, Dutch,
  Swedish, Danish, Polish and Finnish, from the USA disc's own files. The menus and the race text
  switch (European languages show km/h) the next time the game starts; the movies and the speech
  stay in English, as the USA disc has them. English stays the default. Thanks to
  wendersonrodrigues, who found where the game picks its language (pull request #26).
- **Fill Screen renders the screen's own shape**, so it's sharper on screens taller than 16:9: a
  Steam Deck draws 1280x800 at 1x, pixel for pixel, instead of stretching 720 rows to 800. 16:9
  screens look exactly as before. Thanks to krittinen for the report and the screenshots
  (issue #34).

### Fixed

- Mac: a wired Xbox One or Series controller can't rumble (macOS takes the rumble and the
  controller does nothing). The game now says so once: pair it over Bluetooth for rumble.

### More about it

- The line under the Language row says what your installed files give the language you choose.
  The row isn't shown on iPhone and iPad.
- SteamOS and Linux: the log names a graphics card's PCIe link and warns when the card reaches
  the game's memory over PCIe, to help track down slow GPUs (issue #40).
- `NFSMW_NATIVE_SHAPE=0` keeps the old 16:9-shaped frame for a run, to compare.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.8

### What's new

- **Two-player split screen** (Quick Race > Split Screen): with two controllers, each player gets
  their own half of the screen. The second controller joins at "Player 2 press START". If either
  player's controller disconnects, the game pauses and says so until it's back (issue #28).
- **Smooth Motion** (Settings > Display), on a Mac with a 120 Hz screen (ProMotion or a 120 Hz
  monitor): up to 120 fps. The game still runs at 60 steps a second, as on the console, and draws
  one more picture between each two. It's off by default and takes effect the next time the game
  starts. When a scene is too heavy, it eases off, down to an even 60 for a few seconds.
- **USB steering wheels (experimental).** A Logitech G29 steers, the pedals are the throttle and
  the brake, the paddles shift gears, and the menus work from the wheel's buttons. Settings > Wheel
  (shown while a wheel is plugged in) has the steering range, deadzone, response, force feedback
  and Calibrate for other wheels. Tested with a G29 on a Mac; the steering feel is still being
  tuned, so feedback from wheel owners is very welcome. Thanks to byteofmydream, who wrote it
  (pull request #29).

### Fixed

- Now and then in a race, especially on a busy Mac, the engine (or another sound) dropped to a
  murmur until the next gear change. The game's own sound code took a moment where it didn't get to
  run for a console overload and cut sounds; it no longer does. Thanks to Omega3komma3 for the
  report and the video (issue #35).
- The fade to black before some cutscenes and loads (such as the career prologue's last race)
  now covers the whole screen, top and bottom, on screens taller than 16:9 (a MacBook, a Steam
  Deck), instead of leaving the scene showing above and below it.
- A preventive memory fix for Apple-silicon Macs, iPhones and iPads: handing memory back could
  clear a little more than it should. It wasn't seen to happen in play.

### More about it

- Split screen runs at 60 fps on a Mac and on a Steam Deck at its Auto resolution; at higher
  Internal Resolutions it can drop below.
- Smooth Motion isn't on SteamOS, Linux or iPhone and iPad yet. Internal Resolution's Auto picks
  for two pictures a step (1x on an M1 Pro); the controls answer a few milliseconds later.
- Wheels: other wheels than the G29 are used as best the game can work them out; Calibrate teaches
  it yours. Force feedback works on a Mac through SDL's own Logitech driver (the G29 in its PS3
  position, G27, G25, Driving Force GT and Pro; not a G29 in its PS4 position, a G920 or a G923).
  On SteamOS and Linux the wheel should steer as on a Mac; force feedback there isn't tested yet.
- The log now says when the game's sound code would have dropped sounds, at most once a minute.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.7

### What's new

- Smoother on 120 Hz screens on SteamOS and Linux, and on 180 and 240 Hz ones: each frame now
  stays on screen for exactly two refreshes (three at 180 Hz, four at 240 Hz), as a 60 Hz screen
  shows each for one. Until now some frames stayed for one refresh and the next for three,
  a small, uneven stutter that came and went. Macs are unchanged.
- A note, once, when your screen runs at a rate 60 frames a second can't share evenly (90 Hz on a
  Steam Deck OLED, 144 or 165 Hz monitors), which makes motion stutter: it says how to set the
  screen to 60 Hz or 120 Hz, or to turn on variable refresh. It waits for a menu or a pause rather
  than coming up mid-race, pauses the game while it's open, and doesn't come back for that rate
  once closed. It never shows with variable refresh, nor on a Mac's ProMotion screen.

### More about it

- Tested on simulated 120, 180 and 240 Hz screens (a nested gamescope session on a Steam Machine,
  whose own TV tops out at 60 Hz): 99.9% or more of frames shown evenly, against 77-88% at 120 and
  240 Hz before. Not yet on a real 120 Hz panel: a report from yours would help.
- Each frame reaches a 120 Hz screen about as soon as it did in v0.1.6, now evenly. While frames
  take longer (loading, a heavy scene), each is shown a refresh or two later, evenly, rather than
  some on time and some late.
- As at 60 Hz, this needs a graphics driver that reports when each frame reaches the screen
  (Vulkan's present wait); the log's "[vblank] locked to every 2nd refresh" line says it took.
  With variable refresh on, the game leaves the screen to follow its frames, as before.
  NFSMW_REFRESH_MULTIPLE=0 brings back v0.1.6's behaviour.
- The note's words are in the log too ("[video] refresh notice"), and NFSMW_REFRESH_NOTICE=0 turns
  it off. Where your screen's rate is recorded once the note is closed: settings.toml's [app]
  refresh_notices. On a Steam Deck it points to Quick Access > Performance; the names of Steam's
  settings in it haven't been checked on a Deck yet.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.6

### What's new

- No more lost sound followed by a freeze. If your audio output stopped taking sound for a while,
  the game's sound stopped for good, and the game later froze, for example on the save screen
  after an event. Every version so far had this. Now the game keeps running, unheard, and the
  sound comes back as soon as the output takes audio again. Thanks to Omega3komma3 for the report
  and the two bug reports (GitHub issue #20).
- No more rectangular borders in the Showcase (where you rotate and zoom around a car, in the car
  lot, the customize shop and on a Blacklist rival's car) or around a Blacklist rival's bio. The
  Showcase darkens the edges of the garage, and that darkening stopped short of the edges of the
  screen; the bio's black panel did the same. On a 16:9 screen that left a thin border, as on an
  Xbox 360, whose TV hid it past the edge of its screen; on a taller screen such as a MacBook or a
  Steam Deck the Showcase's border was wide at the top and bottom. Both now reach the edges of the
  screen, on every screen shape. Thanks to DoubleDips, who reported it, and m9cy884mv6-a11y, who
  confirmed it on the Steam Deck (GitHub issue #19).
- Mac: in a window, the picture now runs up under a transparent title bar, and the window's
  buttons show only while you move the mouse over it. Thanks to aleszczynskig, who wrote it
  (GitHub pull request #23).
- Mac: on a MacBook Pro's 120 Hz ProMotion screen, switching fullscreen on or off, or resizing the
  window, could close the game now and then (since v0.1.4; its crash report named "mutex lock
  failed"). It no longer does.
- A quit asked for from outside the game is now a normal quit: the stop signal a launcher sends,
  Ctrl+C, or closing the terminal the game was started from. Your settings are saved, as with
  Quit Game. Closing its terminal used to end it on the spot, and every session, even one ended
  with Quit Game, left a crash marker in its logs folder until the next start.

### More about it

- The sound: the log now says when the audio output stopped taking audio and when it came back,
  and a hang report includes the audio's state.
- The borders: the few black frames between two shots of the career's opening scene are now
  black to the edges of the screen too.
- The title bar: the window's saved size now takes in the title bar, so a window from an earlier
  version opens a title bar shorter, with the same picture.
- Quitting: a crash still saves a crash report, and the next start still offers it. A session
  that ended without quitting (stopped by force, or the power going) now leaves its marker, and
  the next start's log says so.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.5

### What's new

- Settings > Controls: every keyboard control can be reassigned, and each control has two keys.
  Choose a row, Left or Right for its first or second key, press A or Enter, then the new key; Y
  clears a key, X puts a row's defaults back, Reset page the whole table. The default keys are
  unchanged (the arrows steer as well as A and D), and the left stick click gets a key of its own,
  Z. Thanks to love-gamer, who wrote it (GitHub pull request #12).
- Settings > Graphics > Upscaling has a third choice, FSR 1 (AMD FidelityFX Super Resolution 1),
  for a window much larger than the Internal Resolution (1x on a 1440p, MacBook or 4K screen):
  curves, wires and diagonals stay smooth where bicubic shows steps, such as lamp posts against
  the sky or the speedometer's needle. It is used only when the picture is enlarged. Bicubic stays
  the default. Not on iPhone and iPad.
- The race results screen no longer shows a thin strip of the race above and below it. An Xbox 360
  draws that strip too, and a TV of the time hid it past the edge of its screen; today's screens
  show the whole picture, so it is now black, on every screen shape (Steam Deck, 16:9 and others).

### More about it

- The Controls page: the keys are saved by name in settings.toml's `[keys]` table (`w`,
  `left_shift`, `none`). F1, Esc (it cancels a wait) and the Cmd and Windows keys can't be
  assigned. If you go back to v0.1.4 and change a setting there, it forgets the Controls page's
  keys.
- FSR 1: Sharpening sets its sharpening pass too (0.3 of its full strength by default). Bicubic
  stays the default because FSR 1 makes foliage look a little painted, costs more GPU time (about
  1 ms a frame on an M1 Pro at 1080p, 0.1 ms on a Steam Machine), and with Internal Resolution on
  Auto most screens aren't enlarged at all.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.4

### What's new

- The picture now matches a real Xbox 360 on a TV: slightly deeper shadows and slightly brighter
  mid-tones. The game sets a gamma ramp for the console's TV output, and SpeedBreaker never
  applied it until now. The new Settings > Display > Xbox 360 Display Gamma is on by default, also
  after an update: to get the previous look back, turn it off.
- Settings > Display > Brightness: lighter or darker shadows and mid-tones, from -5 to +5, a
  gentle step at a time, like a TV's brightness. Black and white stay put, and only the game's
  picture changes, never the menus. At 0, the default, it leaves the picture as it is.
- The game's own Brightness slider (pause menu > Options > Video) now changes the picture as you
  move it, as on an Xbox 360: the game writes a new gamma ramp for each step, and SpeedBreaker
  applies it. It needs Settings > Display > Xbox 360 Display Gamma, which is on by default; with
  that off it does nothing, as before. If you moved the slider in an earlier version and the game
  has saved since, that brightness now takes effect: a slider left at maximum gives a much
  brighter, washed-out picture, as a 360 with that save would show. Set the slider back to the
  middle, or press Y (Defaults) and choose Yes. Thanks to m9cy884mv6-a11y for the report (GitHub
  issue #18).
- Keyboard: the right stick has keys, O and L for up and down, K and ; for left and right. The
  game shifts gears with the right stick, so you can now shift from the keyboard and finish a
  drag race. Thanks to love-gamer, who wrote it (GitHub pull request #11).
- Settings > Quit Game, at the bottom of the menu after Close: quits SpeedBreaker with a controller,
  the mouse or the keyboard, so a fullscreen game no longer needs a keyboard shortcut to leave. It
  asks first, with Cancel chosen, so no single press quits. Not on iPhone and iPad, where apps are
  closed from the app switcher.
- Settings > Display > Fullscreen now decides how the game starts, every time. On a Mac, the
  window's green button (or Ctrl+Cmd+F) switches fullscreen until you quit, so the game no longer
  sometimes starts fullscreen and sometimes not.
- Mac: the mouse pointer no longer sits over the game. It hides after two seconds without moving
  while you play, and comes back as soon as you move the mouse; in the settings menu and the
  installer it stays. Thanks to DoubleDips for the report (GitHub issue #15).
- Mac: smoother frame pacing. The game's 60 Hz clock now keeps time on macOS (it ran up to 9 ms
  late), and on a MacBook Pro's 120 Hz ProMotion screen each frame now follows the last by 1/60 s
  instead of arriving whenever the GPU finished it. Other screens show frames as before, and the
  timing turns itself off if a screen doesn't keep it.
- On slow GPUs, below 15 fps, the game no longer runs a few percent slow: its clock now keeps up
  with the screen (a laptop with Intel graphics at Internal Resolution 1.5x, about 12 fps, ran 4%
  slow).
- Changing the window's shape while a movie plays (for example the green button during the
  opening movie) no longer shows a stray "EVENT HANDLER" label above the picture.

### More about it

- The gamma ramp: the game sets it when it starts, and the console applies it to every frame on
  its way to the TV. Two real Xbox 360 recordings of the intro movie and the title screen match it
  to within half a level, against about two levels without it. With Xbox 360 Display Gamma off
  and Brightness at 0, the picture is exactly the one of earlier versions.
- The game's slider: each step writes a new ramp, which shows on that frame. At its lowest, its
  default and its highest, the picture's average brightness moves by about -13, +1 and +24 levels
  (of 255) against Xbox 360 Display Gamma off. The game keeps the slider in your alias's save the
  next time it saves the profile; without an alias it starts at the middle every time.
- The right-stick keys: holding both keys of a pair centres the stick. No other key changed.
- Fullscreen: a switch the game didn't ask for (on a Mac, the green button or Ctrl+Cmd+F) lasts
  until you quit and never changes the setting. While the window differs from the setting,
  Settings > Display > Fullscreen says NOW FULLSCREEN or NOW WINDOWED; choosing On or Off there
  saves it and switches the window.
- The pointer hides only over the game's window, so in a window it still shows over the desktop,
  and the mouse is never captured.
- The pacing: macOS let the thread that drives the game's 60 Hz clock wake up to 9 ms late; it
  now runs with real-time priority. And a ProMotion screen shows each frame as soon as it's ready,
  so frames that took a little longer to draw arrived unevenly: SpeedBreaker now asks for each
  frame to be shown at a set time after its tick. Measured on a MacBook Pro (M1 Pro) in
  fullscreen: 99.9% of frames 1/60 s apart in menus and about 94% while driving (99-100% on the
  open road, less in the heaviest scenes, where a frame takes longer than the time allowed),
  against about a quarter without it, for about 5 ms more latency.
- The slow clock: when a frame took longer than six screen refreshes, SpeedBreaker started its
  count over and dropped up to three refreshes of game time each time; below 15 fps that happened
  every second or so. That time is now given back over the next frames. Above 20 fps nothing
  changes. Checked by replaying frame timings recorded on that laptop: game time went from 96% to
  99.9% of real time.
- The label: it belongs to a menu the game keeps just above the picture. After a window change
  mid-movie the game kept the old window's layout for it, so the label slipped into view; it now
  gets the new layout at once.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.3

### What's new

- Smoother driving: no more small hitch every few seconds (the car jumped ahead, then stood
  still for a frame or two), which frame-time graphs didn't show (GitHub issue #9). Thanks to
  m9cy884mv6-a11y for the careful report.
- Sun shadows of cars, walls and tunnel roofs: cars cast their hard shadow in sunlight again, and
  walls, barriers and tunnel roofs shade the road and the cars, as on the Xbox 360. Inside tunnels
  the car no longer flickers between sunlight and tree shadows (GitHub issue #3). Thanks to the
  players who reported the flicker on GitHub and the missing car shadows on Reddit.
- Nitrous light trails are as long as on the Xbox 360 again: at 60 fps they were half as long, and
  looked brighter (GitHub issue #10). Thanks to jaswinprakash for the report, and to victorgbd,
  whose Android port of another Most Wanted recompilation found the cause.
- Pause menu > Performance Tuning: each slider has its own name again (Steering, Handling, Brakes,
  Ride Height, Aerodynamics, Nitrous, Turbo or Supercharger) instead of "Steering" on every row
  (GitHub issue #8).

### More about it

- The hitch: the game's main loop runs a couple of frames ahead of the screen. When one of its
  frames took longer, SpeedBreaker gave it two or three steps of game time and the next ones
  none, while the screen still showed one frame per refresh. A frame the screen shows for one
  refresh now runs one step. The game's speed is unchanged.
- The shadows: the game draws cars, walls and tunnel roofs into its sun shadow map as plain solid
  shapes, which on the Xbox 360 run no pixel shader. SpeedBreaker ran the trees' leaf-cutting
  shader on them too, and it threw them all away. Checked against real Xbox 360 footage of the
  same race. Sunlit roads are as bright as in v0.1.1 and v0.1.2.
- The light trails: the game draws them from where the car was over its last two frames, and the
  Xbox 360 races at 30 fps, so at 60 fps they covered half the distance. They now span the same
  time as on the 360. At Frame Rate 30 nothing changes.
- The tuning labels: the recompiled code looked up each row's name in a table that had lost all
  but its first entry.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.2

### What's new

- Internal Resolution 1.5x (1080p), in Settings > Graphics: a much sharper picture than 1x, with
  a little over half the pixels of 2x: for a GPU with room above 1x but not for 2x. Thanks to the
  Reddit player who asked for it.
- Laptops with two GPUs: the game now runs on the dedicated graphics card (NVIDIA or AMD), not on
  the one built into the processor. On Linux with NVIDIA's driver, the launcher also turns on
  NVIDIA's PRIME render offload: thanks to lydacious for the idea and the first version (GitHub
  pull request #6).
- Portable mode on Steam Deck, Steam Machine and Linux: put a file named `portable.txt` next to
  `speedbreaker.sh`, and SpeedBreaker keeps your settings, saves, logs and caches in that folder,
  and installs the game there too. Move or copy the whole folder to another machine and play on
  (GitHub issue #1).
- Taller and wider screens: the sun's glare is round again (it was stretched up to 1.33 times
  taller on the Steam Deck, 4:3 and 3:2, and wider on ultrawides); no faint line of a letterboxed
  movie shows in the black past the 16:9 picture; and the race results screen is black past its
  16:9 picture, as on a 16:9 TV, instead of showing the road behind it.
- iPhone: after a screenshot, the picture no longer shrinks into a corner of the screen with the
  settings menu blown up.
- Experimental: an IPA for iPhone and iPad, to sideload with your own Apple Account.

### More about it

- 1.5x renders 2.25 times the pixels of 1x, where 2x renders 4 times. Auto still chooses between
  whole scales (1x, 2x or 3x) as before.
- The game picks a dedicated (discrete) GPU over a built-in (integrated) one, and of two alike the
  one with more video memory. The log's `[video] Vulkan devices:` line lists every GPU it found,
  the one it uses, and why. To use another, put `NFSMW_GPU=<its number or part of its name>` in
  the launch options, e.g. `NFSMW_GPU=intel %command%`. On the Steam Deck, Steam Machine, Steam
  Frame, a Mac, an iPhone or an iPad (one GPU each) nothing changes. The launcher sets
  `__NV_PRIME_RENDER_OFFLOAD=1` only on a PC where NVIDIA's driver runs one GPU beside another and
  NVIDIA's Vulkan driver is installed, and keeps a value you set yourself.
- `speedbreaker.sh --portable on` copies what you have now (settings, saves and the installed game)
  into the folder and turns portable mode on; `--portable off` copies them back. Both copy and
  never delete: your old files stay until you remove them. Not on the Mac, where an app can't keep
  its data inside itself.
- The IPA: the game asks iOS for two memory entitlements, and a free Apple Account can give at most
  one of them, with some tools only: with a free account it may not start, or iOS may close it in
  busy scenes. scripts/ios/README.md says which tools keep what. When iOS refuses the memory, the
  game now says why on screen instead of closing.
- iPhone and iPad: on iOS 27 the screenshot screen could leave the game laid out as if the phone
  were held upright, until the game was closed. The game now checks its picture against the
  screen after coming back from the screenshot screen, the app switcher or Control Center, and
  puts it right if they disagree; an iPhone, which plays only in landscape, never draws upright.
- iPhone and iPad: Internal Resolution's Auto now decides chip by chip, and the log says what it
  chose and why. Every chip still gets 1x (720p) under Auto, the iPhone 18 Pro Max included: in a
  long race on a charger it got hot even at 1x. 1.5x and 2x are in Settings > Graphics > Internal
  Resolution. The log also records the battery level and charging state.
- After a macOS, SteamOS or graphics driver update, the first drive can stutter for a moment while
  the game rebuilds its shaders for the new system. It happens once, and the game's log now says
  so.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.1

### What's new

- The Steam Deck and 16:10 Macs fill the screen: a slightly taller view, with the HUD kept at
  16:9. Settings > Display > Aspect Ratio > 16:9 brings the bars back.
- Sunlit roads and correct shadows. A bug in the shadow map left every road in shade, on every
  device: the roads are now as bright as on the Xbox 360, and the line between shade and sun that
  followed the car is gone (GitHub issue #3). Thanks to the Reddit tester who spotted it.
- Cutscene bars: the police video camera in the career intro, and the intro's black frames, now
  cover the whole screen on taller and wider screens.
- macOS 15 Sequoia support: the Mac app runs on macOS 15 or later (v0.1.0 needed macOS 26). On
  macOS 26 it runs exactly as before.
- Linux startup crash fixes: no crash at startup on graphics cards without Resizable BAR (NVIDIA),
  and none expected on Intel's Linux driver (GitHub issue #2).
- Choose a folder... in the installer: put the game in any folder you like (GitHub issue #1).
- Check for Updates, in Settings > Advanced.
- A cleaner Linux folder: speedbreaker.sh is the only thing at the top to run, and the program
  moved into lib/.

### More about it

- Choose a folder... is on the installer's last page. An empty folder is used as it is; one that
  already holds files gets a new SpeedBreaker Game folder inside. The game remembers the folder,
  and says so if its drive isn't connected. On SteamOS the folder picker opens only in Desktop
  Mode: in Game Mode, switch to Desktop Mode and choose the folder there, or run
  `speedbreaker.sh --install <image> --dest <folder>` from Konsole in Desktop Mode (or over SSH).
- Check for Updates asks GitHub whether a newer SpeedBreaker is out. If one is, it shows what
  changed, opens the download page, and shows that page as a QR code to scan with a phone (for
  Steam Deck Game Mode and the Steam Frame, where no browser may open). Nothing is checked online
  unless you press Check for Updates.
- Steam Deck, Steam Machine, Steam Frame and Linux: always start the game with speedbreaker.sh, as
  your Steam shortcut does. The program in lib/ can't pick its libraries on its own. Unpacked over
  v0.1.0, the first start removes v0.1.0's program from the top of the folder.
- Updating keeps your saves, settings and the installed game, and needs no disc image: on a Mac,
  drag the new app into Applications and choose Replace, then Open Anyway once more; on SteamOS,
  unpack the new download over the old folder.

## v0.1.0

The first public release of SpeedBreaker: an unofficial static recompilation of the Xbox 360
version of Need for Speed: Most Wanted (2005), running natively. Bring a backup of your own USA
Xbox 360 disc: the installer checks it and installs the game.

### Where it runs

- Steam Deck, Steam Machine and Linux PCs (x86-64).
- Steam Frame, as a big flat screen in the headset (not VR).
- Mac with Apple silicon, on macOS 26 or later.
- iPhone and iPad: there's no download, you build it yourself with Xcode.
- Windows: coming soon.

### What you get

- Up to 4K: the 3D scene renders at 1x, 2x or 3x the console's 720p, and Auto picks one for your
  screen and device.
- Ultrawide screens get a wider view instead of a stretched one, and 4:3 and 3:2 screens a taller
  one, with the HUD and the rear-view mirror where they belong.
- Up to 60 fps on a 60 Hz display, a steady 30 at full game speed, or Auto, which drops to 30 only
  while the device is hot or can't hold 60.
- The original look: the low sun's glare, correct colours on Apple devices, proper car paint and
  mirror reflections, and distant textures that don't shimmer.
- A guided installer: it finds your disc image, checks that it's the right game and verifies all
  49 files as it copies them.
- Controllers work as an Xbox 360 pad, with hot-plugging and rumble. The keyboard works too.
- A settings menu that pauses the game: F1, Back + Start (View + Menu on the Steam Deck and Steam
  Frame), or a three-finger tap on iPhone and iPad. Every change applies at once.
- On iPhone and iPad, switch away and the game freezes; come back and it carries on.
- Settings > Advanced > Save Bug Report puts the logs, your settings and a screenshot in one zip
  file. Nothing is uploaded: you decide what to send.
- From this version on, the first start after an update shows what changed, once. Nothing is
  checked online.

### Good to know

- Mac: the app isn't notarized by Apple, so the first time, allow it in System Settings > Privacy
  & Security > Open Anyway.
- Steam Deck OLED: set the screen to 60 Hz.
- Steam Frame: Display > Frame Rate 30 fps is the smooth choice in the headset.

SpeedBreaker is an unofficial fan project, not affiliated with Electronic Arts or Valve. No game
files are included.
