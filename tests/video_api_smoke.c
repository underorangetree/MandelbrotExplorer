#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "mandelbrot_explorer/mandelbrot_explorer.h"
#include "mandelbrot_explorer/video.h"

int main(void) {
    mb_video_params params;
    memset(&params, 0, sizeof(params));
    params.struct_size = sizeof(params);
    params.width = 320;
    params.height = 240;
    params.max_iterations = 64;
    params.threads = 2;
    params.fps = 5.0;
    params.duration_seconds = 1.0;
    params.kernel = "scalar";
    params.pixel_order = MB_BGR;
    params.backend = MB_BACKEND_CPU;
    params.codec = "mp4v";
    params.quality = -1;

    /* Invalid parameters are rejected before touching the encoder. */
    if (mb_write_video(NULL, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
        return 1;
    }
    if (mb_write_video(&params, NULL) != MB_INVALID_ARGUMENT) {
        return 1;
    }
    if (mb_write_video(&params, "") != MB_INVALID_ARGUMENT) {
        return 1;
    }
    {
        mb_video_params bad = params;
        bad.fps = 0.0;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.fps = NAN;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.duration_seconds = 0.1; /* fps * duration < 1 frame */
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.duration_seconds = NAN;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.codec = "bogus";
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.kernel = "bogus";
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.pixel_order = (mb_pixel_order)9;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.precision = (mb_precision)9;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.backend = (mb_backend)9;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.device = -2;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.easing = (mb_easing)9;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.palette = "bogus";
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.palette_stops = "bad";
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.palette_cycle = -1;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.smooth_color = 2;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.interior_color = 0x1000000u;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.center_x = NAN;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.start_zoom = INFINITY;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
        bad = params;
        bad.struct_size = 0;
        if (mb_write_video(&bad, "video_api_smoke.mp4") != MB_INVALID_ARGUMENT) {
            return 1;
        }
    }
    if (mb_video_last_error() == NULL || mb_video_last_error()[0] == '\0') {
        fprintf(stderr, "a failed call must leave an error message behind\n");
        return 1;
    }

    /* An unwritable path fails while opening the encoder (MB_VIDEO_ERROR, not
     * a crash); this is not the "no backend" skip path. */
    if (mb_write_video(&params, "no_such_directory/video_api_smoke.mp4") != MB_VIDEO_ERROR) {
        fprintf(stderr, "an unwritable path must report MB_VIDEO_ERROR\n");
        return 1;
    }

    /* The main write covers the default codec (NULL) and the quality path. */
    params.codec = NULL;
    params.quality = 50;
    const mb_status status = mb_write_video(&params, "video_api_smoke.mp4");
    if (status == MB_VIDEO_ERROR) {
        fprintf(stderr, "no usable video backend: %s\n", mb_video_last_error());
        return 3; /* skipped, like the CLI video test */
    }
    if (status != MB_OK) {
        fprintf(stderr, "mb_write_video failed (%d): %s\n", (int)status, mb_video_last_error());
        return 1;
    }

    FILE* file = fopen("video_api_smoke.mp4", "rb");
    if (file == NULL) {
        return 1;
    }
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fclose(file);
    remove("video_api_smoke.mp4");
    if (size <= 0) {
        return 1;
    }

    /* Backend policy: an explicit GPU either renders or fails cleanly, while
     * AUTO falls back to the CPU when no GPU backend is available. */
    {
        mb_video_params gpu = params;
        gpu.width = 160;
        gpu.height = 120;
        gpu.max_iterations = 8;
        gpu.backend = MB_BACKEND_VULKAN;
        mb_status gpu_status = mb_write_video(&gpu, "video_api_smoke_gpu.mp4");
        if (gpu_status != MB_OK && gpu_status != MB_GPU_UNAVAILABLE) {
            return 1;
        }
        remove("video_api_smoke_gpu.mp4");

        gpu.backend = MB_BACKEND_CUDA;
        gpu_status = mb_write_video(&gpu, "video_api_smoke_gpu.mp4");
        if (gpu_status != MB_OK && gpu_status != MB_GPU_UNAVAILABLE) {
            return 1;
        }
        remove("video_api_smoke_gpu.mp4");

        gpu.backend = MB_BACKEND_GPU;
        gpu_status = mb_write_video(&gpu, "video_api_smoke_gpu.mp4");
        if (gpu_status != MB_OK && gpu_status != MB_GPU_UNAVAILABLE) {
            return 1;
        }
        remove("video_api_smoke_gpu.mp4");

        gpu.backend = MB_BACKEND_AUTO;
        gpu_status = mb_write_video(&gpu, "video_api_smoke_auto.mp4");
        if (gpu_status == MB_VIDEO_ERROR) {
            fprintf(stderr, "no usable video backend: %s\n", mb_video_last_error());
            return 3;
        }
        if (gpu_status != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_auto.mp4");
    }

    /* Custom view: the appended fields are read when struct_size covers the
     * whole struct (these run after the backend check, so a missing encoder
     * still only skips the test). */
    {
        mb_video_params custom = params;
        custom.center_x = -0.5;
        custom.center_y = 0.0;
        custom.start_zoom = 1.0;
        custom.end_zoom = 2.0;
        if (mb_write_video(&custom, "video_api_smoke_view.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_view.mp4");

        /* start_zoom == end_zoom renders a static view. */
        custom.start_zoom = 1.5;
        custom.end_zoom = 1.5;
        if (mb_write_video(&custom, "video_api_smoke_static.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_static.mp4");

        /* Linear easing is accepted through the appended easing field. */
        custom.start_zoom = 1.0;
        custom.end_zoom = 2.0;
        custom.easing = MB_EASING_LINEAR;
        if (mb_write_video(&custom, "video_api_smoke_linear.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_linear.mp4");
    }

    /* A struct sized like the original 0.6.0 layout keeps every default. */
    {
        mb_video_params old;
        memset(&old, 0, sizeof(old));
        old.struct_size = offsetof(mb_video_params, center_x);
        old.width = 160;
        old.height = 120;
        old.max_iterations = 8;
        old.threads = 1;
        old.fps = 2.0;
        old.duration_seconds = 1.0;
        old.kernel = "scalar";
        old.pixel_order = MB_BGR;
        if (mb_write_video(&old, "video_api_smoke_old.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_old.mp4");
    }

    /* A 0.7.0-sized struct (custom view, before the precision field) must
     * still read the view fields while keeping float64. */
    {
        mb_video_params view_only;
        memset(&view_only, 0, sizeof(view_only));
        view_only.struct_size = offsetof(mb_video_params, precision);
        view_only.width = 160;
        view_only.height = 120;
        view_only.max_iterations = 8;
        view_only.threads = 1;
        view_only.fps = 2.0;
        view_only.duration_seconds = 1.0;
        view_only.kernel = "scalar";
        view_only.pixel_order = MB_BGR;
        view_only.center_x = -0.5;
        view_only.center_y = 0.0;
        view_only.start_zoom = 1.0;
        view_only.end_zoom = 1.0;
        if (mb_write_video(&view_only, "video_api_smoke_view_only.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_view_only.mp4");
    }

    /* A struct with the precision field but before the backend field must
     * keep CPU and ignore the reserved padding. */
    {
        mb_video_params no_backend = params;
        no_backend.struct_size = offsetof(mb_video_params, backend);
        no_backend.reserved1 = 0xFFFFFFFFu;
        no_backend.width = 160;
        no_backend.height = 120;
        no_backend.max_iterations = 8;
        no_backend.precision = MB_FLOAT32;
        if (mb_write_video(&no_backend, "video_api_smoke_no_backend.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_no_backend.mp4");
    }

    /* A struct with the backend field but before the appended device field
     * must ignore the device value. */
    {
        mb_video_params before_device = params;
        before_device.struct_size = offsetof(mb_video_params, device);
        before_device.device = 999;
        before_device.width = 160;
        before_device.height = 120;
        before_device.max_iterations = 8;
        if (mb_write_video(&before_device, "video_api_smoke_before_device.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_before_device.mp4");
    }

    /* A 0.8.0-sized struct (through device, before the reserved padding and
     * easing field) must keep smoothstep and not read tail bytes as easing. */
    {
        mb_video_params before_easing = params;
        before_easing.struct_size = offsetof(mb_video_params, easing);
        before_easing.easing = (mb_easing)99;
        before_easing.reserved3 = 0xFFFFFFFFu;
        before_easing.width = 160;
        before_easing.height = 120;
        before_easing.max_iterations = 8;
        if (mb_write_video(&before_easing, "video_api_smoke_before_easing.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_before_easing.mp4");
    }

    /* Color fields work through the appended mb_video_params layout. */
    {
        mb_video_params colored = params;
        colored.width = 160;
        colored.height = 120;
        colored.max_iterations = 8;
        colored.palette = "custom";
        colored.palette_stops = "#000000@0,#ff0000@0.25,#ffffff@1";
        colored.palette_cycle = 16;
        colored.smooth_color = 1;
        colored.interior_color = 0x102030u;
        if (mb_write_video(&colored, "video_api_smoke_color.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_color.mp4");
    }

    /* A struct ending before the appended color fields must ignore them. */
    {
        mb_video_params before_color = params;
        before_color.struct_size = offsetof(mb_video_params, palette);
        before_color.palette = "bogus";
        before_color.palette_stops = "bad";
        before_color.palette_cycle = -1;
        before_color.smooth_color = 9;
        before_color.width = 160;
        before_color.height = 120;
        before_color.max_iterations = 8;
        if (mb_write_video(&before_color, "video_api_smoke_before_color.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_before_color.mp4");
    }

    /* Float32 arithmetic renders the animation too. */
    {
        mb_video_params fast = params;
        fast.width = 160;
        fast.height = 120;
        fast.max_iterations = 8;
        fast.precision = MB_FLOAT32;
        if (mb_write_video(&fast, "video_api_smoke_f32.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_f32.mp4");
    }

    /* RGB output with the encoder-default quality. */
    {
        mb_video_params rgb = params;
        rgb.width = 160;
        rgb.height = 120;
        rgb.max_iterations = 8;
        rgb.pixel_order = MB_RGB;
        rgb.quality = -1;
        if (mb_write_video(&rgb, "video_api_smoke_rgb.mp4") != MB_OK) {
            return 1;
        }
        remove("video_api_smoke_rgb.mp4");
    }

    printf("video api smoke OK (%ld bytes)\n", size);
    return 0;
}
