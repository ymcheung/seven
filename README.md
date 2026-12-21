# しちがつ

しちがつ 是以 [Ladybird](https://github.com/LadybirdBrowser/ladybird) 為基礎開發的網頁瀏覽器，目標是讓 Ladybird 用起來跟 Arc 瀏覽器一樣。
Ladybird 是獨立開發的開放原始碼瀏覽器，採用自家的網頁渲染引擎 LibWeb 和 JavaScript 引擎 LibJS。
目前仍在 Alpha 測試階段，部分網站可能無法正常運作。

## 新增功能

- **[小視窗](Seven/LittleWindow.md)**　快速查資料或開啟外部連結，查完後可將分頁移回原本的視窗。
- **[空間](Seven/Spaces.md)**　從側邊欄切換不同使用者設定檔的分頁群組。每個空間都會保留釘選的分頁和上次選取的分頁。
- **使用者設定檔**　由第一個設定檔管理其他設定檔，每個設定檔都能自選貓咪大頭貼。
- **[跨裝置同步](Seven/ProfileSync.md)**　在同一個區域網路上核對六位數配對碼，即可同步外觀與分頁設定。瀏覽紀錄留在各自的裝置上。
- **[台灣繁體中文介面](https://github.com/ymcheung/seven/pull/5)**　選單、分頁和內建頁面採用台灣常用詞彙。介面語言和網站語言可分開設定。

## 修正與維護

- **Windows**　修正選單圓角出現黑邊、連結預覽遮住小視窗的問題，並讓不同設定檔的空間能在同一個視窗切換。
- **macOS**　修正設定檔同步功能造成的編譯錯誤。
- **版本更新**　停用 Windows 和 macOS 上的 Ladybird 自動更新，避免誤裝上游版本。另提供[追蹤上游版本與驗證 Windows 建置的工具](Seven/README.md)。

---

## Ladybird 上游專案原文

[Ladybird](https://ladybird.org) is a truly independent web browser, using a novel engine based on web standards.

> [!IMPORTANT]
> Ladybird is alpha software, so some websites won’t work, and it will crash sometimes.
> When that happens, tell us! You can report a broken site from inside the browser.
> After a crash, you can read the crash report and decide whether to send it.
> Our [privacy policy](https://ladybird.org/privacy/) has the details.

## Features

We aim to build a complete, usable browser for the modern web.

Ladybird uses a [multi-process architecture](Documentation/ProcessArchitecture.md) with a main UI process,
WebContent renderer processes, and helper processes for tasks such as networking, image decoding, compositing and media.

Documents from different sites run in separate renderer processes, each sandboxed from the rest of the system.
Image decoding and network connections are done out of process, separately for each site, to be more robust against
malicious content.

At the moment, many core library support components are inherited from SerenityOS:

- LibWeb: Web rendering engine
- LibJS: JavaScript engine
- LibWasm: WebAssembly implementation
- LibCrypto/LibTLS: Cryptography primitives and Transport Layer Security
- LibHTTP: HTTP/1.1 client
- LibGfx: 2D Graphics Library, Image Decoding and Rendering
- LibUnicode: Unicode and locale support
- LibMedia: Audio and video playback
- LibCore: Event loop, OS abstraction layer
- LibIPC: Inter-process communication

## How do I run this?

Download the alpha release for Linux or macOS from [ladybird.org](https://ladybird.org/download/).

To build it yourself, see the [build instructions](Documentation/BuildInstructionsLadybird.md).

Ladybird runs on Linux, macOS, Windows (with WSL2), and many other \*Nixes.

## How do I read the documentation?

Code-related documentation can be found in the [documentation](Documentation/) folder.

## Get in touch and participate!

Join [our Discord server](https://discord.gg/nvfjVJ4Svh) to participate in issue and development discussions.

Please read [Getting involved with Ladybird](Documentation/GettingStartedContributing.md) if you're new to Ladybird and want to help.

Before opening an issue, please see the [issue policy](CONTRIBUTING.md#issue-policy) and the [detailed issue-reporting guidelines](ISSUES.md).

The project participation guidelines can be found in [`CONTRIBUTING.md`](CONTRIBUTING.md).

## License

Ladybird is licensed under a 2-clause BSD license.
