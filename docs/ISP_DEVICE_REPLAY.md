# 2026-12-14 设备回放记录

## 3DS 与 Mac

设备端程序对应提交 `3b4c0d8`，输入为本地 4321799401405_I 的 I_pair_0。原片 SHA256 为 `034faf0c90cb09e80e26d53fd405e9496af911153102d87d27fef6c9bc43e50b`。原始 DNG 未改动。tools/isp_fixture.py 核对归档清单、帧稳定性和前后寄存器后，在副本中写入白平衡 133/128/105 和矩阵原始字，校验像素负载逐字节相同。

验证程序 `FilmISPCheck.3dsx` SHA256 为 `06e10be4ad2a36851554565c8048212d5d37944f2ac8b86b05194f032f5587cc`。本地专用包包含原片像素，不发布。CPU 路径使用默认配方、不加 LUT 或颗粒。3DS 按块读取打包的 Mac 参考数据。下表来自用户回报的 3DS 屏幕读数，第二行用户记为 rgb6，程序对应标签为 RGB16。未取回设备文件。主机生成参考文件时显示的零差异不能作为跨设备证据。

| 阶段 | 比较的通道值 | 数值不同 | 最大绝对差 |
|---|---:|---:|---:|
| 场景线性 RGB 浮点 | 921600 | 0 | 0 |
| 显影画布 RGB16 | 921600 | 1 | 1 |
| 编码前 RGB24 | 921600 | 0 | 0 |

首处数值差异在 RGB16，现有输出不能定位具体算子。设备报告 JPEG 写入成功。此结果只覆盖一张图和一套参数，不证明 JPEG 文件一致、GPU 等价、原厂 ISP 等价或新快门实测通过。

## 主机 JPEG 编码损失

提交 `c6b0249` 使用相同显影路径，每张照片在独立临时目录运行一次。比较同次执行的 RGB24 与质量 100、4:4:4 编码后由 Pillow 解码的 RGB。排除 I_pair_6、7 的 A218 变化及 I_pair_10、11 的 ISP 快照不一致。共 11 张、3379200 个像素，数值为 8 位码值。各帧等大。

| 通道 | 总体平均绝对差 | 各帧 P99 最大值 | 最大绝对差 |
|---|---:|---:|---:|
| R | 0.505453 | 2 | 4 |
| G | 0.317402 | 2 | 3 |
| B | 0.635127 | 3 | 4 |

逐帧偏差、均方根误差、分位数和输入输出散列保存在本地 build/isp-device/jpeg.json。此表只衡量主机编码往返，不含不同设备间的误差。

## 复验命令

使用本机已配置的 JPEG 头文件及链接参数构建 build/isp-replay 和 build/scene-replay。下列输出目录和文件应为新路径。设备专用构建使用 tests/isp_replay.c 作为独立入口，RomFS 仅放 shot.dng、scene、RGB16、RGB24。正式版不包含这些数据。

```sh
py=build/offline-env/bin/python
pair=build/collect-72deefa/4321799401405_I
out=$(mktemp -d)
mkdir "$out/romfs"
"$py" tools/isp_fixture.py "$pair" I_pair_0 "$out/romfs/shot.dng"
./build/isp-replay "$out/romfs" "$out/mac"
"$py" tests/jpeg_roundtrip.py
"$py" tools/jpeg_roundtrip.py "$pair" "$out/jpeg.json"
"$py" tests/isp_batch.py "$pair" build/ev-native.*/pkg/romfs/luts/*.cube
```
