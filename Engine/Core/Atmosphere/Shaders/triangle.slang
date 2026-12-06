// The first real draw: one triangle, no vertex buffer.
//
// WHY NO VERTEX BUFFER: the point of this step is to prove a pipeline and a
// draw work at all, not to build a mesh path yet. Three hard-coded positions
// indexed by SV_VertexID means the pipeline needs no vertex input layout and
// no buffer to bind - the smallest thing that puts geometry on screen.
// MeshGeneration and a real vertex path come next, on top of this.
//
// WHY THE COLOURS ARE FLAT: each corner is a different colour so the pixel
// proof can tell the triangle apart from the clear colour AND see that the
// rasteriser interpolated between the corners, rather than filling one flat
// colour. If only one corner's colour appears, interpolation is broken.

struct VSOut {
    float4 pos : SV_Position;
    float3 colour : COLOR0;
};

[shader("vertex")]
VSOut vsMain(uint id : SV_VertexID) {
    // Clip space, so no matrices yet. Counter-clockwise, which is the winding
    // the pipeline is configured to keep.
    //
    // WHICH WAY IS UP: Vulkan clip space has +y pointing DOWN. NRI negates the
    // viewport height to flip that (originBottomLeft = false), because this
    // engine is right-handed and y-up - so the flip and the convention cancel,
    // and POSITIVE y here is the TOP of the window, NEGATIVE y the bottom.
    // These corners were first written the other way round, which drew the
    // triangle point-down: one apex at -0.7 on the floor and both base corners
    // at +0.6 in the air. Apex is +0.7 now, base on the floor.
    static const float2 corners[3] = {
        float2( 0.0,  0.7),   // apex, top
        float2(-0.7, -0.6),   // bottom left
        float2( 0.7, -0.6)    // bottom right
    };
    static const float3 colours[3] = {
        float3(1.0, 0.0, 0.0),   // red   - apex
        float3(0.0, 0.0, 1.0),   // blue  - bottom left
        float3(0.0, 1.0, 0.0)    // green - bottom right
    };

    VSOut o;
    o.pos = float4(corners[id], 0.0, 1.0);
    o.colour = colours[id];
    return o;
}

[shader("fragment")]
float4 fsMain(VSOut i) : SV_Target {
    return float4(i.colour, 1.0);
}
