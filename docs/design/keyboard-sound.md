# 设计文档：键盘敲击音效（Key Sound）

> 状态：**v2 · 方案已获维护者认可**（[chanke17/KuroCat#48](https://github.com/chanke17/KuroCat/issues/48)）
> 分支：`feat/keyboard-sound` · 基于上游 `main` @ `c0b159c`（v1.6.3 之后）· 更新：2026-11-30
> 范围：macOS / Windows / Linux 三端原生客户端；网页版桌宠列为可选后续项。

**v2 相对 v1 的变化**

- 按上游 v1.6.3 的代码重新核对第 0 节的模块介绍和所有代码位置，v1 里的行号已全部过时。
- 界面文案从中英两语改为**中 / 英 / 俄三语**（§6）。
- 写入维护者在 Issue 里定下的约束：可以引入 miniaudio；Windows exe 最多增加约 320 KB；可以按平台拆成多个 PR（§9）。
- 写入上游 `AGENTS.md` 的开发规范：三端行为和配置项保持一致、提交前要跑的检查、更新 `docs/PRODUCT_PROGRESS.md`（§9.2）。
- 重写 Mechvibes 转换，同时支持新旧两种格式（§5.3），参考了 Issue 里 Tommyapi 的补充说明。

---

## 0. 仓库现状（上游 v1.6.3）

### 0.1 总体结构

三端各自用原生语言实现，彼此不共用运行时代码，只共享**数据格式**和 `shared/` 下的一批 C++ 头文件。代码总量约 5.7 万行。

| 目录 | 技术栈 | 作用 |
|---|---|---|
| `Sources/` | Swift · AppKit · IOKit(HID) · CGEventTap · GameController | macOS 客户端，`build.sh` 直接用 `swiftc` 编 Universal 二进制 |
| `windows/src/` | C++17 · Win32 · GDI+ · Raw Input · XInput/HID | Windows 客户端，`main.cpp` 加若干 header-only 模块，`/MT` 静态链接成单 exe |
| `linux/src/` | C++17 · GTK3 · Cairo · XInput2 · evdev | Linux / 统信 UOS / 麒麟客户端，CI 在 Debian 10（glibc 2.28）里编译 |
| `shared/` | C++17 header-only | Windows / Linux 共用：皮肤解析 `SkinSpec` / `KeyboardSkinSpec`、三语 `UiLanguage`、更新校验 `UpdateVerify`、手柄 `Gamepad*`、换肤动画 `SkinSwap`、坐标参数 `rig.json` → `Rig.hpp` |
| `scripts/` `tests/` | Shell / Python / C++ / Swift | 坐标生成与校验、皮肤与闭眼回归、解析器与更新校验单测 |
| `mcp/` `homepage/` | Node.js / 静态站 | MCP Server、官网与网页版桌宠 |
| `AGENTS.md`、`docs/PRODUCT_PROGRESS.md` | 文档 | **开发规范与进度台账，改代码前必读** |

### 0.2 每端的模块（三端同构）

| 模块 | macOS | Windows | Linux | 职责 |
|---|---|---|---|---|
| KeyMap | `KeyMap.swift` | `KeyMap.hpp` | `KeyMap.hpp` | `PhysicalKey` 枚举、扫描码映射、键盘布局坐标 |
| InputEngine | `InputEngine.swift` | `InputEngine.hpp` | `InputEngine.hpp` | 全局键鼠监听，合并多路输入源，发出 `onKeyDown` / `onKeyUp` / `onMouseClick` |
| GamepadInput | （在 App 壳内） | `GamepadInput.hpp` | `GamepadInput.hpp` | 手柄模式输入 |
| CatPhysics | `CatPhysics.swift` | `CatPhysics.hpp` | `CatPhysics.hpp` | 动作与状态机；**`CatSettings`（设置项与持久化）和三语函数也在这里** |
| CatRenderer | `CatRenderer.swift` | `CatRenderer.hpp` | `CatRenderer.hpp` | 矢量绘制 |
| App 壳 | `AppDelegate.swift` + `OverlayWindow.swift` | `main.cpp` | `main.cpp` | 窗口、渲染循环、托盘、右键菜单、设置窗口（「外观 / 互动 / 系统」三页）、更新 |

### 0.3 运行流程

```mermaid
flowchart LR
    subgraph Input["InputEngine（多路输入）"]
        A1["macOS: IOHIDManager + CGEventTap"]
        A2["Windows: Raw Input + 低级键盘钩子 + GetAsyncKeyState 兜底"]
        A3["Linux: XInput2 线程 + evdev 线程 → 加锁队列"]
    end
    Input -->|"只在 抬起→按下 时触发<br/>（长按自动重复不会重复触发）"| CB["onKeyDown / onKeyUp"]
    CB --> P["CatPhysics（爪子、键帽、统计）"]
    T["渲染定时器"] --> P2["CatPhysics.update"] --> R["CatRenderer"] --> W["透明置顶窗口"]
    S["CatSettings<br/>mac: UserDefaults · Win: 注册表 HKCU\\Software\\KuroCat<br/>Linux: ~/.config/kurocat/config.ini"] --> P & R
```

### 0.4 依赖

只依赖系统库，目前没有第三方库。**整个项目目前没有任何声音输出代码。** CoreAudio / MMDevice / MPRIS 只用来检测“是否在播放音乐”，以便给猫戴上耳机。

---

## 1. 目标与非目标

**目标**

1. 按键时播放真实键盘轴体的录音，可以切换音效包（青轴、茶轴、静电容等）。
2. 音效包可以自己录，也可以把网上下载的包转换后导入。
3. 低延迟：从按下到出声 ≤ 20 ms，Linux ≤ 30 ms。
4. 快速连打、多键同按时不吞音、不爆音。
5. **默认关闭**，可调音量，可在菜单里一键开关。
6. 遵守项目约束：
   - Windows 仍是单 exe、零运行时依赖，体积增加 ≤ 320 KB；
   - Linux 不新增 deb 依赖；
   - 隐私承诺不变；
   - 三端行为和配置项一致，界面文案三语。

**非目标（本期不做）**：鼠标和手柄的按键音、打字变调等玩法、音效包在线商店。

---

## 2. 总体方案

### 2.1 架构

新增一个独立模块 **KeySound**。它只认识 `PhysicalKey`，不依赖物理动画和渲染：

```text
InputEngine ──onKeySound(key, isDown)──► KeySoundEngine
                                           ├─ SoundPackLibrary   扫描 / 导入 / 解析 pack.json
                                           ├─ SoundPack          解码到内存的 PCM 样本 + 分组映射
                                           ├─ Voice 调度          随机变体、音高/音量抖动、立体声定位
                                           └─ 音频后端
                                                ├─ macOS: AVAudioEngine + AVAudioPlayerNode 池
                                                └─ Windows / Linux: 共用的 C++ 混音器 + miniaudio 设备层
```

**原则：尽量新增文件，现有文件只加少量挂接代码。** 上游的 `main.cpp`（Windows 5740 行、Linux 3705 行）和 `AppDelegate.swift` 改动频繁，改动面越小，后续同步上游时冲突越少。

### 2.2 音频后端

| 方案 | 结论 | 原因 |
|---|---|---|
| Win `PlaySound` | ✗ | 不能叠加播放，快速连打会互相打断 |
| Win `waveOut` | ✗ | 延迟 > 50 ms |
| XAudio2 | ✗ | Win7 需要额外装运行库，破坏“零依赖” |
| **miniaudio**（单头文件，Public Domain / MIT-0） | **✓ Windows / Linux** | 维护者已同意引入。一份代码覆盖 WASAPI/WinMM 和 PulseAudio(PipeWire)/ALSA；Linux 运行时 dlopen 加载音频库，不新增链接依赖 |
| **AVAudioEngine** | **✓ macOS** | 系统自带，Swift 直接使用，不改 `build.sh` 的纯 swiftc 构建方式 |

miniaudio 放在 `third_party/miniaudio/`，锁定版本并附带 LICENSE。只编译需要的部分，控制体积：

```c
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_ENGINE            // 不用 miniaudio 的高层 engine，混音自己写（更小、行为可控）
#define MA_NO_NODE_GRAPH
#define MA_NO_RESOURCE_MANAGER
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_WASAPI        // Windows
#define MA_ENABLE_WINMM         // Windows 兜底
#define MA_ENABLE_PULSEAUDIO    // Linux（PipeWire 经 pipewire-pulse 兼容）
#define MA_ENABLE_ALSA          // Linux 兜底
```

### 2.3 混音器（Windows / Linux 共用：`shared/KeySoundMixer.hpp`）

- **预解码**：加载音效包时，把所有样本一次性解码、重采样成 48 kHz float32 单声道，常驻内存。一套包 < 1 MB。
- **Voice 池**：24 个 voice，音频线程上不分配内存；voice 用满时抢占最老的那个，并做 2 ms 淡出。
- **触发通道**：输入线程把 `{样本, 音量, 音高, 声像}` 写进无锁环形缓冲，音频回调线程读取后开始播放。
- **避免“机关枪”效果**：
  - 同一组有多个变体时随机选，且不连续两次选同一个；
  - 音高随机 ±3%，音量随机 ±1.5 dB；
  - 可选按键位做立体声定位：左手键声音偏左、右手键偏右，用 `KeyboardLayout` 里已有的键坐标计算。
- **防爆音**：总线上加软限幅。
- **空闲关闭设备（第一版就要做）**：最后一次按键 30 s 后关闭音频设备。音频流开着时，Windows 会阻止系统自动睡眠（`powercfg /requests` 里能看到 “audio stream in use”），macOS 也会持有电源断言。代价是停顿后第一下声音晚 30~80 ms。

### 2.4 macOS（`Sources/KeySound.swift`）

- 一个 `AVAudioEngine`，挂 16 个 `AVAudioPlayerNode` 轮流使用；每个 player 后面接 `AVAudioUnitVarispeed` 做音高变化，用 `pan` 做立体声。
- 监听 `AVAudioEngineConfigurationChange`（插拔耳机等），收到后重启引擎。睡眠和唤醒复用现有的 `observePowerNotifications()`（[AppDelegate.swift:263](../../Sources/AppDelegate.swift#L263)）。
- `build.sh` 增加 `-framework AVFoundation`，并把内置音效包拷进 `.app/Contents/Resources/sounds/`。
- 播放声音不需要任何新的系统权限。

---

## 3. 在哪里触发声音

两个要求：**延迟要低**；**补发的“抬起”事件不能出声**。

### 3.1 各端触发位置

| 平台 | 现在 `onKeyDown` 的触发位置 | 线程与延迟 | 改法 |
|---|---|---|---|
| macOS | `setKeyState`（[InputEngine.swift:861](../../Sources/InputEngine.swift#L861)），HID 回调挂在主 RunLoop | 主线程，即时触发 | 在按下/抬起的边沿处额外调用 `onKeySound?(key, isDown)` |
| Windows | `recomputeUnifiedKeys`（[InputEngine.hpp:661](../../windows/src/InputEngine.hpp#L661)），由 `handleRawInput` 调用 | 主线程消息循环，最多晚约 16 ms | 在同一个边沿处调用 `onKeySound` |
| **Linux** | XI2 / evdev 线程调用 `pushKey`（[InputEngine.hpp:423](../../linux/src/InputEngine.hpp#L423)）入队，**要等渲染帧执行 `pollAndDrain`**（[:99](../../linux/src/InputEngine.hpp#L99)）才会触发 `onKeyDown` | **帧间隔 16~100 ms，延迟能明显听出来** | **在 `pushKey` 里直接触发**：在已有的 `mu_` 锁内维护 `soundDownKeys_` 集合，给 XI2 和 evdev 两路来源去重，只在集合状态变化时发声 |

### 3.2 补发的抬起事件不能出声

为了修复“按键卡住”，三端都会补发 `onKeyUp`。这些不是真实的抬起，不能发出抬起音：

- macOS：`reconcileStuckKeys`（[InputEngine.swift:323](../../Sources/InputEngine.swift#L323)）、`resetAllKeys`（[:372](../../Sources/InputEngine.swift#L372)）
- Windows：`resetAllState`（[InputEngine.hpp:305](../../windows/src/InputEngine.hpp#L305)）、`pollAsyncFallback` 里的过期清理（[:564](../../windows/src/InputEngine.hpp#L564)）
- Linux：`isResetKeys` 分支（[InputEngine.hpp:138](../../linux/src/InputEngine.hpp#L138)）、`forceReleaseKey`（[:469](../../linux/src/InputEngine.hpp#L469)）

**做法**：新增一个专用回调 `onKeySound(PhysicalKey, bool isDown)`，只在真实硬件边沿的代码路径里调用。现有 `onKeyDown` / `onKeyUp` 的签名和行为都不动。注意上游已经给 `onKeyDown` 加了第二个参数（mac 的 `nativeCode`、Windows 的 `scanCode`、Linux 的 `keycode`，用于按键气泡跟随系统键盘布局），音效用不到这个参数。

### 3.3 挂接到 App 壳

| 平台 | 位置 | 改动 |
|---|---|---|
| macOS | [AppDelegate.swift:123](../../Sources/AppDelegate.swift#L123) 附近 | `engine.onKeySound = { KeySoundEngine.shared.trigger($0, $1) }`，在当前线程直接调用，不走 `DispatchQueue.main.async` |
| Windows | [main.cpp:5512](../../windows/src/main.cpp#L5512) 附近 | `app.input.onKeySound = [&](PhysicalKey k, bool d){ app.keySound.trigger(k, d); };` |
| Linux | [main.cpp:3598](../../linux/src/main.cpp#L3598) 附近 | 同上；回调发生在输入线程，所以 `trigger` 必须线程安全（只写环形缓冲） |

---

## 4. 音效包格式

### 4.1 目录结构

```text
<数据目录>/sounds/<pack-id>/
├── pack.json
├── down_01.wav … down_08.wav      普通键按下
├── up_01.wav …                    普通键抬起（可选）
├── space_down_01.wav  space_up_01.wav
├── enter_down_01.wav  bs_down_01.wav  mod_down_01.wav …
└── LICENSE.txt                    （可选，强烈建议）
```

数据目录与现有的皮肤目录同级：

- macOS：`~/Library/Application Support/KuroCat/sounds/`
- Windows：`%APPDATA%\KuroCat\sounds\`
- Linux：`$XDG_DATA_HOME/kurocat/sounds/`（默认 `~/.local/share/kurocat/sounds/`）

分发形式 `.kurosnd` 就是把上面的目录打成 zip、改扩展名。第一版只支持“导入文件夹”，zip 导入放在后续版本。

### 4.2 `pack.json`（formatVersion 1）

```jsonc
{
  "formatVersion": 1,
  "name": "Cherry MX 青轴",           // 显示名；可选 nameEn / nameRu
  "author": "your-name",
  "license": "CC0-1.0",              // 必填，用来判断能否再分发
  "switch": "clicky",                // 信息字段：linear / tactile / clicky / topre / buckling-spring
  "volume": 1.0,                     // 0~2
  "pitchJitter": 0.03,
  "gainJitterDb": 1.5,
  "groups": {
    "default":   { "down": ["down_01.wav", "down_02.wav"], "up": ["up_01.wav"] },
    "space":     { "down": ["space_down_01.wav"], "up": ["space_up_01.wav"] },
    "enter":     { "down": ["enter_down_01.wav"] },
    "backspace": { "down": ["bs_down_01.wav"] },
    "modifier":  { "down": ["mod_down_01.wav"] }
  },
  "keys": { "Tab": "modifier" }      // 可选：把某个键指到指定分组
}
```

**内置分组映射**：

| 分组 | 包含的键 |
|---|---|
| `space` | Space |
| `enter` | Enter |
| `backspace` | Backspace、ForwardDelete |
| `modifier` | Shift、Ctrl、Option/Alt、Command/Win、Fn、CapsLock、Tab |
| `default` | 其余所有键 |

**回退规则**：

- 某个分组没提供，就回退到 `default`；
- 没提供 `up` 就不播放抬起音；
- 唯一必填的是 `default.down`。

**解析规则**与 `.kurocat` 一致（见 [skin-format.md](../skin-format.md)）：

- 数字超出范围时夹到合法范围；
- 未知字段忽略；
- 缺文件或格式错误时整包拒绝，并给出**三语**原因（借助 `shared/UiLanguage.hpp` 的 `kuro_i18n::tr`）；
- `formatVersion > 1` 时提示升级；
- 单个音频 ≤ 2 s 且 ≤ 1 MB，整包 ≤ 20 MB。

**音频格式**：第一版只支持 WAV（PCM 16/24-bit 或 float，任意采样率，加载时重采样）。暂不支持 OGG：它需要额外的解码库，macOS 也不原生支持。

**解析器**：`shared/SoundPackSpec.hpp`（Windows / Linux）加 `Sources/SoundPackSpec.swift`（macOS 镜像），组织方式和 `SkinSpec` 一致。

### 4.3 内置音效包

- **PR 1 先内置一套程序合成的“咔嗒”声**：不带任何音频文件，启动时用代码生成（短噪声爆发 + 共振滤波 + 指数衰减），为每个分组生成几种略有差别的变体，抬起音更轻更短。这样没有版权问题，体积几乎为零，也能先把整条链路（触发 → 混音 → 播放）跑通。三端要用同样的算法和参数，保证听起来一致。
- 之后再内置 1~2 套，每套 10~15 个样本，16-bit 48 kHz 单声道，单套约 150 KB。
- 打包方式：
  - Windows / Linux：用脚本生成 `shared/BuiltinSoundPacks.inc`（字节数组）编进二进制，Windows 保持单 exe；
  - macOS：放在 `Resources/sounds/`。
- **内置音频必须是自己录制的或 CC0 授权**，并附 `LICENSE.txt`。

---

## 5. 音频素材来源

### 5.1 自己录制（推荐，版权最干净）

- **设备**：领夹麦或电容麦；用手机录时关闭降噪和自动增益。环境要安静，麦克风距键盘 10~20 cm。
- **录法**：每个键**慢慢按下，停一下，再抬起**，让按下声和抬起声分开。

| 分组 | 录哪些键 | 变体数 |
|---|---|---|
| default | 字母区多个键 | 按下 6~8 个，抬起 4~6 个 |
| space | 空格的左、中、右 | 各 2~3 个 |
| enter / backspace | 回车、退格 | 各 3 个 |
| modifier | Shift、Ctrl、Tab | 3~4 个 |

- **后期**：用 `scripts/sound/slice_recording.py` 处理：
  - 自动检测起音并切片，每片保留 2~3 ms 前置；
  - 超过 300 ms 截断，两端加 1 ms 淡入淡出；
  - 去直流，高通 40 Hz；
  - 统一响度（峰值 -3 dBFS）；
  - 生成 `pack.json` 草稿。

### 5.2 网上下载

| 来源 | 说明 |
|---|---|
| freesound.org | 只选 **CC0**（可内置）或 **CC-BY**（需署名）；**不用 CC-BY-NC** |
| Mechvibes 社区包 | 版权各不相同，不少是从视频里截的。**只供用户本地转换导入，不放进仓库，不在官方渠道分发** |
| 键盘评测视频 | 不使用 |

### 5.3 Mechvibes 转换（`scripts/sound/convert_mechvibes.py`）

需要同时支持两种格式（参见 [Mechvibes 官方格式说明](https://github.com/hainguyents13/mechvibes/blob/main/docs/soundpack-config-v2.md)）：

| | 旧格式（Mechvibes 1/2） | 新格式（Mechvibes 3，`config_version: "2"`） |
|---|---|---|
| 映射字段 | `defines` | `definitions` 或 `defs` |
| 键名 | libuiohook 扫描码（57=空格、28=回车、14=退格、15=Tab、42/54=Shift…） | `KeyboardEvent.code`：`KeyA`、`Space`、`ShiftLeft`… |
| 时间 | `[起点ms, 时长ms]` ⚠ | `timing: [[起点, 终点], [起点, 终点]]` ⚠：第一段是按下音，第二段是抬起音；超过两段时 Mechvibes 自己也不播放 |
| 抬起音 | 无 | 有（第二段） |
| 组织方式 | `key_define_type`：`single`（一个长音频切片）/ `multi`（每键一个文件） | `definition_method`：`single` / `multi` |
| 音频 | 多为 `.ogg` | OGG / WAV / MP3 / FLAC |

⚠ 两种格式的第二个数字含义不同：旧格式是**时长**，新格式是**终点**，最容易写错。

**转换脚本的做法**：

- 只用 Python 标准库；音频不是 16-bit PCM WAV 时调用 ffmpeg 转码；
- 按上表映射到 KuroCat 的五个分组，**直接输出我们的 `pack.json` 格式**；
- 鼠标音效包直接拒绝；
- 重复的片段去重，每组最多保留 8 个变体（均匀抽取）；
- 每段两端加 1 ms 淡入淡出，单段最长 2 s；
- 新格式包里的第二段时间写入各组的 `up` 列表。

参考实现：[Tommyapi/mechvibes-pack-convert](https://github.com/Tommyapi/mechvibes-pack-convert)（MIT，作者在 #48 中自荐）。它的输出结构是平铺列表（`keydown` / `keyup` / `space` …），和我们的分组结构不同，所以**我们自己写脚本，只借鉴它的思路**。如果直接复制其中的代码，要保留原作者的版权声明。转换出来的包同样只供本地使用。

---

## 6. 设置项与界面

### 6.1 设置项（三端名称和默认值一致）

| 含义 | macOS `UserDefaults` | Windows 注册表 | Linux `config.ini` | 默认 |
|---|---|---|---|---|
| 总开关 | `KuroCat.KeySoundEnabled` | `KeySoundEnabled` | `keySoundEnabled` | **关** |
| 当前音效包 | `KuroCat.KeySoundPack` | `KeySoundPack` | `keySoundPack` | 内置包 id |
| 音量 0~100 | `KuroCat.KeySoundVolume` | `KeySoundVolume` | `keySoundVolume` | 60 |
| 抬起音 | `KuroCat.KeySoundKeyUp` | `KeySoundKeyUp` | `keySoundKeyUp` | 开 |
| 立体声定位 | `KuroCat.KeySoundStereo` | `KeySoundStereo` | `keySoundStereo` | 开 |
| 全屏时静音 | `KuroCat.KeySoundMuteFullscreen` | `KeySoundMuteFullscreen` | `keySoundMuteFullscreen` | 关 |

持久化代码位置：

- macOS：`CatSettings`（[CatPhysics.swift:120](../../Sources/CatPhysics.swift#L120)）
- Windows：`loadFromRegistry` / `saveToRegistry`（[CatPhysics.hpp:100](../../windows/src/CatPhysics.hpp#L100) / [:212](../../windows/src/CatPhysics.hpp#L212)）
- Linux：`load` / `save`（[CatPhysics.hpp:99](../../linux/src/CatPhysics.hpp#L99) / [:162](../../linux/src/CatPhysics.hpp#L162)）

### 6.2 菜单与设置窗口

- **右键菜单 / 托盘菜单**新增子菜单「键盘音效 🔊」：
  - 开关；
  - 音效包（单选）；
  - 音量 25/50/75/100%；
  - 导入音效包…；
  - 打开音效文件夹。
- **设置窗口「互动」页**新增「声音」区块：开关、音效包下拉框、音量滑块、抬起音、立体声、全屏静音、「试听」按钮。
- 代码位置：

| 平台 | 右键菜单 | 设置窗口 |
|---|---|---|
| macOS | `buildMenu`（[AppDelegate.swift:557](../../Sources/AppDelegate.swift#L557)） | `SettingsWindowController`（[OverlayWindow.swift:1530](../../Sources/OverlayWindow.swift#L1530)） |
| Windows | `showContextMenu`（[main.cpp:3954](../../windows/src/main.cpp#L3954)） | `settingsWndProc`（[:2779](../../windows/src/main.cpp#L2779)） |
| Linux | `showPopupMenu`（[main.cpp:2549](../../linux/src/main.cpp#L2549)） | `showSettingsWindow`（[:1894](../../linux/src/main.cpp#L1894)） |

### 6.3 三语文案

所有新增文案一律写成三语，用各端现有的函数：

| 平台 | 写法 |
|---|---|
| macOS | `L("键盘音效", "Key Sounds", "Звук клавиш")`（[CatPhysics.swift:13](../../Sources/CatPhysics.swift#L13)）；设置窗口内用 `tr(…, …, …)` |
| Windows | `pickLang(settings.language, L"…", L"…", L"…")`（[CatPhysics.hpp:44](../../windows/src/CatPhysics.hpp#L44)）；设置窗口内用 `tr(…, …, …)` |
| Linux | `T("…", "…", "…")` / `TS(…)`（[main.cpp:60](../../linux/src/main.cpp#L60)） |
| shared 解析器 | `kuro_i18n::tr(zh, en, ru)` |

俄文文案先写初稿，在 PR 里请维护者或俄语用户把关。参照上游的做法，标签尽量短，避免在设置窗口里被截断。

---

## 7. 边界情况与风险

| 场景 | 处理 |
|---|---|
| 长按触发自动重复 | 输入层已经去重，长按只响一次 ✓ |
| Linux 上 XI2 和 evdev 重复上报 | 用 `soundDownKeys_` 去重（§3.1） |
| 补发的抬起事件 | 走专用回调 `onKeySound`，补发路径不调用（§3.2） |
| 快速连打 / 多键同按 | 24 个 voice + 抢占 + 软限幅 |
| 插拔耳机、切换输出设备 | miniaudio 自动跟随默认设备；AVAudioEngine 收到配置变更后重启 |
| 睡眠 / 锁屏 / 唤醒 | 睡眠前关设备，之后按需重开。Windows 走 `WM_POWERBROADCAST`（[main.cpp:4791](../../windows/src/main.cpp#L4791)），mac 走 `observePowerNotifications` |
| 阻止系统自动睡眠 | 空闲 30 s 后关闭设备（§2.3） |
| 没有音频设备 | 静默降级，菜单里提示一句，不影响其他功能 |
| 手柄模式 | 本期手柄按键不出声 |
| 与“听歌戴耳机”的关系 | 二者独立；KeySound 输出的声音不应被误判为“在放音乐”，需要实测（尤其是 Windows 按音量峰值判断的逻辑） |
| Windows 体积 | 上限 +320 KB（基准为 v1.6.3 的 1,295,360 字节），PR 里附实测数字；超了就退回手写 WASAPI 方案 |
| Linux glibc 2.28 / UOS / 麒麟 | 构建加 `-ldl`；在 Debian 10 CI 和 UOS 实机上验证 |
| 隐私 | 音效模块只接收 `PhysicalKey`，不存储、不记录 |

---

## 8. 改动清单

### 新增文件

```text
third_party/miniaudio/miniaudio.h, LICENSE     锁定版本
shared/SoundPackSpec.hpp                       pack.json 解析 + 分组映射（错误信息三语）
shared/KeySoundMixer.hpp                       voice 池 / 环形缓冲 / 混音 / 限幅
shared/KeySoundEngine.hpp                      miniaudio 设备 + 空闲关闭 + 包加载
shared/BuiltinSoundPacks.inc                   脚本生成的内置包字节数组
windows/src/KeySound.hpp, linux/src/KeySound.hpp   薄适配层：数据目录、导入对话框
Sources/KeySound.swift, Sources/SoundPackSpec.swift  macOS 实现与解析器镜像
Resources/sounds/<builtin>/                    macOS 内置包
sounds/<builtin>/                              内置包源文件（WAV + pack.json + LICENSE）
docs/sound-pack-format.md (+ .en.md / .ru.md)  格式规范，沿用 skin-format 的三语惯例
scripts/sound/slice_recording.py               录音切片 / 归一化 / 生成 pack.json
scripts/sound/convert_mechvibes.py             Mechvibes 新旧格式 → KuroCat
scripts/sound/embed_pack.py                    生成 BuiltinSoundPacks.inc
tests/sound-pack/parse_test.cpp                解析器单测（参照 tests/skin-format）
```

### 修改现有文件（只加挂接点）

| 文件 | 改动 |
|---|---|
| `windows/CMakeLists.txt`、`windows/build.bat` | include 路径；确认链接 `ole32` |
| `linux/build.sh` | 加 `-ldl` |
| `build.sh` | 新的 Swift 源文件、`-framework AVFoundation`、拷贝 `Resources/sounds` |
| 三端 `InputEngine` | 新增 `onKeySound` 回调；Linux 增加 `soundDownKeys_` |
| 三端 `CatSettings` | 新增 6 个设置项及其持久化 |
| 三端 App 壳 | 初始化、挂回调、菜单、设置窗口「声音」区块、睡眠和退出处理 |
| `.github/workflows/build.yml` | 运行音效包解析单测 |
| `docs/PRODUCT_PROGRESS.md` | 待办表新增一行；「未发布」一节新增条目 |
| `README.md` / `README.zh-CN.md` / `README.ru.md` | 功能说明和素材许可说明 |

**不改版本号**。版本号分布在 6 个文件里，由维护者发版时统一修改。

---

## 9. 分期与 PR 拆分

### 9.1 PR 计划（已与维护者确认）

| PR | 内容 | 验收标准 |
|---|---|---|
| **PR 1 · 共用部分 + Windows + Linux** | miniaudio；`SoundPackSpec` / `KeySoundMixer` / `KeySoundEngine`；1 套内置包；Win/Linux 的回调挂接（含 Linux 提前触发和补发事件过滤）、6 个设置项、菜单、设置窗口「声音」区块、空闲关闭设备；解析器单测；格式文档；`PRODUCT_PROGRESS.md` | 连续打字 ≥ 10 键/秒不吞音、不爆音；延迟主观无感（手机慢动作录像测，≤ 30 ms）；关闭时不打开音频设备；Windows 空闲 30 s 后 `powercfg /requests` 里没有音频请求；**PR 描述附 exe 体积实测**（≤ +320 KB） |
| **PR 2 · macOS** | `KeySound.swift` / `SoundPackSpec.swift`、AVAudioEngine 后端、设置与菜单，**行为和设置项与 PR 1 完全一致** | 同上；`./build.sh` 通过 |
| PR 3 · 工具与增强（可选） | `slice_recording.py`、`convert_mechvibes.py`；`.kurosnd` zip 导入；第 2 套内置包 | 自录的包和转换后的包都能导入并播放 |
| 后续（可选） | 鼠标/手柄按键音、网页版 WebAudio、MCP 安装音效包 | — |

### 9.2 每个 PR 提交前的检查（来自 `AGENTS.md`）

```bash
bash scripts/check-rig.sh
bash scripts/check-skins.sh            # Linux 上用 check-skins-linux.sh
bash scripts/check-eye-closure.sh
c++ -std=c++17 -O2 -I shared tests/skin-format/parse_test.cpp -o /tmp/parse_test && /tmp/parse_test
c++ -std=c++17 -O2 -I shared tests/sound-pack/parse_test.cpp  -o /tmp/sound_test && /tmp/sound_test   # 新增
./build.sh                              # macOS，在 Mac 上跑
```

每个 PR 都要同步更新 `docs/PRODUCT_PROGRESS.md`：在待办表里加一行，并在「未发布」一节写入条目。

### 9.3 测试环境

| 平台 | 编译 | 试听 |
|---|---|---|
| Linux | WSL 本机：`linux/build.sh`（需先装 `libgtk-3-dev` 等） | WSL 本机（WSLg 自带声音输出） |
| Windows | ① 你 fork 的 GitHub Actions 会构建 exe，直接下载；② 或者在 Windows 上装免费的 Visual Studio 2022 Build Tools（勾选“使用 C++ 的桌面开发”），再运行 `windows\build.bat` | WSL 所在的这台 Windows 电脑，直接双击 exe |
| macOS | Mac 上运行 `./build.sh` | Mac |

---

## 10. 已决定 / 待决

**已决定**

- 接受这个功能，默认关闭。可以引入 miniaudio，放在 `third_party/` 并锁定版本。（维护者，#48）
- Windows exe 增加 ≤ 320 KB。（维护者，#48）
- 按平台拆分 PR：先做共用部分 + Windows/Linux，再做 macOS。（维护者，#48）
- 目标是合回上游；macOS 用 AVAudioEngine，不用 miniaudio，以保持 `build.sh` 的纯 swiftc 构建。
- Linux 音效目录用 `$XDG_DATA_HOME/kurocat/sounds`，与皮肤目录一致。

- **PR 1 的内置声音先用程序合成的“咔嗒”声**（短促的噪声 + 共振滤波，启动时计算生成，不需要音频文件，没有版权问题，几乎不占体积）。真实录音的内置包放到 PR 3 或之后再加。

**待决**

1. 后续真实录音的内置包选哪种轴体？由谁录？
2. 设置窗口里的“声音”区块放在「互动」页，还是单独新开一页「声音」？倾向放在「互动」页，改动小。
