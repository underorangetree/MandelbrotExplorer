# Converts a PTX file into a C++ string header. Invoked by the CUDA custom
# commands; keeping the PTX embedded means the executable only needs the
# NVIDIA driver at runtime (no cudart DLL).
if(NOT DEFINED PTX_FILE OR NOT DEFINED OUTPUT_FILE)
    message(FATAL_ERROR "embed_cuda_ptx.cmake requires PTX_FILE and OUTPUT_FILE")
endif()

file(READ "${PTX_FILE}" PTX_CONTENT)
get_filename_component(OUTPUT_DIR "${OUTPUT_FILE}" DIRECTORY)
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
file(WRITE "${OUTPUT_FILE}"
    "// Generated from CudaKernel.cu by cmake/embed_cuda_ptx.cmake; do not edit.\n"
    "#pragma once\n"
    "inline constexpr const char* cuda_mandelbrot_ptx = R\"MB_CUDA_PTX(\n"
    "${PTX_CONTENT}"
    "\n)MB_CUDA_PTX\";\n")
