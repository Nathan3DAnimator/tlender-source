cmake_minimum_required(VERSION 3.24)
# The app's version: VERSION holds the last packaged build (tools/make_dist.ps1 adds 0.01 before each package)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" TLENDER_VERSION_STRING LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
project(Tlender VERSION ${TLENDER_VERSION_STRING} LANGUAGES C CXX)
# The packages carry no path of the build machine (tools/make_dist.ps1 turns this on; the APK always): __FILE__ (the
# imgui asserts, crashlog.c, which keeps only the file's name) names the sources from the repository's root
# ("\tlender\src\x.c"; MSVC's /pathmap would need /experimental:deterministic, so /d1trimfile, which trims __FILE__;
# the full .pdb keeps the real paths and stays out of the package), and the executables name their .pdb without a
# folder (/PDBALTPATH). clang (the APK): -ffile-prefix-map, which covers __FILE__ and the debug info.
get_filename_component(TL_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
if(ANDROID)
    set(tl_clean_paths_default ON)
else()
    set(tl_clean_paths_default OFF)
endif()
option(TL_DIST_CLEAN_PATHS "no build-machine path in the binaries (the packages)" ${tl_clean_paths_default})
if(TL_DIST_CLEAN_PATHS)
    if(MSVC)
        file(TO_NATIVE_PATH "${TL_REPO_ROOT}" tl_root_native)
        add_compile_options("/d1trimfile:${tl_root_native}") # no trailing backslash: it would escape a quote
        # /PDBALTPATH: at the end of this file, per target (the VS generator escapes a %_PDB% into %%%_PDB%%%)
    else()
        add_compile_options("-ffile-prefix-map=${TL_REPO_ROOT}=." "-fdebug-prefix-map=${TL_REPO_ROOT}=.")
    endif()
endif()
# Ninja + MSVC through a compiler cache (tools/build.ps1): Ninja learns each file's headers from the lines of cl's
# /showIncludes, matched by their prefix. The cache's server runs cl without a console, so cl writes the prefix in the
# OEM code page and the cache turns its non-ASCII letters into U+FFFD ("Observação" comes out "Observa�"), while
# CMake detected it in UTF-8: Ninja saw no header and a changed .h rebuilt nothing. The prefix is taken here from a
# compile through the launcher itself, byte for byte as Ninja will see it.
if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja" AND CMAKE_C_COMPILER_LAUNCHER)
    set(si_dir ${CMAKE_BINARY_DIR}/tl_showincludes)
    file(WRITE ${si_dir}/tl_si.h "\n")
    file(WRITE ${si_dir}/tl_si.c "#include \"tl_si.h\"\nint tl_si;\n")
    execute_process(COMMAND ${CMAKE_C_COMPILER_LAUNCHER} ${CMAKE_C_COMPILER} /nologo /showIncludes /c tl_si.c /Fotl_si.obj
                    WORKING_DIRECTORY ${si_dir} OUTPUT_FILE ${si_dir}/out.txt ERROR_FILE ${si_dir}/err.txt)
    file(READ ${si_dir}/out.txt si_out)
    # The line of tl_si.h, without its path: the cache may answer with the output of the same compile in another
    # folder (another worktree), so the line holds that folder and not this one (seen: #deps 0 in a new worktree).
    # (FIND and SUBSTRING only: the regex commands turn the U+FFFD of the prefix into '?')
    string(FIND "${si_out}" "tl_si.h" si_at REVERSE)
    set(si_prefix "")
    if(si_at GREATER 0)
        string(SUBSTRING "${si_out}" 0 ${si_at} si_head)
        string(FIND "${si_head}" "\n" si_nl REVERSE)
        math(EXPR si_nl "${si_nl} + 1")
        string(SUBSTRING "${si_head}" ${si_nl} -1 si_line)
        string(FIND "${si_line}" ":\\" si_drive) # the path's drive letter is the character before
        if(si_drive GREATER 1)
            math(EXPR si_drive "${si_drive} - 1")
            string(SUBSTRING "${si_line}" 0 ${si_drive} si_prefix)
        endif()
    endif()
    if(NOT si_prefix STREQUAL "")
        string(REGEX REPLACE " +$" " " si_prefix "${si_prefix}") # cl indents nested includes after the prefix
        set(CMAKE_CL_SHOWINCLUDES_PREFIX "${si_prefix}")
    else()
        message(WARNING "showIncludes: prefixo não encontrado; um .h mudado pode não recompilar quem o inclui")
    endif()
endif()
# A beta build (tools/make_dist.ps1 -Beta, in its own build folder) shows its own label, e.g. 0.17_b; VERSION stays the last release
set(TLENDER_VERSION_LABEL "" CACHE STRING "the version the app shows, when not VERSION (a beta: 0.17_b)")
if(TLENDER_VERSION_LABEL)
    set(TLENDER_VERSION_SHOWN "${TLENDER_VERSION_LABEL}")
else()
    set(TLENDER_VERSION_SHOWN "${TLENDER_VERSION_STRING}")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)

find_package(Vulkan REQUIRED COMPONENTS glslc)

# --- GLFW (window and input) -------------------------------------------------
# Android (Tlender Mobile, android/README.md): the same API over the NDK's native_app_glue (android/glfw_android.c): the
# touch screen, the pen, a keyboard and a mouse reach the app as GLFW's mouse and keys plus the touch gestures.
if(ANDROID)
    add_library(glfw STATIC ${CMAKE_CURRENT_SOURCE_DIR}/android/glfw_android.c
        ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
    target_include_directories(glfw PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/external/glfw/include
        ${ANDROID_NDK}/sources/android/native_app_glue PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(glfw PUBLIC android log Vulkan::Vulkan)
    target_compile_definitions(glfw PUBLIC GLFW_INCLUDE_NONE) # no OpenGL headers on Android
else()
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(external/glfw EXCLUDE_FROM_ALL)
endif()
# The app: an executable on the PC, the shared library NativeActivity loads (libtlender.so) on Android
macro(tl_add_app NAME)
    if(ANDROID)
        add_library(${NAME} SHARED ${ARGN})
    else()
        add_executable(${NAME} ${ARGN})
    endif()
endmacro()

# --- cimgui (C API for Dear ImGui) with the GLFW and Vulkan backends --------
set(CIMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/cimgui)
add_library(cimgui STATIC
    ${CIMGUI_DIR}/cimgui.cpp
    ${CIMGUI_DIR}/cimgui_impl.cpp
    ${CIMGUI_DIR}/imgui/imgui.cpp
    ${CIMGUI_DIR}/imgui/imgui_draw.cpp
    ${CIMGUI_DIR}/imgui/imgui_tables.cpp
    ${CIMGUI_DIR}/imgui/imgui_widgets.cpp
    ${CIMGUI_DIR}/imgui/imgui_demo.cpp
    ${CIMGUI_DIR}/imgui/backends/imgui_impl_glfw.cpp
    ${CIMGUI_DIR}/imgui/backends/imgui_impl_vulkan.cpp
)
target_include_directories(cimgui PUBLIC ${CIMGUI_DIR} PRIVATE ${CIMGUI_DIR}/imgui ${CIMGUI_DIR}/imgui/backends)
target_compile_definitions(cimgui
    PUBLIC  CIMGUI_USE_GLFW CIMGUI_USE_VULKAN CIMGUI_NO_EXPORT IMGUI_DISABLE_OBSOLETE_FUNCTIONS=1
    PRIVATE "IMGUI_USER_CONFIG=\"../cimconfig.h\"" "IMGUI_IMPL_API=extern \"C\"")
if(ANDROID)
    target_compile_definitions(cimgui PRIVATE IMGUI_IMPL_GLFW_DISABLE_X11 IMGUI_IMPL_GLFW_DISABLE_WAYLAND)
endif()
target_link_libraries(cimgui PUBLIC glfw Vulkan::Vulkan)

# --- Shaders: GLSL -> SPIR-V embedded as C arrays ----------------------------
set(SHADER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT_DIR})
set(SHADER_OUTPUTS)
foreach(SHADER mesh.vert mesh.frag line.vert line.frag edit.vert edit.frag wpaint.vert wpaint.frag tex.vert tex.frag tex_udim.frag skin.comp proxy.vert proxy.frag shade.frag id.frag geom.frag depth.frag fullscreen.vert comp.frag world.frag image.frag sculpt.vert sculpt.frag sculpt_shade.frag hair.vert hair.frag hair_inst.vert texpaint.frag refimage.vert refimage.frag dof.comp splat.vert splat.frag gpencil.vert gpencil.frag gpencil_composite.vert gpencil_composite.frag)
    set(OUT ${SHADER_OUT_DIR}/${SHADER}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${SHADER}
        DEPENDS ${SHADER_SRC_DIR}/${SHADER} ${SHADER_SRC_DIR}/view.glsl
        COMMENT "glslc ${SHADER}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The viewport's depth of field with the window's MSAA (renderer_dof.c): dof.comp reading the multisampled depth
set(OUT ${SHADER_OUT_DIR}/dof_ms.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -DDOF_MS -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/dof.comp
    DEPENDS ${SHADER_SRC_DIR}/dof.comp
    COMMENT "glslc dof.comp (MSAA)")
list(APPEND SHADER_OUTPUTS ${OUT})
# Particles: the simulation (the shared particle kernel, src/kernel/particle_kernel.h) and the viewport display (two
# vertex shaders: the instanced mesh has vertex input, the other modes read only the particle buffers).
set(OUT ${SHADER_OUT_DIR}/particles.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/particles.comp
    DEPENDS ${SHADER_SRC_DIR}/particles.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/particle_kernel.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_random.h
    COMMENT "glslc particles.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
set(OUT ${SHADER_OUT_DIR}/particles_contact.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/particles_contact.comp
    DEPENDS ${SHADER_SRC_DIR}/particles_contact.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/particle_kernel.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/particle_contact.h ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_random.h
    COMMENT "glslc particles_contact.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# Fire and smoke: the gas solver (shaders/smoke.comp, velocity in 16 or 32 bits), using the particles' noise and fields
foreach(SMV 16 32)
    set(OUT ${SHADER_OUT_DIR}/smoke${SMV}.comp.inc)
    if(SMV STREQUAL "32")
        set(SMDEF -DVEL32)
    else()
        set(SMDEF)
    endif()
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src ${SMDEF} -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/smoke.comp
        DEPENDS ${SHADER_SRC_DIR}/smoke.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/particle_kernel.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_random.h
        COMMENT "glslc smoke.comp (velocity ${SMV} bits)")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# Volume objects in the viewport (renderer_volume.c): the box ray marched
foreach(VSH volume_view.vert volume_view.frag)
    set(OUT ${SHADER_OUT_DIR}/${VSH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${VSH}
        DEPENDS ${SHADER_SRC_DIR}/${VSH} ${SHADER_SRC_DIR}/volume_view.glsl
        COMMENT "glslc ${VSH}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
foreach(PSH particles_draw.vert particles_draw.frag granular_draw.vert granular_draw.frag)
    set(OUT ${SHADER_OUT_DIR}/${PSH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${PSH}
        DEPENDS ${SHADER_SRC_DIR}/${PSH}
        COMMENT "glslc ${PSH}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
set(OUT ${SHADER_OUT_DIR}/particles_inst.vert.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -DINSTANCED -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/particles_draw.vert
    DEPENDS ${SHADER_SRC_DIR}/particles_draw.vert
    COMMENT "glslc particles_draw.vert (instanced)")
list(APPEND SHADER_OUTPUTS ${OUT})
# The liquid solver's compute shaders (src/liquid_gpu.c; shaders/liquid_common.glsl shared)
foreach(LSH liquid.comp liquid_p2g.comp liquid_scan.comp liquid_surf.comp liquid_ww.comp liquid_point.vert liquid_point.frag)
    set(OUT ${SHADER_OUT_DIR}/${LSH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${LSH}
        DEPENDS ${SHADER_SRC_DIR}/${LSH} ${SHADER_SRC_DIR}/liquid_common.glsl
        COMMENT "glslc ${LSH}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# Grass fields in the viewport (src/grass_gpu.c): the blades from the shared kernel src/grass_kernel.h (also in
# grass.c and grass_render.c), the fragment shader with the view's lighting (view.glsl)
foreach(GSH grass.vert grass.frag)
    set(OUT ${SHADER_OUT_DIR}/${GSH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${GSH}
        DEPENDS ${SHADER_SRC_DIR}/${GSH} ${SHADER_SRC_DIR}/view.glsl ${CMAKE_CURRENT_SOURCE_DIR}/src/grass_kernel.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h
        COMMENT "glslc ${GSH}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# Crowds in the viewport (src/crowd_gpu.c): the agents blended from their types' pose caches, the view's lighting
foreach(CSH crowd.vert crowd.frag crowd_imp.vert crowd_imp.frag)
    set(OUT ${SHADER_OUT_DIR}/${CSH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${CSH}
        DEPENDS ${SHADER_SRC_DIR}/${CSH} ${SHADER_SRC_DIR}/view.glsl
        COMMENT "glslc ${CSH}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The rain in the viewport (src/rain_gpu.c): drops, splashes and drips from a hash
foreach(RSH rain.vert rain.frag)
    set(OUT ${SHADER_OUT_DIR}/${RSH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${RSH}
        DEPENDS ${SHADER_SRC_DIR}/${RSH} ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/particle_kernel.h
        COMMENT "glslc ${RSH}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# Deformable terrain: the MLS-MPM solver (the kernel shared with the CPU: src/kernel/granular_kernel.h)
set(OUT ${SHADER_OUT_DIR}/granular.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/granular.comp
    DEPENDS ${SHADER_SRC_DIR}/granular.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/granular_kernel.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h
    COMMENT "glslc granular.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# Ray query shaders need SPIR-V 1.4+ (Vulkan 1.2 environment). They include the shared kernel (src/kernel).
file(GLOB KERNEL_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/*.h)
# The hair compute shader shares src/hair_gen.h with hair.c (the CPU strands)
set(OUT ${SHADER_OUT_DIR}/hair.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/hair.comp
    DEPENDS ${SHADER_SRC_DIR}/hair.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/hair_gen.h ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h
    COMMENT "glslc hair.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# The Real-Time engine's hair ribbons (hair_gpu.c: hair_rt_record)
set(OUT ${SHADER_OUT_DIR}/hair_ribbon.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/hair_ribbon.comp
    DEPENDS ${SHADER_SRC_DIR}/hair_ribbon.comp
    COMMENT "glslc hair_ribbon.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# The realistic hair solver (the kernel shared with the CPU reference: src/hair_sim_kernel.h)
set(OUT ${SHADER_OUT_DIR}/hair_sim.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/hair_sim.comp
    DEPENDS ${SHADER_SRC_DIR}/hair_sim.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/hair_sim_kernel.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/hair_sim_kernel_layout.h ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/particle_kernel.h
    COMMENT "glslc hair_sim.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# The mesh maps' occlusion / thickness rays (ray query)
set(OUT ${SHADER_OUT_DIR}/meshmaps_rays.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc --target-env=vulkan1.2 -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/meshmaps_rays.comp
    DEPENDS ${SHADER_SRC_DIR}/meshmaps_rays.comp
    COMMENT "glslc meshmaps_rays.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# The texturing's layer stack on the GPU shares src/kernel/texpaint_kernel.h with texcomp.c (the CPU composite)
set(OUT ${SHADER_OUT_DIR}/texcomp.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/texcomp.comp
    DEPENDS ${SHADER_SRC_DIR}/texcomp.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/texpaint_kernel.h ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h
    COMMENT "glslc texcomp.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# The Texture Graph on the GPU (src/texgraph_gpu.c): texgen's noise and patterns (src/kernel/texgen_kernel.h), the box
# blur and the Poisson solve of Height from normal
foreach(TGSH texgraph.comp texgraph_box.comp texgraph_poisson.comp)
    set(OUT ${SHADER_OUT_DIR}/${TGSH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${TGSH}
        DEPENDS ${SHADER_SRC_DIR}/${TGSH} ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/texgen_kernel.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/texgen_impl.h ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h
        COMMENT "glslc ${TGSH}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The path tracer's modules: glslc -O0, then glslc's -O passes through spirv-opt with --compact-ids before each
# ssa-rewrite (tools/spirv_opt_pt.cfg). The node interpreter is inlined at every shading site and ssa-rewrite allocates
# about 7x the ids in use: glslc's -O passed SPIR-V's limit of 4.19 M ids (an access violation in glslc) once the
# simulation textures and the volume grids were both in. The result is the same code as glslc -O (tested).
# The first ssa-rewrite of the hair modules with nodes takes ~9x (main was at 4.08 M of the 4.19 M): --max-id-bound lets
# the passes go over the limit in between, and the --compact-ids at the end of the list brings the module under it
# (~0.13 M; spirv-val checked).
get_filename_component(TL_VULKAN_BIN "${Vulkan_GLSLC_EXECUTABLE}" DIRECTORY)
find_program(SPIRV_OPT_EXECUTABLE spirv-opt HINTS "${TL_VULKAN_BIN}" REQUIRED)
function(tl_pt_shader OUT DESC)
    string(REPLACE ";" "," TL_ARGN "${ARGN}") # the variant's -D flags, commas between them for spirv_cached.cmake
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} "-DGLSLC=${Vulkan_GLSLC_EXECUTABLE}" "-DSPIRV_OPT=${SPIRV_OPT_EXECUTABLE}"
                "-DSRC=${SHADER_SRC_DIR}/pt.comp" "-DOUT=${OUT}" "-DCFG=${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg"
                "-DARGS=--target-env=vulkan1.2,-I,${CMAKE_CURRENT_SOURCE_DIR}/src,${TL_ARGN}" "-DOPTARGS=--max-id-bound=16777215" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        DEPENDS ${SHADER_SRC_DIR}/pt.comp ${KERNEL_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/spv_to_inc.cmake ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        COMMENT "glslc + spirv-opt pt.comp (${DESC})")
endfunction()
# Path tracer variants (pt_<svm><volume>): node programs and volumes are compiled in only when a
# scene needs them, since unused code still costs registers and occupancy.
# Hair (pt_h<svm><volume>, KD_FLAG_HAIR): the hair closures and the primitives' info records in modules of their own (as a
# specialization constant the driver kept part of the unreachable code: bench-heavy 1.5% slower).
foreach(HAIR 0 1)
foreach(VARIANT 00 10 01 11)
    string(SUBSTRING ${VARIANT} 0 1 SVM)
    string(SUBSTRING ${VARIANT} 1 1 VOL)
    if(HAIR)
        set(OUT ${SHADER_OUT_DIR}/pt_h${VARIANT}.comp.inc)
    else()
        set(OUT ${SHADER_OUT_DIR}/pt_${VARIANT}.comp.inc)
    endif()
    tl_pt_shader(${OUT} "nodes ${SVM}, volumes ${VOL}, hair ${HAIR}" -DKERNEL_FEATURE_SVM=${SVM} -DKERNEL_FEATURE_VOLUME=${VOL}
                 -DKERNEL_HAIR_MODULE=${HAIR})
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
endforeach()
# Render X irradiance cache prepass (pt_cache_<svm>): its own shader, since it shades points a second way and the
# render pipeline would otherwise carry two copies of the shading code. Scenes with volumes don't use the cache.
foreach(HAIR 0 1)
foreach(SVM 0 1)
    if(HAIR)
        set(OUT ${SHADER_OUT_DIR}/pt_cache_h${SVM}.comp.inc)
    else()
        set(OUT ${SHADER_OUT_DIR}/pt_cache_${SVM}.comp.inc)
    endif()
    tl_pt_shader(${OUT} "cache prepass, nodes ${SVM}, hair ${HAIR}" -DKERNEL_FEATURE_SVM=${SVM} -DKERNEL_FEATURE_VOLUME=0
                 -DPT_CACHE_PREPASS=1 -DKERNEL_HAIR_MODULE=${HAIR})
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
endforeach()
# The real-time engine (src/rt_engine.c): its small passes, and the shading modules (rt_shade_<nodes><hair>) through
# the path tracer's spirv-opt passes (the kernel inside them).
set(RT_SHADER_DEPS ${SHADER_SRC_DIR}/rt_common.glsl ${SHADER_SRC_DIR}/rt_cache.glsl)
foreach(SHADER rt_vis.vert rt_vis.frag rt_cull.comp rt_hiz.comp rt_cache.comp rt_filter.comp rt_tsr.comp rt_post.comp rt_dyn.comp rt_dof.comp
        rt_mb.comp rt_debug.comp)
    set(OUT ${SHADER_OUT_DIR}/${SHADER}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -I ${CMAKE_CURRENT_SOURCE_DIR}/src -o ${OUT} ${SHADER_SRC_DIR}/${SHADER}
        DEPENDS ${SHADER_SRC_DIR}/${SHADER} ${RT_SHADER_DEPS} ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_types.h
        COMMENT "glslc ${SHADER}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# MegaLights (rt_shade_<nodes><hair>m, RT_ML=1) in modules of their own: its code, even unused, made the shading of
# every scene 2.5x slower in one module (registers); scenes with 9 lights or more ask for them.
foreach(ML 0 1)
foreach(HAIR 0 1)
foreach(SVM 0 1)
    if(ML)
        set(OUT ${SHADER_OUT_DIR}/rt_shade_${SVM}${HAIR}m.comp.inc)
    else()
        set(OUT ${SHADER_OUT_DIR}/rt_shade_${SVM}${HAIR}.comp.inc)
    endif()
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} "-DGLSLC=${Vulkan_GLSLC_EXECUTABLE}" "-DSPIRV_OPT=${SPIRV_OPT_EXECUTABLE}"
                "-DSRC=${SHADER_SRC_DIR}/rt_shade.comp" "-DOUT=${OUT}" "-DCFG=${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg"
                "-DARGS=--target-env=vulkan1.2,-I,${CMAKE_CURRENT_SOURCE_DIR}/src,-DKERNEL_FEATURE_SVM=${SVM},-DKERNEL_FEATURE_VOLUME=0,-DKERNEL_HAIR_MODULE=${HAIR},-DRT_ML=${ML}" "-DOPTARGS=" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        DEPENDS ${SHADER_SRC_DIR}/rt_shade.comp ${RT_SHADER_DEPS} ${KERNEL_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/spv_to_inc.cmake ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        COMMENT "glslc + spirv-opt rt_shade.comp (nodes ${SVM}, hair ${HAIR}, MegaLights ${ML})")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
endforeach()
endforeach()
# The real-time engine's volumetrics (src/rt_vol.c): rt_vol_<nodes>, the kernel inside (the media of the volume objects
# by their node programs in rt_vol_1), through the path tracer's spirv-opt passes.
foreach(SVM 0 1)
    set(OUT ${SHADER_OUT_DIR}/rt_vol_${SVM}.comp.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} "-DGLSLC=${Vulkan_GLSLC_EXECUTABLE}" "-DSPIRV_OPT=${SPIRV_OPT_EXECUTABLE}"
                "-DSRC=${SHADER_SRC_DIR}/rt_vol.comp" "-DOUT=${OUT}" "-DCFG=${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg"
                "-DARGS=--target-env=vulkan1.2,-I,${CMAKE_CURRENT_SOURCE_DIR}/src,-DKERNEL_FEATURE_SVM=${SVM}" "-DOPTARGS=" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        DEPENDS ${SHADER_SRC_DIR}/rt_vol.comp ${RT_SHADER_DEPS} ${KERNEL_HEADERS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/spv_to_inc.cmake ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        COMMENT "glslc + spirv-opt rt_vol.comp (nodes ${SVM})")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# Material Preview (src/renderer_matpreview.c): the vertex shader, and the fragment modules (matpreview_<hair>: the
# material's node program, the kernel inside) through the path tracer's spirv-opt passes.
set(OUT ${SHADER_OUT_DIR}/matpreview.vert.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/matpreview.vert
    DEPENDS ${SHADER_SRC_DIR}/matpreview.vert
    COMMENT "glslc matpreview.vert")
list(APPEND SHADER_OUTPUTS ${OUT})
foreach(HAIR 0 1)
    set(OUT ${SHADER_OUT_DIR}/matpreview_${HAIR}.frag.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} "-DGLSLC=${Vulkan_GLSLC_EXECUTABLE}" "-DSPIRV_OPT=${SPIRV_OPT_EXECUTABLE}"
                "-DSRC=${SHADER_SRC_DIR}/matpreview.frag" "-DOUT=${OUT}" "-DCFG=${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg"
                "-DARGS=--target-env=vulkan1.2,-I,${CMAKE_CURRENT_SOURCE_DIR}/src,-DKERNEL_HAIR_MODULE=${HAIR}" "-DOPTARGS=--max-id-bound=16777215" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        DEPENDS ${SHADER_SRC_DIR}/matpreview.frag ${SHADER_SRC_DIR}/view.glsl ${KERNEL_HEADERS}
                ${CMAKE_CURRENT_SOURCE_DIR}/src/matpreview_kernel.h ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_opt_pt.cfg
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/spv_to_inc.cmake ${CMAKE_CURRENT_SOURCE_DIR}/tools/spirv_cached.cmake
        COMMENT "glslc + spirv-opt matpreview.frag (hair ${HAIR})")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The manual (docs/manual_<lang>.md), embedded as NUL-terminated byte arrays for src/docs.c.
foreach(LANG pt en es)
    set(IN ${CMAKE_CURRENT_SOURCE_DIR}/docs/manual_${LANG}.md)
    set(OUT ${SHADER_OUT_DIR}/manual_${LANG}.md.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -DIN=${IN} -DOUT=${OUT} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        DEPENDS ${IN} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        COMMENT "manual_${LANG}.md")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The node reference texts (docs/nodes_<lang>.md) for src/docs_nodes.c.
foreach(LANG pt en es)
    set(IN ${CMAKE_CURRENT_SOURCE_DIR}/docs/nodes_${LANG}.md)
    set(OUT ${SHADER_OUT_DIR}/nodes_${LANG}.md.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -DIN=${IN} -DOUT=${OUT} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        DEPENDS ${IN} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        COMMENT "nodes_${LANG}.md")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The .blend export templates (data/blend_templates/tpl_<version>.blend), embedded for src/blend_templates.c.
foreach(TPL 400 402 405 500 501 503)
    set(IN ${CMAKE_CURRENT_SOURCE_DIR}/data/blend_templates/tpl_${TPL}.blend)
    set(OUT ${SHADER_OUT_DIR}/tpl_${TPL}.blend.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -DIN=${IN} -DOUT=${OUT} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        DEPENDS ${IN} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        COMMENT "tpl_${TPL}.blend")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# The interface profiles (data/interface_profiles/<code>/perfil.json), embedded for src/ui_profile.c.
foreach(PROFILE blender maya unreal cinema4d houdini sfm)
    set(IN ${CMAKE_CURRENT_SOURCE_DIR}/data/interface_profiles/${PROFILE}/perfil.json)
    set(OUT ${SHADER_OUT_DIR}/profile_${PROFILE}.json.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -DIN=${IN} -DOUT=${OUT} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        DEPENDS ${IN} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        COMMENT "perfil de interface ${PROFILE}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
# MI44: the frozen menus of the Blender profile (src/ui_menus_frozen.c)
set(IN ${CMAKE_CURRENT_SOURCE_DIR}/data/interface_profiles/blender/menus.txt)
set(OUT ${SHADER_OUT_DIR}/profile_blender_menus.txt.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND ${CMAKE_COMMAND} -DIN=${IN} -DOUT=${OUT} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
    DEPENDS ${IN} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
    COMMENT "menus congelados do perfil Blender")
list(APPEND SHADER_OUTPUTS ${OUT})
# The LUTs of Blender's color management (data/colormanagement, tools/colormgmt_ref.py), for src/colormgmt.c.
set(IN ${CMAKE_CURRENT_SOURCE_DIR}/data/colormanagement/colormgmt_luts.bin)
set(OUT ${SHADER_OUT_DIR}/colormgmt_luts.bin.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND ${CMAKE_COMMAND} -DIN=${IN} -DOUT=${OUT} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
    DEPENDS ${IN} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
    COMMENT "colormgmt_luts.bin")
list(APPEND SHADER_OUTPUTS ${OUT})
# Cloth, soft bodies and ropes: the VBD solver (the shared kernel src/kernel/cloth_kernel.h)
set(OUT ${SHADER_OUT_DIR}/cloth.comp.inc)
add_custom_command(
    OUTPUT ${OUT}
    COMMAND Vulkan::glslc -I ${CMAKE_CURRENT_SOURCE_DIR}/src -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/cloth.comp
    DEPENDS ${SHADER_SRC_DIR}/cloth.comp ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/cloth_kernel.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/cloth_layout.h
            ${CMAKE_CURRENT_SOURCE_DIR}/src/kernel/kernel_compat.h
    COMMENT "glslc cloth.comp")
list(APPEND SHADER_OUTPUTS ${OUT})
# DLSS (src/dlss_view.c): the inputs from the path tracer's buffers and the display
foreach(SHADER dlss_prep.comp dlss_post.comp)
    set(OUT ${SHADER_OUT_DIR}/${SHADER}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${SHADER}
        DEPENDS ${SHADER_SRC_DIR}/${SHADER}
        COMMENT "glslc ${SHADER}")
    list(APPEND SHADER_OUTPUTS ${OUT})
endforeach()
add_custom_target(tlender_shaders DEPENDS ${SHADER_OUTPUTS})

# --- Intel Open Image Denoise (prebuilt release in external/oidn) ---------------------
set(OIDN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/oidn)
if(ANDROID) # no OIDN build for ARM Android: src/denoise.c reports the denoiser as unavailable (TL_NO_OIDN)
    add_library(oidn INTERFACE)
    target_compile_definitions(oidn INTERFACE TL_NO_OIDN)
    set(OIDN_RUNTIME)
else()
add_library(oidn SHARED IMPORTED)
set_target_properties(oidn PROPERTIES
    IMPORTED_IMPLIB ${OIDN_DIR}/lib/OpenImageDenoise.lib
    IMPORTED_LOCATION ${OIDN_DIR}/bin/OpenImageDenoise.dll
    INTERFACE_INCLUDE_DIRECTORIES ${OIDN_DIR}/include)
# Runtime files: core, CPU and CUDA devices, and TBB (HIP/SYCL devices are not needed here).
set(OIDN_RUNTIME
    ${OIDN_DIR}/bin/OpenImageDenoise.dll
    ${OIDN_DIR}/bin/OpenImageDenoise_core.dll
    ${OIDN_DIR}/bin/OpenImageDenoise_device_cpu.dll
    ${OIDN_DIR}/bin/OpenImageDenoise_device_cuda.dll
    ${OIDN_DIR}/bin/tbb12.dll)
endif()

# --- The neural networks' runtime and SAM 2 (optional): external/sam2 has the ONNX Runtime C header and the licenses;
# bin/ (not in git, tools/fetch_sam2.ps1) has onnxruntime.dll and DirectML.dll, copied into `nn` next to the
# executables (src/nn_runtime.c: the rotoscoping and the mocap), and the exported SAM 2 models, copied into `sam2`.
# Nothing is linked: the DLL is loaded at run time and everything works (says why not) without the files. The mocap
# models are not here: they are downloaded on the first use (src/mocap_models.c; tools/fetch_mocap_models.ps1).
set(SAM2_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/sam2)
file(GLOB NN_RUNTIME ${SAM2_DIR}/bin/*.dll)
file(GLOB SAM2_RUNTIME ${SAM2_DIR}/bin/*.onnx ${SAM2_DIR}/bin/sam2_*.bin ${SAM2_DIR}/bin/sam2_*.txt)
if(SAM2_RUNTIME)
    message(STATUS "SAM 2: runtime and models found (${SAM2_DIR}/bin)")
else()
    message(STATUS "SAM 2: no files in ${SAM2_DIR}/bin (the rotoscoping uses its own path; tools/fetch_sam2.ps1)")
endif()

# --- NVIDIA DLSS (optional): the official NGX SDK in external/dlss (include/, lib/x64/nvsdk_ngx_d.lib, bin/ with the
# model DLLs, which go next to the executables and into the package). Without it src/dlss.c reports DLSS as unavailable.
set(DLSS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/external/dlss)
add_library(tl_dlss INTERFACE)
set(DLSS_RUNTIME)
if(WIN32 AND EXISTS ${DLSS_DIR}/include/nvsdk_ngx_vk.h AND EXISTS ${DLSS_DIR}/lib/x64/nvsdk_ngx_d.lib)
    target_include_directories(tl_dlss INTERFACE ${DLSS_DIR}/include)
    target_compile_definitions(tl_dlss INTERFACE TL_HAVE_NGX)
    target_link_libraries(tl_dlss INTERFACE ${DLSS_DIR}/lib/x64/nvsdk_ngx_d.lib)
    file(GLOB DLSS_RUNTIME ${DLSS_DIR}/bin/nvngx_dlss*.dll)
    message(STATUS "DLSS: NGX SDK found (${DLSS_DIR})")
else()
    message(STATUS "DLSS: no NGX SDK in ${DLSS_DIR} (built without DLSS)")
endif()

# --- SPIRV-Tools' optimizer (the Vulkan SDK's static libraries): src/spirv_spec.c specializes the path tracer's modules
# before the driver compiles them. C++ libraries: MSVC's linker brings in their runtime.
add_library(tl_spirv_tools INTERFACE)
if(ANDROID) # not specialized on Android (src/spirv_spec.c, TL_NO_SPIRV_OPT): the driver compiles the modules as they are
    target_compile_definitions(tl_spirv_tools INTERFACE TL_NO_SPIRV_OPT)
else()
get_filename_component(TL_VULKAN_LIB_DIR "${Vulkan_LIBRARY}" DIRECTORY)
find_library(TL_SPIRV_OPT_LIB SPIRV-Tools-opt HINTS ${TL_VULKAN_LIB_DIR} REQUIRED)
find_library(TL_SPIRV_TOOLS_LIB SPIRV-Tools HINTS ${TL_VULKAN_LIB_DIR} REQUIRED)
find_library(TL_SPIRV_OPT_LIB_D SPIRV-Tools-optd HINTS ${TL_VULKAN_LIB_DIR})
find_library(TL_SPIRV_TOOLS_LIB_D SPIRV-Toolsd HINTS ${TL_VULKAN_LIB_DIR})
if(MSVC)
    target_link_options(tl_spirv_tools INTERFACE /IGNORE:4099) # the SDK ships no PDBs for them
endif()
if(TL_SPIRV_OPT_LIB_D AND TL_SPIRV_TOOLS_LIB_D)
    target_link_libraries(tl_spirv_tools INTERFACE $<$<CONFIG:Debug>:${TL_SPIRV_OPT_LIB_D}> $<$<CONFIG:Debug>:${TL_SPIRV_TOOLS_LIB_D}>
                          $<$<NOT:$<CONFIG:Debug>>:${TL_SPIRV_OPT_LIB}> $<$<NOT:$<CONFIG:Debug>>:${TL_SPIRV_TOOLS_LIB}>)
else()
    target_link_libraries(tl_spirv_tools INTERFACE ${TL_SPIRV_OPT_LIB} ${TL_SPIRV_TOOLS_LIB})
endif()
endif()

# --- Tlender -------------------------------------------------------------------
tl_add_app(tlender
    src/main.c
    src/anim.c
    src/animprop.c
    src/ui_animprop.c
    src/anim_mirror.c
    src/animtools.c
    src/anim_space.c
    src/posethumb.c
    src/app_animtl.c
    src/anim_ui.c
    src/app_animspace.c
    src/ui_anim_timeline.c
    src/playblast.c
    src/armature_mirror.c
    src/app_mirror.c
    src/ui_mirror.c
    src/app_io.c
    src/app_clipboard.c
    src/ui_io.c
    src/app_output.c
    src/app_compositor.c
    src/app_simnodes.c
    src/ui_simnodes.c
    src/ui_output.c
    src/ui_motion.c
    src/ui_particles.c
    src/app_sim.c
    src/app_video.c
    src/ui_video.c
    src/app_sim_registry.c
    src/app_smoke.c
    src/ui_sim.c
    src/ui_rigidbody.c
    src/ui_granular.c
    src/granular_draw.c
    src/ui_grass.c
    src/ui_burn.c
    src/grass_gpu.c
    src/rain_gpu.c
    src/ui_sky.c
    src/ui_world.c
    src/app_destruction.c
    src/ui_destruction.c
    src/io_formats.c
    src/io_common.c
    # FBX (io_fbx*.c)
    src/io_fbx.c
    src/io_fbx_zlib.c
    src/io_fbx_read.c
    src/io_fbx_write.c
    src/io_fbx_import.c
    src/io_fbx_export.c
    # glTF (io_gltf*.c; the JSON reader/writer and the JPEG decoder of the textures)
    src/io_gltf.c
    src/io_gltf_import.c
    src/io_gltf_export.c
    src/io_gltf_vrm.c
    src/io_json.c
    src/image_jpeg.c
    # Render output: view transforms, image writers, video (colormgmt.c, imageout*.c, videoout.c)
    src/colormgmt.c
    src/imageout.c
    src/imageout_exr.c
    src/imageout_piz.c
    src/imageout_jp2.c
    src/imageout_webp.c
    src/image_jpeg_enc.c
    src/videoout.c
    # Audio and the sequencer (audio*.c, sequencer.c)
    src/audio.c
    src/lipsync.c
    src/audio_mf.c
    src/audio_mix.c
    src/audio_device.c
    src/sequencer.c
    src/sequencer_io.c
    src/seq_render.c
    src/video_in.c
    src/refimage.c
    src/refimage_scene.c
    # Motion tracking: clips, trackers, camera solver, reconstruction (movieclip*.c, track_*.c)
    src/movieclip.c
    src/movieclip_cache.c
    src/track_klt.c
    src/track_detect.c
    src/track_dense.c
    src/artake.c
    src/track_ba.c
    src/track_solve.c
    src/track_scene.c
    src/track_recon.c
    src/track_light.c
    src/artake_scene.c
    src/render_layers.c
    src/cryptomatte.c
    src/deep_exr.c
    src/app_crypto.c
    src/clip_io.c
    # Rotoscoping: masks, planar tracking, automatic roto (mask*.c, roto_*.c)
    src/mask.c
    src/mask_raster.c
    src/mask_io.c
    src/keyplane.c
    src/key_pbr.c
    src/roto_track.c
    src/roto_auto.c
    src/roto_sam.c
    src/roto_matte.c
    src/roto_cutout.c
    src/nn_runtime.c
    # USD (io_usd*.c)
    src/io_usd.c
    src/io_usd_data.c
    src/io_usd_text.c
    src/io_usd_crate.c
    src/io_usd_import.c
    src/io_usd_export.c
    # Alembic (io_abc*.c)
    src/io_abc.c
    src/io_abc_ogawa.c
    src/io_abc_import.c
    src/io_abc_cache.c
    src/io_abc_export.c
    src/ui_abc.c
    # OBJ, PLY, STL (io_obj*.c, io_ply*.c, io_stl*.c)
    src/io_obj.c
    src/io_obj_export.c
    src/io_obj_mtl.c
    src/io_obj_util.c
    src/io_ply.c
    src/io_stl.c
    src/io_vdb.c
    src/io_realscan.c
    src/io_rasset.c
    src/tlend_engine.c
    src/io_aejsx.c
    src/io_otio.c
    src/action.c
    src/anim_channels.c
    src/clipboard.c
    src/duplicate.c
    src/animgraph.c
    src/armature.c
    src/armature_rig.c
    src/rig.c
    src/pose_interp.c
    src/shots.c
    src/takes.c
    src/episode.c
    src/rig_eval.c
    src/scene_eval.c
    src/script.c
    src/recovery.c
    src/health.c
    src/cli.c
    src/text_doc.c
    src/console_log.c
    src/py_syntax.c
    src/ik_solver.c
    src/rig_euler.c
    src/picker.c
    src/picker_sil.c
    src/rig_expr.c
    src/rig_animprop.c
    src/num_expr.c
    src/numinput.c
    src/armature_bbone.c
    src/bone_shape.c
    src/skin.c
    src/rig_check.c
    src/autorig.c
    src/mech_rig.c
    src/autorig_tools.c
    src/rig_panel.c
    src/face_rig.c
    src/wpaint.c
    src/vpaint.c
    src/app.c
    src/app_anim.c
    src/app_playcache.c
    src/app_skin.c
    src/ui_skin.c
    src/app_poseinterp.c
    src/ui_poseinterp.c
    src/app_lipsync.c
    src/ui_lipsync.c
    src/app_shots.c
    src/app_shots_launch.c
    src/app_takes.c
    src/ui_takes.c
    src/app_text3d.c
    src/app_geonodes.c
    src/ui_geonodes.c
    src/ui_spreadsheet.c
    src/ui_menus_frozen.c
    src/ui_episode.c
    src/ui_shots.c
    src/app_bbone.c
    src/app_curve.c
    src/app_hair.c
    src/app_gpencil.c
    src/ui_gpencil.c
    src/ui_hair.c
    src/app_modifiers.c
    src/app_autorig.c
    src/ui_autorig.c
    src/ui_rigpanel.c
    src/ui_face.c
    src/app_face.c
    src/input.c
    src/vkctx.c
    src/renderer.c
    src/renderer_overlay.c
    src/renderer_matpreview.c
    src/renderer_dof.c
    src/renderer_camera.c
    src/overlay.c
    src/studiolight.c
    src/ui_overlays.c
    src/renderer_particles.c
    src/renderer_volume.c
    src/ui_smoke.c
    src/particles_gpu.c
    src/viewtex.c
    src/imagelib.c
    # Assets (asset*.c: packs, the library index and search, the types; platform_files.c)
    src/asset_pack.c
    src/asset.c
    src/asset_query.c
    src/asset_types.c
    src/asset_builtin.c
    src/platform_files.c
    src/viewtex_gpu.c
    src/mesh.c
    src/skin_layers.c
    src/skin_voxel.c
    src/mesh_attr.c
    src/shapekey.c
    src/mesh_wnormal.c
    src/mesh_pointiness.c
    src/mesh_partial.c
    src/sculpt.c
    src/sculpt_layers.c
    src/lookdev.c
    src/sculpt_brush.c
    src/sculpt_tools.c
    src/sculpt_dyntopo.c
    src/sculpt_remesh.c
    src/sculpt_multires.c
    src/sculpt_io.c
    src/mesh_undo.c
    src/undo_guard.c
    src/curve.c
    src/text3d.c
    src/loft.c
    src/mod_splinewrap.c
    src/geometry.c
    src/geonodes.c
    src/geonodes_eval.c
    src/geowrangle.c
    src/geonodes_mesh.c
    src/spreadsheet.c
    src/particles.c
    src/physics.c
    # Simulations of the physics wave: registry and exchange contract (sim*.c, volume_grid.c, vdb*.c, rigidbody*.c)
    src/sim.c
    src/sim_registry.c
    src/volume_grid.c
    src/vdb.c
    src/smoke_settings.c
    src/smoke_solver.c
    src/smoke_emit.c
    src/smoke_gpu.c
    src/smoke_sim.c
    src/bake_writer.c
    src/volume_object.c
    src/gpencil.c
    src/gpencil_material.c
    src/gpencil_draw.c
    src/pointer_queue.c
    src/gpencil_stroke.c
    src/gpencil_undo.c
    src/gpencil_timeline.c
    src/gpencil_ux.c
    src/gpencil_shape.c
    src/gpencil_fill.c
    src/gpencil_edit.c
    src/gpencil_interp.c
    src/gpencil_gpu.c
    src/gpencil_render.c
    src/renderer_gpencil.c
    src/render_volume.c
    src/smoke_presets.c
    src/rigidbody_data.c
    # Rigid bodies, constraints and chains: the solver (rb_*.c) and the scene side (rigidbody*.c)
    src/rigidbody.c
    src/rigidbody_ops.c
    src/rb_shape.c
    src/rb_collide.c
    src/rb_solver.c
    src/rb_wide.c
    # Destruction and foliage (fracture.c, destruction*.c, foliage*.c)
    src/fracture.c
    src/destruction.c
    src/foliage.c
    src/grass.c
    src/grass_render.c
    src/burn.c
    src/surface_layers.c
    # Sky and rain (sky*.c, rain*.c)
    src/sky.c
    src/sky_clouds.c
    src/storm.c
    src/rain.c
    src/rain_obj.c
    # Liquids (liquid*.c): the simulation type, the CPU and GPU solvers, the surface, import and export
    src/liquid.c
    src/liquid_solver.c
    src/liquid_surface.c
    src/liquid_whitewater.c
    src/liquid_io.c
    src/liquid_gpu.c
    src/gpu_pipeline_cache.c
    src/liquid_presets.c
    src/ui_liquid.c
    src/renderer_liquid.c
    src/renderer_refimage.c
    src/renderer_splat.c
    # Collections and particle collisions (collection.c, particles_collide.c)
    src/collection.c
    src/particles_collide.c
    # Camera: projection, sensor, shift, clipping, depth of field, display (camera.c)
    src/camera.c
    src/camera_view.c
    # Lighting: light settings, IES, gobos, rigs, linking, light groups (light*.c, render_light.c)
    src/light.c
    src/light_ies.c
    src/light_gobo.c
    src/light_rigs.c
    src/render_light.c
    src/render_lighttree.c
    src/volumetrics.c
    src/render_fog.c
    src/app_lighting.c
    src/ui_lighting.c
    src/app_audio.c
    src/ui_sequencer.c
    src/app_tracking.c
    src/clip_editor.c
    src/ui_keyplane.c
    src/ui_roto.c
    src/ui_cryptomatte.c
    src/app_camera.c
    src/ui_camera.c
    # Deformable terrain: sand, earth, mud, snow (granular*.c)
    src/granular.c
    src/granular_mpm.c
    src/granular_collider.c
    src/granular_gpu.c
    src/granular_scene.c
    src/granular_build.c
    src/shape_spheres.c
    src/app_collections.c
    src/ui_collections.c
    src/curve_edit.c
    # Hair (hair*.c)
    src/hair.c
    src/hair_psys.c
    src/hair_bnodes.c
    src/hair_dynamics.c
    src/hair_physics.c
    src/hair_physics_gpu.c
    src/hair_scene.c
    src/hair_render.c
    src/hair_shade.c
    src/material_presets.c
    src/hair_sculpt.c
    src/hair_gpu.c
    src/vksamples.c
    src/hair_draw.c
    # Texturing (tex*.c, the Texturing workspace)
    src/texstore.c
    src/texpaint.c
    src/texgeom.c
    src/texcomp.c
    src/texbrush.c
    src/texdrop.c
    src/texpbr.c
    src/texgpu.c
    src/texio.c
    src/texexport.c
    src/texlib.c
    src/texlib_alpha.c
    src/texlib_thumbs.c
    src/texthumb.c
    src/texasset.c
    src/mesh_select.c
    src/mesh_hide.c
    src/mesh_merge.c
    src/mesh_topo.c
    src/mesh_ops_bevel.c
    src/mesh_ops_unbevel.c
    src/mesh_ops_inset.c
    src/mesh_ops_cut.c
    src/mesh_ops_topo.c
    src/mesh_ops_fill.c
    src/mesh_ops_loop.c
    src/mesh_ops_xform.c
    src/meshtool_table.c
    src/modeling_icons.c
    src/anim_icons.c
    src/edit_toolbar.c
    src/mesh_ops_select.c
    src/mesh_local.c
    src/snap.c
    src/meshmaps.c
    src/meshmaps_gpu.c
    src/texgen.c
    src/texgen_filters.c
    src/retopo.c
    src/retopo_tools.c
    src/autoretopo.c
    src/autoretopo_mesh.c
    src/uv.c
    src/uv_edit.c
    src/app_uv.c
    src/app_modeling.c
    src/app_hs.c
    src/ui_hs.c
    src/app_sculpt.c
    src/ui_sculpt.c
    src/ui_lookdev.c
    src/ui_soundbake.c
    src/app_texpaint.c
    src/ui_texpaint.c
    src/app_meshtool.c
    src/ui_meshtool.c
    src/app_mrcut.c
    src/app_retopo.c
    src/ui_retopo.c
    src/ui_modeling.c
    src/app_merge.c
    src/app_multiedit.c
    src/app_gesture.c
    src/app_isolate.c
    src/app_select.c
    src/ui_merge.c
    src/app_shapekeys.c
    src/ui_shapekeys.c
    src/ui_modifiers.c
    src/ui_mode_menus.c
    src/ui_stack.c
    src/ui_numfield.c
    src/num_limits.c
    src/ui_isolate.c
    src/ui_sidebar.c
    src/app_pick.c
    src/app_rigperf.c
    src/meshpick.c
    src/uv_editor.c
    src/image_editor.c
    src/asset_browser.c
    src/app_assets.c
    src/ui_image.c
    src/scene.c
    src/object_ops.c
    src/edit.c
    src/view3d.c
    src/manip.c
    src/xform.c
    src/fileio.c
    src/blend_read.c
    src/blend_import.c
    src/blend_import_light.c
    src/blend_import_refimage.c
    src/blend_export_light.c
    src/blend_export_refimage.c
    src/blend_import_nodes.c
    src/blend_import_anim.c
    src/platform_win32.c
    src/render.c
    src/render_attr.c
    src/render_motion.c
    src/viewport_hash.c
    src/render_tables.c
    src/material.c
    src/nodes.c
    src/shgroup.c # shader node groups
    src/shgroup_flatten.c
    # The World and HDR images (world.c, image_hdr.c)
    src/world.c
    src/image_hdr.c
    src/image_read.c
    src/image_tiff.c
    src/image_dds.c
    src/image_exr.c
    src/image_webp.c
    src/image_jp2.c
    src/image_wic.c
    src/node_preview.c
    src/world_preview.c
    src/matpreview.c
    src/matchannel.c
    src/dof_view.c
    src/comp_nodes.c
    src/simnodes.c
    src/compositor.c
    src/comp_filter.c
    src/comp_glare.c
    src/comp_defocus.c
    src/comp_transform.c
    src/comp_matte.c
    src/comp_tracking.c
    src/node_wrangler.c
    src/node_layout.c
    src/node_search.c
    src/svm_compile.c
    src/render_view.c
    src/gpu_render.c
    src/spirv_spec.c
    src/pipeline_store.c
    src/dlss.c
    src/dlss_view.c
    src/dlss_rt.c
    src/rt_engine.c
    src/rt_scene.c
    src/rt_sync.c
    src/rt_dynamic.c
    src/rt_vt.c
    src/rt_vol.c
    src/rt_lod.c
    src/ui_realtime.c
    src/ui_volumetrics.c
    src/ui_dlss.c
    src/denoise.c
    src/denoise_temporal.c
    src/viewport_denoise.c
    src/image.c
    src/ui.c
    src/ui_theme.c
    src/ui_prefs.c
    src/ui_touchbar.c
    src/icons.c
    src/icons_raster.c
    src/keymap.c
    src/prefs.c
    src/theme.c
    src/interface_preset.c
    src/ui_profile.c
    src/ui_profile_blender.c
    src/cmd_alias.c
    src/view_history.c
    src/ui_strips.c
    src/ui_strips_draw.c
    src/time_slider.c
    src/ui_time_slider.c
    src/cmd_line.c
    src/ui_cmd_line.c
    src/channel_box.c
    src/ui_channel_box.c
    src/marking_menu.c
    src/ui_marking_menu.c
    src/ui_status_line.c
    src/ui_shelf.c
    src/setup_wizard.c
    src/ui_setup.c
    src/shortcut_sheet.c
    src/ui_where.c
    src/ui_save_toast.c
    src/ui_extdata.c
    src/extdata.c
    src/assetfind.c
    src/packfile.c
    src/test_log.c
    src/data_api.c
    src/op_registry.c
    src/op_scene.c
    src/ui_menus.c
    src/ui_menus_draw.c
    src/app_object_ops.c
    src/ui_theme_editor.c
    src/node_editor.c
    src/animgraph_editor.c
    src/ui_anim.c
    src/ui_rig.c
    src/ui_poselib.c
    src/ui_pick.c
    src/ui_favorites.c
    src/ui_input.c
    src/ui_expr.c
    src/ui_dragtoggle.c
    src/app_busy.c
    src/ui_clip.c
    src/ui_rigperf.c
    src/ui_script.c
    src/app_rt_prewarm.c
    src/ui_text_editor.c
    src/ui_console.c
    src/ui_rig_props.c
    src/ui_bbone.c
    src/ui_bone_relations.c
    src/ui_curve.c
    src/ui_view3d_menus.c
    src/ui_docs.c
    src/ui_docs_nodes.c
    src/ui_screen.c
    src/ui_nav.c
    src/ui_filter.c
    src/screen.c
    src/editor_menu.c
    src/workspace.c
    src/ui_drag.c
    src/ui_toolbar_layout.c
    src/type_icons.c
    src/constraint_stack.c
    src/tasks.c
    src/modifier_types.c
    src/modifier.c
    src/modifier_params.c
    src/blend_import_mods.c
    src/blend_import_rigid.c
    src/blend_import_hair.c
    src/blend_import_seq.c
    src/blend_import_clip.c
    src/modifier_eval.c
    src/mod_mesh.c
    src/mod_simple.c
    src/mod_subsurf.c
    src/mod_mask.c
    src/mod_bind.c
    src/mod_decimate.c
    src/mod_remesh.c
    src/mod_wrap.c
    src/mod_nonlinear.c
    src/mod_cluster.c
    src/mod_deltamush.c
    src/mod_wire.c
    src/mod_tension.c
    src/sound_bake.c
    src/mod_proxwrap.c
    src/deformer_ops.c
    src/lattice_object.c
    src/mode_ops.c
    src/mod_bevel.c
    src/mod_boolean.c
    src/docs.c
    src/docs_nodes.c
    src/i18n.c
    src/i18n_table.c
    src/blend_write.c
    src/blend_export.c
    src/blend_export_anim.c
    src/blend_export_mods.c
    src/blend_export_hair.c
    src/blend_export_rigid.c
    src/blend_export_clip.c
    src/blend_export_seq.c
    src/blend_templates.c
)
target_link_libraries(tlender PRIVATE oidn zstd_dec tl_dlss)
if(OIDN_RUNTIME)
    add_custom_command(TARGET tlender POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OIDN_RUNTIME} $<TARGET_FILE_DIR:tlender>)
endif()
if(DLSS_RUNTIME)
    add_custom_command(TARGET tlender POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DLSS_RUNTIME} $<TARGET_FILE_DIR:tlender>)
endif()
if(NN_RUNTIME)
    add_custom_command(TARGET tlender POST_BUILD COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:tlender>/nn
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${NN_RUNTIME} $<TARGET_FILE_DIR:tlender>/nn)
endif()
if(SAM2_RUNTIME)
    add_custom_command(TARGET tlender POST_BUILD COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:tlender>/sam2
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SAM2_RUNTIME} $<TARGET_FILE_DIR:tlender>/sam2)
endif()
add_dependencies(tlender tlender_shaders)
target_include_directories(tlender PRIVATE src ${SHADER_OUT_DIR} ${SAM2_DIR}/include)
target_link_libraries(tlender PRIVATE cimgui glfw Vulkan::Vulkan tl_spirv_tools)
target_compile_definitions(tlender PRIVATE TLENDER_VERSION="${TLENDER_VERSION_SHOWN}" _CRT_SECURE_NO_WARNINGS)
if(ANDROID)
    # Tlender Mobile: its own version line (android/VERSION, from 0.01) and the Android layer
    target_sources(tlender PRIVATE android/platform_android.c)
    target_include_directories(tlender PRIVATE android)
    target_compile_definitions(tlender PRIVATE TLENDER_MOBILE=1)
    target_link_libraries(tlender PRIVATE android log mediandk) # mediandk: the movies (video_in.c)
    # NativeActivity enters through the glue's ANativeActivity_onCreate (in the glfw library): kept by the linker
    target_link_options(tlender PRIVATE "-u" "ANativeActivity_onCreate")
endif()
if(WIN32)
    target_link_libraries(tlender PRIVATE comdlg32 mfplat mfreadwrite ole32 oleaut32)
    # A window app (no console window with it; --console opens one for debugging), still entering at main()
    set_target_properties(tlender PROPERTIES WIN32_EXECUTABLE TRUE)
    if(MSVC)
        target_link_options(tlender PRIVATE /ENTRY:mainCRTStartup)
    endif()
endif()

# --- Tests (core without UI or GPU) ----------------------------------------------
enable_testing()
add_executable(tlender_tests
    tests/test_core.c
    src/anim_ui.c
    src/app_multiedit.c
    src/app_gesture.c
    src/app_select.c
    src/anim.c
    src/animprop.c
    src/anim_mirror.c
    src/animtools.c
    src/anim_space.c
    src/posethumb.c
    src/armature_mirror.c
    src/action.c
    src/anim_channels.c
    src/clipboard.c
    src/duplicate.c
    src/animgraph.c
    src/armature.c
    src/armature_rig.c
    src/rig.c
    src/pose_interp.c
    src/shots.c
    src/takes.c
    src/episode.c
    src/rig_eval.c
    src/scene_eval.c
    src/script.c
    src/recovery.c
    src/health.c
    src/cli.c
    src/text_doc.c
    src/console_log.c
    src/py_syntax.c
    src/ik_solver.c
    src/rig_euler.c
    src/picker.c
    src/picker_sil.c
    src/rig_expr.c
    src/rig_animprop.c
    src/num_expr.c
    src/num_limits.c
    src/numinput.c
    src/armature_bbone.c
    src/bone_shape.c
    src/skin.c
    src/particles_gpu.c
    src/rig_check.c
    src/autorig.c
    src/mech_rig.c
    src/autorig_tools.c
    src/rig_panel.c
    src/face_rig.c
    src/wpaint.c
    src/vpaint.c
    src/edit.c
    src/meshpick.c
    src/image.c
    src/render.c
    src/render_attr.c
    src/render_motion.c
    src/viewport_hash.c
    src/render_tables.c
    src/material.c
    src/nodes.c
    src/shgroup.c # shader node groups
    src/shgroup_flatten.c
    # The World and HDR images (world.c, image_hdr.c)
    src/world.c
    src/image_hdr.c
    src/image_read.c
    src/image_tiff.c
    src/image_dds.c
    src/image_exr.c
    src/image_webp.c
    src/image_jp2.c
    src/image_wic.c
    src/node_preview.c
    src/world_preview.c
    src/matpreview.c
    src/matchannel.c
    src/dof_view.c
    src/comp_nodes.c
    src/simnodes.c
    src/compositor.c
    src/comp_filter.c
    src/comp_glare.c
    src/comp_defocus.c
    src/comp_transform.c
    src/comp_matte.c
    src/comp_tracking.c
    src/node_wrangler.c
    src/node_layout.c
    src/node_search.c
    src/svm_compile.c
    src/gpu_render.c
    src/spirv_spec.c
    src/pipeline_store.c
    src/dlss.c
    src/dlss_view.c
    src/dlss_rt.c
    src/rt_engine.c
    src/rt_scene.c
    src/rt_sync.c
    src/rt_dynamic.c
    src/rt_vt.c
    src/rt_vol.c
    src/rt_lod.c
    src/denoise.c
    src/denoise_temporal.c
    src/viewport_denoise.c
    src/mesh.c
    src/skin_layers.c
    src/skin_voxel.c
    src/mesh_attr.c
    src/shapekey.c
    src/mesh_wnormal.c
    src/mesh_pointiness.c
    src/mesh_partial.c
    src/sculpt.c
    src/sculpt_layers.c
    src/lookdev.c
    src/sculpt_brush.c
    src/sculpt_tools.c
    src/sculpt_dyntopo.c
    src/sculpt_remesh.c
    src/sculpt_multires.c
    src/sculpt_io.c
    src/mesh_undo.c
    src/undo_guard.c
    src/curve.c
    src/text3d.c
    src/loft.c
    src/mod_splinewrap.c
    src/geometry.c
    src/geonodes.c
    src/geonodes_eval.c
    src/geowrangle.c
    src/geonodes_mesh.c
    src/spreadsheet.c
    src/particles.c
    src/physics.c
    # Simulations of the physics wave: registry and exchange contract (sim*.c, volume_grid.c, vdb*.c, rigidbody*.c)
    src/sim.c
    src/sim_registry.c
    src/volume_grid.c
    src/vdb.c
    src/smoke_settings.c
    src/smoke_solver.c
    src/smoke_emit.c
    src/smoke_gpu.c
    src/smoke_sim.c
    src/bake_writer.c
    src/volume_object.c
    src/gpencil.c
    src/gpencil_material.c
    src/gpencil_draw.c
    src/pointer_queue.c
    src/gpencil_stroke.c
    src/gpencil_undo.c
    src/gpencil_timeline.c
    src/gpencil_ux.c
    src/gpencil_shape.c
    src/gpencil_fill.c
    src/gpencil_edit.c
    src/gpencil_interp.c
    src/gpencil_gpu.c
    src/gpencil_render.c
    src/renderer_gpencil.c
    src/vkctx.c
    src/render_volume.c
    src/smoke_presets.c
    src/rigidbody_data.c
    # Rigid bodies, constraints and chains: the solver (rb_*.c) and the scene side (rigidbody*.c)
    src/rigidbody.c
    src/rigidbody_ops.c
    src/rb_shape.c
    src/rb_collide.c
    src/rb_solver.c
    src/rb_wide.c
    # Destruction and foliage (fracture.c, destruction*.c, foliage*.c)
    src/fracture.c
    src/destruction.c
    src/foliage.c
    src/grass.c
    src/grass_render.c
    src/burn.c
    src/surface_layers.c
    # Sky and rain (sky*.c, rain*.c)
    src/sky.c
    src/sky_clouds.c
    src/storm.c
    src/rain.c
    src/rain_obj.c
    # Liquids (liquid*.c): the simulation type, the CPU and GPU solvers, the surface, import and export
    src/liquid.c
    src/liquid_solver.c
    src/liquid_surface.c
    src/liquid_whitewater.c
    src/liquid_io.c
    src/liquid_gpu.c
    src/gpu_pipeline_cache.c
    src/liquid_presets.c
    # Collections and particle collisions (collection.c, particles_collide.c)
    src/collection.c
    src/particles_collide.c
    # Camera: projection, sensor, shift, clipping, depth of field, display (camera.c)
    src/camera.c
    src/camera_view.c
    # Lighting: light settings, IES, gobos, rigs, linking, light groups (light*.c, render_light.c)
    src/light.c
    src/light_ies.c
    src/light_gobo.c
    src/light_rigs.c
    src/render_light.c
    src/render_lighttree.c
    src/volumetrics.c
    src/render_fog.c
    # Deformable terrain: sand, earth, mud, snow (granular*.c)
    src/granular.c
    src/granular_mpm.c
    src/granular_collider.c
    src/granular_gpu.c
    src/granular_scene.c
    src/granular_build.c
    src/shape_spheres.c
    src/curve_edit.c
    src/hair.c
    src/hair_psys.c
    src/hair_bnodes.c
    src/hair_dynamics.c
    src/hair_physics.c
    src/hair_physics_gpu.c
    src/hair_scene.c
    src/hair_render.c
    src/hair_shade.c
    src/material_presets.c
    src/hair_sculpt.c
    src/hair_gpu.c
    src/vksamples.c
    src/texstore.c
    src/texpaint.c
    src/texgeom.c
    src/texcomp.c
    src/texbrush.c
    src/texdrop.c
    src/texpbr.c
    src/texgpu.c
    src/texio.c
    src/texexport.c
    src/texlib.c
    src/texlib_alpha.c
    src/texlib_thumbs.c
    src/texthumb.c
    src/texasset.c
    src/mesh_select.c
    src/mesh_hide.c
    src/mesh_merge.c
    src/mesh_topo.c
    src/mesh_ops_bevel.c
    src/mesh_ops_unbevel.c
    src/mesh_ops_inset.c
    src/mesh_ops_cut.c
    src/mesh_ops_topo.c
    src/mesh_ops_fill.c
    src/mesh_ops_loop.c
    src/mesh_ops_xform.c
    src/meshtool_table.c
    src/modeling_icons.c
    src/anim_icons.c
    src/edit_toolbar.c
    src/mesh_ops_select.c
    src/mesh_local.c
    src/snap.c
    src/meshmaps.c
    src/meshmaps_gpu.c
    src/texgen.c
    src/texgen_filters.c
    src/retopo.c
    src/retopo_tools.c
    src/autoretopo.c
    src/autoretopo_mesh.c
    src/uv.c
    src/uv_edit.c
    src/viewtex.c
    src/imagelib.c
    # Assets (asset*.c: packs, the library index and search, the types; platform_files.c)
    src/asset_pack.c
    src/asset.c
    src/asset_query.c
    src/asset_types.c
    src/asset_builtin.c
    src/platform_files.c
    src/scene.c
    src/object_ops.c
    src/view3d.c
    src/overlay.c
    src/studiolight.c
    src/manip.c
    src/xform.c
    src/fileio.c
    src/blend_read.c
    src/blend_import.c
    src/blend_import_light.c
    src/blend_import_refimage.c
    src/blend_export_light.c
    src/blend_export_refimage.c
    src/blend_import_nodes.c
    src/blend_import_anim.c
    src/platform_win32.c
    src/keymap.c
    src/prefs.c
    src/theme.c
    src/interface_preset.c
    src/ui_profile.c
    src/ui_profile_blender.c
    src/cmd_alias.c
    src/view_history.c
    src/ui_strips.c
    src/time_slider.c
    src/cmd_line.c
    src/channel_box.c
    src/marking_menu.c
    src/setup_wizard.c
    src/shortcut_sheet.c
    src/test_log.c
    src/data_api.c
    src/op_registry.c
    src/op_scene.c
    src/ui_menus.c
    src/screen.c
    src/editor_menu.c
    src/workspace.c
    src/ui_drag.c
    src/ui_toolbar_layout.c
    src/type_icons.c
    src/constraint_stack.c
    src/icons_raster.c
    src/tasks.c
    src/modifier_types.c
    src/modifier.c
    src/modifier_params.c
    src/blend_import_mods.c
    src/blend_import_rigid.c
    src/blend_import_hair.c
    src/blend_import_seq.c
    src/blend_import_clip.c
    src/modifier_eval.c
    src/mod_mesh.c
    src/mod_simple.c
    src/mod_subsurf.c
    src/mod_mask.c
    src/mod_bind.c
    src/mod_decimate.c
    src/mod_remesh.c
    src/mod_wrap.c
    src/mod_nonlinear.c
    src/mod_cluster.c
    src/mod_deltamush.c
    src/mod_wire.c
    src/mod_tension.c
    src/sound_bake.c
    src/mod_proxwrap.c
    src/deformer_ops.c
    src/lattice_object.c
    src/mode_ops.c
    src/mod_bevel.c
    src/mod_boolean.c
    src/docs.c
    src/docs_nodes.c
    src/i18n.c
    src/i18n_table.c
    src/blend_write.c
    src/blend_export.c
    src/blend_export_anim.c
    src/blend_export_mods.c
    src/blend_export_hair.c
    src/blend_export_rigid.c
    src/blend_export_clip.c
    src/blend_export_seq.c
    src/blend_templates.c
    src/io_formats.c
    src/io_common.c
    src/extdata.c
    src/assetfind.c
    src/packfile.c
    # FBX (io_fbx*.c)
    src/io_fbx.c
    src/io_fbx_zlib.c
    src/io_fbx_read.c
    src/io_fbx_write.c
    src/io_fbx_import.c
    src/io_fbx_export.c
    # glTF (io_gltf*.c; the JSON reader/writer and the JPEG decoder of the textures)
    src/io_gltf.c
    src/io_gltf_import.c
    src/io_gltf_export.c
    src/io_gltf_vrm.c
    src/io_json.c
    src/image_jpeg.c
    # Render output: view transforms, image writers, video (colormgmt.c, imageout*.c, videoout.c)
    src/colormgmt.c
    src/imageout.c
    src/imageout_exr.c
    src/imageout_piz.c
    src/imageout_jp2.c
    src/imageout_webp.c
    src/image_jpeg_enc.c
    src/videoout.c
    # Audio and the sequencer (audio*.c, sequencer.c)
    src/audio.c
    src/lipsync.c
    src/audio_mf.c
    src/audio_mix.c
    src/audio_device.c
    src/sequencer.c
    src/sequencer_io.c
    src/seq_render.c
    src/video_in.c
    src/refimage.c
    src/refimage_scene.c
    # Motion tracking: clips, trackers, camera solver, reconstruction (movieclip*.c, track_*.c)
    src/movieclip.c
    src/movieclip_cache.c
    src/track_klt.c
    src/track_detect.c
    src/track_dense.c
    src/artake.c
    src/track_ba.c
    src/track_solve.c
    src/track_scene.c
    src/track_recon.c
    src/track_light.c
    src/artake_scene.c
    src/render_layers.c
    src/cryptomatte.c
    src/deep_exr.c
    src/app_crypto.c
    src/clip_io.c
    # Rotoscoping: masks, planar tracking, automatic roto (mask*.c, roto_*.c)
    src/mask.c
    src/mask_raster.c
    src/mask_io.c
    src/keyplane.c
    src/key_pbr.c
    src/roto_track.c
    src/roto_auto.c
    src/roto_sam.c
    src/roto_matte.c
    src/roto_cutout.c
    src/nn_runtime.c
    # USD (io_usd*.c)
    src/io_usd.c
    src/io_usd_data.c
    src/io_usd_text.c
    src/io_usd_crate.c
    src/io_usd_import.c
    src/io_usd_export.c
    # Alembic (io_abc*.c)
    src/io_abc.c
    src/io_abc_ogawa.c
    src/io_abc_import.c
    src/io_abc_cache.c
    src/io_abc_export.c
    # OBJ, PLY, STL (io_obj*.c, io_ply*.c, io_stl*.c)
    src/io_obj.c
    src/io_obj_export.c
    src/io_obj_mtl.c
    src/io_obj_util.c
    src/io_ply.c
    src/io_stl.c
    src/io_vdb.c
    src/io_realscan.c
    src/io_rasset.c
    src/tlend_engine.c
    src/io_aejsx.c
    src/io_otio.c
)
# keymap.c only needs the ImGuiKey values from the cimgui header (no ImGui code is linked).
target_include_directories(tlender_tests PRIVATE src ${SHADER_OUT_DIR} ${CIMGUI_DIR} ${SAM2_DIR}/include)
target_compile_definitions(tlender_tests PRIVATE TLENDER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_dependencies(tlender_tests tlender_shaders)
# cimgui: the number fields are driven through ImGui in tests/test_limites.c (a context with no window)
target_link_libraries(tlender_tests PRIVATE cimgui glfw Vulkan::Vulkan oidn zstd_dec tl_dlss tl_spirv_tools)
if(OIDN_RUNTIME)
    add_custom_command(TARGET tlender_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OIDN_RUNTIME} $<TARGET_FILE_DIR:tlender_tests>)
endif()
if(DLSS_RUNTIME)
    add_custom_command(TARGET tlender_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different ${DLSS_RUNTIME} $<TARGET_FILE_DIR:tlender_tests>)
endif()
if(NN_RUNTIME)
    add_custom_command(TARGET tlender_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:tlender_tests>/nn
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${NN_RUNTIME} $<TARGET_FILE_DIR:tlender_tests>/nn)
endif()
if(SAM2_RUNTIME)
    add_custom_command(TARGET tlender_tests POST_BUILD COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_FILE_DIR:tlender_tests>/sam2
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SAM2_RUNTIME} $<TARGET_FILE_DIR:tlender_tests>/sam2)
endif()
if(WIN32)
    target_link_libraries(tlender_tests PRIVATE comdlg32 mfplat mfreadwrite ole32 oleaut32)
endif()
if(MSVC)
    target_compile_options(tlender_tests PRIVATE /W3 /utf-8 /bigobj) # test_core.c includes every test file: past the 65279 sections of a plain .obj
    target_compile_definitions(tlender_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME core COMMAND tlender_tests)
# Grease Pencil's costs without a window (tests/test_gpencil_bench.c): a bench, run by name; "core" does not run it
add_test(NAME gpencil-bench COMMAND tlender_tests gpencil-bench)
set_tests_properties(gpencil-bench PROPERTIES LABELS bench)
# --- Crash and bug reports (crashlog.c, bugreport.c): the commit in the reports and the .pdb next to the exe, so the
# stacks come out with function, file and line (the package ships tlender.pdb; /OPT keeps the Release code as before).
find_package(Git QUIET)
set(TL_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${TL_GENERATED_DIR})
add_custom_target(tlender_commit
    COMMAND ${CMAKE_COMMAND} -DGIT=${GIT_EXECUTABLE} -DSRC=${CMAKE_CURRENT_SOURCE_DIR}
            -DOUT=${TL_GENERATED_DIR}/tlender_commit.h -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_commit.cmake
    BYPRODUCTS ${TL_GENERATED_DIR}/tlender_commit.h
    COMMENT "commit do Tlender")
set(REPORT_SOURCES src/crashlog.c src/bugreport.c)
target_sources(tlender PRIVATE ${REPORT_SOURCES} src/app_report.c src/ui_bugreport.c)
target_sources(tlender_tests PRIVATE ${REPORT_SOURCES} tests/test_crash_cpp.cpp tests/test_crash_proc.c)
if(WIN32) # the pointer hook of platform_win32.c (gpencil-entrada)
    target_sources(tlender_tests PRIVATE tests/test_pointer_win.c)
endif()
foreach(T tlender tlender_tests)
    add_dependencies(${T} tlender_commit)
    target_include_directories(${T} PRIVATE ${TL_GENERATED_DIR})
    if(WIN32)
        target_link_libraries(${T} PRIVATE dbghelp shell32)
    endif()
    if(MSVC)
        target_compile_options(${T} PRIVATE $<$<CONFIG:Release>:/Z7>) # in the .obj (cacheable); /DEBUG still writes the .pdb
        target_link_options(${T} PRIVATE "$<$<CONFIG:Release>:/DEBUG;/OPT:REF;/OPT:ICF;/INCREMENTAL:NO>")
    endif()
endforeach()
if(MSVC)
    target_compile_options(cimgui PRIVATE $<$<CONFIG:Release>:/Z7>)
endif()# Cloth, soft bodies and ropes (cloth*.c, rope.c; the UI in app_cloth.c / ui_cloth.c)
set(CLOTH_SOURCES src/cloth.c src/cloth_presets.c src/cloth_settings.c src/cloth_solver.c src/cloth_gpu.c src/rope.c)
target_sources(tlender PRIVATE ${CLOTH_SOURCES} src/app_cloth.c src/ui_cloth.c)
target_sources(tlender_tests PRIVATE ${CLOTH_SOURCES})
# Rig physics: bone dynamics and Muscles & Fat (rigphys*.c; the UI in ui_rigphys.c, the Bone Simulation tab in ui_bonesim.c)
set(RIGPHYS_SOURCES src/rigphys_settings.c src/rigphys_col.c src/rigphys_dyn.c src/rigphys_tissue.c src/rigphys_scene.c
    src/rigphys_bonesim.c)
target_sources(tlender PRIVATE ${RIGPHYS_SOURCES} src/ui_rigphys.c src/ui_bonesim.c)
target_sources(tlender_tests PRIVATE ${RIGPHYS_SOURCES})
# Crowds: the nodes, pose caches and anim graphs, the simulation, the render's meshes and the demo (crowd*.c); the
# viewport in crowd_gpu.c, the Crowd workspace in app_crowd.c / ui_crowd.c
set(CROWD_SOURCES src/crowd_nodes.c src/crowd_anim.c src/crowd_sim.c src/crowd_render.c src/crowd_demo.c src/crowd_bvh.c
    src/crowd_orca.c src/crowd_nav.c src/crowd_ik.c src/crowd_cache.c src/crowd_impostor.c src/crowd_export.c)
target_sources(tlender PRIVATE ${CROWD_SOURCES} src/crowd_gpu.c src/app_crowd.c src/ui_crowd.c)
target_sources(tlender_tests PRIVATE ${CROWD_SOURCES})
# Voxel fluids: liquids and gases in blocks, Minecraft style (voxel_fluid*.c; the UI in ui_voxel_fluid.c)
set(VOXEL_SOURCES src/voxel_fluid.c src/voxel_fluid_solver.c src/voxel_fluid_presets.c)
target_sources(tlender PRIVATE ${VOXEL_SOURCES} src/ui_voxel_fluid.c)
target_sources(tlender_tests PRIVATE ${VOXEL_SOURCES})
# Animation of the plan's phase F1 (I11 channel sets, I12 studio Graph Editor tools, I10 mesh ghosts and editable paths)
set(F1_ANIM_SOURCES src/channel_set.c src/fcurve_studio.c src/anim_trail.c)
target_sources(tlender PRIVATE ${F1_ANIM_SOURCES} src/app_trail.c)
target_sources(tlender_tests PRIVATE ${F1_ANIM_SOURCES})
# Non-linear animation of the plan's phase F2 (M4a the NLA below the animation layers, I13 studio clips)
set(F2_NLA_SOURCES src/nla.c)
target_sources(tlender PRIVATE ${F2_NLA_SOURCES} src/ui_nla.c)
target_sources(tlender_tests PRIVATE ${F2_NLA_SOURCES})
# The simulations' one disk cache and the bake queue of the plan's phase F1 (S3 .tlsim, S6 bake queue and --bake)
set(F1_SIMCACHE_SOURCES src/simcache.c src/sim_bake.c)
target_sources(tlender PRIVATE ${F1_SIMCACHE_SOURCES})
target_sources(tlender_tests PRIVATE ${F1_SIMCACHE_SOURCES})
# Pose and motion of the plan's phase F2 (block F2-4, Part 15): AM1 the character definition and its analyzer, AM2 the
# reference pose, AM3 joint limits, masses and the center of mass
set(F2_POSE_SOURCES src/charmap.c src/charmap_analyze.c src/pose_ref.c src/joint_limits.c src/rig_systems.c)
target_sources(tlender PRIVATE ${F2_POSE_SOURCES} src/ui_charmap.c)
target_sources(tlender_tests PRIVATE ${F2_POSE_SOURCES})
# Simulation for the series of the plan's phase F2 (S2 colliders as signed distance grids made on the GPU from the
# skinning; shaders/sdf_sample.glsl is what the solvers include to read them)
set(F2SIM_SHADER_OUTPUTS)
foreach(F2SH sdf_build.comp sdf_stamp.comp)
    set(OUT ${SHADER_OUT_DIR}/${F2SH}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND Vulkan::glslc -mfmt=c -O -o ${OUT} ${SHADER_SRC_DIR}/${F2SH}
        DEPENDS ${SHADER_SRC_DIR}/${F2SH} ${SHADER_SRC_DIR}/sdf_sample.glsl
        COMMENT "glslc ${F2SH}")
    list(APPEND F2SIM_SHADER_OUTPUTS ${OUT})
endforeach()
add_custom_target(tlender_shaders_f2sim DEPENDS ${F2SIM_SHADER_OUTPUTS})
add_dependencies(tlender tlender_shaders_f2sim)
add_dependencies(tlender_tests tlender_shaders_f2sim)
set(F2_SIM_SOURCES src/sdf_gpu.c src/sim_sdf.c src/sim_brush.c src/cloth_tear.c src/crowd_hazard.c src/crowd_flee.c src/fire_light.c)
target_sources(tlender PRIVATE ${F2_SIM_SOURCES} src/app_simbrush.c)
# (the solvers' shaders include sdf_sample.glsl: they are made again when it changes)
foreach(F2DEP smoke16.comp.inc smoke32.comp.inc hair_sim.comp.inc)
    add_custom_command(OUTPUT ${SHADER_OUT_DIR}/${F2DEP} APPEND DEPENDS ${SHADER_SRC_DIR}/sdf_sample.glsl)
endforeach()
target_sources(tlender_tests PRIVATE ${F2_SIM_SOURCES})
# The third part of the block (S15 the ocean, S32 the VFX recipes)
set(F2_SIMC_SOURCES src/ocean.c src/vfx_recipes.c)
target_sources(tlender PRIVATE ${F2_SIMC_SOURCES} src/ui_vfx_recipes.c)
target_sources(tlender_tests PRIVATE ${F2_SIMC_SOURCES})
# The second part of the same block: AM4 the full-body solver (a solver of its own: ik_solver.c is not touched) and its
# bridge to the character definition
set(F2_POSE2_SOURCES src/fbik.c src/fbik_char.c src/pose_drag.c src/pose_rigout.c src/pose_limits.c)
target_sources(tlender PRIVATE ${F2_POSE2_SOURCES} src/ui_pose_drag.c src/ui_pose_modes.c)
target_sources(tlender_tests PRIVATE ${F2_POSE2_SOURCES})
# Stage 2 of the same block (AM10, AM7, AM11, AM13, AM14, AM8, AM29, AM9): the report of the character definition
set(F2_POSE3_SOURCES src/charmap_check.c src/charmap_edit.c src/retarget.c src/retarget_rgb.c src/retarget_bake.c src/io_bvh.c src/skeleton_lib.c src/pose_lock.c src/motion_check.c src/trail_tools.c)
target_sources(tlender PRIVATE ${F2_POSE3_SOURCES} src/ui_charmap_screen.c src/ui_retarget.c src/ui_bvh.c src/ui_motion_check.c src/ui_pose_time.c src/ui_trail_tools.c)
target_sources(tlender_tests PRIVATE ${F2_POSE3_SOURCES})
# F2-11 part B (Maya mode, data): MI31 pivots apart from the origin, MI29 construction history
set(F2_MAYA_DATA_SOURCES src/object_pivot.c src/hs_exec.c src/history.c)
target_sources(tlender PRIVATE ${F2_MAYA_DATA_SOURCES} src/ui_object_history.c src/app_history.c)
target_sources(tlender_tests PRIVATE ${F2_MAYA_DATA_SOURCES})
# I15: live capture (the VMC protocol, the source skeleton, the take recorder)
set(F2_LIVECAP_SOURCES src/livecap.c src/livecap_scene.c)
target_sources(tlender PRIVATE ${F2_LIVECAP_SOURCES} src/ui_livecap.c)
target_sources(tlender_tests PRIVATE ${F2_LIVECAP_SOURCES})
# MC1 (mocap por vídeo, notas-dev/mocap-por-video-plano.md): the take and its .tlmocap file, the common clock, the
# cameras (webcams through Media Foundation, the phone's through Camera2) and the phone as a camera of the PC over Wi-Fi
set(MC1_MOCAP_SOURCES src/mocap_take.c src/mocap_clock.c src/mocap_cam.c src/mocap_cam_win.c src/mocap_cam_android.c src/mocap_link.c
    src/vcam.c src/vcam_scene.c)
target_sources(tlender PRIVATE ${MC1_MOCAP_SOURCES})
# The phone as a virtual camera of the PC's scene (vcam.h; the link above carries it): the window and the phone's sensor
target_sources(tlender PRIVATE src/ui_vcam.c src/vcam_sensor.c src/vcam_arcore.c src/artake_rec.c src/ui_artake.c)
if(ANDROID) # ARCore (vcam_arcore.c) wants an EGL context with a GL texture for the camera's image
    target_link_libraries(tlender PRIVATE EGL GLESv2)
endif()
if(ANDROID) # RG8: the six-step tab and its windows only on the phone
    target_sources(tlender PRIVATE src/ui_mocap_sources.c)
endif()
target_sources(tlender_tests PRIVATE ${MC1_MOCAP_SOURCES})
if(ANDROID)
    target_link_libraries(tlender PRIVATE camera2ndk mediandk android)
    target_link_libraries(tlender_tests PRIVATE camera2ndk mediandk android)
elseif(WIN32)
    target_link_libraries(tlender PRIVATE mf mfuuid ws2_32) # MFEnumDeviceSources, the IIDs; the phone link's sockets
    target_link_libraries(tlender_tests PRIVATE mf mfuuid ws2_32)
endif()
# MC2 (mocap by video, wave 1): the sources' clocks put together (sound, brightness, 2D movement, marks)
set(MOCAP_SYNC_SOURCES src/mocap_sync.c)
target_sources(tlender PRIVATE ${MOCAP_SYNC_SOURCES})
target_sources(tlender_tests PRIVATE ${MOCAP_SYNC_SOURCES})
# MC4: the mocap bench (takes rendered with a known truth) and its metrics (tests only until the Mocap tab uses them)
set(MC_BENCH_SOURCES src/mocap_synth.c src/mocap_metrics.c)
target_sources(tlender_tests PRIVATE ${MC_BENCH_SOURCES})
# MC5 (mocap by video, wave 2): the body in several cameras (calibration by the actor, triangulation) and the common
# skeleton solver (MC6 uses it too)
set(MC5_BODY_SOURCES src/mocap_skel.c src/mocap_body.c)
target_sources(tlender PRIVATE ${MC5_BODY_SOURCES})
target_sources(tlender_tests PRIVATE ${MC5_BODY_SOURCES})
# MC7 (mocap by video, wave 2): the face: the tracker and the solver onto the character (shape keys, face bones,
# controls) in both targets; the bench's realistic head too (the Mocap tab's face preview draws it)
set(MC7_FACE_SOURCES src/mocap_face.c src/mocap_face_solve.c src/mocap_synth_face.c src/mocap_face_preview.c src/mocap_tongue.c)
target_sources(tlender PRIVATE ${MC7_FACE_SOURCES})
target_sources(tlender_tests PRIVATE ${MC7_FACE_SOURCES})
# MC8: the hands and fingers (the solver with the anatomical limits, several cameras, the hidden hand, the contacts;
# the hand network in the enlarged crop) and their bench (gestures with a known truth: tests only)
set(MC8_HANDS_SOURCES src/mocap_hands.c src/mocap_hands_nn.c)
target_sources(tlender PRIVATE ${MC8_HANDS_SOURCES})
target_sources(tlender_tests PRIVATE ${MC8_HANDS_SOURCES})
target_sources(tlender_tests PRIVATE src/mocap_synth_hands.c)
# MC10: the mocap on characters (the ready skeleton "Mocap Tlender", the retarget with the IK of the feet and the hands,
# the face found by itself onto shape keys / face bones / controls, live, the take kept, the export to the Rivora Engine)
set(MC10_RETARGET_SOURCES src/mocap_retarget.c src/mocap_retarget_rig.c src/mocap_retarget_face.c)
target_sources(tlender PRIVATE ${MC10_RETARGET_SOURCES})
target_sources(tlender_tests PRIVATE ${MC10_RETARGET_SOURCES})
# RG6 (plan RG, mocap over the RGB MoCap): its face files (.txt ARKit, Live Link Face CSV) onto shape keys
set(RG6_FACE_SOURCES src/io_face_anim.c)
target_sources(tlender PRIVATE ${RG6_FACE_SOURCES})
target_sources(tlender_tests PRIVATE ${RG6_FACE_SOURCES})
# RG7 (plan RG): the Retarget window (PC and Android) and its work without the window (retarget_job.c, tested by
# tlender_tests rg-window)
# + onda RG 3: the face (shape keys and bones/controls, expression by expression) and the saved profiles of a rig
set(RG7_WINDOW_SOURCES src/retarget_job.c src/retarget_face.c src/retarget_profile.c)
target_sources(tlender PRIVATE ${RG7_WINDOW_SOURCES} src/ui_retarget_window.c src/ui_retarget_face.c src/ui_retarget_profile.c
               src/ui_retarget_rig.c)
target_sources(tlender_tests PRIVATE ${RG7_WINDOW_SOURCES})
# MC9 (mocap by video, wave 3): the cleanup (a filter that keeps impacts, feet and hands held in contact, light
# physics: balance and floor), quality per span, redo a span, the correction layer
set(MC9_CLEAN_SOURCES src/mocap_clean.c)
target_sources(tlender PRIVATE ${MC9_CLEAN_SOURCES})
target_sources(tlender_tests PRIVATE ${MC9_CLEAN_SOURCES})
# F4-4 (USD, materials and caches): P6 USD edited in layers and MaterialX, I35 OpenPBR
set(F4_USD_SOURCES src/mtlx.c src/usd_layers.c src/io_usd_mtlx.c src/usd_cache.c src/nanovdb.c)
target_sources(tlender PRIVATE ${F4_USD_SOURCES} src/app_usd.c)
target_sources(tlender_tests PRIVATE ${F4_USD_SOURCES})
# F4-4, second part: S12 flipbooks for game engines, I33 texture graphs, I34 texture transfer between UV maps
set(F4_TEX_SOURCES src/flipbook.c src/texgraph.c src/texgraph_gpu.c src/texgraph_live_gpu.c src/textransfer.c)
target_sources(tlender PRIVATE ${F4_TEX_SOURCES} src/ui_texgraph.c)
target_sources(tlender_tests PRIVATE ${F4_TEX_SOURCES})

# Cenas e View Layers (14/11/2026): several scenes in a file, the scene inside another, the view layers' panel
set(SCENES_SOURCES src/scene_set.c src/scene_embed.c src/scene_layers.c)
target_sources(tlender PRIVATE ${SCENES_SOURCES} src/app_scenes.c src/ui_scenes.c)
target_sources(tlender_tests PRIVATE ${SCENES_SOURCES})
# F2-11 (Maya mode, part A): icons per interface profile (MI7): our own SVG rasterizer and the profiles' icon packs,
# one .svg per icon in data/interface_profiles/<code>/icones/, embedded (tools/embed_icons.cmake)
set(ICON_PACK_OUTPUTS)
foreach(PACK maya)
    file(GLOB PACK_SVGS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/data/interface_profiles/${PACK}/icones/*.svg)
    set(OUT ${SHADER_OUT_DIR}/icons_pack_${PACK}.inc)
    add_custom_command(
        OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -DDIR=${CMAKE_CURRENT_SOURCE_DIR}/data/interface_profiles/${PACK}/icones -DOUT=${OUT} -DPACK=${PACK}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_icons.cmake
        DEPENDS ${PACK_SVGS} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_icons.cmake
        COMMENT "pacote de ícones ${PACK}")
    set_property(SOURCE src/icon_pack.c APPEND PROPERTY OBJECT_DEPENDS ${OUT})
    list(APPEND ICON_PACK_OUTPUTS ${OUT})
endforeach()
add_custom_target(tlender_icon_packs DEPENDS ${ICON_PACK_OUTPUTS})
add_dependencies(tlender tlender_icon_packs)
add_dependencies(tlender_tests tlender_icon_packs)
set(F2_MAYA_A_SOURCES src/svg_raster.c src/icon_pack.c src/attr_editor.c src/hotbox.c src/op_material.c)
target_sources(tlender PRIVATE ${F2_MAYA_A_SOURCES} src/ui_attr_editor.c src/ui_hotbox.c src/ui_hypershade.c)
# The materials experience (wave of 2026-11-14): tips from the manual, the material library, layers, instances
set(MATUX_SOURCES src/material_layers.c src/material_instance.c)
target_sources(tlender PRIVATE ${MATUX_SOURCES} src/ui_node_tips.c src/ui_matlib.c src/ui_matlayers.c)
target_sources(tlender_tests PRIVATE ${MATUX_SOURCES})
target_sources(tlender_tests PRIVATE ${F2_MAYA_A_SOURCES})
if(MSVC)
    target_compile_options(tlender PRIVATE /W3 /utf-8)
    target_compile_options(cimgui PRIVATE /utf-8)
    set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT tlender)
else()
    target_compile_options(tlender PRIVATE -Wall -Wextra)
    target_link_libraries(tlender PRIVATE m)
    # the MSVC names the code uses (_stricmp, _fseeki64, __declspec(thread)...) on clang and gcc (src/tl_compat.h)
    foreach(T tlender tlender_tests)
        target_compile_options(${T} PRIVATE $<$<COMPILE_LANGUAGE:C>:-include ${CMAKE_CURRENT_SOURCE_DIR}/src/tl_compat.h>)
    endforeach()
endif()

# --- .blend reading (zstd decompressor + SDNA reader) ---------------------------
add_library(zstd_dec STATIC external/zstd/zstddeclib.c)
target_include_directories(zstd_dec PUBLIC external/zstd)
target_compile_definitions(zstd_dec PRIVATE ZSTD_DISABLE_ASM)
add_executable(blend_dump tests/blend_dump.c src/blend_read.c src/platform_win32.c src/i18n.c src/i18n_table.c src/packfile.c)
target_include_directories(blend_dump PRIVATE src)
target_link_libraries(blend_dump PRIVATE zstd_dec glfw)
if(MSVC)
    target_compile_options(blend_dump PRIVATE /W3 /utf-8)
    target_compile_definitions(blend_dump PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

# The rigid body contact kernel in AVX2 (rb_solver.c calls it only when the CPU has it)
if(MSVC)
    set_source_files_properties(src/rb_wide.c PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86|AMD64|amd64")
    set_source_files_properties(src/rb_wide.c PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma")
endif() # ARM (Android): rb_wide.c is an empty stub, the scalar solver runs
# --- Pipeline (P2): links between .tlend files by department (pipeline.c), the meshes' data transfer and proxies
set(PIPELINE_SOURCES src/pipeline.c src/pipeline_transfer.c)
target_sources(tlender PRIVATE ${PIPELINE_SOURCES} src/app_pipeline.c src/ui_pipeline.c)
target_sources(tlender_tests PRIVATE ${PIPELINE_SOURCES})

# --- The program's own services (session P1): icon and splash (data/branding), release notes (data/release_notes),
# the updater (GitHub Releases, tlender_updater.exe) and the report and suggestion uploads (endpoints.ini) -------------
set(APP_SERVICE_SOURCES src/tl_crypto.c src/zip_read.c src/net_http.c src/endpoints.c src/report_upload.c src/updater.c
    src/update_install.c src/release_notes.c src/appstate.c src/branding.c src/usage.c)
target_sources(tlender PRIVATE ${APP_SERVICE_SOURCES} src/app_update.c src/ui_splash.c src/intro.c src/ui_release_notes.c src/ui_update.c)
target_sources(tlender_tests PRIVATE ${APP_SERVICE_SOURCES} tests/test_http_server.c)
# --- Extensions of Python scripts installed from the interface (extension.h, Preferences > Extensions)
target_sources(tlender PRIVATE src/extension.c src/ui_extensions.c)
target_sources(tlender_tests PRIVATE src/extension.c)
# --- The MCP server for AI clients (mcp.h: Preferences > AI, Streamable HTTP on 127.0.0.1) and the reference of the
# program for an AI (api_ref.h: search_api, the resources, --api-reference)
set(MCP_SOURCES src/mcp_net.c src/mcp.c src/mcp_tools.c src/api_ref.c
    src/mcp_tools_mesh.c src/mcp_tools_meshop.c src/mcp_tools_uv.c src/mcp_tools_view.c src/mcp_tools_world.c
    src/mcp_mesh.c src/mcp_mesh_measure.c
    src/mcp_anim.c src/mcp_rig.c src/mcp_sculpt.c src/mcp_paint.c
    src/mcp_tools_anim.c src/mcp_tools_rig.c src/mcp_tools_sculpt.c src/mcp_tools_paint.c
    src/mcp_tools_object.c src/mcp_tools_nodegroup.c src/mcp_constraints.c src/mcp_props.c src/mcp_drivers.c
    src/mcp_bone_shapes.c src/mcp_render.c)
target_sources(tlender PRIVATE ${MCP_SOURCES} src/app_mcp.c src/ui_mcp.c)
target_sources(tlender_tests PRIVATE ${MCP_SOURCES})
# --- The video mocap's networks (MC3): the models' catalog and downloader, the TFLite -> ONNX converter (MediaPipe's
# face models) and the 2D networks in batches (src/mocap_nn.h; the runtime is src/nn_runtime.c)
set(MOCAP_NN_SOURCES src/mocap_models.c src/tflite_onnx.c src/mocap_nn.c)
target_sources(tlender PRIVATE ${MOCAP_NN_SOURCES})
# the models' panels (Preferences > AI): the mocap's on the phone (RG8), the key's matting on the PC (both compiled)
target_sources(tlender PRIVATE src/ui_mocap_models.c)
target_sources(tlender_tests PRIVATE ${MOCAP_NN_SOURCES})
# --- MC6 (mocap by video, wave 2): the body from one camera (BlazePose GHUM 3D's network, the temporal solve, the
# floor, the trajectory with a still or a moving camera, the contacts, the live mode and its preview)
set(MOCAP_MONO_SOURCES src/mocap_pose3d.c src/mocap_mono.c src/mocap_mono_run.c src/mocap_presence.c)
target_sources(tlender PRIVATE ${MOCAP_MONO_SOURCES})
if(ANDROID) # RG8: the six-step tab and its windows only on the phone
    target_sources(tlender PRIVATE src/ui_mocap_live.c)
endif()
target_sources(tlender_tests PRIVATE ${MOCAP_MONO_SOURCES})
# MC11 (mocap by video, wave 3): the Mocap tab. The assistant's six steps (mocap_wizard.c, pure), the thin interface
# with the cleanup (MC9) and the application (MC10) in mocap_wizard_ext.c (provisional until they merge), the QR
# code the phones read, and the editor (ui_mocap.c).
# RG1/RG2: RGB MoCap's code as the mocap engine (mocap_engine.h; the code in mocap_engine/, copied next to the exe)
# RG1/RG2 + RG3: the engine, the tab's session, Preferences > AI > Mocap (mocap_manager.h)
set(RG_ENGINE_SOURCES src/mocap_engine.c src/mocap_engine_scene.c src/io_npy.c src/mocap_session.c src/mocap_manager.c)
target_sources(tlender PRIVATE ${RG_ENGINE_SOURCES} src/ui_mocap_engine.c src/ui_mocap_manager.c)
target_sources(tlender_tests PRIVATE ${RG_ENGINE_SOURCES})
# RG4: Find person and several people on the Mocap tab (mocap_people.h; the list, boxes and armatures: ui_mocap_people.c)
target_sources(tlender PRIVATE src/mocap_people.c src/ui_mocap_people.c)
target_sources(tlender_tests PRIVATE src/mocap_people.c)
# RG4 (wave 2): the Mocap tab's contacts timeline, face and export (mocap_contacts.h, mocap_face_capture.h, mocap_export.h)
set(RG4_TAB_SOURCES src/mocap_contacts.c src/mocap_face_capture.c src/mocap_export.c)
target_sources(tlender PRIVATE ${RG4_TAB_SOURCES} src/ui_mocap_rg4.c)
target_sources(tlender_tests PRIVATE ${RG4_TAB_SOURCES})
# RG4: "Ajustar à imagem" and the camera preview (mocap_engine_fit.h, mocap_engine_view.h)
target_sources(tlender PRIVATE src/mocap_engine_fit.c src/mocap_engine_view.c src/ui_mocap_engine_view.c)
target_sources(tlender_tests PRIVATE src/mocap_engine_fit.c src/mocap_engine_view.c)
# RG (20/11): the "Boneco 3D", the actor's body skinned to the result's armature (mocap_engine_body.h)
target_sources(tlender PRIVATE src/mocap_engine_body.c src/ui_mocap_engine_body.c)
target_sources(tlender_tests PRIVATE src/mocap_engine_body.c)
# The Mocap tab: turning the video and the progress bar with the time left (mocap_rotate.h, mocap_progress.h)
set(RG_ROTATE_PROGRESS_SOURCES src/mocap_rotate.c src/mocap_progress.c src/mocap_session_progress.c src/mocap_preview.c)
target_sources(tlender PRIVATE ${RG_ROTATE_PROGRESS_SOURCES} src/ui_mocap_progress.c)
target_sources(tlender_tests PRIVATE ${RG_ROTATE_PROGRESS_SOURCES})
# Several videos on the Mocap tab: the list and the angles fused (mocap_videos.h, mocap_fuse.h)
target_sources(tlender PRIVATE src/mocap_videos.c src/mocap_fuse.c src/ui_mocap_videos.c)
target_sources(tlender_tests PRIVATE src/mocap_videos.c src/mocap_fuse.c)
set(MC11_TAB_SOURCES src/mocap_wizard.c src/mocap_wizard_ext.c src/qrcode.c src/mocap_claude.c)
target_sources(tlender PRIVATE ${MC11_TAB_SOURCES} src/mocap_metrics.c) # the bench's joint names (pure)
if(ANDROID) # RG8: the six-step tab and its windows only on the phone
    target_sources(tlender PRIVATE src/ui_mocap.c)
endif()
target_sources(tlender_tests PRIVATE ${MC11_TAB_SOURCES})
# endpoints.ini and the splash image, embedded
set(BRANDING_OUTPUTS)
foreach(F endpoints.ini splash.png logo.png)
    set(IN ${CMAKE_CURRENT_SOURCE_DIR}/data/branding/${F})
    if(ANDROID AND F STREQUAL "endpoints.ini") # Tlender Mobile: its own releases repository, product in the reports
        set(IN ${CMAKE_CURRENT_SOURCE_DIR}/android/endpoints.ini)
    endif()
    set(OUT ${SHADER_OUT_DIR}/${F}.inc)
    add_custom_command(OUTPUT ${OUT}
        COMMAND ${CMAKE_COMMAND} -DIN=${IN} -DOUT=${OUT} -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        DEPENDS ${IN} ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_text.cmake
        COMMENT "${F}")
    list(APPEND BRANDING_OUTPUTS ${OUT})
endforeach()
add_custom_target(tlender_branding DEPENDS ${BRANDING_OUTPUTS})
add_dependencies(tlender tlender_branding)
add_dependencies(tlender_tests tlender_branding)
# the icon and the version in the executable
if(WIN32)
    set(TL_ICON_FILE ${CMAKE_CURRENT_SOURCE_DIR}/data/branding/icon.ico)
    string(REPLACE "/" "\\\\" TL_ICON_FILE "${TL_ICON_FILE}")
    configure_file(${CMAKE_CURRENT_SOURCE_DIR}/data/branding/tlender.rc.in ${TL_GENERATED_DIR}/tlender.rc @ONLY)
    target_sources(tlender PRIVATE ${TL_GENERATED_DIR}/tlender.rc)
    set_property(SOURCE ${TL_GENERATED_DIR}/tlender.rc APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/data/branding/icon.ico)
    target_link_libraries(tlender PRIVATE winhttp bcrypt ws2_32) # ws2_32: the live capture's UDP (I15)
    target_link_libraries(tlender_tests PRIVATE winhttp bcrypt ws2_32)
    # the installer of the updates (runs after the program closed) and the release tools (keys, signature)
    # the bridge of the AI clients that only speak stdio (Claude Desktop) to the MCP server of a running Tlender
    add_executable(tlender_mcp src/tlender_mcp_main.c src/mcp_net.c)
    target_include_directories(tlender_mcp PRIVATE src)
    target_link_libraries(tlender_mcp PRIVATE ws2_32 shell32)
    if(MSVC)
        target_compile_options(tlender_mcp PRIVATE /W3 /utf-8)
        target_compile_definitions(tlender_mcp PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_dependencies(tlender tlender_mcp)
    add_executable(tlender_updater src/updater_main.c src/update_install.c src/tl_crypto.c)
    target_include_directories(tlender_updater PRIVATE src)
    target_link_libraries(tlender_updater PRIVATE bcrypt shell32)
    if(MSVC)
        target_compile_options(tlender_updater PRIVATE /W3 /utf-8)
        target_compile_definitions(tlender_updater PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
    add_dependencies(tlender tlender_updater)
    add_dependencies(tlender_tests tlender_updater)
endif()
# the release notes and the branding next to the executable (the package takes the same folder)
add_custom_command(TARGET tlender POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data/release_notes $<TARGET_FILE_DIR:tlender>/data/release_notes
    # the script examples of the Text Editor's Examples button and the example extension (extension.h)
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data/script_examples $<TARGET_FILE_DIR:tlender>/data/script_examples
    # F5: the manual's screenshots and the example projects
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data/manual $<TARGET_FILE_DIR:tlender>/data/manual
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/data/examples $<TARGET_FILE_DIR:tlender>/data/examples
    # RG1: the RGB MoCap code the mocap runs (mocap_engine.c mounts it into the engine folder with tlender_home.py)
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_CURRENT_SOURCE_DIR}/mocap_engine $<TARGET_FILE_DIR:tlender>/mocap_engine)
# AN-D (animation review): the 2D drawing over the view by frame, the ghosting, the arc tracker, the spacing chart and
# the physics help (drawover.c and anim_visual.c are the cores; ui_anim_visual.c the interface)
set(AN_VISUAL_SOURCES src/drawover.c src/anim_visual.c)
target_sources(tlender PRIVATE ${AN_VISUAL_SOURCES} src/ui_anim_visual.c)
target_sources(tlender_tests PRIVATE ${AN_VISUAL_SOURCES})

# F2 Facilidade: the decisions behind the beginner fixes, without UI (tlender_tests facilidade)
set(EASY_FLOW_SOURCES src/easy_flow.c)
# F5 Aprendizado: the example projects of data/examples (examples.h)
target_sources(tlender PRIVATE src/examples.c)
target_sources(tlender_tests PRIVATE src/examples.c)
target_sources(tlender PRIVATE ${EASY_FLOW_SOURCES})
target_sources(tlender_tests PRIVATE ${EASY_FLOW_SOURCES})

# --- The sources the app and the tests share, compiled once (tl_common) -------------------------------------------
# tlender and tlender_tests list most of src/*.c each; built separately, every shared file was compiled twice. Here
# the .c files both list go to one OBJECT library linked into both (the same objects, so nothing changes in what each
# executable holds). The files that read a per-target macro (TLENDER_VERSION, TLENDER_SOURCE_DIR) stay in each target.
# TL_SHARED_OBJECTS=OFF goes back to the old way.
option(TL_SHARED_OBJECTS "compile the sources shared by tlender and tlender_tests once" ON)
if(TL_SHARED_OBJECTS AND TARGET tlender_tests AND NOT ANDROID)
    set(TL_PER_TARGET src/app_report.c src/app_update.c src/crashlog.c src/main.c src/report_upload.c src/ui.c
        src/ui_release_notes.c src/ui_splash.c src/ui_update.c)
    set(TL_PER_TARGET_ABS "")
    foreach(f IN LISTS TL_PER_TARGET)
        list(APPEND TL_PER_TARGET_ABS ${CMAKE_CURRENT_SOURCE_DIR}/${f})
    endforeach()
    function(tl_abs_sources TARGET OUT)
        get_target_property(src ${TARGET} SOURCES)
        set(abs "")
        foreach(f IN LISTS src)
            if(f MATCHES "^\$<")
                list(APPEND abs "${f}")
            else()
                get_filename_component(a "${f}" ABSOLUTE BASE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
                list(APPEND abs "${a}")
            endif()
        endforeach()
        set(${OUT} "${abs}" PARENT_SCOPE)
    endfunction()
    tl_abs_sources(tlender APP_SRC)
    tl_abs_sources(tlender_tests TEST_SRC)
    set(TL_COMMON "")
    foreach(f IN LISTS APP_SRC)
        if(f MATCHES "\.c$" AND f IN_LIST TEST_SRC AND NOT f IN_LIST TL_PER_TARGET_ABS)
            list(APPEND TL_COMMON "${f}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES TL_COMMON)
    list(REMOVE_ITEM APP_SRC ${TL_COMMON})
    list(REMOVE_ITEM TEST_SRC ${TL_COMMON})
    set_property(TARGET tlender PROPERTY SOURCES ${APP_SRC})
    set_property(TARGET tlender_tests PROPERTY SOURCES ${TEST_SRC})
    add_library(tl_common OBJECT ${TL_COMMON})
    # the union of what both targets give their sources (their include folders, the libraries' headers, the options)
    get_target_property(inc_a tlender INCLUDE_DIRECTORIES)
    get_target_property(inc_b tlender_tests INCLUDE_DIRECTORIES)
    target_include_directories(tl_common PRIVATE ${inc_a} ${inc_b})
    get_target_property(libs tlender LINK_LIBRARIES)
    foreach(l IN LISTS libs)
        if(TARGET ${l})
            target_link_libraries(tl_common PRIVATE ${l})
        endif()
    endforeach()
    target_compile_definitions(tl_common PRIVATE _CRT_SECURE_NO_WARNINGS)
    if(MSVC)
        target_compile_options(tl_common PRIVATE /W3 /utf-8 $<$<CONFIG:Release>:/Z7>)
    endif()
    get_target_property(deps_a tlender MANUALLY_ADDED_DEPENDENCIES)
    get_target_property(deps_b tlender_tests MANUALLY_ADDED_DEPENDENCIES)
    foreach(d IN LISTS deps_a deps_b)
        if(d AND TARGET ${d} AND NOT d STREQUAL "tl_common")
            add_dependencies(tl_common ${d})
        endif()
    endforeach()
    target_link_libraries(tlender PRIVATE tl_common)
    target_link_libraries(tlender_tests PRIVATE tl_common)
    list(LENGTH TL_COMMON n_common)
    message(STATUS "tl_common: ${n_common} arquivos compilados uma vez para o tlender e o tlender_tests")
endif()

# TL_DIST_CLEAN_PATHS (top of this file): each executable names its .pdb without a folder; dbghelp (crashlog.c) finds
# it next to the exe as before
if(MSVC AND TL_DIST_CLEAN_PATHS)
    foreach(T tlender tlender_tests tlender_updater tlender_mcp)
        if(TARGET ${T})
            target_link_options(${T} PRIVATE "/PDBALTPATH:${T}.pdb")
        endif()
    endforeach()
endif()
