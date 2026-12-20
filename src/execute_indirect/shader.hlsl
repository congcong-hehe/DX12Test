// ExecuteIndirect case shader:
// GPU-side depth culling with per-mesh indirect draw arguments.
// 10 meshes (triangles) at different depths (z). The vertex stream is
// static (CPU-uploaded, one slice per mesh); colors are vertex attributes,
// no color generation in shaders. The CS runs one thread per mesh, tests
// the [near, far] depth range (6 culled, 4 survive), and toggles
// InstanceCount in its own indirect command. Each command also carries a
// VERTEX_BUFFER_VIEW (this mesh's vertex slice) -- ExecuteIndirect binds
// it on the GPU right before issuing the DRAW.
//
// NOTE: fxc is not friendly to UTF-8 Chinese comments, keep comments in English.

struct VBView {          // matches D3D12_VERTEX_BUFFER_VIEW (16 bytes)
    uint AddressLow;     // GPU virtual address split into two uints
    uint AddressHigh;    // (fxc has no uint64_t; little-endian, low first)
    uint SizeInBytes;
    uint StrideInBytes;
};

struct DrawArgs {        // matches D3D12_DRAW_ARGUMENTS (16 bytes)
    uint VertexCountPerInstance;
    uint InstanceCount;
    uint StartVertexLocation;
    uint StartInstanceLocation;
};

struct IndirectCommand { // one command signature entry (32 bytes)
    VBView   vb;
    DrawArgs draw;
};

RWStructuredBuffer<IndirectCommand> gCmd : register(u0); // CS writes, ExecuteIndirect reads

#define kMeshes    10
#define kNearPlane 3.0   // depth culling range: keep meshes with z in [3, 6]
#define kFarPlane  6.0   // -> 4 survive, 6 culled

[numthreads(64, 1, 1)]
void CSMain(uint3 dtid : SV_DispatchThreadID) {
    if (dtid.x >= kMeshes) {
        return;
    }

    const float z = dtid.x + 1.0;               // mesh depth: 1.0 .. 10.0
    const bool visible = (z >= kNearPlane && z <= kFarPlane);

    IndirectCommand cmd = gCmd[dtid.x];         // read template (CPU filled the VBV)
    cmd.draw.InstanceCount = visible ? 1 : 0;   // culled -> draw nothing
    gCmd[dtid.x] = cmd;                         // write back, VBV untouched
}

// --- graphics side: vertices carry pos+color attributes, just forward ---

struct VSInput {
    float3 pos   : POSITION;
    float3 color : COLOR;
};

struct PSInput {
    float4 pos   : SV_POSITION;
    float3 color : COLOR;
};

PSInput VSMain(VSInput input) {
    PSInput output;
    output.pos   = float4(input.pos, 1.0f);
    output.color = input.color;
    return output;
}

float4 PSMain(PSInput input) : SV_TARGET {
    return float4(input.color, 1.0f);
}
