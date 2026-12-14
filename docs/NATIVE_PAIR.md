# Film3DS 自然场景采集与显影回放

仅在 AE_PROBE 测试版提供，使用后置 1。测试文件保留在 SD 的 3ds/Film3DS/debug 下，可能含原始照片和拍摄时间。不会自动上传。不要拍摄隐私信息。建议保留至少 100 MB 空间。无需灰卡、色卡或设定 ISO、快门。不要选 All 或 D。

## 采集一次

1. 启动 FilmNativePair-v2.3dsx，保持相机关闭。点 VIEW 左上 RAW15 或底部当前页签，按左切到 I 组 ISP native pairs，按 A。
2. 固定设备，对准有暗部纹理、彩色物体和亮窗的静止场景，按 A 确认。保持不动直至结束。B 可中止。出现 Restore unverified 时按 START 退出并重启，保留失败记录。
3. 取回整个 debug/AE/时间戳_I 目录。每次一个场景，共 15 份无头 YUYV422 和 15 份 DNG。先连拍四次 0，依次拍 -1 至 -5、+1 至 +5，最后回零一次。每张取 40 帧的最后一张预览。每次只需一组。需要验证另一种光源时再在不同自然光线下单独运行。档位不能直接换算为 EV。

每组检查 CAMU 与现有 cam:c 会话的校准读取结果，保留失败代码。读取前后 CCM 字节、2332 参考字、Gamma、部分镜头校正与 ISP 配置。字节按大端合成，只有参考字吻合才列出候选。逐项读取并非原子操作。预览与 RAW 先后曝光，寄存器相同也不能证明同一时刻。原生图只提供相对参考。图像移动、照明变化和自动增益均会污染噪声估计。报告只在相邻零档寄存器一致且像素不相同时给出差分统计，需检查分块漂移。无可用对照时保留空列表。

## 设备回放

在暗房选已有 DNG，选择明确的 LUT，按 A 完成预览，移动到 Grain backend，同时按 SELECT 和 Y。单按 Y 保留原 PICA Lab，单按 SELECT 是原有预览保存功能。测试以默认显影参数、当前 LUT、原尺寸、固定种子运行，分无颗粒与 0.35 颗粒两组。各三对 CPU/GPU，按对交替顺序。导出 12 个独立 JPEG 到 debug/replay-时间戳。B 在下一次开始前中止。取回完整目录。

计时包括原件读取校验、RAW 解码、LUT 重新载入、显影、JPEG 编码及写入关闭。包含应用缓存清空后的 LUT 读取，不清设备文件缓存。内存值为写入后的快照。单独比较输出 CRC 和 JPEG 误差。报告不自动据速度决定后端，也不把总耗时差当作纯 GPU 加速。

## Mac 报告

在 FilmAEProbe 根目录，使用 requirements-offline.txt 对应环境。可选的 --cubes 需要已构建的 build/offline-scene。输出路径应在证据目录之外。

```sh
py=build/offline-env/bin/python
"$py" tools/native_audit.py "$pair" > pair.json
"$py" tools/native_audit.py "$pair" --cubes "$luts"/*.cube > looks.json
"$py" tools/native_audit.py "$replay" > replay.json
```

只接受完整 I 组、原生历史 F 组或独立回放。--cubes 比较默认、Batch20 试验矩阵、按绿色归一化的 AWB 和组合。使用 4800 个共享位置，三档显影 EV，记录端点占比。端点包含任一通道为 0 或 65535，不能单独证明传感器饱和。无校准真值时不写入生产描述档。F 组只有亮度预览，不能代替原生彩色参考。


## 全档扫描

旧 native_audit.py --cubes 只用于三档快速对照。全档测试在本机编译 make build/ev-grid 后运行，输出到新目录。

```sh
"$py" tools/ev_grid.py "$pair" "$out" --cubes "$luts"/*.cube
"$py" tools/ev_report.py "$out"
```

57 个点包含正式界面 ±4 EV 的 25 个三分之一档及 ±5 EV 的 41 个四分之一档，重叠点只计算一次。stress=True 的 8 个点在合法配方边界外调整线性场景输入。每次从原始场景计算。levels.csv 的端点按 4800 个位置计算，色差使用其中固定 300 个位置。pairs.csv 包含无 LUT 对照。stable=False 和空值须单列。测试停在 RGB16，不包含颗粒和 JPEG。原生测光档与显影 EV 分列，不能相互替代。

## LUT 输入越界和输出触顶

用 make build/lut-limits 编译只在主机启用的观察器。使用同一组自然场景和上述全档结果运行以下命令。

```sh
"$py" tools/lut_limits.py "$pair" "$out" "$limits"
```

按每张稳定原片的默认 ISP、每款 LUT 和每个曝光点运行 15 组设置。包括零调节，RAW 中间调 ±2.5、输出中间调 ±1、饱和度 ±1 的六种单项极值以及八种联合极值。未穷举所有连续参数。位置与全档网格间隔取样的 1200 点一致，基准逐项核对高低端点计数。观察器不进入 3DS 构建。

limits.csv 为逐张计数，summary.csv 为各款和整体百分比。low 和 high 在 LUT 编码域内比较实际输入与该 LUT 的范围。clamp 表示越界且走边界采样，extend 表示按相邻单元外推。mapped_max 统计 LUT 输出转换后至少一个通道达到 1 的像素。max 为最终 RGB16 触顶，white 为三通道全白。clamp_and_max 表示同一像素同时出现两件事，不能单凭重合证明因果。max_without_clamp 表示没有发生 LUT 边界截断但输出仍触顶。每个曝光点从相同场景重新计算，不能推断连续二次压缩的损失。
