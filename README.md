# SmartMonitor · Qt 6 智能监控与本地视频分析系统

![Platform](https://img.shields.io/badge/Platform-Windows%20x64-0078D6)
![C++](https://img.shields.io/badge/C%2B%2B-17-00599C)
![Qt](https://img.shields.io/badge/Qt-6.11%20(MinGW)-41CD52)
![OpenCV](https://img.shields.io/badge/OpenCV-4.14-5C3EE8)
![AI](https://img.shields.io/badge/AI-YOLOv8%20%7C%20ONNX%20Runtime%20DirectML-FF6F00)

**SmartMonitor** 是一款基于 **Qt 6、C++17、OpenCV 与 YOLOv8** 构建的 Windows 桌面智能视频监控系统，集成了**四路实时监控、人形智能检测、事件驱动录像、独立本地视频批量分析、媒体检索回放、审计日志与自动化运维**能力。

系统默认使用 CPU 推理以保证最大兼容性，并支持在运行中一键热切换至 **ONNX Runtime DirectML GPU 加速**（不可用时自动降级回 CPU 并给出明确原因）。同时提供**免配置 SQLite 便携版**与 **MySQL 开发部署版**两种运行模式。

---

## 目录

- [核心功能](#核心功能)
- [系统架构](#系统架构)
- [快速上手：免配置发布包](#快速上手免配置发布包)
- [源码构建与开发环境](#源码构建与开发环境)
- [数据库与配置说明](#数据库与配置说明)
- [命令行参数与环境变量](#命令行参数与环境变量)
- [检测模型与 GPU 加速](#检测模型与-gpu-加速)
- [目录结构](#目录结构)
- [测试、验证与打包发布](#测试验证与打包发布)
- [当前边界与常见问题](#当前边界与常见问题)
- [文档导航与第三方许可](#文档导航与第三方许可)

---

## 核心功能

| 模块 | 功能说明 |
| --- | --- |
| **账户与会话安全** | 支持账号注册、登录、图形验证码校验与操作权限控制；后台采集、录像与检测独立于登录状态运行，退出登录仅清空界面显示，不中断后台监控 |
| **四路实时监控** | 支持四路通道独立配置（摄像头编号或本地视频源）、单画面 / 四宫格切换、单通道手动启停与实时状态提示 |
| **YOLOv8 人形检测** | 适配标准 COCO YOLOv8 ONNX 模型（第 0 类 `person` + NMS 后处理），可配置置信度阈值，支持监控页运行中 **CPU / GPU（DirectML）热切换** |
| **摄像头事件录像** | 普通分段录像 + 人形事件独立录像（目标时长约 60 秒）+ 事件关键帧抓拍；优先使用 OpenH264 编码，缺失时自动回退至 MPEG-4 (`mp4v`) |
| **独立本地视频分析** | 支持多批本地视频导入、持久化任务队列、暂停/继续/取消/失败重试与重启恢复；按内容与模型版本复用历史结果，输出去重事件截图并支持一键定位原视频回放，与实时检测共享推理负载预算 |
| **回放与图片管理** | 支持按时间、通道、来源多条件检索特征图片，内置缩放/拖拽图片浏览器；支持录像列表查询、播放/暂停/进度控制以及图片—事件—录像联动定位 |
| **审计日志与运维** | 统一记录操作日志、异常事件日志与视频分析日志（支持脱敏分页导出）；支持手动/每日自动数据库备份；已封口媒体入库失败后自动写入待恢复清单并定时重试 |
| **本程序资源监测** | 基于 Windows PDH / PSAPI 独立线程采样，每秒更新本进程 CPU、GPU 与内存占用百分比（不创建子进程，不可用指标显示 `—`） |

> 程序为单进程桌面应用，后台任务随进程生命周期存在；关闭整个程序会自动停止后台任务并封口录像（当前不包含独立 Windows 服务）。

---

## 系统架构

系统采用 **MVC + Service / Controller / Worker** 分层设计：UI 层仅负责展示与交互，核心采集、检测、录像、存储与分析任务全部下沉至独立工作线程，避免阻塞主界面事件循环。

```mermaid
flowchart LR
    subgraph UI["界面层 (view/)"]
        Login["LoginWidget<br/>登录 / 注册"]
        Main["MainWidget<br/>导航与会话调度"]
        Pages["MonitorPage / PlaybackPage<br/>ImagePage / OperationLogPage<br/>SettingsPage / AnalysisPage"]
    end

    subgraph Ctrl["协调层 (manager/ & service/)"]
        WM["WindowManager"]
        MC["MonitoringController<br/>通道采集 / 检测 / 录像协调"]
        Maint["MaintenanceController<br/>备份与异常媒体恢复"]
        AS["AnalysisService<br/>本地视频任务队列与预算"]
    end

    subgraph Worker["工作线程层 (service/)"]
        MT["MonitorTask<br/>实时采集"]
        DW["DetectionWorker<br/>YOLOv8 CPU / DirectML"]
        RT["RecordTask<br/>分段与事件录像"]
        SW["StorageWorker<br/>异步入库"]
        AW["AnalysisWorker / SourceAnalysisWorker<br/>离线视频分析"]
        RM["ResourceMonitor<br/>PDH / PSAPI 指标采样"]
    end

    subgraph Data["数据与存储层 (model/ & util/)"]
        DB[("SQLite (便携版)<br/>或 MySQL 5.7 (开发版)")]
        Idx[("analysis.sqlite<br/>source-index.sqlite")]
        FS["本地媒体与待恢复清单<br/>records/ · images/ · pending-media/"]
    end

    WM --> Login
    WM --> Main
    Main --> Pages
    Main --> MC
    Main --> Maint
    Main --> AS
    MC --> MT & DW & RT & SW & RM
    AS --> AW
    SW --> DB
    Maint --> DB & FS
    RT --> FS
    AW --> Idx & FS
```

---

## 快速上手：免配置发布包

如果你获取的是作者发布的 **Windows x64 免配置 Release ZIP**，无需安装 Qt、OpenCV、MySQL、Python 或 CUDA：

1. 将 ZIP **完整解压**到可读写目录（不要在压缩包内直接运行）。
2. 保持程序目录结构完整（包括 `SmartMonitor.exe`、`portable.ini`、`models/`、`gpu/`、Qt 插件及 DLL）。
3. 双击启动 **`SmartMonitor.exe`**，首次使用点击“注册账号”创建管理员账户并登录（账号 6–10 位字母/数字/下划线，密码 6–8 位非空白字符）。
4. 在设置页确认摄像头编号或本地测试视频、录像/图片目录及检测模型（默认已配置摄像头 `0` 与随包 `models/yolov8n.onnx`）。
5. 进入监控页查看画面；如需硬件加速，可在监控页勾选 **“优先 GPU 加速”** 并留意状态栏中的实际后端或回退提示。

**便携版数据存储**：
- 免配置版使用 **SQLite**，首次启动自动建表，同一 Windows 用户默认单实例运行。
- 用户数据默认保存在 `%LOCALAPPDATA%/QtProjects/SmartMonitorPortable/`（含 `smart-monitor.sqlite`、`records/`、`images/`、`file-index/`、`video-analysis/`、`backups/`），可通过环境变量 `SMART_MONITOR_PORTABLE_DATA_DIR` 指定独立路径。
- 升级替换程序目录不会清空用户数据；完整迁移前请退出程序并备份整个数据目录及原视频文件。

> 注意：GitHub 直接下载的源码 ZIP 不包含编译产物、运行库和 ONNX 模型文件；从源码运行请按下方开发环境步骤编译。

---

## 源码构建与开发环境

工程使用 **qmake** 构建，主工程入口为 **`SmartMonitor.pro`**（业务模块清单为 `modules.pri`，OpenCV 路径配置为 `opencv_config.pri`），构建产物为 **`SmartMonitor.exe`**。

### 环境依赖

| 依赖项 | 推荐版本 / 说明 |
| --- | --- |
| 操作系统 | Windows 10 / 11 x64 |
| C++ 标准 | C++17 |
| Qt | Qt 6.11.2（MinGW 64 位），模块：`core`、`network`、`gui`、`widgets`、`multimedia`、`multimediawidgets`、`sql` |
| 编译器 | MinGW 13.1 (64-bit) |
| OpenCV | OpenCV 4.14（需与 Qt 匹配的 MinGW 64 位构建，**不可混用 MSVC 版库**） |
| 工具链 | `qmake`、`mingw32-make`、PowerShell 7、Git |
| 数据库 | SQLite（默认便携模式 / 自动测试）；MySQL 5.7（开发模式，需 `qsqlmysql.dll` 与 `libmysql.dll`） |
| GPU 加速（可选） | ONNX Runtime DirectML（通过 `./scripts/setup-gpu-runtime.ps1` 准备，无需 CUDA） |

### 1. 获取源码与配置 OpenCV

```powershell
git clone https://github.com/ZRJ-H/SmartMonitor.git
Set-Location SmartMonitor
```

工程已通过 [`opencv_config.pri`](opencv_config.pri) 统一管理 OpenCV 配置，支持通过环境变量或 qmake 命令行参数覆盖默认路径（默认值分别为 `E:/opencv/opencv_qt6.pri` 与 `E:/opencv/install/x64/mingw/bin`）：

```powershell
# 按本机实际 OpenCV 路径设置（可选，如与默认路径不同）
$env:SMART_MONITOR_OPENCV_PRI = "D:/libs/opencv/opencv_qt6.pri"
$env:SMART_MONITOR_OPENCV_BIN = "D:/libs/opencv/install/x64/mingw/bin"
```

### 2. 构建与开发运行

在项目根目录打开 **PowerShell 7**，使用内置脚本完成影子构建、依赖部署与测试（可通过 `-QtRoot`、`-MinGWRoot`、`-OpenCVBin` 覆盖工具链路径）：

```powershell
# 完整构建全部测试与主程序，并自动验证运行依赖
./scripts/build-and-test.ps1

# 仅构建主程序
./scripts/build-and-test.ps1 -Projects SmartMonitor.pro

# 开发启动：关闭自动采集与自动维护，便于先检查数据库与通道设置
./scripts/run-dev.ps1 -NoCapture

# 正常启动（支持 -Pipeline preview | record | full 分离负载排查）
./scripts/run-dev.ps1
```

也可以在 **Qt Creator** 中直接打开 **`SmartMonitor.pro`** 并选择对应的 MinGW 64-bit Kit 进行开发调试：
- 脚本影子构建产物位于 `.workflow/build/SmartMonitor/bin/SmartMonitor.exe`
- Qt Creator 默认构建产物位于 `bin/SmartMonitor.exe`

---

## 数据库与配置说明

| 运行模式 | 触发方式 | 初始化方式 |
| --- | --- | --- |
| **SQLite 便携版** | EXE 同目录存在 `portable.ini` 且包含完整运行库与模型 | 首次启动自动建表并初始化默认通道与配置 |
| **MySQL 开发版** | 未启用 `portable.ini`，按 `database.ini` 或环境变量连接 | 全新库执行 `database/smart_monitor_schema.sql`；已有库执行 `database/project_completion_migration.sql` |

### MySQL 连接配置

复制根目录的 [`database.ini.example`](database.ini.example) 到 EXE 同目录并重命名为 `database.ini`（该文件已在 `.gitignore` 中忽略，切勿提交到仓库）：

```ini
[database]
driver=QMYSQL
host=127.0.0.1
port=3306
name=smart_monitor_db
user=your_application_user
password=
```

也可通过 `SMART_MONITOR_DB_CONFIG` 指定配置文件路径，或使用 `SMART_MONITOR_DB_*` 环境变量逐项覆盖（密码建议仅在当前进程环境中提供）。

### 数据库维护与备份

```powershell
# 备份数据库（生成 SQL 与 SHA256 校验文件）
./scripts/database-maintenance.ps1 -Action Backup

# 数据库迁移（执行前请先备份）
./scripts/database-maintenance.ps1 -Action Migrate

# 恢复到指定隔离库
./scripts/database-maintenance.ps1 -Action Restore -Database smart_monitor_verify_example -InputFile "backup.sql" -AllowRestore
```

> **重要提示**：SQL 备份仅包含账户、配置和媒体索引，**不包含原始视频、图片、ONNX 模型及本地分析索引文件本体**。完整迁移或灾备时请同步备份媒体目录。

---

## 命令行参数与环境变量

### 命令行参数

| 参数 | 说明 |
| --- | --- |
| `--runtime-check` | 在不启动业务窗口与采集任务的前提下，验证 SQLite / QMYSQL 驱动插件加载并输出 `RUNTIME_DRIVERS_OK` 后退出 |
| `--gpu-check <model.onnx>` | 使用严格 DirectML 模式加载指定 ONNX 模型并执行一次前向推理探针 |
| `--smoke-test` | 关闭自动采集，验证数据库连通性并在 2 秒后自动退出，用于发布包冒烟验收 |

### 常用环境变量

| 环境变量 | 说明 |
| --- | --- |
| `SMART_MONITOR_DB_CONFIG` | 指定 `database.ini` 配置文件路径 |
| `SMART_MONITOR_DB_DRIVER` / `HOST` / `PORT` / `NAME` / `USER` / `PASSWORD` | 覆盖数据库连接参数（优先级高于 `database.ini`） |
| `SMART_MONITOR_PORTABLE_DATA_DIR` | 指定便携版用户数据根目录（覆盖默认 `%LOCALAPPDATA%/QtProjects/SmartMonitorPortable`） |
| `SMART_MONITOR_ANALYSIS_DIR` | 指定独立视频分析数据库与截图目录 |
| `SMART_MONITOR_OPENCV_PRI` / `SMART_MONITOR_OPENCV_BIN` | 指定 OpenCV qmake 配置文件与运行时 DLL 目录 |
| `SMART_MONITOR_AUTOSTART` | 设为 `0` 时关闭启动自动采集与每日自动备份 |
| `SMART_MONITOR_PIPELINE` | 开发排查负载模式：`preview` / `record` / `full`（默认 `full`） |
| `SMART_MONITOR_DETECTION_BACKEND` | 独立检测工具后端模式：`cpu`（默认）/ `auto` / `directml` |
| `SMART_MONITOR_MYSQLDUMP` | 覆盖 `mysqldump.exe` 可执行文件路径 |
| `SMART_MONITOR_TEST_MODEL` / `SMART_MONITOR_TEST_VIDEO` | 为真实模型/媒体集成测试指定 ONNX 模型与测试视频路径 |

---

## 检测模型与 GPU 加速

- **模型规范**：适配标准 COCO YOLOv8 检测输出，模型文件不纳入 Git；官方下载来源、SHA256 校验值与输入输出规格见 [`models/README.md`](models/README.md)。
- **GPU 运行库**：执行 `./scripts/setup-gpu-runtime.ps1` 准备固定版本 ONNX Runtime DirectML 运行库，构建与部署脚本会自动将其同步至 EXE 同目录的 `gpu/` 目录。
- **运行中切换**：GUI 默认以 CPU 启动；登录后在监控页勾选“优先 GPU 加速”即切换为 DirectML 优先（不可用时明确提示并回退 CPU），取消勾选即切回 CPU，与独立本地视频分析页保持同步。
- **录像编码**：优先尝试 Cisco OpenH264 (`openh264-2.5.0-win64.dll`)，缺失时自动回退至 `mp4v`。详细配置步骤见 [`docs/runtime-setup.md`](docs/runtime-setup.md)。

---

## 目录结构

```text
SmartMonitor/
├── SmartMonitor.pro         # qmake 主工程入口（生成 SmartMonitor.exe）
├── modules.pri              # 核心业务模块构建清单
├── opencv_config.pri        # OpenCV 路径与编译配置（支持环境变量覆盖）
├── main.cpp                 # 应用入口、便携版初始化与运行时自检
├── resources.qrc            # Qt 界面资源清单
├── database.ini.example     # MySQL 连接配置模板
├── manager/                 # 窗口生命周期与全局会话管理
├── view/                    # 界面层（登录、监控、回放、图片、日志、设置与独立视频分析页）
│   ├── mainwidget.pri       # 主窗口与页面组件共用构建清单
│   └── analysis/            # 独立本地视频分析界面
├── service/                 # 业务服务、控制器与多线程工作任务
│   └── analysis/            # 离线视频分析队列与推理工作线程
├── model/                   # 领域实体与数据库访问层
├── util/                    # 数据库连接/配置、便携版初始化、验证码等工具
├── picture/                 # 图标与主题样式资源
├── database/                # MySQL 建表脚本与增量迁移 SQL
├── models/                  # YOLOv8 模型说明与校验信息（.onnx 不入库）
├── third_party/             # 第三方头文件与接口声明
├── scripts/                 # 构建、测试、部署、打包与数据库维护脚本
├── tests/                   # 单元、UI、数据库、GPU 与本地视频分析回归测试
└── docs/                    # 开发指南、数据契约、设计文档、学习导览与验收记录
```

---

## 测试、验证与打包发布

```powershell
# 运行单个测试工程
./scripts/build-and-test.ps1 -Projects tests/portable_setup_tests.pro

# 运行独立本地视频分析集成测试（需本地模型与测试视频）
./scripts/build-and-test.ps1 -Projects tests/local_analysis_tests.pro

# 运行完整构建与全量回归测试
./scripts/build-and-test.ps1

# 包含真实 YOLO 模型与界面截图的评审级验证
./scripts/verify-review.ps1

# 生成免配置 SQLite Windows x64 Release 发布包（ZIP + SHA256 + manifest）
./scripts/package-portable.ps1

# 生成传统 MySQL 部署模式发布目录
./scripts/package-release.ps1
```

- 自动测试默认使用临时目录与 SQLite 内存/隔离库，不会触碰生产数据库。
- 验证报告输出至 `artifacts/verification/latest.json`（历史归档位于 `runs/`），发布产物输出至 `artifacts/releases/`（均已通过 `.gitignore` 排除，不纳入 Git）。

---

## 当前边界与常见问题

- **硬件与长稳验收状态**：自动化测试与代码级回归已覆盖主要链路，但全新纯净 Windows 环境、多型号外接摄像头兼容性与 7×24 小时连续长稳运行仍需按目标现场单独留证验收，详见 [`docs/verification/acceptance.md`](docs/verification/acceptance.md)。
- **不要只复制单个 EXE**：运行依赖同目录的 Qt 插件、OpenCV DLL、`qt.conf`、`models/` 及可选 `gpu/` 运行库；单独移动 `SmartMonitor.exe` 会导致启动失败。
- **GPU 勾选不代表一定命中 GPU**：当显卡驱动或 DirectML 不可用时，程序会自动回退至 CPU 并在状态栏显示原因；本程序 GPU 占用指标包含推理、界面渲染与视频编解码。
- **OpenH264 缺失提示**：若日志出现 `Failed to load OpenH264 library`，表示当前未安装可选 H.264 动态库，录像会自动回退为 `mp4v`，不影响基本录像功能。
- **异常媒体恢复边界**：已封口但数据库写入失败的录像与事件帧会保存在 `%LOCALAPPDATA%/QtProjects/SmartMonitor/pending-media` 并每分钟重试；突然断电导致的未封口 MP4 损坏不在自动恢复范围内。

---

## 文档导航与第三方许可

- [开发、部署与维护指南](docs/DEVELOPMENT.md)
- [OpenH264、YOLO 模型与 GPU 运行环境说明](docs/runtime-setup.md)
- [数据契约与表结构说明](docs/data-contracts.md)
- [阶段验收记录与开放项](docs/verification/acceptance.md)
- [90 分钟项目导览与源码学习路线](docs/learning/README.md)
- [独立视频分析设计审查](docs/plans/2026-10-26-local-video-analysis-review.md)

本项目使用的第三方组件（Qt 6、OpenCV、FFmpeg、MinGW Runtime、ONNX Runtime、DirectML、YOLOv8 模型及可选 Cisco OpenH264 二进制）分别遵循各自的开源或二进制许可协议，相关说明见 [`docs/third-party/`](docs/third-party/)、[`third_party/`](third_party/) 与 [`models/README.md`](models/README.md)。分发可执行包或模型前请核对对应许可条款。
