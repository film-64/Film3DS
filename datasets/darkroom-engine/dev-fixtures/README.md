# 暗房引擎开发数据

开发请先阅读 [寄存器与参数说明](DEVELOPMENT_PARAMETERS.md)。

本包基于 Film3DS minmain `6d6602cc34915d6f5f6a6dba420e6b85e8f8b7ca`，包含 62 项交付清单及数据缺口、8 组 3DS REAR1 屏幕拍摄 DNG/F3Y/JSON、ISP 参数、色块测量和参考 JPEG。样本用于开发和相对回归，不能替代真实光源下的传感器及光学校准。

- ROLL0008：DNG 含逐张 WB 和 CCM；WB 原码 R/G/B 为 127/128/109，CCM 原码按行是 `419 -78 -78; -82 382 -29; -7 -106 375`。配套 `ROLL0008-shot-wb-ccm.f3isp` 及回放日志用于完整链路回归。
- ROLL0001–0007：含逐张 WB，DNG 未内嵌 CCM，可用于缺失矩阵的负向测试。0005–0007 另有屏幕拟合 ISP 参数，仅用于相对实验。
- `data/patch-measurements.csv` 与 `data/target-patches.csv` 分别记录测量及屏幕目标 sRGB 码值；`data/renders` 包含参考图。
- `62项数据缺口.md` 保留逐项状态，文中其他历史素材路径指原始工作区，未包含在本精简包中。`DARKROOM_DELIVERY_MATRIX.md` 是原始交付矩阵快照。

在 Film3DS 基线中执行 `make build/isp-replay`，将 `data/rolls/ROLL0008.DNG` 复制到一个新目录并命名为 `shot.dng`，然后运行 `./build/isp-replay 输入目录 输出目录`。可用 `shasum -a 256 -c SHA256SUMS` 验证本包文件。
