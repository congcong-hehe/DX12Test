#include "dx12_base.h"

#include <directx/d3dx12.h>
#include <wincodec.h>
#include <shellapi.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// 初始化
// ---------------------------------------------------------------------------

int D3D12Base::Run(HINSTANCE hInstance, const wchar_t* title, uint32_t width, uint32_t height) {
    ParseCommandLine();

    // 高 DPI 感知，避免窗口内容模糊（Win10 1703+）
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon         = LoadIcon(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"D3D12BaseWindow";
    RegisterClassExW(&wc);

    RECT rc = { 0, 0, (LONG)width, (LONG)height };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    const int x = (GetSystemMetrics(SM_CXSCREEN) - (rc.right - rc.left)) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - (rc.bottom - rc.top)) / 2;

    HWND hwnd = CreateWindowExW(0, L"D3D12BaseWindow", title, WS_OVERLAPPEDWINDOW,
                                x, y, rc.right - rc.left, rc.bottom - rc.top,
                                nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) {
        LogError("CreateWindow failed");
        return 1;
    }
    if (!Init(hwnd, width, height)) {
        return 1;
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    ShowWindow(hwnd, SW_SHOW);

    // 渲染循环：有消息处理消息，空闲时持续渲染
    MSG msg = {};
    while (msg.message != WM_QUIT && !m_quitRequested) {
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        } else {
            Render();
        }
    }
    Shutdown();
    return m_exitCode;
}

// 解析命令行：--frames N（渲染 N 帧后退出）、--screenshot <png>（保存最后一帧）
void D3D12Base::ParseCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return;
    }
    for (int i = 1; i < argc; ++i) {
        if (wcscmp(argv[i], L"--frames") == 0 && i + 1 < argc) {
            m_maxFrames = (UINT)_wtoi(argv[++i]);
        } else if (wcscmp(argv[i], L"--screenshot") == 0 && i + 1 < argc) {
            m_screenshotPath = argv[++i];
        }
    }
    LocalFree(argv);
    if (!m_screenshotPath.empty() && m_maxFrames == 0) {
        m_maxFrames = 1; // 只给 --screenshot 时默认渲染 1 帧
    }
}

void D3D12Base::Shutdown() {
    if (m_cmdQueue && m_fence) {
        WaitForGpu();
    }
    if (m_fenceEvent) {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
}

bool D3D12Base::Init(HWND hwnd, uint32_t width, uint32_t height) {
    m_hwnd = hwnd;
    m_width = width;
    m_height = height;

    if (!CreateDevice())       return false;
    if (!CreateSwapChain())    return false;
    if (!CreateRtvHeap())      return false;
    if (!CreateSyncObjects())  return false;

    m_viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    m_scissor  = { 0, 0, (LONG)width, (LONG)height };
    m_lastUpdateTime = std::chrono::steady_clock::now();
    return CreateContent();
}

// ---------------------------------------------------------------------------
// 设备 / 交换链
// ---------------------------------------------------------------------------

bool D3D12Base::CreateDevice() {
#if defined(_DEBUG)
    // 调试层：输出 API 使用错误
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
        debug->EnableDebugLayer();
    }
#endif

    UINT factoryFlags = 0;
#if defined(_DEBUG)
    factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
#endif
    if (FAILED(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory)))) {
        LogError("CreateDXGIFactory2 failed");
        return false;
    }
    m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);

    // 枚举适配器，跳过软件适配器，创建 D3D12 设备
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; m_factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            continue;
        }
        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&m_device)))) {
            break;
        }
    }
    // 找不到硬件设备时回退到 WARP（软件光栅化）
    if (!m_device) {
        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&m_device)))) {
            LogError("D3D12CreateDevice failed");
            return false;
        }
    }

    return CreateCommandQueue(D3D12_COMMAND_LIST_TYPE_DIRECT, m_cmdQueue);
}

bool D3D12Base::CreateCommandQueue(D3D12_COMMAND_LIST_TYPE type, ComPtr<ID3D12CommandQueue>& out) {
    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type  = type;
    qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    HRESULT hr = m_device->CreateCommandQueue(&qd, IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        LogErrorHr("CreateCommandQueue failed", hr);
        return false;
    }
    return true;
}

bool D3D12Base::CreateSwapChain() {
    // 检查是否支持撕裂（无垂直同步显示），用于 Present
    BOOL allowTearing = FALSE;
    if (SUCCEEDED(m_factory->CheckFeatureSupport(
            DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing)))) {
        m_allowTearing = allowTearing;
    }

    DXGI_SWAP_CHAIN_DESC1 scd = {};
    scd.Width        = m_width;
    scd.Height       = m_height;
    scd.Format       = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.SampleDesc   = { 1, 0 };
    scd.BufferUsage  = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount  = kFrameCount;
    scd.Scaling      = DXGI_SCALING_STRETCH;
    scd.SwapEffect   = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.AlphaMode    = DXGI_ALPHA_MODE_UNSPECIFIED;
    if (m_allowTearing) {
        scd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    }

    ComPtr<IDXGISwapChain1> swapChain;
    if (FAILED(m_factory->CreateSwapChainForHwnd(
            m_cmdQueue.Get(), m_hwnd, &scd, nullptr, nullptr, &swapChain))) {
        LogError("CreateSwapChainForHwnd failed");
        return false;
    }
    if (FAILED(swapChain.As(&m_swapChain))) {
        LogError("QueryInterface IDXGISwapChain3 failed");
        return false;
    }
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
    return true;
}

// ---------------------------------------------------------------------------
// RTV 描述符堆
// ---------------------------------------------------------------------------

bool D3D12Base::CreateRtvHeap() {
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.NumDescriptors = kFrameCount;
    hd.Type           = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    if (FAILED(m_device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&m_rtvHeap)))) {
        LogError("CreateDescriptorHeap (RTV) failed");
        return false;
    }
    m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return CreateRtvViews();
}

bool D3D12Base::CreateRtvViews() {
    for (UINT i = 0; i < kFrameCount; ++i) {
        m_backBuffers[i].Reset();
        if (FAILED(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_backBuffers[i])))) {
            LogError("GetBuffer failed");
            return false;
        }
        m_device->CreateRenderTargetView(m_backBuffers[i].Get(), nullptr, RtvHandle(i));
    }
    return true;
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Base::RtvHandle(UINT index) const {
    return CD3DX12_CPU_DESCRIPTOR_HANDLE(
        m_rtvHeap->GetCPUDescriptorHandleForHeapStart(), (INT)index, m_rtvDescriptorSize);
}

// ---------------------------------------------------------------------------
// 命令列表 / 围栏
// ---------------------------------------------------------------------------

bool D3D12Base::CreateSyncObjects() {
    if (FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)))) {
        LogError("CreateFence failed");
        return false;
    }
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent) {
        LogError("CreateEvent failed");
        return false;
    }

    for (UINT i = 0; i < kFrameCount; ++i) {
        if (FAILED(m_device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_cmdAllocators[i])))) {
            LogError("CreateCommandAllocator failed");
            return false;
        }
    }
    if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
            m_cmdAllocators[0].Get(), nullptr, IID_PPV_ARGS(&m_cmdList)))) {
        LogError("CreateCommandList failed");
        return false;
    }
    m_cmdList->Close();
    return true;
}

void D3D12Base::WaitForGpu() {
    ++m_fenceValue;
    m_cmdQueue->Signal(m_fence.Get(), m_fenceValue);
    if (m_fence->GetCompletedValue() < m_fenceValue) {
        m_fence->SetEventOnCompletion(m_fenceValue, m_fenceEvent);
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }
}

// ---------------------------------------------------------------------------
// 每帧渲染
// ---------------------------------------------------------------------------

void D3D12Base::Render() {
    // 等待当前帧的围栏：确认 GPU 已完成这一帧的绘制，分配器才能复用
    const UINT64 expected = m_fenceValues[m_frameIndex];
    if (m_fence->GetCompletedValue() < expected) {
        m_fence->SetEventOnCompletion(expected, m_fenceEvent);
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }

    ID3D12CommandAllocator* allocator  = m_cmdAllocators[m_frameIndex].Get();
    ID3D12Resource*         backBuffer = m_backBuffers[m_frameIndex].Get();

    allocator->Reset();
    m_cmdList->Reset(allocator, nullptr);

    // 后备缓冲：PRESENT -> RENDER_TARGET
    CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    m_cmdList->ResourceBarrier(1, &barrier);

    m_cmdList->RSSetViewports(1, &m_viewport);
    m_cmdList->RSSetScissorRects(1, &m_scissor);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = RtvHandle(m_frameIndex);
    m_cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    m_cmdList->ClearRenderTargetView(rtv, m_clearColor, 0, nullptr);

    // 每帧更新（时间 / 常量缓冲等），与命令录制分开
    const auto now = std::chrono::steady_clock::now();
    const float deltaTime = std::chrono::duration<float>(now - m_lastUpdateTime).count();
    m_lastUpdateTime = now;
    UpdateContent(deltaTime);

    // 子类绘制
    RecordContent(m_cmdList.Get());

    // 如果是最后一帧且要求截图：把后备缓冲拷到 readback 缓冲
    const bool capture = (m_maxFrames > 0 && m_renderedFrames + 1 == m_maxFrames &&
                          !m_screenshotPath.empty());
    ComPtr<ID3D12Resource> readback;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
    UINT captureWidth = 0, captureHeight = 0;
    if (capture) {
        const D3D12_RESOURCE_DESC bbDesc = backBuffer->GetDesc();
        captureWidth  = (UINT)bbDesc.Width;
        captureHeight = bbDesc.Height;

        UINT numRows = 0;
        UINT64 rowSize = 0, totalBytes = 0;
        m_device->GetCopyableFootprints(&bbDesc, 0, 1, 0, &footprint, &numRows, &rowSize, &totalBytes);

        const auto rbHeap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
        const auto rbDesc = CD3DX12_RESOURCE_DESC::Buffer(totalBytes);
        HRESULT hr = m_device->CreateCommittedResource(&rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
        if (FAILED(hr)) {
            LogErrorHr("CreateCommittedResource (readback) failed", hr);
            m_exitCode = 1;
        } else {
            TransitionResource(m_cmdList.Get(), backBuffer,
                D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);

            D3D12_TEXTURE_COPY_LOCATION dst = {};
            dst.pResource       = readback.Get();
            dst.Type            = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dst.PlacedFootprint = footprint;

            D3D12_TEXTURE_COPY_LOCATION src = {};
            src.pResource        = backBuffer;
            src.Type             = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            src.SubresourceIndex = 0;
            m_cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
    }

    // 后备缓冲：RENDER_TARGET -> PRESENT（截图时先经 COPY_SOURCE 再转 PRESENT）
    D3D12_RESOURCE_STATES currentState = capture && readback
        ? D3D12_RESOURCE_STATE_COPY_SOURCE
        : D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        backBuffer, currentState, D3D12_RESOURCE_STATE_PRESENT);
    m_cmdList->ResourceBarrier(1, &barrier);
    m_cmdList->Close();

    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_cmdQueue->ExecuteCommandLists(1, lists);

    // 垂直同步 Present；支持撕裂且不需要同步时可用 0 + DXGI_PRESENT_ALLOW_TEARING
    m_swapChain->Present(1, 0);

    // 记录这一帧的围栏值，供下一轮复用该帧资源时等待
    m_fenceValues[m_frameIndex] = ++m_fenceValue;
    m_cmdQueue->Signal(m_fence.Get(), m_fenceValue);

    ++m_renderedFrames;

    if (capture && readback) {
        WaitForGpu();
        if (!SavePngFromReadback(readback.Get(), footprint, captureWidth, captureHeight, m_screenshotPath)) {
            m_exitCode = 1;
        }
    }
    if (m_maxFrames > 0 && m_renderedFrames >= m_maxFrames) {
        m_quitRequested = true;
    }

    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
}

// readback 缓冲（RGBA8 后备缓冲）→ PNG（WIC 编码）
bool D3D12Base::SavePngFromReadback(ID3D12Resource* readback,
                                    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint,
                                    UINT width, UINT height, const std::wstring& path) {
    void* mapped = nullptr;
    HRESULT hr = readback->Map(0, nullptr, &mapped);
    if (FAILED(hr)) {
        LogErrorHr("Map (readback) failed", hr);
        return false;
    }
    const UINT rowPitch = footprint.Footprint.RowPitch;
    std::vector<uint8_t> pixels((size_t)width * height * 4);
    const uint8_t* src = static_cast<const uint8_t*>(mapped) + footprint.Offset;
    for (UINT y = 0; y < height; ++y) {
        memcpy(pixels.data() + (size_t)y * width * 4, src + (size_t)y * rowPitch, (size_t)width * 4);
    }
    readback->Unmap(0, nullptr);

    const HRESULT hrCo = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    do {
        ComPtr<IWICImagingFactory> factory;
        hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&factory));
        if (FAILED(hr)) {
            LogErrorHr("CoCreateInstance(WICImagingFactory) failed", hr);
            break;
        }
        ComPtr<IWICStream> stream;
        hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
        if (FAILED(hr)) {
            LogErrorHr("WIC InitializeFromFilename failed", hr);
            break;
        }
        ComPtr<IWICBitmapEncoder> encoder;
        hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
        if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
        if (FAILED(hr)) {
            LogErrorHr("WIC CreateEncoder(PNG) failed", hr);
            break;
        }
        ComPtr<IWICBitmapFrameEncode> frame;
        ComPtr<IPropertyBag2> props;
        hr = encoder->CreateNewFrame(&frame, &props);
        if (SUCCEEDED(hr)) hr = frame->Initialize(props.Get());
        if (SUCCEEDED(hr)) hr = frame->SetSize(width, height);
        if (FAILED(hr)) {
            LogErrorHr("WIC frame init failed", hr);
            break;
        }
        WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppRGBA;
        hr = frame->SetPixelFormat(&pixelFormat);
        if (FAILED(hr)) {
            LogErrorHr("WIC SetPixelFormat failed", hr);
            break;
        }
        if (IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppBGRA)) {
            for (size_t i = 0; i + 3 < pixels.size(); i += 4) {
                const uint8_t r = pixels[i];
                pixels[i] = pixels[i + 2];
                pixels[i + 2] = r;
            }
        } else if (!IsEqualGUID(pixelFormat, GUID_WICPixelFormat32bppRGBA)) {
            LogError("WIC PNG unsupported pixel format");
            break;
        }
        hr = frame->WritePixels(height, width * 4, (UINT)pixels.size(), pixels.data());
        if (SUCCEEDED(hr)) hr = frame->Commit();
        if (SUCCEEDED(hr)) hr = encoder->Commit();
        if (FAILED(hr)) {
            LogErrorHr("WIC WritePixels/Commit failed", hr);
            break;
        }
        ok = true;
    } while (false);
    if (SUCCEEDED(hrCo)) {
        CoUninitialize();
    }
    return ok;
}

// ---------------------------------------------------------------------------
// 窗口大小变化
// ---------------------------------------------------------------------------

void D3D12Base::OnResize(uint32_t width, uint32_t height) {
    if (!m_swapChain || width == 0 || height == 0) {
        return;
    }
    WaitForGpu(); // 先让 GPU 完成，才能释放旧后备缓冲

    for (auto& buffer : m_backBuffers) {
        buffer.Reset();
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    m_swapChain->GetDesc1(&desc);
    if (FAILED(m_swapChain->ResizeBuffers(kFrameCount, width, height, desc.Format, desc.Flags))) {
        LogError("ResizeBuffers failed");
        return;
    }

    m_width  = width;
    m_height = height;
    m_viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    m_scissor  = { 0, 0, (LONG)width, (LONG)height };

    CreateRtvViews();
    m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

    OnResizeContent(width, height);
}

LRESULT CALLBACK D3D12Base::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    D3D12Base* app = reinterpret_cast<D3D12Base*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_SIZE:
        if (app) {
            app->OnResize(LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---------------------------------------------------------------------------
// 通用 helper
// ---------------------------------------------------------------------------

// 创建上传堆缓冲并拷贝数据（适合顶点/实例/常量等只读小数据）
bool D3D12Base::CreateUploadBuffer(const void* data, UINT64 sizeInBytes, ComPtr<ID3D12Resource>& out) {
    const auto heapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);
    const auto resDesc   = CD3DX12_RESOURCE_DESC::Buffer(sizeInBytes);
    HRESULT hr = m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        char msg[512];
        sprintf_s(msg, "CreateCommittedResource (upload buffer) failed (device removed reason=0x%08X)",
                  (unsigned)m_device->GetDeviceRemovedReason());
        LogErrorHr(msg, hr);
        return false;
    }
    void* mapped = nullptr;
    out->Map(0, nullptr, &mapped);
    memcpy(mapped, data, (size_t)sizeInBytes);
    out->Unmap(0, nullptr);
    return true;
}

bool D3D12Base::CreateUploadVertexBuffer(const void* data, UINT sizeInBytes, UINT stride,
                                         ComPtr<ID3D12Resource>& outResource,
                                         D3D12_VERTEX_BUFFER_VIEW& outView) {
    if (!CreateUploadBuffer(data, sizeInBytes, outResource)) {
        return false;
    }
    outView.BufferLocation = outResource->GetGPUVirtualAddress();
    outView.SizeInBytes    = sizeInBytes;
    outView.StrideInBytes  = stride;
    return true;
}

// 默认堆缓冲：创建（初始 COPY_DEST）→ 上传拷贝 → 转到 destState。
// 仅用于初始化阶段（UploadBufferData 会阻塞等待 GPU）
bool D3D12Base::CreateDefaultBuffer(const void* data, UINT64 sizeInBytes, D3D12_RESOURCE_STATES destState,
                                    ComPtr<ID3D12Resource>& out, D3D12_RESOURCE_FLAGS flags) {
    const auto heapProps = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
    const auto resDesc   = CD3DX12_RESOURCE_DESC::Buffer(sizeInBytes, flags);
    HRESULT hr = m_device->CreateCommittedResource(&heapProps, D3D12_HEAP_FLAG_NONE, &resDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        LogErrorHr("CreateCommittedResource (default buffer) failed", hr);
        return false;
    }
    return UploadBufferData(data, sizeInBytes, out.Get(), destState);
}

bool D3D12Base::CreateDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT numDescriptors,
                                     bool shaderVisible, ComPtr<ID3D12DescriptorHeap>& out) {
    D3D12_DESCRIPTOR_HEAP_DESC hd = {};
    hd.NumDescriptors = numDescriptors;
    hd.Type           = type;
    hd.Flags          = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE
                                      : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    HRESULT hr = m_device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        LogErrorHr("CreateDescriptorHeap failed", hr);
        return false;
    }
    return true;
}

// 序列化 + 创建根签名
bool D3D12Base::CreateRootSignatureFromDesc(const D3D12_ROOT_SIGNATURE_DESC& desc,
                                            ComPtr<ID3D12RootSignature>& out) {
    ComPtr<ID3DBlob> signature, error;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1_0, &signature, &error);
    if (FAILED(hr)) {
        if (error) {
            LogError(static_cast<const char*>(error->GetBufferPointer()));
        } else {
            LogErrorHr("D3D12SerializeRootSignature failed", hr);
        }
        return false;
    }
    hr = m_device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                       IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        LogErrorHr("CreateRootSignature failed", hr);
        return false;
    }
    return true;
}

D3D12_GRAPHICS_PIPELINE_STATE_DESC D3D12Base::MakeGraphicsPsoDesc(
        ID3D12RootSignature* rootSig, D3D12_SHADER_BYTECODE vs, D3D12_SHADER_BYTECODE ps,
        const D3D12_INPUT_ELEMENT_DESC* inputLayout, UINT numInputElements) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature = rootSig;
    desc.VS             = vs;
    desc.PS             = ps;
    desc.BlendState     = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
    desc.SampleMask     = UINT_MAX;
    desc.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
    desc.DepthStencilState.DepthEnable   = FALSE;
    desc.DepthStencilState.StencilEnable = FALSE;
    desc.InputLayout      = { inputLayout, numInputElements };
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0]    = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc       = { 1, 0 };
    return desc;
}

bool D3D12Base::CreateGraphicsPsoFromDesc(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc,
                                          ComPtr<ID3D12PipelineState>& out) {
    HRESULT hr = m_device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        LogErrorHr("CreateGraphicsPipelineState failed", hr);
        return false;
    }
    return true;
}

bool D3D12Base::CreateComputePsoFromDesc(ID3D12RootSignature* rootSig, D3D12_SHADER_BYTECODE cs,
                                         ComPtr<ID3D12PipelineState>& out) {
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
    desc.pRootSignature = rootSig;
    desc.CS             = cs;
    HRESULT hr = m_device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&out));
    if (FAILED(hr)) {
        LogErrorHr("CreateComputePipelineState failed", hr);
        return false;
    }
    return true;
}

void D3D12Base::TransitionResource(ID3D12GraphicsCommandList* cmdList, ID3D12Resource* resource,
                                   D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(resource, before, after);
    cmdList->ResourceBarrier(1, &barrier);
}

// 把数据通过上传堆拷贝到默认堆资源，并转换到目标状态。
// 仅用于初始化阶段（GPU 空闲时），结束后阻塞等待 GPU 完成
bool D3D12Base::UploadBufferData(const void* data, UINT64 sizeInBytes,
                                 ID3D12Resource* destResource, D3D12_RESOURCE_STATES destState) {
    ComPtr<ID3D12Resource> upload;
    if (!CreateUploadBuffer(data, sizeInBytes, upload)) {
        return false;
    }

    m_cmdAllocators[0]->Reset();
    m_cmdList->Reset(m_cmdAllocators[0].Get(), nullptr);
    m_cmdList->CopyBufferRegion(destResource, 0, upload.Get(), 0, sizeInBytes);
    const auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(
        destResource, D3D12_RESOURCE_STATE_COPY_DEST, destState);
    m_cmdList->ResourceBarrier(1, &barrier);
    m_cmdList->Close();

    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_cmdQueue->ExecuteCommandLists(1, lists);
    WaitForGpu();
    return true;
}

// DXC 编译：source（UTF-8 字节）→ entry / target（如 "VSMain" / "vs_6_0"）
ComPtr<IDxcBlob> D3D12Base::CompileShaderDxc(const void* source, SIZE_T size,
                                             const char* entry, const char* target) {
    ComPtr<IDxcUtils> utils;
    ComPtr<IDxcCompiler3> compiler;
    HRESULT hr = DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils));
    if (SUCCEEDED(hr)) {
        hr = DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler));
    }
    if (FAILED(hr)) {
        LogErrorHr("DxcCreateInstance failed (dxcompiler.dll missing?)", hr);
        return nullptr;
    }

    auto toWide = [](const char* s) {
        std::wstring w;
        const int len = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
        if (len > 0) {
            w.resize((size_t)len);
            MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), len);
            w.pop_back(); // 去掉结尾 '\0'
        }
        return w;
    };
    const std::wstring entryW  = toWide(entry);
    const std::wstring targetW = toWide(target);

    std::vector<LPCWSTR> args = { L"-E", entryW.c_str(), L"-T", targetW.c_str() };
#if defined(_DEBUG)
    // 对齐原先 fxc 的 DEBUG 选项：嵌入调试信息、关闭优化
    args.push_back(L"-Zi");
    args.push_back(L"-Qembed_debug");
    args.push_back(L"-Od");
#endif

    ComPtr<IDxcIncludeHandler> includeHandler;
    utils->CreateDefaultIncludeHandler(&includeHandler);

    DxcBuffer src = {};
    src.Ptr      = source;
    src.Size     = size;
    src.Encoding = DXC_CP_UTF8;

    ComPtr<IDxcResult> result;
    hr = compiler->Compile(&src, args.data(), (UINT32)args.size(), includeHandler.Get(),
                           IID_PPV_ARGS(&result));
    if (FAILED(hr) || !result) {
        LogErrorHr("IDxcCompiler3::Compile failed", hr);
        return nullptr;
    }

    HRESULT status = E_FAIL;
    result->GetStatus(&status);
    ComPtr<IDxcBlobUtf8> errors;
    result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr);
    if (FAILED(status)) {
        if (errors && errors->GetStringLength() > 0) {
            LogError(errors->GetStringPointer());
        } else {
            LogError("DXC compile failed");
        }
        return nullptr;
    }

    ComPtr<IDxcBlob> object;
    hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr);
    if (FAILED(hr) || !object) {
        LogErrorHr("DXC GetOutput(DXC_OUT_OBJECT) failed", hr);
        return nullptr;
    }
    return object;
}

// 运行时编译内嵌 HLSL
ComPtr<IDxcBlob> D3D12Base::CompileShader(const char* source, const char* entry, const char* target) {
    return CompileShaderDxc(source, strlen(source), entry, target);
}

// 编译 exe 同目录下的 shader 文件（由 CMake POST_BUILD 拷贝到 exe 旁）
ComPtr<IDxcBlob> D3D12Base::CompileShaderFile(const wchar_t* filename, const char* entry, const char* target) {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash) {
        *(slash + 1) = L'\0';
        wcscat_s(path, filename);
    }

    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        LogErrorW(path);
        LogError("shader file not found");
        return nullptr;
    }
    LARGE_INTEGER fileSize = {};
    GetFileSizeEx(file, &fileSize);
    std::string source((size_t)fileSize.QuadPart, '\0');
    DWORD bytesRead = 0;
    const BOOL ok = source.empty() ||
        ReadFile(file, source.data(), (DWORD)source.size(), &bytesRead, nullptr);
    CloseHandle(file);
    if (!ok) {
        LogErrorW(path);
        LogError("ReadFile (shader) failed");
        return nullptr;
    }
    return CompileShaderDxc(source.data(), source.size(), entry, target);
}

// 输出错误信息到调试器 + 弹窗
void D3D12Base::LogError(const char* msg) {
    OutputDebugStringA(msg);
    OutputDebugStringA("\n");
    // 设置环境变量 DX12_NO_MESSAGEBOX=1 时只记录不弹窗（无头调试用，弹窗会阻塞进程）
    if (getenv("DX12_NO_MESSAGEBOX") == nullptr) {
        MessageBoxA(nullptr, msg, "DX12 Error", MB_ICONERROR);
    }
}

// 带 HRESULT 的错误输出：弹窗 + 写入 exe 旁的 error.log（方便无头排查）
void D3D12Base::LogErrorHr(const char* msg, HRESULT hr) {
    char text[512];
    sprintf_s(text, "%s (hr=0x%08X)", msg, (unsigned)hr);

    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    wchar_t* slash = wcsrchr(path, L'\\');
    if (slash) {
        *(slash + 1) = L'\0';
        wcscat_s(path, L"error.log");
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"a") == 0 && f) {
            fprintf(f, "[%s]\n", text);
            fclose(f);
        }
    }
    LogError(text);
}

void D3D12Base::LogErrorW(const wchar_t* msg) {
    OutputDebugStringW(msg);
    OutputDebugStringW(L"\n");
    MessageBoxW(nullptr, msg, L"DX12 Error", MB_ICONERROR);
}
