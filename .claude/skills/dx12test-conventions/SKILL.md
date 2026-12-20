---
name: dx12test-conventions
description: DX12Test 仓库的开发约定：新增/修改 DX12 case 的结构、README 三段式、CMake 注册、shader 注释、构建命令，以及改完不要自动 commit/push。在本仓库做任何代码或文档任务时使用。
---

# DX12Test 仓库约定

DX12Test 用来写小的 DX12 测试程序，搞清楚 API 用法、适用场景和 GPU 底层实现。

## case 代码

- 每个 case 一个目录 `src/<name>/`，包含 `main.cpp` + `shader.hlsl` + `README.md`。
- `main.cpp` 定义继承 `D3D12Base`（`src/common/dx12_base.h`）的类，实现 `CreateContent()` / `RecordContent(cmdList)` / 按需 `OnResizeContent(w,h)`；公共流程（设备/交换链/命令对象/围栏/消息循环）都在基类里，不要重复实现。
  - 常用 helper：`CompileShaderFile`（运行时从 exe 旁加载 hlsl）、`CreateUploadBuffer`、`UploadBufferData`、`RtvHandle`、`LogError`。
- 在 `CMakeLists.txt` 末尾加一行 `dx12_test_case(TargetName dir_name)` 注册；shader 由 POST_BUILD 按 target 名拷成 `<TargetName>.hlsl`，所以代码里 `CompileShaderFile(L"<TargetName>.hlsl", ...)` 的文件名要和 target 对上。
- **代码尽量简单**：只保留展示该 API 核心使用场景的最小链路，砍掉与主题无关的花活（旋转动画、花哨配色、多 pass 等）。拿不准时问「这个 API 的核心使用场景是什么」。效果上的花活可以写进 README 而不写进代码。
- `shader.hlsl` 的注释用英文（fxc 对无 BOM UTF-8 中文注释不友好）；C++ 源码是 UTF-8，MSVC 已加 `/utf-8`。
- 改 shader 不需重编 C++（运行时加载），但需重新 build 一次把 shader 拷到 exe 旁。

## README 结构

每个 case 的 README 统一用三段式（开头可保留一句话效果描述）：

1. **技术介绍**：这个技术本身——解决什么问题、机制原理、关键概念（要详细）。
2. **本 case 如何使用**：这个 case 怎么落地——数据布局、关键 API、shader 逻辑。说人话，少堆术语。
3. **使用场景**：现实中哪些场景用、为什么选它、不适用情况；开头用一句话概括适用条件。

语言风格：中文、简洁、说人话，短句优先。

## 改动后的行为

- 修改完只向用户汇报改了什么；**不要自动 commit/push**，等用户明确说「push」「提交下」再操作。
- 跑构建验证：`cmake -S . -B build -G "Visual Studio 17 2022" -A x64` 然后 `cmake --build build --config Debug [--target <TargetName>]`，产物在 `build/Debug/`。

## 环境要点

- 依赖 VS 2022（C++ 桌面开发）+ Windows SDK 10.0.22000。
- `third_party/DirectX-Headers` 是 git submodule，**锁在 v1.0**（与 SDK 10.0.22000 兼容）；clone 需要 `--recursive`。
