#include <shaderc/shaderc.hpp>
#include <cstdio>
#include <vector>
#include <cstring>

static const char *kFsrSrc = R"FSR(
#version 430

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

layout(binding = 0) uniform sampler2D srcTex;
layout(binding = 1, rgba8) uniform writeonly image2D dstImage;

layout(push_constant) uniform Push {
    ivec2 outSize;   // output (window) size in pixels
    vec2  inSize;    // input (guest) size in pixels
    float sharpen;   // 0 = none, 1 = full FSR sharpening
} fsr;

void main() {
    ivec2 pix = ivec2(gl_GlobalInvocationID.xy);
    if (pix.x >= fsr.outSize.x || pix.y >= fsr.outSize.y)
        return;

    vec2 uv = (vec2(pix) + 0.5) / vec2(fsr.outSize);

    vec2 base = uv * fsr.inSize - 0.5;
    vec2 f = fract(base);
    vec2 i0 = floor(base);

    vec4 c00 = texture(srcTex, (i0 + vec2(0.5, 0.5)) / fsr.inSize);
    vec4 c10 = texture(srcTex, (i0 + vec2(1.5, 0.5)) / fsr.inSize);
    vec4 c01 = texture(srcTex, (i0 + vec2(0.5, 1.5)) / fsr.inSize);
    vec4 c11 = texture(srcTex, (i0 + vec2(1.5, 1.5)) / fsr.inSize);

    vec4 x0 = mix(c00, c10, f.x);
    vec4 x1 = mix(c01, c11, f.x);
    vec4 col = mix(x0, x1, f.y);

    if (fsr.sharpen > 0.0) {
        vec4 blur = (c00 + c10 + c01 + c11) * 0.25;
        col = clamp(mix(col, col + (col - blur) * fsr.sharpen, 1.0), 0.0, 1.0);
    }

    imageStore(dstImage, pix, col);
}
)FSR";

int main() {
    shaderc::Compiler compiler;
    shaderc::CompileOptions opts;
    opts.SetTargetSpirv(shaderc_spirv_version_1_0);
    opts.SetOptimizationLevel(shaderc_optimization_level_size);

    auto result = compiler.CompileGlslToSpv(kFsrSrc, strlen(kFsrSrc),
                                            shaderc_glsl_compute_shader,
                                            "fsr.comp", opts);
    if (result.GetCompilationStatus() != shaderc_compilation_status_success) {
        fprintf(stderr, "Compile failed: %s\n", result.GetErrorMessage().c_str());
        return 1;
    }

    const uint32_t *spv = result.cbegin();
    size_t nwords = result.cend() - result.cbegin();
    size_t sz = nwords * sizeof(uint32_t);
    fprintf(stderr, "SPIR-V size: %zu bytes (%zu words)\n", sz, nwords);

    // Emit as C array
    printf("static const uint32_t kFsrSpv[] = {\n");
    for (size_t i = 0; i < nwords; i++) {
        printf("0x%08x,%s\n", spv[i], (i == nwords-1) ? "" : " ");
        if ((i + 1) % 8 == 0 && i != nwords-1) printf("\n");
    }
    printf("};\n");
    printf("static const size_t kFsrSpvLen = %zu;\n", sz);
    return 0;
}