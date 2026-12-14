# Film3DS 原始資料離線重放

只在 Mac 使用。輸入為 Archive-5、Classic Chrome 原廠 CUBE、PICA 完整回傳資料夾和 ROLL0138 原件。程式以 SHA-256 固定本次回歸照片和 LUT，不讀取人工校準檔或 F3A。沒有寫回 DNG、生成相機預設、安排拍攝或自動調亮。

在 FilmAEProbe 根目錄執行，使用本機 Intel Homebrew JPEG 路徑。其他安裝位置請調整編譯參數。

```sh
python3 -m venv build/offline-env
build/offline-env/bin/python -m pip install -r requirements-offline.txt
make build/offline-scene CPPFLAGS="-Iinclude -D_DARWIN_C_SOURCE -D_POSIX_C_SOURCE=200809L -I/usr/local/opt/jpeg-turbo/include" LDFLAGS=-L/usr/local/opt/jpeg-turbo/lib
python3 tools/camera_runtime_contract.py --check
build/offline-env/bin/python tests/offline_replay.py
build/offline-env/bin/python tools/offline_replay.py build/archive5 \
  "../Film3DS-sync-20261117/build/film3ds-jpeg-max-20261212/romfs/luts/01 Classic Chrome.cube" \
  "$HOME/Downloads/4321715531123" build/offline-input/ROLL0138.DNG > build/offline-result.json
```

## 報告判讀

- local_trace.captures 保存原始檔 SHA、拍攝前快照、末幀預覽增益與拍攝後變動欄位。以回傳名稱和階段關聯，快照沒有與 RAW 曝光瞬間同步。雜湊用於追蹤輸入，無法替代設備簽章。
- residual_ev_RGGB 為各 Bayer 相位 P95−P5 跨度比的 log2 減去預期變化。F 組只在積分及數位增益相同時比較同一編號的 A21C 比例。D 組對照原測試指令級距。噪聲、構圖、遮擋和剪裁會影響跨度，不能由此推算絕對 ISO。A24F 是原生 base，並非每檔固定 EV。
- unique 以完整 DNG 的 SHA 去重。LibRaw 比對 Film3DS 原始無壓縮 RGGB 資料，正式 C 完成解碼與去馬賽克。兩條分支共用此線性場景。參考分支以雙精度重算專案 F-Gamut C 矩陣和曲線，OpenColorIO 四面體取樣，最後以 RGB16 比對。這只能檢驗數值一致性，無法獨立驗證相機色度。
- sweep 每張 5 檔 EV × 3 種處理。mid 為 RAW 中間調 +0.5，mid_chroma 額外對線性色度放大 25%，只用於壓力測試。low/high 是編碼後超出 LUT 定義域的像素數，lut_white 是 LUT 三通道均達 1。sensor_white 計算 RAW 單一採樣達 1023。
- roll0138 使用正式 C 顯影。raw_mid 起固定 +2 EV，依序加 RAW 中間調 +0.5、輸出中間調 +0.6，然後各自測 Color +10% 和 +100%。返回預設須逐值一致。白位和黑位以最終 RGB16 整數端點計。ΔE00 僅比較預設輸出。
- pica 先以既有報表核對全部樣本和校驗值，再對 stack_sqrt 全尺寸逐塊比較 Mac C、設備 CPU 及 GPU 的 RGB8。無 GPU 模擬或 JPEG 計時。任何品質差異保留於本地報告，程式成功只代表資料可重放。
