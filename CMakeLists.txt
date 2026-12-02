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

file(GLOB SRC "${CMAKE_CURRENT_SOURCE_DIR}/module/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/core/*.cpp")

if (NOT SDRPP_MODULE_CMAKE)
    set(SDRPP_MODULE_CMAKE "/usr/share/cmake/Modules/sdrpp_module.cmake")
endif ()
include(${SDRPP_MODULE_CMAKE})

target_include_directories(tetranosaurus PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core/")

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

if (MSVC)
    # _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR: VS 2022 17.10+ builds crash on std::mutex when an older msvcp140.dll is loaded
    target_compile_definitions(tetranosaurus PRIVATE NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
else ()
    # Bind our own symbols internally so other modules cannot interpose them
    target_link_options(tetranosaurus PRIVATE -Wl,-Bsymbolic)
endif ()
