# Film3DS PICA Lab

僅限 AE_PROBE 版。暗房選一份 640×480 RAW，按 A 預覽後移至 Grain Backend，按 Y 一次。請預留 80 MiB，B 在分塊間停止。回傳 SD 卡 /3ds/Film3DS/debug/PICA/ 下最新的完整目錄。保留 input.dng 供重現，無需重新拍攝。未改動產品預設、相簿或配方。

## 20 × 3 × 3

每個模式用數學生成的中性斜坡、彩色與過曝壓力圖，未手工校準的 RAW 縮圖和同一 RAW 全尺寸分塊。每項三次輪換 CPU 精確、CPU 查表、GPU 順序。無查表的模式複用 CPU 結果。每個模式的每組輸入保存第一輪逐塊 RGB24，順序為精確、查表、裝置。其餘兩輪保存逐通道位元組的滾動校驗值。失敗時以 CSV 狀態為準，回讀標記失敗另存首輪壓力圖 ABGR。

|模式|實際比較|
|---|---|
|copy, ev_plus, ev_minus, wb, ccm|傳輸基準、線性 ±1 EV、三通道增益、含負係數矩陣|
|fused, vram, bounce|相同 CCM、截斷、WB、−1 EV，六階融合、顯存中間結果、讀回再上傳|
|batch_full, batch_dirty|相同 24 條帶，逐次設置或僅更新變動階段，另與 fused 單繪製比較|
|grain3, grain_split|雙固定噪聲遮罩與照片，三紋理單次或雙次運算。僅測調制成本，不代表完整膠片顆粒生成|
|raw_curve, post_curve|RAW 中調 +0.5、輸出中調 +0.6 的中性亮度增益近似，1024 項表|
|atlas17, atlas33, atlas_hdr|Classic Chrome F-Log2 C → Rec.709，17³、33³、33³ 擴展至線性 2|
|stack17, stack33, stack_sqrt|+1 EV、RAW 中調、相同 LUT、輸出曲線，線性 2 範圍，最後一項用平方根座標|

各模式為針對 PICA200 自寫的固定功能組合。參考 [NovaGL](https://github.com/efimandreev0/NovaGL/blob/eff4fb353df80fa55cac2a4f14483a42b4837ec7/src/utils.c#L1843) 的階段與多紋理分配、[AC3DS](https://github.com/rzkowskii/AC3DS/blob/d0bea2d33d68b6b0fde386e280a7fdb5fa187ad5/source/3ds/ac3ds_gl.cpp#L851) 的逐階段狀態比較及 [2Ship](https://github.com/TiBlin/2ship2harkinian-3DS/blob/7c73fa3c5c955bd7be2f81b9ad453d2a6ae6ab95/platform/3ds/source/gfx_citro3d.cpp#L655) 的運算拆分、頂點批次與直接寫入紋理。沒有移植完整引擎。特殊頂點程式由 Picasso 編譯 source/platform/pica_lab.v.pica。曲線及 LUT 用 CPU 逐像素生成座標，GPU 對兩個藍色切片各做雙線性取樣再混合。這是有限運算集，沒有通用片元程式。

## 判讀

執行 `python3 tools/pica_report.py 目錄`。pica.csv 計時為微秒。wall 從線性像素打包到回讀重排，包含頂點生成、快取刷新、提交、傳輸、等待。各段為主機觀察到的時間，GPU 工作可延後到等待階段。排除共同解碼、UI、校驗及 SD 寫入。init 為共用資源一次配置，bake、upload 為每模式一次成本。linear、vram 為配置前後差額，work 為主要工作區估算，單位 byte，均非峰值。冷啟動分攤整筆初始化，熱路徑只算 wall。每模式取三次中位數。

暫定 8 位色階門檻為 MAE ≤ 1、P99 ≤ 4、最大 ≤ 12、分塊接縫 MAE ≤ 1。三類影像均合格且兩種真實尺寸均勝過較快的合格 CPU 對照才列入 faster。僅在同一運算內比較。3 次量測是篩選，微小差距不足以支持更換產品。舊 193 項保留歷史證據，未混入本輪的不同工作負載。端到端 JPEG、相機動態範圍與絕對色準不由這批測試判定。
