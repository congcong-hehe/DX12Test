// Multiple viewports: one draw call, each primitive picks its own screen region.
//
// The CPU binds 4 viewports (2x2 panes) + 4 scissor rects and issues ONE draw.
// Every vertex carries the index of the pane it belongs to; the VS writes that
// index to SV_ViewportArrayIndex, so the rasterizer maps each triangle through
// its own pane's transform instead of a single global one. All 4 panes get
// their content from a single draw call -- no per-pane draw, no render target
// switch, no clear in between.
//
// The primitive, not the draw call, chooses where it lands: that is the whole
// point of multiple viewports (vs. View Instancing, where the hardware
// replicates one draw into every view).
//
// NOTE: keep comments in English (fxc is not UTF-8 friendly).

cbuffer CB : register(b0) {
    float4x4 g_mvp[4]; // one view-projection per pane (column-major)
};

// per-pane tint: makes the primitive -> pane mapping obvious on screen
static const float3 kTint[4] = {
    float3(0.95, 0.32, 0.28), // pane 0: top-left
    float3(0.35, 0.85, 0.42), // pane 1: top-right
    float3(0.32, 0.58, 0.95), // pane 2: bottom-left
    float3(0.95, 0.74, 0.28), // pane 3: bottom-right
};

struct VSInput {
    float3 pos  : POSITION;
    float3 nrm  : NORMAL;
    uint   pane : PANE_INDEX; // which pane this primitive belongs to
};

struct VSOutput {
    float4 pos   : SV_POSITION;
    float3 color : COLOR;
    uint   pane  : SV_ViewportArrayIndex; // -> rasterize into this pane
};

struct PSInput {
    float4 pos   : SV_POSITION;
    float3 color : COLOR;
};

VSOutput VSMain(VSInput input) {
    VSOutput o;
    o.pos  = mul(float4(input.pos, 1.0), g_mvp[input.pane]); // this pane's camera
    o.pane = input.pane;
    const float3 L = normalize(float3(0.7, 1.0, 0.25));
    // Remap N·L from [-1,1] to [0,1]: avoids two visible faces landing on the
    // same (clamped) shade, which would hide their shared edge.
    const float shade = 0.55 + 0.45 * (dot(input.nrm, L) * 0.5 + 0.5); // top face is brightest
    o.color = kTint[input.pane] * shade;
    return o;
}

float4 PSMain(PSInput input) : SV_TARGET {
    return float4(input.color, 1.0);
}
