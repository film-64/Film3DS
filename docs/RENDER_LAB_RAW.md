# Film3DS Render Lab · RAW only

在測試版暗房打開已解碼的 DNG，選 Grain backend 後按 Y。測試不使用手工灰階、色卡、Gray v2 曲線或依賴它們的評分。若目前相片有校正快取，GPU 對照會從原件另建未校正場景。測試只借用暗房的 LUT 選擇，沒有選擇時取第一款。正常暗房的選項不變。保持供電，B 在下一次測試前中止。輸出目錄為 SD 卡的 /3ds/Film3DS/debug/GPU/時間戳/。保留至少 50 MiB 空間。測試不自動傳輸相片。

## 實機工作量

- 133 張色彩樣本。640×480 RAW 先轉線性場景，再做兩次 2×2 平均至 160×120。每組的 decode_us 是共用的一次準備時間，不能重複累加。grade_us 單次計時僅用於初篩。
- 7 組輸入依次為單位矩陣、Batch20 三個 before_stream 讀值各除以 256、三組分別按行和正規化。arm0/2 是同一干預條件前後的觀測，arm1 是另一條件。這些不是三種光源或已驗證的相機描述檔。兩組使用同一黑位、白位和單位 WB。曝光補償、DR、相機預覽亮度均不作為標準答案。
- 每組 19 項為基準、±1 EV、RAW 中間調、輸出中間調、兩條曲線、所選 LUT、Classic Chrome、三線性、忽略傳遞標籤、雙曲線疊加富士、加肩部、4200K、17³、33³、暗部加密 17³、+1 EV 直接富士、+1 EV 33³ 上限 1、+1 EV 33³ 上限 2。烘焙只固定風格，bake_us 僅首次生成計時。富士測試使用 01 Classic Chrome.cube 的 F-Log2 C → Rec.709 定義。缺檔或標籤不符會標示 unsupported。標籤忽略組只作負對照。
- 258 個程式生成的中性輸入驗證 sRGB、Rec.709、F-Log2 C 的單調性與數值往返。這只驗證轉換公式，不測場景亮度。
- 60 次 GPU/CPU 顯影。半尺寸含顆粒預覽、原尺寸、1.5×、2×、TEV 單次、第二次乘法混合、GPU 縮放接 CPU 顆粒、GPU 顆粒、Bicubic 混合、關 LUT。每種 3 對，交替順序。全幅 4:3，除預覽外使用完整場景。顆粒強度 0.35。僅第 3 對輸出 PPM。總時間含顯影和輸出，不含初次 RAW 解碼、存檔或 JPEG。記憶體為渲染完成後的快照。TEV 與 overlay 都按 RGB8 乘 (192,224,160)/255，CPU 參考相同。此運算不能替代線性 EV、白平衡或完整 3D LUT。
- 回傳資料包括 input.dng（由選取原片的 RAW 樣本重新封裝，回讀比對像素 CRC，非逐位元檔案複製）、color.csv、ramp.csv、timing.csv 和樣本圖。失敗不以其他方法替代，B 中止後保留已寫入結果。

## 讀取方法與判斷

對本機副本執行 `python3 tools/render_lab_report.py <目錄> > result.json`。需要 NumPy 和 Pillow。GPU 誤差圖為 8 倍顯示。先確認 3 對完整及第 3 對樣本，檢查畫面方向、填充、拼接邊與 P99，再看輸出和整段配對中位數加速比。不同亮度、不同風格的誤差表示改變量，只有同一目標轉換的實作才可用誤差排序。沒有真值不對感光元件矩陣作絕對排名。

## 本機參考結果

從 Archive-5 的四張 F_scene_*_level_0.dng 取得 4×133 個有效樣本。28 個輸入組的平均 RGB 全部符合 −1 EV < 0 < +1 EV，DNG 回讀均成功。對照原始富士 LUT，平均每通道絕對差（0–255）依次為 33³ 0.065、17³ 0.164、三線性 0.195、暗部加密 17³ 0.213、忽略標籤 29.587。+1 EV 上限 1 與 2 的平均差各 0.057、0.119，最差組 P99 各 2、1。單一畫質指標不足以決定取捨。缺少富士檔案的獨立負測試 77 項不可用，56 項完成。此處無實機新 GPU 結果。

## 開源實作對照

- [NovaGL](https://github.com/efimandreev0/NovaGL) 的固定管線組合思路、[AC3DS](https://github.com/rzkowskii/AC3DS/blob/main/source/3ds/ac3ds_gl.cpp) 的 PICA200 TexEnv 狀態管理、[Citro2D](https://github.com/devkitPro/citro2d/blob/master/include/c2d/base.h) 的乘法 tint。實作使用原有 Citro2D，測單次紋理合成與額外 framebuffer 混合，沒有移植整套 GL 或遊戲引擎。
- [darktable](https://github.com/darktable-org/darktable/blob/master/src/iop/lut3d.c) 與 [OpenColorIO](https://github.com/AcademySoftwareFoundation/OpenColorIO/blob/main/src/OpenColorIO/ops/lut3d/Lut3DOpCPU.cpp) 的 LUT 插值方案，用 Film3DS 已有的兩種取樣器做對照。
- [RawTherapee](https://github.com/Beep6581/RawTherapee/blob/dev/rtengine/dcp.cc) 的輸入矩陣分層、[Colour](https://github.com/colour-science/colour/blob/develop/colour/models/rgb/transfer_functions/fujifilm_f_log.py) 的富士傳遞函數。只使用本機讀值與 Film3DS 公式，沒有宣稱 DCP 或其他品牌 Log 支援。
