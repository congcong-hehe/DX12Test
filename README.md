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

## Plan

- [x] [Triangle](src/triangle) — 最小绘制流程
- [x] [DrawInstanced](src/draw_instanced) — 硬件实例化（StructuredBuffer + SV_InstanceID）
- [x] [ExecuteIndirect](src/execute_indirect) — 间接绘制 + Compute Shader 剔除
- [x] Tessellation
  - [x] [BezierSurface](src/tess_bezier_surface) — 双三次贝塞尔曲面细分
- [x] [MultiViewports](src/multi_viewports) — 一次 draw call 画 2×2 多视口

**管线与绑定**
- [ ] Index buffer
- [ ] Depth / stencil
- [ ] Blend / alpha blending
- [ ] Render to texture / MRT
- [ ] MSAA
- [ ] Root signature（root constants / root descriptor / static sampler）
- [ ] Descriptor heap / bindless（SM6.6 dynamic resources）
- [ ] Geometry Shader
- [ ] Stream out
- [ ] Mesh Shader
  - [ ] MS only
  - [ ] AS + MS
- [ ] Ray tracing
- [ ] Work Graphs
- [ ] Bundle

**资源与纹理**
- [ ] Texture & sampler（2D / mipmap / filtering）
- [ ] Cubemap / texture array / 3D texture
- [ ] Readback buffer（GPU → CPU）
- [ ] Placed / aliased resources
- [ ] Sparse / tiled resources

**计算与同步**
- [ ] Compute Shader
- [ ] Predication
- [ ] Wave intrinsics
- [ ] Multi-thread
- [ ] Multi-queue（async compute / copy queue）
- [ ] Barrier
- [ ] Enhanced barrier

**光栅与高级特性**
- [ ] Render passes
- [ ] Variable rate shading
- [ ] Sampler feedback
- [ ] Rasterizer ordered views
- [ ] Conservative rasterization
- [ ] Swapchain tearing / HDR

**查询与调试**
- [ ] Occlusion query
- [ ] Timestamp query
- [ ] Pipeline statistics query
- [ ] Debug layer / DRED
- [ ] PIX markers
