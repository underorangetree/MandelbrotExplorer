cmake_minimum_required(VERSION 3.23)
project(MandelbrotExplorerWasm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(MANDELBROT_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")

add_executable(mandelbrot_core
    wasm_api.cpp
    "${MANDELBROT_SOURCE_DIR}/src/ColorPalette.cpp"
    "${MANDELBROT_SOURCE_DIR}/src/Mandelbrot.cpp"
    "${MANDELBROT_SOURCE_DIR}/src/MandelbrotKernel.cpp"
    "${MANDELBROT_SOURCE_DIR}/src/MandelbrotKernel_scalar.cpp"
    "${MANDELBROT_SOURCE_DIR}/src/MandelbrotPerturbation.cpp"
    "${MANDELBROT_SOURCE_DIR}/src/SeriesApproximation.cpp"
)

target_include_directories(mandelbrot_core PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${MANDELBROT_SOURCE_DIR}/src"
)

# Single-threaded WASM instance: parallelize across tiles in Web Workers
# instead of pthreads/SharedArrayBuffer so static hosts do not need COOP/COEP.
target_compile_definitions(mandelbrot_core PRIVATE
    MANDELBROT_EXPLORER_SINGLE_THREAD=1
)

target_compile_options(mandelbrot_core PRIVATE
    -O3
    -fexceptions
)

target_link_options(mandelbrot_core PRIVATE
    -O3
    -fexceptions
    -sMODULARIZE=1
    -sEXPORT_ES6=1
    -sEXPORT_NAME=createMandelbrotModule
    -sENVIRONMENT=web,worker,node
    -sALLOW_MEMORY_GROWTH=1
    -sFILESYSTEM=0
    -sNO_EXIT_RUNTIME=1
    -sEXPORTED_RUNTIME_METHODS=HEAPU8
    -sEXPORTED_FUNCTIONS=_malloc,_free,_mbw_create,_mbw_destroy,_mbw_last_error,_mbw_set_view,_mbw_color_reset,_mbw_color_set_palette,_mbw_color_set_cycle,_mbw_color_set_smooth,_mbw_color_set_interior,_mbw_color_add_stop,_mbw_color_commit,_mbw_render_region,_mbw_region_data,_mbw_float64_min_step_ulps,_mbw_float32_min_step_ulps,_mbw_animation_zoom
)

set_target_properties(mandelbrot_core PROPERTIES
    OUTPUT_NAME "mandelbrot_core"
)
