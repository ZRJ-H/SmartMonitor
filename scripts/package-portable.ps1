param([string]$OutputRoot = '', [switch]$SkipBuild)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
if(!$OutputRoot){$OutputRoot=Join-Path $root 'artifacts/releases'}
if(!$SkipBuild){& "$PSScriptRoot/build-and-test.ps1"}
$report=Get-Content "$root/artifacts/verification/latest.json" -Raw | ConvertFrom-Json
$expected=@(Get-ChildItem "$root/tests/*_tests.pro").Count+1
if($report.status -ne 'passed' -or $report.results.Count -ne $expected){throw 'Full passing verification required'}
if((& "$PSScriptRoot/source-fingerprint.ps1" -Root $root) -ne $report.sourceFingerprint){throw 'Source changed after verification'}
$app=@($report.results | Where-Object project -eq 'SmartMonitor.pro')[0]
if((Get-FileHash -LiteralPath $app.executable).Hash -ne $app.sha256){throw 'Verified executable changed'}
$name='SmartMonitor-1.0.0-windows-x64-'+(Get-Date -Format 'yyyyMMdd-HHmmss')
$target=Join-Path $OutputRoot $name
New-Item -ItemType Directory -Force $target | Out-Null
Copy-Item -LiteralPath $app.executable -Destination $target
& "$PSScriptRoot/deploy-runtime.ps1" -OutputDir $target -CleanStart
New-Item -ItemType Directory -Force "$target/models","$target/licenses" | Out-Null
$model="$root/models/yolov8n.onnx"
if((Get-FileHash -LiteralPath $model).Hash.ToLower() -ne 'b2bc52f40e8e1c532427d5bde3575a5d5b571b739fab2c6df443733ed1589cbd'){throw 'Unexpected bundled model'}
Copy-Item -LiteralPath $model,"$root/models/README.md" -Destination "$target/models"
# SQLite release does not need the MySQL plugin. Keep MSVC runtime beside DirectML,
# rather than in the MinGW executable directory (mixed-runtime unload can crash).
Remove-Item -LiteralPath "$target/libmysql.dll","$target/sqldrivers/qsqlmysql.dll"
foreach($dll in @('msvcp140.dll','msvcp140_1.dll','msvcp140_2.dll','msvcp140_atomic_wait.dll','msvcp140_codecvt_ids.dll','vcruntime140.dll','vcruntime140_1.dll','concrt140.dll')){
    if(Test-Path "$target/gpu"){Copy-Item -LiteralPath "$env:SystemRoot/System32/$dll" -Destination "$target/gpu"}
}
Copy-Item -LiteralPath 'D:/Develop/QT6/6.11.2/Src/LICENSES' -Destination "$target/licenses/Qt" -Recurse
Copy-Item -LiteralPath 'E:/opencv/install/LICENSE' -Destination "$target/licenses/OpenCV-LICENSE.txt"
Copy-Item -LiteralPath 'E:/opencv/source/opencv-4.14.0/3rdparty/ffmpeg/license.txt' -Destination "$target/licenses/OpenCV-FFmpeg.txt"
Copy-Item -LiteralPath "$root/docs/third-party/openh264-binary-license.txt" -Destination "$target/licenses"
@'
[Release]
Mode=LocalSQLite
Version=1.0.0
'@ | Set-Content -LiteralPath "$target/portable.ini" -Encoding ascii
@'
智能监控 Release 1.0.0（Windows 10/11 64 位）

1. 将 ZIP 完整解压，双击 SmartMonitor.exe。
2. 首次使用点击“注册账号”，注册后输入账号、密码和界面验证码登录。
   账号为 6–10 位字母、数字或下划线；密码为 6–8 位非空白字符。
3. 默认使用第一台摄像头并开启人形检测；没有摄像头时可在设置中选择本地视频。
   其他摄像头及视频源按实际需要选择。

无需安装 Qt、OpenCV、Python、MySQL、CUDA，也无需配置环境变量或导入 SQL。
模型和可选 GPU 运行库已包含。默认 CPU；登录后可勾选“优先 GPU 加速”。
系统须允许摄像头访问。GPU 不可用时可继续使用 CPU。

数据保存于 %LOCALAPPDATA%\QtProjects\SmartMonitorPortable：
smart-monitor.sqlite 为账户/配置/媒体索引；records 为录像；images 为图片；
file-index 为本地视频事件索引；backups 为数据库备份。
替换发布目录不会清空数据；同一 Windows 用户只允许启动一个发布版实例。
使用设置中的“立即备份数据库”可备份业务数据库；完整迁移请退出程序后复制整个数据目录，
并另行保留选用的原始视频。数据按 Windows 用户独立保存，不会连接旧开发版的 MySQL。

默认录像可自动使用 MPEG-4（mp4v），无需额外安装编码器。
本包未捆绑 Cisco OpenH264 二进制。H.264 为可选功能，不影响默认录像使用。
关闭程序会停止采集与录像；本版本不是 Windows 后台服务。

请保留完整目录，不要单独移动 EXE。验证报告与各文件 SHA256 见 verification.json 和 manifest.json。
'@ | Set-Content -LiteralPath "$target/使用说明.txt" -Encoding utf8
@'
Third-party components
Qt 6.11.2: dynamically linked; license texts in licenses/Qt; source https://download.qt.io/archive/qt/6.11/6.11.2/submodules/
OpenCV 4.14: license in licenses/OpenCV-LICENSE.txt; source https://github.com/opencv/opencv/tree/4.14.0
FFmpeg: OpenCV runtime notice in licenses/OpenCV-FFmpeg.txt; Qt FFmpeg sources https://ffmpeg.org/download.html
MinGW GCC runtime: https://gcc.gnu.org/onlinedocs/libstdc++/manual/license.html
Microsoft Visual C++ runtime: app-local redistributable runtime components.
ONNX Runtime and DirectML: license files included in gpu/.
YOLOv8n: official Ultralytics model; origin and SHA256 in models/README.md; https://www.ultralytics.com/license
Application source snapshot is provided in source.zip for inspection and rebuilding using scripts/build-and-test.ps1.
OpenH264 binary is NOT included; default recording uses the existing mp4v fallback.
'@ | Set-Content -LiteralPath "$target/THIRD-PARTY-NOTICES.txt" -Encoding utf8
# Snapshot the exact tracked/unignored source inputs used by verification, excluding build and user data.
$sourceStage=Join-Path $root ('artifacts/portable-source/'+$name)
New-Item -ItemType Directory -Force $sourceStage | Out-Null
$inputs=& git -C $root -c core.quotepath=false ls-files --cached --others --exclude-standard
foreach($relative in ($inputs|Sort-Object -Unique)){
    if($relative -match '(^|/)(\.git|\.workflow|bin|artifacts)/' -or $relative -match '\.(user|onnx|mp4|avi|sqlite|db)$'){continue}
    $from=Join-Path $root $relative
    if(Test-Path -LiteralPath $from -PathType Leaf){$to=Join-Path $sourceStage $relative;New-Item -ItemType Directory -Force (Split-Path $to -Parent)|Out-Null;Copy-Item -LiteralPath $from -Destination $to}
}
Compress-Archive -Path "$sourceStage/*" -DestinationPath "$target/source.zip"
Copy-Item -LiteralPath "$root/artifacts/verification/latest.json" -Destination "$target/verification.json"
Set-Content -LiteralPath (Join-Path $OutputRoot 'latest-portable.txt') -Value $target -Encoding utf8
Write-Output $target
$smokeData=Join-Path $root ('artifacts/portable-acceptance/'+$name+'/首次启动 数据')
foreach($platform in @('offscreen','offscreen','windows')) {
    $start=[Diagnostics.ProcessStartInfo]::new()
    $start.FileName=Join-Path $target 'SmartMonitor.exe'
    $start.Arguments='--smoke-test'
    $start.WorkingDirectory=$env:SystemRoot
    $start.UseShellExecute=$false
    $start.CreateNoWindow=$true
    foreach($key in @($start.Environment.Keys)){if($key -like 'SMART_MONITOR_*' -or $key -like 'QT_*'){$start.Environment.Remove($key)|Out-Null}}
    $start.Environment['PATH']="$env:SystemRoot/System32;$env:SystemRoot"
    $start.Environment['QT_QPA_PLATFORM']=$platform
    $start.Environment['SMART_MONITOR_PORTABLE_DATA_DIR']=$smokeData
    $process=[Diagnostics.Process]::Start($start)
    if(!$process.WaitForExit(20000)){$process.Kill();throw 'Portable smoke timeout'}
    if($process.ExitCode -ne 0){throw "Portable smoke failed: $($process.ExitCode) ($platform)"}
}
@{freshStart=$true;repeatedStart=$true;windowsPlatform=$true;cleanPath=$true;unicodeDataPath=$true;externalWorkingDirectory=$true;database='isolated SQLite';hardwareAndCleanOS='not verified'} |
 ConvertTo-Json | Set-Content -LiteralPath "$target/portable-acceptance.json" -Encoding utf8
$files=Get-ChildItem -LiteralPath $target -File -Recurse | ForEach-Object {
 @{path=$_.FullName.Substring($target.Length+1);size=$_.Length;sha256=(Get-FileHash -LiteralPath $_.FullName).Hash}
}
@{version='1.0.0';sourceFingerprint=$report.sourceFingerprint;verificationRun=$report.runId;files=$files} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath "$target/manifest.json" -Encoding utf8
$zip=Join-Path $OutputRoot ($name+'.zip')
Compress-Archive -LiteralPath $target -DestinationPath $zip -CompressionLevel Optimal
((Get-FileHash -LiteralPath $zip).Hash+'  '+[IO.Path]::GetFileName($zip)) | Set-Content -LiteralPath ($zip+'.sha256') -Encoding ascii
Write-Output $zip
