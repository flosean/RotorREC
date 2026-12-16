# DJI Osmo Nano 使用與驗收

RotorREC 1.2.0-dev 新增 **DJI Osmo Nano（實驗性）**。目前的驗證範圍是模擬 BLE 與韌體建置，尚未以 RotorREC 搭配實體 Nano 錄影。首次使用請先在桌面確認實際影片。

## 設定與配對

1. 依[板型與更新說明](build-and-flash.md)安裝對應的 Nano 版韌體。更新會保留既有相機選擇。第一次安裝或使用舊版單一分區的裝置，須先用 USB 安裝雙分區版本。
2. 開啟新版網頁設定器或 Python 管理器。選 **DJI Osmo Nano（實驗性）** 或 `nano`，保存並重啟。若選項無法使用，確認識別資訊中有 `nano_capable=1`。切換協定只會在重啟後生效，預設仍是 Action 2。
3. 先只開一台 Nano，切換到一般影片模式，斷開 DJI Mimo 和其他遙控器。首次配對建議接上 Vision Dock 方便確認。手動喚醒相機，模組不送喚醒指令。使用 Wi-Fi 設定時要先退出維護模式，BLE 才會啟動。
4. 模組自動搜尋。如果相機顯示核准要求，請核對設定器、C6 螢幕或 OSD 上的四位配對碼，並在 30 秒內確認。若同時發現多台符合初配條件的 Nano，模組不自行選擇。拒絕或逾時後，可按設定器的「重新配對」，或在一般運作時長按 BOOT 1.2 至 8 秒再放開。
5. 透過飛控 passthrough 完成設定後，關閉管理器並讓飛控完全斷電重啟，拔除仍在供電的 USB。確認 OSD 顯示 `CAM STANDBY`，再測試 BOOT 短按、USER 或 ARM 連動。錄影時應顯示 `CAM REC`，停錄後等機身結束存檔，再檢查影片可播放。

已配對目標獨立保存在 `dji_nano`。一般重連只找保存的位址與位址類型。要改用另一台 Nano，請先確認原相機已停止錄影，關閉原機並主動重新配對。移除配對或恢復出廠會清除 Nano 的目標及本機識別值。

## 錄影與 OSD

- 沿用 [USER、ARM、Button、Combi、停錄延遲與 Link Pause](camera-settings.md)。只控制一般影片。回放、拍照、慢動作、縮時、其他模式、忙碌與未知狀態均禁止觸發。請在機身切換模式。
- 指令送達後等待新的相機狀態。僅有指令回覆不會顯示錄影成功。狀態中斷 4 秒、短狀態封包或斷線時，錄影控制暫停。配對完成後持續缺少完整狀態約 10 秒會重建連線。電量資料超過 10 秒失效。
- 四行 OSD 可顯示時間、電量、剩餘時間、解析度／FPS 和機身空間。模板可用 `{elapsed}`、`{remaining}`、`{format}`、`{mode}`、`{battery}`、`{space}`。格式依本次連線收到的設定通知顯示，未知值顯示 `--`。
- `INT` 表示相機回報的可用內部容量，`!INT FULL` 表示有效總量下剩餘為零，會阻止開始錄影，仍允許停錄。沒有 Dock 或未插 Dock 的卡不會觸發缺卡警告。詳見 [DJI Nano 儲存說明](https://www.dji.com/nano/faq)。
- 若出現 `!REC UNKNOWN` 或 `!NOT STOPPED`，請看機身確認錄影及存檔。連線狀態或停錄回覆都無法驗證檔案完整性。降回不支援 Nano 的舊韌體前，先確認沒有待停錄要求，切換到舊版支援的協定並重啟確認。

## 實機驗收清單

記錄 Nano 韌體版本、板型和供電方式。分別測試機身單獨運作與接上 Vision Dock。

- [ ] 首次同意、拒絕、逾時、重新配對。已保存的裝置重啟後可重連，兩台相機同時在場不誤連。
- [ ] 連續 20 次起停，核對 OSD 與機身指示，每個檔案均可播放。加測長片停錄、寫檔期間再次觸發及相機手動停錄。
- [ ] 在已錄影時啟動模組，測試失聯、重新連線、重啟時有待停錄要求，以及 ARM 延遲停錄取消。
- [ ] 檢查關機與休眠不會誤報待機。測試回放、慢動作、拍照、儲存已滿、低電量、長時間閒置。
- [ ] 核對機身電量、時間、容量單位、格式和模式切換。保留配對、開始、停錄和存檔階段的封包，確認各韌體是否採用相同的狀態欄位。

## 協定依據

本版透過 BLE 使用獨立的 [Nano 控制流程](../main/camera/dji/dji_nano.c)，沿用 [DUML 封包與 CRC](../main/camera/dji/dji_duml.c)。[DJI R SDK 公開表](https://github.com/dji-sdk/Osmo-GPS-Controller-Demo/blob/main/docs/protocol_data_segment.md)目前未列 Nano 為支援機型。

- [Nano 廣播辨識](https://github.com/Gnzlt/GarminOsmoNano/blob/8369691f558020d236f7d6cd0ffa7a91612362bc/source/duml/Nano.mc#L186-L209)涵蓋傳統型號 0x0019 的清醒狀態，以及產品碼 222。後者沒有已確認的電源狀態，仍須通過配對並取得有效影片狀態。
- [Osmosis 協定表](https://github.com/KonradIT/osmosis/blob/main/MEDIA_PROTOCOL.md)記錄 FFF4／FFF5 雙訂閱、FFF4 啟用寫入、配對、心跳、狀態及電池。另參考 [Garmin 的 BLE 實作](https://github.com/Gnzlt/GarminOsmoNano/blob/8369691f558020d236f7d6cd0ffa7a91612362bc/source/ble/BleLink.mc#L602-L608)分離 FFF4 收包與 FFF5 寫入。
- [Nano 錄影實測](https://github.com/KonradIT/DJI-ESP32-Remote/blob/side-by-side/logic/command_logic.c#L182-L208)使用 `02/02` 明確起停。[即時模式資料](https://github.com/dstrat28/action-multicam-remote/blob/main/ActionCamRemote/Bluetooth/DJINanoProtocol.swift)和 [Osmosis 狀態表](https://github.com/KonradIT/osmosis/blob/main/MEDIA_PROTOCOL.md#18-camera-status)支持用 `02/80` 的工作類別及拍攝模式交叉確認。此版採低 16 位秒數，對未確認的短格式不推測錄影狀態。
