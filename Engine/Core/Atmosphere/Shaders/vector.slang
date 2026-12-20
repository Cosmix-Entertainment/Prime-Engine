// Vector: solid-colour 2D triangles.
//
// WHY A VERTEX BUFFER NOW: triangle.slang builds its geometry from
// SV_VertexID because it only needed to prove a depth test. A vector canvas
// has real geometry - tessellated fills and expanded strokes - so this is the
// first pipeline in Atmosphere with a vertex input layout and a buffer.
//
// WHY PIXEL COORDINATES: the app tessellates in canvas pixels (top-left
// origin, y down, the same space the editor UI works in). The shader converts
// pixels to clip space with the target size, which arrives as a push constant
// (root constant #0). No per-draw transform is needed: the app bakes pan/zoom
// into the vertices, which is also where the tessellation tolerance comes from.
//
// WHY NO DEPTH: 2D drawing is painter's order - later triangles win. The
// pipeline disables the depth test and blending is on, so shapes and onion
// skin can have alpha.

struct VSIn {
    [[vk::location(0)]] float2 pos : POSITION0;
    [[vk::location(1)]] float4 colour : COLOR0;
};

struct VSOut {
    float4 pos : SV_Position;
    float4 colour : COLOR0;
};

struct ViewportConstants {
    float2 size;
};

[[vk::push_constant]] ViewportConstants gViewport;

[shader("vertex")]
VSOut vsMain(VSIn v) {
    VSOut o;
    // Pixel (0,0) is the top-left of the target; clip (-1,+1) is the top-left.
    o.pos = float4(
        v.pos.x / gViewport.size.x * 2.0 - 1.0,
        1.0 - v.pos.y / gViewport.size.y * 2.0,
        0.0,
        1.0);
    o.colour = v.colour;
    return o;
}

[shader("fragment")]
float4 fsMain(VSOut i) : SV_Target {
    return i.colour;
}
