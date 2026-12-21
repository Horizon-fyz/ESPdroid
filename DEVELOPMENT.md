# ESP-Droid 开发文档（ESP32-S31 / ESP-Mosaico）

本项目为乐鑫 **ESP-Mosaico（ESP32-S31）** 开发的 Android 兼容迷你系统。界面与交互基于自绘 2D 渲染，核心功能是接入番茄免费小说书城，实现 Wi-Fi 在线搜索、目录加载、章节阅读，并保留本地公版书与 APK 兼容层演示。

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

注意：在 Vibe Mode 中安装新的 IDEA 可能会覆盖 `main_app`，届时需要重新刷入 `firmware/espdroid-main_app-official-layout.bin`。

官方固件包（浏览器下载，如本地丢失可重新下载）：
- 页面：https://mosaico.ai/zh-hans/firmware
- 分区文件接口：`https://mosaico.ai/api/v1/firmware/7/partitions/<0..5>/download`
- 顺序：bootloader.bin(0x2000)、partition-table.bin(0x8000)、ota_data_initial.bin(0x9000)、vibe-mode.bin(0x20000)、main_app.bin(0x210000)、ui_apps.bin(0xF00000)。

---

## 3. 目录结构

```text
components/espdroid/
  include/            ed_gfx.h / ed_sys.h / ed_ui.h / ed_online.h / ed_json.h
                      ed_books.h / ed_apk.h / ed_apps.h / ed_assets.h
  src/
    ed_gfx.c          画布、矩形/圆角/圆形/渐变、UTF-8 字体渲染、图标、封面
    ed_prefs.c        键值持久化（/nand/espdroid/prefs.txt）
    ed_books.c        本地公版书（books.bin）读取与章节
    ed_json.c         极简 JSON DOM 解析（无 cJSON）
    ed_online.c       书城 API、搜索、书架、目录、正文缓存、Cookie
    ed_assets.c       内嵌资源加载
    ed_apk.c          APK 解析（ZIP/AXML/ARSC/图标）
    ed_apps.c         应用列表/安装/刷新
    ed_ui.c           外壳：状态栏/导航栏/Toast/Busy/最近任务/全局淡入/挂起网络任务
    ed_launcher.c     桌面（时钟、应用网格、继续阅读卡片）
    ed_screen_fanqie.c 番茄阅读器（书架/书城/搜索/详情/目录/阅读器/我的）
    ed_screen_manager.c 应用管理
    ed_screen_wireless.c 网络与传输（热点说明 + Wi-Fi 扫描 + 屏幕键盘密码连接）
    ed_screen_settings.c 设置
    ed_screen_unsupported.c 未适配应用页
  assets/             font16/20/24.bin、books.bin、ui_icons.bin、app_icons.bin
  third_party/        stb_image.h
main/
  main.c              BSP 显示/触摸/按键/NAND/主循环、ed_sys 回调接线
  ed_wifi.c/.h        AP 热点 + HTTP 服务 + STA 联网 + 扫描 + HTTP GET + 配置
  ed_hw.c/.h          板载硬件服务：电池计、音频/麦克风、振动马达、IMU、双磁力计、扩展槽、LED、关机
  web/index.html      手机网页：上传 APK、配网、Cookie、快速搜索
host/
  host_main.c         主机渲染与测试（fake platform、fixtures）
  fixtures/           抓取的 API 响应（search/book/book_p2/chapter1.json）
tools/
  build.ps1           推送镜像到 ASCII 目录并用 IDF 6.2 构建
  gen_fonts.py / gen_books.py / gen_icons.py  资源生成
preview/              主机渲染 PNG 预览
firmware/             构建产物（含官方布局 main_app 固件）
```

---

## 4. 构建环境

已验证环境（Windows PowerShell 5）：
- ESP-IDF 6.2（含 esp32s31 预览目标）：`F:\.espressif\esp-idf-s31`，命令必须带 `--preview`
- 工具链根目录：`C:\Espressif`
- Python 环境：`C:\Espressif\python_env\idf6.2_py3.11_env\Scripts\python.exe`
- 工作区路径含中文，binutils 会失败，**必须镜像到 ASCII 目录再编译**。

### 4.1 独立完整固件（备用形态）

```powershell
powershell -ExecutionPolicy Bypass -File tools\build.ps1 -Merge
```

输出到 `firmware/espdroid-esp32s31-merged.bin` 等（使用仓库根目录 `partitions.csv`，分区表偏移 0x9000，factory @0x20000）。该形态与官方 Vibe Mode 不共存。

### 4.2 官方布局应用（当前设备使用的形态）

构建目录 `C:\espdroid_build_official` 的配置与工作区不同，不要被 `tools\build.ps1` 覆盖：
- `partitions.csv` 必须为官方布局：
  `otadata 0x9000 8K`、`phy_init 0xb000 4K`、`sysmeta 0xc000 80K`、`vibe_mode app/test 0x20000 1792K`、`coredump 0x1e0000 128K`、`nvs 0x200000 64K`、`main_app app/ota_0 0x210000 13248K`、`ui_apps data/64 0xf00000 1M`
- `sdkconfig.defaults`：`CONFIG_PARTITION_TABLE_OFFSET=0x8000`（工作区默认是 0x9000）
- 同步源码后执行 `idf.py --preview build`，产物 `build/espdroid.bin` 复制为 `firmware/espdroid-main_app-official-layout.bin`。

烧录只写 `main_app`：

```powershell
$py = "C:\Espressif\python_env\idf6.2_py3.11_env\Scripts\python.exe"
& $py -m esptool --chip esp32s31 -p COM10 -b 460800 --before default-reset --after hard-reset `
  write-flash --flash-mode dio --flash-freq 80m --flash-size 16MB `
  0x210000 C:\espdroid_build_official\build\espdroid.bin
```

- 正常启动 ESP-Droid 后 USB 串口不会枚举（程序未启用 USB），这是正常的；下一次更新需重新按 BOOT+POWER 进下载模式。
- Windows 下 USB-CDC 端口偶发 `ClearCommError (PermissionError 13)`：先用 pyserial 以 115200 打开一次切换 DTR/RTS 并关闭，再重试 esptool 即可。
- 官方固件 + 本应用切换：短按 POWER → ESP-Droid；长按 POWER → 官方 Vibe Mode。

### 4.3 主机端渲染与测试（无需设备）

主机镜像目录：`C:\espdroid_build`（robocopy 排除 build/managed_components/preview/firmware/host_data 等）。
编译器：w64devkit（`C:\Users\FYZ\AppData\Local\Temp\w64devkit\w64devkit\bin`，需加入 PATH）。

```powershell
$env:PATH = "C:\Users\FYZ\AppData\Local\Temp\w64devkit\w64devkit\bin;" + $env:PATH
Set-Location C:\espdroid_build
gcc -O2 -std=c11 -w -I components/espdroid/include -I components/espdroid/third_party `
  host/host_main.c components/espdroid/src/*.c -lm -o host_render.exe
Remove-Item -Recurse -Force host_data,host_out -ErrorAction SilentlyContinue
.\host_render.exe components/espdroid/assets host_out
python C:\Users\FYZ\AppData\Local\Temp\ed_ppm2png.py C:\espdroid_build\host_out "d:\代码\ESP-Android\preview"
```

（`ed_ppm2png.py` 只是用 PIL 把 `host_out/*.ppm` 转 PNG 的辅助脚本；系统 `python` 需带 Pillow。）

其他模式：
- `host_render.exe components/espdroid/assets host_out --online-test`：验证搜索/目录/正文解析（读 `host/fixtures`）。
- `--install-apk <path>`：验证 APK 解析安装。
- 主机端 `--online-test` 会写入 `host_data`；为得到确定的截图，渲染前先删除 `host_data` 与 `host_out`。

主机截图编号（`preview/`）：
- `01` 开机、`02` 桌面、`03–13` 番茄本地阅读/书城/详情/我的
- `14–15` 应用管理、`16` 无线网络总览、`17–19` 设置/未适配页
- `20–26` 在线书城：搜索、结果、在线详情、在线阅读、菜单、目录
- `27` 扫描骨架屏、`28` Wi-Fi 列表、`29` 密码输入页、`30` 键盘输入完成、`31` 连接成功
- `32` 硬件页（电池/音频/振动）、`33` 硬件页（IMU/双磁力计）、`34` 硬件页（扩展槽/按键/关机）

---

## 5. 架构与数据流

### 5.1 平台抽象 `ed_sys_t`
`components/espdroid` 不直接依赖 ESP-IDF 外设，所有平台能力通过 `ed_sys` 回调注入（设备端在 `main/main.c` 接线，主机端在 `host/host_main.c` 提供桩）：
- 显示/亮度/电量/时钟、存储信息、重启
- AP 热点：`wifi_active/wifi_start/wifi_stop/wifi_ssid/wifi_ip`
- STA：`sta_connected/sta_ip/sta_ssid`，以及 `sta_scan(out, max)`、`sta_connect(ssid, pass)`
- `http_get(url, out_len, timeout_ms)`：返回 malloc 字符串，调用方 free
- `take_request`：手机网页队列请求（1=APK，3=快速搜索关键词）

设备端 STA 模式下 `ed_wifi.c` 使用 `esp_http_client`，所有在线接口走 `http://www.luosu.top`（纯 HTTP，避免证书问题）。

### 5.2 阻塞操作与主循环
`main.c` 主循环顺序：`ed_ui_tick(dt)` → 若 dirty 则渲染并刷新面板 → 处理挂起安装 → 处理挂起网络任务 → 处理网页快速搜索 → `vTaskDelay(15ms)`。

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
- 离开无线网络页会关闭 AP，但配置好的 STA 保持在线。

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
- USB-C 仅用于供电/充电与 ROM 下载（BOOT+POWER）；应用运行时不启用 USB CDC，因此不枚举串口。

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
- 字体：只使用内置 `font16/20/24.bin`，所有 UI 文案字符必须已在字库中（新增文案后先跑字库覆盖检查）。字库覆盖 GB2312 + 常用符号 + 书籍字符。
- 图标：`ed_icon_draw(name, ...)`，名称在 `tools/gen_icons.py` 中定义并生成 `ui_icons.bin`（如 `back/home/recents/wifi/battery/search/book/star/user/lock/refresh/check/plus/arrow_right/arrow_left/...`）。新增图标必须改脚本并重新生成，不能运行时凭空引用。
- 列表底部必须留 22–28px 滚动余量，避免最后一行被 Tab/底栏半截裁切；明显截断处用 `ed_text_draw_ellipsis`。
- 封面颜色由 id 哈希调色板（`ed_online_colors`）或本地书自带配色，不使用网络图片（无 TLS/图片解码成本）。
- 动效（需在对应页面 `.tick` 中推进并 `ed_ui_invalidate()`）：
  - 全局切换 app 淡入（`ed_ui.c` `s_fade_ms`，仅覆盖内容区）
  - Toast 上滑淡入；桌面图标缩放按压 + 入场缓动
  - 番茄 Tab 指示条滑动（`tab_anim`，十分之一单位）、滚动惯性（`scroll_vel`，16ms 步进，摩擦 86%）
  - 阅读器菜单上下滑入（`menu_p` 0..100，约 160ms）、翻页轻滑过渡（`page_slide/page_ms` 150ms）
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

---

## 8. 发布前检查清单

- [ ] 主机渲染通过且预览截图已刷新（重点看顶部圆角安全区、底部裁切、长标题省略）。
- [ ] `--online-test` 验证搜索、目录翻页、正文读取与缓存正常。
- [ ] 新增中文在字库覆盖检查中全部通过。
- [ ] 官方布局固件编译成功，文件大小 < 13,248K（`main_app` 分区限制）。
- [ ] 仅烧录 `0x210000`，确认官方 bootloader/分区表/vibe_mode 未被覆盖。
- [ ] 真机验证：短按 POWER 启动 ESP-Droid；长按 POWER 进入官方 Vibe Mode；屏幕 Wi-Fi 直连流程可完成连接。
