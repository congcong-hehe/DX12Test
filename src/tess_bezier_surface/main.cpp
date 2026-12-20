#include "dx12_base.h"
#include <DirectXMath.h>

using namespace DirectX;

#include <cstring>

// ---------------------------------------------------------------------------
// BezierSurface case：用 tessellation 绘制双三次贝塞尔曲面（bicubic Bezier）。
//
// 输入：1 个 quad patch，16 个控制点（4x4 网格，中间 2x2 隆起 → 圆顶曲面）。
// 输出：域点 (u,v) 的贝塞尔求值 P(u,v) = ΣᵢΣⱼ Bᵢ(u)·Bⱼ(v)·P[i+4j]，一次 drawcall
// 画完（DrawInstanced(16, 1)）。
//
//   HS：细分因子 16（只控制网格密度——tessellator 的 (u,v) 拓扑，
//       曲面形状完全由 DS 的贝塞尔公式决定，因子再大形状不变）
//   DS：Bernstein 基求值 → 模型空间位置 → 乘 MVP（透视投影 + 绕 Y 旋转）
//   PS：棋盘格（按 uv 参数化 8x8）——曲面弯曲把棋盘拉变形，直接展示曲面的
//       参数化映射；旋转动画 + 透视让人看清 3D 形状（投影的效果）
//
// 关键 API：quad patch（D3D_PRIMITIVE_TOPOLOGY_16_CONTROL_POINT_PATCHLIST +
//          [domain("quad")]，SV_TessFactor 是 float4 边因子 + float2 内部因子）、
//          CBV root 参数（MVP 每帧更新）、DirectXMath（XMMatrix*LH）
// ---------------------------------------------------------------------------

// 4x4 控制点，只存位置（12 字节，与 input layout 匹配）
struct CtrlPoint { float pos[3]; };

// MVP 常量缓冲（每帧重写旋转角）
struct FrameCB { float mvp[16]; };

class TessBezierSurfaceApp : public D3D12Base {
public:
    static constexpr int kCtrlPoints = 16; // 双三次贝塞尔：4x4 控制点

    bool CreateContent() override {
        if (!CreateRootSignature()) return false;
        if (!CreateGraphicsPso())   return false;
        return CreateGpuBuffers();
    }

    void RecordContent(ID3D12GraphicsCommandList* cmdList) override {
        UpdateMvp();

        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetGraphicsRootConstantBufferView(0, m_cb->GetGPUVirtualAddress());
        cmdList->SetPipelineState(m_pso.Get());
        cmdList->IASetVertexBuffers(0, 1, &m_vbView);
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_16_CONTROL_POINT_PATCHLIST);
        cmdList->DrawInstanced(kCtrlPoints, 1, 0, 0); // 1 个 patch，一次 drawcall
    }

private:
    // 每帧：绕 Y 轴旋转，MVP = 透视 × 视图 × 模型
    void UpdateMvp() {
        m_angle += 0.02f; // 约 1.1°/帧，一圈约 5 秒

        const float aspect = (float)m_width / (float)m_height;
        const auto proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(60.0f), aspect, 0.1f, 100.0f);
        const auto view = XMMatrixLookAtLH(XMVectorSet(0.0f, 3.0f, 7.0f, 1.0f), // 眼睛
                                           XMVectorSet(0.0f, 0.4f, 0.0f, 1.0f), // 看向原点上方
                                           XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
        const auto model = XMMatrixRotationY(m_angle);
        // 行向量约定：v·model·view·proj（模型→世界→相机→裁剪）；上传前转置为 HLSL 列主序
        const auto mvp = XMMatrixTranspose(model * view * proj);

        FrameCB cb;
        std::memcpy(cb.mvp, &mvp, sizeof(cb.mvp));
        void* mapped = nullptr;
        m_cb->Map(0, nullptr, &mapped);
        std::memcpy(mapped, &cb, sizeof(cb));
        m_cb->Unmap(0, nullptr);
    }

    bool CreateRootSignature() {
        // 1 个 CBV(b0) = MVP
        D3D12_ROOT_PARAMETER params[1] = {};
        params[0].ParameterType    = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].Descriptor.RegisterSpace   = 0;
        params[0].ShaderVisibility  = D3D12_SHADER_VISIBILITY_ALL;

        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters     = 1;
        rsd.pParameters       = params;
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
        ComPtr<ID3DBlob> vs = CompileShaderFile(L"tess_bezier_surface.hlsl", "VSMain", "vs_5_0");
        ComPtr<ID3DBlob> hs = CompileShaderFile(L"tess_bezier_surface.hlsl", "HSMain", "hs_5_0");
        ComPtr<ID3DBlob> ds = CompileShaderFile(L"tess_bezier_surface.hlsl", "DSMain", "ds_5_0");
        ComPtr<ID3DBlob> ps = CompileShaderFile(L"tess_bezier_surface.hlsl", "PSMain", "ps_5_0");
        if (!vs || !hs || !ds || !ps) {
            return false;
        }

        D3D12_INPUT_ELEMENT_DESC layout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        D3D12_GRAPHICS_PIPELINE_STATE_DESC psod = {};
        psod.pRootSignature = m_rootSig.Get();
        psod.VS = CD3DX12_SHADER_BYTECODE(vs.Get());
        psod.HS = CD3DX12_SHADER_BYTECODE(hs.Get());
        psod.DS = CD3DX12_SHADER_BYTECODE(ds.Get());
        psod.PS = CD3DX12_SHADER_BYTECODE(ps.Get());
        psod.BlendState      = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        psod.SampleMask      = UINT_MAX;
        psod.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        // 默认 BACK 剔除 + 默认 CW 为正面（winding 与单三角形 patch 一致：
        // tessellator 输出域空间 CCW，视口 y 翻转后为屏幕 CW）
        psod.DepthStencilState.DepthEnable   = FALSE;
        psod.DepthStencilState.StencilEnable = FALSE;
        psod.InputLayout           = { layout, _countof(layout) };
        psod.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH; // tessellation 管线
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
        // ---- 1) 16 个控制点：4x4 网格，x/z ∈ [-1.5, 1.5]，中间 2x2 隆起 ----
        //    布局：patch[i + 4*j]，i = u/x 方向，j = v/z 方向（与 DS 求值一致）
        const float xs[4] = { -1.5f, -0.5f, 0.5f, 1.5f };
        const float zs[4] = { -1.5f, -0.5f, 0.5f, 1.5f };
        const float heights[4][4] = {
            { 0.0f, 0.0f,   0.0f, 0.0f },
            { 0.0f, 0.9f,   0.9f, 0.0f },
            { 0.0f, 0.9f,   0.9f, 0.0f },
            { 0.0f, 0.0f,   0.0f, 0.0f },
        };

        CtrlPoint ctrl[kCtrlPoints] = {};
        for (int j = 0; j < 4; ++j) {
            for (int i = 0; i < 4; ++i) {
                ctrl[i + 4 * j].pos[0] = xs[i];
                ctrl[i + 4 * j].pos[1] = heights[j][i]; // y = 高度
                ctrl[i + 4 * j].pos[2] = zs[j];
            }
        }

        // ---- 2) 控制点流（IA 读，UploadBuffer 足够：每帧只有 MVP 在更新）----
        const UINT stride = sizeof(CtrlPoint);
        const UINT size   = _countof(ctrl) * stride;
        if (!CreateUploadBuffer(ctrl, size, m_vb)) {
            return false;
        }
        m_vbView.BufferLocation = m_vb->GetGPUVirtualAddress();
        m_vbView.SizeInBytes    = size;
        m_vbView.StrideInBytes  = stride;

        // ---- 3) MVP 常量缓冲（每帧 Map 重写；CreateUploadBuffer 会 memcpy 数据，不能传 nullptr）----
        FrameCB zero = {};
        if (!CreateUploadBuffer(&zero, sizeof(FrameCB), m_cb)) {
            return false;
        }
        return true;
    }

    ComPtr<ID3D12RootSignature> m_rootSig;
    ComPtr<ID3D12PipelineState> m_pso;   // VS/HS/DS/PS 完整 tessellation 管线
    ComPtr<ID3D12Resource> m_vb;         // 16 控制点
    ComPtr<ID3D12Resource> m_cb;         // MVP（每帧更新）
    D3D12_VERTEX_BUFFER_VIEW m_vbView{};
    float m_angle = 0.0f;
};

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    TessBezierSurfaceApp app;
    return app.Run(hInstance, L"DX12 - Bicubic Bezier surface via tessellation", 1280, 720);
}
