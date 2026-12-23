# ESP-Droid 开发文档（ESP32-S31 / ESP-Mosaico）

本项目为乐鑫 **ESP-Mosaico（ESP32-S31）** 开发的 Android 兼容迷你系统。界面与交互基于自绘 2D 渲染，核心功能是接入番茄免费小说书城，实现 Wi-Fi 在线搜索、在线书架、目录加载、章节阅读，并保留 APK 兼容层演示。书城搜索不再依赖手机网页：设备内置 **拼音候选搜索键盘**（离线 413 音节 / 7475 常用字表），可直接在屏幕上输入拼音并选字搜索书名/作者。阅读器按番茄免费小说体验实现：原色/护眼/夜间/羊皮纸四种主题、字号调节、亮度调节、章节末“下一章”、左右点击/滑动翻页动画、阅读菜单与阅读设置面板。书架不再内置四大名著等预置书籍；除在线收藏外，支持通过设备网页上传 **UTF-8 TXT 小说** 到 NAND，或通过 `main/assets/local_book.txt` 将单本小说**编译内置**（首次开机自动写入 `/nand/espdroid/books/`），自动解析书名/作者/简介与章节，加入书架并离线阅读和保存进度。当前内置小说为《崩铁：花会盛开，你会找到我 作者：云观海的上官星》。此外新增 **相机** 应用，支持官方左侧 H2 插槽的 DVP 摄像头模块（OV3640 / SC101IOT）：实时取景、闪光灯/镜像切换、JPEG 拍照保存到 NAND、图库浏览与删除。

---

## 1. 官方资料与硬件约束

官方文档（后续开发优先参考）：
- 总入口：https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/index.html
- 用户指南 V1.2：https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide.html
- 出厂应用说明：https://mosaico.espressif.com/zh/guide/
- 在线固件更新：https://mosaico.ai/zh-hans/firmware

硬件要点：
- 主控 ESP32-S31（RISC-V 双核，Wi-Fi 6 2.4G、BT 5.4、802.15.4），芯片内封装 16MB PSRAM，板载 16MB SPI NOR + 128MB SPI NAND（GD5F1GM7UEYIGR）。
- 屏幕：480×480 QSPI 方形 AMOLED（CO5300 驱动）+ CST9220 触摸（I2C0：SDA=GPIO56，SCL=GPIO3，TOUCH_INT=GPIO6）。
- **屏幕四角有圆角**：顶部状态栏和底部角落的 UI 必须留安全边距。当前状态栏高度 30px、内容左右内缩 42px，不允许把文字/图标放到 `x < 40` 或 `x > 440` 的顶部区域。
- 按键/GPIO：BOOT（上电按住进 ROM 下载模式）、POWER（SAM8108 开关机，POWER_SWITCH=GPIO57）、功能/AI 键=GPIO7 低有效、振动马达=GPIO8 高开启、VCC_3V3/屏幕供电=GPIO60 低有效。
- 音频 ES8311 + NS4150B；IMU BMI270（0x69）；磁力计 BMM150 ×2；电量计 BQ27220（0x55）。
- CoreBoard 有 V1.2 / V1.0 两个版本，硬件差异以主板丝印为准；摄像头模块仅支持左侧插槽 H2。
- 官方摄像头模块（Camera Module）有 V1.2（OV3640）与 V1.4（SC101IOT）两版，均为 8-bit DVP + SCCB，左侧 H2 插槽 EEPROM 固定地址 0x50；引脚：RESET=GPIO53、PWDN=GPIO48、FLASH=GPIO34（低亮高灭，与 USB Serial/JTAG D+ 复用）、SCCB_SDA=GPIO0、SCCB_SCL=GPIO1，D0–D7 走 H2 插槽映射。摄像头模块指南：https://docs.espressif.com/projects/esp-dev-kits/zh_CN/latest/esp32s31/esp-mosaico/user_guide_camera.html

---

## 2. 固件形态与分区（重要）

设备上保留**官方固件结构**，ESP-Droid 只作为一个应用写入官方 `main_app` 分区：

| 区域 | 偏移 | 说明 |
|---|---|---|
| bootloader / 分区表 / otadata | 0x2000 / 0x8000 / 0x9000 | 官方原样，不要覆盖 |
| vibe_mode | 0x20000 | 官方 Vibe Mode（长按 POWER 启动） |
| main_app (ota_0) | 0x210000 | 写入 ESP-Droid（短按 POWER 启动） |
| ui_apps | 0xF00000 | 官方 IDEA 资源，不要覆盖 |

按键：
- **短按 POWER 开机**：运行 `main_app`，即 ESP-Droid。
- **长按 POWER 开机**：进入官方 Vibe Mode。
- **进入 ROM 下载模式**：关机状态下按住 BOOT，同时短按 POWER，保持 USB 连接。

注意：在 Vibe Mode 中安装新的 IDEA 会覆盖 `main_app`，届时需要重新刷入 `firmware/espdroid-main_app-official-layout.bin`，或改为按 4.4 节将 ESP-Droid 发布为 IDEA 由设备直接下载。

官方固件包（浏览器下载，如本地丢失可重新下载）：
- 页面：https://mosaico.ai/zh-hans/firmware
- 分区文件接口：`https://mosaico.ai/api/v1/firmware/7/partitions/<0..5>/download`
- 顺序：bootloader.bin(0x2000)、partition-table.bin(0x8000)、ota_data_initial.bin(0x9000)、vibe-mode.bin(0x20000)、main_app.bin(0x210000)、ui_apps.bin(0xF00000)。

---

## 3. 目录结构

```text
components/espdroid/
  include/            ed_gfx.h / ed_sys.h / ed_ui.h / ed_online.h / ed_json.h
                      ed_apk.h / ed_apps.h / ed_assets.h / ed_txtbook.h / ed_pinyin.h
  src/
    ed_gfx.c          画布、矩形/圆角/圆形/渐变、UTF-8 字体渲染、图标、封面
    ed_prefs.c        键值持久化（/nand/espdroid/prefs.txt）
    ed_json.c         极简 JSON DOM 解析（无 cJSON）
    ed_online.c       书城 API、搜索、书架、目录、正文缓存、Cookie
    ed_pinyin.c       离线拼音候选表查询（完整音节 -> 常用字候选）
    ed_txtbook.c      本地 TXT 扫描/书名作者解析/UTF-8 校验/自动分章/按章加载（PSRAM）
    ed_assets.c       内嵌资源加载
    ed_apk.c          APK 解析（ZIP/AXML/ARSC/图标）
    ed_apps.c         应用列表/安装/刷新
    ed_ui.c           外壳：状态栏/导航栏/Toast/Busy/最近任务/全局淡入/挂起网络任务
    ed_launcher.c     桌面（时钟、应用网格、继续阅读卡片）
    ed_screen_fanqie.c 番茄阅读器（在线+本地 TXT 书架/书城/搜索/详情/目录/阅读器/我的；含四主题、设置面板、翻页动画、内置拼音搜索键盘）
    ed_screen_manager.c 应用管理
    ed_screen_wireless.c 网络与传输（热点说明 + Wi-Fi 扫描 + 屏幕键盘密码连接）
    ed_screen_settings.c 设置
    ed_screen_hardware.c 硬件与外设页
    ed_screen_camera.c 相机（实时预览、闪光灯/镜像、快门、图库与删除确认）
    ed_screen_unsupported.c 未适配应用页
  assets/             font16/20/24.bin、ui_icons.bin、app_icons.bin、pinyin.bin（离线拼音候选表，21.5KB）
  third_party/        stb_image.h
main/
  main.c              BSP 显示/触摸/按键/NAND/主循环、ed_sys 回调接线、ESP-Iris 启动、内置小说写入
  assets/local_book.txt 编译进固件的内置 TXT 小说（EMBED_FILES，首次开机写入 NAND books 目录）
  ed_wifi.c/.h        AP 热点 + HTTP 服务 + STA 联网 + 扫描 + HTTP GET + 配置
  ed_hw.c/.h          板载硬件服务：电池计、音频/麦克风、振动马达、IMU、双磁力计、扩展槽、LED、关机
  ed_camera.c/.h      左侧 H2 摄像头服务：模块认领、DVP 采集、PPA 转 RGB565、JPEG 拍照/解码、LittleFS 图库
  web/index.html      手机网页：上传 APK / UTF-8 TXT 小说、配网、Cookie、快速搜索
host/
  host_main.c         主机渲染与测试（fake platform、fixtures）
  fixtures/           抓取的 API 响应（search/book/book_p2/chapter1.json）
tools/
  build.ps1           同步到 ASCII 构建目录并用 IDF 6.2 构建（-Idea 生成 .irisfw，-Standalone 旧独立形态）
  make_irisfw.py      打包未签名 IDEA .irisfw（官方分区布局校验 + esp_iris 工具）
  gen_fonts.py / gen_icons.py  资源生成
preview/              主机渲染 PNG 预览
firmware/             构建产物（含官方布局 main_app 固件与 espdroid-system-update.irisfw）
```

---

## 4. 构建环境

已验证环境（Windows PowerShell 5，当前机器路径）：
- ESP-IDF 6.2（含 esp32s31 预览目标）：`C:\esp\v6.2\esp-idf`（GitHub `release/v6.2` 源码 + 全部子模块），命令必须带 `--preview`
- 工具链根目录：`C:\Espressif`（含 riscv32-esp-elf `esp-16.1.0_20260609` 等）
- Python 环境：`C:\Espressif\python_env\idf6.2_py3.11_env\Scripts\python.exe`
- 系统环境变量 `IDF_PATH=C:\esp\v6.2\esp-idf`、`IDF_TOOLS_PATH=C:\Espressif`；`tools\build.ps1` 也会显式设置。
- 设备构建统一镜像到 ASCII 目录（默认 `C:\espdroid_build`）后再编译，首次镜像会自动复制工作区 `managed_components`，无需重新联网拉依赖。

### 4.1 独立完整固件（备用形态）

仓库根目录 `partitions.csv` 已改用官方布局；如需旧的独立完整固件（分区表偏移 0x9000、factory @0x20000），使用 `partitions.standalone.csv`：

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Standalone -Merge
```

输出到 `firmware/espdroid-esp32s31-merged.bin` 等。`-Standalone` 会自动使用独立构建目录 `C:\espdroid_build_standalone`，并把镜像内 `partitions.csv` 换成 `partitions.standalone.csv`、分区表偏移改为 0x9000。该形态与官方 Vibe Mode 不共存。

### 4.2 官方布局应用（当前设备使用的形态）

仓库根 `partitions.csv` / `sdkconfig.defaults` 已按官方 `mosaico-retained-test-2m-v2` 布局与 ESP-Iris 合约配置：
- `partitions.csv`：`otadata 0x9000 8K`、`phy_init 0xb000 4K`、`sysmeta 0xc000 80K`、`vibe_mode app/test 0x20000 1792K`、`coredump 0x1e0000 128K`、`nvs 0x200000 64K`、`main_app app/ota_0 0x210000 13248K`、`ui_apps data/64 0xf00000 1M`
- `sdkconfig.defaults`：`CONFIG_PARTITION_TABLE_OFFSET=0x8000`，并包含 `main/idf_component.yml` 的 `espressif/esp_iris: "^0.2.0"` 对应合约配置（`ESP_IRIS_FIRMWARE_ROLE=1`、官方产品/布局标识、`ESP_IRIS_TRANSPORT_USB/TCP`、`ESP_CONSOLE_SECONDARY_NONE` 等）
- `main/main.c` 在启动时调用 `esp_iris_boot_probe()` 与 `esp_iris_start()`；USB/TCP 控制链路及日志由 ESP-Iris 提供（TinyUSB + mDNS 由组件管理器自动拉取）。
- 摄像头依赖：`main/idf_component.yml` 增加 `mosaico_module_mgr`、`mosaico_module_camera`（与 BSP 同 pin 的 `aafebfd503b1701584b6e42fae396e9ff551f697`）、`espressif/esp_new_jpeg: "^1.0.0"`；相机组件会自动拉取 `espressif/esp_video`、`espressif/esp_cam_sensor` 等。`sdkconfig.defaults` 启用 `CONFIG_MOSAICO_MODULE_CAMERA=y` 及 OV3640/SC101IOT UYVY 格式与 DVP 视频设备。
- 摄像头官方补丁：`mosaico_module_camera` 会尝试给 ESP-IDF `esp_driver_cam` 与 `esp_cam_sensor`(SC101IOT) 打补丁。本机 IDF 6.2 源文件换行与补丁不一致，组件默认 `git apply` 会报 warning 并跳过，需在构建前用 `git -C C:\esp\v6.2\esp-idf apply --no-index --ignore-whitespace <...esp-idf-dvp-frame-capture-stability.patch>` 与 `git -C C:\espdroid_build apply --no-index --ignore-whitespace <...esp-cam-sensor-sc101iot-pclk-delay.patch>` 先打上（当前机器已打，备份在 `%TEMP%\esp-idf-cam-backup`）；否则 OV3640 可能可用但 SC101IOT 帧尾时序不稳定。

构建（镜像到 `C:\espdroid_build`）：

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1
```

产物为 `C:\espdroid_build\build\espdroid.bin`；旧的 `C:\espdroid_build_official` 目录不再需要单独维护。

烧录只写 `main_app`：

```powershell
$py = "C:\Espressif\python_env\idf6.2_py3.11_env\Scripts\python.exe"
& $py -m esptool --chip esp32s31 -p COM10 -b 460800 --before default-reset --after hard-reset `
  write-flash --flash-mode dio --flash-freq 80m --flash-size 16MB `
  0x210000 C:\espdroid_build\build\espdroid.bin
```

- 应用已集成 ESP-Iris 的 USB 传输，启动后 USB 可能枚举为 ESP-Iris 控制台/数据接口；下一次手动烧录仍需按 BOOT+POWER 进下载模式。
- Windows 下 USB 端口偶发 `PermissionError(13)`：先确认没有残留的 `esptool` 探测进程占用串口，再用 pyserial 以 115200 打开一次关闭后重试。
- 官方固件 + 本应用切换：短按 POWER → 运行 IDEA（ESP-Droid）；长按 POWER → 官方 Vibe Mode。

### 4.3 主机端渲染与测试（无需设备）

主机端可直接在仓库根目录编译运行（也可用 `C:\espdroid_build` 镜像）。
编译器：MinGW-w64 gcc（`C:\mingw64\bin\gcc.exe`，未在 PATH 时手动加入）。

```powershell
Set-Location C:\Users\Administrator\Desktop\code\ESP-Android
$env:PATH = "C:\mingw64\bin;" + $env:PATH
gcc -O2 -std=c11 -w -I components/espdroid/include -I components/espdroid/third_party `
  host/host_main.c components/espdroid/src/*.c -lm -o host_render.exe
Remove-Item -Recurse -Force host_data,host_out -ErrorAction SilentlyContinue
.\host_render.exe components\espdroid\assets host_out
python -c "from PIL import Image; import glob,os; [Image.open(p).save(os.path.join('preview', os.path.splitext(os.path.basename(p))[0]+'.png')) for p in glob.glob(r'host_out\*.ppm')]"
```

（PNG 转换使用系统 `Python 3.11`，已安装 Pillow；`host_render.exe` 为临时产物，验证后可删除。）

其他模式：
- `host_render.exe components/espdroid/assets host_out --online-test`：验证搜索/目录/正文解析（读 `host/fixtures`）。
- `--install-apk <path>`：验证 APK 解析安装。
- 主机端 `--online-test` 会写入 `host_data`；为得到确定的截图，渲染前先删除 `host_data` 与 `host_out`。

主机截图编号（`preview/`）：
- `01` 开机、`02` 桌面、`03` 书架（含合成的本地示例 TXT，无预置名著）
- `04–12` 番茄阅读器：阅读页、菜单、设置面板（字号/四主题/亮度）、原色/护眼/夜间/羊皮纸、大字号、夜间模式、章节切换
- `14–15` 应用管理、`16` 无线网络总览、`17–19` 设置/未适配页
- `20–26` 在线书城：搜索、结果、在线详情、在线阅读、菜单、目录；`45` 内置拼音搜索键盘（空白态）、`46` 输入 `fan` 后显示候选字（番/反/凡/繁/范/翻）
- `27` 扫描骨架屏、`28` Wi-Fi 列表、`29` 密码输入页、`30` 键盘输入完成、`31` 连接成功
- `32` 硬件页（电池/音频/振动）、`33` 硬件页（IMU/双磁力计）、`34` 硬件页（扩展槽/按键/关机）
- `35–38` 设置页各标签（显示/声音/电池/系统）
- `39–40` 本地 TXT 流程：书籍详情（书名/作者/本地 TXT/简介/目录与开始阅读）、离线阅读器（自动分章与正文排版）
- `41` 相机实时预览（模拟取景画面 + 传感器信息 + 闪光灯/前置-后置切换/快门/图库入口）、`42` 拍照后计数与图库角标、`43` 图库浏览、`44` 删除照片确认弹窗、`47` 切换为「后置」状态

> 主机渲染的示例书使用 ASCII 文件名 `local_demo.txt`，书名与作者由文件头解析；设备端支持真实中文文件名（如 `书名 作者：作者名.txt`）。不要把用户的私人小说放入仓库或主机测试目录。

### 4.4 发布到 IDEA 中心（设备直接下载安装）

官方设备通过 **IDEA**（`.irisfw`）分发应用：上传到 [IDEA 中心](https://mosaico.ai/zh-hans/software) 并通过审核后，设备可在 Vibe Mode 输入 6 位编号直接下载安装，之后短按 POWER 运行；这比手动烧录 `main_app` 更可靠，可避免停在官方 `Idea Run` 启动界面。

1. **工程配置（已完成接入）**：仓库已切换为官方 `partitions.csv`（分区表 @0x8000、`main_app` @0x210000；发布包不包含 bootloader/Recovery/Vibe Mode），`main/idf_component.yml` 已加入 `espressif/esp_iris: "^0.2.0"`，`main/main.c` 已接入 `esp_iris_boot_probe()` / `esp_iris_start()`，根 `CMakeLists.txt` 已提供 `system-update-bundle` 目标。
2. **构建 `.irisfw`**：
   ```powershell
   powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Idea
   ```
   等价于在构建目录执行 `idf.py --preview build system-update-bundle`。产物为 `build\espdroid-system-update.irisfw`（并自动复制到 `firmware\espdroid-system-update.irisfw`），是未签名的 `esp-iris-system-update/0.2` 包，包含 4 KiB 分区表组件（偏移 0x8000）与唯一的 `main_app` 应用组件（偏移 0x210000）；归档格式由 `espressif__esp_iris/tools/system_update_bundle.py` 生成并校验。固件版本取自 `CMakeLists.txt` 的 `project(espdroid VERSION 1.0.0)` 与 `CONFIG_APP_PROJECT_VER="1.0.0"`，发布新版本时需同步修改。
3. **准备发布配置（网页手动上传可跳过）**：使用官方 [esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe) CLI 时需要 `mosaico-ideas.json`（schema `mosaico-ideas/project-release/1`），填写标题、中英文名称/描述/字体/图标、README，以及 `project.category_id`（从 `https://mosaico.ai/api/v1/categories?group=software` 查询真实类别 ID）。发布包不包含账号、应用 ID 或 6 位编号，这些由云端生成。
4. **打包与上传**（二选一）：
   - **网页手动（可直接用当前 `.irisfw`）**：登录 https://mosaico.ai/ ，点击顶部“发布” → 选择“软件”分类 → 填写 IDEA 信息并上传 `firmware\espdroid-system-update.irisfw` → 保存草稿 → 提交审核。审核通过后会在 https://mosaico.ai/zh-hans/software 公开展示并分配 6 位编号。
   - **官方 CLI**：在 esp-mosaico-vibe 工作区中按 `mosaico.py project package/validate/upload` 生成并上传 release ZIP（`account login --open-browser` 授权，上传只创建草稿，需到个人主页手动提交审核）。
5. **设备下载安装**：设备关机状态下**长按 POWER** 进入 Vibe Mode → 连接 Wi-Fi → 主界面 `Download` 或左滑 `Add IDEA` → 输入 6 位编号 → 确认下载并安装 → 运行。之后关机状态下**短按 POWER** 直接运行 IDEA（长按 POWER 仍进入 Vibe Mode）。

参考文档：[开发 IDEA](https://mosaico.ai/zh-hans/guide/develop)、[安装 IDEA](https://mosaico.ai/zh-hans/guide/install)、[IDEA 中心](https://mosaico.ai/zh-hans/software)。

---

## 5. 架构与数据流

### 5.1 平台抽象 `ed_sys_t`
`components/espdroid` 不直接依赖 ESP-IDF 外设，所有平台能力通过 `ed_sys` 回调注入（设备端在 `main/main.c` 接线，主机端在 `host/host_main.c` 提供桩）：
- 显示/亮度/电量/时钟、存储信息、重启
- AP 热点：`wifi_active/wifi_start/wifi_stop/wifi_ssid/wifi_ip`
- STA：`sta_connected/sta_ip/sta_ssid`，以及 `sta_scan(out, max)`、`sta_connect(ssid, pass)`
- `http_get(url, out_len, timeout_ms)`：返回内部复用缓冲（下次调用前有效，调用方不要 free）
- `take_request`：手机网页队列请求（1=APK，3=快速搜索关键词）
- 相机：`camera_status/camera_start/camera_stop/camera_capture/camera_set_flash/camera_set_flip/camera_set_preview/camera_get_preview/camera_photo_info/camera_load_photo/camera_delete_photo`（主机端为合成取景画面与假图库桩）

设备端 STA 模式下 `ed_wifi.c` 使用 `esp_http_client`，所有在线接口走 `http://www.luosu.top`（纯 HTTP，避免证书问题）。

### 5.2 阻塞操作与主循环
`main.c` 主循环顺序：触摸每 4ms 轮询 → `ed_ui_tick(dt)` → 若 dirty 则渲染并启动异步面板刷新 → 处理挂起安装 → 处理挂起网络任务 → 处理网页快速搜索 → `vTaskDelay(2ms)`。

网络/解析任务不能在 touch/tick 中直接阻塞，否则 loading 帧无法显示。统一流程：
1. 页面先把自己切到 loading/扫描态并 `ed_ui_invalidate()`；
2. 调 `ed_ui_request_net(kind, arg, num)` 入队；
3. 主循环先渲染当前帧，再 `ed_ui_process_pending_net()`；
4. 完成后回调 `ed_fanqie_net_done(kind, ok)` 或 `ed_wireless_net_done(ok)`，页面按结果更新状态并刷新。

`kind`：`1` SEARCH、`2` OPEN_BOOK、`3` MORE、`4` CHAPTER、`5` WIFI_SCAN（见 `components/espdroid/include/ed_ui.h`）。

### 5.3 在线书城 API
Base：`http://www.luosu.top/api/fanqie/`（无需 Key）
- 搜索：`?ss=<URL编码关键词>` → `search.data.ret_data[]`
- 目录：`?book=<id>&y=<page>&size=50` → `chapters[]`、`pagination{has_next,next}`
- 正文：`?book=<id>&chapter=<index>&item=<item_id>[&cookie=<urlencode>]` → `chapter{title,text}`
- 响应末尾会追加第二个 JSON `{"code":200,"message":"执行成功"}`，`ed_json` 必须在第一个完整值处停止解析。
- 未配置 Cookie 通常可读前 10 章；锁定章节返回失败给友好提示。Cookie 存在 prefs `fanqie_cookie`（网页 `/api/cookie` 可保存）。
- 缓存目录：`/nand/espdroid/online/`：`<id>.book`、`<id>.chp`、`<id>_<idx>.txt`。

### 5.4 设备网页服务（AP 模式）
热点：`ESP-Droid-XXXX`，密码 `12345678`，管理地址 `http://192.168.4.1`。
- `GET /` 上传页面；`GET /api/files`、`GET /api/apps`、`GET /api/status`
- `GET /api/net`、`GET /api/scan`
- `POST /api/wifi?ssid=&pass=`、`POST /api/cookie`（text/plain body）、`POST /api/search?q=`
- `POST /api/time?t=`、`POST /api/upload?name=`、`POST /api/install?name=`、`POST /api/delete?name=`
- `POST /api/upload?name=` 同时接受 `.apk` 与 `.txt`：APK 存入 `upload_dir`（上限 150MB）；TXT 存入 `books_dir`（默认 `/nand/espdroid/books`，上限 24MB，临时文件 `.book.tmp` 写完后原子重命名），返回 `{"ok":true,"type":"txt"|"apk","name":...}`。
- 离开无线网络页会关闭 AP，但配置好的 STA 保持在线。

### 5.4.1 本地 TXT 小说（上传 → 离线阅读）
- 内置书：`main/assets/local_book.txt` 通过 `main/CMakeLists.txt` 的 `EMBED_FILES` 编译进固件；`main/main.c` 的 `install_builtin_book()` 在 NAND 挂载后检查 `/nand/espdroid/books/崩铁：花会盛开，你会找到我 作者：云观海的上官星.txt`，不存在或大小不一致时写入（写入期间显示启动进度），否则跳过。更换内置书只需替换该资源文件并重新编译烧录。
- 网页选择或拖入 UTF-8 编码的 `.txt`。文件名建议 `书名 作者：作者名.txt`，也可由文件头前两行（书名 / `作者：...`）补全；`简介：` 段落会提取为详情页简介。仅支持 UTF-8（可带 BOM），非 UTF-8 会在打开时提示。
- 番茄阅读器进入书架、切回书架标签及停留书架时每 1.5s 调用 `ed_txt_scan()` 刷新本地书列表（最多 24 本）。书架混合显示在线收藏与本地 TXT，本地书带“本地 TXT/已读”标识，详情页提供“查看目录 / 开始/继续阅读”。
- `ed_txt_open()` 将整本书读入 PSRAM（≤24MB），按行识别章节标题：`序章/楔子/番外/尾声/后记/终章/引子`，或 `第<数字/中文数字><章|回|节|卷>`；无匹配时作为“全文”一章。目录支持章节跳转，阅读时按章切片加载。排版时自动去除原文行首的全角/半角空白，再统一使用两字首行缩进，避免与小说自带缩进叠加导致缩进过大。
- 阅读进度保存在 prefs：`lt_ch_<FNV1a(filename)>` 与 `lt_pg_<FNV1a(filename)>`；在线进度继续使用 `fq_last_id` 与在线书架记录。
- 字库由 `tools/gen_fonts.py` 基于 `C:\Windows\Fonts\msyh.ttc` 生成（EDF1 4bpp）；已为常用小说用字与符号/颜文字补充字形。新增小说若出现缺字，运行覆盖检查后把缺字加入 `EXTRA_CHARS` 重新生成字体并重建固件。

### 5.5 板载硬件支持（`main/ed_hw.c` + `ed_screen_hardware.c`）
所有外设通过 BSP 初始化并统一汇总到 `ed_hw_status_t` 快照（`ed_sys.hw_status()`），主循环每 500ms 刷新；入口：设置 → 硬件与外设（或直接 `ed_ui_launch("hardware", ...)`）。

- 电源/电池（BQ27220，I2C 0x55）：开机初始化，实时显示电量、电压、电流、温度、剩余容量、健康度与充电状态；`ed_sys.battery_pct` 已接入真实电量。设置 LED 充电指示（V1.0）。
- 音频（ES8311 + NS4150B + 麦克风）：独立 FreeRTOS 音频任务，16kHz/16bit/2ch；开机提示音、全局点击/成功/错误提示音；硬件页可调音量（步进 10%）、播放测试音、录音 3 秒并回放（验证麦克风与扬声器）；音效/音量存 prefs `sound` / `volume`。
- 振动马达（GPIO8，LEDC PWM）：全局触摸按下轻振、AI/BOOT 按键反馈；硬件页可在“触感反馈”开关与直接测试；pref `haptic`。
- IMU BMI270（0x69）：初始化并启动 100Hz accel/gyro，硬件页实时显示加速度与角速度。
- 双磁力计 BMM150（0x11/0x12）：分别初始化（单颗缺失不影响另一颗），实时显示两路三轴磁场并计算方位角。
- 扩展槽：`bsp_subboard_init()` 后探测 0x50/0x51 EEPROM，显示左右槽是否插入模块。
- 状态灯：V1.0 初始化并随充电状态点亮；V1.2 显示“未配备”。
- 系统按键：保留 AI 键（GPIO7 短按返回/长按主页）与 BOOT 键（主页）轮询，并加触感反馈。
- 关机：硬件页“关机”调用 `bsp_power_set_shutdown(true)` + `bsp_power_enter_deep_sleep()`（GPIO57 拉低请求 SAM8108 断电）。
- USB-C 提供供电/充电、ROM 下载（BOOT+POWER）以及 ESP-Iris 的 USB CDC 控制台/数据链路（TinyUSB，由 `CONFIG_ESP_IRIS_TRANSPORT_USB=y` 启用）；UART0 仍作为主控制台日志输出（背面测试触点）。

### 5.5.1 左侧摄像头模块（`main/ed_camera.c` + `ed_screen_camera.c`）
- 入口：桌面内置应用「相机」（`ed_ui_launch("camera", ...)`），使用官方 `mosaico_module_mgr`/`mosaico_module_camera` 管理左侧 H2 槽位（EEPROM 0x50）与 OV3640 / SC101IOT 自动识别；相机进入时认领槽位，退出时停止流失并释放，支持插入/拔出后自动重试（700ms 间隔）。
- 采集链路：独立优先级 5、10KB 栈的 `camera` FreeRTOS 任务调用 `mosaico_camera_get_frame/return_frame` 获取 UYVY 帧；用 PPA 做中心 640×640 裁剪、旋转 270°、缩放至 480×480 RGB565（`mirror_x = camera_flip`，对应后置翻转校正），双缓冲写入 128 字节对齐的 PSRAM 缓冲；UI `tick` 只根据 `frame_seq` 请求重绘，`draw` 时拷贝当前帧并叠加控件，不阻塞主循环。
- 前置/后置：摄像头模组通过机械翻转在合拢（前置）与展开（后置）之间切换；左侧 H2 的 20 针已全部用于 DVP/控制/闪光灯/SCCB/电源，没有朝向检测引脚，模块也无霍尔或微动开关，官方 `camera_photo_app` 同样为手动 Front/Rear 切换。ESP-Droid 将右上角按钮做成「前置 / 后置」胶囊：前置 `camera_flip=0`、后置 `camera_flip=1`（PPA 水平镜像校正 180° 翻转后的画面），切换时 toast 并写入 prefs，重新进入自动恢复上次选择。
- 闪光灯：闪光灯按钮为**常亮手电筒模式**（GPIO34 低亮高灭，与 USB Serial/JTAG D+ 复用，由驱动在认领硬件时切为开漏并使能 `gpio_sleep_sel_dis`）；UI 仅切换 `ed_camera_set_flash()` 的目标状态并 toast「闪光灯已开启/已关闭」，实际 `mosaico_camera_flash_trigger` / `flash_stop` 由 `camera_task` 在每次 `get_frame` 前比较状态后串行执行，避免与持有驱动锁的 `get_frame` 争锁；`open_camera` 成功后立即按当前状态点亮，`close_camera`/停止流失时复位并熄灭；`camera_flash` 存 prefs，重新进入相机自动恢复。
- 拍照：快门异步请求，直接 `get_frame → convert_frame → return_frame`，随后以 `esp_new_jpeg` 硬件编码 RGB565 → JPEG（quality 80，≤256KB），保存到 `/nand/espdroid/photos/0001.jpg` 递增命名（最多 64 张），通过 LittleFS 正常文件接口读写；手电筒常亮期间曝光由传感器自动适应。`camera_flip` 存 prefs。
- 图库：图库页暂停预览采集转换，读取 JPEG 用 `esp_new_jpeg` 硬件解码回 480×480 RGB565；左右点击/滑动切图，右上角删除需二次确认；删除后重扫目录并更新状态。
- 异常与资源：未插模块或打开失败时界面显示“未检测到摄像头模块”和 H2 安装提示并后台重试；进入图库时 `camera_set_preview(false)` 仅丢弃帧不转换；退出相机、重启或关机前都会调用 `ed_camera_stop()` 归还帧并释放模块；PSRAM 缓冲在首次进入相机时懒分配（约 2×460KB 预览 + 2×256KB JPEG）。

### 5.5.2 性能优化（系统流畅度专项）
- **显示刷新流水线**：`main.c` 的 `panel_flush()` 改为异步 QSPI DMA：等待上一帧完成后只做 64-bit 字交换并立即发起新传输，不阻塞等待本帧完成；UI 渲染与上一帧面板传输重叠。重启/关机前调用 `panel_flush_wait()` 排空。整帧字节交换从逐像素 16-bit 循环改为 64 位并行交换（带对齐回退）。
- **软件渲染器 `ed_gfx.c`**：
  - 纯色填充使用 64-bit/32-bit 对齐批量写入；大块半透明填充（转场遮罩/暗化层）使用每通道 32/64 项查表混合，替代逐像素乘法与 `/255`。
  - 新增 `blend565()` 直接按 RGB565 5/6/5 通道做 8 位定点混合，替换所有逐像素 `/255` 与 8-bit 往返转换。
  - 圆角矩形/描边：内部直条走快速填充，仅圆角区域计算覆盖率；描边改为按边条+圆角区域绘制，不再扫描整块矩形内部。
  - 圆形按行计算满覆盖区间，仅边缘 1–2 像素做抗锯齿 sqrt；渐变圆角矩形同样按行分条。
  - 字体增加 3×64 字形直接映射缓存，命中后跳过 7600 字表的二分查找；文字绘制增加 scale=1/alpha=255 快路径。
  - 图标增加 16 槽哈希缓存；App 图标缩放由逐像素浮点双线性改为整数定点双线性（8×8 权重、5/6/5 通道直接插值）。
- **UI 与主循环**：各屏自身已完整铺满内容区，移除 `ed_ui_render()` 每帧重复的全屏底色填充；时钟/日期回调按秒/分钟缓存 `localtime/strftime` 结果，`ed_ui_tick` 的时钟检查降到 200ms 一次；主循环延时从 15ms 降到 2ms，触摸轮询限制为 4ms 一次（输入延迟约从 15–30ms 降至 4–8ms）；启动末段固定等待从 400ms 减至 200ms。
- **相机**：预览回调改为按行直接拷入内容区（裁剪中段 412 行），去掉屏幕侧 480×480 临时帧缓冲的二次拷贝，PSRAM 占用减少约 460KB。
- **编译优化**：`components/espdroid` 与 `main` 追加 `-O3`（不使用 `-funroll-loops`，避免代码膨胀与 I-Cache 压力；全局仍保持 `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=320`、PSRAM 250MHz）。
- 主机端渲染全部 43 张预览截图通过，肉眼对比无布局/颜色回归；真机帧率与启动耗时需在设备连接后实测。

### 5.5.3 内存管理优化
- **静态 PSRAM 大幅瘦身**：`.ext_ram.bss` 从 **728,920 字节降至 37,800 字节（约 -691KB）**。
  - 桌面每个应用项不再内嵌 24KB 自定义图标数组（8 项共 ~184KB），改为仅在 APK 实际带自定义图标时按需分配、刷新/退出时释放。
  - 相机图库缓冲（480×480 RGB565，~460KB）、应用管理图标缓冲（24KB）、未适配页图标缓冲（24KB）全部改为按需分配、离开页面释放。
- **大缓冲按生命周期释放**：
  - 相机服务进入时分配 2×460KB 预览帧缓冲 + 2×256KB JPEG 缓冲，退出相机时任务清理并全部释放（`release_resources()`），日志输出释放后的 PSRAM 空闲值；再次进入按需重新分配。
  - 录音缓冲从常驻 192KB 改为仅在录音回放期间临时分配，结束后立即释放。
  - 番茄阅读器退出时释放排版行缓存与翻页快照 `page_snap`（~460KB），重新进入时按需重建。
- **网络与解析零碎分配收敛**：
  - `ed_wifi_http_get()` 改为复用一块静态可增长 HTTP 响应缓冲（上限 512KB），调用方不再 `free(body)`，消除每次搜索/目录/章节请求的整块 malloc/realloc/free。
  - `ed_online` 章节正文缓冲按容量几何增长复用；切换书籍时释放。章节磁盘缓存直接 `fgets` 标题后 `fread` 到正文缓冲，去掉 `read_all` 临时整块分配与二次拷贝。
  - JSON 解析改为**单次解析块式 arena**（8KB 块按 8 字节对齐分配节点/键/字符串/数组）：对象和数组使用几何扩容，`json_free(root)` 一次释放全部块；普通无转义字符串直接在 arena 内拷贝，带转义字符串两遍扫描后精确一次分配，消除数百次小 `malloc/free` 及碎片。
  - 本地 TXT 打开改为两遍扫描：第一遍精确统计章节数，第二遍一次性分配章节标题/偏移/长度数组，去掉 64→128→256→512 的多轮扩容峰值；章节正文缓冲几何扩容复用。
- **可观测性**：启动完成后打印内部 RAM/PSRAM 的 free 与 largest free block；相机停止时打印释放后的 PSRAM 空闲值，便于真机核对。

### 5.5.4 设备端拼音搜索键盘（`ed_screen_fanqie.c` + `ed_pinyin.c`）
- 入口：书城搜索框、首页搜索图标、搜索页输入框均直接打开设备内置键盘；不再需要手机浏览器输入关键词（网页快速搜索仅作为可选附加入口保留）。
- 键盘布局：顶部返回 + 标题 + “拼音输入”；输入框显示已选中文查询和当前未上屏拼音（带下划线，右侧清除按钮）；候选栏一次显示 6 个候选字，左右箭头翻页；QWERTY 字母层 + `?123` 数字/符号层（数字/符号直接进入查询）；底部 `退格`、`空格`（有拼音时提交首候选）、`搜索`。
- 拼音输入流程：按完整音节输入（无声调，`ü` 用 `v` 代替）；如输入 `fan` 候选为“番 反 凡 繁 范 翻”，点选后把 UTF-8 汉字追加到查询并清空拼音，接着输入下一个音节。支持 `搜索` 键自动提交当前首候选并立即发起在线搜索，硬件/标题返回键优先关闭键盘。
- 数据来源与大小：`assets/pinyin.bin` 由 mozillazg/pinyin-data 的读音表结合 Google 常用汉字频率表生成，仅保留内嵌字库已有的常用字符，取每音节按使用频率排序的前 32 字；共 413 音节 / 7475 候选字，仅 21,566 字节，`ed_pinyin_load/ed_pinyin_count/ed_pinyin_at` 二分查找，零运行时内存分配。
- 手机网页 `web/index.html` 的上传/配网/可选快速搜索能力保持不变；没有手机连接时，设备自身也能完成搜索、选书、加书架与阅读。

### 5.6 设备屏幕键盘与配网（`ed_screen_wireless.c`）
- 三页状态机：`WP_OVERVIEW → WP_LIST → WP_PASS`。
- 进入列表 `start_scan()` 走 `ED_NET_WIFI_SCAN`；骨架屏在等待期间显示。
- 点加密网络进密码页；开放网络直接连接。手动添加网络分两步（SSID → 密码）。
- 键盘为 ASCII 两层（字母层含 Shift、数字/符号层），输入上限密码 71 字节、SSID 32 字节；密码要求至少 8 位。
- 连接成功后 toast 并回列表重新扫描；失败/超时（12s）在密码页显示错误。
- 从番茄直接进入时 `w.direct=true`，列表页返回键直接回桌面而不是无线总览。

---

## 6. UI 设计规范

目标观感：干净、克制、原生工具感，**去 AI 味**（避免渐变光斑、橙色渐变横幅、泛用大圆角气泡、廉价投影）。

- 配色：
  - 背景 `#F4F2EE`（暖白纸感），卡片 `#FFFFFF`，细描边 `#E8E4DD`
  - 主文字 `#1C1B19`，次文字 `#78736C`
  - 品牌橙 `#E8502A`（按压/深色 `#B83A1A`），浅橙底 `#FBE9E2`
  - 成功绿 `#1E8E5A`，警示琥珀 `#C47A1A`，错误红 `#D1432A`
- 圆角：卡片 14px，按钮/输入框 10–12px，封面 8–10px；键盘键帽 7–8px；不要满屏 20+ 大圆角。
- 顶部：状态栏黑底 30px（内容左右内缩 42px 避让圆角）；应用头部白底 + 底部 1px 细线，标题 20–24px 墨色，不使用彩色渐变头。
- 底部：Tab 栏白底 + 顶部分隔线 + 橙色滑动指示条；系统导航栏黑底固定 38px。
- 字体：只使用内置 `font16/20/24.bin`，所有 UI 文案字符必须已在字库中（新增文案后先跑字库覆盖检查）。字库覆盖 GB2312 + 常用符号。
- 图标：`ed_icon_draw(name, ...)`，名称在 `tools/gen_icons.py` 中定义并生成 `ui_icons.bin`（如 `back/home/recents/wifi/battery/search/book/star/user/lock/refresh/check/plus/arrow_right/arrow_left/camera/flash/flip/gallery/...`）。新增图标必须改脚本并重新生成，不能运行时凭空引用。
- 相机页：全屏取景，内容区上方/下方使用半透明黑色控制条；顶部返回/传感器信息胶囊/闪光灯/「前置·后置」切换胶囊（含 flip 图标与文字，后置为橙色高亮），底部左侧图库入口（带数量角标）、中间快门（白环 + 内圆）、右侧照片计数；图库页顶部返回/文件名与大小/删除，底部页码，删除确认使用居中深色卡片。模块为机械翻转（合拢=前置、展开=后置），H2 接口没有前/后检测信号，因此按官方 camera_photo_app 方式手动切换并明确标注：前置 `camera_flip=0`（不额外水平镜像），后置 `camera_flip=1`（PPA `mirror_x=true` 校正翻转后的画面），选择写入 prefs 并在重新进入时恢复。
- 列表底部必须留 22–28px 滚动余量，避免最后一行被 Tab/底栏半截裁切；明显截断处用 `ed_text_draw_ellipsis`。
- 封面颜色由 id 哈希调色板（`ed_online_colors`）生成，不使用网络图片（无 TLS/图片解码成本）。
- 动效（需在对应页面 `.tick` 中推进并 `ed_ui_invalidate()`）：
  - 全局切换 app 淡入（`ed_ui.c` `s_fade_ms`，仅覆盖内容区）
  - Toast 上滑淡入；桌面图标缩放按压 + 入场缓动
  - 番茄 Tab 指示条滑动（`tab_anim`，十分之一单位）、滚动惯性（`scroll_vel`，16ms 步进，摩擦 86%）
  - 阅读器菜单上下滑入（`menu_p` 0..100，约 160ms）、设置面板上滑（`sheet_p` 0..100，约 160ms）、翻页滑动过渡（`page_slide/page_ms` 200ms，旧页面快照 + 缓动平移）
  - 无线扫描骨架屏交替着色、密码光标闪烁、页面切换淡入、连接中动画点

---

## 7. 开发约定与踩坑清单

1. **不要改设备端 `main_app` 之外的分区**；烧录地址永远是 `0x210000`（官方布局）或按文档单独说明。
2. 新增/修改 UI 文案后先检查字库覆盖，缺失字会显示空白或方块。
3. IDF 6.2 没有 cJSON、没有 miniz；JSON 用 `ed_json.c`，ZIP 解压用 `stb_image.h` 的 zlib。
4. 所有在线请求用 `http://`，不要引入 HTTPS。
5. `snprintf(dst, ..., "%s", src)` 若 src 指向 dst 自身会触发 `-Werror=restrict`，需要先拷到临时缓冲。
6. 设备代码启用 `-Werror` 部分警告：`-Wno-error=format-truncation/-format-overflow` 已在 CMake 中放开，其余警告尽量清零。
7. 动画 tick 中不要做阻塞耗时操作；网络/解析走 `ed_ui_request_net`：先渲染 loading 帧再处理。
8. 设备端主循环/触摸同步：触摸在渲染循环中处理，`ed_ui_busy` 为真时忽略输入。
9. 主机渲染与设备共用 `components/espdroid`，但 `ed_sys` 行为不同（主机 STA 恒可连、WiFi 扫描返回模拟 AP、网页请求为空）；不要依赖主机特有行为。
10. 中文路径导致 binutils 失败，设备构建必须走 ASCII 镜像目录；不要删除镜像里的 `managed_components`（除非重新拉依赖）。
11. 新增源文件要同步加进 `components/espdroid/CMakeLists.txt`（设备与主机编译列表）。
12. 官方文档为硬件/BSP 权威依据；V1.2 与 V1.0 引脚和模块差异以主板丝印为准。
13. 摄像头模块只能插左侧 H2；GPIO33/34 与 USB Serial/JTAG 复用，必须保持 `ESP_CONSOLE_SECONDARY_NONE`（不要打开 USB Serial/JTAG 控制台）。相机运行期间不要同时访问左侧槽位 EEPROM/I2C；退出页面会释放槽位。
14. 摄像头帧不要在 UI 线程里同步等待；统一通过 `ed_camera` 后台任务 + 状态快照 + `frame_seq` 驱动重绘。不要持有相机帧超过一次 `return_frame`，退出/重启前必须停流并释放。

---

## 8. 发布前检查清单

- [ ] 主机渲染通过且预览截图已刷新（重点看顶部圆角安全区、底部裁切、长标题省略）。
- [ ] `--online-test` 验证搜索、目录翻页、正文读取与缓存正常。
- [ ] 新增中文在字库覆盖检查中全部通过。
- [ ] 官方布局固件编译成功，文件大小 < 13,248K（`main_app` 分区限制）。
- [ ] 仅烧录 `0x210000`，确认官方 bootloader/分区表/vibe_mode 未被覆盖。
- [ ] 真机验证：短按 POWER 启动 ESP-Droid；长按 POWER 进入官方 Vibe Mode；屏幕 Wi-Fi 直连流程可完成连接。
- [ ] 真机验证相机：左侧 H2 插入 OV3640 或 SC101IOT，进入「相机」出现实时预览；点击闪光灯后模块补光灯立即常亮并 toast「闪光灯已开启」，再次点击熄灭（COM5 日志出现 `camera flash on/off`）；镜像切换、快门拍照后 `/nand/espdroid/photos/` 生成 JPEG；退出相机补光灯熄灭；图库可浏览并删除；未插模块时显示 H2 提示并自动重试。
- [ ] 真机性能验证：转场/滚动/翻页无明显掉帧，触摸响应及时；相机预览流畅；启动耗时与连续渲染耗时记录正常。
- [ ] 真机内存验证：查看启动日志 `heap after boot` 的内部 RAM/PSRAM 余量；进入并退出相机后日志 `frame buffers released (psram free=...)` 确认缓冲已归还；连续搜索/翻章后 PSRAM 最大空闲块稳定无明显下降。
- [ ] 真机搜索验证：不连手机，设备书城搜索页输入 `dou` → 选“斗”，`po` → 选“破”，点搜索能返回结果；候选翻页、退格、清除、数字/符号层和硬件返回键正常。
