cmake_minimum_required(VERSION 3.13)
project(tetra_monitor)

# Plain C++17, no dependencies beyond SDR++ itself. Builds out-of-tree (Linux) or in-tree
# as decoder_modules/tetra_monitor (Windows, see windows/build.ps1).
file(GLOB SRC "${CMAKE_CURRENT_SOURCE_DIR}/module/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/core/*.cpp")

if (NOT SDRPP_MODULE_CMAKE)
    set(SDRPP_MODULE_CMAKE "/usr/share/cmake/Modules/sdrpp_module.cmake")
endif ()
include(${SDRPP_MODULE_CMAKE})

target_include_directories(tetra_monitor PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core/")

if (MSVC)
    # _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR: VS 2022 17.10+ builds crash on std::mutex when an older msvcp140.dll is loaded
    target_compile_definitions(tetra_monitor PRIVATE NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
else ()
    # Bind our own symbols internally so other modules cannot interpose them
    target_link_options(tetra_monitor PRIVATE -Wl,-Bsymbolic)
endif ()
