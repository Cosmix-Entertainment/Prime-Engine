// Two triangles, at two depths. No vertex buffer.
//
// WHY NO VERTEX BUFFER STILL: the point of this step is depth, not a mesh path.
// Six hard-coded positions indexed by SV_VertexID means the pipeline needs no
// vertex input layout and no buffer - the smallest thing that can prove a depth
// test. MeshGeneration and a real vertex path come next, on top of this.
//
// WHY TWO TRIANGLES: one triangle cannot show depth. Two, at different z and
// overlapping, can - the near one must win where they overlap. That is the whole
// proof: before depth the second draw simply painted over the first, so the far
// triangle appeared in front. With a LESS test and the depth buffer cleared to
// 1.0, the near triangle wins and the far one is hidden behind it.
//
// WHY THE COLOURS ARE FLAT: each corner is a different colour so the pixel proof
// can tell the triangles apart from the clear colour AND from each other, and
// see that the rasteriser interpolated between corners. The two triangles also
// differ in palette - near is red/green/blue, far is magenta/yellow/cyan - so a
// single pixel proves WHICH triangle won it.

struct VSOut {
    float4 pos : SV_Position;
    float3 colour : COLOR0;
};

[shader("vertex")]
VSOut vsMain(uint id : SV_VertexID) {
    // Clip space. z is the depth: in Vulkan clip space z is 0 at the near plane
    // and 1 at the far one, and the pipeline keeps LESS, so SMALLER z wins.
    // NOTE the z values are POSITIVE and inside 0..1. Clip space is not view
    // space: the clip volume is 0 <= z <= w, and w is 1 here, so a negative z
    // (-0.2) would sit in FRONT of the near plane and be clipped away entirely.
    // So the near triangle takes 0.2 and the far one 0.8, both legal, and the
    // near one wins the LESS test because 0.2 < 0.8.
    //
    // WHICH WAY IS UP: Vulkan clip space has +y pointing DOWN. NRI negates the
    // viewport height to flip that (originBottomLeft = false), because this
    // engine is right-handed and y-up - so the flip and the convention cancel,
    // and POSITIVE y here is the TOP of the window, NEGATIVE y the bottom.
    // These corners were first written the other way round, which drew the
    // triangle point-down: one apex at -0.7 on the floor and both base corners
    // at +0.6 in the air. Apex is +0.7 now, base on the floor.
    //
    // The two triangles are also offset in x so they only partly overlap: the
    // near one sits left, the far one right, and the band where they cross is
    // the strip the depth test is judged on.
    static const float3 corners[6] = {
        float3(-0.5,  0.7, 0.2),   // near apex, top
        float3(-1.2, -0.6, 0.2),   // near bottom left
        float3( 0.2, -0.6, 0.2),   // near bottom right
        float3( 0.5,  0.6, 0.8),   // far apex, top - lower and narrower
        float3(-0.2, -0.4, 0.8),   // far bottom left
        float3( 1.2, -0.4, 0.8)    // far bottom right
    };
    static const float3 colours[6] = {
        float3(1.0, 0.0, 0.0),   // red     - near apex
        float3(0.0, 0.0, 1.0),   // blue    - near bottom left
        float3(0.0, 1.0, 0.0),   // green   - near bottom right
        float3(1.0, 0.0, 1.0),   // magenta - far apex
        float3(1.0, 1.0, 0.0),   // yellow  - far bottom left
        float3(0.0, 1.0, 1.0)    // cyan    - far bottom right
    };

    VSOut o;
    o.pos = float4(corners[id].xy, corners[id].z, 1.0);
    o.colour = colours[id];
    return o;
}

[shader("fragment")]
float4 fsMain(VSOut i) : SV_Target {
    return float4(i.colour, 1.0);
}
