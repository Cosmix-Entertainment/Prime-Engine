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
    float4 position   : SV_Position;   // clip space
    float3 worldNormal : NORMAL;       // for lighting
};

// The camera matrix. Set by Mesh each frame via SDL_PushGPUVertexUniformData.
struct GlobalParams
{
    float4x4 mvp;
};

[[vk::binding(0, 1)]]                     // binding 0, descriptor set 1
ConstantBuffer<GlobalParams> globalParams;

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
    // The normal is not transformed here - there is no model matrix yet beyond
    // mvp. Passing it straight through is correct for an unrotated mesh and
    // gives flat-ish shading as the mesh spins, which is enough to SEE that
    // normals exist and are being used.
    out.worldNormal = normal;
    return out;
}

[shader("fragment")]
float4 fsMain(VSOut input) : SV_Target
{
    // Simple Lambert against a fixed light direction. Why a hardcoded light
    // rather than a real one: the point here is to prove the NORMAL attribute
    // arrives and affects the pixel. If normals were missing or zero, every
    // fragment would be black - which is exactly the failure this exposes.
    float3 lightDir = normalize(float3(0.4, 0.8, 0.5));
    float  diffuse  = saturate(dot(normalize(input.worldNormal), lightDir));

    // A small ambient floor so faces pointing away are dark grey, not pure
    // black - otherwise an unlit face looks identical to a broken pipeline.
    float3 colour = float3(0.85, 0.85, 0.90) * (0.15 + 0.85 * diffuse);
    return float4(colour, 1.0);
}
