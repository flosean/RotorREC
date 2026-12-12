# RotorREC 與 CAMLINK 相機功能比較

2026-12-12 查核 [ITSFPV 商品下載區](https://itsfpv.de/en-de/products/camlink)和[設定指南](https://itsfpv.de/en-de/pages/camlink-quickstart)。官方列出的穩定版為 **1.0.0**，最新公開測試版為 **1.1.0.b2**（2026-10-19）。下表比較這份指南與 RotorREC `1.2.0-dev` 工作目錄。ITSFPV 的機型驗證只適用於其產品。

| 功能 | CAMLINK | RotorREC 本版 |
| --- | --- | --- |
| 單機錄影 | 開關、按鍵、ARM、Combi、關閉、延遲停錄 | 原有功能。使用 Betaflight USER 或 ARM，未加入直接 AUX 學習 |
| GoPro HiLight | 用遙控器標記錄影片段 | **新增**獨立 USER1–4 瞬時按鍵，錄影優先。可顯示相機回報的片段標記總數 |
| GoPro 自動喚醒 | 可關閉，預設開啟 | **新增**開關和廣播解析。只有仍發送 BLE 廣播的相機能透過重連喚醒 |
| GoPro 預設 | 遙控切換、各機映射、錄影中處置 | **新增**目前 preset ID、Photo／Timelapse 辨識。未切換預設或分割影片 |
| GoPro Mission | [設定指南](https://itsfpv.de/en-de/pages/camlink-quickstart)列出 Mission 1 Pro | 已加入[雙位元組 ID 查詢與錄影模式判斷](gopro.md#automatic-id-width-selection)。Mission 1、Mission 1 Pro 均待實機驗證 |
| GoPro 時鐘與尋機 | GPS 校時，測試版可聯動蜂鳴 | 尚未實作 |
| DJI Action 2 | 錄影確認後估算時間 | 沿用已驗證的 DUML 控制與 `~` 估時計時，不推測卡容量 |
| DJI Action 4、5 Pro、6、Osmo 360 | 廠商列為已測，另列 360 II | R SDK 路徑**新增**五種 360 影片模式、防震與自訂模式讀值、休眠及預錄提示。只有 Action 4 曾在早期版本實測，未推定 360 II 相容 |
| Osmo Nano | 廠商列為已測 | 已加入[獨立 DUML 實驗版](osmo-nano.md)，可選擇配對、重連、一般影片錄影起停及遙測。需手動喚醒，實機待驗證 |
| 多相機與配對 | 測試版有第二台相機 | 一次一台，仍需先選協定。新 GoPro 已知廣播格式會檢查配對旗標 |

## 可直接使用的設定

1. 在 Betaflight 將錄影開關指派給 USER1，另把瞬時按鍵指派給 USER2。在網頁設定器選 GoPro，保存協定，將 **GoPro HiLight 標記** 設為 USER2，保存並重啟。原設定預設關閉標記。若用 FC passthrough，完成後重新上電 FC。
2. 相機確認錄影後，先放開按鍵，再按住約半秒。按下與放開各需穩定 200 ms。長按只送一次，失聯、忙碌、Off、Link Pause 或錄影未確認時不補送。遙控停錄與標記同時觸發時，優先停錄。
3. 可將 OSD 第四行改為 `{preset} {tags}`。例如 `P101 H2` 表示 GoPro 預設 101、目前片段有兩個標記。相機未提供計數時顯示 `H--`，不依按鍵次數累加。標記回覆逾時後暫停本次連線的後續標記，保留停錄通道。
4. DJI R SDK 可用 `{preset} {eis}`，例如 `C3 RS+`。C0 表示一般模式。防震依相機回報顯示 OFF、RS、HS、RS+ 或 HB。休眠時手動喚醒相機。預錄緩衝不算正式錄影。

GoPro 自動喚醒預設沿用原本的連線行為。關閉時只接受能確認清醒的 v2／v3 廣播，舊格式可能無法連上。啟用時，僅提供 FEA6 的舊格式仍可被選中，首次配對請只開一台。若相機明確回報沒有內建電池，電量顯示未知，錄影控制仍依相機狀態判斷。

Mission 1 和 Mission 1 Pro 仍選 **GoPro**。首次測試請先選標準影片，在連線日誌確認 `Open GoPro ID width: 2 byte(s)`。韌體會依[相機回報的能力](https://gopro.github.io/OpenGoPro/docs/ble/query/#get-camera-capabilities)決定查詢格式，支援顯示新增的 8K 4:3、1440 4:3 與 480／800／960 fps 代碼。可用的解析度和幀率組合依相機而定。相機若回報共用預設群組，需同時確認影片子模式才能起停錄影。

舊設定可直接讀取。降回舊開發版前先關閉 HiLight、開啟自動喚醒並移除三個新模板欄位，否則舊韌體可能拒讀設定。

## 設計依據與保留項目

- [ShutterBridge](https://github.com/YLabs-FPV/ShutterBridge) 將錄影、照片和模式切換分開。[ShutterLink](https://github.com/rover1312/shutterlink) 使用 ESP32-C3 串接 MSP、BLE 與網頁設定。[The Slate](https://github.com/WingerATB/theslate) 也將相機回報的狀態送入 OSD。本版沿用既有的單一相機控制器，沒有引入外部專案程式碼或額外依賴。
- [Open GoPro 廣播](https://gopro.github.io/OpenGoPro/docs/ble/protocol/ble_setup/)、[HiLight](https://gopro.github.io/OpenGoPro/docs/ble/hilights/) 與[狀態表](https://gopro.github.io/OpenGoPro/docs/ble/statuses/)對應指令 `0x18`、狀態 1／58／97。日後切換預設須先依[官方規格](https://gopro.github.io/OpenGoPro/docs/ble/presets/)取得該機當下可用的預設清單。
- [DJI R SDK](https://github.com/dji-sdk/Osmo-GPS-Controller-Demo) 的 `1D02` 確認模式與錄影狀態，`1D06` 僅補上顯示文字。允許全景影片、360 Hyperlapse、Boost Video、全景與單鏡頭 SuperNight。全景照片、Selfie、Vortex、未知模式仍不授權錄影。
- Nano 以完整狀態封包內的工作類別、拍攝模式及回放旗標交叉判斷。詳見[協定依據與實機驗收](osmo-nano.md)。

## 驗證範圍

已通過四組主機測試、Python 管理器與 Tk、Node 測試、Chrome 模擬 Web Serial／Wi-Fi，以及 C3 Mini R4、C3-Zero、C6 韌體建置。未燒錄或操作實體相機。實機仍須確認喚醒開關、配對目標、連續錄影的標記位置與檔案、DJI 各模式起停、相機睡眠與重連、OSD 和停錄後存檔。
