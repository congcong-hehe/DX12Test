#include "dx12_base.h"

#include <cmath>

// ---------------------------------------------------------------------------
// DrawInstanced case：10x10 网格，每个实例位置和颜色不同
// 关键 API：StructuredBuffer + SRV 描述符表（根签名）、SV_InstanceID、
//          默认堆资源 + 上传拷贝 + 状态转换、DrawInstanced
// ---------------------------------------------------------------------------

class DrawInstancedApp : public D3D12Base {
public:
    static constexpr UINT kGrid      = 10;              // 网格行/列数
    static constexpr UINT kInstances = kGrid * kGrid;   // 实例总数

    bool CreateContent() override {
        if (!CreateRootSignature())  return false;
        if (!CreateSrvHeap())        return false;
        if (!CreatePipeline())       return false;
        if (!CreateVertexBuffer())   return false;
        if (!CreateInstanceBuffer()) return false;
        return true;
    }

    void RecordContent(ID3D12GraphicsCommandList* cmdList) override {
        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetPipelineState(m_pso.Get());

        // 绑定 GPU 可见描述符堆，把 SRV 描述符表挂到根签名第 0 个参数
        ID3D12DescriptorHeap* heaps[] = { m_srvHeap.Get() };
        cmdList->SetDescriptorHeaps(1, heaps);
        cmdList->SetGraphicsRootDescriptorTable(0, m_srvHeap->GetGPUDescriptorHandleForHeapStart());

        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->IASetVertexBuffers(0, 1, &m_vbView);
        cmdList->DrawInstanced(3, kInstances, 0, 0);
    }

private:
    struct InstanceData {
        float offset[4];   // xyz 为位置偏移，w 不用
        float color[4];    // rgb 为颜色，a 不用
    };

    bool CreateRootSignature() {
        // 描述符表：1 个 SRV（StructuredBuffer gInstances），绑定到 t0，仅 VS 使用
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType                         = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors                    = 1;
        range.BaseShaderRegister                = 0;
        range.RegisterSpace                     = 0;
        range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType                    = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges   = &range;
        param.ShaderVisibility                 = D3D12_SHADER_VISIBILITY_VERTEX;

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

    // GPU 可见的 CBV_SRV_UAV 描述符堆（Shader 可访问），放 SRV
    bool CreateSrvHeap() {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.NumDescriptors = 1;
        hd.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.Flags          = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;  // 关键：GPU 可见
        if (FAILED(m_device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&m_srvHeap)))) {
            LogError("CreateDescriptorHeap (SRV) failed");
            return false;
        }
        return true;
    }

    bool CreatePipeline() {
        ComPtr<ID3DBlob> vs = CompileShaderFile(L"DrawInstanced.hlsl", "VSMain", "vs_5_0");
        ComPtr<ID3DBlob> ps = CompileShaderFile(L"DrawInstanced.hlsl", "PSMain", "ps_5_0");
        if (!vs || !ps) {
            return false;
        }

        // 输入布局只有每顶点位置；实例数据全部走 StructuredBuffer + SV_InstanceID
        D3D12_INPUT_ELEMENT_DESC layout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        };

        D3D12_GRAPHICS_PIPELINE_STATE_DESC psod = {};
        psod.pRootSignature = m_rootSig.Get();
        psod.VS             = CD3DX12_SHADER_BYTECODE(vs.Get());
        psod.PS             = CD3DX12_SHADER_BYTECODE(ps.Get());
        psod.BlendState     = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
        psod.SampleMask     = UINT_MAX;
        psod.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
        psod.DepthStencilState.DepthEnable   = FALSE;
        psod.DepthStencilState.StencilEnable = FALSE;
        psod.InputLayout      = { layout, _countof(layout) };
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

    // 每顶点缓冲：以原点为中心的小三角形（颜色由实例数据提供）
    bool CreateVertexBuffer() {
        struct Vertex {
            float pos[3];
        };
        const float s = 0.07f; // 三角形半尺寸，实例间距 0.22
        const Vertex vertices[] = {
            { { -s, -s, 0.0f } }, // 左下
            { {  0,  s, 0.0f } }, // 上方
            { {  s, -s, 0.0f } }, // 右下（CW 绕序）
        };
        if (!CreateUploadBuffer(vertices, sizeof(vertices), m_vb)) {
            return false;
        }

        m_vbView.BufferLocation = m_vb->GetGPUVirtualAddress();
        m_vbView.SizeInBytes    = sizeof(vertices);
        m_vbView.StrideInBytes  = sizeof(Vertex);
        return true;
    }

    // 实例数据（StructuredBuffer）：默认堆 + 上传拷贝 + SRV
    bool CreateInstanceBuffer() {
        InstanceData data[kInstances];

        const float spacing = 0.22f;
        for (UINT i = 0; i < kInstances; ++i) {
            const UINT row = i / kGrid;
            const UINT col = i % kGrid;

            // 网格居中：中心行/列偏移为 0
            data[i].offset[0] = (col - (kGrid - 1) * 0.5f) * spacing;
            data[i].offset[1] = (row - (kGrid - 1) * 0.5f) * spacing;
            data[i].offset[2] = 0.0f;
            data[i].offset[3] = 0.0f;

            // HSV 色相环：绕网格一圈颜色渐变
            const float hue = 360.0f * i / kInstances;
            float r, g, b;
            HsvToRgb(hue, 0.9f, 1.0f, r, g, b);
            data[i].color[0] = r;
            data[i].color[1] = g;
            data[i].color[2] = b;
            data[i].color[3] = 1.0f;
        }

        // StructuredBuffer 必须在默认堆（可被 SRV 读取），数据经上传堆拷贝进去
        const UINT64 size = sizeof(data);
        const auto heapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
        const auto resDesc   = CD3DX12_RESOURCE_DESC::Buffer(size);
        if (FAILED(m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_instanceBuffer)))) {
            LogError("CreateCommittedResource (instance buffer) failed");
            return false;
        }
        // 拷贝 + 状态转换 COPY_DEST -> NON_PIXEL_SHADER_RESOURCE（VS 读）
        if (!UploadBufferData(data, size, m_instanceBuffer.Get(),
                              D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)) {
            return false;
        }

        // 创建 SRV：Buffer 视图，StructureByteStride 为元素大小
        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format                  = DXGI_FORMAT_UNKNOWN;
        srvDesc.ViewDimension           = D3D12_SRV_DIMENSION_BUFFER;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Buffer.FirstElement         = 0;
        srvDesc.Buffer.NumElements          = kInstances;
        srvDesc.Buffer.StructureByteStride  = sizeof(InstanceData);
        srvDesc.Buffer.Flags                = D3D12_BUFFER_SRV_FLAG_NONE;
        m_device->CreateShaderResourceView(m_instanceBuffer.Get(), &srvDesc,
                                           m_srvHeap->GetCPUDescriptorHandleForHeapStart());
        return true;
    }

    static void HsvToRgb(float h, float s, float v, float& r, float& g, float& b) {
        const float c = v * s;
        const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
        const float m = v - c;
        float rr = 0, gg = 0, bb = 0;
        if (h < 60.0f)       { rr = c; gg = x; }
        else if (h < 120.0f) { rr = x; gg = c; }
        else if (h < 180.0f) { gg = c; bb = x; }
        else if (h < 240.0f) { gg = x; bb = c; }
        else if (h < 300.0f) { rr = x; bb = c; }
        else                  { rr = c; bb = x; }
        r = rr + m; g = gg + m; b = bb + m;
    }

    ComPtr<ID3D12RootSignature> m_rootSig;
    ComPtr<ID3D12DescriptorHeap> m_srvHeap;   // GPU 可见 CBV_SRV_UAV 堆
    ComPtr<ID3D12PipelineState> m_pso;
    ComPtr<ID3D12Resource> m_vb;              // 每顶点（上传堆）
    ComPtr<ID3D12Resource> m_instanceBuffer;  // StructuredBuffer（默认堆）
    D3D12_VERTEX_BUFFER_VIEW m_vbView{};
};

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    DrawInstancedApp app;
    return app.Run(hInstance, L"DX12 - Draw Instanced (SV_InstanceID + StructuredBuffer)", 1280, 720);
}
