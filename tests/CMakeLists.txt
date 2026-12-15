cmake_minimum_required(VERSION 3.24)
project(ringracers_regressions LANGUAGES CXX C)

enable_testing()
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(RR_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "Ring Racers source checkout to test")
option(RR_SANITIZERS "Run with AddressSanitizer and UndefinedBehaviorSanitizer" ON)

if(NOT EXISTS "${RR_SOURCE_DIR}/src/hardware/r_viberant/shaders.hlsl")
    message(FATAL_ERROR "Set RR_SOURCE_DIR to a Ring Racers checkout with the VibeRant driver; see tests/README.md")
endif()
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR
   CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    message(FATAL_ERROR "Use clang++ (Linux/macOS/WSL); the wipe harness uses Clang vector types")
endif()

# Reconfigure/regenerate when either a tested implementation or harness changes.
file(GLOB templates CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/templates/*.in")
file(GLOB_RECURSE smoke_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/addons/shader-smoke/source/*")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${smoke_sources} addons/shader-smoke/build.py addons/shader-smoke/D_ShaderSmoke_v1.pk3
    ${templates} fixtures/sprite-rotation-baseline.c source.py generate.py title_replay.py title_fixture.py title-shifts.ignorelist fixtures/title-map.json fixtures/title-znodes.bin fixtures/rhi_glsl_fragment_postimg.glsl fixtures/water-palace-horizons.json fixtures/water-palace-water.json
    fixtures/first-person-baseline.inc fixtures/sector-actions-baseline.c fixtures/block-lines-baseline.c fixtures/sector-lines-baseline.c fixtures/batch-sort-baseline.c fixtures/batch-pass-baseline.c fixtures/sprite-sort-baseline.c fixtures/sprite-draw-baseline.c fixtures/pathfind-baseline.c
    fixtures/mapped-patch-baseline.c fixtures/thing-check-order-baseline.inc fixtures/thing-walk-baseline.c fixtures/node-walk-baseline.inc fixtures/sight-lines-baseline.c fixtures/sight-nodewalk-baseline.c fixtures/waypoint-best-baseline.inc fixtures/fixed-hypot-baseline.c fixtures/angle-fixed-baseline.c fixtures/fixed-angle-baseline.c fixtures/line-opening-baseline.c fixtures/thing-dist-baseline.c fixtures/scroll-baseline.c fixtures/texture-anim-baseline.c
    "${RR_SOURCE_DIR}/src/d_netfil.c"
    "${RR_SOURCE_DIR}/src/filesrch.c"
    "${RR_SOURCE_DIR}/src/w_wad.cpp"
    "${RR_SOURCE_DIR}/src/z_zone.cpp"
    "${RR_SOURCE_DIR}/src/deh_lua.c" fixtures/lua-enum-baseline.c
    "${RR_SOURCE_DIR}/src/info.c" "${RR_SOURCE_DIR}/src/sounds.c"
    "${RR_SOURCE_DIR}/src/blua/lapi.c"
    "${RR_SOURCE_DIR}/src/blua/lauxlib.c" fixtures/lua-checkudata-baseline.c
    "${RR_SOURCE_DIR}/src/blua/lgc.c"
    "${RR_SOURCE_DIR}/src/blua/lstate.c"
    "${RR_SOURCE_DIR}/src/blua/lstring.c"
    "${RR_SOURCE_DIR}/src/deh_tables.c"
    "${RR_SOURCE_DIR}/src/p_setup.cpp"
    "${RR_SOURCE_DIR}/src/r_defs.h"
    "${RR_SOURCE_DIR}/src/k_pathfind.c"
    "${RR_SOURCE_DIR}/src/k_bheap.c"
    "${RR_SOURCE_DIR}/src/k_waypoint.cpp"
    "${RR_SOURCE_DIR}/src/p_map.c"
    "${RR_SOURCE_DIR}/src/p_maputl.c"
    "${RR_SOURCE_DIR}/src/p_sight.c"
    "${RR_SOURCE_DIR}/src/k_hud_track.cpp"
    "${RR_SOURCE_DIR}/src/k_hud_track_sight.hpp"
    "${RR_SOURCE_DIR}/src/p_maputl.h"
    "${RR_SOURCE_DIR}/src/p_polyobj.c"
    "${RR_SOURCE_DIR}/src/r_state.h"
    "${RR_SOURCE_DIR}/src/f_finale.c"
    "${RR_SOURCE_DIR}/src/sdl/i_video.cpp"
    "${RR_SOURCE_DIR}/src/sdl/i_system.cpp"
    "${RR_SOURCE_DIR}/src/st_stuff.c"
    "${RR_SOURCE_DIR}/src/k_director.cpp"
    "${RR_SOURCE_DIR}/src/screen.c"
    "${RR_SOURCE_DIR}/src/cvars.cpp"
    "${RR_SOURCE_DIR}/src/i_tcp.c"
    "${RR_SOURCE_DIR}/src/i_tcp_detail.h"
    "${RR_SOURCE_DIR}/src/d_clisrv.c"
    "${RR_SOURCE_DIR}/src/g_game.c"
    "${RR_SOURCE_DIR}/src/r_debug.cpp"
    "${RR_SOURCE_DIR}/src/r_main.cpp"
    "${RR_SOURCE_DIR}/src/r_fps.cpp"
    "${RR_SOURCE_DIR}/src/v_video.cpp"
    "${RR_SOURCE_DIR}/src/hardware/hw_bsp.c"
    "${RR_SOURCE_DIR}/src/hardware/hw_glob.h"
    "${RR_SOURCE_DIR}/src/hardware/hw_draw.c"
    "${RR_SOURCE_DIR}/src/hardware/r_opengl/r_opengl.c"
    "${RR_SOURCE_DIR}/src/hardware/hw_cache.c"
    "${RR_SOURCE_DIR}/src/hardware/hw_batching.c"
    "${RR_SOURCE_DIR}/src/hardware/r_viberant/r_viberant.cpp"
    "${RR_SOURCE_DIR}/src/hardware/r_viberant/viberant_pipeline.h"
    "${RR_SOURCE_DIR}/src/hardware/r_viberant/viberant_screens.inc"
    "${RR_SOURCE_DIR}/src/hardware/r_viberant/viberant_captures.inc"
    "${RR_SOURCE_DIR}/src/menus/options-1.c"
    "${RR_SOURCE_DIR}/src/menus/options-video-1.c"
    "${RR_SOURCE_DIR}/src/menus/options-video-advanced.c"
    "${RR_SOURCE_DIR}/src/k_menu.h"
    "${RR_SOURCE_DIR}/src/d_main.cpp"
    "${RR_SOURCE_DIR}/src/d_frame_schedule.h"
    "${RR_SOURCE_DIR}/src/m_prefetch.h"
    "${RR_SOURCE_DIR}/src/hardware/r_viberant/viberant_thread.cpp"
    "${RR_SOURCE_DIR}/src/hardware/hw_main.c"
    "${RR_SOURCE_DIR}/src/p_spec.c"
    "${RR_SOURCE_DIR}/src/r_segs.cpp"
    "${RR_SOURCE_DIR}/src/r_bsp.cpp"
    "${RR_SOURCE_DIR}/src/r_sky.c"
    "${RR_SOURCE_DIR}/src/r_plane.cpp"
    "${RR_SOURCE_DIR}/src/r_textures.cpp"
    "${RR_SOURCE_DIR}/src/p_slopes.c"
    "${RR_SOURCE_DIR}/src/CMakeLists.txt" check-wrapv.py
    "${RR_SOURCE_DIR}/src/taglist.c"
    "${RR_SOURCE_DIR}/src/tables.c"
    "${RR_SOURCE_DIR}/src/t_fsin.c"
    "${RR_SOURCE_DIR}/src/t_tan2a.c"
    "${RR_SOURCE_DIR}/src/t_hypotmul.c"
    "${RR_SOURCE_DIR}/src/hardware/hw_clip.c"
    "${RR_SOURCE_DIR}/src/doomdef.h"
    "${RR_SOURCE_DIR}/src/m_fixed.h"
    "${RR_SOURCE_DIR}/src/m_fixed.c"
    "${RR_SOURCE_DIR}/src/r_things.cpp"
    "${RR_SOURCE_DIR}/src/r_draw_column.cpp"
    "${RR_SOURCE_DIR}/src/r_patchrotation.c"
    "${RR_SOURCE_DIR}/src/r_patch.cpp"
    "${RR_SOURCE_DIR}/src/r_picformats.c"
    "${RR_SOURCE_DIR}/src/p_mobj.c"
    "${RR_SOURCE_DIR}/src/lua_playerlib.c" fixtures/player-reads.inc
    "${RR_SOURCE_DIR}/src/lua_mobjlib.c" fixtures/mobj-fields-baseline.c
    "${RR_SOURCE_DIR}/src/p_user.c"
    "${RR_SOURCE_DIR}/src/k_kart.c"
    "${RR_SOURCE_DIR}/src/p_tick.c"
    "${RR_SOURCE_DIR}/src/hardware/r_viberant/shaders.hlsl")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/generate.py"
        --engine "${RR_SOURCE_DIR}" --output "${CMAKE_CURRENT_BINARY_DIR}/generated"
    RESULT_VARIABLE generated)
if(NOT generated EQUAL 0)
    message(FATAL_ERROR "Could not extract production implementations for regression tests")
endif()

file(GLOB bundled_includes LIST_DIRECTORIES true "${RR_SOURCE_DIR}/thirdparty/*/include")
function(regression name source)
    add_executable(${name} "${CMAKE_CURRENT_BINARY_DIR}/generated/${source}.cpp")
    target_compile_features(${name} PRIVATE cxx_std_17)
    set_property(TARGET ${name} PROPERTY C_STANDARD 11)
    target_compile_definitions(${name} PRIVATE NONX86 NORUSEASM ${ARGN})
    if("_UWP" IN_LIST ARGN)
        # UWP builds have the VibeRant driver, with its Direct3D 12 backend (SRB2_CONFIG_VIBERANT_D3D), by default
        target_compile_definitions(${name} PRIVATE HAVE_VIBERANT)
    endif()
    target_include_directories(${name} SYSTEM PRIVATE "${RR_SOURCE_DIR}/src" ${bundled_includes})
    # Production code asks HWR_VibeRant() which hardware driver draws: always the VibeRant one with _UWP, never without
    # HAVE_VIBERANT, and the setting hwr_viberant (defined by the engine's hw_driver.c) with only HAVE_VIBERANT.
    if("HAVE_VIBERANT" IN_LIST ARGN AND NOT "_UWP" IN_LIST ARGN)
        target_sources(${name} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/hw-driver.cpp")
    endif()
    # Release builds must still execute every assertion. Do not recover from UB.
    target_compile_options(${name} PRIVATE -UNDEBUG -Wall -Wextra -Werror -Wno-unused-function
        -ffp-contract=off)
    if(RR_SANITIZERS)
        target_compile_options(${name} PRIVATE -fsanitize=address,undefined
            -fno-sanitize-recover=all -fno-omit-frame-pointer)
        target_link_options(${name} PRIVATE -fsanitize=address,undefined)
    endif()
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60
        ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
endfunction()

configure_file(background_music_fade.cpp generated/background_music_fade.cpp COPYONLY)
regression(background_music_fade background_music_fade)
target_sources(background_music_fade PRIVATE
    "${RR_SOURCE_DIR}/src/audio/background_music_fade.cpp"
    "${RR_SOURCE_DIR}/src/audio/filter.cpp"
    "${RR_SOURCE_DIR}/src/audio/gain.cpp"
    "${RR_SOURCE_DIR}/src/audio/mixer.cpp")

# Compile the production MD5 implementation as C, including its private block routine.
configure_file(md5-stream.cpp generated/md5-stream.cpp COPYONLY)
regression(md5_stream md5-stream STDC_HEADERS)
target_sources(md5_stream PRIVATE md5-stream.c)
configure_file(md5-cache.cpp generated/md5-cache.cpp COPYONLY)
regression(md5_cache md5-cache STDC_HEADERS)
target_sources(md5_cache PRIVATE "${RR_SOURCE_DIR}/src/md5.c")

regression(zone_tags zone-tags)
regression(zone_tags_paranoia zone-tags TEST_PARANOIA)
regression(zone_tags_zdebug zone-tags TEST_ZDEBUG)

regression(archive_load archive-load STDC_HEADERS HAVE_ZLIB)
regression(archive_load_uwp archive-load STDC_HEADERS HAVE_ZLIB _UWP)
foreach(target archive_load archive_load_uwp)
    target_sources(${target} PRIVATE "${RR_SOURCE_DIR}/src/md5.c" "${RR_SOURCE_DIR}/src/md5_cache.cpp")
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
endforeach()

configure_file(filesearch.cpp generated/filesearch.cpp COPYONLY)
regression(filesearch filesearch)
target_sources(filesearch PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/filesearch.c")
target_include_directories(filesearch PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

configure_file(netfil-index.cpp generated/netfil-index.cpp COPYONLY)
regression(netfil_index netfil-index STDC_HEADERS)
target_sources(netfil_index PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/filesearch.c"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/netfil-check.c"
    "${RR_SOURCE_DIR}/src/md5.c")
target_include_directories(netfil_index PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

regression(cache_unlock cache_unlock HWRENDER)
# The same test against copies of the production text that unlock what the GPU has, and that never unlock (tests/generate.py)
file(GLOB cache_unlock_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/cache_unlock_*.cpp")
foreach(control ${cache_unlock_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name} HWRENDER)
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(colormap_cache colormap_cache HWRENDER)
# The same test against copies of the production text with one piece of the argument broken each (tests/generate.py)
file(GLOB colormap_cache_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/colormap_cache_*.cpp")
foreach(control ${colormap_cache_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name} HWRENDER)
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(shared_brightmap_gl shared_brightmap_gl HWRENDER)
add_test(NAME shared_brightmap_gl_update COMMAND shared_brightmap_gl update)
regression(shared_brightmap_batches shared_brightmap HWRENDER)
# Separate invocations keep each collection entry point independently observable.
foreach(scenario texture flat patch)
    add_test(NAME shared_brightmap_${scenario} COMMAND shared_brightmap_batches ${scenario})
endforeach()
set_tests_properties(shared_brightmap_gl_update shared_brightmap_texture
    shared_brightmap_flat shared_brightmap_patch PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
regression(sprite_fade sprite_fade)
regression(sprite_height sprite_height)
regression(sprite_slices sprite_slices)
regression(console_slide console_slide)
regression(software_switch_desktop software_switch HWRENDER)
regression(software_switch_uwp software_switch HWRENDER _UWP)
# A control without the stall clamp converts a float that overflows a fixed_t, which production's clamp prevents
target_compile_options(console_slide PRIVATE -fno-sanitize=float-cast-overflow)
regression(skybox_visibility_desktop skybox_visibility HWRENDER)
regression(skybox_visibility_uwp skybox_visibility HWRENDER _UWP)
regression(shadow_draw shadow_draw)
regression(drop_shadow_color drop_shadow_color)
regression(overlay_blend overlay_blend)
regression(split_projection split_projection)
regression(software_shear software_shear)
regression(renderer_setting renderer_setting HWRENDER)
regression(renderer_setting_uwp renderer_setting HWRENDER _UWP)
# Desktop builds with the VibeRant driver: Direct3D 12 only, Vulkan only (Linux), and both (Windows)
regression(renderer_setting_both renderer_setting HWRENDER HAVE_VIBERANT HAVE_VIBERANT_D3D)
regression(renderer_setting_vulkan renderer_setting HWRENDER HAVE_VIBERANT HAVE_VIBERANT_VULKAN)
regression(renderer_setting_metal renderer_setting HWRENDER HAVE_VIBERANT HAVE_VIBERANT_METAL)
regression(renderer_setting_all renderer_setting HWRENDER HAVE_VIBERANT HAVE_VIBERANT_D3D HAVE_VIBERANT_VULKAN)
# What Video Options > Advanced says about the renderer, in each kind of desktop build with the VibeRant driver
regression(renderer_description_both renderer_description HWRENDER HAVE_VIBERANT HAVE_VIBERANT_D3D)
regression(renderer_description_vulkan renderer_description HWRENDER HAVE_VIBERANT HAVE_VIBERANT_VULKAN)
regression(renderer_description_metal renderer_description HWRENDER HAVE_VIBERANT HAVE_VIBERANT_METAL)
regression(renderer_description_all renderer_description HWRENDER HAVE_VIBERANT HAVE_VIBERANT_D3D HAVE_VIBERANT_VULKAN)
regression(event_queue event_queue)
regression(quit_signal quit_signal)
regression(upright_wall upright_wall HWRENDER)
regression(intro_uwp intro _UWP)
regression(intro_desktop intro)
regression(startup_gamepads startup_gamepads _UWP)

regression(udp_send_posix udp_send)
regression(udp_send_winsock udp_send TEST_WINSOCK)

regression(online_uwp_hw online _UWP HWRENDER)
regression(online_desktop_hw online HWRENDER)
regression(menu_uwp menu _UWP)
regression(menu_desktop menu)
regression(trace_uwp_hw trace _UWP HWRENDER)
# The same test against copies of the production text with one piece broken each (tests/generate.py): each must fail
# a check, which prints CHECK FAILED, and not crash.
file(GLOB trace_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/trace_*.cpp")
foreach(control ${trace_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name} _UWP HWRENDER)
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(wipe_math wipe)
regression(view_interpolation view_interp)
regression(sector_actions_fast sector_actions_fast)
file(GLOB sector_actions_fast_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/sector_actions_fast_*.cpp")
foreach(control ${sector_actions_fast_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name})
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(interp_static interp_static)
# The same test against copies of the production text with one piece of the shortcut's condition broken each (tests/generate.py)
file(GLOB interp_static_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/interp_static_*.cpp")
foreach(control ${interp_static_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name})
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(pathfind pathfind)
regression(lua_enums lua_enums)
target_compile_options(lua_enums PRIVATE -Wno-c++11-narrowing)
regression(lua_constants lua_constants)
# The engine initializes lua_Integer from unsigned values in C, where list narrowing is valid.
target_compile_options(lua_constants PRIVATE -Wno-c++11-narrowing)
file(GLOB lua_constants_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/lua_constants_*.cpp")
foreach(control ${lua_constants_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name})
    target_compile_options(${control_name}_control PRIVATE -Wno-c++11-narrowing)
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(mobj_fields mobj_fields)
file(GLOB mobj_fields_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/mobj_fields_*.cpp")
foreach(control ${mobj_fields_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name})
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
# The real Lua core in one translation unit, compiled as C++ (luaconf.h then throws instead of longjmp)
function(lua_core_regression name source)
    regression(${name} ${source})
    target_include_directories(${name} PRIVATE "${RR_SOURCE_DIR}/src/blua")
    target_compile_options(${name} PRIVATE -Wno-unused-const-variable)
endfunction()
lua_core_regression(lua_key_cache lua_key_cache)
file(GLOB lua_key_cache_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/lua_key_cache_*.cpp")
foreach(control ${lua_key_cache_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    lua_core_regression(${control_name}_control ${control_name})
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
lua_core_regression(lua_userdata lua_userdata)
file(GLOB lua_userdata_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/lua_userdata_*.cpp")
foreach(control ${lua_userdata_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    lua_core_regression(${control_name}_control ${control_name})
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(waypoint_memo waypoint_memo)
regression(target_sight target_sight)
regression(waypoint_best waypoint_best)
regression(hypot_multiplier hypot_multiplier)
regression(angle_fixed angle_fixed)
regression(fixed_angle fixed_angle)
# For the arguments just below a multiple of 360 degrees upstream's AngleAdj multiplies a distance by FRACUNIT past 32 bits,
# which the engine's builds wrap (the Xbox build with -fwrapv); the frozen copy and the unchanged production lines do too.
target_compile_options(fixed_angle PRIVATE -fwrapv -fno-sanitize=signed-integer-overflow)
regression(line_opening line_opening)
# P_LineOpening sets INT32_MAX - INT32_MIN as a polyobject line's range, which the engine's build wraps (-fwrapv). The C
# initializer {0} of its vertex is not a missing-initializer warning in C, and the negative controls that drop a helper's
# use of its parameters leave them unused.
target_compile_options(line_opening PRIVATE -fwrapv -fno-sanitize=signed-integer-overflow
    -Wno-missing-field-initializers -Wno-unused-parameter)
regression(thing_dist_bounds thing_dist_bounds)
# R_PointToDist2 subtracts signed coordinates, which wraps in the engine's builds (-fwrapv), so the comparison wraps too.
target_compile_options(thing_dist_bounds PRIVATE -fwrapv -fno-sanitize=signed-integer-overflow)
regression(texture_anim texture_anim)
regression(block_lines block_lines)
# Exercise invalid pointers through the production linedef box accessor.
regression(block_lines_paranoia block_lines PARANOIA TEST_LINE_PARANOIA)
# The scan wraps on overflow, as the engine's build does in practice, so extreme coordinates are checked too.
regression(sector_lines_simd sector_lines_simd)
target_compile_options(sector_lines_simd PRIVATE -fwrapv -fno-sanitize=signed-integer-overflow)
regression(thing_check_order thing_check_order)
regression(thing_walk thing_walk)
regression(scroll_carry scroll_carry)
regression(point_subsector_cache point_subsector _UWP)
regression(sight_lines sight_lines)
regression(sight_nodewalk sight_nodewalk)
regression(node_walk node_walk)
regression(node_walk_uwp node_walk _UWP)
# The comparison wraps on overflow, as the engine's build does in practice, so extreme coordinates are checked too.
foreach(walk node_walk node_walk_uwp sight_nodewalk)
    target_compile_options(${walk} PRIVATE -fwrapv -fno-sanitize=signed-integer-overflow)
endforeach()
regression(picture_formats pictures HWRENDER)
regression(fill_alpha_uwp fills _UWP HWRENDER)
regression(ripples_uwp ripples _UWP HWRENDER)
regression(split_distortion distortion _UWP HWRENDER)
regression(postimg_math postimg)
regression(postimg_selection postimg_selection)
regression(water_math water _UWP HWRENDER)
regression(water_visibility water_visibility HWRENDER)
regression(fog_boundaries fog HWRENDER _UWP)
regression(surface_light surface_light HWRENDER _UWP)
regression(semibright_light_uwp semibright_light HWRENDER _UWP)
regression(semibright_light_desktop semibright_light HWRENDER)
regression(semibright_light_both semibright_light HWRENDER HAVE_VIBERANT)
regression(fog_capture_viberant fog_capture_viberant _UWP)
regression(water_capture_viberant water_capture_viberant _UWP)
regression(sky_offsets sky)
regression(sky_claim sky_claim _UWP HWRENDER)
regression(sky_claim_both sky_claim HWRENDER HAVE_VIBERANT)
regression(midtexture_sky midtexture_sky _UWP HWRENDER)
regression(midtexture_fog midtexture_fog HWRENDER)
regression(level_darkness level_darkness)
regression(prefetch_span prefetch_span)
regression(front_bbox_uwp front_bbox _UWP HWRENDER)
regression(front_bbox_desktop front_bbox HWRENDER)
regression(front_bbox_both front_bbox HWRENDER HAVE_VIBERANT)
# A plane's vertices written straight into the batch, against the frozen HWR_ProcessPolygon. The same test against
# copies of the production text with one piece broken each (tests/generate.py)
regression(plane_batch_polygon plane_batch_polygon HWRENDER)
file(GLOB plane_batch_polygon_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/plane_batch_polygon_*.cpp")
foreach(control ${plane_batch_polygon_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name} HWRENDER)
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "CHECK FAILED:")
endforeach()
regression(batch_sort_keys batch_sort HWRENDER)
regression(batch_sort_groups batch_sort_groups)
regression(batch_pass batch_pass HWRENDER HAVE_VIBERANT)
# The pairs that the role check walks, against copies of the production text with one piece broken each
# (tests/generate.py): batch_pass must reject every one
file(GLOB batch_pass_controls "${CMAKE_CURRENT_BINARY_DIR}/generated/batch_pass_*.cpp")
foreach(control ${batch_pass_controls})
    get_filename_component(control_name "${control}" NAME_WE)
    regression(${control_name}_control ${control_name} HWRENDER HAVE_VIBERANT)
    set_tests_properties(${control_name}_control PROPERTIES PASS_REGULAR_EXPRESSION "batch pass test failed:")
endforeach()
regression(horizon_visibility horizon HWRENDER)
regression(void_wall void_wall _UWP HWRENDER)
regression(flat_bleed flat_bleed _UWP HWRENDER)
regression(slope_light slope_light HWRENDER)
regression(wall_light_steps wall_light_steps HWRENDER)
regression(sprite_brightmap sprite_brightmap _UWP HWRENDER HWPRECIP)
regression(encore_brightmap encore_brightmap _UWP HWRENDER)
regression(spring_hidden spring_hidden HWRENDER)
regression(splat_clear splat_clear HWRENDER)
regression(title_lightlist title_lightlist _UWP HWRENDER)
if(RR_SANITIZERS)
    target_compile_options(title_lightlist PRIVATE
        "-fsanitize-ignorelist=${CMAKE_CURRENT_SOURCE_DIR}/title-shifts.ignorelist")
endif()
regression(wall_light_slices wall_light _UWP HWRENDER)
regression(translucent_wall_light translucent_wall_light _UWP HWRENDER)
regression(video_fullscreen video_fullscreen HAVE_SDL)
regression(video_fullscreen_uwp video_fullscreen HAVE_SDL _UWP)
regression(player_extra player_extra)
regression(player_extra_hw player_extra HWRENDER)
regression(player_reads player_reads)
regression(player_reads_hw player_reads HWRENDER)
regression(first_person_angle first_person_angle)
foreach(control EXTRA_HOOK KICKSTART_HOOK FORCE_ANGLE)
    regression(first_person_angle_${control} first_person_angle ${control})
    set_tests_properties(first_person_angle_${control} PROPERTIES PASS_REGULAR_EXPRESSION "camera changed gameplay")
endforeach()
regression(debug_hud_screen debug_hud_screen)
regression(director_debugger director_debugger)
regression(camera_position camera_position)
regression(first_person_title first_person_title)
regression(custom_shader_dispatch custom_dispatch _UWP HWRENDER)
regression(transparency_uwp transparency _UWP HWRENDER HWPRECIP)
regression(transparency_desktop transparency HWRENDER HWPRECIP)
regression(transparency_both transparency HWRENDER HWPRECIP HAVE_VIBERANT)
# The test compares dispoffset differences that overflow, which the engine's builds wrap (the Xbox build with -fwrapv).
regression(inline_sorts inline_sorts)
regression(sprite_sort sprite_sort HWRENDER)
target_compile_options(sprite_sort PRIVATE -fwrapv -fno-sanitize=signed-integer-overflow)
regression(sprite_draw_dispatch sprite_draw_dispatch HWRENDER HWPRECIP)
target_compile_options(transparency_uwp PRIVATE -Wno-missing-field-initializers)
target_compile_options(transparency_desktop PRIVATE -Wno-missing-field-initializers)
target_compile_options(transparency_both PRIVATE -Wno-missing-field-initializers)
add_test(NAME source_extraction
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_source.py")
set_tests_properties(source_extraction PROPERTIES TIMEOUT 10)
add_test(NAME uwp_profile_tools
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_uwp_profile_tools.py")
set_tests_properties(uwp_profile_tools PROPERTIES TIMEOUT 60 ENVIRONMENT "RR_SOURCE_DIR=${RR_SOURCE_DIR}")

include("${RR_SOURCE_DIR}/src/hardware/r_viberant/custom_shaders.cmake")
regression(custom_shader_pk3 custom_pk3 HWRENDER _UWP)
target_sources(custom_shader_pk3 PRIVATE "${RR_SOURCE_DIR}/src/hardware/r_viberant/custom_shader.cpp")
target_link_libraries(custom_shader_pk3 PRIVATE glslang SPIRV glslang-default-resource-limits spirv-cross-hlsl)
# Match the general translation suite's artifact directory for Windows fxc.
target_compile_definitions(custom_shader_pk3 PRIVATE SMOKE_OUTPUT="${CMAKE_CURRENT_BINARY_DIR}/translated-shaders")
add_executable(custom_shader_translation custom-shaders.cpp
    "${RR_SOURCE_DIR}/src/hardware/r_viberant/custom_shader.cpp")
target_compile_features(custom_shader_translation PRIVATE cxx_std_17)
target_include_directories(custom_shader_translation PRIVATE "${RR_SOURCE_DIR}/src")
target_link_libraries(custom_shader_translation PRIVATE glslang SPIRV glslang-default-resource-limits spirv-cross-hlsl)
target_compile_options(custom_shader_translation PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(custom_shader_translation PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
    target_link_options(custom_shader_translation PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME custom_shader_translation COMMAND custom_shader_translation "${CMAKE_CURRENT_BINARY_DIR}/translated-shaders")
set_tests_properties(custom_shader_translation PROPERTIES TIMEOUT 60)

# Compile GPU-independent VibeRant bookkeeping directly from the production headers.
add_executable(viberant_allocators viberant-allocators.cpp)
target_compile_features(viberant_allocators PRIVATE cxx_std_17)
target_include_directories(viberant_allocators PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(viberant_allocators PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(viberant_allocators PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(viberant_allocators PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME viberant_allocators COMMAND viberant_allocators)
set_tests_properties(viberant_allocators PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

add_executable(viberant_texture_atlas viberant-texture-atlas.cpp)
target_compile_features(viberant_texture_atlas PRIVATE cxx_std_17)
target_include_directories(viberant_texture_atlas PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(viberant_texture_atlas PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(viberant_texture_atlas PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(viberant_texture_atlas PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME viberant_texture_atlas COMMAND viberant_texture_atlas)
set_tests_properties(viberant_texture_atlas PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

regression(viberant_queue_offset viberant_queue_offset)

# What the main thread works out when it queues a texture upload for the VibeRant driver thread: a header with no dependencies.
add_executable(viberant_texture_upload viberant-texture-upload.cpp)
target_compile_features(viberant_texture_upload PRIVATE cxx_std_17)
target_include_directories(viberant_texture_upload PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(viberant_texture_upload PRIVATE -UNDEBUG -Wall -Wextra -Werror)
find_package(Threads REQUIRED)
target_link_libraries(viberant_texture_upload PRIVATE Threads::Threads)
if(RR_SANITIZERS)
    target_compile_options(viberant_texture_upload PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(viberant_texture_upload PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME viberant_texture_upload COMMAND viberant_texture_upload)
set_tests_properties(viberant_texture_upload PROPERTIES TIMEOUT 120
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# What VibeRant Metal's presenter does with a frame when its window may be out of sight: a header with no dependencies,
# since the presenter itself is Objective-C++ and only builds on macOS.
add_executable(metal_present_seen metal-present-seen.cpp)
target_compile_features(metal_present_seen PRIVATE cxx_std_17)
target_include_directories(metal_present_seen PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(metal_present_seen PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(metal_present_seen PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(metal_present_seen PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME metal_present_seen COMMAND metal_present_seen)
set_tests_properties(metal_present_seen PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# Whether a drawable holds the frame VibeRant Metal's presenter placed in it (-mtlcheck): the comparison is a header
# with no dependencies too.
add_executable(metal_present_check metal-present-check.cpp)
target_compile_features(metal_present_check PRIVATE cxx_std_17)
target_include_directories(metal_present_check PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(metal_present_check PRIVATE -UNDEBUG -Wall -Wextra -Werror -O2)
if(RR_SANITIZERS)
    target_compile_options(metal_present_check PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(metal_present_check PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME metal_present_check COMMAND metal_present_check)
set_tests_properties(metal_present_check PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# How tests/metal-frames/capture.py judges a run of the macOS game by its log, against logs made up from the
# presenter's own lines: no game is started.
add_test(NAME metal_capture_judging COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/metal-frames/test_capture.py")
set_tests_properties(metal_capture_judging PROPERTIES TIMEOUT 60)

# The placement Screen Scaling's renderers share is a header of its own, with no dependencies.
add_executable(screen_scaling screen-scaling.cpp)
target_compile_features(screen_scaling PRIVATE cxx_std_17)
target_include_directories(screen_scaling PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(screen_scaling PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(screen_scaling PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(screen_scaling PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME screen_scaling COMMAND screen_scaling)
set_tests_properties(screen_scaling PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# The startup map preview cache's file format and lookups are a header of their own, with no dependencies.
add_executable(map_preview_cache map-preview-cache.cpp)
target_compile_features(map_preview_cache PRIVATE cxx_std_17)
target_include_directories(map_preview_cache PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(map_preview_cache PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(map_preview_cache PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(map_preview_cache PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME map_preview_cache COMMAND map_preview_cache)
set_tests_properties(map_preview_cache PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# The startup lump header cache's file format and lookups are a header of their own, with no dependencies.
add_executable(lump_header_cache lump-header-cache.cpp)
target_compile_features(lump_header_cache PRIVATE cxx_std_17)
target_include_directories(lump_header_cache PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(lump_header_cache PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(lump_header_cache PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(lump_header_cache PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME lump_header_cache COMMAND lump_header_cache)
set_tests_properties(lump_header_cache PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# The record beside a copy of a game data file and the rule for using the copy are a header of their own, with no dependencies.
add_executable(uwp_data_copy uwp-data-copy.cpp)
target_compile_features(uwp_data_copy PRIVATE cxx_std_17)
target_include_directories(uwp_data_copy PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(uwp_data_copy PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(uwp_data_copy PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(uwp_data_copy PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME uwp_data_copy COMMAND uwp_data_copy)
set_tests_properties(uwp_data_copy PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# Durable atomic saves with a backup, and loading with a fallback to it, are a header of their own, with no dependencies.
add_executable(save_file save-file.cpp)
target_compile_features(save_file PRIVATE cxx_std_17)
target_include_directories(save_file PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(save_file PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(save_file PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(save_file PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME save_file COMMAND save_file)
set_tests_properties(save_file PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# The hash indexes behind the startup name lookups are a header of their own, with no dependencies.
add_executable(name_index name-index.cpp)
target_compile_features(name_index PRIVATE cxx_std_17)
target_include_directories(name_index PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(name_index PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(name_index PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(name_index PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME name_index COMMAND name_index)
set_tests_properties(name_index PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# The frame capture mode's tic list and screenshot names are a header of their own, with no dependencies.
add_executable(frame_capture frame-capture.cpp)
target_compile_features(frame_capture PRIVATE cxx_std_17)
target_include_directories(frame_capture PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(frame_capture PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(frame_capture PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(frame_capture PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME frame_capture COMMAND frame_capture)
set_tests_properties(frame_capture PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# The fork's version text is a header of its own, with no dependencies beyond the C library.
add_executable(fork_version fork-version.cpp)
target_compile_features(fork_version PRIVATE cxx_std_17)
target_include_directories(fork_version PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(fork_version PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(fork_version PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(fork_version PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME fork_version COMMAND fork_version)
set_tests_properties(fork_version PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")

# The replay benchmark's planning, averages, and results text (src/m_bench_core.hpp) include nothing of the engine.
add_executable(bench_core bench-core.cpp)
target_compile_features(bench_core PRIVATE cxx_std_17)
target_include_directories(bench_core PRIVATE "${RR_SOURCE_DIR}/src")
target_compile_options(bench_core PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(bench_core PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(bench_core PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME bench_core COMMAND bench_core)
set_tests_properties(bench_core PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
add_test(NAME bench_compare
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test_bench_compare.py")
set_tests_properties(bench_compare PROPERTIES TIMEOUT 60 ENVIRONMENT "RR_SOURCE_DIR=${RR_SOURCE_DIR}")

# The layout of mobj_t, precipmobj_t, and degenmobj_t (src/p_mobj.h), from the engine's own headers. No engine code is linked.
add_executable(mobj_layout mobj-layout.cpp)
target_compile_features(mobj_layout PRIVATE cxx_std_17)
target_compile_definitions(mobj_layout PRIVATE NONX86 NORUSEASM)
target_include_directories(mobj_layout SYSTEM PRIVATE "${RR_SOURCE_DIR}/src" ${bundled_includes})
target_compile_options(mobj_layout PRIVATE -UNDEBUG -Wall -Wextra -Werror)
if(RR_SANITIZERS)
    target_compile_options(mobj_layout PRIVATE -fsanitize=address,undefined
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(mobj_layout PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME mobj_layout COMMAND mobj_layout)
set_tests_properties(mobj_layout PROPERTIES TIMEOUT 60
    ENVIRONMENT "UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${RR_SOURCE_DIR}/src/p_mobj.h" "${RR_SOURCE_DIR}/src/r_defs.h")

# Whether a build is a release of the fork, decided by cmake/Modules/ForkVersion.cmake in temporary git repositories.
find_package(Git)
if(GIT_FOUND)
    add_test(NAME fork_version_release COMMAND "${CMAKE_COMMAND}"
        -DGIT_EXECUTABLE=${GIT_EXECUTABLE} -DRR_SOURCE_DIR=${RR_SOURCE_DIR}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/fork-version-release
        -P "${CMAKE_CURRENT_SOURCE_DIR}/fork-version-release.cmake")
    set_tests_properties(fork_version_release PROPERTIES TIMEOUT 120)
endif()

regression(frame_schedule frame_schedule _UWP)

regression(horizon_cache horizon_cache _UWP HWRENDER)
regression(horizon_cache_both horizon_cache HWRENDER HAVE_VIBERANT)

regression(plane_polygon_loops plane_polygon_loops HWRENDER)

# The Xbox build (clang-cl, SRB2_CONFIG_UWP) must compile the game with -fwrapv, which the harnesses above can't notice,
# since they compile with it themselves (CHANGES.md, "Overflowing math matches the PC game"). This runs the production
# UWP block of src/CMakeLists.txt in a small project, and the same block with each piece of it changed, which must lose
# the flag; the Build workflow checks the compile commands CMake writes for the real build.
add_test(NAME wrapv_flag COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/check-wrapv.py" selftest
    "${CMAKE_CXX_COMPILER}" --source "${RR_SOURCE_DIR}/src/CMakeLists.txt")
set_tests_properties(wrapv_flag PROPERTIES TIMEOUT 120)

# Image comparison tooling needs NumPy and Pillow; CI installs the pinned requirements. Without them the test is left
# out, which a run can't tell from a pass, so CI sets RR_REQUIRE_MAP_SWEEP_TESTS and a missing module stops the
# configuration instead.
option(RR_REQUIRE_MAP_SWEEP_TESTS "Fail the configuration instead of leaving out the map sweep's Python tests" OFF)
execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import numpy; import PIL"
    RESULT_VARIABLE map_sweep_python ERROR_VARIABLE map_sweep_python_error)
if(map_sweep_python EQUAL 0)
    add_test(NAME map_sweep COMMAND "${Python3_EXECUTABLE}" -m unittest discover
        -s "${CMAKE_CURRENT_SOURCE_DIR}/map-sweep" -p "test_*.py")
elseif(RR_REQUIRE_MAP_SWEEP_TESTS)
    message(FATAL_ERROR "The map sweep's Python tests need NumPy and Pillow, and ${Python3_EXECUTABLE} can't import "
        "them: pip install -r tests/map-sweep/requirements.txt\n${map_sweep_python_error}")
else()
    message(STATUS "Map sweep Python tests disabled: install tests/map-sweep/requirements.txt")
endif()

regression(render_plane_verts render_plane_verts HWRENDER)
foreach(control wrong_t nonpow_multiply no_flatref no_slope)
    regression(render_plane_verts_${control} render_plane_verts_${control} HWRENDER)
    set_tests_properties(render_plane_verts_${control} PROPERTIES WILL_FAIL TRUE)
endforeach()
# Deliberately broken branches can leave an invariant unused in controls.
foreach(variant render_plane_verts render_plane_verts_wrong_t render_plane_verts_nonpow_multiply render_plane_verts_no_flatref render_plane_verts_no_slope)
    target_compile_options(${variant} PRIVATE -Wno-unused-parameter)
endforeach()

# Exercise the engine compiler's contraction mode, including real FMA hardware.
regression(render_plane_verts_contract render_plane_verts HWRENDER)
regression(render_plane_verts_contract_unsafe render_plane_verts_contract_unsafe HWRENDER)
set_tests_properties(render_plane_verts_contract_unsafe PROPERTIES WILL_FAIL TRUE)
set_tests_properties(render_plane_verts_contract render_plane_verts_contract_unsafe PROPERTIES SKIP_RETURN_CODE 77)
target_compile_options(render_plane_verts_contract PRIVATE -ffp-contract=on)
target_compile_options(render_plane_verts_contract_unsafe PRIVATE -ffp-contract=on)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    target_compile_options(render_plane_verts_contract PRIVATE -mfma)
    target_compile_definitions(render_plane_verts_contract PRIVATE RR_TEST_FMA)
    target_compile_options(render_plane_verts_contract_unsafe PRIVATE -mfma)
    target_compile_definitions(render_plane_verts_contract_unsafe PRIVATE RR_TEST_FMA)
endif()

regression(blended_texture_fast blended_texture_fast HWRENDER)
foreach(control bad_hitlag_key wrong_gradient wrong_rainbow)
    regression(blended_texture_fast_${control} blended_texture_fast_${control} HWRENDER)
    set_tests_properties(blended_texture_fast_${control} PROPERTIES WILL_FAIL TRUE)
endforeach()
# The intentionally broken rainbow read leaves its populated LUT unread.
foreach(variant blended_texture_fast blended_texture_fast_bad_hitlag_key blended_texture_fast_wrong_gradient blended_texture_fast_wrong_rainbow)
    target_compile_options(${variant} PRIVATE -Wno-unused-but-set-variable)
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${RR_SOURCE_DIR}/src/k_color.c" "${RR_SOURCE_DIR}/src/hardware/hw_md2.c")
