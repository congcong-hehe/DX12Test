# MultiViewports

屏幕分成 2x2 四个 pane，每个 pane 一个相机看同一个立方体，四个 pane 的内容由**一次 draw call** 画完。四个 pane 之间留背景色缝隙。ESC 退出，窗口可缩放。

## 技术介绍：Multiple Viewports（多视口）

**要解决的问题**：把几何画到屏幕的不同区域。最直接的办法是每块区域重设一次视口、发一次 draw call——四个 pane 就是四次提交，每次都把顶点装配、顶点着色重跑一遍，CPU 也要多提交三次。

**多视口**的做法是：一次绑定最多 16 个视口，然后**让图元自己选**落到哪个区域。

```
CPU:  RSSetViewports(4, vps);          // 一次绑 4 个视口（+ 各自的剪刀矩形）
      DrawInstanced(...);              // 一次提交
VS:   o.pane = 该图元所属的视口下标;
      // 输出 SV_ViewportArrayIndex
光栅化: 这个三角形按它选中的那个视口做 NDC → 屏幕矩形的映射
```

三个关键事实：

- **视口是映射，不是裁剪**。`D3D12_VIEWPORT` 定义的是「NDC（-1..1）映射到屏幕哪个矩形、深度映射到哪一段」，本身不裁剪任何东西。裁剪是 `D3D12_RECT` 剪刀矩形（scissor）的职责——每个视口配一个剪刀矩形，两者独立设置。本 case 把剪刀比视口**内缩 3 像素**，于是四个 pane 之间露出背景色缝隙，一眼就能看出「映射」和「裁剪」是两件事。
- **选择权在图元手里**。`SV_ViewportArrayIndex` 由 VS（或 GS/DS）写出，以图元的 provoking vertex 为准，整个三角形必须取同一个值。所以是「这个三角形去哪一个区域」，不是「去哪些区域」。
- **VS 直接写需要硬件支持**。老硬件上这个语义只能从 GS 写（要额外挂一个 pass-through 几何着色器）。D3D12 用 `D3D12_FEATURE_D3D12_OPTIONS.VPAndRTArrayIndexFromAnyShaderFeedingRasterizerSupportedWithoutGSEmulation` 查询：为真表示 VS/DS 可以直接写、不需要 GS 模拟。本 case 创建时查询并明确报错，这是引擎决定走哪条路径的标准做法。

## 本 case 如何使用

- **四个 pane**：`UpdatePanes()` 按窗口尺寸切 2x2，每个 pane 一个 `D3D12_VIEWPORT`（完整象限）+ 一个内缩 3 像素的剪刀 `D3D12_RECT`，一次 `RSSetViewports(4, ...)` / `RSSetScissorRects(4, ...)` 绑完
- **几何**：立方体（6 面 x 2 三角形），**四个 pane 各存一份副本**，每个顶点带 `PANE_INDEX` 属性（R32_UINT）标明它属于哪个 pane。四个副本 = 144 个顶点，一次 `DrawInstanced(144, 1, 0, 0)`
- **相机**：四个方位绕 Y 轴均匀分布（-45°/45°/135°/225°），都看向原点；每帧按窗口比例算宽高比写进常量缓冲 `g_mvp[4]`，VS 用 `g_mvp[input.pane]` 取自己 pane 的矩阵（所以缩放窗口时四个 pane 的透视都跟着正确变化）
- **shader**：VS 里 `o.pane = input.pane` 写 `SV_ViewportArrayIndex`；颜色 = 每个 pane 一个色调（红/绿/蓝/黄）x 按面法线的固定光照，顶面永远最亮——这既好看，也让「哪个面朝向相机」可以直接从明暗读出来
- **绕序**：立方体各面的顶点序由 CPU 端统一修正（算 cross 与外法线的夹角，决定是否交换后两个顶点），保证默认 BACK 剔除下正面可见

**单 draw call 的代价**：几何要按 pane 复制（这里 4 份）。真实引擎的编辑器四视图通常反过来——每个 pane 一次 `RSSetViewports(1, ...)` + 一次 draw，因为四个视图里画的**内容本来就不同**（不同 LOD、不同可见集），复制几何没有意义。单 draw 版本适合「同一批物体要出现在多个区域」且想让 CPU 完全不管的情况。

## 使用场景

- **编辑器/查看器多视图**：Blender、Maya、UE 的四视图（顶/前/侧/透视）就是多个 pane 各一个相机。这是多视口最日常的用法
- **阴影图集**：几十盏局部光的深度图打包进一张 atlas，每盏灯一个格子。关键点在于**一个三角形通常只遮挡其中几盏灯**——图元选择语义正好「只画进相关的格子」，而不是复制到所有格子
- **画中画 / 后视镜 / 小地图**：主视图和后视镜是两个相机、两批内容，各画各的区域，一次 backbuffer 搞定，免去额外的合成 pass
- **分屏多人**：两个玩家各占一半屏幕。注意现代引擎里「同一批几何进多个视」的部分已经被 View Instancing 接管，多视口负责的是「每个输出落到哪个矩形」

**和 View Instancing 的分界**（最容易混的一对）：

| | Multiple Viewports | View Instancing |
|---|---|---|
| 语义 | 图元**选一个**区域（`SV_ViewportArrayIndex`） | 硬件把同一 draw **复制到所有视**（`SV_ViewID`） |
| 提交 | 一次 draw，几何按区域复制 | 一次 draw，几何只提交一份 |
| 适用 | 不同区域内容**不同**（编辑器四视图、阴影图集、PIP） | 同一批几何要在多处出现（VR 双目、级联阴影） |

一句话：**多视口是「图元挑一个地方去」，View Instancing 是「同一批东西复制到所有地方」**。两者底层共享同一套视口/数组切片机制——View Instancing Tier 2 就是从 `SV_ViewID` 派生 `SV_ViewportArrayIndex`。
