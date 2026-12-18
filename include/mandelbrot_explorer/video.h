/* Video export API (zoom animation -> video file).
 *
 * This API lives in the OpenCV-based `mandelbrot_explorer_video` shared library so the
 * core `mandelbrot` library stays dependency-free. Build one target with the
 * application's zoom animation (see src/ViewSequence.h) and encode it with the
 * configured codec (see src/VideoCodec.h).
 */
#ifndef MANDELBROT_EXPLORER_VIDEO_H
#define MANDELBROT_EXPLORER_VIDEO_H

#include <stddef.h>
#include "mandelbrot_explorer/mandelbrot_explorer.h"

#if defined(_WIN32)
#  if defined(MANDELBROT_EXPLORER_VIDEO_BUILD)
#    define MB_VIDEO_API __declspec(dllexport)
#  else
#    define MB_VIDEO_API __declspec(dllimport)
#  endif
#else
#  define MB_VIDEO_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Animation easing curve for the exponential zoom between start_zoom and
 * end_zoom. */
#ifdef __cplusplus
typedef enum mb_easing : int {
#else
typedef enum mb_easing {
#endif
    MB_EASING_SMOOTHSTEP = 0, /* cubic-Bezier smoothstep (default) */
    MB_EASING_LINEAR = 1,     /* constant per-frame zoom ratio */
} mb_easing;

/* One-shot video export parameters. Set struct_size to sizeof(mb_video_params)
 * so future fields can be added safely: callers compiled against an older
 * header may pass a smaller struct_size, and the fields their struct does not
 * cover fall back to the defaults (the command line application's animation).
 * The accepted codec names also match the application. */
typedef struct mb_video_params {
    size_t struct_size;
    int width;
    int height;
    int max_iterations;
    int threads;               /* 0 = auto */
    double fps;
    double duration_seconds;   /* fps * duration must be at least 1 frame */
    const char* kernel;        /* NULL = auto (scalar|avx2|avx512|neon) */
    mb_pixel_order pixel_order;
    const char* codec;         /* NULL = "mp4v" (mp4v|h264|h265|vp9|av1|mjpg) */
    int quality;               /* 0..100, -1 = encoder default */
    /* Custom view (appended in 0.7.0; defaults reproduce the application's
     * animation). All four fields are read only when struct_size covers the
     * whole struct, so older callers keep the defaults. */
    double center_x;           /* animation center, finite */
    double center_y;
    double start_zoom;         /* zoom of the first frame; <= 0 = default (0.8) */
    double end_zoom;           /* zoom of the last frame; <= 0 keeps the default
                                * depth factor (start_zoom * 1.05^280).
                                * start_zoom == end_zoom renders a static view */
    /* CPU arithmetic precision (appended after the view fields). Read only when
     * struct_size covers it; older callers keep MB_FLOAT64. MB_FLOAT32 is
     * faster but loses coordinate detail at deep zooms. */
    mb_precision precision;
    /* Reserved (set to 0): keeps the appended backend field outside the
     * previous struct's tail padding. */
    uint32_t reserved1;
    /* Render backend (appended after precision). Read only when struct_size
     * covers it; older callers keep MB_BACKEND_CPU. */
    mb_backend backend;
    /* Reserved (set to 0): keeps the appended device field outside the
     * previous struct's tail padding. */
    uint32_t reserved2;
    /* GPU device index (appended in 0.7.0; -1 = default). Read only when
     * struct_size covers it. */
    int device;
    /* Reserved (set to 0): keeps the appended easing field outside the
     * previous struct's tail padding. */
    uint32_t reserved3;
    /* Animation easing (appended after the device field): smoothstep or
     * linear. Read only when struct_size covers it; older callers keep
     * MB_EASING_SMOOTHSTEP. */
    mb_easing easing;
    /* Reserved (set to 0): keeps the appended color fields outside the
     * previous struct's tail padding. */
    uint32_t reserved4;
    /* Appended color fields (same semantics as mb_render_params). */
    const char* palette;
    const char* palette_stops;
    int palette_cycle;
    int smooth_color;
    uint32_t interior_color;
} mb_video_params;

/* Renders the animation and writes it to `path`. Returns MB_VIDEO_ERROR when
 * the encoder cannot be opened (for example when OpenCV has no usable video
 * backend); the message is available through mb_video_last_error(). */
MB_VIDEO_API mb_status mb_write_video(const mb_video_params* params, const char* path);

/* Message of the last failed mb_write_video() call on this thread. Never NULL. */
MB_VIDEO_API const char* mb_video_last_error(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* MANDELBROT_EXPLORER_VIDEO_H */
