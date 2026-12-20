#include "dx12_base.h"
#include <DirectXMath.h>

#include <cstring>
#include <vector>

using namespace DirectX;

// ---------------------------------------------------------------------------
// Viewports case：Multiple Viewports（多视口）——一次 draw call 画进多个屏幕区域。
//
// 屏幕分成 2x2 四个 pane，每个 pane 绑一个视口 + 一个剪刀矩形，四条边各有一个
// 相机（同一立方体绕 Y 四个方位）。四个 pane 的内容**只用一个 DrawInstanced
// 画完**：每个顶点带自己所属的 pane 下标，VS 把它写进 SV_ViewportArrayIndex，
// 光栅化阶段该三角形就按那个视口的映射（NDC → 屏幕矩形）落到自己的 pane 里。
//
// 关键点：选择权在图元自己手里（顶点带标签），而不是在 draw call 手里——这正是
// 多视口唯一能做、View Instancing 做不到的事（后者是「一份 draw 复制到所有视」）。
//
// 两次概念区分：
//   viewport = NDC → 屏幕矩形的映射（每个视口可以不同，图元自己选）
//   scissor  = 裁剪矩形（独立于视口；本 case 让剪刀比视口内缩几像素，
//              于是四个 pane 之间留出背景色缝隙，直接看出两者不是一回事）
//
// 引脚：VS 直接写 SV_ViewportArrayIndex 需要硬件原生支持（不经 GS 模拟），
//       创建时用 D3D12_FEATURE_D3D12_OPTIONS 查询。
// ---------------------------------------------------------------------------

// 顶点：位置 + 法线 + 所属 pane 下标（PANE_INDEX 是自定义输入语义，
// VS 里再写进 SV_ViewportArrayIndex）
struct Vertex {
    float pos[3];
    float nrm[3];
    UINT  pane;
};

struct FrameCB { float mvp[4][16]; }; // 每个 pane 一个 MVP（列主序）

class ViewportsApp : public D3D12Base {
public:
    static constexpr int kPanes = 4;

    bool CreateContent() override {
        // 多视口的图元选择需要硬件支持：VS 能否直接写 SV_ViewportArrayIndex
        D3D12_FEATURE_DATA_D3D12_OPTIONS opt = {};
        if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &opt, sizeof(opt)))) {
            m_nativePaneIndex =
                opt.VPAndRTArrayIndexFromAnyShaderFeedingRasterizerSupportedWithoutGSEmulation != FALSE;
        }
        if (!m_nativePaneIndex) {
            LogError("device cannot write SV_ViewportArrayIndex from VS without GS emulation");
            return false;
        }

        if (!CreateRootSignature()) return false;
        if (!CreateGraphicsPso())   return false;
        return CreateGpuBuffers();
    }

    void RecordContent(ID3D12GraphicsCommandList* cmdList) override {
        UpdatePanes();    // 视口/剪刀矩形（窗口可缩放）
        UpdateCameras();  // 4 个 pane 的 MVP

        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetGraphicsRootConstantBufferView(0, m_cb->GetGPUVirtualAddress());
        cmdList->SetPipelineState(m_pso.Get());

        cmdList->RSSetViewports(kPanes, m_viewports);
        cmdList->RSSetScissorRects(kPanes, m_scissors);

        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 1, &m_vbView);
        cmdList->DrawInstanced(kVertexCount, 1, 0, 0); // 一次 draw，四个 pane 全出
    }

private:
    // ---- 2x2 pane：视口是完整象限，剪刀内缩几像素（露出背景色缝隙，顺便演示
    //      视口与剪刀是两个独立概念）----
    void UpdatePanes() {
        const float w = (float)m_width  * 0.5f;
        const float h = (float)m_height * 0.5f;
        const LONG inset = 3;

        for (int v = 0; v < kPanes; ++v) {
            const float x = (v & 1) ? w : 0.0f;
            const float y = (v & 2) ? h : 0.0f;
            m_viewports[v] = { x, y, w, h, 0.0f, 1.0f };
            m_scissors[v]  = { (LONG)x + inset, (LONG)y + inset,
                               (LONG)(x + w) - inset, (LONG)(y + h) - inset };
        }
    }

    // ---- 4 个相机：绕 Y 轴四个方位看同一个立方体 ----
    void UpdateCameras() {
        const float aspect = (float)m_width / (float)m_height; // pane 宽高比 = 窗口比例
        const float dist = 2.6f, height = 1.3f;

        FrameCB cb = {};
        for (int v = 0; v < kPanes; ++v) {
            const float az = XMConvertToRadians(-45.0f + 90.0f * v);
            const auto eye  = XMVectorSet(sinf(az) * dist, height, cosf(az) * dist, 1.0f);
            const auto view = XMMatrixLookAtLH(eye, XMVectorSet(0, 0, 0, 1), XMVectorSet(0, 1, 0, 0));
            const auto proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f), aspect, 0.1f, 100.0f);
            const auto mvp  = XMMatrixTranspose(view * proj); // 行向量约定，上传前转置
            std::memcpy(cb.mvp[v], &mvp, sizeof(cb.mvp[v]));
        }

        void* mapped = nullptr;
        m_cb->Map(0, nullptr, &mapped);
        std::memcpy(mapped, &cb, sizeof(cb));
        m_cb->Unmap(0, nullptr);
    }

    bool CreateRootSignature() {
        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
        param.Descriptor.ShaderRegister = 0;
        param.Descriptor.RegisterSpace  = 0;
        param.ShaderVisibility          = D3D12_SHADER_VISIBILITY_VERTEX;

        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters     = 1;
        rsd.pParameters       = &param;
        rsd.NumStaticSamplers = 0;
        rsd.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> signature, error;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1_0, &signature, &error))) {
            LogError("D3D12SerializeRootSignature failed");
            return false;
        }
        if (FAILED(m_device->CreateRootSignature(0,
                signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&m_rootSig)))) {
            LogError("CreateRootSignature failed");
            return false;
        }
        return true;
    }

    bool CreateGraphicsPso() {
        ComPtr<ID3DBlob> vs = CompileShaderFile(L"MultiViewports.hlsl", "VSMain", "vs_5_0");
        ComPtr<ID3DBlob> ps = CompileShaderFile(L"MultiViewports.hlsl", "PSMain", "ps_5_0");
        if (!vs || !ps) {
            return false;
        }

        D3D12_INPUT_ELEMENT_DESC layout[] = {
            { "POSITION",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "NORMAL",     0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "PANE_INDEX", 0, DXGI_FORMAT_R32_UINT,        0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        D3D12_GRAPHICS_PIPELINE_STATE_DESC psod = {};
        psod.pRootSignature = m_rootSig.Get();
        psod.VS = CD3DX12_SHADER_BYTECODE(vs.Get());
        psod.PS = CD3DX12_SHADER_BYTECODE(ps.Get());
        psod.BlendState      = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        psod.SampleMask      = UINT_MAX;
        psod.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT); // 默认 BACK 剔除
        psod.DepthStencilState.DepthEnable   = FALSE;
        psod.DepthStencilState.StencilEnable = FALSE;
        psod.InputLayout           = { layout, _countof(layout) };
        psod.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        psod.NumRenderTargets = 1;
        psod.RTVFormats[0]    = DXGI_FORMAT_R8G8B8A8_UNORM;
        psod.SampleDesc       = { 1, 0 };

        if (FAILED(m_device->CreateGraphicsPipelineState(&psod, IID_PPV_ARGS(&m_pso)))) {
            LogError("CreateGraphicsPipelineState failed");
            return false;
        }
        return true;
    }

    bool CreateGpuBuffers() {
        // ---- 立方体（6 面 x 2 三角形），四个 pane 各一份副本，顶点自带 pane 下标 ----
        const float s = 0.62f;
        const float corners[8][3] = {
            { -s, -s, -s }, {  s, -s, -s }, {  s,  s, -s }, { -s,  s, -s },
            { -s, -s,  s }, {  s, -s,  s }, {  s,  s,  s }, { -s,  s,  s },
        };
        // 6 个面：4 个角（绕面一圈）+ 外法线
        const int faces[6][4] = {
            { 4, 5, 6, 7 }, { 1, 0, 3, 2 }, { 5, 1, 2, 6 },
            { 0, 4, 7, 3 }, { 3, 2, 6, 7 }, { 0, 1, 5, 4 },
        };
        const float normals[6][3] = {
            { 0, 0, 1 }, { 0, 0, -1 }, { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 },
        };

        std::vector<Vertex> verts;
        verts.reserve(kVertexCount);

        auto emitTri = [&verts](const float* a, const float* b, const float* c,
                                const float* n, UINT pane) {
            // 绕序修正：让「外法线朝向相机」的面成为正面（D3D12 默认 CW 为正面，
            // 与 LH 投影配合时对应 cross(b-a, c-a) 与外法线同向）；否则交换后两个顶点
            const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
            const float e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
            const float d = (e1[1] * e2[2] - e1[2] * e2[1]) * n[0]
                          + (e1[2] * e2[0] - e1[0] * e2[2]) * n[1]
                          + (e1[0] * e2[1] - e1[1] * e2[0]) * n[2];
            const float* p[3] = { a, b, c };
            if (d < 0.0f) {
                const float* tmp = p[1]; p[1] = p[2]; p[2] = tmp;
            }
            for (const float* q : p) {
                verts.push_back({ { q[0], q[1], q[2] }, { n[0], n[1], n[2] }, pane });
            }
        };

        for (int pane = 0; pane < kPanes; ++pane) {
            for (int f = 0; f < 6; ++f) {
                const float* q0 = corners[faces[f][0]];
                const float* q1 = corners[faces[f][1]];
                const float* q2 = corners[faces[f][2]];
                const float* q3 = corners[faces[f][3]];
                emitTri(q0, q1, q2, normals[f], (UINT)pane);
                emitTri(q0, q2, q3, normals[f], (UINT)pane);
            }
        }

        // ---- 顶点流（上传堆直写）----
        const UINT stride = sizeof(Vertex);
        const UINT size   = (UINT)verts.size() * stride;
        if (!CreateUploadBuffer(verts.data(), size, m_vb)) {
            return false;
        }
        m_vbView.BufferLocation = m_vb->GetGPUVirtualAddress();
        m_vbView.SizeInBytes    = size;
        m_vbView.StrideInBytes  = stride;

        // ---- MVP 常量缓冲（每帧重写：窗口缩放时 pane 宽高比会变）----
        FrameCB zero = {};
        if (!CreateUploadBuffer(&zero, sizeof(FrameCB), m_cb)) {
            return false;
        }
        return true;
    }

    static constexpr int kVertexCount = kPanes * 6 * 2 * 3; // 4 pane x 6 面 x 2 三角 x 3 顶点

    ComPtr<ID3D12RootSignature> m_rootSig;
    ComPtr<ID3D12PipelineState> m_pso;
    ComPtr<ID3D12Resource>      m_vb;
    ComPtr<ID3D12Resource>      m_cb;
    D3D12_VERTEX_BUFFER_VIEW    m_vbView{};
    D3D12_VIEWPORT m_viewports[kPanes] = {};
    D3D12_RECT     m_scissors[kPanes]  = {};
    bool m_nativePaneIndex = false;
};

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    ViewportsApp app;
    return app.Run(hInstance, L"DX12 - Multiple viewports (4 panes, 1 draw call)", 1280, 720);
}
