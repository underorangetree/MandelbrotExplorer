#include "CudaBackend.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>
#include <cuda.h>
#include "CudaPtxData.h"
#include "ColorPalette.h"
#include "SecondaryReferenceGpu.h"
#include "SeriesApproximationGpu.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

static_assert(sizeof(mandelbrot::BlaEntry) == 48,
              "BlaEntry layout must match mandelbrot_bla_f64");

constexpr std::size_t smooth_table_word_count =
    static_cast<std::size_t>(mandelbrot::smooth_table_segments) + 1;

auto color_map_word_count(int max_iterations) -> std::size_t {
    return static_cast<std::size_t>(max_iterations) + 1 + smooth_table_word_count;
}

void pack_cuda_color_map(const std::array<std::uint8_t, 3>* color_map, int max_iterations,
                         std::vector<std::uint32_t>& packed) {
    packed.resize(color_map_word_count(max_iterations));
    for (int index = 0; index <= max_iterations; ++index) {
        const std::array<std::uint8_t, 3>& color = color_map[index];
        packed[static_cast<std::size_t>(index)] =
            static_cast<std::uint32_t>(color[0]) |
            (static_cast<std::uint32_t>(color[1]) << 8) |
            (static_cast<std::uint32_t>(color[2]) << 16);
    }
    const auto& table = mandelbrot::smooth_table();
    std::uint32_t* const target =
        packed.data() + static_cast<std::size_t>(max_iterations) + 1;
    for (std::size_t index = 0; index < smooth_table_word_count; ++index) {
        const float value = table[index];
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        target[index] = bits;
    }
}

using CuInit = CUresult (CUDAAPI*)(unsigned int);
using CuDeviceGetCount = CUresult (CUDAAPI*)(int*);
using CuDeviceGet = CUresult (CUDAAPI*)(CUdevice*, int);
using CuDeviceGetName = CUresult (CUDAAPI*)(char*, int, CUdevice);
using CuDeviceGetAttribute = CUresult (CUDAAPI*)(int*, CUdevice_attribute, CUdevice);
using CuCtxCreate = CUresult (CUDAAPI*)(CUcontext*, unsigned int, CUdevice);
using CuCtxDestroy = CUresult (CUDAAPI*)(CUcontext);
using CuCtxSynchronize = CUresult (CUDAAPI*)();
using CuModuleLoadDataEx = CUresult (CUDAAPI*)(CUmodule*, const void*, unsigned int, CUjit_option*, void**);
using CuModuleUnload = CUresult (CUDAAPI*)(CUmodule);
using CuModuleGetFunction = CUresult (CUDAAPI*)(CUfunction*, CUmodule, const char*);
using CuMemAlloc = CUresult (CUDAAPI*)(CUdeviceptr*, std::size_t);
using CuMemFree = CUresult (CUDAAPI*)(CUdeviceptr);
using CuMemcpyHtoD = CUresult (CUDAAPI*)(CUdeviceptr, const void*, std::size_t);
using CuMemcpyDtoH = CUresult (CUDAAPI*)(void*, CUdeviceptr, std::size_t);
using CuMemHostAlloc = CUresult (CUDAAPI*)(void**, std::size_t, unsigned int);
using CuMemFreeHost = CUresult (CUDAAPI*)(void*);
using CuMemGetInfo = CUresult (CUDAAPI*)(std::size_t*, std::size_t*);
using CuLaunchKernel = CUresult (CUDAAPI*)(CUfunction, unsigned int, unsigned int, unsigned int,
                                           unsigned int, unsigned int, unsigned int, unsigned int,
                                           CUstream, void**, void**);
using CuGetErrorName = CUresult (CUDAAPI*)(CUresult, const char**);
using CuGetErrorString = CUresult (CUDAAPI*)(CUresult, const char**);

template <typename Function>
auto load_function(void* handle, const char* name) -> Function {
#if defined(_WIN32)
    const FARPROC address = GetProcAddress(static_cast<HMODULE>(handle), name);
#else
    void* address = dlsym(handle, name);
#endif
    Function function = nullptr;
    static_assert(sizeof(function) == sizeof(address), "function and data pointers must have the same size");
    std::memcpy(&function, &address, sizeof(function));
    return function;
}

auto open_driver() -> void* {
#if defined(_WIN32)
    return static_cast<void*>(LoadLibraryA("nvcuda.dll"));
#else
    void* handle = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        handle = dlopen("libcuda.so", RTLD_NOW | RTLD_LOCAL);
    }
    return handle;
#endif
}

void close_driver(void* handle) {
    if (handle == nullptr) {
        return;
    }
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}

auto read_environment(const char* name) -> std::string {
#if defined(_WIN32)
    char* buffer = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
        std::string value(buffer);
        std::free(buffer);
        return value;
    }
    return {};
#else
    const char* const value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

constexpr int workgroup_size = 16;
constexpr int buffer_count = 5;

struct CudaApi {
    void* handle = nullptr;
    CuInit init = nullptr;
    CuDeviceGetCount device_get_count = nullptr;
    CuDeviceGet device_get = nullptr;
    CuDeviceGetName device_get_name = nullptr;
    CuDeviceGetAttribute device_get_attribute = nullptr;
    CuCtxCreate ctx_create = nullptr;
    CuCtxDestroy ctx_destroy = nullptr;
    CuCtxSynchronize ctx_synchronize = nullptr;
    CuModuleLoadDataEx module_load_data_ex = nullptr;
    CuModuleUnload module_unload = nullptr;
    CuModuleGetFunction module_get_function = nullptr;
    CuMemAlloc mem_alloc = nullptr;
    CuMemFree mem_free = nullptr;
    CuMemcpyHtoD memcpy_h_to_d = nullptr;
    CuMemcpyDtoH memcpy_d_to_h = nullptr;
    CuMemHostAlloc mem_host_alloc = nullptr;
    CuMemFreeHost mem_free_host = nullptr;
    CuMemGetInfo mem_get_info = nullptr;
    CuLaunchKernel launch_kernel = nullptr;
    CuGetErrorName get_error_name = nullptr;
    CuGetErrorString get_error_string = nullptr;

    auto load() -> bool {
        handle = open_driver();
        if (handle == nullptr) {
            return false;
        }
        init = load_function<CuInit>(handle, "cuInit");
        device_get_count = load_function<CuDeviceGetCount>(handle, "cuDeviceGetCount");
        device_get = load_function<CuDeviceGet>(handle, "cuDeviceGet");
        device_get_name = load_function<CuDeviceGetName>(handle, "cuDeviceGetName");
        device_get_attribute = load_function<CuDeviceGetAttribute>(handle, "cuDeviceGetAttribute");
        ctx_create = load_function<CuCtxCreate>(handle, "cuCtxCreate_v2");
        if (ctx_create == nullptr) {
            ctx_create = load_function<CuCtxCreate>(handle, "cuCtxCreate");
        }
        ctx_destroy = load_function<CuCtxDestroy>(handle, "cuCtxDestroy_v2");
        if (ctx_destroy == nullptr) {
            ctx_destroy = load_function<CuCtxDestroy>(handle, "cuCtxDestroy");
        }
        ctx_synchronize = load_function<CuCtxSynchronize>(handle, "cuCtxSynchronize");
        module_load_data_ex = load_function<CuModuleLoadDataEx>(handle, "cuModuleLoadDataEx");
        module_unload = load_function<CuModuleUnload>(handle, "cuModuleUnload");
        module_get_function = load_function<CuModuleGetFunction>(handle, "cuModuleGetFunction");
        mem_alloc = load_function<CuMemAlloc>(handle, "cuMemAlloc_v2");
        if (mem_alloc == nullptr) {
            mem_alloc = load_function<CuMemAlloc>(handle, "cuMemAlloc");
        }
        mem_free = load_function<CuMemFree>(handle, "cuMemFree_v2");
        if (mem_free == nullptr) {
            mem_free = load_function<CuMemFree>(handle, "cuMemFree");
        }
        memcpy_h_to_d = load_function<CuMemcpyHtoD>(handle, "cuMemcpyHtoD_v2");
        if (memcpy_h_to_d == nullptr) {
            memcpy_h_to_d = load_function<CuMemcpyHtoD>(handle, "cuMemcpyHtoD");
        }
        memcpy_d_to_h = load_function<CuMemcpyDtoH>(handle, "cuMemcpyDtoH_v2");
        if (memcpy_d_to_h == nullptr) {
            memcpy_d_to_h = load_function<CuMemcpyDtoH>(handle, "cuMemcpyDtoH");
        }
        mem_host_alloc = load_function<CuMemHostAlloc>(handle, "cuMemHostAlloc");
        mem_free_host = load_function<CuMemFreeHost>(handle, "cuMemFreeHost");
        mem_get_info = load_function<CuMemGetInfo>(handle, "cuMemGetInfo_v2");
        if (mem_get_info == nullptr) {
            mem_get_info = load_function<CuMemGetInfo>(handle, "cuMemGetInfo");
        }
        launch_kernel = load_function<CuLaunchKernel>(handle, "cuLaunchKernel");
        get_error_name = load_function<CuGetErrorName>(handle, "cuGetErrorName");
        get_error_string = load_function<CuGetErrorString>(handle, "cuGetErrorString");

        const bool required = init != nullptr && device_get_count != nullptr && device_get != nullptr &&
                              device_get_name != nullptr && device_get_attribute != nullptr &&
                              ctx_create != nullptr && ctx_destroy != nullptr &&
                              ctx_synchronize != nullptr && module_load_data_ex != nullptr &&
                              module_unload != nullptr && module_get_function != nullptr &&
                              mem_alloc != nullptr && mem_free != nullptr && memcpy_h_to_d != nullptr &&
                              memcpy_d_to_h != nullptr && mem_host_alloc != nullptr &&
                              mem_free_host != nullptr && mem_get_info != nullptr &&
                              launch_kernel != nullptr;
        if (!required) {
            close_driver(handle);
            handle = nullptr;
            return false;
        }
        return true;
    }

    void unload() {
        if (handle != nullptr) {
            close_driver(handle);
            handle = nullptr;
        }
    }
};

} // namespace

struct CudaBackend::Impl {
    CudaApi api;
    CUdevice device = 0;
    CUcontext context = nullptr;
    CUmodule module = nullptr;
    CUfunction function_f32 = nullptr;
    CUfunction function_f64 = nullptr;
    CUfunction function_ds = nullptr;
    CUfunction function_bla = nullptr;

    std::array<CUdeviceptr, buffer_count> buffers{};
    enum BufferIndex : int { r_buffer_index, i_buffer_index, color_buffer_index, iteration_buffer_index, color_map_buffer_index };

    CUdeviceptr r_buffer = 0;
    CUdeviceptr i_buffer = 0;
    CUdeviceptr color_buffer = 0;
    CUdeviceptr iteration_buffer = 0;
    CUdeviceptr color_map_buffer = 0;
    void* download = nullptr;
    std::size_t download_size = 0;
    std::size_t r_size = 0;
    std::size_t i_size = 0;
    std::size_t color_size = 0;
    std::size_t iteration_size = 0;
    std::size_t color_map_size = 0;
    std::vector<std::uint32_t> packed_color_map;
    std::vector<float> ds_real;
    std::vector<float> ds_imag;
    std::vector<std::uint8_t> readback;

    bool resources_ready = false;
    int resource_width = 0;
    int resource_height = 0;
    int resource_max_iterations = 0;
    bool resource_float32 = false;

    CUdeviceptr bla_orbit_real = 0;
    CUdeviceptr bla_orbit_imag = 0;
    CUdeviceptr bla_entries = 0;
    CUdeviceptr bla_offsets = 0;
    CUdeviceptr bla_color = 0;
    CUdeviceptr bla_iteration = 0;
    CUdeviceptr bla_color_map = 0;
    CUdeviceptr bla_sa = 0;
    CUdeviceptr bla_secondary_points = 0;
    CUdeviceptr bla_secondary_infos = 0;
    void* bla_download = nullptr;
    std::size_t bla_download_size = 0;
    std::size_t bla_orbit_real_size = 0;
    std::size_t bla_orbit_imag_size = 0;
    std::size_t bla_color_size = 0;
    std::size_t bla_iteration_size = 0;
    std::size_t bla_color_map_size = 0;
    std::size_t bla_entries_size = 0;
    std::size_t bla_offsets_size = 0;
    std::size_t bla_sa_size = 0;
    std::size_t bla_secondary_points_size = 0;
    std::size_t bla_secondary_infos_size = 0;
    std::vector<std::uint8_t> bla_readback;
    bool bla_resources_ready = false;
    int bla_width = 0;
    int bla_height = 0;
    int bla_max_iterations = 0;
    int bla_reference_points = 0;
    int bla_entry_count = 0;
    int bla_secondary_count = 0;
    std::size_t bla_secondary_total_points = 0;

    std::string device_name_text;
    std::string error;
    bool profile = false;
    bool fp64_ratio_measured = false;
    int device_index = -1;
    std::uint64_t tile_budget_bytes = 64ull * 1024ull * 1024ull;
    int tile_rows_override = -1;
    double fp64_ratio = 0.0;

    ~Impl() {
        destroy();
    }

    auto set_error(const char* message) -> bool {
        error = message;
        return false;
    }

    auto set_error(const std::string& message) -> bool {
        error = message;
        return false;
    }

    auto error_text(CUresult result) -> std::string {
        const char* name = nullptr;
        const char* description = nullptr;
        if (api.get_error_name != nullptr) {
            api.get_error_name(result, &name);
        }
        if (api.get_error_string != nullptr) {
            api.get_error_string(result, &description);
        }
        std::string text = name != nullptr ? name : ("CUDA error " + std::to_string(static_cast<int>(result)));
        if (description != nullptr) {
            text += ": ";
            text += description;
        }
        return text;
    }

    auto check(CUresult result, const char* operation) -> bool {
        if (result == CUDA_SUCCESS) {
            return true;
        }
        return set_error(std::string(operation) + " failed: " + error_text(result));
    }

    auto init(int requested_device_index) -> bool {
        profile = !read_environment("MB_CUDA_PROFILE").empty();
        const std::string tile_env = read_environment("MB_GPU_TILE_ROWS");
        if (!tile_env.empty()) {
            char* end = nullptr;
            const long parsed = std::strtol(tile_env.c_str(), &end, 10);
            if (end != tile_env.c_str() && *end == '\0' && parsed > 0) {
                tile_rows_override = static_cast<int>(parsed);
            }
        }
        if (!api.load()) {
            return set_error("the NVIDIA CUDA driver (nvcuda.dll/libcuda.so.1) is not available");
        }
        if (!check(api.init(0), "cuInit")) {
            return false;
        }

        int device_count = 0;
        if (!check(api.device_get_count(&device_count), "cuDeviceGetCount") || device_count <= 0) {
            return set_error("no CUDA devices available");
        }

        int selected = requested_device_index;
        if (selected < 0) {
            const std::string env = read_environment("MB_CUDA_DEVICE");
            if (!env.empty()) {
                char* end = nullptr;
                const long parsed = std::strtol(env.c_str(), &end, 10);
                if (end != env.c_str() && *end == '\0' && parsed >= 0) {
                    selected = static_cast<int>(parsed);
                }
            }
        }
        if (selected >= 0) {
            if (selected >= device_count) {
                return set_error("the requested GPU device index is out of range");
            }
        } else {
            int best_score = -1;
            for (int index = 0; index < device_count; ++index) {
                CUdevice candidate = 0;
                if (api.device_get(&candidate, index) != CUDA_SUCCESS) {
                    continue;
                }
                int major = 0;
                int minor = 0;
                api.device_get_attribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, candidate);
                api.device_get_attribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, candidate);
                const int score = major * 100 + minor;
                if (score > best_score) {
                    best_score = score;
                    selected = index;
                }
            }
            if (selected < 0) {
                return set_error("no usable CUDA device");
            }
        }

        if (!check(api.device_get(&device, selected), "cuDeviceGet")) {
            return false;
        }
        char name[256] = {};
        if (!check(api.device_get_name(name, static_cast<int>(sizeof(name)), device), "cuDeviceGetName")) {
            return false;
        }
        device_name_text = name;
        device_index = selected;

        if (!check(api.ctx_create(&context, 0, device), "cuCtxCreate")) {
            return false;
        }
        std::size_t free_bytes = 0;
        std::size_t total_bytes = 0;
        if (check(api.mem_get_info(&free_bytes, &total_bytes), "cuMemGetInfo")) {
            tile_budget_bytes = std::max<std::uint64_t>(free_bytes / 2, 64ull * 1024ull * 1024ull);
        }
        if (!check(api.module_load_data_ex(&module, cuda_mandelbrot_ptx, 0, nullptr, nullptr),
                   "cuModuleLoadDataEx")) {
            return false;
        }
        if (!check(api.module_get_function(&function_f32, module, "mandelbrot_f32"),
                   "cuModuleGetFunction(mandelbrot_f32)") ||
            !check(api.module_get_function(&function_f64, module, "mandelbrot_f64"),
                   "cuModuleGetFunction(mandelbrot_f64)") ||
            !check(api.module_get_function(&function_ds, module, "mandelbrot_ds"),
                   "cuModuleGetFunction(mandelbrot_ds)") ||
            !check(api.module_get_function(&function_bla, module, "mandelbrot_bla_f64"),
                   "cuModuleGetFunction(mandelbrot_bla_f64)")) {
            return false;
        }
        return true;
    }

    auto destroy_bla_resources() -> void {
        if (api.ctx_synchronize != nullptr) {
            api.ctx_synchronize();
        }
        const auto release = [this](CUdeviceptr& buffer) {
            if (buffer != 0 && api.mem_free != nullptr) {
                api.mem_free(buffer);
            }
            buffer = 0;
        };
        release(bla_orbit_real);
        release(bla_orbit_imag);
        release(bla_entries);
        release(bla_offsets);
        release(bla_color);
        release(bla_iteration);
        release(bla_color_map);
        release(bla_sa);
        release(bla_secondary_points);
        release(bla_secondary_infos);
        if (bla_download != nullptr && api.mem_free_host != nullptr) {
            api.mem_free_host(bla_download);
        }
        bla_download = nullptr;
        bla_download_size = 0;
        bla_orbit_real_size = 0;
        bla_orbit_imag_size = 0;
        bla_color_size = 0;
        bla_iteration_size = 0;
        bla_color_map_size = 0;
        bla_entries_size = 0;
        bla_offsets_size = 0;
        bla_sa_size = 0;
        bla_secondary_points_size = 0;
        bla_secondary_infos_size = 0;
        bla_secondary_count = 0;
        bla_secondary_total_points = 0;
        bla_resources_ready = false;
    }

    auto destroy_resources() -> void {
        if (api.ctx_synchronize != nullptr) {
            api.ctx_synchronize();
        }
        destroy_bla_resources();
        for (CUdeviceptr& buffer : buffers) {
            if (buffer != 0 && api.mem_free != nullptr) {
                api.mem_free(buffer);
            }
            buffer = 0;
        }
        r_buffer = 0;
        i_buffer = 0;
        color_buffer = 0;
        iteration_buffer = 0;
        color_map_buffer = 0;
        if (download != nullptr && api.mem_free_host != nullptr) {
            api.mem_free_host(download);
        }
        download = nullptr;
        download_size = 0;
        r_size = 0;
        i_size = 0;
        color_size = 0;
        iteration_size = 0;
        color_map_size = 0;
        resources_ready = false;
    }

    auto allocate(CUdeviceptr& buffer, std::size_t size, const char* name) -> bool {
        if (size == 0) {
            size = 4;
        }
        if (!check(api.mem_alloc(&buffer, size), name)) {
            return false;
        }
        return true;
    }

    auto ensure_resources(const FrameJob& job) -> bool {
        if (resources_ready && resource_width == job.width && resource_height >= job.height &&
            resource_max_iterations == job.max_iterations &&
            resource_float32 == job.float32) {
            return true;
        }
        if (context == nullptr) {
            return set_error("CUDA context is not initialized");
        }
        if (job.width <= 0 || job.height <= 0 || job.max_iterations <= 0 || job.color_map == nullptr) {
            return set_error("invalid frame job");
        }
        destroy_resources();
        resource_width = job.width;
        resource_height = job.height;
        resource_max_iterations = job.max_iterations;
        resource_float32 = job.float32;

        const std::size_t width = static_cast<std::size_t>(job.width);
        const std::size_t height = static_cast<std::size_t>(job.height);
        const std::size_t pixels = width * height;
        if (pixels > std::numeric_limits<std::size_t>::max() / 4) {
            return set_error("frame is too large for CUDA buffers");
        }
        const std::size_t coordinate_size = job.float32 ? sizeof(float) : sizeof(double);
        r_size = width * coordinate_size;
        i_size = height * coordinate_size;
        color_size = pixels * 3;
        iteration_size = pixels * 4;
        color_map_size = color_map_word_count(job.max_iterations) * 4;
        const std::size_t sizes[buffer_count] = {r_size, i_size, color_size, iteration_size, color_map_size};
        for (int index = 0; index < buffer_count; ++index) {
            if (!allocate(buffers[index], sizes[index], "cuMemAlloc")) {
                destroy_resources();
                return false;
            }
        }
        r_buffer = buffers[r_buffer_index];
        i_buffer = buffers[i_buffer_index];
        color_buffer = buffers[color_buffer_index];
        iteration_buffer = buffers[iteration_buffer_index];
        color_map_buffer = buffers[color_map_buffer_index];

        download_size = std::max(color_size, iteration_size);
        if (!check(api.mem_host_alloc(&download, download_size, 0), "cuMemHostAlloc")) {
            destroy_resources();
            return false;
        }
        readback.resize(download_size);
        resources_ready = true;
        return true;
    }

    auto upload(const FrameJob& job) -> bool {
        const std::size_t coordinate_size = job.float32 ? sizeof(float) : sizeof(double);
        if (job.double_single) {
            const auto* const r_data = static_cast<const double*>(job.r_data);
            const auto* const i_data = static_cast<const double*>(job.i_data);
            ds_real.resize(static_cast<std::size_t>(job.width) * 2);
            ds_imag.resize(static_cast<std::size_t>(job.height) * 2);
            for (int index = 0; index < job.width; ++index) {
                const float hi = static_cast<float>(r_data[index]);
                ds_real[static_cast<std::size_t>(index) * 2] = hi;
                ds_real[static_cast<std::size_t>(index) * 2 + 1] =
                    static_cast<float>(r_data[index] - static_cast<double>(hi));
            }
            for (int index = 0; index < job.height; ++index) {
                const float hi = static_cast<float>(i_data[index]);
                ds_imag[static_cast<std::size_t>(index) * 2] = hi;
                ds_imag[static_cast<std::size_t>(index) * 2 + 1] =
                    static_cast<float>(i_data[index] - static_cast<double>(hi));
            }
            if (!check(api.memcpy_h_to_d(r_buffer, ds_real.data(), r_size),
                       "cuMemcpyHtoD(r_data DS)") ||
                !check(api.memcpy_h_to_d(i_buffer, ds_imag.data(), i_size),
                       "cuMemcpyHtoD(i_data DS)")) {
                return false;
            }
        } else if (!check(api.memcpy_h_to_d(r_buffer, job.r_data,
                                            static_cast<std::size_t>(job.width) * coordinate_size),
                          "cuMemcpyHtoD(r_data)") ||
                   !check(api.memcpy_h_to_d(i_buffer, job.i_data,
                                            static_cast<std::size_t>(job.height) * coordinate_size),
                          "cuMemcpyHtoD(i_data)")) {
            return false;
        }
        pack_cuda_color_map(job.color_map, job.max_iterations, packed_color_map);
        return check(api.memcpy_h_to_d(color_map_buffer, packed_color_map.data(), color_map_size),
                     "cuMemcpyHtoD(color_map)");
    }

    auto copy_outputs(const FrameJob& job) -> bool {
        if (job.color != nullptr) {
            if (!check(api.memcpy_d_to_h(download, color_buffer, color_size), "cuMemcpyDtoH(colors)")) {
                return false;
            }
            std::memcpy(readback.data(), download, color_size);
            for (int row = 0; row < job.height; ++row) {
                std::uint8_t* target = job.color + static_cast<std::size_t>(row) * job.color_stride;
                const std::uint8_t* source = readback.data() + static_cast<std::size_t>(row) * job.width * 3;
                std::memcpy(target, source, static_cast<std::size_t>(job.width) * 3);
            }
        }
        if (job.iterations != nullptr) {
            if (!check(api.memcpy_d_to_h(download, iteration_buffer, iteration_size),
                       "cuMemcpyDtoH(iterations)")) {
                return false;
            }
            std::memcpy(readback.data(), download, iteration_size);
            for (int row = 0; row < job.height; ++row) {
                std::uint8_t* target = reinterpret_cast<std::uint8_t*>(job.iterations) +
                                       static_cast<std::size_t>(row) * job.iterations_stride;
                const std::uint8_t* source = readback.data() +
                                             static_cast<std::size_t>(row) * job.width * sizeof(std::int32_t);
                std::memcpy(target, source, static_cast<std::size_t>(job.width) * sizeof(std::int32_t));
            }
        }
        return true;
    }

    auto ensure_bla_resources(const PerturbationFrameJob& job) -> bool {
        if (context == nullptr || function_bla == nullptr) {
            return set_error("CUDA BLA function is not initialized");
        }
        if (job.width <= 0 || job.height <= 0 || job.frame_height < job.height ||
            job.first_row < 0 || job.first_row + job.height > job.frame_height ||
            job.max_iterations <= 0 || job.reference_points < 2 ||
            job.entry_count <= 0 || job.reference_real == nullptr ||
            job.reference_imag == nullptr || job.entries == nullptr ||
            job.entry_offsets == nullptr || job.color_map == nullptr) {
            return set_error("invalid BLA frame job");
        }
        if (job.secondary_orbit_count < 0 ||
            (job.secondary_orbit_count > 0 && job.secondary_orbits == nullptr)) {
            return set_error("invalid BLA secondary reference data");
        }
        std::size_t secondary_total_points = 0;
        for (int index = 0; index < job.secondary_orbit_count; ++index) {
            const mandelbrot::SecondaryReferenceOrbit& orbit = job.secondary_orbits[index];
            if (orbit.real.size() != orbit.imag.size()) {
                return set_error("invalid BLA secondary reference data");
            }
            secondary_total_points += orbit.size();
        }
        if (bla_resources_ready && bla_width == job.width && bla_height == job.frame_height &&
            bla_max_iterations == job.max_iterations &&
            bla_reference_points == job.reference_points &&
            bla_entry_count == job.entry_count &&
            bla_secondary_count == job.secondary_orbit_count &&
            bla_secondary_total_points == secondary_total_points) {
            return true;
        }
        destroy_bla_resources();
        bla_width = job.width;
        bla_height = job.frame_height;
        bla_max_iterations = job.max_iterations;
        bla_reference_points = job.reference_points;
        bla_entry_count = job.entry_count;
        bla_secondary_count = job.secondary_orbit_count;
        bla_secondary_total_points = secondary_total_points;

        const std::size_t width = static_cast<std::size_t>(job.width);
        const std::size_t height = static_cast<std::size_t>(job.frame_height);
        const std::size_t pixels = width * height;
        if (pixels > std::numeric_limits<std::size_t>::max() / 4) {
            return set_error("BLA frame is too large for CUDA buffers");
        }
        bla_orbit_real_size = static_cast<std::size_t>(job.reference_points) * sizeof(double);
        bla_orbit_imag_size = bla_orbit_real_size;
        bla_color_size = pixels * 3;
        bla_iteration_size = pixels * 4;
        bla_color_map_size = color_map_word_count(job.max_iterations) * 4;
        bla_entries_size = static_cast<std::size_t>(job.entry_count) * sizeof(mandelbrot::BlaEntry);
        bla_offsets_size =
            (static_cast<std::size_t>(job.reference_points) + 1) * sizeof(std::int32_t);
        bla_sa_size = sizeof(mandelbrot::SeriesApproximationGpu);
        bla_secondary_points_size =
            std::max<std::size_t>(secondary_total_points, 1) *
            sizeof(mandelbrot::SecondaryReferencePointGpu);
        bla_secondary_infos_size =
            static_cast<std::size_t>(std::max(job.secondary_orbit_count, 1)) *
            sizeof(mandelbrot::SecondaryReferenceInfoGpu);
        if (!allocate(bla_orbit_real, bla_orbit_real_size, "cuMemAlloc(BLA orbit real)") ||
            !allocate(bla_orbit_imag, bla_orbit_imag_size, "cuMemAlloc(BLA orbit imag)") ||
            !allocate(bla_entries, bla_entries_size, "cuMemAlloc(BLA entries)") ||
            !allocate(bla_offsets, bla_offsets_size, "cuMemAlloc(BLA offsets)") ||
            !allocate(bla_color, bla_color_size, "cuMemAlloc(BLA colors)") ||
            !allocate(bla_iteration, bla_iteration_size, "cuMemAlloc(BLA iterations)") ||
            !allocate(bla_color_map, bla_color_map_size, "cuMemAlloc(BLA color map)") ||
            !allocate(bla_sa, bla_sa_size, "cuMemAlloc(BLA series approximation)") ||
            !allocate(bla_secondary_points, bla_secondary_points_size,
                      "cuMemAlloc(BLA secondary points)") ||
            !allocate(bla_secondary_infos, bla_secondary_infos_size,
                      "cuMemAlloc(BLA secondary infos)")) {
            destroy_bla_resources();
            return false;
        }
        bla_download_size = std::max(bla_color_size, bla_iteration_size);
        if (!check(api.mem_host_alloc(&bla_download, bla_download_size, 0),
                   "cuMemHostAlloc(BLA)")) {
            destroy_bla_resources();
            return false;
        }
        bla_readback.resize(bla_download_size);
        bla_resources_ready = true;
        return true;
    }

    auto upload_bla(const PerturbationFrameJob& job) -> bool {
        if (!check(api.memcpy_h_to_d(bla_orbit_real, job.reference_real,
                                     bla_orbit_real_size),
                   "cuMemcpyHtoD(BLA orbit real)") ||
            !check(api.memcpy_h_to_d(bla_orbit_imag, job.reference_imag,
                                     bla_orbit_imag_size),
                   "cuMemcpyHtoD(BLA orbit imag)") ||
            !check(api.memcpy_h_to_d(bla_entries, job.entries, bla_entries_size),
                   "cuMemcpyHtoD(BLA entries)") ||
            !check(api.memcpy_h_to_d(bla_offsets, job.entry_offsets, bla_offsets_size),
                   "cuMemcpyHtoD(BLA offsets)")) {
            return false;
        }
        pack_cuda_color_map(job.color_map, job.max_iterations, packed_color_map);
        mandelbrot::SeriesApproximationGpu sa{};
        if (job.sa != nullptr && job.sa->skip_iterations >= 1 && job.sa->term_count > 0) {
            sa.skip_iterations = job.sa->skip_iterations;
            sa.term_count = std::min(job.sa->term_count, mandelbrot::gpu_series_max_terms);
            for (int index = 0; index < sa.term_count; ++index) {
                sa.coeff_real[index] =
                    job.sa->coefficients[static_cast<std::size_t>(index)].real();
                sa.coeff_imag[index] =
                    job.sa->coefficients[static_cast<std::size_t>(index)].imag();
            }
        }
        std::vector<mandelbrot::SecondaryReferencePointGpu> points(
            std::max<std::size_t>(bla_secondary_total_points, 1));
        std::vector<mandelbrot::SecondaryReferenceInfoGpu> infos(
            static_cast<std::size_t>(std::max(bla_secondary_count, 1)));
        std::size_t point_index = 0;
        for (int index = 0; index < bla_secondary_count; ++index) {
            const mandelbrot::SecondaryReferenceOrbit& orbit = job.secondary_orbits[index];
            infos[static_cast<std::size_t>(index)].offset_real = orbit.offset_real;
            infos[static_cast<std::size_t>(index)].offset_imag = orbit.offset_imag;
            infos[static_cast<std::size_t>(index)].base = static_cast<int>(point_index);
            infos[static_cast<std::size_t>(index)].points = static_cast<int>(orbit.size());
            for (std::size_t point = 0; point < orbit.size(); ++point) {
                points[point_index] = {
                    .real = orbit.real[point],
                    .imag = orbit.imag[point],
                };
                ++point_index;
            }
        }
        return check(api.memcpy_h_to_d(bla_color_map, packed_color_map.data(),
                                       bla_color_map_size),
                     "cuMemcpyHtoD(BLA color map)") &&
               check(api.memcpy_h_to_d(bla_sa, &sa, bla_sa_size),
                     "cuMemcpyHtoD(BLA series approximation)") &&
               check(api.memcpy_h_to_d(bla_secondary_points, points.data(),
                                       bla_secondary_points_size),
                     "cuMemcpyHtoD(BLA secondary points)") &&
               check(api.memcpy_h_to_d(bla_secondary_infos, infos.data(),
                                       bla_secondary_infos_size),
                     "cuMemcpyHtoD(BLA secondary infos)");
    }

    auto copy_bla_outputs(const PerturbationFrameJob& job) -> bool {
        if (job.color != nullptr) {
            const std::size_t band_color_size =
                static_cast<std::size_t>(job.width) * static_cast<std::size_t>(job.height) * 3;
            if (!check(api.memcpy_d_to_h(bla_download, bla_color, band_color_size),
                       "cuMemcpyDtoH(BLA colors)")) {
                return false;
            }
            std::memcpy(bla_readback.data(), bla_download, band_color_size);
            for (int row = 0; row < job.height; ++row) {
                std::uint8_t* target = job.color + static_cast<std::size_t>(row) * job.color_stride;
                const std::uint8_t* source =
                    bla_readback.data() + static_cast<std::size_t>(row) * job.width * 3;
                std::memcpy(target, source, static_cast<std::size_t>(job.width) * 3);
            }
        }
        if (job.iterations != nullptr) {
            const std::size_t band_iteration_size =
                static_cast<std::size_t>(job.width) * static_cast<std::size_t>(job.height) *
                sizeof(std::int32_t);
            if (!check(api.memcpy_d_to_h(bla_download, bla_iteration, band_iteration_size),
                       "cuMemcpyDtoH(BLA iterations)")) {
                return false;
            }
            std::memcpy(bla_readback.data(), bla_download, band_iteration_size);
            for (int row = 0; row < job.height; ++row) {
                std::uint8_t* target = reinterpret_cast<std::uint8_t*>(job.iterations) +
                                       static_cast<std::size_t>(row) * job.iterations_stride;
                const std::uint8_t* source = bla_readback.data() +
                                             static_cast<std::size_t>(row) * job.width *
                                             sizeof(std::int32_t);
                std::memcpy(target, source,
                            static_cast<std::size_t>(job.width) * sizeof(std::int32_t));
            }
        }
        return true;
    }

    auto render_perturbation(const PerturbationFrameJob& job) -> bool {
        using Clock = std::chrono::steady_clock;
        auto last_mark = Clock::now();
        const auto mark = [&](const char* label) {
            if (!profile) {
                return;
            }
            const auto now = Clock::now();
            std::fprintf(stderr, "[cuda] %-10s %8.3f ms\n", label,
                         std::chrono::duration<double, std::milli>(now - last_mark).count());
            last_mark = now;
        };
        if (context == nullptr || function_bla == nullptr) {
            return set_error("CUDA BLA function is not initialized");
        }
        if (job.cancelled != nullptr && job.cancelled->load(std::memory_order_relaxed)) {
            return true;
        }
        if (!ensure_bla_resources(job)) {
            return false;
        }
        mark("bla-res");
        if (!upload_bla(job)) {
            return false;
        }
        mark("bla-upload");

        CUdeviceptr z_real = bla_orbit_real;
        CUdeviceptr z_imag = bla_orbit_imag;
        CUdeviceptr entries = bla_entries;
        CUdeviceptr entry_offsets = bla_offsets;
        CUdeviceptr color_map = bla_color_map;
        CUdeviceptr colors = bla_color;
        CUdeviceptr iterations = bla_iteration;
        int width = job.width;
        int height = job.height;
        int frame_height = job.frame_height;
        int first_row = job.first_row;
        int max_iterations = job.max_iterations;
        int reference_points = job.reference_points;
        CUdeviceptr secondary_points = bla_secondary_points;
        CUdeviceptr secondary_infos = bla_secondary_infos;
        int secondary_count = job.secondary_orbit_count;
        double center_low_real = job.center_low_real;
        double center_low_imag = job.center_low_imag;
        double delta = job.delta;
        double glitch_g = 1e-8;
        CUdeviceptr sa = bla_sa;
        int write_mask = (job.iterations != nullptr ? 1 : 0) |
                         (job.color != nullptr ? 2 : 0) |
                         (job.smooth_color ? 4 : 0);
        void* arguments[] = {
            &z_real, &z_imag, &entries, &entry_offsets, &color_map, &colors, &iterations,
            &width, &height, &frame_height, &first_row, &max_iterations, &reference_points,
            &secondary_points, &secondary_infos, &secondary_count,
            &center_low_real, &center_low_imag, &delta, &glitch_g, &sa, &write_mask
        };
        const unsigned int grid_x =
            (static_cast<unsigned int>(job.width) + workgroup_size - 1) / workgroup_size;
        const unsigned int grid_y =
            (static_cast<unsigned int>(job.height) + workgroup_size - 1) / workgroup_size;
        if (!check(api.launch_kernel(function_bla, grid_x, grid_y, 1, workgroup_size,
                                     workgroup_size, 1, 0, nullptr, arguments, nullptr),
                   "cuLaunchKernel(mandelbrot_bla_f64)") ||
            !check(api.ctx_synchronize(), "cuCtxSynchronize(BLA)")) {
            return false;
        }
        mark("bla-gpu");
        if (!copy_bla_outputs(job)) {
            return false;
        }
        mark("bla-readback");
        return true;
    }

    auto render(const FrameJob& job) -> bool {
        using Clock = std::chrono::steady_clock;
        auto last_mark = Clock::now();
        const auto mark = [&](const char* label) {
            if (!profile) {
                return;
            }
            const auto now = Clock::now();
            std::fprintf(stderr, "[cuda] %-10s %8.3f ms\n", label,
                         std::chrono::duration<double, std::milli>(now - last_mark).count());
            last_mark = now;
        };
        if (context == nullptr) {
            return set_error("CUDA context is not initialized");
        }
        if (job.cancelled != nullptr && job.cancelled->load(std::memory_order_relaxed)) {
            return true;
        }
        if (!ensure_resources(job)) {
            return false;
        }
        mark("resources");
        if (!upload(job)) {
            return false;
        }
        mark("upload");

        CUdeviceptr r = r_buffer;
        CUdeviceptr i = i_buffer;
        CUdeviceptr color_map = color_map_buffer;
        CUdeviceptr colors = color_buffer;
        CUdeviceptr iterations = iteration_buffer;
        int width = job.width;
        int height = job.height;
        int max_iterations = job.max_iterations;
        int write_mask = (job.iterations != nullptr ? 1 : 0) |
                         (job.color != nullptr ? 2 : 0) |
                         (job.smooth_color ? 4 : 0);
        void* arguments[] = {&r, &i, &color_map, &colors, &iterations,
                             &width, &height, &max_iterations, &write_mask};
        const CUfunction function = job.float32
            ? function_f32
            : (job.double_single ? function_ds : function_f64);
        const unsigned int grid_x = (static_cast<unsigned int>(job.width) + workgroup_size - 1) / workgroup_size;
        const unsigned int grid_y = (static_cast<unsigned int>(job.height) + workgroup_size - 1) / workgroup_size;
        if (!check(api.launch_kernel(function, grid_x, grid_y, 1, workgroup_size, workgroup_size, 1,
                                     0, nullptr, arguments, nullptr),
                   "cuLaunchKernel")) {
            return false;
        }
        if (!check(api.ctx_synchronize(), "cuCtxSynchronize")) {
            return false;
        }
        mark("gpu");
        if (!copy_outputs(job)) {
            return false;
        }
        mark("readback");
        return true;
    }

    auto measure_fp64_ratio() -> double {
        if (fp64_ratio_measured) {
            return fp64_ratio;
        }
        constexpr int size = 512;
        constexpr int max_iterations = 2000;
        const double delta = 4.0 / static_cast<double>(size);
        std::vector<double> r64(size);
        std::vector<double> i64(size);
        std::vector<float> r32(size);
        std::vector<float> i32(size);
        for (int index = 0; index < size; ++index) {
            const double real = (index - size / 2) * delta - 0.5;
            const double imaginary = (index - size / 2) * delta;
            r64[static_cast<std::size_t>(index)] = real;
            i64[static_cast<std::size_t>(index)] = imaginary;
            r32[static_cast<std::size_t>(index)] = static_cast<float>(real);
            i32[static_cast<std::size_t>(index)] = static_cast<float>(imaginary);
        }
        std::vector<std::array<std::uint8_t, 3>> color_map(
            static_cast<std::size_t>(max_iterations) + 1, std::array<std::uint8_t, 3>{0, 0, 0});
        FrameJob job{};
        job.width = size;
        job.height = size;
        job.max_iterations = max_iterations;
        job.color_map = color_map.data();

        const auto timed = [&](bool single) -> double {
            job.float32 = single;
            job.r_data = single ? static_cast<const void*>(r32.data()) : static_cast<const void*>(r64.data());
            job.i_data = single ? static_cast<const void*>(i32.data()) : static_cast<const void*>(i64.data());
            if (!render(job)) {
                return -1.0;
            }
            double best = std::numeric_limits<double>::infinity();
            for (int attempt = 0; attempt < 3; ++attempt) {
                const auto start = std::chrono::steady_clock::now();
                if (!render(job)) {
                    return -1.0;
                }
                const auto end = std::chrono::steady_clock::now();
                best = std::min(best, std::chrono::duration<double>(end - start).count());
            }
            return best;
        };

        const double fp32_seconds = timed(true);
        const double fp64_seconds = timed(false);
        destroy_resources();
        if (fp32_seconds <= 0.0 || fp64_seconds <= 0.0) {
            return 0.0;
        }
        fp64_ratio = fp32_seconds / fp64_seconds;
        fp64_ratio_measured = true;
        if (profile) {
            std::fprintf(stderr, "[cuda] fp64/fp32 throughput ratio %.4f (fp32 %.3f ms, fp64 %.3f ms)\n",
                         fp64_ratio, fp32_seconds * 1000.0, fp64_seconds * 1000.0);
        }
        error.clear();
        return fp64_ratio;
    }

    auto destroy() -> void {
        if (context != nullptr) {
            destroy_resources();
            if (module != nullptr && api.module_unload != nullptr) {
                api.module_unload(module);
                module = nullptr;
            }
            if (api.ctx_destroy != nullptr) {
                api.ctx_destroy(context);
                context = nullptr;
            }
        }
        api.unload();
    }
};

CudaBackend::CudaBackend(std::unique_ptr<Impl> impl): impl_(std::move(impl)) {
}

CudaBackend::~CudaBackend() = default;

auto CudaBackend::create(int device_index) -> std::unique_ptr<CudaBackend> {
    std::string ignored;
    return create_with_error(device_index, ignored);
}

auto CudaBackend::create_with_error(int device_index, std::string& error) -> std::unique_ptr<CudaBackend> {
    auto impl = std::make_unique<Impl>();
    if (!impl->init(device_index)) {
        error = impl->error;
        return nullptr;
    }
    return std::unique_ptr<CudaBackend>(new CudaBackend(std::move(impl)));
}

auto CudaBackend::render(const FrameJob& job) -> bool {
    return impl_->render(job);
}

auto CudaBackend::supports_perturbation() const -> bool {
    return impl_->function_bla != nullptr;
}

auto CudaBackend::render_perturbation(const PerturbationFrameJob& job) -> bool {
    return impl_->render_perturbation(job);
}

auto CudaBackend::name() const -> const char* {
    return "cuda";
}

auto CudaBackend::device_name() const -> const char* {
    return impl_->device_name_text.c_str();
}

auto CudaBackend::device_index() const -> int {
    return impl_->device_index;
}

auto CudaBackend::tile_rows(int width, int height) const -> int {
    if (width <= 0 || height <= 0) {
        return height;
    }
    if (impl_->tile_rows_override > 0) {
        return std::min(impl_->tile_rows_override, height);
    }
    const double per_row = static_cast<double>(width) * 7.0 + 64.0;
    const double rows = static_cast<double>(impl_->tile_budget_bytes) / (per_row * 3.0);
    return std::clamp(static_cast<int>(rows), 1, height);
}

auto CudaBackend::supports_fp64() const -> bool {
    return true;
}

auto CudaBackend::measure_fp64_ratio() -> double {
    return impl_->measure_fp64_ratio();
}

auto CudaBackend::last_error() const -> const char* {
    return impl_->error.c_str();
}
