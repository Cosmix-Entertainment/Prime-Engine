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

// NO SHARED LightParams STRUCT HERE ANY MORE.
//
// There used to be one, with a comment saying its layout "MUST match
// LightParams in triangle.slang". That stopped being true when the shading
// pass moved to a meta block plus a segments[32] array. A comment claiming a
// match that no longer exists is worse than no comment - so the struct is gone
// and the gizmo carries its own parameters below.
//
// The two do not need to agree byte for byte any more: the gizmo receives the
// light's POLYLINE, the shader receives SEGMENTS. Both come from the same
// builder on the CPU (Light3D::buildWorldPolyline and buildSegments), which is
// where agreement actually matters.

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
// Rather than fight that, the gizmo combines everything into ONE struct.
//
// WHY IT NOW CARRIES A POINT ARRAY: a light can be a bent path or a curve, and
// drawing a straight line from start to end would show a CHORD - a diagonal
// across the corner - while the light actually follows the arc. A marker that
// lies about where the light is, is worse than no marker: you would aim the
// light at what you see and light something else.
//
// So the CPU hands over the real polyline and the shader joins the dots.
static const int kMaxGizmoPoints = 33;   // MUST MATCH kMaxGizmoPoints on the CPU

struct GizmoParams
{
    float4x4 mvp;                     // projection * view
    float4   lightColour;             // rgb = colour, w = enabled
    float4   meta;                    // x = point count, y = 1 when this is a POINT light
    float4   points[kMaxGizmoPoints]; // xyz = one point along the light's axis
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
    int  count   = (int)gizmoParams.meta.x;
    bool isPoint = gizmoParams.meta.y > 0.5;

    float3 worldPos;

    if (isPoint)
    {
        // Six vertices: three axis-aligned bars through the point, as a cross.
        //   0,1 -> X   -size .. +size
        //   2,3 -> Y
        //   4,5 -> Z
        float3 c = gizmoParams.points[0].xyz;

        float3 axis;
        if (vertexID < 2u)      { axis = float3(1.0, 0.0, 0.0); }
        else if (vertexID < 4u) { axis = float3(0.0, 1.0, 0.0); }
        else                    { axis = float3(0.0, 0.0, 1.0); }

        // Even indices go to -size, odd to +size, so the pairs (0,1), (2,3),
        // (4,5) are the three separate segments a LINE LIST expects.
        float sign = ((vertexID & 1u) == 0u) ? -1.0 : 1.0;

        worldPos = c + axis * (kGizmoSize * sign);
    }
    else
    {
        // A LINE LIST over CONSECUTIVE POINTS. Each pair of vertices is one
        // piece of the path:
        //
        //     vertices 0,1 -> points[0], points[1]
        //     vertices 2,3 -> points[1], points[2]
        //     vertices 4,5 -> points[2], points[3]
        //
        // So the segment index is vertexID/2 and the end within it is vertexID&1.
        // That makes the marker follow a bent path or a curve exactly, with no
        // chord across the corner.
        uint seg = vertexID / 2u;
        uint idx = seg + (vertexID & 1u);
        // Clamp rather than read past the array: a stray extra vertex must not
        // sample garbage, it should just repeat the last point.
        if (idx >= (uint)count) idx = (uint)count - 1u;
        worldPos = gizmoParams.points[idx].xyz;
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
