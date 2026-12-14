#include "MandelbrotKernel.h"
#include <string_view>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#endif

namespace {

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
auto cpu_supports_avx512() -> bool {
    int regs[4] = {};
    __cpuid(regs, 0);
    if (regs[0] < 7) {
        return false;
    }
    __cpuidex(regs, 1, 0);
    if ((regs[2] & (1 << 27)) == 0) { // OSXSAVE
        return false;
    }
    const unsigned long long xcr0 = _xgetbv(0);
    if ((xcr0 & 0xE6ULL) != 0xE6ULL) { // SSE + AVX + opmask + ZMM_Hi256 + Hi16_ZMM state
        return false;
    }
    __cpuidex(regs, 7, 0);
    return (regs[1] & (1 << 16)) != 0; // EBX bit 16 = AVX-512F
}

auto cpu_supports_avx2_fma() -> bool {
    int regs[4] = {};
    __cpuid(regs, 0);
    if (regs[0] < 7) {
        return false;
    }
    __cpuidex(regs, 1, 0);
    const bool osxsave = (regs[2] & (1 << 27)) != 0;
    const bool avx = (regs[2] & (1 << 28)) != 0;
    const bool fma = (regs[2] & (1 << 12)) != 0;
    if (!osxsave || !avx || !fma) {
        return false;
    }
    const unsigned long long xcr0 = _xgetbv(0);
    if ((xcr0 & 0x6ULL) != 0x6ULL) { // XMM + YMM state enabled by the OS
        return false;
    }
    __cpuidex(regs, 7, 0);
    return (regs[1] & (1 << 5)) != 0; // EBX bit 5 = AVX2
}
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
bool cpu_supports_avx512() {
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx512f");
}

bool cpu_supports_avx2_fma() {
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
}
#endif

} // namespace

auto select_kernel() -> KernelSelection {
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
    if (cpu_supports_avx512()) {
        return {.function=render_row_avx512, .function_f32=render_row_avx512_f32, .name="avx512"};
    }
    if (cpu_supports_avx2_fma()) {
        return {.function=render_row_avx2, .function_f32=render_row_avx2_f32, .name="avx2"};
    }
    return {.function=render_row_scalar, .function_f32=render_row_scalar_f32, .name="scalar"};
#elif defined(__aarch64__)
    return {.function=render_row_neon, .function_f32=render_row_neon_f32, .name="neon"};
#else
    return {.function=render_row_scalar, .function_f32=render_row_scalar_f32, .name="scalar"};
#endif
}

auto select_perturbation_kernel() -> PerturbationKernelSelection {
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
    if (cpu_supports_avx2_fma()) {
        return {.function=render_row_perturbation_avx2, .name="avx2"};
    }
#endif
    return {.function=render_row_perturbation_scalar, .name="scalar"};
}

auto find_perturbation_kernel(const char* name) -> PerturbationKernelSelection {
    const std::string_view requested{name};
    if (requested == "auto") {
        return select_perturbation_kernel();
    }
    if (requested == "scalar") {
        return {.function=render_row_perturbation_scalar, .name="scalar"};
    }
    if (requested == "bla-scalar") {
        return {.function=render_row_perturbation_bla, .name="bla-scalar"};
    }
    if (requested == "bla") {
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
        // AVX-512 is opt-in: an eight-lane group is more conservative about
        // committing blocks than the four-lane AVX2 kernel.
        if (cpu_supports_avx2_fma()) {
            return {.function=render_row_perturbation_bla_avx2, .name="bla"};
        }
#elif defined(__aarch64__)
        return {.function=render_row_perturbation_bla_neon, .name="bla"};
#endif
        return {.function=render_row_perturbation_bla, .name="bla"};
    }
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
    if (requested == "avx2" && cpu_supports_avx2_fma()) {
        return {.function=render_row_perturbation_avx2, .name="avx2"};
    }
    if (requested == "bla-avx2" && cpu_supports_avx2_fma()) {
        return {.function=render_row_perturbation_bla_avx2, .name="bla-avx2"};
    }
    if (requested == "bla-avx512" && cpu_supports_avx512()) {
        return {.function=render_row_perturbation_bla_avx512, .name="bla-avx512"};
    }
#elif defined(__aarch64__)
    if (requested == "bla-neon") {
        return {.function=render_row_perturbation_bla_neon, .name="bla-neon"};
    }
#endif
    return {};
}

auto find_kernel(const char* name) -> KernelSelection {
    const std::string_view requested{name};
    if (requested == "auto") {
        return select_kernel();
    }
    if (requested == "scalar") {
        return {.function=render_row_scalar, .function_f32=render_row_scalar_f32, .name="scalar"};
    }
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
    if (requested == "avx2" && cpu_supports_avx2_fma()) {
        return {.function=render_row_avx2, .function_f32=render_row_avx2_f32, .name="avx2"};
    }
    if (requested == "avx512" && cpu_supports_avx512()) {
        return {.function=render_row_avx512, .function_f32=render_row_avx512_f32, .name="avx512"};
    }
#elif defined(__aarch64__)
    if (requested == "neon") {
        return {.function=render_row_neon, .function_f32=render_row_neon_f32, .name="neon"};
    }
#endif
    return {.function=nullptr, .function_f32=nullptr, .name=nullptr};
}
