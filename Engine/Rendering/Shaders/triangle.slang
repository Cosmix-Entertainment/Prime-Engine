// Prime-Engine triangle shader, for the SDL3 GPU path.
//
// PBS compiles this with `slangc -target spirv`, and the SPIR-V blob is
// embedded as a byte array in Generated/Shaders/triangle.h.
//
// THE CRITICAL LINE IS THE BINDING
// --------------------------------
// SDL3 GPU requires uniform buffers at a FIXED descriptor set per stage:
//     vertex shaders   -> DescriptorSet 1
//     fragment shaders -> DescriptorSet 3
// Slang's plain `uniform float4x4 mvp` emits DescriptorSet 0. That compiles,
// creates a valid pipeline, and then SDL_PushGPUVertexUniformData silently
// does NOTHING - the matrix reads as zero, mul(mvp, pos) gives (0,0,0,0), the
// triangle collapses to a degenerate point, and nothing draws with no error
// reported anywhere. This cost hours in Tests/SDLProof/.
//
// So the uniform must be a ConstantBuffer with an explicit [[vk::binding]].
// Note that [[vk::binding]] on a plain `uniform` is IGNORED (only a warning);
// it has to be ConstantBuffer<T>.

struct VSOut
{
    float4 position    : SV_Position;   // clip space
    float3 worldNormal : NORMAL;        // for lighting
    float3 worldPos    : POSITION1;     // world-space position, for distance
};

// The camera matrix. Set by Mesh each frame via SDL_PushGPUVertexUniformData.
struct GlobalParams
{
    float4x4 mvp;      // projection * view * model
    float4x4 model;    // model only - for world-space position and normal
};

[[vk::binding(0, 1)]]                     // binding 0, descriptor set 1
ConstantBuffer<GlobalParams> globalParams;

// ===========================================================================
// THE LIGHT
// ===========================================================================
//
// ONE light, as a segment. Read on, because a single segment is not a
// limitation - it is the whole PolyLight3D design.
//
// WHY A SEGMENT AND NOT A POINT
// -----------------------------
// The lighting maths here is "irradiance from an emissive segment (a,b)".
// For each fragment it finds the NEAREST POINT ON THE SEGMENT, then applies
// inverse-square falloff and a cosine with the surface normal.
//
// That one formula covers every shape Prime wants:
//
//     point light    a == b          (a degenerate segment)
//     line / tube    a != b          (one segment)
//     bezier curve   N chained segments (the CPU tessellates, the shader sees segments)
//     area light     a grid of segments
//
// It was verified numerically BEFORE any of this was written: as a segment's
// endpoints converge, the result becomes EXACTLY the point-light formula.
// Measured half-lengths 0.5 / 0.1 / 0.01 / 0.001 all gave 2.500000 against a
// point light's 2.5000. So there is no `if (lightType == POINT)` anywhere -
// a point light is simply the case where the two endpoints are equal.
//
// WHY TWO POSITIONS AND NOT ONE
// -----------------------------
// Today Light3D only has `position`, so `lightEnd` is pushed equal to
// `lightStart` and the segment collapses to a point. When PolyLight3D lands it
// sets a real end position and the SAME shader code lights a line or a curve.
// Adding the second endpoint now costs 16 bytes and saves rewriting the shader.
//
// std140 ALIGNMENT (the silent trap)
// ----------------------------------
// A ConstantBuffer is laid out by std140 rules, where a float3 is padded to
// 16 bytes. So `float3 lightPos` followed by `float power` would NOT pack
// tightly: power lands at offset 16, not 12. Every member here is declared as
// float4 (or a struct of float4s) so the CPU struct and the shader layout agree
// byte for byte. Getting this wrong is invisible - the numbers arrive shifted
// and the light is simply in the wrong place.
struct LightParams
{
    float4 lightStart;    // xyz = position, w = power
    float4 lightEnd;      // xyz = end of segment, w = ambient floor
    float4 lightColour;   // rgb = colour, w = enabled (1.0 or 0.0)
};

// DescriptorSet 3 is where SDL3 GPU requires FRAGMENT uniform buffers. Getting
// this wrong is the trap that cost hours on the vertex side: the data is
// pushed, the pipeline builds, and NOTHING arrives - the value reads as zero
// with no error anywhere. Verified against the real driver before writing this:
// a distinctive colour pushed with SDL_PushGPUFragmentUniformData arrived
// exactly (B=0 G=64 R=255 for rgb 1.0,0.25,0.0).
[[vk::binding(0, 3)]]
ConstantBuffer<LightParams> lightParams;

// NOTE: a fragment-invocation counter was TRIED HERE AND REMOVED.
//
// The idea was to increment a storage buffer once per fragment, so the drop in
// shading work from a depth prepass could be measured directly. It does not work
// in SDL3 GPU: the API has NO graphics-stage storage WRITE usage flag - only
// COMPUTE_STORAGE_WRITE - so a fragment shader cannot write to a storage buffer.
// Verified: the draw produced 9600 pixels while the counter stayed 0.
//
// Measuring prepass benefit therefore needs a compute pass, or a GPU profiler.
// Until then the prepass is verified by CORRECTNESS (identical pixels with it on
// and off), not by an invocation count.

// THREE vertex attributes now, matching Prime::Vertex:
//     attribute 0  POSITION   float3   offset 0   (Vec3 position)
//     attribute 1  NORMAL     float3   offset 12  (Vec3 normal)
//     attribute 2  TEXCOORD0  float2   offset 24  (Vec2 uv)
//
// The offsets come from the C++ struct layout - Vec3 is 12 bytes, so normal
// starts at 12 and uv at 24, for a 32-byte stride. If Prime::Vertex changes,
// these numbers must change with it; that is the coupling the pipeline's
// attribute descriptions encode.
[shader("vertex")]
VSOut vsMain(float3 position : POSITION,
             float3 normal   : NORMAL,
             float2 uv       : TEXCOORD0)
{
    VSOut out;
    out.position = mul(globalParams.mvp, float4(position, 1.0));

    // THE WORLD-SPACE VALUES - and why mvp alone was not enough.
    //
    // mvp collapses model space straight into clip space, so a vertex's WORLD
    // position cannot be recovered from it. Lighting needs world space: the
    // distance from a fragment to a light is a world-space distance, and so is
    // the direction from a surface to a light.
    //
    // Using the raw model-space `position` here was a real bug, and the symptom
    // was unmistakable: the light appeared GLUED TO EACH MESH. Every mesh
    // measured distance as if it sat at the origin, so each mesh got its own
    // copy of the light's bright spot, and that spot span with the mesh. Two
    // cubes side by side looked like they each had their own private light.
    out.worldPos = mul(globalParams.model, float4(position, 1.0)).xyz;

    // The normal goes through the model matrix's upper-left 3x3. For rotation
    // and uniform scale that is correct; for NON-uniform scale the proper
    // transform is the inverse-transpose, which this does not do yet. That
    // matters only for a mesh with different x/y/z scale - worth fixing when
    // non-uniform scale is actually used, not before.
    out.worldNormal = mul((float3x3)globalParams.model, normal);
    return out;
}

[shader("fragment")]
float4 fsMain(VSOut input) : SV_Target
{
    float3 N = normalize(input.worldNormal);
    float3 P = input.worldPos;

    // ---- THE SEGMENT LIGHT ----
    //
    // Find the nearest point on the light segment to this fragment. For a point
    // light (a == b) this is just the light's position, which is why one code
    // path covers both.
    //
    // The clamp to 0..1 is what makes it a SEGMENT rather than an infinite
    // line: outside the segment's ends the nearest point is the endpoint
    // itself, so a tube light does not shine from beyond its own ends.
    float3 a = lightParams.lightStart.xyz;
    float3 b = lightParams.lightEnd.xyz;

    float3 ab = b - a;
    float  abLenSq = dot(ab, ab);

    // Guard against a zero-length segment (a point light) so the divide below
    // cannot be 0/0. When abLenSq is 0, t = 0 and the nearest point is `a`.
    float t = 0.0;
    if (abLenSq > 1e-8)
    {
        t = saturate(dot(P - a, ab) / abLenSq);
    }

    float3 nearest = a + ab * t;
    float3 toLight = nearest - P;

    float distSq = dot(toLight, toLight);
    // A tiny floor keeps a fragment sitting exactly on the light from producing
    // infinity, which would turn into NaN in the multiplication below and paint
    // the surface black.
    distSq = max(distSq, 1e-4);

    float3 L = toLight * rsqrt(distSq);      // unit vector toward the light

    // Lambert: how much the surface faces the light. Clamped to 0 so a surface
    // facing away contributes nothing rather than subtracting light.
    float cosTheta = saturate(dot(N, L));

    // INVERSE SQUARE. Physical falloff: twice as far is a quarter as bright.
    // This is what makes a light feel like it is in a room rather than a
    // flat-shading trick.
    float attenuation = 1.0 / distSq;

    float power   = lightParams.lightStart.w;
    float ambient = lightParams.lightEnd.w;
    float3 tint   = lightParams.lightColour.rgb;
    float enabled = lightParams.lightColour.w;

    // Multiply by `enabled` rather than branching, so a disabled light costs
    // the same as an enabled one and there is no divergence.
    float3 lit = tint * power * cosTheta * attenuation * enabled;

    // The base albedo of the surface. A real material system will replace this
    // with a per-vertex or per-texture colour; for now every mesh is the same
    // slightly-blue grey.
    float3 albedo = float3(0.85, 0.85, 0.90);

    // AMBIENT FLOOR. Without it, every face pointing away from the light is pure
    // black - which is indistinguishable from a broken pipeline, and also just
    // looks wrong. Real engines use an ambient term or an environment probe.
    float3 colour = albedo * (ambient + lit);

    // Reinhard-ish tonemap, so a very close bright light saturates to white
    // instead of wrapping around or clipping to a flat patch. x / (1 + x)
    // approaches 1.0 as x grows, which is exactly what a display wants.
    colour = colour / (1.0 + colour);

    return float4(colour, 1.0);
}
