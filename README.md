# PIC18F4520 四軌節奏遊戲

在 8×8 LED 點矩陣上玩四軌節奏遊戲。每條軌道占兩欄，玩家跟著無源蜂鳴器的旋律，在音符抵達底列時按下對應按鍵。三色 LED 顯示判定結果，電腦端透過 UART 顯示連擊數與最終成績。

**第一次試玩可以直接編譯。** 儲存庫已包含 [展示曲譜面](Song/SongData.h)，共 67 顆音符，理論滿分 6,700 分。只有換歌或重新分配軌道時才需要 Python。原始 MIDI 未隨附。

[硬體接線](#硬體接線) · [編譯與燒錄](#編譯與燒錄) · [開始遊戲](#開始遊戲) · [用 Python 製作譜面](#用-python-製作譜面) · [常見問題](#常見問題)

## 硬體接線

下表使用 **PIC18F4520 的 40 腳 PDIP 封裝**。從晶片正面看，缺口朝上時左上角為第 1 腳。請先斷電接線，所有模組共地。

| 用途 | PIC 腳位 | 接法 |
|---|---|---|
| 電源 | VDD 11、32 / VSS 12、31 | 兩個 VDD 都接 +5 V，兩個 VSS 都接 GND |
| 四軌按鍵 | RB0～RB3（33～36） | 由左至右各接一顆常開按鍵，另一端接 GND |
| 矩陣時鐘 | RC3（18） | MAX7219 模組 CLK |
| 矩陣資料 | RC5（24） | MAX7219 模組 DIN，使用輸入側排針 |
| 矩陣鎖存 | RD3（22） | MAX7219 模組 CS / LOAD |
| 判定燈 | RD0、RD1、RD2（19、20、21） | 依序為綠、黃、紅。每腳各串 1 kΩ 至 LED 正極，負極接 GND |
| 音訊 | RC2 / CCP1（17） | 經 2 kΩ 接 S8050 的基極 B |
| UART 傳送 | RC6 / TX（25） | USB-TTL 的 RXD |
| UART 接收 | RC7 / RX（26） | USB-TTL 的 TXD |
| ICSP 燒錄 | MCLR（1）、RB6（39）、RB7（40） | 分別接 PICkit 4 的 VPP、PGC、PGD，另接目標板 VDD 與 GND |

### 電源與蜂鳴器

展示機由同一條 USB-TTL 轉接線的 5 V 輸出供電，MAX7219 的 VCC 接 +5 V，GND 接共地。使用外部供電時，關閉 PICkit 4 的目標板供電。請先確認轉接器的供電能力與 UART 邏輯電平相容性。

```text
+5 V ── 蜂鳴器 (+)
        蜂鳴器 (−) ───── C
                         │
RC2 / CCP1 ── 2 kΩ ──── B   S8050（NPN）
                         │
GND ─────────────────── E
```

S8050 的腳序依廠牌與封裝而異，請依實際元件確認 E、B、C。按鍵使用 PORTB 內部弱上拉，按下時為 LOW。若使用四腳輕觸按鍵，選用放開時不導通、按下才導通的兩腳。

> **展示機的 MCLR 僅接 PICkit 4 的 VPP。** 韌體啟用 `MCLRE`，展示時請保持 PICkit 4 連接。若要拔除燒錄器獨立運作，應先依 [PIC18F4520 資料表](https://ww1.microchip.com/downloads/aemDocuments/documents/OTH/ProductDocuments/DataSheets/39631E.pdf) 配置 MCLR 上拉，避免輸入浮接。

## 編譯與燒錄

使用 MPLAB X、XC8 v4.00、支援 PIC18F4520 的裝置套件（DFP）與 PICkit 4。韌體採 C99，使用 4 MHz 內部振盪器。以下指令均從儲存庫根目錄執行。

```sh
git clone https://github.com/0Kany0/PIC18F4520_Rhythm_Game.git
cd PIC18F4520_Rhythm_Game
```

### 使用 MPLAB X

1. 建立 Standalone Project，選擇 **PIC18F4520**、PICkit 4 與 XC8。儲存庫提供原始碼，未附 MPLAB X 專案設定。
2. 在 **Source Files** 加入下列六個檔案。保留目錄結構，標頭由程式以相對路徑引入。

   ```text
   main.c
   Audio/Audio.c
   Display/Display.c
   UART/UART.c
   UART/uart_cmd.c
   UART/uart_fmt.c
   ```

3. 執行 **Clean and Build Main Project**。確認建置成功後，使用 **Make and Program Device Main Project** 燒錄，或透過 MPLAB IPE 載入建置產生的 HEX。

### 使用 XC8 命令列

在 Windows PowerShell 中，先將前兩行改成實際安裝路徑。`$dfp` 要指向裝置套件版本目錄下的 `xc8` 子目錄。

```powershell
$xc8 = 'D:/XC8/bin/xc8-cc.exe'
$dfp = 'C:/path/to/PIC18Fxxxx_DFP/version/xc8'
& $xc8 -mcpu=18F4520 "-mdfp=$dfp" -std=c99 main.c UART/UART.c UART/uart_cmd.c UART/uart_fmt.c Display/Display.c Audio/Audio.c -o game.elf
```

成功後將根目錄的 `game.hex` 載入 MPLAB IPE 燒錄。使用內附譜面及 XC8 v4.00 測得程式記憶體用量為 11,656 / 32,768 bytes，RAM 為 685 / 1,536 bytes。換歌後請重新檢查編譯器的容量摘要。

## 開始遊戲

1. 在 PuTTY 選擇 **Serial**，指定 USB-TTL 的 COM 埠，設定 **9600 baud、8N1、Flow control = None**。將 Local echo 和 Local line editing 都設為 Force off。
2. 輸入 `START` 並按 Enter。矩陣倒數 3、2、1 後開始遊戲。展示曲保留了前奏，第一顆音符約在倒數結束後 0.92 秒出現在左起第二軌，約 1.97 秒抵達底列。
3. 按下對應按鍵。每次命中增加連擊數，Miss 會中斷連擊。遊戲結束後查看總分、最高連擊及各判定次數，再輸入 `START` 即可重玩。

| 判定 | 時間條件 | 得分 | LED |
|---|---|---:|---|
| Perfect | 提早或延後 0～50 ms | 100 | 綠 |
| Good | 提早或延後 51～100 ms | 50 | 黃 |
| Miss | 超過判定點 110 ms 仍未命中 | 0 | 紅 |

按鍵需穩定 10 ms 才成立，判定採用首次偵測到 LOW 的時間。額外的 10 ms 讓有效輸入完成去彈跳，超過 ±100 ms 的新按鍵仍無法命中。

任何時候都能輸入 `RESET` 並按 Enter 回到等待狀態。命令不分大小寫。只有等待開始時會回顯輸入字元，遊戲期間仍會接收命令。

## 用 Python 製作譜面

[generate_song.py](generate_song.py) 使用 Python 3 標準函式庫，無須安裝第三方套件。下列流程以 Python 3.14.3 驗證。

1. 準備 **Format 0 或 1、PPQN 計時**的 MIDI，例如 `melody.mid`。工具會合併所有音軌，請只保留一條不重疊的單音旋律，移除和弦、鼓組和伴奏。
2. 先備份想保留的 `Song/SongData.h`。下列指令擇一執行，成功後會覆寫該標頭。

   ```sh
   # 隨機分配軌道
   python generate_song.py "melody.mid"

   # 指定種子，重現同一份 MIDI 的軌道分配
   python generate_song.py "melody.mid" --seed 2332333287
   ```

3. 檢查終端機列出的音符數、音樂事件數、種子與低頻音符數。重新編譯並燒錄，新的譜面才會生效。若要恢復儲存庫版本，請先保留自己的修改，再執行 `git restore --source=HEAD -- Song/SongData.h`。

### 轉換規則

- 固定 **130 BPM**，忽略 MIDI 內的速度變化。起音和結束時間各自從絕對 tick 換算成毫秒，保留休止，並加入 1,050 ms 的音符進場時間。
- 每個起音產生一筆 `MusicEvent` 和一顆 `Note`。生成器從距上次使用至少 300 ms 的軌道中隨機選一軌，種子會寫在檔頭。遊戲執行期間不會重新抽取軌道。
- 低於 245 Hz 的事件會保留按鍵音符，蜂鳴器略過發聲。每個事件的時長須為 1～65,535 ms。
- 不指定檔名時，工具會尋找腳本旁的 `I can't wait.mid`。若持有與展示曲相同的原始 MIDI，搭配種子 `2332333287` 可重建內附譜面。只有種子無法還原旋律。

## 常見問題

| 現象 | 檢查方式 |
|---|---|
| 終端機沒有反應 | 核對 COM 埠、9600 8N1、TX/RX 交叉接線、共地及 MCLR 狀態。輸入完整命令後按 Enter。 |
| 按鍵持續觸發或完全無反應 | 斷電後量測按鍵兩腳。若放開仍導通，換用另一對接點。 |
| 矩陣方向顛倒或列錯位 | 確認 CLK、DIN、CS 接到模組輸入側。驅動使用 GPIO 軟體 SPI，邏輯列 `r` 對應 MAX7219 位址 `8 - r`。 |
| `Overlapping notes` | 同一時間有多個音在播放。檢查其他音軌或縮短延伸到下一音的尾音。 |
| `No lane available` | 四軌在前 300 ms 內都已使用。刪減密集音符或拉開起音間距。 |

## 程式結構

| 路徑 | 職責 |
|---|---|
| [main.c](main.c) | Timer0 計時、按鍵去彈跳、事件佇列、狀態機、判定與音樂排程 |
| [Display/](Display/) | 8×8 畫面輸出與 MAX7219 差異更新 |
| [Audio/](Audio/) | Timer2、CCP1 PWM 與蜂鳴器控制 |
| [UART/](UART/) | 中斷收發、命令解析、回顯與成績格式化 |
| [Song/](Song/) | 譜面資料型別與編譯時載入的音符、音樂陣列 |
