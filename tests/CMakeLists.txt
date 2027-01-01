# The unit tests as CMake targets (-DSB_TESTS=ON at the top level), built as
# each file's header says to build it by hand: -O2 with assertions on, no
# -march. Run them with ctest from the build folder. None needs game files;
# write_watch_test needs ppc/ (ppc_config.h, generated from your own XEX).
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(RT ${ROOT}/runtime)
find_package(Threads REQUIRED)

function(sb_test name)
    cmake_parse_arguments(T "" "" "SOURCES;ARGS" ${ARGN})
    add_executable(${name} ${CMAKE_CURRENT_SOURCE_DIR}/${name}.cpp ${T_SOURCES})
    target_include_directories(${name} PRIVATE ${RT})
    target_link_libraries(${name} PRIVATE Threads::Threads)
    if(SB_MSVC_FRONTEND)
        target_compile_options(${name} PRIVATE /O2 -UNDEBUG)
    else()
        target_compile_options(${name} PRIVATE -O2 -UNDEBUG)
    endif()
    add_test(NAME ${name} COMMAND ${name} ${T_ARGS})
endfunction()

# user/settings.cpp makes its file calls through the platform layer
# (platform/file_io.h, the Windows port's): each test that links it links
# that layer as well (Windows: its folders too, with their system libraries).
if(WIN32)
    set(SB_SETTINGS_SOURCES ${RT}/user/settings.cpp ${RT}/platform/win32/file_io.cpp ${RT}/platform/win32/folders.cpp)
    set(SB_SETTINGS_LIBS shell32 ole32)
else()
    set(SB_SETTINGS_SOURCES ${RT}/user/settings.cpp ${RT}/platform/posix/file_io.cpp)
    set(SB_SETTINGS_LIBS)
endif()

sb_test(block_ranges_test)
sb_test(motion_camera_test ARGS ${RT}/gpu/renderer.cpp ${RT}/game/hfr.cpp)  # renderer.cpp's Draw and hfr.cpp's Publish are read
sb_test(shader_patch_test SOURCES ${RT}/gpu/shader_translator.cpp ${RT}/gpu/xenos/ucode.cpp)
# The Xbox 360 achievements' data (game/achievements_data.h, header only): the SPA
# (XDBF) parser, the XEX resource lookup, the Blacklist sync and achievements.txt.
# NFSMW_SPA_FILE=<the SPA cut from your own default.xex> checks the real one too.
sb_test(achievements_test)
# Where guest memory and the upload ring go (gpu/memory_plan.h, header only).
sb_test(memory_plan_test)
# A discrete GPU's PCIe link for the logs (gpu/pcie_link.h, header only; issue #40).
sb_test(pcie_link_test)
# The GPU's clock and power on the [perf] line (gpu/gpu_sensors.h), the power line and the
# memory modules of the system summary (report/linux_hardware.h): header only; issue #121.
sb_test(gpu_sensors_test)
sb_test(linux_hardware_test)
# The processor clock's line in a Windows bug report (report/clock_text.h, clock_watch.cpp; issue #57).
sb_test(clock_text_test SOURCES ${RT}/report/clock_watch.cpp)
# Linux's /proc/<pid>/task/<tid>/stat as the [cpu] line reads it (report/proc_stat.h,
# header only; NFSMW_CPU_LOG on SteamOS, item #71): sample texts, and on Linux this
# test's own thread.
sb_test(proc_stat_test)
# Which of item #71's waiting changes a run starts with (cpu/efficiency_choice.h,
# header only): Apple all four, a Steam Deck cpspin + lateguard, the Steam Machine
# cpspin + sleep0 + lateguard, Android its own row, the Steam Frame and other Linux none,
# NFSMW_EFFICIENCY over all; efficiency.cpp is read to check it uses the rule with
# video/steam_device.h's Deck and Steam Machine, and Android's row on Android.
sb_test(efficiency_choice_test ARGS ${RT}/cpu/efficiency.cpp)
# PR #93's blocking waits (cpu/sync_wait.h, header only): the event count they
# block on (no lost wake-up in 20,000 hand-overs), the vblank addresses, the
# command processor's park deadline, the write watch's stall while it parks
# (one ask, no completion lost), the frame hand-over's tests; that the waits
# for a file request use it (the freeze as a race loads); and that every
# interrupt of the GPU's wakes the waits on what its handler writes.
sb_test(sync_wait_test ARGS ${RT}/kernel/imports_sync.cpp ${RT}/gpu/command_processor.cpp)
if(WIN32)
    target_link_libraries(sync_wait_test PRIVATE winmm)  # timeBeginPeriod
endif()
# Deferred shadow resolves (gpu/shadow_lend.h, header only): their decisions,
# and a model of the renderer's against resolving every time.
sb_test(shadow_lend_test ARGS ${RT}/gpu/renderer.cpp)
# NFSMW_SHADOW_COPY's default (gpu/shadow_copy_default.h, header only): on only with
# the Intel integrated-GPU profile (Windows and desktop Linux), the variable winning;
# renderer.cpp and presenter.cpp are read to check the game uses the rule there and
# nowhere else.
sb_test(shadow_copy_default_test ARGS ${RT}/gpu/renderer.cpp ${RT}/video/presenter.cpp)
# NFSMW_SHADOW_DEFER's default on desktop Linux (gpu/shadow_defer_default.h, header
# only): on with Turnip (the Steam Frame's driver), with RADV on a Steam Deck and on an
# Intel integrated GPU, the variable winning; renderer.cpp is read to check the game
# uses the rule there and keeps every other platform's default.
sb_test(shadow_defer_default_test ARGS ${RT}/gpu/renderer.cpp)
# Which GPUs take Windows' defaults for an Intel integrated GPU, and which of them each
# system gives (video/scale_budget.h IntelIntegratedDefaults, header only; GitHub #121):
# by device type, vendor, driver and system; on desktop Linux the five pass toggles,
# the shadow map's copy and deferred shadow resolves, not Anti-Aliasing or Anisotropic
# Filtering. renderer.cpp, presenter.cpp and presenter.h are read to check that only
# Windows and desktop Linux compile the flag and what follows from it.
sb_test(intel_defaults_test ARGS ${RT}/gpu/renderer.cpp ${RT}/video/presenter.cpp ${RT}/video/presenter.h)
sb_test(zpd_report_test)
# The resolve shader's 24-bit depth pack (gpu/depth24_glsl.h), header only;
# renderer.cpp is read to check its resolve shader uses it.
sb_test(depth24_pack_test ARGS ${RT}/gpu/renderer.cpp)
# The untile's BC decode for GPUs without BC (gpu/bc_decode_glsl.h, Mali):
# its GLSL run on this machine's Vulkan device against a CPU decoder,
# bit for bit (CPU checks only where there's no device); renderer.cpp is
# read to check the untile splices it. Needs glslang and a Vulkan loader.
# The same for the resolves' own pipelines (gpu/resolve_case.h): on this
# machine's Vulkan device each stores, word for word, what the resolve shader
# in renderer.cpp stores for its kind.
find_package(glslang CONFIG QUIET)
find_package(Vulkan QUIET)
if(TARGET glslang::glslang AND TARGET Vulkan::Vulkan)
    foreach(gpu_test bc_decode_test resolve_case_test)
        sb_test(${gpu_test} ARGS ${RT}/gpu/renderer.cpp)
        target_link_libraries(${gpu_test} PRIVATE glslang::glslang glslang::glslang-default-resource-limits Vulkan::Vulkan)
        if(TARGET glslang::SPIRV)
            target_link_libraries(${gpu_test} PRIVATE glslang::SPIRV)
        endif()
    endforeach()
    # The render targets' images in the layouts for their use
    # (gpu/target_layouts.h): which ones, their moves through passes and
    # copies, and renderer.cpp's use of the rules. (Vulkan's headers only.)
    sb_test(target_layouts_test ARGS ${RT}/gpu/renderer.cpp)
    target_link_libraries(target_layouts_test PRIVATE Vulkan::Vulkan)
endif()
# Depth-only draws run no pixel shader (gpu/depth_only.h, header only): the
# sun's shadow pass as the game draws it, and renderer.cpp's Draw using the
# rule (the cars' and tunnel roofs' shadows, v0.1.3).
sb_test(depth_only_test ARGS ${RT}/gpu/renderer.cpp)
# The internal resolution as a ratio, 1.5x included: guest <-> host pixels
# and the scaled resolve memory's layout (gpu/render_scale.h, header only);
# renderer.cpp is read to check its scaled-memory shaders use it.
sb_test(render_scale_test ARGS ${RT}/gpu/renderer.cpp)
# Split screen's two views in one untiled target (gpu/split_views.h, header
# only): each cut to its own rows at 1x, 1.5x, 2x, 3x and Vert+'s taller y
# scales, meeting exactly; renderer.cpp is read to check it applies the rules.
sb_test(split_views_test ARGS ${RT}/gpu/renderer.cpp)
# A render pass's area and the clears pending on its attachments (gpu/pass_area.h,
# header only): the rectangle rules, a clear covering the area as its load op, the
# scene's tile clears against the pass cut to its viewport (NFSMW_UNTILED_AREA) and
# the whole target's at every internal resolution; renderer.cpp is read to check
# BeginPass and ClearRect use the rules.
sb_test(pass_area_test ARGS ${RT}/gpu/renderer.cpp)
# The car's environment cube with the samples the game asks for
# (gpu/cube_aa.h, header only; NFSMW_CUBE_AA, issue #89's rear-view mirror):
# its target's size, the occlusion weight, the pixels each mode shades;
# renderer.cpp is read to check it applies the rules.
sb_test(cube_aa_test ARGS ${RT}/gpu/renderer.cpp)
# What a depth target made for a new layout starts from (gpu/edram_clears.h,
# header only): the newest depth clear of its EDRAM tiles, for the game's own
# layouts (from zero, a race's first frame on one was black under the HUD);
# renderer.cpp is read to check it records and uses them.
sb_test(edram_clears_test ARGS ${RT}/gpu/renderer.cpp)
# How long a draw waits for a pipeline still compiling (gpu/pipeline_wait.h,
# header only): boot and loading screens, a race's start with its pipelines
# cached and not (a model); renderer.cpp is read to check it uses the rule.
sb_test(pipeline_wait_test ARGS ${RT}/gpu/renderer.cpp)
# The bloom chain at the scene's scale and the combine's B-spline reads
# (gpu/bloom.h, header only; NFSMW_BLOOM, GitHub #106; unset: auto): the
# names, the surfaces and reads each mode changes, the filter's weights, the
# memory; renderer.cpp is read to check it applies the rules.
sb_test(bloom_test ARGS ${RT}/gpu/renderer.cpp)
# Android's cheaper passes for tile GPUs (gpu/tiler_passes.h, header only;
# NFSMW_PASS_SUBMIT, NFSMW_BLOOM_HALF, NFSMW_POST_AA_FRAG): the switches, the
# submits held, the half-size bloom reads against NFSMW_BLOOM=fill's in a model
# of the GPU's filter, the anti-aliasing shader as a fragment shader;
# renderer.cpp and presenter.cpp are read to check every use is Android only.
sb_test(tiler_passes_test ARGS ${RT}/gpu/renderer.cpp ${RT}/video/presenter.cpp)
# Android's further savings for tile GPUs (gpu/tiler2.h, header only;
# NFSMW_SUBMIT_HOLD, NFSMW_RING_SLOT): the idle-loop submits held, the ring's
# slot sizes; renderer.cpp and presenter.cpp are read to check every use is
# Android only.
sb_test(tiler2_test ARGS ${RT}/gpu/renderer.cpp ${RT}/video/presenter.cpp ${RT}/ui/ui.cpp)
# Which submits may cut a pass the guest is still drawing (gpu/pass_cut.h,
# header only; GitHub #57); renderer.cpp is read to check that they ask.
sb_test(pass_cut_test ARGS ${RT}/gpu/renderer.cpp)
# What a shader's descriptor of the upload ring binds: the whole ring, or its
# data's slot where a GPU can't bind that much (gpu/ring_slots.h, header only);
# renderer.cpp is read to check that every shader's view goes through it.
sb_test(ring_slots_test ARGS ${RT}/gpu/renderer.cpp)
# A draw's texture slots by the set bits of their masks (gpu/slot_bits.h,
# header only); renderer.cpp is read to check that both of a draw's walks go
# through it.
sb_test(slot_bits_test ARGS ${RT}/gpu/renderer.cpp)
# A draw's 16-bit indices searched for 0xFFFF many at a time (header only),
# as one at a time finds it; the renderer's text says it does.
sb_test(index_scan_test ARGS ${RT}/gpu/renderer.cpp)
# Runs of plain GPU registers out of a command buffer (gpu/register_runs.h):
# word for word; no register that the command processor treats specially, or
# that the game's code reads back, is one.
sb_test(register_runs_test ARGS ${RT}/gpu/command_processor.cpp ${RT}/video/display_gamma.h ${ROOT}/ppc)
# (Both of them with the instructions the x86 runtime is built for.)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    target_compile_options(register_runs_test PRIVATE -mavx2)
    target_compile_options(index_scan_test PRIVATE -mavx2)
endif()
# The copies kept of vertices and index lists that don't change
# (gpu/still_store.h), against a memory and a write watch of its own; how
# renderer.cpp uses them.
sb_test(still_store_test ARGS ${RT}/gpu/renderer.cpp)
sb_test(draw_scratch_test ARGS ${RT}/gpu/renderer.cpp)
# Android's cheaper command processor work a draw (gpu/cp_tune.h, header
# only) and its NFSMW_CP_STATS diagnostic (gpu/cp_stats.h): the NEON index
# search and conversion against the one-at-a-time rule, the texture slots'
# order, schedstat lines; renderer.cpp and command_processor.cpp are read to
# check every use is Android only.
# (POSIX clocks: not on Windows.)
if(NOT WIN32)
    sb_test(cp_tune_test ARGS ${RT}/gpu/renderer.cpp ${RT}/gpu/command_processor.cpp)
endif()
# GPU markers (gpu/gpu_markers.h, header only; NFSMW_GPU_MARKERS, GitHub #57,
# #99, #101): step numbers, the GPU's words, the checkpoints and the report
# naming where the GPU stopped; renderer.cpp is read to check it marks every
# step it records and reports a lost device instead of waiting on it.
sb_test(gpu_markers_test ARGS ${RT}/gpu/renderer.cpp)
# Which controller is which player in split screen (hid/player_slots.h,
# header only) and the game's split-screen test (game/split_screen.h);
# input.cpp is read to check users 1-3 follow it.
sb_test(player_slots_test ARGS ${RT}/hid/input.cpp)
# Player 1 follows the controller last pressed (hid/last_pad.h, header only;
# GitHub #66); input.cpp is read to check it follows the rule.
sb_test(last_pad_test ARGS ${RT}/hid/input.cpp)
# Controllers on Android that SDL has no layout for, or one without triggers
# (hid/android_pads.h, header only; GitHub #154); input.cpp is read to check
# it looks at each device as it comes.
sb_test(android_pads_test ARGS ${RT}/hid/input.cpp)
# Controllers left to macOS on a Mac, with a layout of our own (hid/mac_pads.h,
# header only; GitHub #123); input.cpp is read to check SDL gets both in time.
sb_test(mac_pads_test ARGS ${RT}/hid/input.cpp)
# The police vid-cam's side bars, the intro's black frames, the results
# screen's backdrop and what fills the screen round them (gpu/edge_bars.h,
# header only), and the menu graffiti's raise at every screen shape (GitHub
# #87; v0.2.6: 16:9 and Hor+ too); renderer.cpp is read to check it applies
# the raise on both paths.
sb_test(edge_bars_test ARGS ${RT}/gpu/renderer.cpp)
# GitHub #19's menu borders (gpu/edge_bars.h, header only): the Showcase's
# vignette stretched to the screen's edges, the Blacklist bio's black panel
# filled all round, at every screen shape; renderer.cpp is read to check it
# asks for and applies the plans on both paths.
sb_test(menu_borders_test ARGS ${RT}/gpu/renderer.cpp)
# The fade to black before a load short of the screen's edges (the career
# prologue's last race, v0.1.7 on a MacBook): stretched to them at every
# screen shape (gpu/edge_bars.h's PlanLayer); renderer.cpp is read to check
# it asks for and applies it on both paths.
sb_test(fade_layers_test ARGS ${RT}/gpu/renderer.cpp)
# NFSMW_LOG_COVERS (gpu/covers.h, header only): front-end quads and presented
# pictures that leave a dark box, or a full-screen layer, short of the
# picture's edges.
sb_test(covers_test)
# Saves brought in from outside (GitHub #83, #105; kernel/save_import.h,
# header only): the game's save file checked as the game checks it, an Xbox
# 360 package's file taken out, and the save folder: nothing that is there
# is ever overwritten or deleted (a scratch folder in the build tree).
sb_test(save_import_test ARGS ${CMAKE_CURRENT_BINARY_DIR}/save_import_scratch)
# A saved pipeline cache from another GPU, driver or OS version, and the log
# line that says so (gpu/pipeline_cache_header.h, header only).
sb_test(pipeline_cache_header_test)
# A store with a hole in it, one that two starts in a row did not survive, and
# a stored shader cut short (gpu/shader_store.h, header only).
sb_test(shader_store_test)
sb_test(picture_fit_test SOURCES ${RT}/video/picture_fit.cpp)
# GitHub #34's native rows and columns (video::NativeShape, AutoNativeScale):
# a Steam Deck's 1280x800 at 1x renders 1280x800, 16:9 pictures keep their
# scale exactly, Auto takes the native shape within its budget.
sb_test(native_rows_test SOURCES ${RT}/video/picture_fit.cpp)
# Settings > Video > Internal Resolution's labels name the size each entry
# renders on this screen (video::ResolutionLabel): 16:9, a Steam Deck filled
# and at 16:9, 21:9; the settings file's tokens unchanged, the menu using them.
sb_test(resolution_label_test SOURCES ${RT}/video/picture_fit.cpp
    ARGS ${RT}/user/settings.cpp ${RT}/ui/settings_menu.cpp ${RT}/gpu/renderer.cpp)
# Which Vulkan device the presenter draws with, and its log line
# (video/gpu_choice.h, header only).
sb_test(gpu_choice_test)
# The sun's glow fitted to the view scales (game/glare.h, header only), on
# video::FitPicture's pictures.
sb_test(glare_fit_test SOURCES ${RT}/video/picture_fit.cpp)
# The post-processing's split at the 16:9 band's edge (video/band_filter.h,
# video::BandOf) against the edge-bar fills and a model of the filters
# (FSR 1's EASU taps and RCAS neighbours too).
sb_test(band_filter_test SOURCES ${RT}/video/picture_fit.cpp)
# Settings > Graphics > Upscaling's FSR 1: which pass draws a frame
# (video/upscale.h, header only, on video::FitPicture's pictures), Sharpening
# as RCAS's strength, the constants against AMD's formulas, and the shaders'
# GLSL (video/fsr1.cpp, with runtime/generated/fsr1_headers.inc): AMD's
# headers compiled in unchanged, the band rules in their code, the
# presenter's use of them. It writes the GLSL to fsr1_glsl for the check
# after it.
sb_test(fsr1_test SOURCES ${RT}/video/fsr1.cpp ${RT}/video/picture_fit.cpp
    ARGS ${RT}/thirdparty/fsr1 ${RT}/video ${CMAKE_CURRENT_BINARY_DIR}/fsr1_glsl)
target_include_directories(fsr1_test PRIVATE ${CMAKE_BINARY_DIR}/runtime/generated)
# Those shaders compiled to SPIR-V for Vulkan, as the game's glslang does
# (only where glslangValidator is installed).
find_program(SB_GLSLANG_VALIDATOR glslangValidator)
if(SB_GLSLANG_VALIDATOR)
    foreach(shader easu.comp rcas.frag rcas_tone.frag)
        add_test(NAME fsr1_glsl_check_${shader} COMMAND ${SB_GLSLANG_VALIDATOR} -V --target-env vulkan1.1
            ${CMAKE_CURRENT_BINARY_DIR}/fsr1_glsl/${shader} -o ${CMAKE_CURRENT_BINARY_DIR}/fsr1_glsl/${shader}.spv)
        set_tests_properties(fsr1_glsl_check_${shader} PROPERTIES DEPENDS fsr1_test)
    endforeach()
endif()
# Settings > Graphics > Sharper UI (gpu/sharp_ui.h: the draws it takes, its
# rule, a CPU model of its filter, the translator's and renderer's use of
# it) and Movie Upscaling (video/upscale.h, the presenter's use, the scale
# shaders' Lanczos). It writes sharpTex2D as two fragment shaders to
# sharp_ui_glsl for the check after it.
sb_test(sharp_ui_test SOURCES ${RT}/video/fsr1.cpp ARGS ${RT} ${CMAKE_CURRENT_BINARY_DIR}/sharp_ui_glsl)
target_include_directories(sharp_ui_test PRIVATE ${CMAKE_BINARY_DIR}/runtime/generated)
# Sun shadow PCF (gpu/shader_translator.h, Shadow Edges: Smooth, GitHub #90): the
# block maths' CPU model; with the game's dumped shaders in game/shaders (not
# in git: skipped without them), exactly the 13 sun-shadow receivers rewritten,
# every other shader's GLSL unchanged, mutations of a receiver left alone. It
# writes the rewritten receivers' GLSL (plain, without the early out, and
# NFSMW_SHADOW_AB's gated form) to shadow_pcf_glsl for the checks after it.
sb_test(shadow_pcf_test SOURCES ${RT}/gpu/shader_translator.cpp ${RT}/gpu/xenos/ucode.cpp
    ARGS ${ROOT}/game/shaders ${CMAKE_CURRENT_BINARY_DIR}/shadow_pcf_glsl)
set_tests_properties(shadow_pcf_test PROPERTIES SKIP_RETURN_CODE 77)
if(SB_GLSLANG_VALIDATOR AND EXISTS ${ROOT}/game/shaders/ps_793a572b6da508d4.bin)
    foreach(hash 42220e24e11f5220 44c366e23ae5d695 48553c3b04eb9b2f 672e3ab309ec00b0 6c105e8dfb4c5220 781d5cda69b100b2
            793a572b6da508d4 90a9b04dbce54afb 9a81af49c72455cc a0910baf65176645 d3f6eaa9311f5220 e53b1f5c8a7bdaa0 eb525efa9f5f9bd9)
        foreach(form "" _full _ab)
            add_test(NAME shadow_pcf_glsl_check_${hash}${form} COMMAND ${SB_GLSLANG_VALIDATOR} -V --target-env vulkan1.1
                ${CMAKE_CURRENT_BINARY_DIR}/shadow_pcf_glsl/ps_${hash}${form}.frag -o ${CMAKE_CURRENT_BINARY_DIR}/shadow_pcf_glsl/ps_${hash}${form}.spv)
            set_tests_properties(shadow_pcf_glsl_check_${hash}${form} PROPERTIES DEPENDS shadow_pcf_test)
        endforeach()
    endforeach()
endif()
# How vertex shaders read their vertices (gpu/shader_translator.h VertexWordsAhead, PLAIN_VERTICES): the same words in both forms, on the
# game's own shaders where they are; rectangle lists alone take the form with their corner's code (gpu/renderer.cpp).
sb_test(vertex_form_test SOURCES ${RT}/gpu/shader_translator.cpp ${RT}/gpu/xenos/ucode.cpp ARGS ${ROOT}/game/shaders ${RT}/gpu/renderer.cpp)
# Anisotropic Filtering's Auto: 16x on a Mac at 1x at every screen shape (gpu/anisotropy_auto.h), as GetSampler applies it.
sb_test(anisotropy_auto_test SOURCES ${RT}/video/picture_fit.cpp ARGS ${RT}/gpu/renderer.cpp)
# Shadow Resolution's Auto: while the scene renders at 2x or more, the wider map (9/4 x 1) on Apple GPUs and 2x elsewhere (gpu/shadow_auto.h), as the renderer applies it (GitHub #90).
sb_test(shadow_auto_test SOURCES ${RT}/video/picture_fit.cpp ${RT}/video/scale_budget.cpp ARGS ${RT}/gpu/renderer.cpp ${RT}/user/settings.cpp)
# The sun shadow map's diagnostics (gpu/shadow_ab.h, header only): a scale per
# axis (NFSMW_SHADOW_SCALE) and NFSMW_SHADOW_AB's plan.
sb_test(shadow_ab_test ARGS ${RT}/gpu/renderer.cpp ${RT}/game/ultrawide.cpp)
sb_test(ui_mask_use_test ARGS ${RT}/gpu/renderer.cpp ${RT}/video/presenter.cpp)
if(SB_GLSLANG_VALIDATOR)
    foreach(shader sharp_premultiplied.frag sharp_straight.frag ui_easu.frag)
        add_test(NAME sharp_ui_glsl_check_${shader} COMMAND ${SB_GLSLANG_VALIDATOR} -V --target-env vulkan1.1
            ${CMAKE_CURRENT_BINARY_DIR}/sharp_ui_glsl/${shader} -o ${CMAKE_CURRENT_BINARY_DIR}/sharp_ui_glsl/${shader}.spv)
        set_tests_properties(sharp_ui_glsl_check_${shader} PROPERTIES DEPENDS sharp_ui_test)
    endforeach()
endif()
# Upscaling's values in settings.toml (user/settings.cpp as the game links
# it): "fsr1" read, saved and read back, the environment's override, an
# unknown value; in a scratch folder.
sb_test(settings_scaling_test SOURCES ${SB_SETTINGS_SOURCES} ARGS ${CMAKE_CURRENT_BINARY_DIR}/settings_scaling_scratch)
target_link_libraries(settings_scaling_test PRIVATE ${SB_SETTINGS_LIBS})
# Internal Resolution Auto's budget on iPhones and iPads, chip by chip
# (video/scale_budget.cpp), and the scale it makes on the phones' screens;
# by GPU kind, vendor and system (video/scale_budget.h DeviceScaleBudget: an
# Intel integrated GPU on desktop Linux 1, GitHub #121), with renderer.cpp
# and presenter.cpp read to check only desktop Linux calls it.
sb_test(scale_budget_test SOURCES ${RT}/video/scale_budget.cpp ${RT}/video/picture_fit.cpp ARGS ${RT}/gpu/renderer.cpp ${RT}/video/presenter.cpp)
# Settings > Display > Brightness's curve and the 360's display gamma ramp
# (video/display_tone.h, video/display_gamma.h: the DC_LUT_* registers as
# Direct3D writes them), header only; presenter.cpp is read to check the
# tone shader's wrapping of the scale shaders, settings.cpp for the two
# options' defaults (Xbox 360 Display Gamma on since v0.1.4).
sb_test(display_tone_test ARGS ${RT}/video/presenter.cpp ${RT}/user/settings.cpp)
# HDR Output's highlight curve and transfer functions
# (video/hdr_output.h, header only).
sb_test(hdr_output_test)
# HDR's composite and frame-average GLSL (video/presenter.cpp): the maths
# that must match hdr_output.h, written out for the glslang check below.
sb_test(hdr_shader_test ARGS ${RT}/video/presenter.cpp ${CMAKE_CURRENT_BINARY_DIR}/hdr_shaders)
if(SB_GLSLANG_VALIDATOR)
    foreach(shader hdr_composite.frag hdr_average.comp)
        add_test(NAME hdr_shader_check_${shader} COMMAND ${SB_GLSLANG_VALIDATOR} -V --target-env vulkan1.1
            ${CMAKE_CURRENT_BINARY_DIR}/hdr_shaders/${shader} -o ${CMAKE_CURRENT_BINARY_DIR}/hdr_shaders/${shader}.spv)
        set_tests_properties(hdr_shader_check_${shader} PROPERTIES DEPENDS hdr_shader_test)
    endforeach()
endif()
# The display's refresh measured from present completions, at 60 Hz and at
# whole multiples of it (video/refresh_fit.cpp, video/refresh_multiple.h).
sb_test(refresh_fit_test SOURCES ${RT}/video/refresh_fit.cpp)
# The [perf] "repeated" count in the panel's own refreshes (video/repeats.h,
# header only; the Windows presenter's).
sb_test(repeats_test)
# The one-time notice on a screen whose rate 60 fps can't divide evenly (90,
# 144, 165 Hz): when it shows (variable refresh, Game Mode, a Mac's ProMotion,
# dismissed, the moment), its words, the grid check under it, and the
# dismissal in settings.toml, in a scratch folder (video/refresh_notice.h,
# user/settings.cpp).
sb_test(refresh_notice_test SOURCES ${RT}/video/refresh_fit.cpp ${SB_SETTINGS_SOURCES}
    ARGS ${CMAKE_CURRENT_BINARY_DIR}/refresh_notice_scratch)
target_link_libraries(refresh_notice_test PRIVATE ${SB_SETTINGS_LIBS})
# Settings > Input > Vibration Strength (hid/rumble_strength.h): the motors' share.
sb_test(rumble_strength_test)
# The one-time note that an Xbox controller by USB on a Mac takes no rumble
# (hid/rumble_note.h): a wired Xbox pad on a Mac gets it once, a DualSense
# wired, an Xbox pad over Bluetooth and other platforms never; the dismissal
# in settings.toml, in a scratch folder (user/settings.cpp).
sb_test(rumble_note_test SOURCES ${SB_SETTINGS_SOURCES}
    ARGS ${CMAKE_CURRENT_BINARY_DIR}/rumble_note_scratch)
target_link_libraries(rumble_note_test PRIVATE ${SB_SETTINGS_LIBS})
# The one-time hint for opening the settings (ui/menu_hint.h): when it shows
# (a calm moment, not recorded, not a scripted run), its words on each
# platform, and the record in settings.toml ([app] menu_hint, which opening
# the settings sets too), in a scratch folder (user/settings.cpp); Android's
# Back opens them (ui/ui.cpp, the app's manifest); what the hint says works
# while it is still up (ui/ui.cpp, ui/notice.cpp).
sb_test(menu_hint_test SOURCES ${SB_SETTINGS_SOURCES}
    ARGS ${CMAKE_CURRENT_BINARY_DIR}/menu_hint_scratch ${RT}/ui/ui.cpp ${RT}/../scripts/android/app/AndroidManifest.xml ${RT}/ui/notice.cpp)
target_link_libraries(menu_hint_test PRIVATE ${SB_SETTINGS_LIBS})
# How late the guest vblank's thread wakes on this machine, alone and with
# every core busy (video/vblank_timer.cpp; checked on macOS, where its
# scheduling changed in v0.1.4).
sb_test(vblank_timer_test SOURCES ${RT}/video/vblank_timer.cpp)
# When the Mac shows a new frame at a set time after its vblank, and the
# watchdog that turns it off (video/present_schedule.h, header only).
sb_test(present_schedule_test)
# The audio render callback's cadence against the output device
# (apu/audio_cadence.h, header only): a device that stops taking audio
# doesn't stop the game's sound (GitHub issue #20: the sound stopped for good,
# then the game hung after the race), and a working one is followed as before.
sb_test(audio_cadence_test)
# Settings > Audio > 7.1 Speakers (apu/speaker_layout.h, header only; GitHub
# issue #91: a 7.1 receiver left its side pair silent): off, the frame is bit
# for bit the 5.1 it was; on, with an 8-channel device, the game's surrounds
# on both the back and the side pair at -3 dB each; a 1- or 2-channel device
# gets the stereo layout either way, from the same 5.1 frame.
sb_test(speaker_layout_test)
# The game's 5.1 mixed down to stereo for a 1- or 2-channel device
# (apu/stereo_downmix.h, header only, the same file as Carbon's; Carbon's
# GitHub issue #15: SDL's own normalized mixdown played the game about 10 dB
# quiet on a PC): which devices, the matrix, and the peak limiter after it
# (unity below its knee, never clipping, back to unity after a loud moment).
sb_test(stereo_downmix_test)
# EA SND's mixer never drops sounds for time on a host (apu/ea_cpu_budget.h,
# header only; GitHub issue #35: one sound, usually the engine, much quieter
# until the next gear change): EA's budget rule as a model, the policy, and
# the generated code (ppc/) read to check the functions and offsets it names.
sb_test(ea_cpu_budget_test ARGS ${ROOT}/ppc)
# A render callback waits for the game's mixer when it would find nothing to
# play and the output's queue can spare the time (apu/ea_mixer.h, header only;
# Android: crackling in the first minutes of racing): the rule, the mixer, the
# callbacks and the output device as a model, with late blocks and a mixer that
# stops, and the generated code (ppc/) read to check what it relies on.
sb_test(ea_mixer_test ARGS ${ROOT}/ppc)
# Direct3D's stamps on vertex and index buffers, stored past the write watch
# (game/buffer_stamps.h, header only): the rules, and the game's two functions
# in the generated code (ppc/), instruction by instruction.
sb_test(buffer_stamps_test ARGS ${ROOT}/ppc)
# The present waiter uses a swapchain only while it is the current one, and
# none is destroyed under such a use (video/swapchain_use.h, header only):
# fake swapchains destroyed and made again under a waiting thread; presenter.cpp
# is read to check every waiter call that takes a swapchain is inside a use.
sb_test(swapchain_use_test ARGS ${RT}/video/presenter.cpp)
sb_test(frame_rate_policy_test SOURCES ${RT}/video/frame_rate_policy.cpp)
# Android: the game's frame rate told to the display (video/frame_rate_vote.h,
# header only; NFSMW_FRAME_RATE_VOTE): what is asked (at 60 fps the display's
# highest whole multiple of 60 up to 120 from its modes, else 60; 30 at 30;
# DEFAULT, only if seamless) and when (a change of rate or modes, a new window;
# off, fixed, alt, a number).
sb_test(frame_rate_vote_test)
# When the presenter builds its swapchain again and at what size (an iPhone's
# view turned portrait by SDL, sizes seen while inactive, SUBOPTIMAL), and the
# UI's display size: scenarios, then planted wrong rules that must fail one.
sb_test(swapchain_policy_test SOURCES ${RT}/video/swapchain_policy.cpp)
# The front end's matrix after the window changes shape: the game's
# pointer-keyed matrix cache and the hook's resend (game/front_end_matrix.h,
# header only; the "EVENT HANDLER" label above the boot PSA).
sb_test(front_end_matrix_test)
# Quick Race's Cops row: where a race type's cops byte is beside the game's
# own rows' bytes, and when the row is offered (game/quick_race_cops.h, header
# part only).
sb_test(quick_race_cops_test)
# Career's catch-up (game/catch_up.h, header only): NFSMW_CATCHUP's parse and
# clamp, and the weight scaling that keeps the game's own at 1.
sb_test(catch_up_test)
# Settings > Display > Fullscreen against the window's own state
# (video/fullscreen_policy.h, header only): the green button and other system
# changes never change the saved setting, the menu does; presenter.cpp is read
# to check its window events don't write the setting.
sb_test(fullscreen_policy_test ARGS ${RT}/video/presenter.cpp)
# Game time in whole vblanks (game/whole_vblanks.h), header only.
sb_test(whole_vblanks_test)
# The nitrous light trails' ring at the 360's 30 fps length (game/light_trails.h,
# header only; GitHub issue #10).
sb_test(light_trails_test)
# The World Map cursor's step at the 360's 30 fps speed (game/map_cursor.h,
# header only; GitHub issue #14).
sb_test(map_cursor_test)
# The World Map's police cars flash at the 360's 30 fps pace
# (game/map_police.h, header only).
sb_test(map_police_test)
# The picture's exposure follows the light at the 360's 30 fps pace
# (game/eye_adaptation.h, header only).
sb_test(eye_adaptation_test)
# The mini-map's road tiles meet at their joins (game/mini_map.h; GitHub issue
# #145): a map of four tiles as the game draws it, with the fix and without,
# and the hook's order in game/mini_map.cpp.
sb_test(mini_map_test ARGS ${RT}/game/mini_map.cpp)
# A spoken event the game has no record of (game/speech_record.h; GitHub issue
# #46: a read through an empty pointer): the generated code (ppc/) read to
# check the one unchecked question and what it reads, and the hook.
sb_test(speech_record_test ARGS ${ROOT}/ppc ${RT}/game/speech_record.cpp)
# SPIKE (the 120 fps study): the in-between picture's pose blending (game/hfr_blend.h, header only).
sb_test(hfr_blend_test)
sb_test(hfr_schedule_test)
sb_test(hfr_grid_test)
# How long Smooth Motion stays at 60 after a picture on the wrong refresh, off
# Apple's systems (game/hfr_late_hold.h, header only).
sb_test(hfr_late_hold_test)
sb_test(guest_time_test SOURCES ${RT}/cpu/guest_time.cpp)
if(WIN32)
    target_link_libraries(guest_time_test PRIVATE winmm)  # timeBeginPeriod
endif()
# When the mouse cursor shows over the game (ui/cursor_idle.h, header only),
# and how ui.cpp drives it.
sb_test(cursor_idle_test ARGS ${RT}/ui/ui.cpp)
sb_test(report_zip_test SOURCES ${RT}/report/zip.cpp ARGS ${CMAKE_CURRENT_BINARY_DIR}/report_zip_out)
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    # What the downloads' read-mes say about going online fits the setting's default.
    add_test(NAME readme_update_check COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/readme_update_check.py ${ROOT})
    # The unzipper's deflate reader (download/inflate.h) against Python's
    # zlib: streams of every kind, damaged ones too, the same verdict on each.
    add_executable(inflate_test ${CMAKE_CURRENT_SOURCE_DIR}/inflate_test.cpp ${RT}/download/inflate.cpp ${RT}/download/unpack.cpp
        ${RT}/update/json.cpp ${RT}/install/sha256.cpp)
    target_include_directories(inflate_test PRIVATE ${RT})
    add_test(NAME inflate_test COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/inflate_test.py
        $<TARGET_FILE:inflate_test> ${CMAKE_CURRENT_BINARY_DIR}/inflate_cases.bin)
    # What report_zip_test wrote, read back with independent code.
    add_test(NAME report_zip_check COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/report_zip_check.py
        ${CMAKE_CURRENT_BINARY_DIR}/report_zip_out)
    set_tests_properties(report_zip_check PROPERTIES DEPENDS report_zip_test)
endif()
# Crash and hang reports: which symbols are recompiled functions, and the
# home folder scrubbed from a bug report (both header only).
sb_test(symbol_names_test)
sb_test(scrub_test)
if(WIN32)
    # Windows' stacks and names (platform/stack.h: DbgHelp, StackWalk64,
    # another thread's stack), against this test's own PDB: its main file
    # with debug information, and a file of functions shaped as the
    # recompiled ones without any, as ppc/ is built.
    sb_test(win_stack_test SOURCES ${RT}/platform/win32/stack.cpp ${CMAKE_CURRENT_SOURCE_DIR}/win_stack_test_guest.cpp)
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/win_stack_test.cpp ${RT}/platform/win32/stack.cpp PROPERTIES
        COMPILE_OPTIONS /Z7)
    target_link_options(win_stack_test PRIVATE /DEBUG /OPT:REF /OPT:NOICF)
    target_link_libraries(win_stack_test PRIVATE dbghelp)
endif()
# Where the per-user folders go, and the platform layer's file calls.
sb_test(paths_test)
if(WIN32)
    sb_test(file_io_test SOURCES ${RT}/platform/win32/file_io.cpp ARGS ${CMAKE_CURRENT_BINARY_DIR}/file_io_out)
    target_sources(paths_test PRIVATE ${RT}/platform/win32/folders.cpp)
    target_link_libraries(paths_test PRIVATE shell32 ole32)
else()
    sb_test(file_io_test SOURCES ${RT}/platform/posix/file_io.cpp ARGS ${CMAKE_CURRENT_BINARY_DIR}/file_io_out)
endif()
# Settings: a device's own defaults, before and after Load.
if(WIN32)
    sb_test(settings_test SOURCES ${RT}/user/settings.cpp ${RT}/platform/win32/file_io.cpp ${RT}/platform/win32/folders.cpp
        ARGS ${CMAKE_CURRENT_BINARY_DIR}/settings_out)
    target_link_libraries(settings_test PRIVATE shell32 ole32)
else()
    sb_test(settings_test SOURCES ${RT}/user/settings.cpp ${RT}/platform/posix/file_io.cpp
        ARGS ${CMAKE_CURRENT_BINARY_DIR}/settings_out)
endif()
target_include_directories(settings_test SYSTEM PRIVATE ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
# The settings menu's row order (settings::MenuOrder): Internal Resolution
# first on the Graphics page, every other row as before; a save's keys and
# their order unchanged, and a file saved before loads the same.
sb_test(settings_order_test SOURCES ${SB_SETTINGS_SOURCES} ARGS ${CMAKE_CURRENT_BINARY_DIR}/settings_order_scratch)
target_link_libraries(settings_order_test PRIVATE ${SB_SETTINGS_LIBS})
target_include_directories(settings_order_test SYSTEM PRIVATE ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
# "Choose a folder..." in the installer (install/placement.h): where the game
# goes in a picked folder and what is refused, on planted facts and in a
# scratch folder with a sandbox HOME (the installer's file calls through the
# platform layer, platform/file_io.h). POSIX only (mkdtemp, chmod, ACLs and
# links in its disk checks); on Windows install_folder_win_test checks the
# Windows side on a real disk (a drive's root, OneDrive, writability).
if(WIN32)
    sb_test(install_folder_win_test SOURCES ${RT}/install/placement.cpp ${RT}/install/installer.cpp ${RT}/install/locate.cpp
        ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp
        ${RT}/user/portable.cpp ${RT}/platform/win32/file_io.cpp ${RT}/platform/win32/folders.cpp
        ARGS ${CMAKE_BINARY_DIR}/install_folder_scratch)  # not beside the test: that's its "own folder", refused
    target_link_libraries(install_folder_win_test PRIVATE shell32 ole32)
endif()
# The shortcut to SpeedBreaker.exe in the game folder (install/game_shortcut.h,
# GitHub #141): the decision and the finished screen's line (pure, every
# system); a reinstall through the installer with a shortcut in the old
# install (carried over, one; the installer's checks pass with it), in a
# scratch folder; on Windows real .lnk files, read back (platform/shortcut.h).
set(SB_SHORTCUT_TEST_SOURCES ${RT}/install/game_shortcut.cpp ${RT}/install/placement.cpp ${RT}/install/installer.cpp
    ${RT}/install/locate.cpp ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp
    ${RT}/install/sha256.cpp ${RT}/user/portable.cpp)
if(WIN32)
    sb_test(game_shortcut_test SOURCES ${SB_SHORTCUT_TEST_SOURCES} ${RT}/platform/win32/file_io.cpp
        ${RT}/platform/win32/folders.cpp ${RT}/platform/win32/shortcut.cpp
        ARGS ${CMAKE_BINARY_DIR}/game_shortcut_scratch)
    target_link_libraries(game_shortcut_test PRIVATE shell32 ole32 uuid)
else()
    sb_test(game_shortcut_test SOURCES ${SB_SHORTCUT_TEST_SOURCES} ${RT}/platform/posix/file_io.cpp
        ARGS ${CMAKE_BINARY_DIR}/game_shortcut_scratch)
    if(APPLE AND NOT IOS)
        target_link_libraries(game_shortcut_test PRIVATE "-framework CoreFoundation")  # placement.cpp's iCloud check
    endif()
endif()
if(NOT WIN32)
    sb_test(install_folder_test SOURCES ${RT}/install/placement.cpp ${RT}/install/installer.cpp ${RT}/install/locate.cpp
        ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp
        ${RT}/user/portable.cpp ${RT}/platform/posix/file_io.cpp
        ARGS ${CMAKE_BINARY_DIR}/install_folder_scratch)  # not beside the test: that's its "own folder", refused
    # Portable mode (user/portable.h) and --portable on|off
    # (install/portable_switch.h): the layout, the records that move with
    # the folder, the placement rules inside it, the startup write check, and
    # the copies (a stand-in copies the game), in a scratch folder.
    sb_test(portable_test SOURCES ${RT}/user/portable.cpp ${RT}/install/portable_switch.cpp ${RT}/install/placement.cpp
        ${RT}/install/installer.cpp ${RT}/install/locate.cpp ${RT}/install/manifest.cpp ${RT}/install/result.cpp
        ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp ${RT}/platform/posix/file_io.cpp
        ARGS ${CMAKE_BINARY_DIR}/portable_scratch)
    # A game copy set up by hand (NFSMW_GAME_DIR, ./game/files): used only
    # when every file of its disc is there with its size, otherwise passed
    # over with what it lacks (install/locate.h's CheckCopy), in a scratch
    # folder with a sandbox HOME.
    sb_test(game_copy_test SOURCES ${RT}/install/placement.cpp ${RT}/install/installer.cpp ${RT}/install/locate.cpp
        ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp
        ${RT}/user/portable.cpp ${RT}/platform/posix/file_io.cpp
        ARGS ${CMAKE_BINARY_DIR}/game_copy_scratch)
    # The installer's regions (install/manifest.h): the USA and the PAL
    # (Spanish) disc told apart, and either's install found, in a scratch
    # folder with a sandbox HOME.
    sb_test(region_manifest_test SOURCES ${RT}/install/placement.cpp ${RT}/install/installer.cpp ${RT}/install/locate.cpp
        ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp
        ${RT}/user/portable.cpp ${RT}/platform/posix/file_io.cpp
        ARGS ${CMAKE_BINARY_DIR}/region_manifest_scratch)
    # The same with the German code linked (SB_PAL_DE): three regions, and the
    # German disc's installs.
    add_executable(region_manifest_test_pal_de ${CMAKE_CURRENT_SOURCE_DIR}/region_manifest_test.cpp
        ${RT}/install/placement.cpp ${RT}/install/installer.cpp ${RT}/install/locate.cpp
        ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp
        ${RT}/user/portable.cpp ${RT}/platform/posix/file_io.cpp)
    target_include_directories(region_manifest_test_pal_de PRIVATE ${RT})
    target_link_libraries(region_manifest_test_pal_de PRIVATE Threads::Threads)
    target_compile_options(region_manifest_test_pal_de PRIVATE -O2 -UNDEBUG)
    target_compile_definitions(region_manifest_test_pal_de PRIVATE SB_PAL_DE=1)
    add_test(NAME region_manifest_test_pal_de COMMAND region_manifest_test_pal_de ${CMAKE_BINARY_DIR}/region_manifest_pal_de_scratch)
    # The same with the UK code linked (SB_PAL_UK): its default.xex has the
    # Spanish one's size, so the two are told apart by hash.
    add_executable(region_manifest_test_pal_uk ${CMAKE_CURRENT_SOURCE_DIR}/region_manifest_test.cpp
        ${RT}/install/placement.cpp ${RT}/install/installer.cpp ${RT}/install/locate.cpp
        ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp
        ${RT}/user/portable.cpp ${RT}/platform/posix/file_io.cpp)
    target_include_directories(region_manifest_test_pal_uk PRIVATE ${RT})
    target_link_libraries(region_manifest_test_pal_uk PRIVATE Threads::Threads)
    target_compile_options(region_manifest_test_pal_uk PRIVATE -O2 -UNDEBUG)
    target_compile_definitions(region_manifest_test_pal_uk PRIVATE SB_PAL_UK=1)
    add_test(NAME region_manifest_test_pal_uk COMMAND region_manifest_test_pal_uk ${CMAKE_BINARY_DIR}/region_manifest_pal_uk_scratch)
    # A disc image read through a descriptor already open (install::OpenDiscImage:
    # Android's file picker hands one over), built with SB_DISC_FD_TEST as the
    # game builds it only on Android: the same listing and bytes as by path,
    # past 4 GB, the descriptor closed with the source and on failures, a
    # pipe refused, and installs (whole, the image deleted while open, the
    # image cut short), on sparse stand-ins in a scratch folder.
    sb_test(disc_fd_test SOURCES ${RT}/install/placement.cpp ${RT}/install/installer.cpp ${RT}/install/locate.cpp
        ${RT}/install/manifest.cpp ${RT}/install/result.cpp ${RT}/install/disc_source.cpp ${RT}/install/sha256.cpp
        ${RT}/user/portable.cpp ${RT}/platform/posix/file_io.cpp
        ARGS ${CMAKE_BINARY_DIR}/disc_fd_scratch)
    target_compile_definitions(disc_fd_test PRIVATE SB_DISC_FD_TEST=1)
    if(APPLE AND NOT IOS)
        target_link_libraries(disc_fd_test PRIVATE "-framework CoreFoundation")
        target_link_libraries(install_folder_test PRIVATE "-framework CoreFoundation")  # placement.cpp's iCloud check
        target_link_libraries(game_copy_test PRIVATE "-framework CoreFoundation")
        target_link_libraries(portable_test PRIVATE "-framework CoreFoundation")
        target_link_libraries(region_manifest_test PRIVATE "-framework CoreFoundation")
        target_link_libraries(region_manifest_test_pal_de PRIVATE "-framework CoreFoundation")
        target_link_libraries(region_manifest_test_pal_uk PRIVATE "-framework CoreFoundation")
    endif()
endif()
# The PAL (Spanish) release's hook addresses (runtime/region/region.h):
# every guest address the runtime names has a PAL one, every hook is an
# SB_HOOK, code and .rdata constants go through region::Addr, none is in a
# function the PAL build changed. -DSB_REGION_SURVEY=<folder with mw_usa/ and
# mw_pal/ (image.bin, xexsurvey.txt; mw_pal/funcmap.tsv)>, decrypted from the
# player's own discs, also checks the bytes at both addresses match and that
# the table and config/pal-es/ are what survey/region_map.py writes.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    set(SB_REGION_SURVEY "" CACHE PATH "Decrypted USA and PAL images for region_addresses_check (optional)")
    if(SB_REGION_SURVEY)
        add_test(NAME region_addresses_check COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_addresses_check.py
            ${ROOT} ${SB_REGION_SURVEY}/mw_usa ${SB_REGION_SURVEY}/mw_pal ${SB_REGION_SURVEY}/mw_pal/funcmap.tsv)
    else()
        add_test(NAME region_addresses_check COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_addresses_check.py ${ROOT})
    endif()
    # Region hook parity (no game data): every region in the tree
    # (config/<region>/, runtime/region/<region>_*) has the USA's midasm hooks,
    # leaf functions, jump tables and named addresses, and is wired in
    # everywhere a region is; its ALLOWED list holds the intentional
    # differences. A fix made for the USA disc can't miss a region quietly.
    add_test(NAME region_parity_check COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_parity_check.py ${ROOT})
    set_tests_properties(region_parity_check PROPERTIES SKIP_RETURN_CODE 77)  # Python < 3.11 (no tomllib)
    # The same for the German disc's tables (-DSB_REGION_SURVEY with mw_de/:
    # image.bin, xexsurvey.txt, funcmap.tsv beside mw_usa/ checks the bytes
    # too).
    if(SB_REGION_SURVEY AND EXISTS ${SB_REGION_SURVEY}/mw_de/funcmap.tsv)
        add_test(NAME region_addresses_check_pal_de COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_addresses_check.py
            ${ROOT} ${SB_REGION_SURVEY}/mw_usa ${SB_REGION_SURVEY}/mw_de ${SB_REGION_SURVEY}/mw_de/funcmap.tsv --region pal-de)
    else()
        add_test(NAME region_addresses_check_pal_de COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_addresses_check.py
            ${ROOT} --region pal-de)
    endif()
    # The same for the UK disc's tables (mw_uk/ with funcmap.tsv beside mw_usa/).
    # Without a USA image, mw_uk/ alone (image.bin, xexsurvey.txt and
    # XenonAnalyse's xenonanalyse.toml) checks them with survey/sibling_map.py.
    if(SB_REGION_SURVEY AND EXISTS ${SB_REGION_SURVEY}/mw_uk/funcmap.tsv)
        add_test(NAME region_addresses_check_pal_uk COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_addresses_check.py
            ${ROOT} ${SB_REGION_SURVEY}/mw_usa ${SB_REGION_SURVEY}/mw_uk ${SB_REGION_SURVEY}/mw_uk/funcmap.tsv --region pal-uk)
    elseif(SB_REGION_SURVEY AND EXISTS ${SB_REGION_SURVEY}/mw_uk/image.bin)
        add_test(NAME region_addresses_check_pal_uk COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_addresses_check.py
            ${ROOT} - ${SB_REGION_SURVEY}/mw_uk - --region pal-uk)
    else()
        add_test(NAME region_addresses_check_pal_uk COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_addresses_check.py
            ${ROOT} --region pal-uk)
    endif()
    # survey/func_map.py (the function map region_map.py takes) and
    # region_map.py's search for jump tables only another build has, on two
    # made-up images.
    add_test(NAME func_map_test COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/func_map_test.py ${ROOT})
    # scripts/region_ppc.py on both forms of XenonRecomp's output (a Mac's
    # wrapper form; Linux's and clang-cl's alias form, with LF or CRLF): the
    # same namespaced files from each.
    add_test(NAME region_ppc_test COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/region_ppc_test.py ${ROOT}/scripts/region_ppc.py)
    # scripts/local_registers.py on the same forms (what it hands over and what it
    # leaves alone), and the runtime names every register of a caller it reads.
    add_test(NAME local_registers_test COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/local_registers_test.py ${ROOT})
    # Functions of the game that XenonRecomp cut off too early (its memset lost
    # its last two bytes): the runtime replaces each one, and a new ppc/ can't
    # bring another unnoticed.
    add_test(NAME cut_functions_check COMMAND Python3::Interpreter -I ${CMAKE_CURRENT_SOURCE_DIR}/cut_functions_check.py ${ROOT} ${ROOT}/ppc mw)
endif()
# The SteamOS launcher's hybrid-graphics part (NVIDIA PRIME render offload,
# scripts/steamos/bundle/speedbreaker.sh) on made-up /sys, /proc and Vulkan
# folders. Bash, so not on Windows.
if(NOT WIN32)
    find_program(SB_BASH bash)
    if(SB_BASH)
        add_test(NAME launcher_prime_test COMMAND ${SB_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_prime_test.sh
            ${ROOT}/scripts/steamos/bundle/speedbreaker.sh)
        # Its removal of libraries an earlier release left in lib/ (not in
        # SHA256SUMS), on made-up bundle folders.
        add_test(NAME launcher_leftovers_test COMMAND ${SB_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_leftovers_test.sh
            ${ROOT}/scripts/steamos/bundle/speedbreaker.sh)
        # Its part of an update (the swap, and the way back from a version that
        # doesn't start), with the power cut after every change on disk.
        add_test(NAME launcher_swap_test COMMAND ${SB_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_swap_test.sh
            ${ROOT}/scripts/steamos/bundle/speedbreaker.sh)
        # Its Turnip part (TU_DEBUG=sysmem on the Steam Frame), alone.
        add_test(NAME launcher_turnip_test COMMAND ${SB_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_turnip_test.sh
            ${ROOT}/scripts/steamos/bundle/speedbreaker.sh)
        # Its log options: the stick log on; the renderer's [latency] line only
        # when the user sets NFSMW_LOG_LATENCY.
        add_test(NAME launcher_logs_test COMMAND ${SB_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_logs_test.sh
            ${ROOT}/scripts/steamos/bundle/speedbreaker.sh)
        # Its runtime check (bundle-info.txt's "Needs:" line against the C and
        # C++ runtimes the game would run on; the message when they're older),
        # on made-up bundles, with fake dialog programs.
        add_test(NAME launcher_glibc_test COMMAND ${SB_BASH} ${CMAKE_CURRENT_SOURCE_DIR}/launcher_glibc_test.sh
            ${ROOT}/scripts/steamos/bundle/speedbreaker.sh)
    endif()
endif()
# The entitlements in a Mach-O's code signature (platform/code_signature.h),
# on files built byte by byte: what the iOS app reads from its own.
sb_test(code_signature_test SOURCES ${RT}/platform/code_signature.cpp)
# The [memory] line, the page shown when the guest's 4 GB can't be reserved
# (an iOS copy without Extended Virtual Addressing) and the low-memory notice
# (kernel/memory_status.h).
sb_test(memory_status_test SOURCES ${RT}/kernel/memory_status.cpp ${RT}/platform/code_signature.cpp)
# It reads its own signature, and Apple's linkers sign only arm64 output by
# default: an x86-64 Mac's copy is signed ad hoc too (PR #58, vorno-crole).
if(APPLE)
    target_link_options(memory_status_test PRIVATE -Wl,-adhoc_codesign)
endif()
# The version line in the log, and when the "What's new" note shows
# (user/version_check.h, header only).
sb_test(version_check_test)
# The keys a Controls row can hold and their names in settings.toml
# (user/key_names.h, header only), each row against SDL's scancode name.
# The only test that links SDL3, so it keeps the build tree's path to it even
# with -DCMAKE_SKIP_BUILD_RPATH=ON: the Steam Frame's cmake line
# (scripts/steamos/README.md) keeps ~/deps/sdl3/lib out of the game that
# way, and ctest runs the tests without LD_LIBRARY_PATH, so this one couldn't
# load libSDL3 there (v0.1.5). Only this test: the game's own rpath is
# unchanged (none on the Frame).
find_package(SDL3 REQUIRED CONFIG)
sb_test(key_names_test)
target_link_libraries(key_names_test PRIVATE SDL3::SDL3)
set_target_properties(key_names_test PROPERTIES SKIP_BUILD_RPATH OFF)
# Android: install/locate.cpp also looks in the app's external files folder,
# which platform/android.cpp knows (empty in a test: no app).
if(ANDROID)
    foreach(t install_folder_test portable_test game_copy_test region_manifest_test region_manifest_test_pal_de
            region_manifest_test_pal_uk game_shortcut_test disc_fd_test)
        target_sources(${t} PRIVATE ${RT}/platform/android.cpp)
        target_link_libraries(${t} PRIVATE SDL3::SDL3 log)
    endforeach()
endif()
# Settings > Controls options (user/settings.h): all 76 operation Key
# options in [keys], v0.2.8 defaults, and one-time legacy [keys] migration
# (user/settings.cpp, platform/file_io, and XenonRecomp's vendored toml++; no SDL).
sb_test(settings_keys_test SOURCES ${SB_SETTINGS_SOURCES})
target_link_libraries(settings_keys_test PRIVATE ${SB_SETTINGS_LIBS})
target_include_directories(settings_keys_test SYSTEM PRIVATE ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
# Black Edition (#100): the game's flag written only when on (game/black_edition.h,
# header part) and its setting, Settings > Game > Black Edition ([game]
# black_edition, NFSMW_BLACK_EDITION; off by default, at the next launch).
sb_test(black_edition_test SOURCES ${SB_SETTINGS_SOURCES})
target_link_libraries(black_edition_test PRIVATE ${SB_SETTINGS_LIBS})
target_include_directories(black_edition_test SYSTEM PRIVATE ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
# Settings > Fixes rows back from PR #109: their decisions (game/fixes_rules.h,
# header only) and their rows ([fixes], the variables, the original by default).
sb_test(fixes_rows_test SOURCES ${SB_SETTINGS_SOURCES})
target_link_libraries(fixes_rows_test PRIVATE ${SB_SETTINGS_LIBS})
target_include_directories(fixes_rows_test SYSTEM PRIVATE ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
# Settings > Game > Language (game/language.h, header only, and the option in
# user/settings.cpp): English untouched for every caller, the game's ten
# languages, the movie suffix by the files present, what the files give.
sb_test(language_test SOURCES ${SB_SETTINGS_SOURCES})
target_link_libraries(language_test PRIVATE ${SB_SETTINGS_LIBS})
target_include_directories(language_test SYSTEM PRIVATE ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
# Settings > Controls > Controller (game/controller_layout.h, header only, and
# settings.cpp): every default button, swaps without leaving an action unbound
# or two on the same control, every alias and every ControlType/Normalize round
# trip. Uses a scratch directory inside build/tests/.
sb_test(controller_layout_test SOURCES ${SB_SETTINGS_SOURCES}
    ARGS ${CMAKE_CURRENT_BINARY_DIR}/controller_layout_scratch)
target_link_libraries(controller_layout_test PRIVATE ${SB_SETTINGS_LIBS})
target_include_directories(controller_layout_test SYSTEM PRIVATE ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
# ...per-map context routing, keyboard/wheel split & merge (game/controller_split.h,
# game/controller_keys.h), and the Controls page's footer legend (ui/controls_legend.h);
# header only.
sb_test(controller_split_test)
# Xbox 360 control primitives (hid/key_map.h) and NFSMW operation mapping across
# all 10 Control Types (game/controller_keys.h); header only.
sb_test(key_map_test)
# A USB steering wheel as the pad (hid/wheel_map.h, header only): which
# joystick is a wheel, which of its axes is the wheel and which are its
# pedals, the steering curve, the pedals' travel, the buttons and paddles,
# NFSMW_WHEEL_BUTTONS, and the force-feedback levels.
sb_test(wheel_map_test)
# The strict JSON reader and its UTF-8 helpers (update/json.h; the zip
# reader checks entry names with them).
sb_test(json_test SOURCES ${RT}/update/json.cpp)
# Check for Updates' logic: versions, release tags and the Windows beta
# order, GitHub's JSON (a release and a list of them), this device's file and
# complete releases, curl's output, the release notes, and every row of
# update-now's "Which version is newer" table (update/check.cpp, self-contained).
sb_test(update_check_test SOURCES ${RT}/update/check.cpp)
# Another program run to its end (platform/child.h: an update's tools).
sb_test(child_test SOURCES $<IF:$<BOOL:${WIN32}>,${RT}/platform/win32/child.cpp,${RT}/platform/posix/child.cpp>)
# The update list's signature (update/signature.h).
sb_test(signature_test SOURCES ${RT}/update/signature.cpp ${RT}/thirdparty/monocypher/monocypher.c
    ${RT}/thirdparty/monocypher/monocypher-ed25519.c)
# The signed update list: read strictly, and which file a build may update
# itself with (update/update_list.h).
sb_test(update_list_test SOURCES ${RT}/update/update_list.cpp ${RT}/update/check.cpp ${RT}/update/json.cpp
    ${RT}/download/unpack.cpp ${RT}/download/inflate.cpp ${RT}/install/sha256.cpp)
# An update's swap: the plan's text, SHA256SUMS, what changes places, and the
# swap, going back and the way back from a version that doesn't start, each
# with the power cut after every change on disk (update/swap.h).
sb_test(update_swap_test SOURCES ${RT}/update/swap.cpp ${RT}/download/unpack.cpp ${RT}/download/inflate.cpp ${RT}/update/json.cpp ${RT}/install/sha256.cpp
    $<IF:$<BOOL:${WIN32}>,${RT}/platform/win32/file_io.cpp,${RT}/platform/posix/file_io.cpp>
    ARGS ${CMAKE_CURRENT_BINARY_DIR}/update_swap_scratch)
# Unpacking downloads: sha256sum lines, stored zips (checks, then a file
# opened and extracted in a scratch folder) (download/unpack.h).
sb_test(download_unpack_test SOURCES ${RT}/download/unpack.cpp ${RT}/download/inflate.cpp ${RT}/update/json.cpp
    ARGS ${CMAKE_CURRENT_BINARY_DIR}/download_unpack_scratch)
# Texture mods: SpeedBreaker's pack list and its checks (unlisted files
# never opened, other bytes refused, the developer switch, the loopback-only
# test download base), tags, VERSION; sets on disk, the swap and clean-up on
# start, mod state and the restart a Settings row asks for (mods/mods.h,
# mods/pack_list.h).
sb_test(mods_test SOURCES ${RT}/mods/mods.cpp ${RT}/mods/pack_list.cpp
    ${RT}/install/sha256.cpp ${RT}/download/unpack.cpp ${RT}/download/inflate.cpp
    ${RT}/update/json.cpp ${SB_SETTINGS_SOURCES}
    ARGS ${CMAKE_CURRENT_BINARY_DIR}/mods_scratch)
target_include_directories(mods_test SYSTEM PRIVATE
    ${ROOT}/tools/XenonRecomp/thirdparty/tomlplusplus/include)
target_link_libraries(mods_test PRIVATE ${SB_SETTINGS_LIBS})
# The startup check's toast, frame by frame: once per version, not over a
# panel, and taken down for good once Settings opens (update/startup_toast.h).
sb_test(startup_toast_test)
# The transport by hand (not a test: it goes online; point it at a local
# stand-in): Windows' WinHTTP, Linux's curl. update_fetch_probe.cpp says how.
if(WIN32)
    add_executable(update_fetch_probe ${CMAKE_CURRENT_SOURCE_DIR}/update_fetch_probe.cpp ${RT}/update/check.cpp ${RT}/update/fetch_windows.cpp)
    target_link_libraries(update_fetch_probe PRIVATE winhttp)
elseif(NOT APPLE)
    add_executable(update_fetch_probe ${CMAKE_CURRENT_SOURCE_DIR}/update_fetch_probe.cpp ${RT}/update/check.cpp ${RT}/update/fetch_curl.cpp)
    target_link_libraries(update_fetch_probe PRIVATE Threads::Threads)
endif()
if(TARGET update_fetch_probe)
    target_include_directories(update_fetch_probe PRIVATE ${RT})
endif()
# Settings > Quit Game: where it is offered (not on iPhone or iPad) and its
# confirmation (ui/quit_game.h, header only); the runtime's code around it
# is read: the button and prompt gated, the focus on Cancel, B and Escape
# cancelling, and the quit taking the window close's way out.
sb_test(quit_game_test ARGS ${RT})
# A requested termination (SIGTERM: a launcher's stop, a shutdown, kill;
# SIGINT; SIGHUP) quits as the window's close button does, and only a session that
# didn't end cleanly leaves its crash marker (platform/quit_signals.h,
# report/crash_marker.h, header only): signals in child processes, the marker
# in a scratch folder, SIGTERM vs SIGKILL end to end; main.cpp, presenter.cpp
# and crash.cpp are read to check the quit paths use them. POSIX only (fork).
if(NOT WIN32)
    sb_test(clean_exit_test ARGS ${CMAKE_CURRENT_BINARY_DIR}/clean_exit_scratch ${RT})
endif()
# The jump tables XenonRecomp makes switches of (config/switch_tables.toml)
# against the leaf functions' bounds (config/nfsmw.toml): no label or default
# outside its function, and the tables a borrowed bounds check broke (the
# Performance Tuning labels, GitHub issue #8) as the guest dispatches them.
sb_test(switch_tables_test ARGS ${ROOT}/config/switch_tables.toml ${ROOT}/config/nfsmw.toml)
# The write watch around CPU write faults, on physical memory mapped as the
# runtime maps it (three windows of one shared object), with kCpSync off and on
# (the "park storm": a store waiting for submitted work wakes the parked
# command processor once, not at every poll), and the stores past the watch
# (Memory::unwatched).
sb_test(write_watch_test SOURCES ${RT}/kernel/write_watch.cpp ${RT}/cpu/guest_time.cpp)
target_include_directories(write_watch_test PRIVATE ${RT}/kernel ${RT}/thirdparty/o1heap ${ROOT}/ppc
    ${ROOT}/tools/XenonRecomp/XenonUtils ${ROOT}/tools/XenonRecomp/thirdparty/simde)
# Released and decommitted guest pages back to zero on hosts with larger pages
# (16 KB on Apple): only whole host pages remapped, so a 4 KB-page heap's
# neighbouring allocation in the same host page survives (kernel/vmem.cpp; the
# host page size injected, so 16 and 64 KB are checked on any host).
if(NOT WIN32)  # POSIX mappings; Windows' host pages are 4 KB (guest pages)
sb_test(vmem_host_pages_test SOURCES ${RT}/kernel/vmem.cpp)
target_include_directories(vmem_host_pages_test PRIVATE ${RT}/kernel ${RT}/thirdparty/o1heap ${ROOT}/ppc
    ${ROOT}/tools/XenonRecomp/XenonUtils ${ROOT}/tools/XenonRecomp/thirdparty/simde)
endif()
if(WIN32)
    # The mirrors (platform/win32/memory.cpp) and the page protection.
    target_sources(write_watch_test PRIVATE ${RT}/platform/win32/memory.cpp ${RT}/platform/win32/os.cpp)
    target_link_libraries(write_watch_test PRIVATE winmm)  # timeBeginPeriod
    # The process-wide settings main makes first (platform/startup.h).
    sb_test(startup_test SOURCES ${RT}/platform/win32/startup.cpp)
endif()
# The guest vblank lock's closed-loop simulation (a tool more than a test).
add_executable(vblank_lock_sim ${CMAKE_CURRENT_SOURCE_DIR}/vblank_lock_sim.cpp ${RT}/video/refresh_fit.cpp ${RT}/video/vblank_lock.cpp)
target_include_directories(vblank_lock_sim PRIVATE ${RT})
target_compile_options(vblank_lock_sim PRIVATE -O2 -UNDEBUG)
# Its displays at a whole multiple of 60 Hz (120, 180, 240: every 2nd-4th
# refresh, frames held for theirs), the rates that aren't, variable refresh,
# Frame Rate 30, Windows' late vblank wake-ups, and planted faults (about 40 s;
# the 60 Hz tables, a minute and a half, by hand).
add_test(NAME vblank_lock_sim_multiples COMMAND vblank_lock_sim --multiples)
