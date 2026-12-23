# third_party 依赖说明

本目录用于放置构建 `SvenDivision.dll` 所需的第三方源码（已被 `.gitignore` 忽略，或后续按需转为 git submodule）。

## 必需依赖（Phase 1 接入）

| 库 | 推荐版本 | 用途 | 获取方式 |
|---|---|---|---|
| **RmlUi** | `6.x`（如 `6.1+` / `6.3`） | HTML/CSS 驱动的客户端 UI 引擎（支持 CSS 3D 透视、动画、Flexbox） | `git clone --depth 1 --branch 6.1 https://github.com/mikke89/RmlUi.git third_party/RmlUi` |
| **FreeType** | `2.13+` | RmlUi 字体光栅化引擎（中文字形动态渲染、HiDPI 清晰抗锯齿） | `git clone --depth 1 --branch VER-2-13-3 https://gitlab.freedesktop.org/freetype/freetype.git third_party/freetype` |

## 可选轻量依赖

| 库 | 用途 | 说明 |
|---|---|---|
| **glad** | OpenGL 3.3+ Core 函数加载 | 仅在无 `Renderer.dll` 的 GL Fallback 后端或自定义准心 Shader 时需要 |
| **glm** | 3D 透视矩阵 / 向量数学 | 纯头文件，用于世界投影与视角惯性计算 |
| **stb_image** | 单头文件 PNG/TGA 纹理加载 | 用于 RmlUi `LoadTexture` 加载本地图标/扫描线纹理 |
