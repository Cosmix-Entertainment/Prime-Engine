// msdf_text.slang

struct VertexInput {
    float2 position : POSITION;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR0;
};

struct VertexOutput {
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
    float4 color    : COLOR0;
};

struct Uniforms {
    float4x4 viewProj;
    float4   outlineColor;
    float    pxRange;         // Screen-space pixel range (e.g., 4.0)
    float    outlineWidth;    // 0.0 = no outline, up to ~0.5
    float    shadowSoftness;  // Optional smoothing tweak
};

[[vk::binding(0, 0)]] ConstantBuffer<Uniforms> ubo;
[[vk::binding(1, 0)]] Sampler2D msdfAtlas;

float median(float r, float g, float b) {
    return max(min(r, g), min(max(r, g), b));
}

float screenPxRange(float2 uv) {
    uint width, height;
    msdfAtlas.GetDimensions(width, height);
    float2 unitRange = float2(ubo.pxRange) / float2(width, height);
    float2 screenTexSize = float2(1.0) / fwidth(uv);
    return max(0.5 * dot(unitRange, screenTexSize), 1.0);
}

[shader("vertex")]
VertexOutput vsMain(VertexInput input) {
    VertexOutput output;
    output.position = mul(ubo.viewProj, float4(input.position, 0.0, 1.0));
    output.uv       = input.uv;
    output.color    = input.color;
    return output;
}

[shader("fragment")]
float4 fsMain(VertexOutput input) : SV_Target {
    // Sample RGB (and optionally A if using MTSDF for soft shadows/glows)
    float4 msd = msdfAtlas.Sample(input.uv);
    float sd   = median(msd.r, msd.g, msd.b);

    float pxDist = screenPxRange(input.uv) * (sd - 0.5);
    float fillAlpha = clamp(pxDist + 0.5, 0.0, 1.0);

    // Optional outline rendering
    if (ubo.outlineWidth > 0.0) {
        float outlineDist  = screenPxRange(input.uv) * (sd - (0.5 - ubo.outlineWidth));
        float outlineAlpha = clamp(outlineDist + 0.5, 0.0, 1.0);

        float4 fill    = float4(input.color.rgb, input.color.a * fillAlpha);
        float4 outline = float4(ubo.outlineColor.rgb, ubo.outlineColor.a * outlineAlpha);

        // Alpha-blend fill over outline
        return lerp(outline, fill, fillAlpha);
    }

    return float4(input.color.rgb, input.color.a * fillAlpha);
}