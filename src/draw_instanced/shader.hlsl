// DrawInstanced case shader:
// instance data lives in a StructuredBuffer, fetched by SV_InstanceID.
// NOTE: HLSL packs float3 as 16-byte aligned, so the CPU side uses float4+float4 (32 bytes).

struct InstanceData {
    float4 offset;
    float4 color;
};

StructuredBuffer<InstanceData> gInstances : register(t0);

struct VSInput {
    float3 pos : POSITION;
    uint   instanceId : SV_InstanceID;   // filled by hardware: 0..InstanceCount-1
};

struct PSInput {
    float4 pos   : SV_POSITION;
    float3 color : COLOR;
};

PSInput VSMain(VSInput input) {
    InstanceData inst = gInstances[input.instanceId];

    PSInput output;
    output.pos   = float4(input.pos + inst.offset.xyz, 1.0f);
    output.color = inst.color.rgb;
    return output;
}

float4 PSMain(PSInput input) : SV_TARGET {
    return float4(input.color, 1.0f);
}
