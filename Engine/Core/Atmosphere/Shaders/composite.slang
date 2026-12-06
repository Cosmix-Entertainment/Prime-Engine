// Composite: copy the scene's colour target onto the swapchain image.
//
// WHY THIS EXISTS: the scene no longer draws into the window. It draws into an
// owned colour texture, and this pass puts that texture on screen. The gap
// between them is where every later effect lives - post processing, camera
// stacking, UI over 3D - because those all read a finished image and write
// another one. This pass is the first and simplest of that family: it reads one
// texture and writes it unchanged.
//
// WHY A FULL-SCREEN TRIANGLE, not a quad: three vertices that overshoot the
// viewport (-1..3) cover it exactly with no seam down the middle, so there is no
// diagonal artefact and no vertex buffer. SV_VertexID builds it, same as the
// scene shader.
//
// WHY NOT A COPY: CmdCopyTexture would be shorter, but Vulkan only GUARANTEES
// COLOR_ATTACHMENT usage on swapchain images - TRANSFER_DST is optional per
// surface. A sampled draw needs only COLOR_ATTACHMENT, so it works everywhere,
// and it is the shape a post-processing pass already has.

struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

[[vk::binding(0, 0)]] SamplerState sceneSampler;
[[vk::binding(1, 0)]] Texture2D<float4> sceneColour;

[shader("vertex")]
VSOut vsMain(uint id : SV_VertexID) {
    // The overshoot triangle: (-1,-1), (3,-1), (-1,3) in clip space. It covers
    // the whole -1..1 viewport, and the parts outside are clipped for free.
    static const float2 corners[3] = {
        float2(-1.0, -1.0),
        float2( 3.0, -1.0),
        float2(-1.0,  3.0)
    };

    VSOut o;
    o.pos = float4(corners[id], 0.0, 1.0);
    // UV from clip position, y FLIPPED. The viewport is flipped
    // (originBottomLeft = false), so clip y = +1 is the TOP of the screen and
    // the scene texture's row 0 is also its top - so sampling at uv.y = 0 when
    // clip y = +1 gives a straight copy rather than an upside-down one.
    o.uv = float2(corners[id].x * 0.5 + 0.5, 1.0 - (corners[id].y * 0.5 + 0.5));
    return o;
}

[shader("fragment")]
float4 fsMain(VSOut i) : SV_Target {
    return sceneColour.Sample(sceneSampler, i.uv);
}
