/* C API for MandelbrotExplorer.
 *
 * The library renders BGR8 frames. A context owns its own worker pool and is
 * not thread safe: use one context per thread and call into a given context
 * from a single thread at a time. Cancellation is the only exception and may be
 * requested from any thread.
 */
#ifndef MANDELBROT_EXPLORER_H
#define MANDELBROT_EXPLORER_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#  if defined(MANDELBROT_EXPLORER_BUILD)
#    define MB_API __declspec(dllexport)
#  else
#    define MB_API __declspec(dllimport)
#  endif
#else
#  define MB_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mb_context mb_context;

typedef enum mb_status {
    MB_OK = 0,
    MB_INVALID_ARGUMENT = 1,
    MB_INTERNAL_ERROR = 2,
    MB_CANCELLED = 3,
    MB_VIDEO_ERROR = 4, /* the video writer could not be opened (video API) */
    MB_GPU_UNAVAILABLE = 5 /* an explicitly requested GPU backend is not available */
} mb_status;

/* Channel order of the rendered color frames. BGR matches OpenCV/FFmpeg,
 * RGB matches numpy/PIL conventions. In C++ the enums get a fixed underlying
 * type: a C caller may pass any integer, and reading an out-of-range value
 * must not be undefined behavior (the implementation rejects it). */
#ifdef __cplusplus
typedef enum mb_pixel_order : int {
#else
typedef enum mb_pixel_order {
#endif
    MB_BGR = 0,
    MB_RGB = 1
} mb_pixel_order;

#ifdef __cplusplus
typedef enum mb_image_format : int {
#else
typedef enum mb_image_format {
#endif
    MB_IMAGE_BMP = 0,
    MB_IMAGE_PNM = 1
} mb_image_format;

/* Arithmetic precision of the escape-time loop. MB_FLOAT64 is the default and
 * the only sensible choice for deep zooms; MB_FLOAT32 doubles the SIMD lane
 * count but float coordinates lose detail at deep zooms. */
#ifdef __cplusplus
typedef enum mb_precision : int {
#else
typedef enum mb_precision {
#endif
    MB_FLOAT64 = 0,
    MB_FLOAT32 = 1
} mb_precision;

/* Render backend. MB_BACKEND_GPU tries CUDA first and then Vulkan;
 * MB_BACKEND_AUTO does the same but falls back to CPU when no GPU is usable or
 * when the GPU's FP64 throughput is too low. MB_BACKEND_CPU is the default. */
#ifdef __cplusplus
typedef enum mb_backend : int {
#else
typedef enum mb_backend {
#endif
    MB_BACKEND_CPU = 0,
    MB_BACKEND_GPU = 1,
    MB_BACKEND_VULKAN = 2,
    MB_BACKEND_CUDA = 3,
    MB_BACKEND_AUTO = 4
} mb_backend;

/* Library version, e.g. "0.5.0". Never NULL. */
MB_API const char* mb_version(void);

/* Message of the last failed call on this thread. Never NULL. */
MB_API const char* mb_last_error(void);

/* Creates a context; width/height/max_iterations are validated by the core
 * (std::invalid_argument -> MB_INVALID_ARGUMENT) and `threads` 0 selects
 * hardware_concurrency(). Returns NULL on failure (see mb_last_error). */
MB_API mb_context* mb_create(int width, int height, int max_iterations, int threads);

/* Frees the context and joins its workers. Safe with NULL. */
MB_API void mb_destroy(mb_context* ctx);

/* Requested (cropped) width / height of a frame. */
MB_API int mb_width(const mb_context* ctx);
MB_API int mb_height(const mb_context* ctx);

/* Padded storage width: rows hold storage_width() * 3 bytes (the kernels render
 * whole 32-column blocks). Zero for a NULL context. */
MB_API int mb_storage_width(const mb_context* ctx);

/* Number of render worker threads. Zero for a NULL context. */
MB_API int mb_thread_count(const mb_context* ctx);

/* Name of the selected kernel ("scalar", "avx2", ...). NULL for a NULL context. */
MB_API const char* mb_kernel_name(const mb_context* ctx);

/* Sets the view: pixel size = 4 / max(width, height) / zoom around (center_x,
 * center_y). zoom must be finite and positive. */
MB_API mb_status mb_set_view(mb_context* ctx, double zoom, double center_x, double center_y);

/* Forces a kernel: auto|scalar|avx2|avx512|neon. Returns MB_INVALID_ARGUMENT
 * when the name is unknown or the CPU does not support it. */
MB_API mb_status mb_set_kernel(mb_context* ctx, const char* name);

/* Selects the CPU arithmetic precision for subsequent renders. MB_FLOAT32 is
 * faster but is not suitable for deep zooms (the float coordinates lose
 * detail). Unknown values return MB_INVALID_ARGUMENT. */
MB_API mb_status mb_set_precision(mb_context* ctx, mb_precision precision);

/* Current precision (MB_FLOAT64 or MB_FLOAT32); -1 for a NULL context. */
MB_API int mb_get_precision(const mb_context* ctx);

/* Selects the render backend for subsequent renders. MB_BACKEND_GPU tries
 * CUDA then Vulkan; MB_BACKEND_AUTO also falls back to CPU when no GPU is
 * available or when float64 would be too slow on the GPU. An explicitly
 * requested backend that is unavailable returns MB_GPU_UNAVAILABLE and leaves
 * the previous backend active. MB_INVALID_ARGUMENT is returned for unknown
 * enum values. */
MB_API mb_status mb_set_backend(mb_context* ctx, mb_backend backend);

/* Active backend (MB_BACKEND_CPU / MB_BACKEND_VULKAN / MB_BACKEND_CUDA);
 * -1 for a NULL context. */
MB_API int mb_get_backend(const mb_context* ctx);

/* Active backend name ("cpu", "vulkan", "cuda"); NULL for a NULL context. */
MB_API const char* mb_backend_name(const mb_context* ctx);

/* Selects the GPU device index for subsequent backend creation (0-based).
 * -1 restores the default: MB_GPU_DEVICE / MB_CUDA_DEVICE when set, otherwise
 * the backend heuristic (discrete GPU preferred). When a GPU backend is
 * active it is recreated with the new index; if that fails the previous
 * backend stays active and MB_GPU_UNAVAILABLE is returned. */
MB_API mb_status mb_set_device(mb_context* ctx, int device_index);

/* Active GPU device index; the requested index when the CPU is active;
 * -1 when unset or for a NULL context. */
MB_API int mb_get_device(const mb_context* ctx);

/* Non-zero after the GPU backend failed and the context switched to CPU.
 * The backend stays disabled until mb_set_backend() is called again. */
MB_API int mb_backend_failed(const mb_context* ctx);

/* Human-readable reason for the last backend failure; NULL when none. */
MB_API const char* mb_backend_error(const mb_context* ctx);

/* GPU device name of the active backend; NULL for CPU or a NULL context. */
MB_API const char* mb_device_name(const mb_context* ctx);

/* Whether the active backend supports float64 (CPU returns 1); -1 for NULL. */
MB_API int mb_supports_fp64(const mb_context* ctx);

/* Practical FP64/FP32 throughput ratio of the active GPU (1.0 for CPU).
 * This may run a short GPU microbenchmark on first use; 0.0 for NULL. */
MB_API double mb_fp64_ratio(const mb_context* ctx);

/* Minimum spacing between adjacent float32 coordinates of the current view,
 * measured in ULPs at the local coordinate magnitude. 0 means adjacent pixels
 * collapse to the same float (blocky output); values below 2 indicate severe
 * quantization. -1.0 for a NULL context. */
MB_API double mb_float32_min_step_ulps(const mb_context* ctx);

/* Rebuilds the color map in the requested channel order; affects subsequent
 * renders only. */
MB_API mb_status mb_set_pixel_order(mb_context* ctx, mb_pixel_order order);

/* Color configuration. Builtin palettes are "blackbody" (default),
 * "grayscale" and "classic"; "custom" uses mb_set_palette_stops(). */
MB_API mb_status mb_set_palette(mb_context* ctx, const char* palette);
MB_API const char* mb_palette(const mb_context* ctx);
/* Custom palette stops: "#RRGGBB,..." (uniform) or "#RRGGBB@pos,..."
 * (explicit positions); setting stops selects the custom palette. */
MB_API mb_status mb_set_palette_stops(mb_context* ctx, const char* stops);
MB_API const char* mb_palette_stops(const mb_context* ctx);
/* 0 = normalize custom gradient over max_iterations, >0 = repeat every N
 * iterations. */
MB_API mb_status mb_set_palette_cycle(mb_context* ctx, int cycle);
MB_API int mb_palette_cycle(const mb_context* ctx);
/* 0 = integer iteration colors (default), 1 = smooth linear-table coloring. */
MB_API mb_status mb_set_smooth_color(mb_context* ctx, int enabled);
MB_API int mb_smooth_color(const mb_context* ctx);
/* Interior color packed as 0xRRGGBB (default 0x000000). */
MB_API mb_status mb_set_interior_color(mb_context* ctx, uint32_t rgb);
MB_API uint32_t mb_interior_color(const mb_context* ctx);

/* Renders into the internal buffer. mb_frame_data() then points to
 * `height` rows of BGR8 pixels with stride 3 * mb_storage_width(); only the
 * first mb_width() columns are meaningful. The pointer stays valid until the
 * next render or mb_destroy. */
MB_API mb_status mb_render(mb_context* ctx);
MB_API const unsigned char* mb_frame_data(const mb_context* ctx);

/* Renders into a caller-owned BGR8 buffer. `stride` is in bytes and must be at
 * least 3 * mb_storage_width(); the buffer must stay untouched until the call
 * returns. */
MB_API mb_status mb_render_into(mb_context* ctx, unsigned char* bgr, size_t stride);

/* Renders into the requested outputs: colors (bgr, stride in bytes) and/or
 * per-pixel iteration counts (int32, stride in bytes). At least one output must
 * be set; the buffers must stay untouched until the call returns. */
MB_API mb_status mb_render_outputs(mb_context* ctx,
                                   unsigned char* bgr, size_t bgr_stride,
                                   int32_t* iterations, size_t iterations_stride);

/* Renders the current view and writes it to `path` as BMP or PNM (P6). */
MB_API mb_status mb_write_image(mb_context* ctx, const char* path, mb_image_format format);

/* Requests cancellation of a render in progress; the render call returns
 * MB_CANCELLED with a partially rendered frame. The flag is sticky and is
 * cleared at the beginning of the next render. Thread-safe. */
MB_API void mb_cancel(mb_context* ctx);

/* One-shot render parameters. Set struct_size to sizeof(mb_render_params) so
 * future fields can be added safely. Callers compiled against an older header
 * may pass the older (smaller) sizeof; fields the struct does not cover keep
 * their defaults. The context-based API is a better fit for animation
 * sequences (it keeps the worker pool alive). */
typedef struct mb_render_params {
    size_t struct_size;
    int width;
    int height;
    int max_iterations;
    int threads;              /* 0 = auto */
    double zoom;
    double center_x;
    double center_y;
    const char* kernel;       /* NULL = auto */
    mb_pixel_order pixel_order;
    /* Reserved (set to 0): keeps `precision` out of the 0.6.0 struct's tail
     * padding, so an older caller's struct_size cannot make the library read
     * uninitialized padding as a precision value. Ignored by the library. */
    uint32_t reserved0;
    /* Appended in 0.7.0: read only when struct_size covers this field, so
     * zero-initialized older structs keep MB_FLOAT64. */
    mb_precision precision;
    /* Reserved (set to 0): keeps the appended backend field outside the
     * previous struct's tail padding. */
    uint32_t reserved1;
    /* Appended in 0.7.0: MB_BACKEND_CPU by default. */
    mb_backend backend;
    /* Reserved (set to 0): keeps the appended device field outside the
     * previous struct's tail padding. */
    uint32_t reserved2;
    /* Appended in 0.7.0: GPU device index (-1 = default). */
    int device;
    /* Reserved (set to 0): keeps the appended color fields outside the
     * previous struct's tail padding. */
    uint32_t reserved3;
    /* Appended color fields: each is read only when struct_size covers it.
     * palette = NULL keeps "blackbody" (or "custom" when palette_stops is
     * provided). palette_stops uses the #RRGGBB[,..] or #RRGGBB@pos syntax.
     * palette_cycle 0 = over max_iterations. smooth_color is 0 or 1.
     * interior_color is packed 0xRRGGBB. */
    const char* palette;
    const char* palette_stops;
    int palette_cycle;
    int smooth_color;
    uint32_t interior_color;
} mb_render_params;

/* Renders one frame with the given parameters into the outputs. */
MB_API mb_status mb_render_frame(const mb_render_params* params,
                                 unsigned char* bgr, size_t bgr_stride,
                                 int32_t* iterations, size_t iterations_stride);

/* Renders one frame with the given parameters and writes it to `path`. */
MB_API mb_status mb_render_image(const mb_render_params* params, const char* path, mb_image_format format);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* MANDELBROT_EXPLORER_H */
