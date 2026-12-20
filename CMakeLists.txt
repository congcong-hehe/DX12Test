cmake_minimum_required(VERSION 3.20)

project(DX12Test LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- 公共基础库：设备/交换链/命令对象/窗口循环 ----
add_library(Dx12Base
    src/common/dx12_base.cpp
    src/common/dx12_base.h
)

target_compile_definitions(Dx12Base PRIVATE UNICODE _UNICODE)

# d3dx12.h 等头文件：Windows SDK 不再自带，由 git submodule 提供
# 注意：DirectX-Headers 需切换到 v1.0 tag（与 Windows SDK 10.0.22000 兼容）
target_include_directories(Dx12Base
    PUBLIC third_party/DirectX-Headers/include
    PUBLIC src/common
)

if(MSVC)
    # 源码为 UTF-8（无 BOM），中文系统默认 GBK 代码页，必须显式指定
    target_compile_options(Dx12Base PUBLIC /W4 /utf-8)
endif()

target_link_libraries(Dx12Base PUBLIC d3d12 dxgi d3dcompiler dxguid)

# ---- 各 API 测试 case ----
# 约定：src/<name>/main.cpp + shader.hlsl + README.md，shader 由 CMake 拷到 exe 旁，
# 运行时 D3DCompileFromFile 加载（改 shader 无需重编译）
function(dx12_test_case NAME DIR)
    add_executable(${NAME} WIN32 src/${DIR}/main.cpp)
    target_link_libraries(${NAME} PRIVATE Dx12Base)
    # 多个 case 同目录输出，shader 按 target 命名避免互相覆盖
    add_custom_command(TARGET ${NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/src/${DIR}/shader.hlsl
            $<TARGET_FILE_DIR:${NAME}>/${NAME}.hlsl)
endfunction()

dx12_test_case(Triangle triangle)
dx12_test_case(DrawInstanced draw_instanced)
dx12_test_case(ExecuteIndirect execute_indirect)
dx12_test_case(tess_bezier_surface tess_bezier_surface)
dx12_test_case(MultiViewports multi_viewports)
