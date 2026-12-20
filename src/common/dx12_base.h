#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxcapi.h>
#include <directx/d3dx12.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <chrono>
#include <cstdint>
#include <string>

using Microsoft::WRL::ComPtr;

// D3D12 测试基类：封装设备/交换链/RTV/命令对象/围栏/窗口循环
// 每个 case 子类化，只需实现 CreateContent / RecordContent，按需实现 UpdateContent / OnResizeContent
class D3D12Base {
public:
    static constexpr UINT kFrameCount = 2;   // 双缓冲

    // 创建窗口并进入消息循环（阻塞），返回进程退出码
    int Run(HINSTANCE hInstance, const wchar_t* title, uint32_t width, uint32_t height);
    void Shutdown();

protected:
    // ---- 子类接口 ----
    virtual bool CreateContent() = 0;                    // 创建根签名/PSO/资源
    virtual void UpdateContent(float deltaTime) {}       // 每帧更新（RecordContent 之前调用，单位秒）
    virtual void RecordContent(ID3D12GraphicsCommandList* cmdList) = 0; // 记录绘制命令
    virtual void OnResizeContent(uint32_t width, uint32_t height) {}

    // ---- 通用 helper ----
    // 用 DXC 编译（SM6.0+，产出 DXIL）
    static ComPtr<IDxcBlob> CompileShader(const char* source, const char* entry, const char* target);
    // 编译 exe 同目录下的 shader 文件（CMake 已拷贝到 exe 旁），改 shader 无需重编译
    static ComPtr<IDxcBlob> CompileShaderFile(const wchar_t* filename, const char* entry, const char* target);
    // DXC 产物 → D3D12_SHADER_BYTECODE（不拷贝，生命周期跟随 blob）
    static D3D12_SHADER_BYTECODE ShaderBytecode(IDxcBlob* blob) {
        return { blob->GetBufferPointer(), blob->GetBufferSize() };
    }
    static void LogError(const char* msg);
    static void LogErrorW(const wchar_t* msg);
    // 带 HRESULT 的错误输出：弹窗 + 写入 exe 旁的 error.log（方便无头排查）
    static void LogErrorHr(const char* msg, HRESULT hr);
    bool CreateUploadBuffer(const void* data, UINT64 sizeInBytes, ComPtr<ID3D12Resource>& out);
    // 上传堆顶点缓冲 + 顶点缓冲视图（小数据，创建时写入）
    bool CreateUploadVertexBuffer(const void* data, UINT sizeInBytes, UINT stride,
                                  ComPtr<ID3D12Resource>& outResource, D3D12_VERTEX_BUFFER_VIEW& outView);
    // 默认堆缓冲：创建 + 上传拷贝 + 转换到 destState（仅初始化阶段可用）
    bool CreateDefaultBuffer(const void* data, UINT64 sizeInBytes, D3D12_RESOURCE_STATES destState,
                             ComPtr<ID3D12Resource>& out,
                             D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
    // 初始化阶段：数据拷贝到默认堆资源并转换到目标状态（复用主命令列表并阻塞等待 GPU 完成，
    // 只适合初始化用；运行时每帧上传请用上传堆 + Map）
    bool UploadBufferData(const void* data, UINT64 sizeInBytes,
                          ID3D12Resource* destResource, D3D12_RESOURCE_STATES destState);
    // 创建指定类型的命令队列（默认已经有一个 DIRECT 队列 m_cmdQueue，做 async compute / copy queue 时可再建）
    bool CreateCommandQueue(D3D12_COMMAND_LIST_TYPE type, ComPtr<ID3D12CommandQueue>& out);
    bool CreateDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT numDescriptors,
                              bool shaderVisible, ComPtr<ID3D12DescriptorHeap>& out);
    // 序列化并创建根签名
    bool CreateRootSignatureFromDesc(const D3D12_ROOT_SIGNATURE_DESC& desc,
                                     ComPtr<ID3D12RootSignature>& out);
    // 图形 PSO 默认描述：默认 blend/rasterizer、无深度/模板、单 R8G8B8A8_UNORM RT、TRIANGLE 拓扑
    D3D12_GRAPHICS_PIPELINE_STATE_DESC MakeGraphicsPsoDesc(
        ID3D12RootSignature* rootSig, D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps,
        const D3D12_INPUT_ELEMENT_DESC* inputLayout, UINT numInputElements);
    bool CreateGraphicsPsoFromDesc(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                                   ComPtr<ID3D12PipelineState>& out);
    bool CreateComputePsoFromDesc(ID3D12RootSignature* rootSig, D3D12_SHADER_BYTECODE cs,
                                  ComPtr<ID3D12PipelineState>& out);
    static void TransitionResource(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* resource,
                                   D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
    void WaitForGpu();
    D3D12_CPU_DESCRIPTOR_HANDLE RtvHandle(UINT index) const;

    // ---- 供子类访问 ----
    ComPtr<ID3D12Device>  m_device;
    ComPtr<ID3D12CommandQueue> m_cmdQueue;
    ComPtr<ID3D12CommandAllocator> m_cmdAllocators[kFrameCount];
    ComPtr<ID3D12GraphicsCommandList> m_cmdList;
    ComPtr<IDXGISwapChain3> m_swapChain;
    ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    ComPtr<ID3D12Fence> m_fence;
    HANDLE m_fenceEvent = nullptr;
    ComPtr<ID3D12Resource> m_backBuffers[kFrameCount];

    UINT   m_rtvDescriptorSize = 0;
    UINT   m_frameIndex        = 0;
    UINT64 m_fenceValue        = 0;
    UINT64 m_fenceValues[kFrameCount] = {};
    uint32_t m_width  = 0;
    uint32_t m_height = 0;
    D3D12_VIEWPORT m_viewport{};
    D3D12_RECT     m_scissor{};
    float m_clearColor[4] = { 0.02f, 0.02f, 0.05f, 1.0f };

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static ComPtr<IDxcBlob> CompileShaderDxc(const void* source, SIZE_T size,
                                             const char* entry, const char* target);

    bool Init(HWND hwnd, uint32_t width, uint32_t height);
    bool CreateDevice();
    bool CreateSwapChain();
    bool CreateRtvHeap();
    bool CreateRtvViews();
    bool CreateSyncObjects();
    void ParseCommandLine();
    void Render();
    void OnResize(uint32_t width, uint32_t height);
    bool SavePngFromReadback(ID3D12Resource* readback,
                             const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint,
                             UINT width, UINT height, const std::wstring& path);

    HWND m_hwnd = nullptr;
    ComPtr<IDXGIFactory5> m_factory;
    BOOL m_allowTearing = FALSE;
    std::chrono::steady_clock::time_point m_lastUpdateTime{};
    // 命令行：--frames N 渲染 N 帧后退出；--screenshot <png> 把最后一帧存成 PNG
    UINT m_maxFrames = 0;
    UINT m_renderedFrames = 0;
    std::wstring m_screenshotPath;
    bool m_quitRequested = false;
    int m_exitCode = 0;
};
