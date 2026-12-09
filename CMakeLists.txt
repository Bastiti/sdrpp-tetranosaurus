cmake_minimum_required(VERSION 3.13)
project(tetranosaurus)

# Plain C++17, no dependencies beyond SDR++ itself. Builds out-of-tree (Linux) or in-tree
# as decoder_modules/tetranosaurus (Windows, see windows/build.ps1).

# The ACELP speech-codec tables are ETSI copyright and are not stored in this repository.
# With ENABLE_ETSI_ACELP=ON (default) they are fetched from the official ETSI portal at
# configure time and speech is decoded. OFF builds an audio-free plugin (speech -> silence);
# everything else (demod, signalling, DMO/TMO, crypto) is unaffected.
option(ENABLE_ETSI_ACELP "Fetch the ETSI EN 300 395-2 ACELP tables at build time and decode speech" ON)
set(ETSI_ACELP_ZIP "" CACHE FILEPATH "Optional local ETSI EN 300 395-2 .zip, used instead of downloading")
# Directory containing libsdrpp_core (the SDR++ build output). Needed only for standalone
# (out-of-tree) builds; in-tree builds get it from the sdrpp_core target.
set(SDRPP_LIB_DIR "" CACHE PATH "Directory containing libsdrpp_core, for standalone builds")

file(GLOB SRC "${CMAKE_CURRENT_SOURCE_DIR}/module/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/core/*.cpp")

if (NOT SDRPP_MODULE_CMAKE)
    set(SDRPP_MODULE_CMAKE "/usr/share/cmake/Modules/sdrpp_module.cmake")
endif ()
include(${SDRPP_MODULE_CMAKE})

target_include_directories(tetranosaurus PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core/")
# sdrpp_module.cmake adds ${SDRPP_CORE_ROOT}/src/ for the SDR++ headers; imgui.h lives in
# the imgui/ subdirectory of that, which the sdrpp_core target exports as PUBLIC in-tree but
# a standalone build does not get. Cover both SDRPP_CORE_ROOT conventions (with and without
# the trailing core/src/ that the in-tree build uses).
target_include_directories(tetranosaurus PRIVATE "${SDRPP_CORE_ROOT}/src/imgui/" "${SDRPP_CORE_ROOT}/imgui/")

# A standalone build does not inherit the sdrpp_core target's PUBLIC include directories and
# linked dependencies, so the SDR++ headers the module includes transitively need their
# external include paths added here — the same set SDR++ core itself uses on Linux/macOS.
find_package(PkgConfig QUIET)
if (PkgConfig_FOUND)
    pkg_check_modules(SDRPP_DEPS QUIET fftw3f volk glfw3 libzstd libcorrect)
    target_include_directories(tetranosaurus PRIVATE ${SDRPP_DEPS_INCLUDE_DIRS})
endif ()
# Fall back to common Homebrew/system locations for anything pkg-config did not find
foreach (_hdr fftw3.h volk/volk.h)
    if (NOT SDRPP_DEPS_FOUND)
        find_path(_SDRPP_HDR_DIR ${_hdr} PATHS /opt/homebrew/include /usr/local/include)
        if (_SDRPP_HDR_DIR)
            target_include_directories(tetranosaurus PRIVATE ${_SDRPP_HDR_DIR})
        endif ()
    endif ()
endforeach ()
# SDR++ backend and bundled-header directories that the core headers reference
foreach (_d "backends/glfw" "backends/glfw/imgui" "libcorrect/include" "std_replacement")
    if (EXISTS "${SDRPP_CORE_ROOT}/${_d}")
        target_include_directories(tetranosaurus PRIVATE "${SDRPP_CORE_ROOT}/${_d}")
    elseif (EXISTS "${SDRPP_CORE_ROOT}/src/${_d}")
        target_include_directories(tetranosaurus PRIVATE "${SDRPP_CORE_ROOT}/src/${_d}")
    endif ()
endforeach ()

# Standalone builds link against the prebuilt libsdrpp_core instead of the in-tree target
if (SDRPP_LIB_DIR)
    target_link_directories(tetranosaurus PRIVATE "${SDRPP_LIB_DIR}")
endif ()

if (ENABLE_ETSI_ACELP)
    find_program(ETSI_PYTHON NAMES python3 python)
    if (NOT ETSI_PYTHON)
        message(FATAL_ERROR "Python 3 is required to fetch the ETSI ACELP tables. Install it, "
                            "or configure with -DENABLE_ETSI_ACELP=OFF for an audio-free build.")
    endif ()
    set(ACELP_GEN_HEADER "${CMAKE_BINARY_DIR}/generated/acelp_tables.h")
    set(_fetch_cmd "${ETSI_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/fetch_etsi_tables.py" "${ACELP_GEN_HEADER}")
    if (ETSI_ACELP_ZIP)
        list(APPEND _fetch_cmd "--zip" "${ETSI_ACELP_ZIP}")
    endif ()
    if (NOT EXISTS "${ACELP_GEN_HEADER}")
        message(STATUS "Fetching ETSI EN 300 395-2 ACELP tables -> ${ACELP_GEN_HEADER}")
        execute_process(COMMAND ${_fetch_cmd} RESULT_VARIABLE _fetch_rc)
        if (NOT _fetch_rc EQUAL 0)
            message(FATAL_ERROR "Failed to generate ${ACELP_GEN_HEADER}. Pass a local archive with "
                                "-DETSI_ACELP_ZIP=<path>, or build audio-free with -DENABLE_ETSI_ACELP=OFF.")
        endif ()
    endif ()
    target_include_directories(tetranosaurus PRIVATE "${CMAKE_BINARY_DIR}/generated")
else ()
    message(STATUS "ENABLE_ETSI_ACELP=OFF: audio-free build, speech decodes to silence")
    target_compile_definitions(tetranosaurus PRIVATE TETRA_NO_ACELP)
endif ()

# DMR, YSF and D-STAR speech uses DVSI vocoders that have no open specification. mbelib decodes
# them, but it is reverse-engineered third-party code, so it is opt-in: with ENABLE_AMBE=ON it is
# fetched at a pinned commit at configure time and compiled into the plugin. OFF (the default)
# still decodes those modes (sync, calls, callsigns, talkgroups) with silent audio.
option(ENABLE_AMBE "Fetch mbelib at configure time and decode DMR/YSF/D-STAR speech" OFF)
if (ENABLE_AMBE)
    find_package(Git REQUIRED)
    set(MBELIB_DIR "${CMAKE_BINARY_DIR}/mbelib-src")
    if (NOT EXISTS "${MBELIB_DIR}/mbelib.c")
        message(STATUS "Fetching mbelib -> ${MBELIB_DIR}")
        execute_process(COMMAND "${GIT_EXECUTABLE}" clone -q https://github.com/szechyjs/mbelib "${MBELIB_DIR}" RESULT_VARIABLE _mbe_rc)
        if (NOT _mbe_rc EQUAL 0)
            message(FATAL_ERROR "Failed to fetch mbelib; configure with -DENABLE_AMBE=OFF to build without DV speech.")
        endif ()
    endif ()
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${MBELIB_DIR}" checkout -q 9a04ed5)
    add_library(tetranosaurus_mbelib OBJECT
        "${MBELIB_DIR}/mbelib.c" "${MBELIB_DIR}/ecc.c" "${MBELIB_DIR}/ambe3600x2400.c"
        "${MBELIB_DIR}/ambe3600x2450.c" "${MBELIB_DIR}/imbe7200x4400.c" "${MBELIB_DIR}/imbe7100x4400.c")
    set_target_properties(tetranosaurus_mbelib PROPERTIES POSITION_INDEPENDENT_CODE ON)
    if (MSVC)
        # mbelib uses M_PI, which MSVC's math.h only defines on request
        target_compile_definitions(tetranosaurus_mbelib PRIVATE _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
    endif ()
    target_link_libraries(tetranosaurus PRIVATE tetranosaurus_mbelib)
    # only the codec wrapper includes mbelib (whose own config.h would shadow SDR++'s)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/core/dvcodec.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES "${MBELIB_DIR}")
    target_compile_definitions(tetranosaurus PRIVATE DV_AMBE)
endif ()

if (MSVC)
    # _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR: VS 2022 17.10+ builds crash on std::mutex when an older msvcp140.dll is loaded
    target_compile_definitions(tetranosaurus PRIVATE NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
elseif (APPLE)
    # The plugin is loaded into the SDR++ process; its symbols come from libsdrpp_core at
    # load time, so undefined symbols must be allowed at link time.
    target_link_options(tetranosaurus PRIVATE -Wl,-undefined,dynamic_lookup)
else ()
    # Bind our own symbols internally so other modules cannot interpose them
    target_link_options(tetranosaurus PRIVATE -Wl,-Bsymbolic)
endif ()
