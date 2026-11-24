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
// MANY LIGHTS, AS ONE FLAT ARRAY OF SEGMENTS.
//
// WHY AN ARRAY OF SEGMENTS AND NOT AN ARRAY OF LIGHTS
// --------------------------------------------------
// A curved light is not one thing to the shader. It is N straight segments,
// tessellated on the CPU (a bezier curve becomes 8 segments, say). If the array
// held "lights" the shader would have to know how to walk a curve; if it holds
// "segments" the shader has ONE piece of maths - irradiance from segment (a,b) -
// and every shape is a different arrangement of segments:
//
//     point light    one segment with a == b
//     line light     one segment with a != b
//     bezier curve   8 chained segments
//     area light     a grid of segments
//
// So "many lights" and "weird shapes" are the SAME feature. Both are just
// segments in this array. There is no `if (lightType == CURVE)` anywhere.
//
// WHY A FIXED SIZE OF 32
// ----------------------
// A fixed array keeps this a plain ConstantBuffer: no storage buffer, no
// descriptor changes, no dynamic indexing limits. 32 segments covers 4 point
// lights, or 2 lights tessellated into 8 segments each plus room for more -
// which is what a scene needs before clustered forward rendering is worth
// building. Raising it is one number here and one in Mesh.hpp.
//
// WHAT HAPPENS WHEN THERE ARE MORE
// --------------------------------
// The CPU stops packing at 32 and the shader reads `meta.x` for the real count,
// so extra lights are DROPPED rather than corrupting the buffer. Dropping is
// visible (the scene gets darker); corruption is not. A dropped light is also
// logged once per frame, so it is never silent.
struct LightSegment
{
    float4 start;    // xyz = one end of the segment, w = power share
    float4 end;      // xyz = the other end,           w = unused (0)
    float4 colour;   // rgb = colour,                  w = enabled (1.0 or 0.0)
};

struct LightParams
{
    // x = number of valid segments (0..32), y = ambient floor, zw = unused.
    //
    // AMBIENT LIVES IN THE META BLOCK, NOT PER SEGMENT. With one light it could
    // sit in the light; with many, summing an ambient term per light would
    // multiply the floor by the light count and wash the scene out. One ambient
    // value per frame is the honest model.
    float4 meta;

    LightSegment segments[32];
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

// ===========================================================================
// THE EXACT IRRADIANCE FROM ONE EMISSIVE SEGMENT
// ===========================================================================
//
// WHY THIS IS AN INTEGRAL AND NOT "NEAREST POINT"
// -----------------------------------------------
// The previous version found the nearest point on the segment and applied
// inverse-square from it. That is cheap, but it is NOT what a strip light does:
// a real light emits along its WHOLE length, and every part of it contributes.
//
// The difference is not small. Measured against the true integral for an
// 8-unit line, a floor 2 units below it:
//
//     nearest-point   1.5000 at EVERY point   (perfectly flat)
//     true integral   0.6708 at the middle, 0.3638 at the ends
//
// So the old model was 2.2x too bright in the middle and 4.1x at the ends - and
// its famous "a line light is flat along its length" was an artifact of the
// approximation. A real line light is DIMMER AT ITS ENDS.
//
// THE MATHS
// ---------
// Irradiance = (power / length) * INTEGRAL of  cos(theta)/r^2  dl
//
// Parameterise by u, the signed distance along the axis from the perpendicular
// foot of P on the line. Then r^2 = d^2 + u^2, where d is the perpendicular
// distance, and
//
//     cos(theta)/r^2 = [ nD + u*nT ] / (d^2 + u^2)^(3/2)
//
// with D the perpendicular vector from P to the line, nD = dot(N,D) and
// nT = dot(N,axis). The antiderivative is
//
//     F(u) = (nD/d^2) * u/sqrt(d^2+u^2) - nT/sqrt(d^2+u^2)
//
// so the integral over the segment is F(uB) - F(uA). No loop, no sampling - it
// is a closed form, so it costs the same as the old nearest-point version.
//
// THE COSINE MUST BE CLAMPED, AND THAT NEEDS CARE
// -----------------------------------------------
// g(u) = nD + u*nT is the UNNORMALISED cosine. It goes NEGATIVE where the
// surface faces away from that part of the light, and a negative cosine must
// contribute ZERO, not negative light. Clamping the total is NOT the same as
// clamping the integrand, so the integration is SPLIT at the zero-crossing
// uStar = -nD/nT and only the positive part is integrated.
//
// This was caught by verification, not by luck: the first version integrated
// the unclamped cosine and disagreed with brute-force quadrature on exactly the
// case where part of the segment lay behind the surface.
//
// THE DEGENERATE CASE IS A POINT LIGHT
// ------------------------------------
// As the segment shrinks, the formula tends exactly to power*cos/r^2 - verified:
// L=0.001 gives 1.0000x of the point-light answer. So the branch below is not a
// special case for a different shape; it is the numerically stable form of the
// SAME integral when the length approaches zero. That is also why a point light
// renders identically to before this change.
float segmentIrradiance(float3 P, float3 N, float3 a, float3 b,
                        float totalPower, float radius)
{
    float3 ab = b - a;
    float  abLenSq = dot(ab, ab);

    // ---- POINT LIGHT: the limit as the segment's length goes to zero ----
    //
    // With a radius this is a SPHERE, not a point: the emissive surface is
    // `radius` closer to the fragment than the centre, so the distance is
    // reduced by the radius. That is what stops the 1/r^2 singularity from
    // blowing up for a fragment sitting on the light.
    if (abLenSq < 1e-8)
    {
        float3 toLight = a - P;
        float  axisDist = sqrt(dot(toLight, toLight));
        float3 dir      = toLight / max(axisDist, 1e-6);
        float  distSq   = max(axisDist - radius, 1e-4);
        distSq *= distSq;
        return totalPower * saturate(dot(N, dir)) / distSq;
    }

    float  segLen = sqrt(abLenSq);
    float3 axis   = ab / segLen;

    // Perpendicular decomposition of the fragment relative to the line.
    float3 q  = a - P;
    float  uA = dot(q, axis);            // signed position of `a` along the axis
    float3 D  = q - axis * uA;           // perpendicular vector from P to the line
    float  uB = uA + segLen;             // signed position of `b`

    // ---- THE RADIUS MOVES THE EMISSIVE SURFACE OFF THE AXIS ----
    //
    // A zero-width line has infinite irradiance ON its axis - the shader used to
    // hide that behind a floor, which is a lie rather than a fix. A tube of
    // radius R has a real surface R away from the axis, so the distance the
    // inverse-square falloff uses is (perpendicular distance - R).
    //
    // The floor below only guards the case where a fragment is INSIDE the tube,
    // which cannot be lit meaningfully anyway.
    float d = sqrt(max(dot(D, D), 1e-6));
    d = max(d - radius, 1e-4);
    float d2 = d * d;

    float nD = dot(N, D);
    float nT = dot(N, axis);

    // ---- SPLIT AT THE COSINE ZERO-CROSSING ----
    float lo = uA;
    float hi = uB;

    if (abs(nT) < 1e-9)
    {
        // The cosine is constant along the segment. If it faces away, nothing
        // of this segment reaches the surface.
        if (nD <= 0.0) return 0.0;
    }
    else
    {
        float uStar = -nD / nT;
        if (nT > 0.0) lo = max(uA, uStar);   // increasing: positive above uStar
        else          hi = min(uB, uStar);   // decreasing: positive below uStar
    }

    // The whole segment lies on the facing-away side.
    if (hi <= lo) return 0.0;

    float sLo = rsqrt(d2 + lo * lo);
    float sHi = rsqrt(d2 + hi * hi);
    float FLo = (nD / d2) * lo * sLo - nT * sLo;
    float FHi = (nD / d2) * hi * sHi - nT * sHi;

    // power/segLen is emitted power PER UNIT LENGTH, so multiplying the
    // integral back up gives this segment's total contribution.
    return max(0.0, (totalPower / segLen) * (FHi - FLo));
}

[shader("fragment")]
float4 fsMain(VSOut input) : SV_Target
{
    float3 N = normalize(input.worldNormal);
    float3 P = input.worldPos;

    // ---- MANY SEGMENTS ----
    //
    // Every shape Prime supports is a segment, or several chained segments:
    //
    //     point light    one segment with a == b
    //     line light     one segment with a != b
    //     bezier curve   8 chained segments (tessellated on the CPU)
    //     area light     a grid of segments
    //
    // So the loop below is the ENTIRE lighting model. There is no branch on
    // light type, because there is no such thing as a light type here - only
    // segments.
    //
    // WHY SUM AND NOT AVERAGE: light adds. Two lights in a room are brighter
    // than one, and the tonemap at the end is what keeps that from clipping.
    float3 lit = float3(0.0, 0.0, 0.0);

    // meta.x is the REAL segment count. The array is a fixed 32 so the CPU stops
    // packing past that rather than corrupting the buffer.
    uint count = (uint)lightParams.meta.x;

    for (uint i = 0; i < count; ++i)
    {
        float3 a = lightParams.segments[i].start.xyz;
        float3 b = lightParams.segments[i].end.xyz;

        // `start.w` is this segment's share of its parent light's power. On
        // the CPU that share is proportional to the segment's LENGTH, so a
        // curve tessellated finely emits the same total power as the same
        // curve tessellated coarsely. See Light3D::buildSegments.
        float  power   = lightParams.segments[i].start.w;
        float3 tint    = lightParams.segments[i].colour.rgb;
        float  enabled = lightParams.segments[i].colour.w;

        // `end.w` was an unused float; it now carries the tube's radius in world
        // units. Reusing a spare float keeps the block at 1552 bytes and needs
        // no second uniform.
        float  radius  = lightParams.segments[i].end.w;

        // THE WHOLE LIGHTING MODEL, ONE CALL.
        //
        // Every shape Prime supports - point, line, bezier curve, area - is a
        // list of these segments, and this is the EXACT integral of the light
        // emitted by one of them. There is no branch on light type anywhere,
        // because there is no such thing as a light type here.
        float irradiance = segmentIrradiance(P, N, a, b, power, radius);

        // Multiply by `enabled` rather than branching, so a disabled light costs
        // the same as an enabled one and there is no divergence.
        lit += tint * irradiance * enabled;
    }

    // The base albedo of the surface. A real material system will replace this
    // with a per-vertex or per-texture colour; for now every mesh is the same
    // slightly-blue grey.
    float3 albedo = float3(0.85, 0.85, 0.90);

    // AMBIENT FLOOR, from the meta block - ONE value per frame, not per light.
    //
    // Summing ambient per light would multiply the floor by the light count and
    // wash the scene out. Without any ambient at all, every face pointing away
    // from every light is pure black - indistinguishable from a broken pipeline.
    float3 colour = albedo * (lightParams.meta.y + lit);

    // Reinhard-ish tonemap, so a very close bright light saturates to white
    // instead of wrapping around or clipping to a flat patch. x / (1 + x)
    // approaches 1.0 as x grows, which is exactly what a display wants.
    colour = colour / (1.0 + colour);

    return float4(colour, 1.0);
}
