// ConstantBuffer is the recommended form and takes an explicit binding.
// SDL3 GPU wants uniform buffers in DescriptorSet 1 for vertex shaders.
struct VSOut { float4 position : SV_Position; };

struct GlobalParams { float4x4 mvp; };

[[vk::binding(0, 1)]]
ConstantBuffer<GlobalParams> globalParams;

[shader("vertex")]
VSOut vsMain(float3 position : POSITION) {
    VSOut o;
    o.position = mul(globalParams.mvp, float4(position, 1.0));
    return o;
}
[shader("fragment")]
float4 fsMain(VSOut input) : SV_Target { return float4(1.0, 1.0, 1.0, 1.0); }
