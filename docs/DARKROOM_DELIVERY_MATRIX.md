# 暗房引擎交付队列

基线 `72deefa`。基线列沿用原始任务说明，验收状态单独维护。按 P0、P1、P2 推进，设备依赖只阻塞相应验证。每次变更同步记录实现、测试、未决问题和本地提交。用 `git log --oneline -- docs/DARKROOM_DELIVERY_MATRIX.md` 查看队列历史。

状态采用待处理、进行中、待验收、待真机、阻塞、已验证。只有正式实现和对应验收证据都齐备才能勾选。任务 02 归入 P0，已有功能保留复验。最终交付包括源码、3DSX、测试与回归报告、性能记录、未决事项和提交历史。

## ISP 与传感器

- [x] **01 RAW10 解包、坏点修复** · P0 · 已验证 · 基线「已完成」 · 逐码解包、坏点修复及异常输入
- [ ] **02 去马赛克算法质量优化** · P0 · 待处理 · 基线「部分完成」 · 彩边、纹理、边界及四种 CFA
- [ ] **03 四通道黑电平重建** · P0 · 进行中 · 基线「未完成」 · 四相位偏置来源、通道顺序和归一化
- [ ] **04 白电平与传感器饱和响应** · P0 · 进行中 · 基线「部分完成」 · 区分编码上限与传感器实测饱和
- [ ] **05 模拟增益、数字增益映射** · P0 · 进行中 · 基线「部分完成」 · 区分核心增益、数字增益与 RAW 已施加增益
- [ ] **06 拍摄时 AWB 自动读取与保存** · P0 · 待真机 · 基线「未完成」 · 正式快门逐张绑定、持久化及失败状态
- [ ] **07 AWB 寄存器映射** · P0 · 进行中 · 基线「候选方案」 · 核对通道、倍率、RAW 生效阶段
- [ ] **08 CCM 动态色彩矩阵重建** · P0 · 进行中 · 基线「固定实验矩阵」 · 逐张矩阵、符号和缩放依据
- [ ] **09 原厂 Gamma 响应重建** · P0 · 待处理 · 基线「未完成」 · A/B 节点、插值及选表依据
- [ ] **10 镜头暗角、通道阴影校正** · P0 · 待处理 · 基线「未完成」 · 中心、通道系数与校正边界
- [ ] **11 传感器非线性响应** · P0 · 待处理 · 基线「未完成」 · 核实线性区及响应模型适用范围
- [ ] **12 原厂 ISP 全流程误差验证** · P0 · 待处理 · 基线「未完成」 · 匹配原厂预览并标明不稳定配对

## 曝光与色彩

- [ ] **13 拍摄曝光参数重建** · P0 · 进行中 · 基线「部分完成」 · 积分时钟、增益与可追溯单位
- [ ] **14 曝光归一化** · P0 · 待处理 · 基线「中位数测光」 · 输入成比例变化及黑场
- [ ] **15 跨场景曝光归一化优化** · P0 · 待处理 · 基线「未完成」 · 暗场、亮窗与混合场景
- [ ] **16 拍摄曝光与创作曝光分离** · P0 · 待处理 · 基线「基础逻辑」 · 原始曝光不随配方覆盖
- [ ] **17 原厂预览亮度与 RAW 匹配** · P0 · 待处理 · 基线「部分完成」 · 同场配对、曝光和 YUV 范围
- [ ] **18 高光平滑压缩** · P0 · 待验收 · 基线「已完成」 · 肩部连续、单调及通道比例
- [ ] **19 RAW 高光通道重建** · P0 · 待处理 · 基线「未完成」 · 单通道与全通道裁剪处理
- [ ] **20 曲线、曝光、饱和度联合保护** · P0 · 待验收 · 基线「已离线验证」 · 联合参数边界与回归
- [ ] **21 暗部色偏与色彩稳定性** · P0 · 待处理 · 基线「部分完成」 · 暗部噪声与中性色漂移
- [ ] **22 不同光源下的色彩一致性** · P0 · 待处理 · 基线「未完成」 · 分光源证据与适用范围
- [ ] **23 工作色彩空间及色域转换统一** · P0 · 待处理 · 基线「部分完成」 · 线性域、显示域和输出一致

## 噪声与胶片

- [x] **24 增益相关噪声模型** · P0 · 已验证 · 基线「初步离线拟合」 · 拟合来源、单位、覆盖范围
- [x] **25 噪声模型接入正式显影** · P0 · 已验证 · 基线「未完成」 · 正式预览与导出共用
- [x] **26 RAW 域亮度降噪** · P0 · 已验证 · 基线「未完成」 · 细节保持与零强度恒等
- [x] **27 RAW 域色度降噪** · P0 · 已验证 · 基线「仅后期处理」 · RAW 色噪与颜色边缘保护
- [ ] **28 传感器噪声与胶片颗粒联合控制** · P0 · 待处理 · 基线「未完成」 · 不同增益下颗粒叠加
- [ ] **29 独立随机颗粒种子** · P1 · 待处理 · 基线「部分完成」 · 逐张独立、同种子复现
- [ ] **30 每张照片独立种子持久化** · P1 · 待处理 · 基线「仅预设种子」 · 重载、批量和旧记录兼容
- [ ] **31 多尺度颗粒模拟** · P1 · 待验收 · 基线「已实现」 · 分尺度输出与固定种子回归
- [ ] **32 颗粒与曝光、亮度响应一致性** · P1 · 待处理 · 基线「部分完成」 · 跨曝光亮度响应
- [ ] **33 Halation 光晕跨曝光响应** · P1 · 待处理 · 基线「部分完成」 · 亮点、暗场和边界
- [ ] **34 锐化、降噪、颗粒执行顺序优化** · P1 · 待处理 · 基线「验证不完整」 · 正式管线顺序与组合验证

## 预设与效率

- [ ] **35 预设保存、加载、批量应用** · P1 · 待验收 · 基线「已完成」 · 往返与批量一致性
- [ ] **36 RAW 曝光曲线烘焙** · P1 · 待验收 · 基线「已实现」 · 直接计算与烘焙误差
- [ ] **37 完整预设预计算** · P1 · 待处理 · 基线「未完成」 · 预计算与逐项执行对照
- [x] **38 CCM、WB、曝光矩阵合并计算** · P1 · 已验证 · 基线「未完成」 · 合法线性阶段等价及偏移
- [ ] **39 固定调色参数与 LUT 联合烘焙** · P1 · 待处理 · 基线「未完成」 · 现有 LUT 域内外等价
- [ ] **40 烘焙结果持久化与版本管理** · P1 · 待处理 · 基线「未完成」 · 版本、损坏和重建
- [ ] **41 参数依赖及缓存失效管理** · P1 · 进行中 · 基线「部分完成」 · 逐参数变更与失效
- [ ] **42 多照片共享预计算资源** · P1 · 待处理 · 基线「部分完成」 · 跨片复用且无状态串扰
- [ ] **43 显影中间缓冲区复用** · P1 · 进行中 · 基线「部分完成」 · 生命周期、失败释放
- [ ] **44 RAW 解码及显影内存峰值优化** · P1 · 待处理 · 基线「验证不完整」 · 峰值与设备余量

## GPU 与 CPU

- [ ] **45 GPU 缩放及输出合成** · P1 · 待处理 · 基线「已实现」 · 设备尺寸和方向
- [ ] **46 GPU 颗粒混合** · P1 · 待处理 · 基线「已实现」 · 固定种子设备混合
- [ ] **47 GPU 前置 CPU 计算优化** · P1 · 待处理 · 基线「部分完成」 · 前处理工作量与等价性
- [ ] **48 CPU 重复浮点运算消除** · P1 · 进行中 · 基线「部分完成」 · 热点计算与像素等价
- [ ] **49 GPU 上传、读回及内存复用优化** · P1 · 待处理 · 基线「部分完成」 · 同步、读回及资源释放
- [ ] **50 CPU/GPU 最终成片像素一致性** · P2 · 待处理 · 基线「未完成」 · 同配方逐像素误差
- [ ] **51 CPU/GPU 从 DNG 到 JPEG 全流程性能** · P2 · 待处理 · 基线「仅测试入口」 · 设备全链路实际耗时
- [ ] **52 根据画质与性能选择执行后端** · P2 · 待处理 · 基线「未完成」 · 依据成片误差与实测耗时选择
- [ ] **53 长时间批量显影稳定性** · P2 · 待处理 · 基线「未完成」 · 持续运行、失败数和内存趋势

## 一致性与回归

- [x] **54 全分辨率预览与最终输出统一** · P1 · 已验证 · 基线「已接入」 · 编码前逐像素对照
- [ ] **55 连续显影及误差累积验证** · P1 · 进行中 · 基线「部分组合」 · 多轮与重新解码对照
- [ ] **56 缓存与重新解码结果一致性** · P1 · 进行中 · 基线「部分组合」 · 冷热缓存与参数变化
- [ ] **57 全部 LUT 输入域与相似性归因** · P1 · 待验收 · 基线「已分析 11 款」 · 复核既有报告覆盖，不扩展研究
- [ ] **58 全参数联合及边界条件验证** · P1 · 待处理 · 基线「部分完成」 · 联合极值与非法输入
- [x] **59 JPEG 编码前后色彩误差量化** · P1 · 已验证 · 基线「未完成」 · 编码前 RGB 与解码 RGB 逐通道误差
- [ ] **60 Mac 与 ARM 浮点计算差异验证** · P2 · 进行中 · 基线「未完成」 · 相同输入与阶段误差
- [ ] **61 Mac 与设备显影结果逐阶段对照** · P2 · 进行中 · 基线「未完成」 · 逐阶段匹配同一原片和配方
- [x] **62 离线显影质量自动回归验收** · P1 · 已验证 · 基线「部分完成」 · 可复跑命令与失败退出

## 执行记录

| 编号 | 实现 | 测试及证据 | 余项 | 提交 |
|---|---|---|---|---|
| 01 | source/storage/raw_export.c 调用 film_raw10_unpack 和 film_raw_bad_pixel_clean | build/raw-darkroom-test 和 build/gpu-pipeline-test 均通过，覆盖损坏输入、热坏点、零值簇、暗部细节 | 本项主机功能通过，设备成片另见 50 | 72deefa |
| 03 | source/image/raw_darkroom.c 的 film_raw_isp_prepare，source/storage/raw_profile.c | tests/raw_darkroom.c 的 phase_levels 通过四种 CFA、四相位不同偏置、低于黑位及非法黑位 | DNG 50713/50714 已接入。I 组 15 张均未写黑位，仍缺设备偏置来源 | b327273、54d303f |
| 04 | film_raw_isp_prepare | phase_levels 半幅与白位端点通过 | 50717 已接入。I 组均为编码上限 1023，仍需核实物理饱和 | b327273、54d303f |
| 05 | 快门锁定的四个核心增益字写入 DNG | camera-exposure-boundary-test、standard-media-test | 未独立分解模拟与数字增益 | af7de34 |
| 06 | source/platform/raw_camera_3ds.c 及 source/storage/dng.c | camera-exposure-boundary-test 验证原生快门前后稳定读值、漂移、读失败、清理旧值、存取与恢复失败保片 | 待真机验证锁定前和 RAW 停止后的读值稳定性。手动模式不记录自动白平衡 | 99af8ad |
| 07 | source/image/scene_balance.c 的 film_shot_isp 和 main_3ds.c 的 FILM_REGISTER_WB | 主机验证 133/128/105 的绿色归一化，寄存器模式要求内嵌 WB 和 CCM，已删除外部文件路径 | 映射为候选，尚需验证 RAW 已施加增益及与 CCM 的组合 | 99af8ad、3b4c0d8 |
| 08 | raw_camera_3ds.c、dng.c、scene_balance.c 中逐张 CCM 采集和显影 | camera-exposure-boundary-test 与 standard-media-test 覆盖漂移、首字冲突、读失败、校验和及有符号系数。I 组 13/15 对前后一致，仅一种矩阵 | 行归一化尚未验证原厂等价性。15 张旧 DNG 均无内嵌矩阵。Shot WB+CCM 缺任一数据即明确拒绝 | 2752922、3b4c0d8 |
| 13 | 3012、3014 及四路增益按原始单位保存 | 锁定值及 ISP1 往返 | 行时钟到秒及实际 ISO 未证实 | af7de34 |
| 24 | 四相位空间噪声方差模型 | sensor_noise.py 五组留一验证共 798 个分箱，四相误差均下降 | 仅增益码 32–54，未分离读出噪声 | af7de34 |
| 25 | frame_isp 与 prepare 共用 RAW 去噪，缓存键含强度 | 75% 强度下 11×11 组全尺寸预览、缓存与重开一致 | 新版未上机 | af7de34 |
| 26 | 共享亮度残差半强度收缩 | raw-app-test 合成阶跃边缘与两档增益亮度残差 | 11 张自然图量化见下，满强度有细节损失 | af7de34、54f41bf |
| 27 | Bayer 同相位联合权重，收缩色差残差 | raw-app-test 色差能量下降 | 8 组高饱和色边通过，弱色纹理与噪声仍难分离 | af7de34、54f41bf |
| 38 | raw_darkroom.c 的 prepare 与 film_raw_scene_grade 在场景缓存前后各合并一次 | raw-darkroom-test 的 fused_matrices 对照未合并计算，含偏移与空间阴影，测试场景误差小于 2e-6，创作转换 RGB16 每通道差不超过 1 | ARM 差异另见 60 | bb8fd85 |
| 41 | source/storage/roll_preview.c 的 film_roll_frame_crc | roll-preview-test 拒绝仅黑位或白位变化的旧绑定，兼容旧默认值 | 其余参数依赖待验，缓存加载仍按原件尺寸与时间检查 | 54d303f |
| 43 | 去马赛克前复用 RGB 空间，按扫描顺序原位更新 | 33 幅场景逐字节一致 | 其余显影阶段及峰值待查 | 54f41bf |
| 48 | raw_darkroom.c 跳过单位变换并预乘曝光 | raw-darkroom-test、raw-app-test、roll-preview-test 通过 | Bayer 邻接计算减半，其他热点待查 | bb8fd85、54f41bf |
| 54 | source/ui/darkroom.c 的 film_darkroom_scene_preview 和 film_darkroom_render_output | tests/isp_batch.py 对 11 张原片 × 11 款现有 LUT，640×480 编码前 RGB24 逐字节相同 | 覆盖本次主机 CPU 配方，未含 GPU | 40f9919 |
| 55 | tests/scene_replay.c | 121 组各 10 轮网格显影，返回相同参数的输出一致 | 仍需长序列全尺寸参数切换 | 40f9919 |
| 56 | source/storage/roll_decode.c、raw_export.c | roll-preview-test 非默认黑位缓存与直接解码逐像素一致 | 121 组完整尺寸重新打开与驻留场景一致。仍需覆盖更多参数失效 | 54d303f、40f9919 |
| 59 | tools/jpeg_roundtrip.py、source/storage/jpeg.c | tests/jpeg_roundtrip.py 和 11 张自然场景全像素，RGB 最大绝对差 4、3、4 | 仅主机正式编码器 | c6b0249 |
| 60 | tests/isp_replay.c | I_pair_0 设备回报浮点场景无差异，RGB16 仅一通道值差 1 | 多配方未覆盖 | 3b4c0d8 |
| 61 | tests/isp_replay.c | I_pair_0 真机三个阶段对照，RGB24 完全一致，JPEG 写入成功 | 仅 CPU 默认配方，未比对设备 JPEG 字节 | 3b4c0d8 |

| 62 | `make test-darkroom-regression` 接入 RAW／暗房 CI 入口 | 实测原片、合成 RAW 和 LUT 自动回归；独立基准、逐阶段 SHA-256、数值阈值及非零失败退出，见 [验收与硬件交接](DARKROOM_REGRESSION.md) | 主机离线验收；不代替传感器标定或设备/GPU 回放 | 参考代码 6d6602c，本条所在提交实现 |

[设备对照及编码误差报告](ISP_DEVICE_REPLAY.md)

## 阶段构建

本地 build/delivery/Film3DS-ccm.3dsx 对应 bb8fd85，ARM11 VFPv2 和 3DSX/SMDH 通过，未传设备。SHA256 为 `cd7d636c2b4235830bea8da58a893b2ca309a56b2e695792bc833c38ed9fc36f`。

本地 build/delivery/Film3DS-wb.3dsx 对应 99af8ad，正式版，ARM11 VFPv2 和 3DSX/SMDH 检查通过。SHA256 为 `20fcfa2895e7b50d30c6bdd22ad6655d079e0d4796a43dc5fc7ec05431075317`。未传设备。原生模式把稳定读值以未约分的 G/R、G/G、G/B 写入 AsShotNeutral，旧片三个 1/1 表示未记录。当前读取器仅支持本项目的分数布局，外部软件约分后不保证恢复原始寄存器字节。

## RAW 降噪复验 af7de34

正式包 build/delivery/Film3DS-nr.3dsx 通过 ARM11 VFPv2、3DSX/SMDH 检查，SHA256 为 f4ba515dcc60aa6ce4962ef3d604b6f18585bf8a5182d28676e992645badad12。未传设备。Denoise 默认零，RAW 非零时要求两路绿色核心字相等且在 544–566 内。缺少增益时在清除场景缓存前拒绝。非 RAW 继续使用显示域色度降噪。

F/I 自然场景空间标准差预测 MAE（DN），按 R、Gr、Gb、B 顺序，从忽略增益的 0.8146、0.8347、0.8848、0.8707 降至 0.6807、0.7412、0.7754、0.7667。衡量模型预测，不能据此推断成片降噪幅度。

```sh
build/offline-env/bin/python tests/sensor_noise.py build/archive5/4321695791903_F build/collect-72deefa/4321799401405_I
FILM_TEST_NR=1 build/offline-env/bin/python tests/isp_batch.py build/collect-72deefa/4321799401405_I build/ev-native.Gkzjql/pkg/romfs/luts/*.cube
```

## RAW 邻域优化与细节回归 54f41bf

640×480 的 320×240 个 Bayer 单元共有 305522 对水平、竖直和对角邻接。每帧访问由 611044 次降为 305522 次，省去一次 1228800 字节拷贝。用待写入的 RGB 空间暂存方差、残差与权重，不新增分配。未测设备耗时。

用 af7de34 和优化后内核分别对 11 张稳定 I 原片运行 0%、50%、100% 强度。33 幅浮点 RGB 数据拼接 SHA256 均为 ecdc3c6ac90172bebd025522a60e58bc6ed4f427230cce35b41c16465ef4933d。以关闭降噪时的差分为参考，计算开启后的差分在参考上的投影系数。以下为逐图最小值。

| 参考样本 | 50% | 100% |
|---|---:|---:|
| 水平及垂直四像素亮度差前 5% | 99.92% | 99.86% |
| 同距离 R−G、B−G 差前 5% | 87.78% | 76.14% |
| 相邻 2×2 块亮度差第 75–95 百分位 | 86.59% | 73.53% |

参考样本含噪，数值包含噪声抑制与纹理损失，不能解释为无噪细节恢复率。合成红蓝边界在横纵、奇偶位置、两档增益共 8 种组合下，满强度与关闭时全图浮点值完全一致。测试阈值用于本归档后续回归。正式包 build/delivery/Film3DS-nr2.3dsx 通过 ARM11 和文件结构检查，SHA256 为 0d68a142cc626f79dca4cab5db793fd867bad8eaf63c5218753b91daaaea3814，未传设备。

## 本地复验

```sh
python3 tests/darkroom_delivery.py
make -B build/noise-quality build/raw-darkroom-test build/gpu-pipeline-test build/raw-app-test build/standard-media-test build/roll-preview-test build/camera-exposure-boundary-test CPPFLAGS='-Iinclude -D_DARWIN_C_SOURCE -D_POSIX_C_SOURCE=200809L -I/usr/local/opt/jpeg-turbo/include' LDFLAGS=-L/usr/local/opt/jpeg-turbo/lib
build/offline-env/bin/python tests/noise_quality.py build/collect-72deefa/4321799401405_I
./build/raw-darkroom-test
./build/gpu-pipeline-test
./build/raw-app-test
./build/standard-media-test
./build/roll-preview-test
./build/camera-exposure-boundary-test
python3 tools/camera_runtime_contract.py --check
python3 tests/camera_ui_package.py
build/offline-env/bin/python tests/dng_interop.py
```
