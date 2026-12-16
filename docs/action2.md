# DJI Action 2

選擇 `action2` 並完成配對後，模組會自動讀取拍攝模式、影片格式、電池及待機時的容量。已配對的相機沿用原設定。開機、連線與查詢都不會切換模式。

## 待機與錄影

| 顯示 | 使用方式 |
| --- | --- |
| `VIDEO`、`4K60 4:3` | 影片待機，可按 BOOT 要求錄影。解析度與幀率為唯讀。 |
| `!SELECT VIDEO` | 在相機選擇影片。預設不會替使用者切換模式。 |
| `REC STARTING` | 相機正在啟動錄影，尚未確認開始。等候 `CAM REC`。 |
| `CAM REC ~00:12` | 模組觀察到開始錄影後推算的時間。中途重連不補猜起點。 |
| `CAM BUSY` | 相機正在存檔，等到待機再操作。 |
| `!STORAGE FULL` | 目前儲存媒體回報可用空間為零，暫停新的錄影要求。 |

**自動切回影片預設關閉。** 如有需要，在網頁設定器或桌面管理器啟用「Action 2 自動切回影片」，儲存並重啟。CLI 的 `settings` 子命令可加 `--action2-auto-video` 或 `--no-action2-auto-video`，連線方式見[相機設定](camera-settings.md)。

啟用後，按鍵或已設定的飛控自動化要求開始錄影時，模組會重查模式。只有確認拍照待機才送一次切換指令。讀回影片模式及新的待機狀態後，才會要求錄影。切換失敗或無法確認時，該次要求停止。停止錄影不需切換模式。對從未回報模式的舊相機，只有關閉自動切換、查詢成功送出但無回覆且待機狀態仍有效時，才保留舊版起錄方式。

## 畫面與遙測

C6 螢幕顯示模式、影片格式、電量、待機剩餘時間及可用／總容量。Betaflight 預設仍為兩行，[四行 OSD](camera-settings.md#四行顯示) 在影片待機時可顯示下列內容。

```text
CAM STANDBY
B94% R20:22
4K60 4:3
MEM 18445MB
```

`MEM` 代表目前使用的儲存媒體，不能藉此區分機身或擴充模組的記憶卡。剩餘時間是相機依當前格式估算的值。離開待機後隱藏剩餘容量與時間，資料過期會顯示 `--`。自訂模板可使用 `{total}`、`{voltage}`、`{bat_temp}` 和 `{current}`。溫度來自電池，不能據此判斷機身過熱。電流為實驗欄位，這台相機持續回傳 0，不能用來計算耗電。

## 協定與驗證

| DUML 指令 | 用途與依據 |
| --- | --- |
| `02/70`、`02/71` | [FPVShutter 的相機狀態與容量樣本](https://github.com/FPVShutter/FPVShutter/blob/ca0a7d7173de12a5ab10f6075ee7c39fb4c007e9/src/dji_action_camera.cpp#L309-L378)。每 0.5 秒讀取狀態，待機每 3 秒查容量。只有 `0x81` 確認正在錄影。 |
| `02/EB`、`02/19`、`02/E1` | [MSP-control-dji-action2 的模式與格式對照](https://github.com/FLORIANSV35/MSP-control-dji-action2/blob/7050a8a9153d92dcbb06e0ff9f6fab7f09cb8b64/dji_action2/dji_action2.ino#L852-L963)。每 2 秒查模式，影片模式才查格式。未知格式不填值。 |
| `0D/02` | [OpenSlate 的電池欄位](https://github.com/myaicloud/OpenSlate/blob/348e21f11199f657def01cd2e89e9cdb3c40e95c/src/dji_camera.cpp#L683-L710)。每 2 秒查詢，超過 10 秒不再顯示舊讀值。 |

保留原本的 DUML 配對和錄影控制。BLE 仍連線但連續 15 秒收不到有效錄影狀態回覆時，模組會嘗試重建工作階段，5 秒後仍無回覆才交給原有重連流程。恢復連線本身不會重送快門。

[驗證紀錄](verification-status.md) 區分 C6 實機回報、模擬測試與仍需實機確認的操作。
