# ble_navi：D133 BLE 导航画面接收端

D133 作为 BLE 外设（GATT Server），接收手机或电脑发来的导航画面（JPEG / RGB565 / 1bpp 转向图标）和路名文本，用 VE 硬解、GE 送显。

蓝牙链路全部使用 SDK 原厂组件，这个包不修改任何原厂文件：

- AIC8800 驱动在 WiFi 上电时拉一次 `AIC_DEV_AIC8800_BT_RST_GPIO`（demo88 上是 PD.6）。
- 随后 `rwnx_fdrv_init → aicbt_init` 通过 SDIO 下载 BT patch，并把 BT 配到 UART，1.5 Mbps，带流控。
- 原厂 NimBLE（`packages/third-party/nimble`）经 UART2 的 H4 协议与 BT 通信，硬件流控 PA.2/PA.3。

## 文件

| 文件 | 作用 |
|---|---|
| `ble_port_nimble.c` | GATT 表、广播，以及 MTU / DLE / 2M PHY / 连接间隔的协商 |
| `ble_service.c` | 分发收到的数据，msh 命令 `ble_navi` |
| `ble_img_rx.c` | BNP 协议重组：位图、缺包区间、断点续传、CRC32 |
| `chronos_nav.c` | Chronos App 导航协议，移植自 fbiego/chronos-esp32 @9cb9269（MIT） |
| `disp_sink.c` | MPP JPEG 硬解，GE 贴图到 framebuffer |
| `web/` | Web Bluetooth 发送端，带分块图、吞吐曲线和模拟模式 |

## 使用

1. 烧录后在串口等待打印 `rwnx_fdrv_init exit`，然后执行 `ble_navi start`。设备开始广播 `D133-Navi`。
2. 在电脑上执行 `cd packages/third-party/ble_navi/web && python3 -m http.server 8000`。
3. 用 Chrome 或 Edge 打开 `http://localhost:8000`，点“连接开发板”，再发送一帧。
4. 在串口执行 `ble_navi`，查看 MTU、PHY、连接间隔、帧数、重传和显示统计。

导航画面请用 JPEG 格式：一帧 1024×600 约 20–60 KB。同样尺寸的 RGB565 原始数据有 1.2 MB，传一帧要十几秒。

如果 `ble_navi start` 之后串口出现 `host reset` 或 HCI 超时，先用原厂工具 `bt_test -c 01 03 0c 00`（HCI_Reset）确认控制器有响应。

## 尔雅 BLE 导航协议（领骑摩托 App）

打开 `BLE_NAVI_ERYA`（默认打开）后，设备同时实现《尔雅 BLE 导航协议》Ver 1.2，可以直接用“领骑摩托” App 投屏。实现在 `erya_proto.c`（协议、分帧、拼图）和 `erya_json.c`（基于 SDK 的 cJSON），主机测试在 `tools/`（`make -C tools erya`）。

- 设备名为 `EY_` 加蓝牙 MAC，例如 `EY_6C21A22E66B8`。广播里带服务 UUID 0xAAA0。
- AAA5：手机连上后读到 `<MAC>&<车型key>`，未连接时为 `0`。手机写入 0x00（安卓）或 0x01（苹果）后，设备在 AAA4 通知 `-3`（仅 BLE），并在 AAA6 下发图片格式。
- AAA7：EB 帧，JPEG 按包序号拼接；AAA8：EY 帧，导航文字。
- 收齐的 JPEG 由 VE 硬解后显示在 (`BLE_NAVI_ERYA_DISP_X`, `BLE_NAVI_ERYA_DISP_Y`)；导航文字交给 `disp_ui_nav_update()`。
- 串口执行 `ble_navi` 时，会多打印一行 `erya ...` 统计（图片成功/丢弃、包数、最后一张的大小和耗时）。

**车型 key：** 协议要求 AAA5 里带尔雅发放的车型 key（`BLE_NAVI_ERYA_MODEL_KEY`，默认空）。没有正式 key 时 App 可能拒绝投屏，需要通过商务向尔雅申请。

**文档里没写明、按假设实现的部分：** 服务 UUID 取 0xAAA0（`BLE_NAVI_ERYA_SVC_UUID` 可改）；AAA1～AAAA 全部开放读、写、无响应写和通知；AAA7/AAA8 按字节流解析，所以 App 一个包拆成多次写入或一次写入带多个包都能处理。

### 尔雅协议网页发送端（电脑扮演领骑摩托 App）

`web/erya.html`（与 `index.html` 同一个服务，页头有互相跳转的链接）：

1. 连接 `EY_` 设备，读 AAA5（MAC & 车型 key），写手机类型，收 AAA4 `-3` 和 AAA6 图片格式。车型 key 为空时照样继续，便于在激活前开发。
2. 按 AAA6 给的宽高和质量（q−100 → JPEG 质量）编码示例导航画面或本地图片，按 MTU 切成 EB 包写 AAA7；可连续发送，模拟导航刷新。MTU 从同一固件的 BNP 状态特征读取。
3. 表单填写 `fun:navi` 的字段，组 EY 帧写 AAA8。

协议没有逐包确认，页面显示的是浏览器写入成功的包；设备是否拼好整张图，看串口 `[erya] AAA7 picture complete` 或 `ble_navi` 的 `pics ok`。

测试（`tools/`）：`make erya` 测固件引擎；`make erya-web` 用 `erya_sender.js` 组包、经 `erya_replay` 交给固件代码比对；`make erya-ui` 在 jsdom 里点完整个页面（假 BLE 设备），记录的写入再交给固件代码回放（一次性准备：`npm i --prefix tools jsdom@24 @napi-rs/canvas`）。

## 帧率：测量、调参与 10 fps 目标

每张图的时间 = 手机两张图之间的空档 + 图的字节数 ÷ 链路速度。板子这边能调的有三样：图的大小（AAA6 的 w/h/q）、连接参数、显示端的延迟。

**看现在多少帧。** 串口执行 `ble_navi`，会多出这几行：

- `erya rate (last 16 pictures)`：最近 16 张图的平均帧率、链路速度、每张字节数，以及接收时间和空档。
- `erya tune`：帧率目标和当前向手机要的尺寸。
- `hci uart rx`：HCI 串口占 1.5 Mbps 的百分比。隔一秒连续执行两次 `ble_navi` 才有这个数。
- `disp latency`：从收齐一张图到交给屏幕的毫秒数，以及因为有更新的图而跳过的张数。

每张图的 `picture complete` 行还会打印每个连接事件的包数（`pkts/event`）、空档和当前 fps。`ble_navi log <n>` 改成每 n 张图打印一次。

**帧率目标。** Kconfig 里的 `BLE_NAVI_ERYA_TARGET_FPS`，也可以在运行时用 `ble_navi fps <n>` 改，0 表示关闭。打开后，板子按实测的链路速度和空档，在 `BLE_NAVI_ERYA_PIC_W × _H` 以下挑一个能达到目标的最大尺寸。候选尺寸都是 16 的倍数，宽高比和原尺寸相差不超过 3%。选好后通过 AAA6 发给手机，日志打印 `[erya] tune: ...`。链路变快时会把尺寸调回去。用 `ble_navi pic` 手动设尺寸会关闭帧率目标。

**链路参数，运行时试，不用重新编译：**

| 命令 | 作用 |
|---|---|
| `ble_navi conn <min> <max> [lat] [to]` | 走 LL 层请求连接间隔，单位 1.25 ms（6 即 7.5 ms） |
| `ble_navi l2cap <min> <max> [lat] [to]` | 同样的参数改走 L2CAP 信令，由手机的协议栈决定是否接受 |
| `ble_navi ce <n>` | 下一次请求带的 max_ce_len（0 或 65535） |

结果看 `[nimble] conn update ... (answer to our request / phone's own, HCI 0x.. 含义)`。手机自己提出的连接间隔范围打印为 `[nimble] phone asks conn interval`。打开 `BLE_NAVI_CONN_ANSWER_SHORTEST` 后，板子会回复这个范围里最短的间隔。实际协商出的数据长度打印为 `[nimble] data length: tx .. rx ..`；没有这一行，说明链路一直是默认的 27 字节。

一次只改一个变量，每改一项看几张图的 `pkts/event` 和 fps。

## 画质和帧率：取真实画面，离线对比（尔雅路线）

尔雅 App 把 JPEG 编好发来，板子只能在连接时通过 AAA6 指定 `w`、`h`、`q`、`420/422`，所以每张图的字节数板子改不了。
帧率 = 1000 / (空档 + 字节数 ÷ 链路速度)。同样的字节下想要更好的画面，只能靠选对参数，和解码后的处理。
下面的流程用手机真实发来的图做对比，不靠估算。

1. 板子：连上手机，串口执行 `ble_navi save`，等到出现 `[save] kept a ...`，再执行 `ble_navi dump`。
   17 KB 的图约 2 秒打完，每行带序号和 CRC16。
2. 电脑：把终端日志存成文本，`python3 tools/pic_dump_decode.py log.txt -o out`。
   有丢行或被其他线程打断的行，会列出行号，再执行一次 `ble_navi dump` 把输出接在后面即可。
3. 看手机到底用了什么质量：`python3 tools/jpeg_rd_study.py --calibrate out/pic_1_640x384.jpg`。
   这一步核对"JPEG 质量 = q − 100"是否成立，以及是不是标准 libjpeg 量化表和 4:2:0。
4. 扫参数：拿一张手机地图的无损截图（800×480）当参照，
   `python3 tools/jpeg_rd_study.py map.png --link-kbps 70 --gap-ms 12 --save-dir best`。
   输出每档字节数、估算帧率、上屏后的 PSNR / SSIM，并给出每个帧率目标下最好的一档，PNG 要用眼睛再看一遍。
5. 可选的去块效应程序：`tools/build_deblockers.sh` 编出 `knusperli` 和 `jpegqs`，放进 PATH 后加 `--post none,knusperli,jpegqs`。

`make -C tools dump capture study` 是这几个工具的自测（需要 gcc、python3、pillow、numpy、scikit-image）。

**参照的开源项目**

| 项目 | 许可 | 用途 |
|---|---|---|
| google/knusperli | Apache-2.0 | 把量化后的 DCT 系数当作区间，选使块边界最平滑的值，去块效应解码器 |
| ilyakurdyukov/jpeg-quantsmooth | LGPL-2.1 | 按量化表恢复 DCT 系数，去伪影，依赖 libjpeg，软件解码 |
| bitbank2/JPEGDEC | Apache-2.0 | 可移植的基线 JPEG 解码器，支持 1/2、1/4、1/8 缩小，要自己做软件解码加后处理时的底座 |
| phoboslab/qoi | MIT | 简单快速的无损格式，自有 BNP 协议里平涂地图的候选，尔雅路线用不上 |
| NordicPlayground/nrf52-ble-image-transfer-demo | 见仓库 | 手机端接 BLE 图传的参考，含 Android 和 iOS 的 App |

**没有量化的地方**

- 板子上的 JPEG 是 VE 硬解，进 LVGL 图像缓存，再由 LVGL 拉伸。要做解码后处理，就要有私有的 CMA 缓冲，之前因为挤占 UI 的图片缓存放弃过，640×384 上风险更大。
- jpegqs 要在系数层面处理，必须软件解码，D133 上的速度和占用没有测过，LGPL 对固件的影响也要先确认。
- `jpeg_rd_study.py --synthetic` 只是证明工具能跑，不是结论，真实地图要用真实画面。

### 解码后增强（pic_enh）：评估结果，没有接进固件

自己写了一个整数、原地处理的 RGB565 增强：3×3 西格玛滤波去噪，再做带"不超出邻域范围"限制的边缘锐化（`pic_enh.c`，
`make -C tools enh` 与整图朴素实现逐像素比对）。`tools/enh_tune.py` 直接调用这份 C 代码，在合成地图上搜索参数。

结果：SSIM 约 +0.017，肉眼看 352×208、q=120 的前后几乎没有区别。细线和小字在 JPEG 压缩时已经丢了，后处理找不回来；
色边（4:2:0 的色度渗出）也不会因此消失。所以没有挂到 `lv_mpp_dec` 上：它要改原厂文件，还要在 LVGL 线程里多占 CPU，
而 CPU 占用本身可能拖慢蓝牙接收。真实地图的结论要用真实画面再跑一次 `enh_tune.py`，再决定。

4:2:2 对 4:2:0（合成地图）：字节多约 10%，SSIM +0.002～0.007，和把 q 提高一档的性价比相当，没有明显优势。
