// Text/UI images: textured alpha-blended quads.
//
// Same pixel-space geometry as vector.slang, plus a UV and a texture. The
// atlas stores white glyphs with coverage in alpha; the fragment multiplies
// the vertex colour by that coverage, so one atlas can draw text in any
// colour. Sampler + texture live at descriptor set 0, bindings 0 and 1 -
// the same layout composite.slang uses.

struct VSIn {
    [[vk::location(0)]] float2 pos : POSITION0;
    [[vk::location(1)]] float2 uv : TEXCOORD0;
    [[vk::location(2)]] float4 colour : COLOR0;
};

struct VSOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 colour : COLOR0;
};

struct ViewportConstants {
    float2 size;
};

[[vk::push_constant]] ViewportConstants gViewport;
[[vk::binding(0, 0)]] SamplerState atlasSampler;
[[vk::binding(1, 0)]] Texture2D<float4> atlasTexture;

[shader("vertex")]
VSOut vsMain(VSIn v) {
    VSOut o;
    o.pos = float4(
        v.pos.x / gViewport.size.x * 2.0 - 1.0,
        1.0 - v.pos.y / gViewport.size.y * 2.0,
        0.0,
        1.0);
    o.uv = v.uv;
    o.colour = v.colour;
    return o;
}

[shader("fragment")]
float4 fsMain(VSOut i) : SV_Target {
    float4 texel = atlasTexture.Sample(atlasSampler, i.uv);
    // RGB is multiplied by the vertex colour: a white atlas (text glyphs)
    // takes the tint, a coloured texture (icons/images) draws its own colours.
    return float4(texel.rgb * i.colour.rgb, texel.a * i.colour.a);
}
