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
    float4 position : SV_Position;
};

// The camera matrix. Set by Mesh each frame via SDL_PushGPUVertexUniformData.
struct GlobalParams
{
    float4x4 mvp;
};

[[vk::binding(0, 1)]]                     // binding 0, descriptor set 1
ConstantBuffer<GlobalParams> globalParams;

// Vertex attribute 0: a 3D position. An attribute rather than SV_VertexID,
// because Slang emits gl_VertexIndex as Vulkan-flavoured GLSL.
[shader("vertex")]
VSOut vsMain(float3 position : POSITION)
{
    VSOut out;
    out.position = mul(globalParams.mvp, float4(position, 1.0));
    return out;
}

[shader("fragment")]
float4 fsMain(VSOut input) : SV_Target
{
    return float4(1.0, 1.0, 1.0, 1.0);
}
