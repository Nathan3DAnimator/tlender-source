# glslc -O0 -> spirv-opt -> .inc, with a cache shared by every checkout and build folder.
#   cmake -DGLSLC=<glslc> -DSPIRV_OPT=<spirv-opt> -DSRC=<shader> -DOUT=<file.inc> -DCFG=<spirv-opt -Oconfig file>
#         -DARGS="<glslc args, commas between them>" [-DOPTARGS="<more spirv-opt args, commas between them>"] -DROOT=<tlender dir>
#         -P spirv_cached.cmake
# The heavy modules (the path tracer's and the real-time engine's) take minutes each in spirv-opt, and most builds
# (a new worktree, a change in C only) give them the very same input. The key is the SHA-256 of the preprocessed
# shader (glslc -E: every include in it; the #line lines out, since they carry the checkout's path), the arguments
# (the checkout's path out), the -Oconfig file, both tools' versions and this script's version. The output is the
# same bytes the uncached commands write (glslc and spirv-opt are deterministic). TLENDER_NO_SHADER_CACHE=1 skips it;
# TLENDER_SHADER_CACHE=<folder> moves it (default %LOCALAPPDATA%\Tlender\shader-cache).
cmake_minimum_required(VERSION 3.20)
set(SCRIPT_VERSION 1)
string(REPLACE "," ";" ARGS "${ARGS}")
string(REPLACE "," ";" OPTARGS "${OPTARGS}")

function(run_uncached)
    execute_process(COMMAND "${GLSLC}" ${ARGS} -O0 -o "${OUT}.spv" "${SRC}" RESULT_VARIABLE r)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "glslc falhou: ${SRC}")
    endif()
    execute_process(COMMAND "${SPIRV_OPT}" --target-env=vulkan1.2 ${OPTARGS} "-Oconfig=${CFG}" "${OUT}.spv" -o "${OUT}.opt.spv"
                    RESULT_VARIABLE r)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "spirv-opt falhou: ${SRC}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DIN=${OUT}.opt.spv" "-DOUT=${OUT}" -P "${ROOT}/tools/spv_to_inc.cmake"
                    RESULT_VARIABLE r)
    if(NOT r EQUAL 0)
        message(FATAL_ERROR "spv_to_inc falhou: ${SRC}")
    endif()
endfunction()

if("$ENV{TLENDER_NO_SHADER_CACHE}" STREQUAL "1")
    run_uncached()
    return()
endif()
if(DEFINED ENV{TLENDER_SHADER_CACHE})
    set(cache "$ENV{TLENDER_SHADER_CACHE}")
elseif(DEFINED ENV{LOCALAPPDATA})
    set(cache "$ENV{LOCALAPPDATA}/Tlender/shader-cache")
else()
    set(cache "$ENV{HOME}/.cache/tlender-shader-cache")
endif()
file(TO_CMAKE_PATH "${cache}" cache)

# the key
execute_process(COMMAND "${GLSLC}" ${ARGS} -E "${SRC}" OUTPUT_VARIABLE pre RESULT_VARIABLE r ERROR_QUIET)
if(NOT r EQUAL 0)
    run_uncached() # let glslc print the error
    return()
endif()
string(REGEX REPLACE "(^|\n)#line[^\n]*" "\\1" pre "${pre}")
file(TO_CMAKE_PATH "${ROOT}" root_norm)
string(REPLACE "${root_norm}" "" args_key "${ARGS}")
string(REPLACE "${ROOT}" "" args_key "${args_key}")
file(READ "${CFG}" cfg_text)
execute_process(COMMAND "${GLSLC}" --version OUTPUT_VARIABLE v1 ERROR_QUIET)
execute_process(COMMAND "${SPIRV_OPT}" --version OUTPUT_VARIABLE v2 ERROR_QUIET)
get_filename_component(src_name "${SRC}" NAME)
string(SHA256 key "v${SCRIPT_VERSION}\n${src_name}\n${args_key}\n${OPTARGS}\n${cfg_text}\n${v1}\n${v2}\n${pre}")
set(hit "${cache}/${key}.inc")

if(EXISTS "${hit}")
    file(COPY_FILE "${hit}" "${OUT}")
    message(STATUS "shader do cache: ${src_name}")
    return()
endif()
run_uncached()
file(MAKE_DIRECTORY "${cache}")
string(RANDOM LENGTH 8 tmpid)
file(COPY_FILE "${OUT}" "${cache}/${key}.${tmpid}.tmp")
file(RENAME "${cache}/${key}.${tmpid}.tmp" "${hit}") # whole or not at all (another build may write the same key)
# (commas, not |: the Windows shell would take a | as a pipe)
