# DrawInstanced

10×10 共 100 个三角形一次画完，每个实例位置、颜色不同（HSV 色相环渐变）。ESC 退出，窗口可缩放。

## 技术介绍：GPU 实例化（hardware instancing）

**要解决的问题**：画 N 个几何相同、属性不同的物体。朴素做法是循环 N 次 DrawCall——但每次 DrawCall 都有 CPU 端固定开销（状态校验、命令编码、提交），N 大时 CPU 先成瓶颈，GPU 却大部分时间空闲。

**实例化**的本质：把 CPU 侧的 N 次循环交给 GPU 来 loop。一次 DrawCall 带 `InstanceCount = N`，硬件把同一套几何跑 N 遍，每遍按实例下标 `SV_InstanceID`（0..N-1，由输入装配阶段自动填充，不需要进输入布局）取自己的实例数据——CPU 只需提交一次。

实例数据的两条主流路径：

1. **per-instance 顶点缓冲**：实例数据放第二个顶点缓冲，输入布局标 `D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA`，输入装配按实例步进取数。零 shader 改动，但数据必须按固定布局摆放，无法条件访问。
2. **StructuredBuffer + SV_InstanceID**（本 case 的方案）：实例数据放 GPU 缓冲（SRV），VS 里按 `gInstances[instanceId]` 随机访问。灵活性最高——可以做任意索引、条件跳过、读多少由 shader 决定，是现代引擎的主流做法；代价是每实例一次 SRV 读取。

**硬性前提**：所有实例共享同一组顶点/索引缓冲（几何相同），实例间差异全部通过 per-instance 数据表达。

## 本 case 如何使用

- **几何**：原点处 3 顶点小三角形，输入布局只有 POSITION
- **实例数据**：100 条 `{float4 offset, float4 color}`（HLSL float3 按 16 字节对齐，CPU 侧用 float4 保证布局一致）。默认堆 StructuredBuffer：上传堆拷贝 → `COPY_DEST → NON_PIXEL_SHADER_RESOURCE`，建 SRV（`StructureByteStride = sizeof(InstanceData)`）
- **VS**：`pos = input.pos + gInstances[SV_InstanceID].offset.xyz`，颜色取自实例数据；PS 原样输出
- **DrawInstanced(3, 100, 0, 0)**：一次画完；100 个实例按 10×10 网格（间距 0.22）摆放，颜色为 HSV 色相环渐变

## 使用场景

**一句话：几何相同、其他属性（变换/颜色/参数等）不同的一批物体。** 典型场景：

- **粒子系统**：几十万粒子、同一套 quad/公告板几何，位置/大小/颜色/寿命全在 per-instance 数据里
- **植被/草丛**：一棵草一实例，风动画在 VS 里按实例数据摆动
- **人群/批量物体**：路牌、路灯、石块、弹壳、建筑窗户——几何相同、变换不同的一切
- **文字渲染**：字形图集 + 每字符一实例

**不适用**：顶点数/拓扑不同的 mesh（拆多 draw 或补顶点凑齐）；实例间差异极大的场景用 ExecuteIndirect 或 Mesh Shader 更合适。
