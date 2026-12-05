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
    static const float2 corners[3] = {
        float2( 0.0, -0.7),   // bottom
        float2( 0.7,  0.6),   // right
        float2(-0.7,  0.6)    // left
    };
    static const float3 colours[3] = {
        float3(1.0, 0.0, 0.0),   // red
        float3(0.0, 1.0, 0.0),   // green
        float3(0.0, 0.0, 1.0)    // blue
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
