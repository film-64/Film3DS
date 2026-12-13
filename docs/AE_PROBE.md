# FilmAEProbe 實機採集與初步研究

本次以本地 Film3DS-sync-20261117 的 29 個未提交檔案加在 8b5b6fa 上，快照 aecd535。只在 AE_PROBE=1 編譯入口。主程式使用現有 SD 設定和素材，測試影像不進膠卷。測試期間請避開私人文件和人臉。

## 最後一次採集與拍攝版

**日常拍攝**　首頁按 L 開啟後置相機。取景時點 LOCK 或單按 ZL，再次點擊解除。AE-L 以 CAMU 關閉 AE，核對 1A、A102、A11D、A24F 與快門、核心及數位增益。保留 AWB。拍照前及 RAW 恢復時驗證鎖定。鎖定時可變焦，測光選擇在解除時生效。要改曝光補償或模式，先解鎖並選 DR100。相機關閉時不保留鎖。

DR100 維持原生檔，DR200、400 以當前補償為基準分別降低 2、4 個 CAMU 檔，最低 -5。AUTO 在點選時依目前預覽高光比例選檔，低於 0.3% 不降，0.3% 至 3% 降兩檔，3% 起降四檔。換場景需重新點選，從 DR100 評估最有可比性。這些是初版策略，不保證一檔或兩檔 EV，也沒有啟用未證實的硬體 DRT。DR 模式普通 A／R 快門產生 DNG 和綁定原始像素 CRC 的 F3E。進入暗房後選 RAW Curve 的 Shot，再按 A 套用暗部提升與高光肩部曲線。Neutral 可回原始顯影。原有 SELECT 快門保留原用途。

**本輪只跑 Final**　關閉相機，點 VIEW RAW15，選 Final AE-L + DR，按 A。準備一個有明亮窗口和暗部紋理的場景，避免拍攝私人資訊，預留 100 MB 空間。上屏有即時畫面時依下屏提示按 A 確認，其他時間自動走完。B 停止。

1. Bright window + dark room。盡量讓 highlights 高於 0.3%，保留室內暗部。按 A 後固定構圖，直到出現 Reframe。P0–2 各拍兩張，相同場景三個原生曝光檔，便於比較高光與暗部。
2. Reframe。移到較暗主體再按 A。P3 保持鎖定，連拍、切換 2x 再回 1x。Cover BOTH 時完全遮住兩個後鏡頭，確認上屏變暗再按 A，等 Uncover 才移開。重新對準明亮窗口按 A。自動保持 128 幀、解除並套用中央測光。P4 自動鎖定／解鎖 30 次。
3. Cover BOTH again。再遮住兩個鏡頭，按 A 後保持遮擋到 Uncover。移開後按 A，P5 記錄原生暗場與恢復。不要在擷取中關閉電源。
4. 傳回 SD:/3ds/Film3DS/debug/AE/ 下這次 **_P** 結尾的整個目錄。滿額 6 項、776 個記錄樣本、12 張 DNG、101 張 PGM，另有互動取景時的 transition 記錄。Failed 時同樣保留資料。不要為湊足樣本重跑。若提示恢復未確認，退出並重啟主機。

執行 `python3 tools/ae_report.py 目錄 > result.json`。各 Bayer 通道分開計算中位、P99.9、飽和率與雙幀差分。只有構圖、光源與曝光穩定時差分才可用來估算時間噪聲。黑場不是校準黑位。解除收斂指第一個連續四個樣本在末五幀亮度中位數 ±3 內的時間。曝光漂移、ISP 變動與輸出完整性分開判讀。失敗恢復採主機測試注入，未故意損壞實機資料。完整性不能替代光學驗證。

## 上一版 AE-L Light test

Archive-5 的 A、B、C（兩輪）、D、F 合計 10,220 幀，B0 原生對照在 vary 階段全畫面平均 Y 僅變動約 0.49，無法支持鎖定判定。L 為上次實驗，這次不必再跑。原 53 項仍在右側 All。

按一次 A 後依序自動跑 B0 原生、B5 CAMU 關 AE、B1 僅停 MCU AE、C4 固定索引與虛擬增益。每項先取 32 幀，再取 128 幀光照變化，恢復後取 40 幀。LENS CLEAR 對準光線充足的固定畫面，COVER BOTH LENSES 遮住兩個後鏡頭，UNCOVER NOW 移開，保持原構圖。依序為 24、64、40 幀。每四幀更新一次提示與前一幀 Y。每項需連續三幀比第 24 幀低至少 35，移開後連續三幀比遮擋期最低值高至少 35。這是本次篩選門檻，未校準為 EV。未達門檻記錄 fail，恢復後續跑。

回傳 debug/AE/ 下以 _L 結尾的完整資料夾。Done 只報採集結果。tools/ae_report.py 另核對 B0 在遮擋時有快門或增益響應、CAMU 和 MCU 狀態、各通道漂移、進入時跳變與解除狀態。資料不完整時不判定候選有效。即使 held_this_run 也只支持本輪 128 次獨立接收，不代表連續預覽或 RAW 生命週期已驗證。

## 完整套件操作

1. 啟動後先保持相機關閉。點首頁左上 VIEW RAW15 或已選取的同名底部頁籤。若相機已開，按 B 回首頁、L 關閉後再進入。
2. 左右選組，選 All。按 A 開始自動執行 53 項。全部成功共 7,596 個預覽樣本，另有 20 張 DNG。按 15 fps 算單是預覽就需約 8 分半鐘，實際會更久。建議預留 150 MB。每組都有獨立進度，等待 A 時不會自行繼續。
3. A 固定場景。出現 Cover lens 時遮住，Uncover lens 時移開，照提示再遮住，重啟時移開。B0–5 與 C0–7 自動連跑，不必逐項按 A。fixed 期間勿移動，vary 依提示遮、放、遮。release 立即移開。B 可中止並恢復，短按未被讀到時按住至畫面回應。
4. D 架穩，照均勻的灰色平面，保持光線不變。F 依序準備逆光、高反差、明亮天空、室內窗景，避開直視太陽。每處按 A 一次，不要在連拍中移動。
5. Done 顯示成功和失敗的項數，僅代表流程跑完。若 SD error 或 Stopped，保留整個目錄。若 Restore unverified，按 START 退出並重啟主機。不要在寫卡時斷電。可另選單組重跑，不覆寫舊資料。
6. 打包 SD:/3ds/Film3DS/debug/AE/ 下本次目錄，包含 cases.csv、summary.json、operations.log、registers.csv、frames.csv、PGM 和 DNG。檔名末尾 X 表示 All。若程式異常退出造成缺檔，也請保留現場。主機端執行 `python3 tools/ae_report.py 跑次目錄 > report.json`。報告只讀取原件。缺少摘要的中斷資料需另讀 CSV 和操作日誌。

## 第 2 幀接收回歸

12 月 13 日實機 A0–A19、B0–B3 共 24 次都只完成第 1 幀，第二次接收出現 D8A053FE，停止後 DMA 安全。B4 由操作者取消。沒有進入實驗，不能據此推斷 AE-L 表現。舊版在第一幀保留串流，期間又插入 IPC、影像統計及記錄。修正版遵循 manual_exposure_3ds.c 的 hardware_seed 順序，每次接收後先停止、清空並驗證閒置，再讀值和準備下一幀。operations.log 首行有 AE receive=single_stop_per_frame。128 個樣本為獨立接收，非連續 15 fps。主機測試覆蓋第二幀、整段取樣與 DMA 不安全時禁止再次接收。是否解決實機問題待確認。

## v2 失敗處理

A0–1 依次檢查 AE 和 AWB 關開，A2–12 各測一個補償檔，A13–16 各測一個測光窗口，A17 為明暗和重啟，A18 變焦，A19 RAW。D0–6 各自從原生初始化切到手動 -3 至 +3 的單一檔，與 v1 連續換檔的起始條件不同。F0–11 按每個場景三檔獨立採集。每項有 32 幀前置採樣，B/C 解除後取 40 幀，其餘取 8 幀。

每項僅執行一次。相依操作在該項出錯時結束，寫入 cases.csv 後自動進入下一項。preflight_closed 代表原生準備或基線未完成，尚未執行實驗，已關閉相機並確認 DMA 安全。verified 代表已驗證恢復。使用者中止、DMA 或實驗恢復無法確認、證據日誌無法可靠寫入時停止整輪。summary.json 的 complete 表示走完，failed 才是失敗數。分析工具相容 v1，v2 會核對清單、順序、計數並保留後續成功資料。

## AE-L 可行性

A 組用 CAMU 切換 AE、AWB、11 級補償、全幅／中心／兩個偏移窗口、停啟和變焦。RAW 配對另走既有 RAW 交易，該交易本身會操作 MCU，不納入純 CAMU 因果推斷。A24F 是現有韌體驗證的 base target，A11D 在零補償讀 1、非零讀 2。A206 是有效目標，不能拿它替代 base。0 與 +1 的 base 分別是 95、83，需對照讀值與光線再解釋。

B0 原生、B1–4 僅清 A102 遮罩 1、3、11、15，B5 用 CAMU 關 AE。刻意保留 Preview 設定，以便看出 MCU 是否重載。C0 原生、C1 上限、C2 索引、C3 虛擬增益、C4 兩者、C5 加數位增益上限、C6 gate 加一、C7 重做 C4 並直接解除。8 位限制須在當次上下限內，16 位數位增益另限 128–512 且不超過原上限。這是探索範圍，未證明在此韌體有效。B/C 不跑手動初始化、不寫實體快門和核心增益、不發 Refresh。每組 128+128 幀，逆序恢復並讀回，檢查 AE/AWB、A102、A103/4、base、預覽模式、六項限制與 DMA 安全。B/C 解除後再取 40 幀。C7 不重設 CAMU，其他組回到中性全幅。驗證項目不等同已證明光學收斂。

先比較 B0、C0 的明暗響應，若場景未變則不能判斷鎖定。對候選比較固定與變光兩段的 coarse、四核心與四 ISP、數位增益、AWB、亮度跳變及解除曲線。CAMU 旗標與 A102 分別讀取。尚無本次實機結論。待確認候選後才執行 E 的 30 次循環、連拍、長保持與故障恢復。

## 手動曝光 Bug 排查

Batch12 在 A102=10 下觀察到 ISP 128 於首幀等待後部分回到 133。Batch16 的程序追蹤沒有看見對應外部寫入，不能排除其他寫入者。Batch24 在 A102=2 下重現，關 FD 後保持。Batch26 已有 128 幀保持紀錄。Batch27 RGB 模型失敗，Batch28 僅支持限定條件的 15 fps 中央亮度模型。

hardware_exposure.c 的 & ~15u 清低四位，raw_capture.c 的 & ~13u 保留 FD。若進入 RAW 時 FD 已關，後者不會主動打開 FD。先核對 operations.log 的 Refresh、原生鎖定和 RAW 恢復，再比 D_init、各 D_step 與 D_return。manual_exposure_3ds.c 負責種子幀與停流過渡，camera_3ds.c 負責接收，raw_camera_3ds.c 借用手動會話。image/exposure_matrix.c 是影像處理，不能證明硬體 EV。七檔粗積分 8/16/32/64/128/256/256，核心末檔由 528 變 544。分析以 DNG 中央均值相對零檔取 log2，未扣黑位，剪裁、暗電流及色溫都會影響結果。需穩定中灰場景才能判讀。首個觀察異常點未必是第一個硬體寫入。

## 動態範圍與資料來源

[MT9V113 資料表](https://datasheets.su/DS/OnSemi/MT9V113-D.pdf)列出 ABT、DRT 和場景評估 AE。未取得同型號完整 Register and Variable Reference 或可核實的 Intel AtomISP 同型驅動。[Linux V4L2 RFC](https://www.mail-archive.com/linux-media@vger.kernel.org/msg34365.html)提供另一平台的初始化參照。[BlocksDS](https://github.com/blocksds/libnds/blob/master/include/nds/camera.h)、[GBATEK](https://mgba-emu.github.io/gbatek/#dsi-aptina-camera-variables-seq-sequencer-mcu21xxh)與 [SNAP](https://snap-camera.neocities.org/dev/camera)屬 DSi 參考。命令 1 是 Preview，5 是 Refresh，6 是 Refresh Mode，不假設三者可互換。[libctru](https://github.com/devkitPro/libctru/blob/master/libctru/source/services/cam.c)和 [3dbrew](https://www.3dbrew.org/wiki/Camera_Services)說明系統介面，沒有證明 CAMU 查詢等於 MCU 驅動狀態。

F 採 0/-1/-2 韌體檔，並非校準 EV。比較 RAW 1023 飽和率、低碼比例與預覽直方圖。單張無法分離暗部紋理與時間噪聲。未確認 N3DS 啟用哪種演算法，未盲寫 DRT。後續 DR100 用原生基準，DR200、400 分別驗證保留約一、兩級高光後的暗部提升，AUTO 依剪裁與可接受暗部噪聲選擇。需重拍固定灰階確認再整合。

## 查核與限制

快速列為每次 DMA 成功後的順序採樣，非 VSYNC 同步原子讀取，vsync_rc 非零時不能使用該時間。完整快照在階段邊界及 RAW 後讀取，底層手動／RAW 交易細節沿用 operations.log，並非所有服務內部操作都有數值錯誤碼。預覽為 YUYV 的 Y 平面，暗部 ≤8、高光 ≥250；不代表 RAW 剪裁。PGM 與同名 DNG 為相鄰取樣。

建置用 `make -j4 -f Makefile.3ds AE_PROBE=1`，本機沿用 film3ds-jpeg-max-20261212 的 romfs/luts 與 grain/pan400.f3gt。已核對 17 份資源、ARM11 VFPv2、3DSX/SMDH。產物 SHA256 為 37f65c129f84062f4efe107b62d94c742a41aaf5c7f858620995b0dde6284012。尚待實機回傳。

契約在 tools/camera_runtime_contract.py，生成 include/film_runtime_contract.h。include/ae_probe.h 和 tests/ae_probe.c 涵蓋寫入規劃、錯誤與逆序恢復。source/platform/ae_probe_3ds.c 管理採樣、輸出及硬體生命週期，main_3ds.c 與 Makefile.3ds 隔離入口。tools/ae_report.py 和 tests/ae_report.py 檢查幀數、讀值、DNG 與恢復證據。主機 make test、23 項 camera_ui_package、獨立 C 及 Python 合成測試通過。macOS 使用 _DARWIN_C_SOURCE、Homebrew jpeg-turbo 與本機回環模擬器。無新增工作佇列、重試或排程豁免。
