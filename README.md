<p align="center">
  <img src="assets/hero.svg" width="880" alt="SChat banner">
</p>

<br>

<p align="center">
  <img src="assets/badge-version.svg" alt="version 1.1.0">
  <img src="assets/badge-cpp.svg" alt="C++ 17">
  <img src="assets/badge-cmake.svg" alt="build CMake">
  <img src="assets/badge-sqlite.svg" alt="database SQLite">
  <img src="assets/badge-windows.svg" alt="platform Windows">
  <img src="assets/badge-license.svg" alt="license Apache-2.0">
</p>

<br>

**SChat** 是一款极轻量的局域网聊天室：服务端由 C++ 编写，前端为原生 HTML / JavaScript。

编译产物只有一个 `schat.exe`（约 1.8 MB，已内嵌全部网页资源），运行时自动生成 `data` 文件夹存放聊天记录、公告与配置，无需安装数据库或外部依赖，双击即可快速开服。

**项目地址：** [https://github.com/wanyyq/SChat-](https://github.com/wanyyq/SChat-)

---

## 核心亮点

|                                          | 亮点        | 说明                                              |
| ---------------------------------------- | --------- | ----------------------------------------------- |
| <img src="assets/check.svg" alt="check"> | 单文件分发     | 仅 `schat.exe` 加运行时生成的 `data/`，零依赖、零安装           |
| <img src="assets/check.svg" alt="check"> | 实时聊天      | WebSocket 推送，图文混合消息、@ 提及、在线列表实时同步               |
| <img src="assets/check.svg" alt="check"> | 内置 SQLite | 按天拆分聊天记录库，保留 7 天自动清理；公告长期保存                     |
| <img src="assets/check.svg" alt="check"> | 文件传输      | 图片 ≤ 10 MB（保留 7 天），大文件 ≤ 512 MB（保留 5 天），带进度条与取消 |
| <img src="assets/check.svg" alt="check"> | 安全加固      | 严格响应头、防注入与路径穿越、消息限速、上传并发限制                      |
| <img src="assets/check.svg" alt="check"> | 秒级部署      | 双击运行即开即用，浏览器访问，无需注册账号                           |

<br>

<p align="center">
  <img src="assets/divider.svg" alt="">
</p>

## 快速开始

### 直接运行

1. 下载 `schat.exe`（或自行编译，见下文）
2. 双击运行，首次启动会自动创建 `data` 文件夹
3. 在浏览器打开 `http://127.0.0.1:8080`（默认端口 8080）
4. 局域网内其他电脑访问 `http://<服务器IP>:8080`（启动时控制台会输出本机可用地址）

> **提示：** 若服务器部署在有防火墙的机器上，请放行对应 TCP 端口。

### 服主（管理员）

- 登录时昵称输入 `admin`，密码为 `data\.env` 中 `PASSWORD` 的值（默认 `admins`）
- 管理员权限：删除任意用户的公告；普通用户只能修改 / 删除自己的公告

> **安全建议：** 首次运行后立即修改 `data\.env` 中的默认密码，并妥善保管。

### 服务器终端命令

启动服务器后，在运行服务器的黑色控制台窗口中即可输入以下命令管理服务器：

| 命令           | 说明                                         |
| ------------ | ------------------------------------------ |
| `help`       | 显示全部命令帮助                                   |
| `online`     | 查看当前在线人数                                   |
| `list`       | 列出当前在线用户                                   |
| `say <内容>`   | 向所有用户发送系统提示                                |
| `delete <a>` | 清除 a 天以前的聊天记录（a = 0..4，a = 0 清除全部并自动重启服务器） |
| `copyright`  | 查看版本与版权信息                                  |

<br>

<p align="center">
  <img src="assets/divider.svg" alt="">
</p>

## 功能一览

| 功能     | 说明                                                    |
| ------ | ----------------------------------------------------- |
| 免注册登录  | 输入昵称即可加入，顶栏显示 `SChat - <昵称>`                          |
| 实时聊天   | WebSocket 推送，进群 / 离群系统提示                              |
| @ 提及   | 消息中 `@昵称` 提醒在线成员，被提及者看到高亮样式                           |
| 图文混排   | 文本与图片以块（block）形式组合在同一条消息中                             |
| 图片上传   | png / jpg / jpeg / webp / gif / ico，单张 ≤ 10 MB，保留 7 天 |
| 文件上传   | 压缩包 / 可执行 / Office 文档 / 音视频等主流格式，单个 ≤ 512 MB，保留 5 天   |
| 上传进度   | 底部显示 `xxx 文件上传中,请不要关闭软件 \| xx MB/xx MB \| xxx%`，可随时取消 |
| 公告系统   | 任何人可发布公告；作者可修改 / 删除自己的公告，服主可管理所有公告，公告不自动删除            |
| 历史记录   | 登录自动加载最近 50 条消息；聊天记录按天归档，保留 7 天                       |
| 主题与提示音 | 深色 / 浅色主题切换、新消息提示音、移动端响应式布局                           |

<br>

<p align="center">
  <img src="assets/divider.svg" alt="">
</p>

## 数据目录（data/）

| 路径                   | 说明                                       |
| -------------------- | ---------------------------------------- |
| `setting.json`       | 服务器配置：`name`（服务器名称）、`port`（监听端口），修改后重启生效 |
| `.env`               | 服主密码，格式 `PASSWORD="..."`                 |
| `chat/YYYY-MM-DD.db` | 每日聊天记录（SQLite），保留 7 天，过期自动清理             |
| `files/YYYY-MM-DD/`  | 上传的文件（图片保留 7 天，其他文件保留 5 天）               |
| `announcements.db`   | 公告记录（SQLite），不自动删除                       |
| `files.db`           | 文件索引（SQLite）                             |
| `tmp/`               | 上传临时文件，超时自动清理                            |
| `说明.txt`             | 首次启动自动生成的使用说明                            |

> **自动清理规则：** 聊天记录保留 7 天、上传图片保留 7 天、其他文件保留 5 天、临时文件超时清除；公告与配置文件长期保留。

<br>

<p align="center">
  <img src="assets/divider.svg" alt="">
</p>

## 从源码构建

### 依赖

- CMake 3.16 及以上
- 编译器二选一：
  - MinGW-w64（g++，需支持 C++17）
  - MSVC（Visual Studio）

### 方式一：一键脚本（推荐）

项目根目录提供了 `auto.bat`，双击或命令行运行即可：

```bat
auto.bat
```

脚本会自动把源码复制到临时目录（避开中文路径编译问题）、配置并编译 CMake 工程，最终输出到 `release\schat.exe`，并打印文件大小。

### 方式二：手动 CMake

```bat
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
```

编译完成后，`schat.exe` 会被自动复制到项目根目录（见 `CMakeLists.txt` 的 POST_BUILD 步骤）。

> **提示：** 若项目路径包含中文，建议参照 `auto.bat` 的做法，先复制到纯英文临时目录再编译。

### 构建产物说明

| 目标             | 说明                                 |
| -------------- | ---------------------------------- |
| `embed_tool`   | 资源嵌入工具，把 `page/` 下的网页资源转换为 C++ 源文件 |
| `schat_res`    | 内嵌网页资源的静态库                         |
| `schat_sqlite` | 裁剪过的 SQLite 静态库                    |
| `schat`        | 最终服务端程序                            |

## 目录结构

```
SChat/
├── CMakeLists.txt          # CMake 构建脚本
├── auto.bat                # Windows 一键编译脚本
├── assets/                 # README 内嵌 SVG 图片素材
├── src/                    # 服务端源码 (C++17)
│   ├── main.cpp            # 程序入口
│   ├── app.cpp / app.h     # HTTP/WebSocket 服务、API、会话管理
│   ├── db.cpp / db.h       # SQLite 数据层（聊天记录/公告/文件索引）
│   ├── net.cpp / net.h     # 网络 socket 封装
│   ├── util.cpp / util.h   # 工具函数（编码、随机、时间等）
│   └── json.cpp / json.h   # 轻量 JSON 解析与序列化
├── page/                   # 前端资源（编译时嵌入 exe）
│   ├── index.html          # 单页应用
│   ├── app.js              # 前端逻辑
│   ├── style.css
│   ├── sound.mp3           # 消息提示音
│   └── resources/          # Tailwind / Lucide / GSAP / 字体（本地化）
├── third_party/sqlite/     # SQLite 官方 amalgamation 源码
├── tools/embed.cpp         # 资源嵌入工具
├── data/                   # 运行时数据（首次启动自动生成，不入库）
├── build/                  # CMake 构建目录（不入库）
└── release/                # auto.bat 输出目录（不入库）
```

## 安全设计

- 所有动态响应带严格响应头：`Content-Security-Policy`、`X-Content-Type-Options: nosniff`、`Referrer-Policy: no-referrer`、`X-Frame-Options: SAMEORIGIN`
- 登录凭证使用随机会话令牌，通过 `HttpOnly` + `SameSite=Strict` Cookie 下发
- 输入防护：昵称 / 公告 / 消息均做 UTF-8 校验、控制字符剔除、长度限制；消息以结构化 blocks 形式解析，杜绝 HTML / SQL 注入
- 上传防护：扩展名白名单校验、文件大小上限校验、随机文件名 + 独立 `tmp/` 临时目录，落盘前完成全部校验
- 下载防护：严格校验文件路径格式（`files/YYYY-MM-DD/<32位hex>.<ext>`），防止路径穿越
- 限流：每条消息发送间隔与频率受限（约 5 条 / 3 秒）；每用户同时上传任务不超过 2 个
- 会话隔离：同一昵称重复登录会顶掉旧连接；过期会话自动回收

<br>

<p align="center">
  <img src="assets/divider.svg" alt="">
</p>

## 常见问题

**修改服务器名称或端口？**

编辑 `data\setting.json` 中的 `name` 和 `port`，保存后重启服务。

**忘记服主密码？**

编辑 `data\.env`，把 `PASSWORD` 改为新值，重启服务。

**编译出的 exe 体积是多少？**

当前版本 `schat.exe` 约 1.8 MB。

**系统要求？**

Windows（使用 WinSock2 API），暂无跨平台支持。

## 技术栈

- 后端：C++17，原生 WinSock2（线程 + 临界区并发模型），自研轻量 JSON 解析器
- 数据库：SQLite（amalgamation 单文件，随仓库内置）
- 前端：原生 HTML5 + JavaScript，Tailwind CSS v4（浏览器版）、Lucide 图标、GSAP 动画，全部本地化内嵌，无外部 CDN
- 构建：CMake（MinGW Makefiles / MSVC）

## 许可证

本项目使用 [Apache License 2.0](LICENSE)。

*:在本软件和文档标有"Copyright@Wangyq"中的"Wangyq"指本作者的网名, 本作者唯一的Github账号叫做wanyyq。

<br>

<p align="center">
  <img src="assets/footer.svg" width="880" alt="SChat footer">
</p>
