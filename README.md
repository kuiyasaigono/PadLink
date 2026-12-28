# PadLink v0.9.1

🇯🇵 日本語 | 🇺🇸 English below

**[PadLink v0.9.1 — ダウンロード / Download](https://github.com/kuiyasaigono/PadLink/raw/refs/heads/main/PadLink-v0.9.1.zip)** · [リリースノート / Release notes](RELEASE.md)

Windows x64 · macOS 12+ (Intel / Apple silicon) · Linux x86_64 · Wii U (Aroma)

Wii U版0.7を使っている場合はPC側だけ更新してください。  
If you already have Wii U plugin 0.7, update only the receiver.

---

## 🇯🇵 日本語

### PadLinkとは？

PadLinkは、Wii U GamePadの映像と音声を、家庭内LANを通じてPCにリアルタイム転送するAroma用プラグインです。

GamePad用のキャプチャーボードを用意することなく、PCでGamePadの画面を表示・録画・配信できます。

テレビ側のキャプチャーボードと組み合わせることで、OBS Studioで2画面同時録画・配信も可能です。

### ✨ 主な機能

- GamePadの映像をリアルタイム転送
- 854×480の高画質映像
- 最大30fpsを目標とした配信
- ステレオ音声転送（48kHz）
- 低遅延処理
- 音量調整（0〜400%）
- 明るさ補正（sRGB）
- OBS Studio対応
- キャプチャーボードとの映像同期支援
- ソフト切り替え時の自動再開
- Wii Uメニュー対応
- スクリーンショット保存
- 直近最大15秒間の録画保存
- キーバインド変更
- SDカードを抜かずに画質やIPアドレスを変更可能

### 🖥️ 必要環境

- Aroma導入済みのWii U
- Wii U GamePad
- Windows x64、macOS 12以降（Intel・Appleシリコン）、Linux x86_64のいずれか
- SDカード
- Wii UとPCが同じLANに接続されていること
- OBS Studio（録画・配信する場合）

### 📥 導入方法

1. ページ上部のリンクから `PadLink-v0.9.1.zip` をダウンロードします。
2. ZIPファイルを解凍します。
3. SDフォルダー内のwiiuフォルダーをSDカードのルートにコピーします。
4. Wii UをAromaで起動します。
5. `Windows/PadLink.exe`、`macOS/PadLink`、`Linux/PadLink` のうち、自分のOSに合った受信ソフトを起動します。
6. ブラウザで `http://127.0.0.1:32146/` を開きます。
7. Wii U側のPadLink設定でPCのIPアドレスを指定します。
8. L＋R＋十字キー上で配信を開始します。

詳しい導入方法は同梱の `README_JA.txt` をご覧ください。

### 🎮 操作方法

| ボタン | 操作 |
|---|---|
| L + R + 十字キー上 | 配信開始・停止 |
| L + ZR + B | 通信テスト |
| L + ZR + Y | 音声のみ配信 |
| L + ZR + X | 映像取得方式の切り替え |
| L + ZR + マイナス | 録画クリップ保存 |
| L + 十字キー下 + マイナス | Aroma設定メニュー |

### 🎥 画質設定

| モード | 解像度 | 目標FPS |
|---|---|---|
| HQ | 854×480 | 30fps |
| HQ | 854×480 | 15fps |
| Standard | 640×360 | 30fps |
| Fast | 480×270 | 30fps |
| Lite | 480×270 | 15fps |

### 📡 OBS Studioの設定

ブラウザソースを追加し、以下の設定を入力してください。

- URL `http://127.0.0.1:32146/obs`
- 幅 854
- 高さ 480

軽量表示（解像度と音声を維持し、ブラウザ側の映像を最大15fpsに制限）  
`http://127.0.0.1:32146/obs?lite=1`

映像のみ使用する場合
`http://127.0.0.1:32146/obs?mute=1`

音声の安定性を優先する場合
`http://127.0.0.1:32146/obs?buffer=stable`

### 🤖 AIの使用について

本ソフトウェアは、生成AI（OpenAI ChatGPT）を活用して開発しました。

プログラムの設計、ソースコードの作成、機能の実装、不具合の修正、最適化、テスト、ドキュメントの作成などにAIを使用しています。

v0.9.1はLinux上で模擬データを使い、Chromiumで表示と再接続を確認しました。Windows版とMac版はビルドとファイル検査を行いました。Windows・Mac実機、OBS本体での動作は未確認です。

### ⚠️ 注意事項

- 本ソフトウェアは開発中です。
- ゲームによっては正常に動作しない場合があります。
- 実際の画質、FPS、遅延はゲームや通信環境によって異なります。
- フリーズや音切れ、映像の乱れが発生する可能性があります。
- 信頼できる家庭内LANで使用してください。
- 通信は暗号化されていません。
- 使用前に重要なデータのバックアップを推奨します。
- 自己責任でご使用ください。

### 🐛 不具合報告

不具合や改善要望がありましたらGitHubのIssuesからご報告ください。

---

## 🇺🇸 English

### What is PadLink?

PadLink is an Aroma plugin that streams Wii U GamePad video and audio to your PC in real time over your local network.

It allows you to display, record, and stream your GamePad screen without a dedicated GamePad capture card.

You can also combine PadLink with a conventional capture card to record or stream both the TV and GamePad screens simultaneously using OBS Studio.

### ✨ Features

- Real-time Wii U GamePad video streaming
- High-quality 854×480 video
- Target frame rate of up to 30 FPS
- Stereo audio streaming (48 kHz)
- Low-latency processing
- Adjustable volume (0–400%)
- Brightness correction (sRGB)
- OBS Studio support
- Capture card synchronization assistant
- Automatic streaming resume between supported games
- Wii U Menu support
- Screenshot capture
- Save video clips of up to 15 seconds
- Customizable button combinations
- Change video quality and IP address without removing the SD card

### 🖥️ Requirements

- Wii U with Aroma installed
- Wii U GamePad
- Windows x64, macOS 12+ (Intel or Apple silicon), or Linux x86_64
- SD card
- Wii U and PC connected to the same local network
- OBS Studio (optional, for recording or streaming)

### 📥 Installation

1. Download `PadLink-v0.9.1.zip` using the link at the top of this page.
2. Extract the ZIP file.
3. Copy the wiiu folder inside the SD folder to the root of your SD card.
4. Boot your Wii U with Aroma.
5. Run `Windows/PadLink.exe`, `macOS/PadLink`, or `Linux/PadLink` for your OS. On Linux use `chmod +x Linux/PadLink` if the execute bit was lost.
6. Open `http://127.0.0.1:32146/` in your browser.
7. Open the Aroma configuration menu on your Wii U and select PadLink.
8. Set PC address to Manual and enter your PC's local IPv4 address using Manual IP 1–4.
9. Close the configuration menu.
10. Press L + R + D-Pad Up to start streaming.

### 🎮 Default Controls

| Button Combination | Action |
|---|---|
| L + R + D-Pad Up | Start / Stop streaming |
| L + ZR + B | Connection test |
| L + ZR + Y | Audio-only streaming |
| L + ZR + X | Switch video capture method |
| L + ZR + Minus | Save video clip |
| L + D-Pad Down + Minus | Aroma configuration menu |

### 🎥 Video Quality Settings

| Mode | Resolution | Target FPS |
|---|---|---|
| HQ | 854×480 | 30 FPS |
| HQ | 854×480 | 15 FPS |
| Standard | 640×360 | 30 FPS |
| Fast | 480×270 | 30 FPS |
| Lite | 480×270 | 15 FPS |

### 📡 OBS Studio Setup

Add a Browser Source with the following settings.

- URL `http://127.0.0.1:32146/obs`
- Width 854
- Height 480

Lite mode (up to 15 fps in the browser, same resolution and audio)  
`http://127.0.0.1:32146/obs?lite=1`

Video only
`http://127.0.0.1:32146/obs?mute=1`

Improved audio stability
`http://127.0.0.1:32146/obs?buffer=stable`

### 🤖 AI Disclosure

This software was developed with the assistance of generative AI (OpenAI ChatGPT).

AI was used extensively throughout the development process, including software design, source code generation, feature implementation, debugging, optimization, testing, and documentation.

Version 0.9.1 was tested in Chromium on Linux with simulated data. The Windows and macOS builds were compiled and inspected. This release has not been run on Windows or macOS hardware or in OBS Studio.

### ⚠️ Disclaimer

- This software is still under development.
- Some games may be incompatible.
- Actual video quality, frame rate, and latency depend on the game and network conditions.
- Freezes, audio interruptions, and video glitches may occur.
- Only use this software on a trusted local network.
- Network traffic is not encrypted.
- Backing up important data before use is recommended.
- Use at your own risk.

### 🐛 Bug Reports

If you encounter any issues or have feature requests, please report them through GitHub Issues.

---

## 📦 Version Information

| Component | Version |
|---|---|
| PadLink Package | v0.9.1 |
| Wii U Plugin | v0.7 |
| Windows / macOS / Linux Receiver | v0.9.1 |

## 📜 License

GNU General Public License v3.0 (GPL-3.0)

This software is based in part on the work of the Independent JPEG Group.

PadLink is an unofficial homebrew project and is not affiliated with, endorsed by, or sponsored by Nintendo.

---

Developed by kuiyasaigono with the assistance of OpenAI ChatGPT.
