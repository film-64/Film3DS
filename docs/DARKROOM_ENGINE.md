# 暗房引擎：3DS 版与主机版

本构建在 `minmain` 的显影底座上使用数据分支的实拍样本验证，不把数据包复制进 3DS ROMFS。主机与 3DS 复用 C 场景构建、创作调色和 JPEG 输出路径，不是用 Python 生成的示范图。

## 3DS 上使用

1. 将构建产物 `Film3DS.3dsx` 放到 SD 卡 `/3ds/Film3DS/Film3DS.3dsx`。已有同名版本时先备份；不需要替换胶卷或 LUT。
2. 在 Homebrew Launcher 打开 Film3DS，选中 RAW，进入 DARKROOM。将 `RAW ISP` 选为：
   - **Shot WB+CCM**：原片同时含有效的逐张 WB 和 CCM 才可显影；少一样会明确拒绝。
   - **Shot WB only**：采用原片 WB（R/G、1、B/G），保持恒等矩阵，不借用 CCM。对有 WB 无 CCM 的旧 RAW 有效；不是完整传感器色彩校准。
   - **Off**：不应用逐张 WB/CCM。已有 CCM trial、Auto WB+CCM 的行为不变。
3. A 预览，SELECT 输出新的 JPEG。原 DNG 与已存在的 JPEG 不被改写。WB-only 与严格模式分别缓存；白平衡不存在时不会标作已应用。

## 主机上的无界面显影

安装 C 编译器、Make、libjpeg 开发包。Linux（Debian/Ubuntu）可使用 `build-essential libjpeg-dev`；Mac 使用已有 libjpeg 或 brew 的 libjpeg-turbo（非系统默认目录时给 Make 传对应头文件和链接路径）。

```sh
make -j4 darkroom-engine
d=datasets/darkroom-engine/dev-fixtures/data
build/film-darkroom "$d/rolls/ROLL0008.DNG" roll8.jpg --isp shot-wb-ccm
build/film-darkroom "$d/rolls/ROLL0001.DNG" roll1.jpg --isp shot-wb
build/film-darkroom "$d/rolls/ROLL0008.DNG" wide.jpg --isp shot-wb-ccm \
  --meter --ev +0.667 --denoise .75 --aspect 16:9 --scale 2 \
  --grain .25 --grain-profile romfs/grain/medium.f3g
```

`--raw-profile` 可显式输入 F3ISP1，与 `--isp` 互斥；屏幕拟合文件只用于对应画面实验。外置 CUBE 可用 `--lut`（沿用现有适配规则）。`--meter` 仅计算当前场景归一化，`--ev` 是独立的创作曝光；两者不回写拍摄曝光。降噪只接受现有模型覆盖的 RAW 增益，不对未知增益套用。颗粒按原片 CRC 派生确定性种子；开启颗粒需要显式载入 F3G 文件。JPEG 写入拒绝覆盖。

### 对照同一原片的快门前预览（第 17 项）

```sh
build/film-darkroom "$d/rolls/ROLL0008.DNG" paired.jpg --isp shot-wb   --match-preview "$d/previews/ROLL0008.F3Y" --ev +0.333
```

单张 `--match-preview` 和批量 `--preview-dir` 都用拟合曲线替换预设的阴影、中间调、高光和肩部。显式指定的 `--raw-shadows`、`--raw-mid`、`--raw-high`、`--raw-shoulder` 分别覆盖对应的拟合值，指定 0 也生效。局部曝光沿用预设，可用 `--raw-local` 覆盖。

此开关检查 F3Y 头、数据 CRC 和原片绑定，读取原厂 YUV 的矩阵与全/限范围，按显影既有 sRGB 近似转线性。用同一 16×16 网格拟合 RAW 的亮度分布，原片和 F3Y 不变。与 `--meter` 互斥；创作 EV 始终独立。它不修改 3DS 端的默认 Shot 逻辑，也不声称 F3Y 和 RAW 同时曝光。8 组实拍回放中，p10/p50/p90 线性亮度 MAE 从 0.038203/0.047455/0.150727 变为 0.041815/0.002527/0.064909。暗部误差没有改善，不能用此曲线代替标定。

### 可选 RAW 高光重建（第 19 项，主机实验入口）

`build/film-darkroom INPUT.DNG NEW.JPG --recover-highlights`

在去马赛克后、传感器 WB 前，仅当一个通道剪切且附近未剪切样本的颜色比例一致时估算这个通道。不会替换其他两个通道，不传播估计值，不从全白恢复颜色；缺乏证据时保留原值。默认关闭。合成感光阶梯上，四种 CFA、三个裁剪通道共 1188 个改动像素，改动通道的线性 MAE 从 0.0587811 降到 0.0044277。实拍包无可靠的过曝/未裁剪配对，效果尚未通过实拍验收，3DS 默认路径不启用。

## 复验

```sh
make -j4 test-darkroom-engine
make -j4 test-raw-darkroom
make -j4 3ds
python3 tools/verify_3dsx.py Film3DS.3dsx
sh tools/verify_arm11.sh Film3DS.elf "${DEVKITPRO}/devkitARM/bin/arm-none-eabi-"
```

- 主机真实 DNG：8 张均可走显式 WB-only；其中 7 张在严格 WB+CCM 模式正确拒绝；ROLL0008 的严格模式 JPEG 与原归档字节相同（已记录工具链）。另验证 F3ISP、合成 LUT、独立创作 EV、16:9 2×、颗粒复现，以及无法覆盖已有文件。
- 设备构建能通过仓库的 3DSX/SMDH 与 ARM11 检查。真机启动、渲染时序和 GPU 实测仍需在设备上完成。
- 物理黑白电平、真实 ISO、传感器线性与光学校准没有补造；详见 [硬件交接](DARKROOM_REGRESSION.md)。本构建不表示 62 项硬件与算法验收全部结案。

3DS 工具链和 JPEG 固定版本见 [构建说明](BUILD.md)。

[全部 62 项的代码与验收状态](DARKROOM_WORKLIST.md)。

## 曝光、曲线和 Color 联合调色（20–23）

```sh
build/film-darkroom "$d/rolls/ROLL0008.DNG" grade.jpg --isp shot-wb-ccm \
  --ev +2 --post-ev +1 --curve-shadows -.5 --curve-mid .6 --curve-high 1 --color 1
```

`--ev` 在 RAW/LUT 前，`--post-ev` 在 LUT 后；`--curve-*` 调整输出曲线，
`--color` 控制最后的 Color。输出曲线和 Color 并用时，延伸并平滑压缩超白，
不把有区分度的高光裁成一块白；正 Color 不放大原本接近中性的暗部色偏。
这两项处理已经进入共用预览/导出代码，不是传感器高光重建或原厂 ISP 校正。

## 颗粒余噪控制与逐片种子（28–30）

`Grain noise budget`（3DS 暗房菜单）和 `--grain-noise-budget`（主机）默认关闭，
开启后从上颗粒前的 RAW 成片估计各色调的残余亮度方差，CPU/GPU 只补足目标颗粒的剩余额度。
不改变 RAW 降噪步骤，也不是相机增益标定。3DS 预设用 F3DP v3 保存开启状态，关闭的预设仍用 v2。

```sh
build/film-darkroom --set-grain-seed "$d/rolls/ROLL0008.DNG" 123456789
build/film-darkroom "$d/rolls/ROLL0008.DNG" grain.jpg --isp shot-wb-ccm \
  --grain .6 --grain-profile romfs/grain/medium.f3g --grain-noise-budget
```

请在工作副本上运行第一行。它只创建同名 `.F3GS` 文件，不改原片，也不覆盖已有记录。
将侧车随原片一起复制到 3DS 的原片目录，逐张和批量显影都读取同一个固定种子。
侧车不存在时沿用旧种子派生；记录截断、损坏或不属于这张原片时，有颗粒的显影会报错而不出片。
种子一致不表示不同缩放、显影配方或 CPU/GPU 路径逐像素相同。

## 线性 RAW 光晕及余噪感知锐化（31–34）

`--halation` 用曝光后的 RAW 线性亮度激发光晕，然后才做显示高光压缩与调色。
高光不足的暗景不加光晕，亮点的响应平滑增强且有上限，画面边缘不会复制额外亮点。
原先非 RAW 的 Halation 路径不变。

可用 `--sharpness -5..5`。与 `--grain-noise-budget` 同开时，
正锐化在加颗粒前用余噪估计保护平坦区，边缘仍可锐化；负锐化不变。
先做传感器 RAW 降噪，再做调色和缩放，之后锐化，最后加颗粒，避免把新加的颗粒再次锐化。

## 保存配方并批量显影（35–37）

```sh
build/film-darkroom --save-preset travel.F3DP --isp shot-wb --ev +0.333 \
  --curve-high -.25 --raw-mid .2 --grain .4 --grain-noise-budget
mkdir -p developed
build/film-darkroom --batch developed --preset travel.F3DP \
  --grain-profile romfs/grain/medium.f3g -- "$d/rolls/ROLL0001.DNG" "$d/rolls/ROLL0008.DNG"
build/film-darkroom "$d/rolls/ROLL0008.DNG" one.jpg --preset travel.F3DP \
  --grain-profile romfs/grain/medium.f3g
```

F3DP 使用与 3DS 相同的预设格式和版本；更新时交替写入主文件与 `.bak`。
保存的 CUBE 只有设备目录识别的名称键，不嵌入查找表，使用时提供同名 `--lut`；
颗粒配置和显式 F3ISP 文件同样由使用者提供。批量时可用 `--preview-dir` 按原片
文件名匹配 `.F3Y`，逐张核对源 CRC，绝不把一张预览应用到全部照片。
输出目录须已存在。批量中坏片不会阻断随后照片，有失败就以非零状态退出；
同名输出预先拒绝，已有 JPEG 不覆盖。CLI 总是以主机 CPU 显影，不假装运行 3DS GPU。

批量期间复用 LUT、颗粒配置和固定曲线，并共享预计算的创作白平衡。
RAW 与旧版 RGB/YUV 路径还复用输出曲线系数和后期 EV 增益；改动后分别
回退到实时计算。实拍测光、逐片拟合、传感器 WB/CCM 和逐片颗粒种子仍独立处理。

## 可选静态 LUT 混合与版本缓存（39–40）

```sh
mkdir -p lut-cache
build/film-darkroom "$d/rolls/ROLL0008.DNG" baked.jpg \
  --lut look.cube --lut-strength .43 --lut-bake-dir lut-cache
```

`--bake-lut` 只在内存构建；`--lut-bake-dir` 在指定的现有目录额外保存
F3LB，可供下一次调用复用。默认还是逐像素计算。只有输入和输出都是 sRGB、
不经暗部整形、网格不超过 65，且源 LUT 值、域值都在 ±4 以内的分数混合
强度可用。原点网格内，恒等输入和 LUT 插值可以在顶点先混合；代码只改变
浮点运算顺序，不重采样。域外保留原来的外推/夹取路径；曝光、适配器的输出
压峰、HSL 和后续色调仍在各自原来的位置计算。这不是把任意暗房配方烘到一张 LUT。

F3LB 记录格式版本、算法版本、CUBE 原始字节的 CRC32 和长度、域边界、插值、
传递函数、适配器语义及混合强度，另有记录 CRC。与照片无关，不缓存逐片测光、
RAW 数据、传感器校准或颗粒。缓存仅用于本地私人目录；CRC 用于发现意外损坏，
不是鉴权。已有文件永不覆盖，发现不匹配或损坏就从源 CUBE 在内存重建，继续显影。
如果想恢复该条目的冷启动磁盘命中，从专用目录移除损坏的 F3LB 后再运行即可。

## 卷内场景缓存（41–42）

F3C v7 保存未调色的基础线性 RAW 场景。冷读除核对原片大小、修改时间、
F3I 索引和缓存本身的 CRC 外，还以固定大小缓冲区顺序读取 DNG/F3S，
核验逐字节 CRC；即使复制工具保留了长度和时间，原件发生变化也不会静默复用。
无需为比对而解码 DNG 或分配一整帧 RAW；CRC 用于检测意外修改，不是鉴权。
旧版缓存或不匹配时用卷内 SELECT 重新解码，不写回原件。初次准备会重新读取原件
以计算文件 CRC；3DS 的 SD 读盘开销尚待真机测量。

显影参数仍在基础缓存之后应用。相同卷路径及编号的常驻会话可直接交给
暗房，不为每次调色重新读取磁盘；切换卷不会混用同编号场景。这个热路径假定
卷内原片在会话中不被外部改写；如有外部替换，请离开暗房并明确重新解码。

## 显影工作区（43–44）

不启用局部曝光、光晕或色度降噪时，RAW 创作调色和曲线逐像素直接写入
RGB16 画布，不另建整帧浮点中间图。对 640×480，少一次 3,686,400 字节
的工作缓冲分配。含邻域处理的配方仍按原顺序处理完整工作图。主机批次持有
一个按需增长的工作区，在连续照片之间复用；最终画布和 JPEG 不借用该内存。
批次退出时统一释放，单张和设备路径不跨照片保留工作区。
这项优化不代表已经测得 3DS 整条 RAW、GPU、JPEG 流水线的内存峰值。

## 局部曝光计算（48）

主机可以指定 `--raw-local 0..1`，也能将此值保存到 F3DP。局部曝光沿用
原来的亮度网格、插值和 EV 限制，两条横向扫描线只在进入下一条网格行时更新。
640×480 的横向插值从 614,400 次降到 9,600 次，逐像素纵向求值和指数增益
不变。两条扫描线在 VGA 只需 5 KiB；超宽或无法分配时执行逐像素回退。

## 批次停止与 GPU 工作区（49、53）

主机执行 `--batch` 时可按 Ctrl+C。程序完成已经开始的那张照片再停止，不会
启动下一张；已发布 JPEG 保留，原片不写入。退出状态 130 表示 SIGINT，
143 表示 SIGTERM。单张输出仍使用原子、不覆盖的 JPEG 写入。

3DS GPU 颗粒的 CPU 响应工作区现在将浮点响应和字节掩模合为一块，
仅在容量不够时增长，并在增长前释放旧块。纯缩放不会新分配这个颗粒工作区。
已验证主机上的缓冲布局和掩模一致性；GPU 纹理、同步、上传和读回顺序不变，
新版真机峰值和读回可靠性仍待测。

## 逐阶段复测（55–56）

```sh
build/film-darkroom "$d/rolls/ROLL0008.DNG" check.jpg \
  --isp shot-wb-ccm --stage-report >check.jsonl
```

`--stage-report` 把标准输出切换为每张一行 JSON；批量的索引从 1 开始，
对应 `--` 后的原片顺序，摘要和报错写到标准错误。包含 RAW 像素/黑白位 CRC
（不是整个文件的哈希）、实测 WB/CCM 是否存在、绿色增益码、线性场景、
编码前 RGB16/RGB24 以及实际保存 JPEG 的指纹。没有到达的阶段给出 `null`。
报告不改变显影参数、输出、原片或缓存策略；它不是 GPU 测量。

版本 1 的阶段指纹为 FNV-1a 64 位，小端二进制。场景输入为宽高各
32 位与逐像素 RGB float32，画布为宽高与 RGB16，输出为宽高与 RGB24，
JPEG 使用文件原始字节。用于定位同一重新显影最先偏离的阶段，不用于鉴权。

## 联合边界与剩余验收（57–61）

现在同一套参数验证用于 F3DP、直接准备与静态烘焙。无效的非有限值或越界值
不会覆盖调用方原配方；未绑定的 Shot 数据不会生成推定参数。损坏/不合格 LUT 域
在显影入口拒绝，不会静默退化为另一种 LUT；渲染器不会覆盖已经持有像素的目标对象。
联合边界已用 ROLL0008 的实拍 CCM 配方测试 ±4 EV、最高允许 RAW 降噪和颗粒、
两端曲线和锐化、2× 裁切输出及独立的绑定 F3Y 回放，另测试 ROLL0003 的越界增益。

分支上的主机代码、可复跑测试及 ARM11 构建不代替真机验收。下一步需要：
1. 按 [回放步骤](NATIVE_PAIR.md) 运行与当前提交相同版本的 3DS 回放，并保留完整回放目录；
   按 [硬件数据要求](DARKROOM_REGRESSION.md#下一轮两组真机证据分别交付) 区分设备回放和新增标定。
2. 从设备原目录提供当时使用的 11 个原版 `.cube`，同时提供同名适配器/配置（如有）。
   当前 Git 分支不打包这些 LUT；历史汇总或合成 LUT 不能替代原件。
