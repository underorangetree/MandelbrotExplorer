cmake_minimum_required(VERSION 3.23)
cmake_policy(SET CMP0074 NEW)
project(MandelbrotExplorer VERSION 0.8.0
        DESCRIPTION "A Mandelbrot set explorer using OpenCV"
        LANGUAGES C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# With -DMANDELBROT_EXPLORER_WITH_VIDEO=OFF only the dependency-free core
# library and the C ABI are built (used by the Python wheel job).
option(MANDELBROT_EXPLORER_WITH_VIDEO "Build the OpenCV-based video API and the CLI application" ON)
option(MANDELBROT_EXPLORER_WITH_GPU "Build the optional Vulkan compute backend" OFF)
option(MANDELBROT_EXPLORER_WITH_CUDA "Build the optional CUDA compute backend" OFF)
option(MANDELBROT_EXPLORER_WITH_HP "Build high-precision center/reference orbit support (Boost.Multiprecision mpfr_float + MPFR/GMP)" OFF)
option(MANDELBROT_EXPLORER_WITH_GUI "Build the optional GLFW + Dear ImGui GUI preview window (MandelbrotExplorer)" OFF)

if(MANDELBROT_EXPLORER_WITH_VIDEO)
    find_package(OpenCV REQUIRED COMPONENTS core videoio)
endif()
find_package(Threads REQUIRED)

add_library(mandelbrot_explorer_core STATIC
    src/ColorPalette.cpp
    src/ColorPalette.h
    src/CommandLine.cpp
    src/CommandLine.h
    src/ExitStatus.h
    src/BlaTable.cpp
    src/BlaTable.h
    src/SeriesApproximation.cpp
    src/SeriesApproximation.h
    src/SeriesApproximationGpu.h
    src/SecondaryReferenceGpu.h
    src/MandelbrotLimits.h
    src/Mandelbrot.cpp
    src/Mandelbrot.h
    src/MandelbrotKernel.cpp
    src/MandelbrotKernel.h
    src/MandelbrotKernel_scalar.cpp
    src/MandelbrotPerturbation.cpp
    src/RenderBackend.h
    src/RenderSettings.h
    src/ReferenceOrbit.h
    src/ThreadPool.cpp
    src/ThreadPool.h
)
target_include_directories(mandelbrot_explorer_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# The CLI prints this for --version; single-sourced from PROJECT_VERSION.
target_compile_definitions(mandelbrot_explorer_core PRIVATE MANDELBROT_EXPLORER_VERSION="${PROJECT_VERSION}")
# The renderer core is OpenCV-free; only the app and the tests use OpenCV.
target_link_libraries(mandelbrot_explorer_core PUBLIC Threads::Threads)
# The core is linked into the shared C ABI library, so it must be position independent.
set_target_properties(mandelbrot_explorer_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Keep every kernel on the exact operation sequence written in the source.
# Otherwise GCC/Clang may contract a*b+c into an FMA in one kernel but not in
# another, and the kernels stop being bit-identical to the scalar reference.
if(NOT MSVC)
    set_source_files_properties(src/MandelbrotKernel_scalar.cpp src/SeriesApproximation.cpp
        PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

# Per-architecture kernels: only the kernel translation unit gets the arch flags,
# so the rest of the binary stays on the baseline instruction set and can run on
# CPUs that lack the extension. select_kernel() dispatches at runtime.
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _mandelbrot_arch)
if(_mandelbrot_arch MATCHES "x86_64|amd64|x64|i[3-6]86")
    target_sources(mandelbrot_explorer_core PRIVATE
        src/MandelbrotKernel_avx2.cpp
        src/MandelbrotKernel_avx512.cpp
        src/MandelbrotPerturbation_avx2.cpp
        src/MandelbrotPerturbation_avx512.cpp)
    if(MSVC)
        set_source_files_properties(src/MandelbrotKernel_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        set_source_files_properties(src/MandelbrotKernel_avx512.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
        set_source_files_properties(src/MandelbrotPerturbation_avx2.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
        set_source_files_properties(src/MandelbrotPerturbation_avx512.cpp PROPERTIES COMPILE_OPTIONS "/arch:AVX512")
    else()
        set_source_files_properties(src/MandelbrotKernel_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma;-ffp-contract=off")
        set_source_files_properties(src/MandelbrotKernel_avx512.cpp PROPERTIES COMPILE_OPTIONS "-mavx512f;-mfma;-ffp-contract=off")
        set_source_files_properties(src/MandelbrotPerturbation_avx2.cpp PROPERTIES COMPILE_OPTIONS "-mavx2;-mfma;-ffp-contract=off")
        set_source_files_properties(src/MandelbrotPerturbation_avx512.cpp PROPERTIES COMPILE_OPTIONS "-mavx512f;-mfma;-ffp-contract=off")
    endif()
elseif((_mandelbrot_arch MATCHES "aarch64|arm64") AND NOT MSVC)
    target_sources(mandelbrot_explorer_core PRIVATE
        src/MandelbrotKernel_neon.cpp
        src/MandelbrotPerturbation_neon.cpp)
    set_source_files_properties(src/MandelbrotKernel_neon.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
    set_source_files_properties(src/MandelbrotPerturbation_neon.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

# Optional Vulkan compute backend. It lives in its own static library so the
# core stays free of Vulkan dependencies; the CLI links it only when enabled.
if(MANDELBROT_EXPLORER_WITH_GPU)
    find_package(Vulkan QUIET)
    if(NOT Vulkan_FOUND)
        find_path(MANDELBROT_VULKAN_INCLUDE_DIR vulkan/vulkan.h)
        find_library(MANDELBROT_VULKAN_LIBRARY NAMES vulkan-1 vulkan)
        if(NOT MANDELBROT_VULKAN_INCLUDE_DIR OR NOT MANDELBROT_VULKAN_LIBRARY)
            message(FATAL_ERROR "MANDELBROT_EXPLORER_WITH_GPU requires Vulkan headers and the vulkan-1 loader")
        endif()
        add_library(Vulkan::Vulkan UNKNOWN IMPORTED)
        set_target_properties(Vulkan::Vulkan PROPERTIES
            IMPORTED_LOCATION "${MANDELBROT_VULKAN_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${MANDELBROT_VULKAN_INCLUDE_DIR}")
    endif()
    add_library(mandelbrot_explorer_gpu STATIC
        src/VulkanBackend.cpp
        src/VulkanBackend.h
        src/VulkanShaderData.h)
    target_link_libraries(mandelbrot_explorer_gpu PUBLIC mandelbrot_explorer_core Vulkan::Vulkan)
    # Also linked into the C ABI shared library, so it must be position independent.
    set_target_properties(mandelbrot_explorer_gpu PROPERTIES POSITION_INDEPENDENT_CODE ON)

    # Optional convenience target: regenerate the checked-in SPIR-V header.
    # Normal builds use src/VulkanShaderData.h and need no shader compiler.
    find_package(Python3 COMPONENTS Interpreter QUIET)
    find_program(GLSLANG_VALIDATOR NAMES glslangValidator glslang)
    if(Python3_Interpreter_FOUND AND GLSLANG_VALIDATOR)
        add_custom_target(vulkan_shaders
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/embed_spirv.py
                    --glslang ${GLSLANG_VALIDATOR}
                    --output ${CMAKE_CURRENT_SOURCE_DIR}/src/VulkanShaderData.h
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            COMMENT "Regenerating Vulkan shader SPIR-V")
    endif()
endif()

# Optional CUDA compute backend. The kernel is compiled to PTX at build time
# and embedded; the CUDA driver API is loaded dynamically at runtime, so the
# executable only needs the NVIDIA driver (no cudart DLL).
if(MANDELBROT_EXPLORER_WITH_CUDA)
    include(CheckLanguage)
    check_language(CUDA)
    if(NOT CMAKE_CUDA_COMPILER)
        message(FATAL_ERROR "MANDELBROT_EXPLORER_WITH_CUDA requires the NVIDIA CUDA Toolkit (nvcc)")
    endif()
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)

    set(MANDELBROT_CUDA_PTX_ARCH "compute_75" CACHE STRING
        "CUDA PTX target passed to nvcc -arch for the embedded Mandelbrot kernel")
    set(_mandelbrot_cuda_ptx "${CMAKE_CURRENT_BINARY_DIR}/mandelbrot_cuda.ptx")
    set(_mandelbrot_cuda_header "${CMAKE_CURRENT_BINARY_DIR}/CudaPtxData.h")
    set(_mandelbrot_cuda_host_flags)
    if(MSVC)
        set(_mandelbrot_cuda_host_flags -Xcompiler /utf-8)
    endif()
    add_custom_command(
        OUTPUT "${_mandelbrot_cuda_ptx}"
        COMMAND "${CMAKE_CUDA_COMPILER}" -ptx -O3 -std=c++17 -arch=${MANDELBROT_CUDA_PTX_ARCH}
                -ccbin "${CMAKE_CXX_COMPILER}"
                ${_mandelbrot_cuda_host_flags}
                -o "${_mandelbrot_cuda_ptx}"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/CudaKernel.cu"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/CudaKernel.cu"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/SeriesApproximationGpu.h"
                "${CMAKE_CURRENT_SOURCE_DIR}/src/SecondaryReferenceGpu.h"
        COMMENT "Compiling CUDA kernel to PTX")
    add_custom_command(
        OUTPUT "${_mandelbrot_cuda_header}"
        COMMAND ${CMAKE_COMMAND}
                -DPTX_FILE=${_mandelbrot_cuda_ptx}
                -DOUTPUT_FILE=${_mandelbrot_cuda_header}
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_cuda_ptx.cmake"
        DEPENDS "${_mandelbrot_cuda_ptx}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_cuda_ptx.cmake"
        COMMENT "Embedding CUDA PTX")
    add_library(mandelbrot_explorer_cuda STATIC
        src/CudaBackend.cpp
        src/CudaBackend.h
        "${_mandelbrot_cuda_header}")
    target_include_directories(mandelbrot_explorer_cuda PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}"
        ${CUDAToolkit_INCLUDE_DIRS})
    if(MSVC)
        target_compile_options(mandelbrot_explorer_cuda PRIVATE /utf-8)
    endif()
    target_link_libraries(mandelbrot_explorer_cuda PUBLIC mandelbrot_explorer_core)
    # Also linked into the C ABI shared library, so it must be position independent.
    set_target_properties(mandelbrot_explorer_cuda PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# Optional high-precision reference orbit support. It is a separate static
# library linked only into the CLI/tests, so the core and the C ABI shared
# library stay free of MPFR/GMP runtime dependencies.
if(MANDELBROT_EXPLORER_WITH_HP)
    find_path(MANDELBROT_BOOST_INCLUDE_DIR boost/multiprecision/mpfr.hpp
        HINTS /opt/homebrew/opt/boost/include /usr/local/opt/boost/include)
    find_path(MANDELBROT_MPFR_INCLUDE_DIR mpfr.h
        HINTS /opt/homebrew/opt/mpfr/include /usr/local/opt/mpfr/include)
    find_path(MANDELBROT_GMP_INCLUDE_DIR gmp.h
        HINTS /opt/homebrew/opt/gmp/include /usr/local/opt/gmp/include
        PATH_SUFFIXES x86_64-linux-gnu aarch64-linux-gnu)
    find_library(MANDELBROT_MPFR_LIBRARY NAMES mpfr
        HINTS /opt/homebrew/opt/mpfr/lib /usr/local/opt/mpfr/lib
        PATH_SUFFIXES x86_64-linux-gnu aarch64-linux-gnu)
    find_library(MANDELBROT_GMP_LIBRARY NAMES gmp
        HINTS /opt/homebrew/opt/gmp/lib /usr/local/opt/gmp/lib
        PATH_SUFFIXES x86_64-linux-gnu aarch64-linux-gnu)
    if(NOT MANDELBROT_BOOST_INCLUDE_DIR OR NOT MANDELBROT_MPFR_INCLUDE_DIR OR
       NOT MANDELBROT_GMP_INCLUDE_DIR OR NOT MANDELBROT_MPFR_LIBRARY OR
       NOT MANDELBROT_GMP_LIBRARY)
        message(FATAL_ERROR
            "MANDELBROT_EXPLORER_WITH_HP requires Boost.Multiprecision headers and "
            "the MPFR/GMP libraries (vcpkg: boost-multiprecision mpfr; "
            "Linux: libboost-dev libmpfr-dev libgmp-dev; macOS: brew install boost mpfr gmp)")
    endif()
    add_library(mandelbrot_explorer_hp STATIC
        src/HighPrecision.cpp
        src/HighPrecision.h
        src/ReferenceOrbit.h)
    target_include_directories(mandelbrot_explorer_hp SYSTEM PRIVATE
        ${MANDELBROT_BOOST_INCLUDE_DIR}
        ${MANDELBROT_MPFR_INCLUDE_DIR}
        ${MANDELBROT_GMP_INCLUDE_DIR})
    target_link_libraries(mandelbrot_explorer_hp PUBLIC mandelbrot_explorer_core)
    target_link_libraries(mandelbrot_explorer_hp PRIVATE
        ${MANDELBROT_MPFR_LIBRARY}
        ${MANDELBROT_GMP_LIBRARY})
    target_compile_definitions(mandelbrot_explorer_hp PUBLIC MANDELBROT_EXPLORER_WITH_HP=1)
    if(MSVC)
        # Boost/GMP headers produce level-4 conversion/unsigned-negation
        # warnings that are not actionable in this wrapper.
        target_compile_options(mandelbrot_explorer_hp PRIVATE /wd4146 /wd4267 /external:W0)
    endif()
    set_target_properties(mandelbrot_explorer_hp PROPERTIES POSITION_INDEPENDENT_CODE ON)

    add_executable(strategy_benchmark tests/strategy_benchmark.cpp)
    target_link_libraries(strategy_benchmark PRIVATE
        mandelbrot_explorer_core
        mandelbrot_explorer_hp)
    if(MANDELBROT_EXPLORER_WITH_GPU)
        target_link_libraries(strategy_benchmark PRIVATE mandelbrot_explorer_gpu)
        target_compile_definitions(strategy_benchmark PRIVATE MANDELBROT_EXPLORER_WITH_GPU=1)
    endif()
    if(MANDELBROT_EXPLORER_WITH_CUDA)
        target_link_libraries(strategy_benchmark PRIVATE mandelbrot_explorer_cuda)
        target_compile_definitions(strategy_benchmark PRIVATE MANDELBROT_EXPLORER_WITH_CUDA=1)
    endif()
    if(MSVC)
        target_compile_definitions(strategy_benchmark PRIVATE _CRT_SECURE_NO_WARNINGS)
    endif()
endif()

# Unified config file and preview persistence use vendored toml++ (header-only).
# Kept out of mandelbrot_explorer_core so the core and C ABI stay free of the
# TOML header; CLI and preview targets link this library.
add_library(mandelbrot_explorer_config STATIC
    src/ConfigFile.cpp
    src/ConfigFile.h
    src/TomlConfigHelpers.h
    src/PreviewConfig.cpp
    src/PreviewConfig.h)
target_link_libraries(mandelbrot_explorer_config PUBLIC mandelbrot_explorer_core)
target_include_directories(mandelbrot_explorer_config SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tomlplusplus)
set_target_properties(mandelbrot_explorer_config PROPERTIES POSITION_INDEPENDENT_CODE ON)

# UI-independent progressive preview renderer and controller. It is a
# separate static library (not part of the dependency-free core/C ABI) so
# headless tests and the optional preview window can share it without pulling
# GLFW/OpenGL/ImGui into the core targets.
add_library(mandelbrot_explorer_preview_core STATIC
    src/ProgressiveRenderer.cpp
    src/ProgressiveRenderer.h
    src/PreviewController.cpp
    src/PreviewController.h
    src/PreviewImageExport.cpp
    src/PreviewImageExport.h
    src/PreviewSelftest.cpp
    src/PreviewSelftest.h)
target_link_libraries(mandelbrot_explorer_preview_core PUBLIC mandelbrot_explorer_core mandelbrot_explorer_config)
if(MANDELBROT_EXPLORER_WITH_GPU)
    target_link_libraries(mandelbrot_explorer_preview_core PUBLIC mandelbrot_explorer_gpu)
    target_compile_definitions(mandelbrot_explorer_preview_core PRIVATE MANDELBROT_EXPLORER_WITH_GPU=1)
endif()
if(MANDELBROT_EXPLORER_WITH_CUDA)
    target_link_libraries(mandelbrot_explorer_preview_core PUBLIC mandelbrot_explorer_cuda)
    target_compile_definitions(mandelbrot_explorer_preview_core PRIVATE MANDELBROT_EXPLORER_WITH_CUDA=1)
endif()
if(MANDELBROT_EXPLORER_WITH_HP)
    target_link_libraries(mandelbrot_explorer_preview_core PUBLIC mandelbrot_explorer_hp)
endif()
set_target_properties(mandelbrot_explorer_preview_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Optional OpenCV-based video export for the preview window. It stays a
# separate static library so the headless preview core does not depend on
# OpenCV; the GUI links it only when MANDELBROT_EXPLORER_WITH_VIDEO is ON.
if(MANDELBROT_EXPLORER_WITH_VIDEO)
    add_library(mandelbrot_explorer_preview_video STATIC
        src/PreviewVideoExport.cpp
        src/PreviewVideoExport.h)
    target_link_libraries(mandelbrot_explorer_preview_video PUBLIC
        mandelbrot_explorer_preview_core
        ${OpenCV_LIBS})
    target_compile_definitions(mandelbrot_explorer_preview_video PUBLIC
        MANDELBROT_EXPLORER_PREVIEW_VIDEO=1)
    set_target_properties(mandelbrot_explorer_preview_video PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# Shared library with a C ABI, callable from other languages through FFI.
add_library(mandelbrot_explorer SHARED
    src/MandelbrotC.cpp
    include/mandelbrot_explorer/mandelbrot_explorer.h)
target_link_libraries(mandelbrot_explorer PRIVATE mandelbrot_explorer_core)
if(MANDELBROT_EXPLORER_WITH_GPU)
    target_link_libraries(mandelbrot_explorer PRIVATE mandelbrot_explorer_gpu)
    target_compile_definitions(mandelbrot_explorer PRIVATE MANDELBROT_EXPLORER_WITH_GPU=1)
endif()
if(MANDELBROT_EXPLORER_WITH_CUDA)
    target_link_libraries(mandelbrot_explorer PRIVATE mandelbrot_explorer_cuda)
    target_compile_definitions(mandelbrot_explorer PRIVATE MANDELBROT_EXPLORER_WITH_CUDA=1)
endif()
target_include_directories(mandelbrot_explorer PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_definitions(mandelbrot_explorer PRIVATE
    MANDELBROT_EXPLORER_BUILD
    MANDELBROT_EXPLORER_VERSION="${PROJECT_VERSION}")
set_target_properties(mandelbrot_explorer PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR})

include(CMakePackageConfigHelpers)
install(TARGETS mandelbrot_explorer
    EXPORT MandelbrotExplorerTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES include/mandelbrot_explorer/mandelbrot_explorer.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/mandelbrot_explorer)

if(MANDELBROT_EXPLORER_WITH_VIDEO)
    # Video export lives in a separate OpenCV-based library so the core C ABI stays
    # dependency-free.
    add_library(mandelbrot_explorer_video SHARED
        src/MandelbrotVideoC.cpp
        include/mandelbrot_explorer/video.h)
    target_link_libraries(mandelbrot_explorer_video PRIVATE mandelbrot_explorer_core ${OpenCV_LIBS})
    if(MANDELBROT_EXPLORER_WITH_GPU)
        target_link_libraries(mandelbrot_explorer_video PRIVATE mandelbrot_explorer_gpu)
        target_compile_definitions(mandelbrot_explorer_video PRIVATE MANDELBROT_EXPLORER_WITH_GPU=1)
    endif()
    if(MANDELBROT_EXPLORER_WITH_CUDA)
        target_link_libraries(mandelbrot_explorer_video PRIVATE mandelbrot_explorer_cuda)
        target_compile_definitions(mandelbrot_explorer_video PRIVATE MANDELBROT_EXPLORER_WITH_CUDA=1)
    endif()
    target_include_directories(mandelbrot_explorer_video PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_compile_definitions(mandelbrot_explorer_video PRIVATE MANDELBROT_EXPLORER_VIDEO_BUILD)
    set_target_properties(mandelbrot_explorer_video PROPERTIES
        VERSION ${PROJECT_VERSION}
        SOVERSION ${PROJECT_VERSION_MAJOR})
    install(TARGETS mandelbrot_explorer_video
        EXPORT MandelbrotExplorerTargets
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(FILES include/mandelbrot_explorer/video.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/mandelbrot_explorer)

    add_executable(MandelbrotExplorerCLI src/main.cpp)
    target_link_libraries(MandelbrotExplorerCLI PRIVATE mandelbrot_explorer_core mandelbrot_explorer_config ${OpenCV_LIBS})
    if(MANDELBROT_EXPLORER_WITH_GPU)
        target_link_libraries(MandelbrotExplorerCLI PRIVATE mandelbrot_explorer_gpu)
        target_compile_definitions(MandelbrotExplorerCLI PRIVATE MANDELBROT_EXPLORER_WITH_GPU=1)
    endif()
    if(MANDELBROT_EXPLORER_WITH_CUDA)
        target_link_libraries(MandelbrotExplorerCLI PRIVATE mandelbrot_explorer_cuda)
        target_compile_definitions(MandelbrotExplorerCLI PRIVATE MANDELBROT_EXPLORER_WITH_CUDA=1)
    endif()
    if(MANDELBROT_EXPLORER_WITH_HP)
        target_link_libraries(MandelbrotExplorerCLI PRIVATE mandelbrot_explorer_hp)
    endif()
    install(TARGETS MandelbrotExplorerCLI RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    # On Windows the OpenCV runtime and its own dependencies must sit next to
    # the executable. With the vcpkg toolchain, enabling
    # X_VCPKG_APPLOCAL_DEPS_INSTALL (the Windows presets do) copies the same
    # app-local set the build tree gets during `cmake --install`; other setups
    # can use $<TARGET_RUNTIME_DLLS:MandelbrotExplorerCLI> or put OpenCV's bin
    # directory on PATH.
endif()

# Optional preview window: GLFW + Dear ImGui (OpenGL3) + glad/OpenGL. The
# window only uploads RGB frames produced by PreviewController; the rendering
# worker and GPU backends stay independent of the GUI libraries.
if(MANDELBROT_EXPLORER_WITH_GUI)
    find_package(glfw3 CONFIG REQUIRED)
    find_package(glad CONFIG REQUIRED)
    find_package(imgui CONFIG REQUIRED)
    find_package(OpenGL REQUIRED)
    find_path(MANDELBROT_IMGUI_BACKEND_INCLUDE_DIR imgui_impl_glfw.h)
    find_path(MANDELBROT_IMGUI_OPENGL3_INCLUDE_DIR imgui_impl_opengl3.h)
    if(NOT MANDELBROT_IMGUI_BACKEND_INCLUDE_DIR OR NOT MANDELBROT_IMGUI_OPENGL3_INCLUDE_DIR)
        message(FATAL_ERROR
            "MANDELBROT_EXPLORER_WITH_GUI requires Dear ImGui with the GLFW and OpenGL3 "
            "backends (vcpkg: imgui[glfw-binding,opengl3-binding]). Also install "
            "glfw3 and glad.")
    endif()
    add_executable(MandelbrotExplorer src/PreviewApp.cpp)
    target_link_libraries(MandelbrotExplorer PRIVATE
        mandelbrot_explorer_preview_core
        imgui::imgui
        glfw
        glad::glad
        OpenGL::GL)
    if(TARGET mandelbrot_explorer_preview_video)
        target_link_libraries(MandelbrotExplorer PRIVATE mandelbrot_explorer_preview_video)
    endif()
    if(MSVC)
        target_compile_definitions(MandelbrotExplorer PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        # The interface contains UTF-8 Chinese string literals; /utf-8 makes
        # MSVC use UTF-8 as both the source and execution character set.
        target_compile_options(MandelbrotExplorer PRIVATE /utf-8)
    endif()
    if(WIN32)
        target_link_libraries(MandelbrotExplorer PRIVATE user32 imm32)
    endif()
    install(TARGETS MandelbrotExplorer RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# CMake package: consumers install this project and use
#   find_package(MandelbrotExplorer CONFIG REQUIRED)
#   target_link_libraries(app PRIVATE MandelbrotExplorer::mandelbrot_explorer)
# The video target is only present when MANDELBROT_EXPLORER_WITH_VIDEO is ON.
install(EXPORT MandelbrotExplorerTargets
    NAMESPACE MandelbrotExplorer::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MandelbrotExplorer)
configure_package_config_file(cmake/MandelbrotExplorerConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/MandelbrotExplorerConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MandelbrotExplorer)
# 0.x releases may break between minor versions.
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/MandelbrotExplorerConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/MandelbrotExplorerConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/MandelbrotExplorerConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/MandelbrotExplorer)

set(_mandelbrot_targets mandelbrot_explorer_core mandelbrot_explorer_config mandelbrot_explorer mandelbrot_explorer_preview_core)
if(MANDELBROT_EXPLORER_WITH_VIDEO)
    list(APPEND _mandelbrot_targets mandelbrot_explorer_preview_video)
endif()
if(MANDELBROT_EXPLORER_WITH_GUI)
    list(APPEND _mandelbrot_targets MandelbrotExplorer)
endif()
if(MANDELBROT_EXPLORER_WITH_GPU)
    list(APPEND _mandelbrot_targets mandelbrot_explorer_gpu)
endif()
if(MANDELBROT_EXPLORER_WITH_CUDA)
    list(APPEND _mandelbrot_targets mandelbrot_explorer_cuda)
endif()
if(MANDELBROT_EXPLORER_WITH_HP)
    list(APPEND _mandelbrot_targets mandelbrot_explorer_hp strategy_benchmark)
endif()
if(MANDELBROT_EXPLORER_WITH_VIDEO)
    list(APPEND _mandelbrot_targets mandelbrot_explorer_video MandelbrotExplorerCLI)
endif()

foreach(target IN LISTS _mandelbrot_targets)
    if(MSVC)
        target_compile_options(${target} PRIVATE
            /W4
            $<$<CONFIG:RELEASE>:/O2>
            $<$<CONFIG:RelWithDebInfo>:/O2 /Zi>
            $<$<CONFIG:DEBUG>:/Zi /Od>
            $<$<CONFIG:MinSizeRel>:/O1>
        )
    else()
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Werror
            $<$<CONFIG:RELEASE>:-O2>
            $<$<CONFIG:RelWithDebInfo>:-O2 -g>
            $<$<CONFIG:DEBUG>:-g -O0>
            $<$<CONFIG:MinSizeRel>:-Os>
        )
    endif()
endforeach()

include(CTest)
if(BUILD_TESTING)
    add_executable(c_api_smoke tests/c_api_smoke.c)
    target_link_libraries(c_api_smoke PRIVATE mandelbrot_explorer)
    set_target_properties(c_api_smoke PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
    add_test(NAME c_api COMMAND c_api_smoke)

    if(MANDELBROT_EXPLORER_WITH_HP)
        add_executable(high_precision_tests tests/high_precision_tests.cpp)
        target_link_libraries(high_precision_tests PRIVATE
            mandelbrot_explorer_core
            mandelbrot_explorer_hp)
        add_test(NAME high_precision COMMAND high_precision_tests)
    endif()

    add_executable(preview_tests tests/preview_tests.cpp)
    target_link_libraries(preview_tests PRIVATE mandelbrot_explorer_preview_core)
    add_test(NAME preview COMMAND preview_tests)

    if(MANDELBROT_EXPLORER_WITH_VIDEO)
        add_executable(preview_video_tests tests/preview_video_tests.cpp)
        target_link_libraries(preview_video_tests PRIVATE
            mandelbrot_explorer_preview_video
            ${OpenCV_LIBS})
        add_test(NAME preview_video_export COMMAND preview_video_tests)
        set_tests_properties(preview_video_export PROPERTIES SKIP_RETURN_CODE 3)
    endif()

    if(MANDELBROT_EXPLORER_WITH_GUI)
        add_test(NAME preview_selftest COMMAND MandelbrotExplorer --selftest)
    endif()

    # Python binding self-test (skipped with exit code 3 when numpy is absent or
    # the optional video library was not built).
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME python_binding
                 COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/bindings/python/selftest.py
                         --library $<TARGET_FILE:mandelbrot_explorer>)
        set_tests_properties(python_binding PROPERTIES SKIP_RETURN_CODE 3)
    endif()

    if(MANDELBROT_EXPLORER_WITH_GPU OR MANDELBROT_EXPLORER_WITH_CUDA)
        add_executable(gpu_tests tests/gpu_tests.cpp)
        target_link_libraries(gpu_tests PRIVATE mandelbrot_explorer_core)
        if(MANDELBROT_EXPLORER_WITH_GPU)
            target_link_libraries(gpu_tests PRIVATE mandelbrot_explorer_gpu)
            target_compile_definitions(gpu_tests PRIVATE MANDELBROT_EXPLORER_WITH_GPU=1)
        endif()
        if(MANDELBROT_EXPLORER_WITH_CUDA)
            target_link_libraries(gpu_tests PRIVATE mandelbrot_explorer_cuda)
            target_compile_definitions(gpu_tests PRIVATE MANDELBROT_EXPLORER_WITH_CUDA=1)
        endif()
        add_test(NAME gpu_backend COMMAND gpu_tests)
        # Exit code 3 = no usable GPU backend: skipped, like the video backend.
        set_tests_properties(gpu_backend PROPERTIES SKIP_RETURN_CODE 3)
    endif()

    if(MANDELBROT_EXPLORER_WITH_VIDEO)
        add_executable(mandelbrot_tests tests/mandelbrot_tests.cpp)
        target_link_libraries(mandelbrot_tests PRIVATE mandelbrot_explorer_core mandelbrot_explorer_config ${OpenCV_LIBS})
        add_test(NAME unit COMMAND mandelbrot_tests)

        add_executable(mandelbrot_benchmark tests/benchmark.cpp)
        target_link_libraries(mandelbrot_benchmark PRIVATE mandelbrot_explorer_core ${OpenCV_LIBS})
        if(MANDELBROT_EXPLORER_WITH_GPU)
            target_link_libraries(mandelbrot_benchmark PRIVATE mandelbrot_explorer_gpu)
            target_compile_definitions(mandelbrot_benchmark PRIVATE MANDELBROT_EXPLORER_WITH_GPU=1)
        endif()
        if(MANDELBROT_EXPLORER_WITH_CUDA)
            target_link_libraries(mandelbrot_benchmark PRIVATE mandelbrot_explorer_cuda)
            target_compile_definitions(mandelbrot_benchmark PRIVATE MANDELBROT_EXPLORER_WITH_CUDA=1)
        endif()

        add_executable(video_api_smoke tests/video_api_smoke.c)
        target_link_libraries(video_api_smoke PRIVATE mandelbrot_explorer_video)
        set_target_properties(video_api_smoke PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
        add_test(NAME video_api COMMAND video_api_smoke)
        # Exit code 3 = no usable video backend: skipped.
        set_tests_properties(video_api PROPERTIES SKIP_RETURN_CODE 3)

        add_test(NAME cli_help COMMAND MandelbrotExplorerCLI --help)
        add_test(NAME cli_version COMMAND MandelbrotExplorerCLI --version)
        add_test(NAME cli_export_config
                 COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1
                         --easing linear --export-config ctest_config.toml)
        set_tests_properties(cli_export_config PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})

        add_test(NAME cli_invalid_size COMMAND MandelbrotExplorerCLI -s 0x0)
        set_tests_properties(cli_invalid_size PROPERTIES WILL_FAIL TRUE)

        # On x86 the NEON kernel is not compiled in: run() must reject it before
        # opening the video writer (on aarch64, NEON is the native kernel).
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64|i.86")
            add_test(NAME cli_kernel_unavailable COMMAND MandelbrotExplorerCLI --kernel neon)
            set_tests_properties(cli_kernel_unavailable PROPERTIES WILL_FAIL TRUE)
        endif()

        add_test(NAME cli_small_render COMMAND MandelbrotExplorerCLI -s 320x240 --maxiter 16 --fps 1 --duration 1 -o ctest_out.mp4)
        # ExitStatus::VideoWriterError == 3: treated as "skipped" so the test does not
        # fail on OpenCV builds without a usable video writer backend.
        set_tests_properties(cli_small_render PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3)

        add_test(NAME cli_custom_view COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --center -0.75,0.1 --start-zoom 2 --end-zoom 4 -o ctest_view.mp4)
        set_tests_properties(cli_custom_view PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3)

        # 5 linear frames with a 4x per-frame ratio: frame reuse activates for
        # the 6.25% bit-identical grid points and reports its ratio.
        add_test(NAME cli_frame_reuse
                 COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 16 --fps 5 --duration 1
                         --start-zoom 1 --end-zoom 256 --easing linear
                         --backend cpu --force-direct -o ctest_frame_reuse.mp4)
        set_tests_properties(cli_frame_reuse PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3
            PASS_REGULAR_EXPRESSION "Frame reuse: 4x zoom ratio")

        add_test(NAME cli_float32 COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --precision float32 -o ctest_float32.mp4)
        set_tests_properties(cli_float32 PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3
            ENVIRONMENT "COLUMNS=10")

        add_test(NAME cli_double_single COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --precision double-single -o ctest_double_single.mp4)
        set_tests_properties(cli_double_single PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3
            ENVIRONMENT "COLUMNS=10")

        add_test(NAME cli_palette COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --palette grayscale --backend cpu -o ctest_palette.mp4)
        set_tests_properties(cli_palette PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3
            ENVIRONMENT "COLUMNS=10")

        # SIGINT must stop the frame loop, drain the writer and exit cleanly.
        if(UNIX)
            add_test(NAME cli_sigint
                     COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_sigint.sh
                             $<TARGET_FILE:MandelbrotExplorerCLI> ctest_sigint.mp4)
            set_tests_properties(cli_sigint PROPERTIES
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                TIMEOUT 60)
        endif()

        # A pseudo-terminal exercises the terminal-width detection (the
        # non-TTY path is covered by the other CLI tests).
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            find_program(SCRIPT_EXECUTABLE script)
            if(SCRIPT_EXECUTABLE)
                add_test(NAME cli_tty
                         COMMAND ${SCRIPT_EXECUTABLE} -qec
                                 "$<TARGET_FILE:MandelbrotExplorerCLI> -s 32x32 --maxiter 4 --fps 2 --duration 1 -o ctest_tty.mp4"
                                 /dev/null)
                set_tests_properties(cli_tty PROPERTIES
                    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                    SKIP_RETURN_CODE 3)
            endif()
        endif()

        # AUTO must fall back to the CPU on builds without a GPU backend.
        add_test(NAME cli_backend_auto COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --backend auto -o ctest_backend_auto.mp4)
        # The device index is accepted with the CPU backend and validated.
        add_test(NAME cli_device_cpu COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --backend cpu --device 0 -o ctest_device.mp4)
        add_test(NAME cli_device_invalid COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --device -2 -o ctest_device_invalid.mp4)

        # Float32 coordinates are rounded once; at these zooms the warning path
        # in main.cpp reports either quantization (<2 ULP) or collapsed pixels.
        add_test(NAME cli_float32_quantized COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --precision float32 --center -0.5,0 --start-zoom 1000000 --end-zoom 1000000 -o ctest_float32_quantized.mp4)
        add_test(NAME cli_float32_collapse COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --precision float32 --center -0.5,0 --start-zoom 100000000 --end-zoom 100000000 -o ctest_float32_collapse.mp4)

        # Deep zoom with the optional MPFR reference orbit and perturbation path.
        if(MANDELBROT_EXPLORER_WITH_HP)
            add_test(NAME cli_high_precision
                     COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 64 --fps 1 --duration 1
                             --start-zoom 1e16 --end-zoom 1e16 -o ctest_hp.mp4)
            set_tests_properties(cli_high_precision PROPERTIES
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                SKIP_RETURN_CODE 3)
            add_test(NAME cli_high_precision_bla
                     COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 256 --fps 1 --duration 1
                             --start-zoom 1e16 --end-zoom 1e16 -o ctest_hp_bla.mp4)
            set_tests_properties(cli_high_precision_bla PROPERTIES
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                SKIP_RETURN_CODE 3)
        endif()

        # Ask the encoder for a quality it may not support and for an output
        # path that cannot be opened; both must fail gracefully.
        add_test(NAME cli_codec_quality COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 --codec mjpg --quality 50 -o ctest_quality.avi)
        add_test(NAME cli_unwritable_output COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 8 --fps 2 --duration 1 -o no_such_directory/ctest_out.mp4)

        set_tests_properties(cli_backend_auto cli_float32_quantized cli_float32_collapse cli_codec_quality PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3)
        set_tests_properties(cli_device_cpu PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            SKIP_RETURN_CODE 3)
        set_tests_properties(cli_device_invalid PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            WILL_FAIL TRUE)
        # ExitStatus::VideoWriterError (3) is expected, not a skip.
        set_tests_properties(cli_unwritable_output PROPERTIES
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            WILL_FAIL TRUE)

        # Without a GPU backend an explicit request must exit with
        # ExitStatus::GpuUnavailable instead of silently using the CPU.
        if(NOT MANDELBROT_EXPLORER_WITH_GPU AND NOT MANDELBROT_EXPLORER_WITH_CUDA)
            foreach(requested_backend cuda vulkan gpu)
                add_test(NAME cli_backend_${requested_backend}
                         COMMAND MandelbrotExplorerCLI -s 32x32 --maxiter 4 --fps 1 --duration 1
                                 --backend ${requested_backend} --device 0 -o ctest_backend_${requested_backend}.mp4)
                set_tests_properties(cli_backend_${requested_backend} PROPERTIES
                    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                    WILL_FAIL TRUE)
            endforeach()
        endif()

        if(MANDELBROT_EXPLORER_WITH_GPU)
            add_test(NAME cli_vulkan COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 16 --fps 2 --duration 1 --backend vulkan --device 0 --precision float32 -o ctest_vulkan.mp4)
            # Exit code 6 = no usable Vulkan backend: skipped.
            set_tests_properties(cli_vulkan PROPERTIES
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                SKIP_RETURN_CODE 6)
        endif()

        if(MANDELBROT_EXPLORER_WITH_CUDA)
            add_test(NAME cli_cuda COMMAND MandelbrotExplorerCLI -s 64x64 --maxiter 16 --fps 2 --duration 1 --backend cuda --device 0 --precision float32 -o ctest_cuda.mp4)
            set_tests_properties(cli_cuda PROPERTIES
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
                SKIP_RETURN_CODE 6)
        endif()
    endif()
endif()

# cpack packages the install tree (application, libraries, headers, CMake
# package) into a ZIP on Windows and a TGZ elsewhere; on Windows the bundle
# also carries the OpenCV runtime because of X_VCPKG_APPLOCAL_DEPS_INSTALL.
set(CPACK_PACKAGE_NAME "MandelbrotExplorer")
set(CPACK_PACKAGE_VENDOR "underorangetree")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Mandelbrot set zoom video generator with runtime-dispatched SIMD rendering")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/underorangetree/MandelbrotExplorer")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_SYSTEM_NAME "${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
if(WIN32)
    set(CPACK_GENERATOR "ZIP")
else()
    set(CPACK_GENERATOR "TGZ")
endif()
include(CPack)
