# ExecuteIndirect

## 技术介绍：间接绘制与 GPU 驱动渲染

**要解决的问题**：平时「画什么、画多少」是 CPU 说了算——遍历场景里的物体，看到一个就发一次 DrawCall。物体一多（几十万个），CPU 就忙不过来了：既要遍历、剔除，又要一条条编码提交命令。GPU 有几千个线程，算剔除比 CPU 快得多，还不占 CPU。让 GPU 自己决定画什么，就是 **GPU 驱动渲染（GPU-driven rendering）**。

**间接绘制**是它的基础。普通 DrawCall 的绘制参数（顶点数、实例数、起始偏移）是 CPU 调用时传进去的函数参数；间接绘制把这些参数放进一个 GPU 缓冲，CPU 只调用 `ExecuteIndirect`，告诉 GPU「去那个缓冲读 N 条命令，挨个执行」。

关键在最后一步：参数既然放在 GPU 缓冲里，GPU 不光能读，也能写。比如让 Compute Shader 给每个物体算一下可不可见，把不可见那条命令的 `InstanceCount` 改成 0，ExecuteIndirect 执行到它时自然什么都不画。这样 CPU 每帧只发一个 dispatch + 一次 ExecuteIndirect，最后画了几个它根本不知道。

几个概念：

- **命令签名（CommandSignature）**：规定一条间接命令长什么样——由哪些参数、按什么顺序拼起来，每条多少字节（本 case 是 32 字节）。GPU 就按这个长度一条条往下读。所以 CPU/CS 写命令缓冲时，结构体布局必须和签名一模一样。
- **间接参数缓冲**：装这些命令的 GPU 缓冲。CS 写它时状态是 `UNORDERED_ACCESS`，ExecuteIndirect 读它前要切到 `INDIRECT_ARGUMENT`，每帧来回切。

## 本 case 如何使用

整个流程就是四步：

1. **准备顶点数据**：CPU 先造好 10 个三角形的顶点，一个三角形占一段（每段 72 字节）。造完就不再动，全程放在显存里——后面会变的只有「命令」。
2. **填好 10 条命令**：每条命令 32 字节，内容是「去哪段顶点里画」加上「画多少」。CPU 把 10 条都填好，第 i 条指向第 i 个三角形。这一步相当于给 GPU 递一份待办清单。
3. **Compute Shader 改清单**：起 64 个线程，前 10 个一人管一个 mesh（后面直接 return）。每个线程读出自己那条命令，看这个 mesh 的深度在不在 `[3, 6]` 之间——这里深度直接拿线程号 +1 当，真实引擎会去读变换缓冲；能画就把 `InstanceCount` 设成 1，不能画就设成 0。其它内容原样写回。清单条目没变，只是看不见的几条被改成「画 0 个」。
4. **ExecuteIndirect 执行**：`ExecuteIndirect` 一次把 10 条命令都执行掉，遇到 `InstanceCount = 0` 的自然跳过。最后屏幕上只有 4 个三角形，而 CPU 从头到尾不知道是哪 4 个。

几个顺带的细节：

- CS 写命令缓冲用的是 root UAV：`SetComputeRootUnorderedAccessView` 直接传缓冲的 GPU 地址，不用建描述符堆。
- `ExecuteIndirect` 的 `pRootSignature` 传 `nullptr`，意思是沿用当前 command list 上已经绑好的根签名。
- 画的时候没有 `IASetVertexBuffers`：每条命令自己带着顶点缓冲信息，ExecuteIndirect 执行到它时会在 GPU 上自动绑好。

想看到不同的结果，改 `shader.hlsl` 里的 `kNearPlane` / `kFarPlane`。

## 使用场景

- **粒子系统**：粒子数量每帧都在变，CPU 事先不知道会活下来多少。
- **GPU 遮挡剔除**：CS 用上一帧的深度缓冲（Hi-Z）测每个物体的包围盒，看不见的就把 `InstanceCount` 清零。城市、大片植被这类大量物体的场景基本都这么做。
- **引擎的 GPU 驱动渲染**：UE5 的 Nanite 就是这套思路的工业级版本——CS 做实例剔除 + compaction + ExecuteIndirect，再加上 Mesh Shader 和虚拟几何。
- **LOD 选择**：CS 按物体在屏幕上的占比挑 LOD，往命令里写不同参数。

这是现代引擎从「CPU 提交渲染」走向「GPU 自己驱动渲染」的分水岭——CPU 渲染线程最后只剩提交命令和管交换链。
