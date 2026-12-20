#include "dx12_base.h"

#include <vector>

// ---------------------------------------------------------------------------
// ExecuteIndirect case：GPU 端深度剔除（per-mesh 间接绘制）。
// 10 个 mesh（三角形）深度各不相同，顶点流是 CPU 预先生成的静态数据，
// 按 mesh 切分区段（每区段 3 个顶点），颜色作为顶点属性（固定调色板）。
// Compute Shader 每线程一个 mesh，按近/远平面做剔除（剔除 6 个、存活 4 个），
// 结果写进自己的间接命令：被剔除的 mesh 把 InstanceCount 置 0，存活的置 1。
// 命令签名的每条命令自带 VERTEX_BUFFER_VIEW（指向该 mesh 的顶点区段），
// ExecuteIndirect 在 GPU 上自动绑定后再执行 DRAW——CPU 不参与剔除，
// 不知道最终画几个，也不需要预先 IASetVertexBuffers。
//
// 完整链路（每帧）：
//   barrier（INDIRECT_ARGUMENT -> UNORDERED_ACCESS）
//   -> CS(dispatch) 每线程一个 mesh：深度剔除，改自己命令的 InstanceCount
//   -> barrier（UNORDERED_ACCESS -> INDIRECT_ARGUMENT）
//   -> ExecuteIndirect(m_cmdSig, kMeshes, cmdBuffer) 10 条命令（每条含 VBV+DRAW）
//
// 关键 API：命令签名参数类型 VERTEX_BUFFER_VIEW（ExecuteIndirect 内绑定 VB）、
//          ExecuteIndirect 的 MaxCommandCount、Compute PSO、
//          静态顶点流全程 VERTEX_AND_CONSTANT_BUFFER（不需要 UAV）
// ---------------------------------------------------------------------------

// 24 字节，与 input layout（float3 pos + float3 color）匹配
struct Vertex { float x, y, z, r, g, b; };

// 固定调色板：只用于区分 mesh，不做渐变
static const float kPalette[10][3] = {
    { 1.0f, 0.2f, 0.2f }, { 1.0f, 0.6f, 0.2f }, { 1.0f, 1.0f, 0.2f },
    { 0.4f, 1.0f, 0.3f }, { 0.2f, 1.0f, 1.0f }, { 0.2f, 0.5f, 1.0f },
    { 0.6f, 0.3f, 1.0f }, { 1.0f, 0.3f, 0.9f }, { 0.9f, 0.9f, 0.9f },
    { 0.5f, 0.5f, 0.5f },
};

class ExecuteIndirectApp : public D3D12Base {
public:
    static constexpr UINT kMeshes     = 10;
    static constexpr UINT kVertPerTri = 3;

    bool CreateContent() override {
        if (!CreateRootSignature())    return false;
        if (!CreateCommandSignature()) return false;
        if (!CreateComputePso())       return false;
        if (!CreateGraphicsPso())      return false;
        return CreateGpuBuffers();
    }

    void RecordContent(ID3D12GraphicsCommandList* cmdList) override {
        // 1) 命令缓冲回归可写状态（首帧为 no-op：上传时就是 UAV）
        D3D12_RESOURCE_BARRIER toUav = CD3DX12_RESOURCE_BARRIER::Transition(m_argBuffer.Get(),
            D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        cmdList->ResourceBarrier(1, &toUav);

        // 2) Compute pass：每线程一个 mesh，深度剔除后改自己的 InstanceCount。
        //    用 root UAV 绑定（传资源 GPU 地址即可，无需描述符堆/视图）
        cmdList->SetComputeRootSignature(m_rootSig.Get());
        cmdList->SetComputeRootUnorderedAccessView(0, m_argBuffer->GetGPUVirtualAddress());
        cmdList->SetPipelineState(m_csPso.Get());
        cmdList->Dispatch((kMeshes + 63) / 64, 1, 1);

        // 3) 命令缓冲交给 ExecuteIndirect 读
        D3D12_RESOURCE_BARRIER toIndirect = CD3DX12_RESOURCE_BARRIER::Transition(m_argBuffer.Get(),
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
        cmdList->ResourceBarrier(1, &toIndirect);

        // 4) Graphics pass：10 条命令，每条自带该 mesh 的 VBV + DRAW 参数，
        //    不需要 IASetVertexBuffers——ExecuteIndirect 在 GPU 上切换 VB 绑定。
        //    被剔除的 mesh 的 InstanceCount=0，什么都不画
        cmdList->SetGraphicsRootSignature(m_rootSig.Get());
        cmdList->SetPipelineState(m_pso.Get());
        cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        cmdList->ExecuteIndirect(m_cmdSig.Get(), kMeshes, m_argBuffer.Get(), 0, nullptr, 0);
    }

private:
    // 根签名：1 个 UAV root 参数（u0: 命令缓冲，CS 写）。
    // graphics 侧 VS/PS 不引用任何参数（顶点数据全部随顶点流走）。
    // 用 root UAV 绑定：传资源 GPU 地址即可，无需描述符堆/视图
    bool CreateRootSignature() {
        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        param.Descriptor.ShaderRegister = 0; // u0: 命令缓冲
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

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

    // 命令签名：每条命令 = VERTEX_BUFFER_VIEW（ExecuteIndirect 内绑定该 mesh
    // 的顶点区段到 slot 0）+ DRAW（顶点数/实例数/起始顶点/起始实例）。
    // 不含 root 参数，pRootSignature 传 nullptr
    bool CreateCommandSignature() {
        D3D12_INDIRECT_ARGUMENT_DESC argDescs[2] = {};
        argDescs[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_VERTEX_BUFFER_VIEW;
        argDescs[0].VertexBuffer.Slot = 0;
        argDescs[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;

        D3D12_COMMAND_SIGNATURE_DESC desc = {};
        desc.NumArgumentDescs = 2;
        desc.pArgumentDescs   = argDescs;
        desc.ByteStride       = sizeof(D3D12_VERTEX_BUFFER_VIEW) + sizeof(D3D12_DRAW_ARGUMENTS); // 32

        if (FAILED(m_device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&m_cmdSig)))) {
            LogError("CreateCommandSignature failed");
            return false;
        }
        return true;
    }

    bool CreateComputePso() {
        ComPtr<ID3DBlob> cs = CompileShaderFile(L"ExecuteIndirect.hlsl", "CSMain", "cs_5_0");
        if (!cs) {
            return false;
        }

        D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = m_rootSig.Get();
        desc.CS = CD3DX12_SHADER_BYTECODE(cs.Get());
        if (FAILED(m_device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&m_csPso)))) {
            LogError("CreateComputePipelineState failed");
            return false;
        }
        return true;
    }

    bool CreateGraphicsPso() {
        ComPtr<ID3DBlob> vs = CompileShaderFile(L"ExecuteIndirect.hlsl", "VSMain", "vs_5_0");
        ComPtr<ID3DBlob> ps = CompileShaderFile(L"ExecuteIndirect.hlsl", "PSMain", "ps_5_0");
        if (!vs || !ps) {
            return false;
        }

        // 顶点流：float3 pos + float3 color（24 字节），颜色是顶点属性
        D3D12_INPUT_ELEMENT_DESC layout[] = {
            { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            { "COLOR",    0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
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

    bool CreateGpuBuffers() {
        // 静态顶点流：10 个 mesh 各 3 个顶点，按 mesh 切分区段（每区段 72 字节）。
        // 只被 IA 读取，全程 VERTEX_AND_CONSTANT_BUFFER，不需要 UAV
        const UINT vertexStride   = sizeof(Vertex);          // 24
        const UINT vertSliceBytes = kVertPerTri * vertexStride; // 72：一个 mesh 的区段
        std::vector<Vertex> verts(kMeshes * kVertPerTri);
        const float corners[3][2] = { { -1.0f, -1.0f }, { 0.0f, 1.0f }, { 1.0f, -1.0f } }; // CW 绕序
        for (UINT i = 0; i < kMeshes; ++i) {
            const float z = i + 1.0f;
            const float x = (z - 4.5f) * 0.2f; // 屏幕布局：按深度一行排列
            const float scale = 0.3f / z;      // 大小随深度缩小（模拟透视）
            for (UINT v = 0; v < kVertPerTri; ++v) {
                Vertex& vt = verts[i * kVertPerTri + v];
                vt.x = corners[v][0] * scale + x;
                vt.y = corners[v][1] * scale;
                vt.z = 0.0f;
                vt.r = kPalette[i][0]; vt.g = kPalette[i][1]; vt.b = kPalette[i][2];
            }
        }
        const auto heapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
        auto resDesc = CD3DX12_RESOURCE_DESC::Buffer(verts.size() * vertexStride);
        HRESULT hr = m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
                D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, nullptr, IID_PPV_ARGS(&m_vertexBuffer));
        if (FAILED(hr)) {
            LogErrorHr("CreateCommittedResource (vertex buffer) failed", hr);
            return false;
        }
        if (!UploadBufferData(verts.data(), verts.size() * vertexStride, m_vertexBuffer.Get(),
                              D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER)) {
            return false;
        }

        // 命令缓冲：kMeshes 条 × 32 字节（VBV + DRAW）。
        // CPU 填好每条命令的模板（VBV 指向该 mesh 的顶点区段，InstanceCount 先 0），
        // CS 每帧只改 InstanceCount；上传目标状态用 INDIRECT_ARGUMENT——
        // 首帧 RecordContent 的第一个 barrier 是 INDIRECT_ARGUMENT -> UAV，
        // 状态声明必须与真实状态一致
        struct IndirectCommand { D3D12_VERTEX_BUFFER_VIEW vb; D3D12_DRAW_ARGUMENTS draw; };
        static_assert(sizeof(IndirectCommand) == 32, "must match command signature stride");
        const UINT commandStride = sizeof(IndirectCommand);
        std::vector<IndirectCommand> cmds(kMeshes);
        for (UINT i = 0; i < kMeshes; ++i) {
            cmds[i].vb.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress() + (UINT64)i * vertSliceBytes;
            cmds[i].vb.SizeInBytes    = vertSliceBytes;
            cmds[i].vb.StrideInBytes  = vertexStride;
            cmds[i].draw.VertexCountPerInstance = kVertPerTri;
            cmds[i].draw.InstanceCount          = 0; // 骨架：首帧 CS 会更新
            cmds[i].draw.StartVertexLocation    = 0; // 区段内从 0 开始
            cmds[i].draw.StartInstanceLocation  = 0;
        }
        resDesc = CD3DX12_RESOURCE_DESC::Buffer(kMeshes * commandStride,
                                                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        hr = m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_argBuffer));
        if (FAILED(hr)) {
            LogErrorHr("CreateCommittedResource (command buffer) failed", hr);
            return false;
        }
        if (!UploadBufferData(cmds.data(), kMeshes * commandStride, m_argBuffer.Get(),
                              D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT)) {
            return false;
        }
        return true;
    }

    ComPtr<ID3D12RootSignature> m_rootSig;
    ComPtr<ID3D12CommandSignature> m_cmdSig;
    ComPtr<ID3D12PipelineState> m_csPso;        // 改 InstanceCount
    ComPtr<ID3D12PipelineState> m_pso;          // 图形管线
    ComPtr<ID3D12Resource> m_vertexBuffer;      // 静态顶点流（按 mesh 切区段）
    ComPtr<ID3D12Resource> m_argBuffer;         // 命令缓冲（CS 写 / ExecuteIndirect 读）
};

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    ExecuteIndirectApp app;
    return app.Run(hInstance, L"DX12 - ExecuteIndirect (CS culls, GPU binds VB)", 1280, 720);
}
