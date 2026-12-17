// Shared smooth-color helper for the Vulkan shaders. The smooth correction
// table is uploaded right after the max_iterations+1 color_map entries as
// uint32-packed floats.
const int MB_SMOOTH_SEGMENTS = 512;
const double MB_SMOOTH_MIN_R2 = 4.0;
const double MB_SMOOTH_MAX_R2 = 256.0;

uint mb_color_for_pixel(uint max_iterations, int iter, double escape_r2, bool smooth_enabled) {
    if (!smooth_enabled || iter >= int(max_iterations)) {
        return color_map[iter];
    }
    const double value = clamp(escape_r2, MB_SMOOTH_MIN_R2, MB_SMOOTH_MAX_R2);
    const double scaled =
        (value - MB_SMOOTH_MIN_R2) * (double(MB_SMOOTH_SEGMENTS) /
                                      (MB_SMOOTH_MAX_R2 - MB_SMOOTH_MIN_R2));
    int table_index = int(scaled);
    if (table_index >= MB_SMOOTH_SEGMENTS) {
        table_index = MB_SMOOTH_SEGMENTS - 1;
    }
    const double fraction = scaled - double(table_index);
    const uint table_base = max_iterations + 1u;
    const double a = double(uintBitsToFloat(color_map[table_base + uint(table_index)]));
    const double b = double(uintBitsToFloat(color_map[table_base + uint(table_index) + 1u]));
    const double correction = a + ((b - a) * fraction);
    const double max_position =
        double(max_iterations > 1u ? max_iterations - 1u : 0u);
    double position = double(iter) + correction;
    if (!(position >= 0.0)) {
        position = 0.0;
    } else if (position > max_position) {
        position = max_position;
    }
    int index = int(position);
    if (index >= int(max_iterations)) {
        index = int(max_iterations) - 1;
    }
    if (index < 0) {
        index = 0;
    }
    const int next = index + 1 < int(max_iterations) ? index + 1 : index;
    const double t = position - double(index);
    const uint ca = color_map[index];
    const uint cb = color_map[next];
    uint result = 0u;
    for (int shift = 0; shift < 24; shift += 8) {
        const uint mask = 255u;
        const double av = double((ca >> uint(shift)) & mask);
        const double bv = double((cb >> uint(shift)) & mask);
        int rounded = int(av + ((bv - av) * t) + 0.5);
        if (rounded < 0) {
            rounded = 0;
        } else if (rounded > 255) {
            rounded = 255;
        }
        result |= uint(rounded) << uint(shift);
    }
    return result;
}
