# ExecuteIndirect

10 个 mesh 深度不同（z = 1..10），Compute Shader 做近/远平面剔除（深度在 [3,6] 内存活，剩 4 个），Graphics 一次 `ExecuteIndirect` 执行 10 条命令——CPU 不知道最终画了几个。ESC 退出。

## 技术介绍：间接绘制与 GPU 驱动渲染

**要解决的问题**：传统管线里「画什么、画多少」由 CPU 决定——程序遍历场景物体，对每个可见物体发一条 DrawCall。场景复杂到几十万物体时，两个 CPU 端开销成为瓶颈：①遍历 + 剔除本身；②每条 DrawCall 的命令编码与提交。而 GPU 有几千个并行线程，算剔除更快、又不占 CPU——把「决定画什么」从 CPU 搬到 GPU，就是 **GPU 驱动渲染（GPU-driven rendering，GDR）**。

**间接绘制**是 GDR 的机制基础：绘制参数（顶点数、实例数、起始偏移）不再是 CPU 调用时的函数参数，而是放在一个 GPU 缓冲里；`ExecuteIndirect` 告诉 GPU「去那个缓冲读 N 条命令，照单执行」。参数既然能被 GPU 读，也就能被 GPU 写——比如 CS 对每个物体算一遍可见性，把不可见物体的 `InstanceCount` 清零，ExecuteIndirect 执行时自然跳过。整个过程 CPU 每帧只提交一个 dispatch + 一次 ExecuteIndirect，完全不知道结果。

关键概念：

- **命令签名（CommandSignature）**：定义「一条间接命令长什么样」——由哪些参数、按什么顺序组成（如 `[VERTEX_BUFFER_VIEW, DRAW]`、`[CONSTANT_BUFFER_VIEW, DRAW_INDEXED]`、`[DISPATCH]`…）。命令缓冲每条 32 字节，布局与签名一一对应——**命令缓冲的布局设计就是命令签名的布局设计**
- **间接参数缓冲**：命令数据存这里。ExecuteIndirect 前处于 `INDIRECT_ARGUMENT` 状态，被 CS 写时是 `UNORDERED_ACCESS`，两者每帧转换
- **命令内嵌 VBV/IBV 参数**：ExecuteIndirect 执行每条命令时**在 GPU 上自动绑定**这条命令自带的顶点/索引缓冲视图再 DRAW——一条 ExecuteIndirect 可以画顶点缓冲各不相同的物体；如果所有命令共享同一批 VB，用 `IASetVertexBuffers` 预绑 + `StartVertexLocation` 偏移更省（每条命令少 16 字节）
- **进阶模式**（本 case 未做）：CS 把存活物体紧凑打包（compaction），`ExecuteIndirect` 的 MaxCommandCount 用 counter 缓冲取实际数量

## 本 case 如何使用

- **顶点流**：CPU 预生成的静态数据，按 mesh 切区段（每区段 72 字节；颜色是顶点属性，固定调色板只用于区分 mesh），全程 `VERTEX_AND_CONSTANT_BUFFER` 不转换——顶点不动，动的只有命令参数
- **命令签名**：`[VERTEX_BUFFER_VIEW, DRAW]` 32 字节/条；CPU 填充模板（每条命令的 VBV 指向该 mesh 的顶点区段）
- **CS**（每线程一个 mesh）：读模板 → 深度测试（`z ∈ [3, 6]`？）→ 写回 `InstanceCount`（可见 1 / 剔除 0），VBV 原样不动。深度从 `dtid.x` 推算——真实引擎里从 mesh 的变换缓冲读取，剔除测试换成 6 个平面对 8 个顶点（视锥）
- **root UAV 绑定**：CS 写命令缓冲用 root UAV（`SetComputeRootUnorderedAccessView` 传资源 GPU 地址，不需要描述符堆）
- **Graphics**：`ExecuteIndirect(maxCount = 10)` 一次执行

可调参数：改 `shader.hlsl` 里的 `kNearPlane`/`kFarPlane` 看不同剔除结果。

## 使用场景

- **粒子系统**：粒子数每帧增减，CPU 不知道活了多少
- **GPU 遮挡剔除**：CS 用上一帧 Hi-Z 深度缓冲测每个 mesh 的包围盒，不可见清零——大批量物体场景（城市、植被）的标准做法
- **引擎的 GDR 架构**：UE5 Nanite 就是「CS 实例剔除 + compaction + ExecuteIndirect」的工业化版本（再加上 Mesh Shader 和虚拟几何）
- **LOD 选择**：CS 按屏幕占比给每个物体选 LOD 级，写不同的间接命令
- **Shadow pass / 深度 pre-pass**：一次 ExecuteIndirect 画一批异构物体

这是现代引擎从「CPU 提交渲染」走向「GPU 自驱动渲染」的分水岭技术——CPU 侧渲染线程最终只剩提交和交换链管理。
