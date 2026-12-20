# Triangle

一个红绿蓝渐变的三角形，演示 D3D12 最基础的渲染管线。ESC 退出，窗口可缩放。

## 技术介绍：D3D12 显式渲染管线

D3D12 是「显式」（explicit）图形 API，与 D3D11 最本质的区别：驱动不再替程序管理状态、内存和同步，这些全部由程序自己控制。一条渲染管线由以下组件拼成：

- **设备（ID3D12Device）**：创建一切资源的总入口
- **命令队列（CommandQueue）**：GPU 执行命令的唯一通道；CPU 提交，GPU 异步消费
- **命令分配器（CommandAllocator）+ 命令列表（CommandList）**：D3D11 里驱动自动管理命令缓冲；D3D12 里程序在 CPU 侧记录命令列表，关闭后提交队列执行。分配器管命令存储，可以复用——但必须等 GPU 执行完（围栏确认）才能重置
- **交换链（SwapChain）**：FLIP 模型双缓冲——每帧给一张后备缓冲，画完 Present 交给桌面合成器显示
- **描述符堆（DescriptorHeap）**：所有「视图」（RTV/CBV/SRV/UAV）都存描述符堆里；RTV 堆 CPU 可见即可，SRV 堆需 GPU 可见
- **根签名（RootSignature）+ PSO**：根签名定义 shader 怎么拿数据（常量/贴图/采样器的绑定布局）；PSO 把 shader + 光栅化状态 + 混合 + 深度模板打包成不可变管线对象——状态切换从 D3D11 的「多次驱动调用」变成「一次绑定」
- **资源状态转换（Barrier）**：资源处于什么状态（PRESENT / RENDER_TARGET / COPY_DEST …）由程序显式声明并转换，驱动据此安排缓存同步
- **围栏（Fence）**：CPU-GPU 同步原语——CPU 要等 GPU 执行到某处、或安全复用资源时，等围栏

每帧的固定循环：等上一帧围栏 → 重置分配器/命令列表 → 后备缓冲 PRESENT→RENDER_TARGET → 设置视口 → 绑定 RTV 并清除 → 记录绘制 → RENDER_TARGET→PRESENT → 关闭提交 → Present。

设计哲学：D3D11 每次绘制调用都有隐藏的驱动开销（状态校验、内存管理），且单线程模型限制多核提交；D3D12 把控制权交给程序，换取更高的 CPU 吞吐和可预测的显存行为——代价是程序自己保证正确性（D3D11 驱动兜底的活全没了，debug layer 是主要排查工具）。

## 本 case 如何使用

走通上面每条链路的最小用法：

- **空根签名**（`ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT`，无参数——本 case 没常量没贴图）+ 一个 PSO（VS/PS 都是直通 shader，输入布局 POSITION + COLOR）
- **3 个顶点**（左下红、上绿、右下蓝，**顺时针绕序**——D3D 默认 CW 为正面），上传堆直写，`IASetVertexBuffers` 绑定
- `DrawInstanced(3, 1, 0, 0)` 一次绘制（本 case 只画 1 个实例，但它是所有实例化方案的地基）
- 双缓冲 + 围栏逐帧等待；后备缓冲每帧 PRESENT ↔ RENDER_TARGET 两次 barrier
- shader 用 `D3DCompileFromFile` 运行时编译，改 shader 无需重编译 C++

关键 API 一览：`D3D12CreateDevice` / `CreateCommandQueue` / `CreateSwapChainForHwnd` / `CreateDescriptorHeap(RTV)` / `D3D12SerializeRootSignature` / `CreateGraphicsPipelineState` / `ClearRenderTargetView` / `DrawInstanced` / `CreateFence` + `SetEventOnCompletion`

## 使用场景

这套管线是**所有** D3D12 程序的骨架——任何 D3D12 游戏/引擎（UE、Unity 的 D3D12 后端、Forza/Frostbite 等）每帧都在跑同一个循环，只是每个环节被放大：命令列表按 pass/线程拆分并行录制、描述符堆几万个视图、围栏管理图形/计算/拷贝多队列间依赖、barrier 按 subresource 精确转换。学习 D3D12 的惯例就是从画三角形开始——目的不是画三角形，是验证这条链路每一环都通了。
