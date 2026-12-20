# DX12Test

用来测试 DX12 的各种 API：写小的测试程序，搞清楚 API 的用法、适用场景，并探索 GPU 的底层实现。

## Build

依赖 VS 2022（C++ 桌面开发）+ Windows SDK（本机 10.0.22000），第三方头文件走 submodule：

```bash
git clone --recursive git@github.com:congcong-hehe/DX12test.git
# 已 clone 过但没带 --recursive：
git submodule update --init --recursive

cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Debug
```

- 只编某个 case：`cmake --build build --config Debug --target MultiViewports`（target 名见 `CMakeLists.txt` 末尾的 `dx12_test_case(...)`）
- exe 和 shader 都在 `build/Debug/`
- 改 shader 不用重编 C++（运行时加载），但需重新 build 一次把 shader 拷到 exe 旁

## Test

回归测试：运行每个 case 渲染 2 帧并截图，与 `tests/golden/<Case>.png` 逐像素比对（RGB 容差 2/255）：

```powershell
powershell.exe -ExecutionPolicy Bypass -File tests/run_regression.ps1
powershell.exe -ExecutionPolicy Bypass -File tests/run_regression.ps1 -Config Release
powershell.exe -ExecutionPolicy Bypass -File tests/run_regression.ps1 -UpdateGolden  # 重新生成 golden
```

每个 exe 支持 `--frames N`（渲染 N 帧后退出）和 `--screenshot <png>`（保存最后一帧）。

## Plan

**Front end**
- [x] [Triangle](src/triangle) — 最小绘制流程
- [x] [DrawInstanced](src/draw_instanced) — 硬件实例化（StructuredBuffer + SV_InstanceID）
- [x] [ExecuteIndirect](src/execute_indirect) — 间接绘制 + Compute Shader 剔除
- [ ] Index buffer
- [ ] Bundle
- [ ] Predication
- [ ] Render passes
- [ ] Multi-thread
- [ ] Swapchain tearing / HDR

**Geometry**
- [x] Tessellation
  - [x] [BezierSurface](src/tess_bezier_surface) — 双三次贝塞尔曲面细分
- [ ] Geometry Shader
- [ ] Stream out
- [ ] Mesh Shader
  - [ ] MS only
  - [ ] AS + MS

**Fragment / Rasterization**
- [x] [MultiViewports](src/multi_viewports) — 一次 draw call 画 2×2 多视口
- [ ] Depth / stencil
- [ ] Blend / alpha blending
- [ ] Render to texture / MRT
- [ ] MSAA
- [ ] Variable rate shading
- [ ] Rasterizer ordered views
- [ ] Conservative rasterization

**Compute**
- [ ] Compute Shader
- [ ] Wave intrinsics
- [ ] Work Graphs

**Resource**
- [ ] Root signature（root constants / root descriptor / static sampler）
- [ ] Descriptor heap / bindless（SM6.6 dynamic resources）
- [ ] Texture & sampler（2D / mipmap / filtering）
- [ ] Cubemap / texture array / 3D texture
- [ ] Readback buffer（GPU → CPU）
- [ ] Placed / aliased resources
- [ ] Sparse / tiled resources
- [ ] Sampler feedback

**Ray tracing**
- [ ] Ray tracing

**同步**
- [ ] Barrier
- [ ] Enhanced barrier
- [ ] Multi-queue（async compute / copy queue）

**Debug / Query**
- [ ] Occlusion query
- [ ] Timestamp query
- [ ] Pipeline statistics query
- [ ] Debug layer / DRED
- [ ] PIX markers
