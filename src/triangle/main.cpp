#include "dx12_base.h"

// ---------------------------------------------------------------------------
// 三角形 case：空根签名 + 顶点色渐变三角形
// ---------------------------------------------------------------------------

class TriangleApp : public D3D12Base {
public:
    bool CreateContent() override {
        if (!CreateRootSignature()) return false;
        if (!CreatePipeline())      return false;
        if (!CreateVertexBuffer())  return false;
        return true;
    }

    void RecordContent(ID3D12GraphicsCommandList* cmdList) override {
        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetPipelineState(m_pso.Get());
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 1, &m_vbView);
        cmdList->DrawInstanced(3, 1, 0, 0);
    }

private:
    bool CreateRootSignature() {
        // 空根签名：没有常量/贴图
        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters     = 0;
        rsd.NumStaticSamplers = 0;
        rsd.Flags             = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        return CreateRootSignatureFromDesc(rsd, m_rootSig);
    }

    bool CreatePipeline() {
        ComPtr<ID3DBlob> vs = CompileShaderFile(L"Triangle.hlsl", "VSMain", "vs_5_0");
        ComPtr<ID3DBlob> ps = CompileShaderFile(L"Triangle.hlsl", "PSMain", "ps_5_0");
        if (!vs || !ps) {
            return false;
        }

        D3D12_INPUT_ELEMENT_DESC layout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };
        const auto psod = MakeGraphicsPsoDesc(m_rootSig.Get(),
            CD3DX12_SHADER_BYTECODE(vs.Get()), CD3DX12_SHADER_BYTECODE(ps.Get()),
            layout, _countof(layout));
        return CreateGraphicsPsoFromDesc(psod, m_pso);
    }

    bool CreateVertexBuffer() {
        struct Vertex {
            float pos[3];
            float color[3];
        };
        // 注意绕序：D3D 默认顺时针（CW）为正面，CULL_BACK 会剔除逆时针三角形
        // 左下 -> 上方 -> 右下 为顺时针，是正面
        const Vertex vertices[] = {
            { { -0.5f, -0.5f, 0.0f }, { 1.0f, 0.0f, 0.0f } }, // 左下 红
            { {  0.0f,  0.5f, 0.0f }, { 0.0f, 1.0f, 0.0f } }, // 上方 绿
            { {  0.5f, -0.5f, 0.0f }, { 0.0f, 0.0f, 1.0f } }, // 右下 蓝
        };
        return CreateUploadVertexBuffer(vertices, sizeof(vertices), sizeof(Vertex), m_vb, m_vbView);
    }

    ComPtr<ID3D12RootSignature> m_rootSig;
    ComPtr<ID3D12PipelineState> m_pso;
    ComPtr<ID3D12Resource> m_vb;
    D3D12_VERTEX_BUFFER_VIEW m_vbView{};
};

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    TriangleApp app;
    return app.Run(hInstance, L"DX12 - Triangle", 1280, 720);
}
