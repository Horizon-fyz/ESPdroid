# ESP-Droid for ESP-Mosaico

运行在乐鑫 **ESP-Mosaico（ESP32-S31）** 上的 Android 风格迷你系统：全自绘 2D 界面，原生支持 480×480 方屏与触摸，直接接入番茄免费小说书城，内置离线拼音搜索键盘、本地 TXT 阅读、官方左侧摄像头模块、板载硬件管理与 Wi-Fi/网页传输。固件保留官方分区结构，只替换 `main_app`，可与官方 Vibe Mode 共存（短按 POWER 进入 ESP-Droid，长按 POWER 进入 Vibe Mode）。

> 详细架构、引脚约束、分区表、构建环境与踩坑记录见 [DEVELOPMENT.md](DEVELOPMENT.md)。

## 主要功能

- **番茄风格阅读器**：在线书城搜索/书架/详情/目录/章节阅读与缓存；书架可混合显示在线收藏与本地 TXT；支持原色、护眼、夜间、羊皮纸四种主题，字号/亮度调节、翻页动画与阅读设置面板；自动记忆阅读进度。
- **本地 TXT 与内置书**：通过设备网页上传 UTF-8 小说到 NAND，或使用 `main/assets/local_book.txt` 编译内置（首次开机自动写入）；自动解析书名/作者/简介并分章，离线阅读。当前内置《崩铁：花会盛开，你会找到我》。
- **设备端拼音搜索键盘**：无需手机，直接在屏幕上输入无声调拼音（如 `fan`）从候选栏选字搜索；离线资源 `pinyin.bin` 仅 21.5KB，覆盖 413 音节 / 7475 常用字。
- **相机**：官方左侧 H2 插槽 DVP 摄像头模块（OV3640 / SC101IOT）自动识别，480×480 实时预览、常亮手电筒闪光灯、前置/后置切换、JPEG 拍照保存到 NAND、图库浏览与二次确认删除。
- **无线网络与网页传输**：热点配网（手机网页上传 APK / TXT、Wi-Fi 配置、Cookie、可选快速搜索）；Wi-Fi 扫描与屏幕键盘连接 2.4G 网络。
- **硬件与外设**：电量计（BQ27220）、ES8311 音频/麦克风/音量测试、振动马达、BMI270 IMU、双 BMM150 磁力计、左右扩展槽检测、按键与关机。
- **系统与性能**：桌面时钟/应用网格/继续阅读卡片、应用管理与 APK 解析演示；异步 QSPI 显示刷新、软件渲染快路径与 `-O3` 优化；静态 PSRAM 大幅瘦身，相机/图库/录音大缓冲按生命周期释放，JSON 块式 arena 与 HTTP 响应缓冲复用。

## 预览截图

主机端渲染（非实机拍摄，实机效果相同）完整截图见 [`preview/`](preview/)。

| 阅读器 | 夜间模式 | 设备端拼音搜索 |
|---|---|---|
| ![阅读器](preview/04_fq_reader.png) | ![夜间模式](preview/11_fq_reader_night.png) | ![拼音搜索](preview/46_fq_search_pinyin.png) |

| 相机预览（前置） | 相机（后置） | 图库浏览 |
|---|---|---|
| ![相机前置](preview/41_camera_preview.png) | ![相机后置](preview/47_camera_rear.png) | ![图库](preview/43_camera_gallery.png) |

| 桌面 | 书城 | 硬件与外设 |
|---|---|---|
| ![桌面](preview/02_launcher.png) | ![书城](preview/20_fq_store.png) | ![硬件](preview/32_hardware_power_audio.png) |

## 硬件要求

- **ESP-Mosaico**（ESP32-S31，CoreBoard V1.2 / V1.0；16MB PSRAM、16MB SPI NOR、128MB SPI NAND、480×480 CO5300 AMOLED + CST9220 触摸）
- USB Type-C 数据线
- 可选：官方左侧 H2 摄像头模块（V1.2 OV3640 或 V1.4 SC101IOT，**仅支持左侧插槽**）

## 快速开始

### 1. 烧录预编译固件（Windows）

预编译固件位于 `firmware/espdroid-main_app-official-layout.bin`，只写官方 `main_app` 分区 `0x210000`。

进入下载模式：设备关机状态下**按住 BOOT 不放，再短按 POWER**，保持 USB 连接。识别到串口后执行（把 `COM4` 换成实际端口）：

```powershell
$py = "C:\Espressif\python_env\idf6.2_py3.11_env\Scripts\python.exe"
& $py -m esptool --chip esp32s31 -p COM4 -b 460800 --before default-reset --after hard-reset --no-stub `
  write-flash 0x210000 firmware\espdroid-main_app-official-layout.bin
```

烧录完成后短按 POWER 启动 ESP-Droid。`firmware/espdroid-system-update.irisfw` 为 IDEA 中心分发包，可在官方 Vibe Mode 中下载安装。

### 2. 从源码构建

环境：ESP-IDF 6.2（含 `esp32s31` 预览目标，`IDF_PATH=C:\esp\v6.2\esp-idf`）与对应工具链。构建脚本会把工作区同步到 ASCII 镜像目录（默认 `C:\espdroid_build`）再编译：

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Idea
```

产物：`C:\espdroid_build\build\espdroid.bin` 与 `firmware\espdroid-system-update.irisfw`。

### 3. 主机端渲染测试（无需设备）

```powershell
gcc -O3 -std=c11 -w -I components/espdroid/include -I components/espdroid/third_party `
  host/host_main.c components/espdroid/src/*.c -lm -o host_render.exe
Remove-Item -Recurse -Force host_data,host_out -ErrorAction SilentlyContinue
.\host_render.exe components\espdroid\assets host_out
python -c "from PIL import Image; import glob,os; [Image.open(p).save(os.path.join('preview', os.path.splitext(os.path.basename(p))[0]+'.png')) for p in glob.glob(r'host_out\*.ppm')]"
```

需要系统 Python 3 与 Pillow（用于 PPM 转 PNG）。

## 目录结构

```text
components/espdroid/   通用 UI/渲染/阅读器/设置/硬件页/相机页/资源（设备与主机共用）
main/                  板级启动、显示触摸、NAND、Wi-Fi/HTTP、硬件服务、摄像头服务
host/                  主机端 fake platform 与渲染测试
tools/                 构建脚本、IDEA 打包、字体/图标生成
preview/               主机渲染截图（PNG）
firmware/              预编译固件（官方布局 main_app 与 .irisfw 更新包）
DEVELOPMENT.md         完整开发文档
```

## 使用说明与限制

- 在线书城通过 `http://` 访问，需要设备已连接 2.4GHz Wi-Fi；可在「番茄免费小说 → 我的」或手机网页完成配网。
- APK 兼容层用于解析、展示与安装演示，并非完整 Android 运行时。
- 摄像头模组为机械翻转：合拢为前置、展开为后置。左侧 H2 接口没有朝向检测引脚，因此由界面「前置 / 后置」按钮手动切换并记住选择；后置会自动做水平镜像校正。
- 不要覆盖官方 bootloader、分区表、`vibe_mode` 与 `ui_apps` 分区；`main_app` 位于 `0x210000`。
- 本地 TXT 仅支持 UTF-8（可带 BOM），单本上限 24MB，书架最多 24 本；相机照片最多保存 64 张。
