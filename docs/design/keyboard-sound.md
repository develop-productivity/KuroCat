# 设计文档：键盘敲击音效（Key Sound）

> 状态：草案（Draft） · 分支：`feat/keyboard-sound` · 日期：2026-11-26
> 范围：macOS / Windows / Linux 三端原生客户端。网页试玩版（`homepage/pet`）列为后续可选项。

---

## 0. 仓库现状梳理

### 0.1 总体结构

KuroCat 是一个**三端各自原生实现**的桌宠。三端之间不共享运行时代码，只共享**数据格式**（`.kurocat` 皮肤、`.kurokb` 键盘）和少量头文件。

| 目录 | 语言 / 技术栈 | 作用 |
|---|---|---|
| `Sources/` | Swift 5 · AppKit · CoreGraphics · IOKit(HID) · CGEventTap · CoreAudio(只读状态) | macOS 客户端（`build.sh` 直接 `swiftc` 编 Universal 二进制，无 Xcode 工程、无 SPM） |
| `windows/src/` | C++17 · Win32 · GDI+ · Raw Input · WinHTTP · MMDevice(只读状态) | Windows 客户端，单文件 `main.cpp` + 若干 header-only 模块，`/MT` 静态链接，约 800 KB 单 exe |
| `linux/src/` | C++17 · GTK3 · Cairo · XInput2 · evdev | Linux / 统信 UOS / 麒麟客户端，CI 在 Debian 10 (glibc 2.28) 里编译 |
| `shared/` | C++17 header-only | Windows 与 Linux 共用的皮肤解析：`SkinSpec.hpp`、`KeyboardSkinSpec.hpp`、`CoatPatterns.hpp`（macOS 有 Swift 镜像实现） |
| `skins/` | JSON | 内置/示例 `.kurocat` 皮肤 |
| `mcp/` | Node.js 零依赖 | MCP Server：AI 生成皮肤、安装社区皮肤/键盘 |
| `homepage/` | 静态 HTML/JS | 官网 + 网页版桌宠（`pet/renderer.js`、`web-pet.js`） |
| `scripts/` `tests/` | Python / Shell / C++ / Swift | 皮肤生成、截图回归、格式解析测试 |
| `.github/workflows/` | GitHub Actions | 三端构建与发版、Pages 部署 |

### 0.2 每端的核心模块（三端同构）

每个平台都由同样的 5 个模块组成，只是语言不同：

| 模块 | macOS | Windows | Linux | 职责 |
|---|---|---|---|---|
| **KeyMap** | `KeyMap.swift` | `KeyMap.hpp` | `KeyMap.hpp` | `PhysicalKey` 枚举（约 80 个物理键）、扫描码/HID usage → `PhysicalKey` 映射、键盘布局坐标 |
| **InputEngine** | `InputEngine.swift` | `InputEngine.hpp` | `InputEngine.hpp` | 全局键鼠监听，多层输入源合并成统一按键状态，发出 `onKeyDown / onKeyUp / onMouseClick`；今日击键统计 |
| **CatPhysics** | `CatPhysics.swift` | `CatPhysics.hpp` | `CatPhysics.hpp` | 弹簧物理与状态机（爪子打键、转头、捕猎、生气、打瞌睡…）；**`CatSettings` 也在这里**（设置项 + 持久化） |
| **CatRenderer** | `CatRenderer.swift` | `CatRenderer.hpp` | `CatRenderer.hpp` | 矢量绘制猫、键盘、鼠标、特效 |
| **App 壳** | `AppDelegate.swift` + `OverlayWindow.swift` + `main.swift` | `main.cpp` | `main.cpp` | 透明置顶窗口、渲染循环、托盘/菜单栏、右键菜单、设置窗口、换装间、更新检查、开机自启 |
| SkinLibrary | （在 `CatPhysics.swift` 内） | `SkinLibrary.hpp` | `SkinLibrary.hpp` | 导入皮肤的存储、按内容哈希命名 |

### 0.3 运行流程

```mermaid
flowchart LR
    subgraph Input["InputEngine（多层输入源）"]
        A1["macOS: IOHIDManager + CGEventTap + NSEvent"]
        A2["Windows: Raw Input + LL 键盘钩子 + GetAsyncKeyState 兜底"]
        A3["Linux: XInput2 线程 + evdev 线程 → 互斥队列"]
    end
    Input -->|"合并去重：只有 up→down 才触发<br/>（长按自动重复不会重复触发）"| CB["onKeyDown / onKeyUp / onMouseClick"]
    CB --> P["CatPhysics.triggerKeyDown<br/>(爪子目标、键帽浮起、统计)"]
    CB --> S["今日击键数持久化"]
    T["渲染定时器<br/>Win 60fps / mac 自适应 / Linux 16~100ms"] --> P2["CatPhysics.update(dt)"]
    P2 --> R["CatRenderer 绘制"] --> W["透明窗口 (ULW / NSWindow / GTK RGBA)"]
    Settings["CatSettings<br/>mac: UserDefaults<br/>Win: HKCU\\Software\\KuroCat<br/>Linux: ~/.config/kurocat/config.ini"] --> P & R
    Menu["右键菜单 / 托盘 / 设置窗口"] --> Settings
```

启动顺序（以 Windows 为例，三端大同小异）：

1. 单实例检测，新版本替换旧进程。
2. `CatSettings` 从注册表/UserDefaults/ini 读设置，读今日统计，加载皮肤库。
3. 挂 `input.onKeyDown / onMouseClick` 回调，将事件送进 `CatPhysics`。
4. 创建透明置顶窗口，注册 Raw Input 和键盘钩子，注册托盘，异步检查更新。
5. 进入帧循环：处理消息 → 到点就 `tickAndRender` → `housekeeping`（全屏检测、听歌检测、置顶修复等）。

### 0.4 依赖关系

```text
main / AppDelegate ──► InputEngine ──► KeyMap
        │                  ▲
        ├──► CatPhysics (含 CatSettings) ──► KeyMap, shared/SkinSpec
        ├──► CatRenderer ──► CatPhysics, KeyMap, shared/{SkinSpec,KeyboardSkinSpec,CoatPatterns}
        └──► SkinLibrary ──► shared/{SkinSpec,KeyboardSkinSpec}
```

外部依赖都是**系统库**，没有第三方库：

- macOS：AppKit, CoreGraphics, QuartzCore, IOKit, CoreAudio, ApplicationServices
- Windows：user32, gdi32, gdiplus, shell32, advapi32, winhttp, wtsapi32, ole32（目标 Win7 SP1 起）
- Linux：gtk+-3.0, cairo, x11, xi, pthread（deb `Depends` 只有 libc6/gtk3/cairo/x11/xi）

> 项目当前完全**没有任何声音输出**。CoreAudio 和 MMDevice 只用来检测“是否在播放音乐”，好让猫戴上耳机。

---

## 1. 目标与非目标

### 目标

1. 按下键盘时，用**真实键盘轴体录音**发出敲击声。可选多套“音效包”，比如青轴、茶轴、红轴、静电容、IBM 弹簧。
2. 音效包既可以是**自己录的**，也可以是**网上下载的**（转换或导入）。
3. 延迟低，体感“跟手”。目标是从按下到出声 ≤ 20 ms，Linux ≤ 30 ms。
4. 支持快速连打和多键同按，声音不能吞音或爆音。
5. **默认关闭**，不能让老用户更新后突然出声。可调音量，可在菜单里一键开关。
6. 保持项目调性：Windows 仍是单 exe、零运行时依赖、仍兼容 Win7；Linux 不新增 deb 依赖；隐私承诺不变（不记录按键内容）。

### 非目标（本期不做）

- 鼠标点击音效（放到 P2，架构上预留）。
- 打字时实时变调做“音乐”之类的玩法。
- 音效包在线商店。P2 与皮肤工坊打通。

---

## 2. 总体方案

### 2.1 架构

新增一个独立模块 **KeySound**。它只依赖 `PhysicalKey`，不依赖 CatPhysics 和渲染：

```text
InputEngine ──onKeySound(key, isDown)──► KeySoundEngine
                                           ├─ SoundPackLibrary   (扫描 / 导入 / 解析 pack.json)
                                           ├─ SoundPack          (已解码到内存的 PCM 样本 + 分组映射)
                                           ├─ Voice 调度         (随机变体、音高/音量抖动、立体声定位)
                                           └─ 音频后端
                                                ├─ macOS: AVAudioEngine + AVAudioPlayerNode 池
                                                └─ Win/Linux: 自研小混音器 + miniaudio 设备层
```

**原则：尽量新增文件，少改现有文件。** 这是 fork 项目，上游的 `main.cpp` 和 `AppDelegate.swift` 改得很频繁，把改动压缩在少数几处挂接点，后续 rebase 上游时冲突最少。

### 2.2 音频后端选型

| 方案 | 优点 | 缺点 | 结论 |
|---|---|---|---|
| Win `PlaySound` | 零代码 | **不能叠加**，新声音会打断旧声音，快速连打全是断音 | ✗ |
| Win `waveOut` 多句柄 | Win7 可用 | 延迟 50 ms 以上，句柄管理麻烦 | ✗ |
| XAudio2 | 低延迟、能混音 | Win7 需要单独装 DirectX 运行库（xaudio2_7），破坏“零依赖” | ✗ |
| 手写 WASAPI 共享模式 | Vista+ 自带，延迟约 10 ms | 代码量大，还要单独写 Linux 版 | 备选 |
| **miniaudio**（单头文件，Public Domain / MIT-0） | 一份代码覆盖 WASAPI/WinMM、PulseAudio/PipeWire/ALSA、CoreAudio。**Linux 运行时 dlopen 音频库，不新增链接依赖**。自带 WAV/MP3/FLAC 解码 | Windows exe 预估增大 150~300 KB（需实测） | **✓ Win/Linux 采用** |
| macOS AVAudioEngine | 系统原生，Swift 直接用，低延迟，自带混音、音高变化 | 只能用于 macOS | **✓ macOS 采用** |

关于 macOS，也可以用 miniaudio 统一三端：用 clang 编出 `.o`，再通过 `-import-objc-header` 桥接。但 `build.sh` 目前是纯 `swiftc`，引入 C 编译步骤会让构建变复杂。另外项目已有“Swift 镜像实现 C++ 逻辑”的惯例（`SkinSpec`），所以 macOS 用 AVAudioEngine 更顺手。**这一点留作待决问题（§10）。**

miniaudio 的裁剪编译宏，用来控制体积：

```c
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE           // 不用高层 engine，自己混音（更小、行为可控）
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
// Windows:
#define MA_ENABLE_WASAPI
#define MA_ENABLE_WINMM        // 兜底
// Linux:
#define MA_ENABLE_PULSEAUDIO   // PipeWire 通过 pipewire-pulse 兼容
#define MA_ENABLE_ALSA
```

把 miniaudio 放在 `third_party/miniaudio/`，锁定具体版本号，附带 LICENSE。

### 2.3 混音器设计（Win/Linux 共用：`shared/KeySoundMixer.hpp`）

- **预解码**：加载音效包时，把所有样本一次性解码并重采样成设备采样率（48 kHz）的 float32 单声道，常驻内存。一套包约 20~40 个样本 × 150 ms，内存 < 1 MB。
- **Voice 池**：固定 24 个 voice，不在音频线程上分配内存。voice 满了就“抢占最老的”（voice stealing）。
- **触发通道**：输入线程把 `{sampleId, gain, pitch, pan}` 写进无锁 SPSC 环形缓冲，音频回调线程读取后启动 voice。Linux 有两个输入线程，但它们在 `mu_` 锁内入队，生产者等效于单个。
- **防“机关枪”效果**：
  - 同一分组有多个变体时随机选，且不连续两次选中同一个；
  - 音高抖动 ±3%（线性插值重采样），音量抖动 ±1.5 dB；
  - 可选**立体声定位**：按键在键盘上的 x 坐标映射到 pan ∈ [-0.35, 0.35]，左手键偏左、右手键偏右。`KeyboardLayout` 已经有每个键的坐标，可以直接用。
- **防爆音**：主总线加一个软限幅（`tanh` 或简单 limiter）。voice 被抢占时做 2 ms 淡出。
- **空闲挂起设备（P0 必做）**：Windows 上只要有音频流处于活动状态，系统就会报告 “An audio stream is currently in use”，阻止电脑自动睡眠（`powercfg /requests` 可见）。macOS 的 CoreAudio IO 运行时也会持有电源断言。所以要在**最后一次按键 30 s 后停止设备**，下次按键再启动。设备冷启动约 30~80 ms，所以打字停顿后的第一下声音会略晚，后续按键正常。

### 2.4 macOS 实现（`Sources/KeySound.swift`）

- 一个 `AVAudioEngine`，挂 16 个 `AVAudioPlayerNode`（轮询使用），每个后接 `AVAudioUnitVarispeed` 做音高抖动，pan 用 player node 的 `pan` 属性。
- 样本加载为 `AVAudioPCMBuffer`，触发时调用 `scheduleBuffer(_:at:nil, options: .interrupts)` 再 `play()`。
- 监听 `AVAudioEngineConfigurationChange`（插拔耳机、切换输出设备）后重启引擎。系统睡眠/唤醒复用 `observePowerNotifications()`（[AppDelegate.swift:211](../../Sources/AppDelegate.swift#L211)）里的逻辑。
- `build.sh` 增加 `-framework AVFoundation`，把 `Resources/sounds/` 拷进 `.app/Contents/Resources/sounds/`。
- **不需要任何新的系统权限**（声音输出不受 TCC 管控）。

---

## 3. 触发点：在哪里发声

关键约束有两条：**延迟要低**，**合成的按键抬起事件不能出声**。

### 3.1 各端现状与改法

| 平台 | 现有 `onKeyDown` 触发位置 | 所在线程 / 延迟 | 改法 |
|---|---|---|---|
| macOS | `setKeyState` → `onKeyDown`（[InputEngine.swift:823](../../Sources/InputEngine.swift#L823)）。HID 回调挂在主 RunLoop 上 | 主线程，即时 | 在 `setKeyState` 的 up→down / down→up 分支里额外调用 `onKeySound?(key, isDown)` |
| Windows | `handleRawInput` → `recomputeUnifiedKeys` → `onKeyDown`（[InputEngine.hpp:523](../../windows/src/InputEngine.hpp#L523)） | 主线程消息循环，最多晚 1 帧（约 16 ms） | 在 `recomputeUnifiedKeys` 的边沿处调用 `onKeySound` |
| **Linux** | XI2 / evdev 线程 `pushKey` 入队，**等渲染帧 `pollAndDrain` 时**才执行 `setKeyState` → `onKeyDown`（[InputEngine.hpp:85](../../linux/src/InputEngine.hpp#L85)） | **帧间隔 33~100 ms**，空闲打瞌睡时 100 ms，延迟明显可感知 | **必须提前到 `pushKey`（[InputEngine.hpp:356](../../linux/src/InputEngine.hpp#L356)）里触发**：在 `mu_` 锁内维护一个 `soundDownKeys_` 集合，给 XI2 和 evdev 两路来源去重，只在集合状态变化时发声 |

### 3.2 合成抬起事件不能出声

为了修复“按键卡住”，三端都有补发 `onKeyUp` 的逻辑。这些事件不是真实抬起，不能发出抬起音：

- macOS：`reconcileStuckKeys`（[InputEngine.swift:309](../../Sources/InputEngine.swift#L309)）、`resetAllKeys`（[:358](../../Sources/InputEngine.swift#L358)）
- Windows：`resetAllState`（[InputEngine.hpp:242](../../windows/src/InputEngine.hpp#L242)）、`pollAsyncFallback` 中的过期清理（[:431](../../windows/src/InputEngine.hpp#L431)）
- Linux：`isResetKeys` 分支、`forceReleaseKey`（[InputEngine.hpp:402](../../linux/src/InputEngine.hpp#L402)）

**方案**：新增**专用回调** `onKeySound(PhysicalKey, bool isDown)`，只在“真实硬件边沿”的代码路径里调用，上面这些合成路径不调用。现有 `onKeyDown/onKeyUp` 的签名和行为都不动，CatPhysics 不受影响。

### 3.3 挂接 App 壳

| 平台 | 位置 | 改动 |
|---|---|---|
| macOS | [AppDelegate.swift:91](../../Sources/AppDelegate.swift#L91) 附近 | `engine.onKeySound = { KeySoundEngine.shared.trigger($0, $1) }`（在当前线程直接调用，**不**走 `DispatchQueue.main.async`） |
| Windows | [main.cpp:3584](../../windows/src/main.cpp#L3584) 附近 | `app.input.onKeySound = [&](PhysicalKey k, bool d){ app.keySound.trigger(k, d); };` |
| Linux | [main.cpp:2600](../../linux/src/main.cpp#L2600) 附近 | 同上。注意回调发生在输入线程，`trigger` 必须线程安全（只写环形缓冲） |

---

## 4. 音效包格式（`.kurosnd` / 目录）

### 4.1 目录结构

```text
<数据目录>/sounds/<pack-id>/
├── pack.json
├── down_01.wav  down_02.wav  down_03.wav ...
├── up_01.wav    up_02.wav ...
├── space_down_01.wav  space_up_01.wav
├── enter_down_01.wav  ...
└── LICENSE.txt          (可选，强烈建议)
```

数据目录与现有 `skins/`、`keyboards/` 同级：

- macOS：`~/Library/Application Support/KuroCat/sounds/`
- Windows：`%APPDATA%\KuroCat\sounds\`
- Linux：`$XDG_DATA_HOME/kurocat/sounds/`（默认 `~/.local/share/kurocat/sounds/`，与现有 `skins/` 一致）

分发形式：`.kurosnd` 就是**把上述目录打成 zip 并改扩展名**。P0 只支持“导入文件夹”；P1 加 zip 导入，Win/Linux 用 miniz（单文件，MIT），macOS 用 `/usr/bin/ditto` 或 `Archive`。

### 4.2 `pack.json`（formatVersion 1）

```jsonc
{
  "formatVersion": 1,
  "name": "Cherry MX 青轴",
  "nameEn": "Cherry MX Blue",
  "author": "your-name",
  "license": "CC0-1.0",              // 必填：方便判断能否再分发
  "switch": "clicky",                // 信息字段：linear / tactile / clicky / topre / buckling-spring
  "volume": 1.0,                     // 包内整体增益 0~2
  "pitchJitter": 0.03,               // 可选，覆盖默认值
  "gainJitterDb": 1.5,
  "groups": {
    "default":   { "down": ["down_01.wav", "down_02.wav", "down_03.wav"], "up": ["up_01.wav", "up_02.wav"] },
    "space":     { "down": ["space_down_01.wav"], "up": ["space_up_01.wav"] },
    "enter":     { "down": ["enter_down_01.wav"], "up": ["enter_up_01.wav"] },
    "backspace": { "down": ["bs_down_01.wav"] },
    "modifier":  { "down": ["mod_down_01.wav"] }
  },
  "keys": {                          // 可选：把某个 PhysicalKey 指到指定分组，覆盖内置映射
    "Tab": "modifier",
    "CapsLock": "modifier"
  }
}
```

**内置分组映射**（`keys` 未覆盖时生效）：

| 分组 | PhysicalKey |
|---|---|
| `space` | Space |
| `enter` | Enter |
| `backspace` | Backspace, ForwardDelete |
| `modifier` | Left/RightShift, Left/RightControl, Left/RightOption, Left/RightCommand, Fn, CapsLock, Tab |
| `default` | 其余全部 |

**回退规则**：找不到的分组回退到 `default`；`up` 没提供就不放抬起音；只有 `default.down` 是必填项。

**解析规则沿用 `.kurocat` 的风格**（见 [skin-format.md](../skin-format.md)）：数字超出范围就夹到合法范围；未知字段忽略；文件缺失或格式错误时整包拒绝并给出中文原因；`formatVersion > 1` 时提示升级。单个音频文件限制为 ≤ 2 s、≤ 1 MB，整包 ≤ 20 MB。

**音频格式**：P0 只支持 **WAV（PCM 16/24-bit 或 float，单声道或立体声，任意采样率，加载时重采样）**。MP3/FLAC 在 Win/Linux 上由 miniaudio 免费支持，macOS 的 AVAudioFile 也支持，所以 P1 可以放开。**OGG 暂不支持**：需要额外引入 stb_vorbis，而且 AVAudioFile 不支持 OGG。从 Mechvibes 导入的包先用转换脚本转成 WAV，见 §5.3。

解析器：`shared/SoundPackSpec.hpp`（C++，Win/Linux 共用）+ `Sources/SoundPackSpec.swift`（Swift 镜像），与 `SkinSpec` 的组织方式保持一致。

### 4.3 内置音效包

- 内置 **1~2 套**即可，比如一套线性轴和一套段落轴。每套约 10~15 个样本，16-bit 48 kHz 单声道，每个约 120 ms，单套约 150 KB。
- 打包方式：
  - Windows / Linux：用脚本 `scripts/sound/embed_pack.py` 生成 `shared/BuiltinSoundPacks.inc`（字节数组），编进二进制。Windows 仍是单 exe。
  - macOS：放进 `Resources/sounds/`，`build.sh` 拷贝到 bundle。
- **内置包的音频必须是自己录制的或 CC0 授权**（见 §5），并在包内附 `LICENSE.txt`。

---

## 5. 音频素材来源

### 5.1 自己录制（推荐，版权最干净）

**设备与环境**：

- 尽量用领夹麦或电容麦；手机也可以，但要关闭降噪和 AGC（用“语音备忘录”这类 App 的“无损/原始”模式）。
- 选安静的房间，关掉风扇和空调；键盘下垫桌垫，减少桌面共振（也可以故意保留，作为特色）。
- 麦克风距键盘 10~20 cm，对准键盘中部偏上方。

**录制内容**（每一组都**慢速按下，停一下，再抬起**，让按下声和抬起声分开）：

| 分组 | 录哪些键 | 变体数 |
|---|---|---|
| default | 字母区多个键（F、J、A、L、Q、P…） | 按下 6~8 个，抬起 4~6 个 |
| space | 空格的左、中、右 | 各 2~3 个 |
| enter | 回车 | 3 个 |
| backspace | 退格 | 3 个 |
| modifier | Shift、Ctrl、Tab | 3~4 个 |

**后期处理**（提供脚本 `scripts/sound/slice_recording.py`，依赖 numpy 和 soundfile，可选 ffmpeg）：

1. 录音格式：48 kHz / 24-bit / 单声道 WAV。
2. 起音检测（onset detection）自动切片，每片保留 2~3 ms 前置。超过 300 ms 截断，尾部做 5 ms 淡出。
3. 降噪（可选），去直流，高通 40 Hz。
4. 响度对齐：所有包统一到同一峰值（-3 dBFS）或同一 LUFS，避免切换音效包时音量忽大忽小。
5. 按 §4.1 的规则命名，并生成 `pack.json` 草稿。

### 5.2 网上下载

| 来源 | 说明 | 注意 |
|---|---|---|
| freesound.org | 搜 “mechanical keyboard switch”、“cherry mx” 等 | **只选 CC0**（可内置再分发）或 CC-BY（需在 LICENSE 中署名）；**避免 CC-BY-NC**，因为本项目 MIT 开源并公开分发 |
| Mechvibes 社区音效包 | 数量最多，涵盖各种轴体 | 每个包的版权各不相同，很多是从视频里截取的，来源不明。**只供用户自己本地导入，不内置进仓库，也不在官方渠道分发** |
| 键盘评测视频 | — | **不要使用**，版权属于视频作者 |

### 5.3 Mechvibes 包转换（P1）

Mechvibes 的 `config.json` 有两种模式：

- `key_define_type: "single"`：一个 OGG 文件，`defines` 用 uiohook 扫描码映射到 `[startMs, durationMs]` 片段；
- `key_define_type: "multi"`：每个键对应一个独立文件。

提供 `scripts/sound/convert_mechvibes.py`：读取 config，按片段切出音频（ffmpeg），用 uiohook 码 → `PhysicalKey` 映射表（Space=57、Enter=28、Backspace=14、Tab=15、Shift=42/54…）生成对应分组，最后输出 KuroCat 音效包目录。是否在客户端内原生导入 Mechvibes，留到 P2 再定（需要 stb_vorbis 和 macOS 上的 OGG 解码）。

---

## 6. 设置项与 UI

### 6.1 新增设置

| 键名 | 类型 | 默认值 | 说明 |
|---|---|---|---|
| `KeySoundEnabled` | bool | **false** | 总开关 |
| `KeySoundPack` | string | 内置包 id | 当前音效包 |
| `KeySoundVolume` | int 0~100 | 60 | 相对音量（叠加系统音量） |
| `KeySoundKeyUp` | bool | true | 是否播放抬起音（包内有抬起音时才生效） |
| `KeySoundStereo` | bool | true | 按键位做立体声定位 |
| `KeySoundMuteFullscreen` | bool | false | 前台全屏（游戏）时静音（复用现有全屏检测） |

持久化位置：

- macOS：`CatSettings` 加属性，`UserDefaults` 键名为 `KuroCat.KeySoundEnabled` 等（[CatPhysics.swift:55](../../Sources/CatPhysics.swift#L55)）
- Windows：`CatSettings::loadFromRegistry/saveToRegistry`（[CatPhysics.hpp:76](../../windows/src/CatPhysics.hpp#L76)）
- Linux：`CatSettings::load/save` 读写 `config.ini`（[CatPhysics.hpp:89](../../linux/src/CatPhysics.hpp#L89)）

### 6.2 菜单与设置窗口

- **右键菜单 / 托盘菜单**新增子菜单「键盘音效 🔊」：
  - ☑ 开启敲击音效
  - 音效包：单选列表（内置包 + 已导入的包）
  - 音量：25% / 50% / 75% / 100%
  - 导入音效包…　·　打开音效文件夹
- **设置窗口**新增一张卡片「声音」：开关、音效包下拉框、音量滑块、抬起音开关、立体声开关、全屏静音开关、「试听」按钮（依次播放 A、Space、Enter）。
- 对应代码位置：mac `buildMenu`（[AppDelegate.swift:462](../../Sources/AppDelegate.swift#L462)）与 `SettingsWindowController`（[OverlayWindow.swift:1220](../../Sources/OverlayWindow.swift#L1220)）；Win `showContextMenu`（[main.cpp:2381](../../windows/src/main.cpp#L2381)）与 `settingsWndProc`（[:1918](../../windows/src/main.cpp#L1918)）；Linux `showPopupMenu`（[main.cpp:1881](../../linux/src/main.cpp#L1881)）与 `showSettingsWindow`（[:1386](../../linux/src/main.cpp#L1386)）。
- 文案沿用现有 `tr(zh, en)` 双语写法。

---

## 7. 边界情况与风险

| 场景 | 处理 |
|---|---|
| 长按触发自动重复 | 输入层已按“up→down 边沿”去重，长按只响一次 ✓ |
| Linux 上 XI2 和 evdev 双重上报 | `pushKey` 里用 `soundDownKeys_` 去重（§3.1） |
| 合成抬起事件 | 走专用 `onKeySound`，不在合成路径里调用（§3.2） |
| 快速连打或多键同按 | 24 个 voice 加抢占，软限幅 |
| 插拔耳机、切换默认输出设备 | miniaudio 在 WASAPI/CoreAudio 下会自动跟随默认设备；AVAudioEngine 监听配置变更后重启 |
| 睡眠、锁屏、唤醒 | 睡眠前停止设备，唤醒后按需重启。Win 走 `WM_POWERBROADCAST`（[main.cpp:2961](../../windows/src/main.cpp#L2961)），mac 走 `observePowerNotifications` |
| 阻止系统自动睡眠 | 空闲 30 s 后停止设备（§2.3） |
| 没有音频设备或打开失败 | 静默降级，菜单里提示“未找到音频输出设备”，不影响桌宠其他功能 |
| 以管理员身份运行（Windows） | 声音输出不受 UIPI 影响 ✓ |
| OBS 直播 | 直播用户若想让观众听到敲击声，需要 OBS 采集桌面音频（默认就有）；在 OBS 指南里补一句说明 |
| 隐私 | 音效模块只接收 `PhysicalKey` 和分组，不存储、不记录；README 隐私条款不变 |
| 声音和动画是否同步 | 声音比动画先发出（动画要等下一帧），通常感觉反而更“跟手”。如果介意可在设置里加延迟补偿，不建议 |
| Windows 体积 | miniaudio 裁剪后需实测。若超出预期，可退回手写 WASAPI 方案（§2.2 备选） |
| Linux glibc 2.28 和 UOS/麒麟 | miniaudio 用 dlopen 加载 `libpulse.so.0` / `libasound.so.2`，构建只需 `-ldl`。需在 Debian 10 CI 和 UOS 实机上验证 |

---

## 8. 改动清单

### 新增

```text
third_party/miniaudio/miniaudio.h, LICENSE        # 锁定版本
shared/SoundPackSpec.hpp                          # pack.json 解析 + 分组映射
shared/KeySoundMixer.hpp                          # voice 池 / 环形缓冲 / 混音 / 限幅（平台无关）
shared/KeySoundEngine.hpp                         # miniaudio 设备 + 空闲挂起 + 包加载（Win/Linux 共用）
shared/BuiltinSoundPacks.inc                      # 由脚本生成的内置包字节数组
windows/src/KeySound.hpp                          # 薄适配：%APPDATA% 路径 / 导入对话框
linux/src/KeySound.hpp                            # 薄适配：XDG 路径 / GTK 导入
Sources/KeySound.swift                            # AVAudioEngine 实现
Sources/SoundPackSpec.swift                       # Swift 镜像解析器
Resources/sounds/<builtin>/...                    # macOS 内置包
sounds/<builtin>/...                              # 内置包源文件（录音整理后的 WAV + pack.json + LICENSE）
docs/sound-pack-format.md                         # 音效包格式规范
scripts/sound/slice_recording.py                  # 录音切片 / 归一化 / 生成 pack.json
scripts/sound/convert_mechvibes.py                # Mechvibes → KuroCat
scripts/sound/embed_pack.py                       # 生成 BuiltinSoundPacks.inc
tests/sound-pack/parse_test.cpp                   # 解析器单测（参照 tests/skin-format）
```

### 修改（尽量只加挂接点）

| 文件 | 改动 |
|---|---|
| `build.sh` | 加入新的 Swift 源文件、`-framework AVFoundation`，拷贝 `Resources/sounds` |
| `windows/CMakeLists.txt`, `windows/build.bat` | include 路径；MinGW 链接 `-lole32`（已有） |
| `linux/build.sh` | 加 `-ldl` |
| `linux/build_deb.sh`, `linux/install.sh` | 无需改动（内置包已编进二进制）。`Depends` 不变 |
| `*/InputEngine.*` | 新增 `onKeySound` 回调与 Linux `soundDownKeys_` |
| `*/CatPhysics.*`（CatSettings） | 新增 6 个设置项及其持久化 |
| `Sources/AppDelegate.swift`, `windows/src/main.cpp`, `linux/src/main.cpp` | 初始化 KeySound，挂回调，加菜单项，处理睡眠和退出 |
| `Sources/OverlayWindow.swift`, Win/Linux 设置窗口 | 新增「声音」卡片 |
| `.github/workflows/build.yml` | 运行音效包解析单测 |
| `README.md` / `README.en.md` | 功能说明 + 素材许可说明 |

---

## 9. 分期计划

| 阶段 | 内容 | 验收标准 |
|---|---|---|
| **P0 · MVP** | 三端音频后端；1 套内置包（自录或 CC0）；`onKeySound` 挂接（含 Linux 提前触发和合成事件过滤）；开关、音量、选包菜单；设置持久化；空闲挂起设备 | 三端连续打字（≥ 10 键/秒）不吞音、不爆音；按下到出声延迟主观无感（用手机慢动作录像测，≤ 30 ms）；关闭时零开销（不打开音频设备）；Windows 下 `powercfg /requests` 空闲 30 s 后无音频请求 |
| **P1 · 完善** | 设置窗口「声音」卡片；导入文件夹和 `.kurosnd`；抬起音、多变体、音高/音量抖动、立体声定位；第 2 套内置包；`scripts/sound/*` 工具链；格式文档与单测；Mechvibes 转换脚本 | 自录一套包，用脚本处理后能成功导入并播放；解析单测在 CI 通过 |
| **P2 · 生态（可选）** | 鼠标点击音；全屏静音；网页版桌宠用 WebAudio 实现同一格式；MCP Server 增加 `list/install_sound_pack`；与皮肤工坊打通；客户端原生导入 Mechvibes | — |

建议实现顺序：**先做 Windows 或 Linux**（共享 C++ 代码，验证 miniaudio、混音器和包格式），再移植到 macOS。

---

## 10. 待决问题

1. macOS 是否也改用 miniaudio，三端统一一份混音代码？（代价：`build.sh` 要引入 clang 编译 C 和桥接头文件。）
2. 内置包选哪两种轴体？由谁录制？
3. ~~是否提 PR 回上游？~~ **已决定：目标是合回上游 `chanke17/KuroCat`。** 先在上游开 Issue 讨论方案，等维护者认可后再做 P0 并提 PR。所以从 P0 开始就按上游的代码风格、双语文案和 CI 约定来写，提交要拆得小而独立。

---

## 11. Fork 开发流程建议

```bash
git remote add upstream https://github.com/chanke17/KuroCat.git   # 一次性
git fetch upstream
git checkout feat/keyboard-sound
git rebase upstream/main            # 定期同步上游；改动集中在新文件，冲突面小
```

- 每个阶段拆成独立提交，三端分开提交，方便回滚和向上游提 PR。
- 不把第三方或来源不明的音频提交进仓库，`sounds/` 下每个包都必须带 `LICENSE.txt`。
