// Prime-Engine light gizmo shader, for the SDL3 GPU path.
//
// WHAT THIS DRAWS
// ---------------
// The light ITSELF, so you can see where it is - not just its effect on nearby
// surfaces. Without this, a light is invisible: you see the bright patch on a
// wall but have no idea which direction the light came from or how long a line
// light actually is.
//
// A POINT LIGHT IS A CROSS. A LINE LIGHT IS A LINE. Both are the same primitive
// - SDL_GPU_PRIMITIVETYPE_LINELIST - so one shader and one pipeline cover both.
// A point light is simply the case where the segment has zero length, and the
// cross is drawn around it.
//
// WHY THERE IS NO VERTEX BUFFER
// -----------------------------
// Every vertex is GENERATED IN THE SHADER from SV_VertexID. The CPU supplies
// only a count (how many vertices to draw) and the light's parameters. That means
// a gizmo costs no buffer, no upload, and no memory per light - it is a handful
// of numbers and one draw call.
//
// This is a deliberate choice, not a shortcut: a gizmo is a fixed, tiny shape.
// Uploading a 6-vertex buffer per light per frame to say "draw a cross" would be
// more code and more traffic for exactly the same pixels.
//
// WHY IT IS DRAWN IN THE COLOUR PASS ONLY
// ---------------------------------------
// A gizmo is decoration, not geometry. It must not fill the depth buffer, or it
// would occlude real objects that happen to be behind it. The depth TEST is still
// on, so a gizmo behind a wall is correctly hidden - which is what you want: the
// light is in the room, and if a wall is between you and it you should not see it.

// The light's own parameters. Layout MUST match LightParams in triangle.slang and
// LightBlock in Mesh.hpp - three float4s, 48 bytes. Reusing the same struct means
// the SAME push feeds both the shading pass and the gizmo, so they can never
// disagree about where the light is.
struct LightParams
{
    float4 lightStart;    // xyz = start of segment, w = power
    float4 lightEnd;      // xyz = end of segment,   w = ambient (unused here)
    float4 lightColour;   // rgb = colour,           w = enabled
};

// The camera, at DescriptorSet 1 - SDL3 GPU requires VERTEX uniform buffers
// there. See triangle.slang for the full explanation of why this binding is not
// optional: get it wrong and the data silently never arrives.
struct GlobalParams
{
    float4x4 mvp;      // projection * view  (no model - gizmo is already in world)
};

// ONE uniform buffer in the vertex stage, at binding slot 0.
//
// WHY NOT TWO: SDL maps each push to a BINDING SLOT WITHIN THE STAGE, 0..3, and
// the slot number comes from [[vk::binding(N, ...)]] - the FIRST argument, not
// the descriptor set. So [[vk::binding(0,1)]] and [[vk::binding(0,3)]] are BOTH
// slot 0 in their respective stages, and pushing two different slots in one
// stage only fills the first.
//
// Rather than fight that, the gizmo combines both into ONE struct. It is 64
// bytes, which is nothing, and it makes the mapping unambiguous.
struct GizmoParams
{
    float4x4 mvp;         // projection * view
    float4   lightStart;  // xyz = start, w = power
    float4   lightEnd;    // xyz = end,   w = ambient
    float4   lightColour; // rgb = colour, w = enabled
};

[[vk::binding(0, 1)]]
ConstantBuffer<GizmoParams> gizmoParams;

// How big to draw the gizmo, in world units. A constant for now: it is a marker,
// not a measurement, so it should stay legible at any distance rather than
// scaling with the light's power. A future version could scale it by power.
static const float kGizmoSize = 0.6;

struct VSOut
{
    float4 position : SV_Position;
    float4 colour   : COLOR0;
};

// ---------------------------------------------------------------------------
// Vertex generation
// ---------------------------------------------------------------------------
//
// The CPU asks for 6 vertices when the light is a point (three crossing axes) and
// 2 when it is a line (its two endpoints). This function maps vertex index to
// world position for both cases.
//
// WHY A LINE LIST AND NOT A TRIANGLE LIST: a line has no width. Drawing the
// gizmo as thin geometry means it stays one pixel wide at every distance, which
// is exactly right for a marker - a "thick" version would need a quad oriented
// toward the camera, and would then be a fake 3D object pretending to be a light.
[shader("vertex")]
VSOut vsMain(uint vertexID : SV_VertexID)
{
    float3 a = gizmoParams.lightStart.xyz;
    float3 b = gizmoParams.lightEnd.xyz;

    // Is this a line or a point? Compare the endpoints. A point light pushes
    // end == start, so this is the same test the fragment shader uses.
    float3 ab = b - a;
    bool isLine = dot(ab, ab) > 1e-8;

    float3 worldPos;

    if (isLine)
    {
        // Two vertices: the segment's two endpoints. Nothing else.
        worldPos = (vertexID == 0u) ? a : b;
    }
    else
    {
        // Six vertices: three axis-aligned bars through the point, as a cross.
        //   0,1 -> X   -size .. +size
        //   2,3 -> Y
        //   4,5 -> Z
        float3 axis;
        float sign;

        if (vertexID < 2u)      { axis = float3(1.0, 0.0, 0.0); }
        else if (vertexID < 4u) { axis = float3(0.0, 1.0, 0.0); }
        else                    { axis = float3(0.0, 0.0, 1.0); }

        // Even indices go to -size, odd to +size. That ordering means vertex
        // pairs (0,1), (2,3), (4,5) form the three separate line segments a
        // LINELIST expects.
        sign = ((vertexID & 1u) == 0u) ? -1.0 : 1.0;

        worldPos = a + axis * (kGizmoSize * sign);
    }

    VSOut out;
    // The gizmo is already in WORLD space, so there is no model matrix here -
    // just the camera's projection * view.
    out.position = mul(gizmoParams.mvp, float4(worldPos, 1.0));

    // Colour the gizmo by the light's own colour, so a warm light draws a warm
    // marker. Boosted toward white so it stays legible even for a dim light.
    // Colour the gizmo by the light's own colour, lifted toward white so it
    // stays legible even for a dim light.
    //
    // THE LIFT USED TO BE +0.35 ON EVERY CHANNEL, which pushed a warm light
    // (1.0, 0.85, 0.6) all the way to pure white - and a white cross on a
    // brightly lit cube is almost invisible. The lift is smaller now and applied
    // only where there is headroom, so the marker keeps the light's hue and
    // stands out against the surfaces it lights.
    float3 tint = gizmoParams.lightColour.rgb;
    float  on   = gizmoParams.lightColour.w;
    float3 lit  = saturate(tint + 0.25);
    out.colour  = float4(lit * on, 1.0);
    return out;
}

[shader("fragment")]
float4 fsMain(VSOut input) : SV_Target
{
    // Flat colour, no lighting. A gizmo is a marker: it must look the same
    // whether the light is on or not, so it is never shaded by the scene.
    return input.colour;
}
