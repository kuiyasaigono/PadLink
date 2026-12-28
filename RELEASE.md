## 🇯🇵 日本語

PadLinkは、Wii U GamePadの映像とステレオ音声を同じLAN内のPCへ送るAroma用プラグインです。OBSでテレビ映像とGamePad映像を並べて録画・配信できます。

### v0.9.1の変更点
- Windows x64、macOS 12以降（Intel・Appleシリコン）、Linux x86_64の受信ソフトを1つのZIPにまとめました。
- 軽量モードを追加しました。解像度と音声を維持し、ブラウザに送る映像を最大15fpsに抑えます。通常モードは最大30fpsが目標です。
- Wii U版は0.7のままです。導入済みの方はPC側だけ更新してください。

### 使い方
1. Assetsから `PadLink-v0.9.1.zip` をダウンロードして展開します。
2. 初回はWii Uの電源を切り、ZIP内の `SD` フォルダの中身をSDカードのルートにコピーします。
3. OSに合わせて `Windows/PadLink.exe`、`macOS/PadLink`、`Linux/PadLink` のいずれかを起動します。
4. GamePadの **L＋十字キー下＋マイナス** でAroma設定を開き、PadLinkの送信先にPCのLAN側IPv4アドレスを設定します。
5. 設定を閉じて **L＋R＋十字キー上** で配信を開始・停止します。

### OBSのブラウザソース
- サイズは **854 × 480**
- 通常モード `http://127.0.0.1:32146/obs`
- 軽量モード `http://127.0.0.1:32146/obs?lite=1`
- プレビュー・音量・明るさ調整 `http://127.0.0.1:32146/`

通信は暗号化されていません。信頼できるLANでのみ使用してください。ソフト切り替え後に配信が自動再開する場合があります。

**動作確認**　Linux x86_64で模擬映像・音声データを使い、Chromiumでの表示と再接続を確認しました。今回のWindows版・Mac版はビルドとファイル検査までで、実機での動作とOBS本体との組み合わせは未確認です。

**AI使用について**　コードの作成・修正、テストの作成・実行、ドキュメント作成に生成AI（ChatGPT）を使用しました。

---

## 🇺🇸 English

PadLink is an Aroma plugin that streams Wii U GamePad video and stereo audio to a computer on the same LAN. Use it in OBS to record or stream the GamePad alongside your TV capture.

### What's new in v0.9.1
- One ZIP includes receivers for Windows x64, macOS 12 or later (Intel and Apple silicon), and Linux x86_64.
- Lite mode limits video sent to the browser to 15 fps while preserving resolution and audio. Normal mode targets up to 30 fps.
- The Wii U plugin remains at version 0.7. If you already have it, update only the receiver.

### Quick start
1. Download `PadLink-v0.9.1.zip` from Assets and extract it.
2. For a first-time installation, power off your Wii U and copy the contents of the `SD` folder to the root of your SD card.
3. Run `Windows/PadLink.exe`, `macOS/PadLink`, or `Linux/PadLink` for your platform.
4. Press **L + D-Pad Down + Minus** to open Aroma settings. In PadLink, set the destination to your computer's LAN IPv4 address.
5. Close settings and press **L + R + D-Pad Up** to start or stop streaming.

### OBS Browser Source
- Size **854 × 480**
- Normal mode `http://127.0.0.1:32146/obs`
- Lite mode `http://127.0.0.1:32146/obs?lite=1`
- Preview, volume and brightness controls `http://127.0.0.1:32146/`

Use only on a trusted LAN. Traffic is unencrypted. Streaming may resume automatically after switching titles.

**Testing** — Rendering and reconnection were tested in Chromium on Linux x86_64 with simulated video and audio data. The Windows and macOS builds were compiled and inspected but have not been run on those platforms. This release has not been tested in OBS Studio itself.

**AI disclosure** — Generative AI (ChatGPT) was used to write and revise code, create and run tests, and prepare documentation.

## License
GPL-3.0. See `LICENSE` and `Licenses/` for details.
