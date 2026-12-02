# 开发与发布工作流

唯一开发目录：C:/QtProjects/day20_smart_monitor，分支 codex/project-completion。
其他两个学习目录保留为历史来源，不再同时修改代码。

## 日常开发

在本目录打开 PowerShell 7：

    # 每次修改：先复现问题，再修改，再运行相关测试
    ./scripts/build-and-test.ps1 -Projects tests/config_compat_tests.pro
    # 合入检查：全部测试和主程序
    ./scripts/build-and-test.ps1
    # 开发启动；第一次排查建议关闭自动采集
    ./scripts/run-dev.ps1 -NoCapture
    # 完整验证后生成独立运行目录
    ./scripts/package-release.ps1

脚本固定 Qt 6.11.2 / MinGW 13.1 / OpenCV 4.14，可通过参数指定本机路径。
使用其他 OpenCV 安装目录时，设置环境变量 `SMART_MONITOR_OPENCV_PRI` 指向工具链对应的 .pri，
并设置 `SMART_MONITOR_OPENCV_BIN` 指向运行库目录。直接调用 qmake 可以传入同名参数覆盖环境变量。
验证脚本的 `-OpenCVBin` 同时供 qmake 和运行库部署使用。
源码按 Git 未忽略输入镜像到 .workflow/source，构建产物在 .workflow/build。
不要修改镜像或旧 bin 中的可执行文件。验证报告在 artifacts/verification/latest.json，
每次执行的日志归档在 runs 子目录。失败会返回非零退出码并记录失败状态。
默认自动测试使用临时文件和 SQLite 内存库，不连接实际业务库。

## 安装与数据库

发布包生成于 artifacts/releases，含 Qt/OpenCV/MinGW/QMYSQL 运行依赖、SQL 和维护脚本。
启动前安装兼容的 MySQL 5.7 服务和 Microsoft Visual C++ x64 运行库。全新环境可人工执行 database/smart_monitor_schema.sql；
该文件明确使用 smart_monitor_db，不能不经修改用于别名隔离库。
已有环境仅运行 database/project_completion_migration.sql。迁移前备份，不执行清库。

连接信息从 EXE 同目录的 `database.ini` 的 `[database]` 分组读取。复制仓库根目录的
`database.ini.example` 为本地配置，再填写 `host`、`port`、`name`、`user`、`password`。
开发构建也可通过 `SMART_MONITOR_DB_CONFIG` 指向该文件的绝对路径，避免复制到构建目录。
本地 `database.ini` 已被 Git 忽略，不提交真实密码。

环境变量逐项优先于文件：`SMART_MONITOR_DB_DRIVER`、`SMART_MONITOR_DB_HOST`、
`SMART_MONITOR_DB_PORT`、`SMART_MONITOR_DB_NAME`、`SMART_MONITOR_DB_USER`、`SMART_MONITOR_DB_PASSWORD`。
默认驱动为 QMYSQL、默认端口为 3306；不再提供固定地址、库名、账号和密码。
MySQL 必须提供 host/name/user；空密码用于显式允许空密码的账户。缺少配置或端口非法时
直接报告配置错误，不尝试连接默认业务库。SQLite 需要 name（文件路径或 `:memory:`）；
免配置发布版仍由 portable.ini 初始化自己的数据库。修改连接配置后重启程序生效。
后台存储和应用内备份沿用主连接的实际配置。命令行维护脚本独立使用
`-Server`、`-Database`、`-User` 参数和 `SMART_MONITOR_DB_PASSWORD`，不会读取应用 INI。

    ./scripts/database-maintenance.ps1 -Action Backup
    # 仅在批准具体数据库迁移后执行
    ./scripts/database-maintenance.ps1 -Action Migrate
    # 恢复必须明确目标，优先恢复到新建的隔离库
    ./scripts/database-maintenance.ps1 -Action Restore -Database smart_monitor_verify_example -InputFile '备份.sql' -AllowRestore

维护脚本从 SMART_MONITOR_DB_PASSWORD 读取密码。需要正确的 MySQL 工具路径可传 -MySQLBin。
备份生成 SQL 及 SHA256；恢复前再次备份目标。
应用设置页提供“立即备份数据库”，自动采集模式下启动后检查每日备份，并每小时复查。
应用备份位于 %LOCALAPPDATA%/QtProjects/SmartMonitor/backups，失败不更新成功日期。
SMART_MONITOR_MYSQLDUMP 可覆盖 mysqldump.exe 路径。每日备份仅在应用运行期间执行。

SQL 备份含配置和媒体索引，不含视频、图片、ONNX 文件本体。保留原媒体目录，
将媒体和所选模型另外复制到备份介质；不要先清理原文件再验证恢复。
发布包不伪造或替用户选择 ONNX 模型，在设置中选择实际验证过的模型。

## 使用顺序

1. 设置数据库并完成迁移后启动程序。界面先进入登录页，后台按已保存的通道配置自动采集和录像；启用检测时所有通道持续分析。登录仅解锁查看和操作权限，退出登录只清空画面，不停止后台任务。
2. 配置四路名称和摄像头编号/视频文件、录像和图片目录；保存后相关任务重启。
3. 单/四画面仅控制显示；后台人形检测独立于布局、当前选中通道和登录状态。手动“停止通道”会停止该路采集、录像与检测，必须登录。
4. 事件开始封口普通段，单独录约 60 秒，采集前三个约一秒间隔的真实帧；提前停止记为中断。
5. 图片页按时间、通道、来源查找，双击放大、拖动、前后切换；关联录像可定位回放。
6. 日志页查询操作及事件、打开关联图片/视频。导出和删除会记录审计。

当前是单进程桌面应用，后台任务随进程存在；关闭整个程序会停止并封口录像，尚未安装独立 Windows 服务。开发参数 `-NoCapture` / `SMART_MONITOR_AUTOSTART=0` 仍用于关闭自动采集及自动维护。

相对录像/图片目录以程序所在目录为基准；长期使用建议保存绝对目录。
媒体已封口但 SQL 失败时，清单和事件帧保留在
%LOCALAPPDATA%/QtProjects/SmartMonitor/pending-media，启动和每分钟重试。
不要删除待恢复清单。突然断电导致尚未封口的 MP4 损坏不在已封口恢复保证内。

## 验收与结项

当前属于集成候选版。本机生产库已于 2026-09-23 获授权迁移；实际摄像头/模型端到端演示、干净 Windows 安装、
7×24 小时长稳必须分别保留证据后才能结项。
观察现有应用进程：

    ./scripts/observe-runtime.ps1 -ProcessId <程序PID> -Minutes 10080

该脚本记录内存、CPU 累计时间、句柄及响应状态，不代替帧率、媒体数量和人工演示验收。
修改运行代码或中途崩溃后重新确定长稳观察起点。

## 可执行目录依赖

构建主程序时自动运行 deploy-runtime.ps1，并使用仅系统 PATH 的子进程验证启动、Windows 平台插件及 SQLite/QMYSQL 插件加载。修复现有 bin 目录可执行：

    ./scripts/deploy-runtime.ps1 -OutputDir ./bin -CleanStart

双击 bin/SmartMonitor.exe 时需保留整个 bin 目录（DLL、platforms、sqldrivers、multimedia、qt.conf），不要只移动 EXE。发布请使用 package-release.ps1 生成的完整目录。


## 评审整改工作流

运行 ./scripts/verify-review.ps1 执行包含真实 YOLO 的完整回归和界面截图。运行模式可用 ./scripts/run-dev.ps1 -Pipeline preview、record、full 分离负载；每次先退出旧进程。详见 [评审整改记录](verification/review-remediation-2026-09-24.md)。

## 2026-09-25 GPU 与文件事件变更

本地文件不再重复编码录像；按内容和模型版本分析一次，每个去重事件保存一张代表截图，事件数量不限。回放定位原视频。摄像头仍走原录像链路。GPU 使用可选 ONNX Runtime DirectML，默认 CPU；监控页勾选“优先 GPU 加速”后使用 auto 策略，失败明确回退 CPU。部署、独立 SQLite 索引备份与验收边界见 [实施验证](verification/gpu-recording-2026-09-25.md) 和 [运行环境](runtime-setup.md)。

## MainWidget 组件导航（2026-09-27）

MainWidget 只负责导航、会话和模块连接。独立页面为 view/playbackpage、monitorpage、settingspage；后台协调和维护位于 service/monitoringcontroller、maintenancecontroller。状态归属、信号流、分阶段验证与故障定位见 [组件拆分与审查记录](verification/mainwidget-components-2026-09-27.md)。

主程序与两个集成测试统一 include view/mainwidget.pri。新增组件需更新此构建清单；不要向 MainWidget 暴露页面控件，不向控制器传入页面或 MainWidget 指针。

### CPU/GPU 运行中切换（2026-09-29）

登录后在监控页勾选“优先 GPU 加速”，取消勾选切回 CPU；无需停止采集、录像或重启应用。开关仅选择推理设备，人形检测仍由原开关控制。此偏好不落库，每次启动恢复 CPU。状态提示显示实际后端及回退原因；勾选表示优先请求 GPU，并不保证 GPU 可用。

控制器公开 setGpuEnabled(bool)、gpuEnabled() 和 gpuPreferenceChanged(bool)；跨线程调用应使用 Qt 排队连接。下游 MonitorTask 和 SourceAnalysisWorker 的同名接口仅在各自工作线程调用。摄像头通过 generation 丢弃旧结果；文件分析在样本边界替换会话，保持既有索引。

环境变量 SMART_MONITOR_DETECTION_BACKEND 仍支持独立检测工具的 cpu/auto/directml 模式（默认 cpu）；GUI 以会话内复选框为准，不修改进程环境变量。--gpu-check 仍执行严格 DirectML 检查。
### 本程序资源指标

监控页控制栏下方显示 CPU、GPU、内存百分比，每秒更新。标题“本程序资源占用”明确这些数值不是整机总占用。CPU 按所有逻辑处理器归一化；内存是本进程工作集占物理内存总量的比例（含共享页）；GPU 为当前 PID 最忙引擎的使用率，含推理、渲染和视频编解码。未就绪或不支持的指标显示“—”。详情也可悬停各指标查看。

实现位于 service/resourcemonitor，Windows 下链接 pdh/psapi，在独立线程调用 GetProcessTimes、GetProcessMemoryInfo、GlobalMemoryStatusEx 及 PdhGetFormattedCounterArrayW。采样器不创建 PowerShell 子进程，不访问数据库。参考 [Microsoft PDH 数组采样接口](https://learn.microsoft.com/en-us/windows/win32/api/pdh/nf-pdh-pdhgetformattedcounterarrayw) 与 [进程工作集](https://learn.microsoft.com/en-us/windows/win32/procthread/process-working-set)。

## 2026-10-26 独立视频分析

登录后打开“视频分析”，选择模型，添加一个或多个视频形成批次，再开始队列。
任务参数随导入固定；暂停派发只阻止下一个任务开始，暂停所选/继续/取消可以作用于单任务或整个批次。
重启后队列不会自动开始；“待恢复”任务需要点击继续和开始队列。页面切换与登出不停止后台任务，登出会清空结果与播放器。

默认数据位置为应用 AppLocalDataLocation 下的 video-analysis/analysis.sqlite 与 screenshots/。
SMART_MONITOR_ANALYSIS_DIR 可以指定独立目录。SQLite 便携版使用其专属用户数据根目录下的 video-analysis/。
每个目录由 QLockFile 独占。复制或备份此目录前应退出应用；原视频和模型由用户另行保存，模块不会复制或删除原媒体。
旧文件模拟源仍使用 source-index.sqlite，旧事件仍在回放页查询；未执行旧索引和业务库迁移。

任务/事件分别每页 50 条，日志每页 100 条。日志页“视频分析”和任务详情读取同一日志；导出按钮仅导出当前页的结构化、脱敏记录。
同内容同参数任务复用完整结果；中断任务从原视频起点顺序解码到检查点继续。输入变化需重新导入；截图缺失时明确报错，需要恢复对应截图后重试。

新测试为 tests/local_analysis_tests.pro，优先从 SMART_MONITOR_TEST_MODEL 与 SMART_MONITOR_TEST_VIDEO 读取真实模型与含人的视频；未设置时使用本工程 models/yolov8n.onnx 和 artifacts/test-media/people-2s.avi。缺少材料会明确失败。
测试使用临时数据库、视频副本以及受控测试子进程，覆盖检测/播放、缓存、暂停恢复、进程崩溃、批次调度、权限及混合推理。
实现审查见 docs/plans/2026-10-26-local-video-analysis-review.md。离线并发固定 1；双槽位、硬件混合负载指标与长稳仍需单独验收。

分析页“原视频”按钮可以预览尚未产生事件的任务；已有分析身份时仍会校验源内容。“定位播放”使用所选事件的源时间。
