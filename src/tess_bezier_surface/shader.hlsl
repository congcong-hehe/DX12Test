// Bicubic Bezier surface via hardware tessellation.
// One patch = 4x4 control points. The DS evaluates the surface at every
// domain point (u,v):
//   P(u,v) = sum_i sum_j B_i(u) * B_j(v) * P[i + 4*j]      (i,j = 0..3)
// where B_i are the cubic Bernstein polynomials. The fixed-function
// tessellator only provides the (u,v) grid topology; the surface itself is
// entirely defined by this DS evaluation, so the patch count is one and the
// factor only controls grid density, not the shape.
//
// The surface is shown as a checkerboard (from the (u,v) parametrization)
// under a perspective MVP with a slow Y rotation, so the curvature warps the
// checker pattern and the rotation shows the 3D shape.
//
// NOTE: keep comments in English (fxc is not UTF-8 friendly).

cbuffer CB : register(b0) {
    float4x4 g_mvp; // model (Y rotation) * view * projection, column-major
};

struct CtrlPoint {
    float3 pos : POSITION;
};

// ---- vertex / hull: pass-through, factor 16 ----

CtrlPoint VSMain(CtrlPoint input) {
    return input; // pass-through; DS does the Bezier math
}

struct HSConstOut {
    float edge[4]   : SV_TessFactor;       // 4 edges of the quad patch (must be an array)
    float inside[2] : SV_InsideTessFactor; // 2 interior directions
};

HSConstOut HSConst(InputPatch<CtrlPoint, 16> patch) {
    HSConstOut o;
    o.edge[0] = o.edge[1] = o.edge[2] = o.edge[3] = 16.0; // grid density only;
    o.inside[0] = o.inside[1] = 16.0;                     // surface shape does not change
    return o;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_ccw")] // domain CCW -> screen CW = default front (BACK culls)
[outputcontrolpoints(16)]
[patchconstantfunc("HSConst")]
CtrlPoint HSMain(InputPatch<CtrlPoint, 16> patch, uint id : SV_OutputControlPointID) {
    return patch[id];
}

// ---- domain: bicubic Bezier evaluation ----

struct PSIn {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0; // domain location, for the checkerboard
};

// Cubic Bernstein basis: B(t) = ((1-t)^3, 3t(1-t)^2, 3t^2(1-t), t^3)
float4 Bernstein(float t) {
    float s = 1.0 - t;
    return float4(s * s * s, 3.0 * t * s * s, 3.0 * t * t * s, t * t * t);
}

[domain("quad")]
PSIn DSMain(OutputPatch<CtrlPoint, 16> patch, float2 uv : SV_DomainLocation,
            float tess[4] : SV_TessFactor, float tessInside[2] : SV_InsideTessFactor) {
    float4 bu = Bernstein(uv.x);
    float4 bv = Bernstein(uv.y);

    // P(u,v) = sum_j B_j(v) * ( sum_i B_i(u) * P[i + 4*j] )
    float3 pos = 0.0;
    for (int j = 0; j < 4; ++j) {
        float3 row = 0.0;
        for (int i = 0; i < 4; ++i) {
            row += bu[i] * patch[i + 4 * j].pos;
        }
        pos += bv[j] * row;
    }

    PSIn o;
    o.pos = mul(float4(pos, 1.0), g_mvp);
    o.uv  = uv;
    return o;
}

// ---- pixel: checkerboard on the (u,v) parametrization ----

float4 PSMain(PSIn input) : SV_TARGET {
    float2 cell = floor(input.uv * 8.0);
    float on = frac((cell.x + cell.y) * 0.5) < 0.5 ? 1.0 : 0.0;
    return on ? float4(0.82, 0.82, 0.92, 1.0) : float4(0.16, 0.20, 0.34, 1.0);
}
