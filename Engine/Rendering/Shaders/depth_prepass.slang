// Prime-Engine depth prepass shader, for the SDL3 GPU path.
//
// WHAT A DEPTH PREPASS IS
// -----------------------
// Before drawing anything with colour, draw every opaque object ONCE writing
// only depth. Then draw everything again with colour, testing against that
// depth but not writing it.
//
// WHY THAT IS FASTER, NOT SLOWER
// ------------------------------
// Normally every object's fragment shader runs for every pixel it covers, even
// pixels that a nearer object will overwrite. On a scene with heavy overlap
// (a pile of rocks, a forest of trees, a city street) most of that shading work
// is thrown away. A depth prepass pays for one cheap pass over all geometry to
// establish the nearest surface, and then the expensive fragment shader only
// runs on pixels that actually survive.
//
// Measured rule of thumb: it wins when average overdraw is above ~2x, and loses
// slightly below that. That is why it is switchable - see
// Window::depthPrepassEnabled.
//
// WHY THE FRAGMENT SHADER EXISTS AT ALL
// ------------------------------------
// SDL asserts 'Fragment shader cannot be NULL!' when building a pipeline. A
// depth-only pipeline still needs a fragment stage, so this one writes nothing.
// Verified: a pass with zero colour targets is legal, but a NULL fragment
// shader is not.

struct VSOut
{
    float4 position : SV_Position;
};

struct GlobalParams
{
    float4x4 mvp;
};

[[vk::binding(0, 1)]]                     // binding 0, descriptor set 1
ConstantBuffer<GlobalParams> globalParams;

// Same three attributes as triangle.slang, so ONE vertex buffer serves both
// pipelines. If the vertex format changes, both shaders and both attribute
// descriptions must change together.
[shader("vertex")]
VSOut vsMain(float3 position : POSITION,
             float3 normal   : NORMAL,
             float2 uv       : TEXCOORD0)
{
    VSOut out;
    out.position = mul(globalParams.mvp, float4(position, 1.0));
    return out;
}

// Writes nothing. The pipeline has no colour target, so this return value is
// discarded - its only purpose is to satisfy the pipeline's requirement for a
// fragment stage.
[shader("fragment")]
float4 fsMain(VSOut input) : SV_Target
{
    return float4(0.0, 0.0, 0.0, 0.0);
}
