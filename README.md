# Ember Web

在浏览器里跑的 FC/NES 模拟器，支持裕兴、步步高、小霸王、金字塔等 6502 学习机，
以及中华学习机和苹果 II 系列。内置 23 个机型。

基于 [Ember](https://github.com/sungbindev/famiclone) 模拟器核心移植：核心 C++ 代码用
Emscripten 编译成 WebAssembly，前端是 React + Vite，产物是纯静态文件，丢到任何静态服务器
就能用。

支持两种运行模式：

- **FC 卡带模式**：加载 iNES 格式的 `.nes` 卡带，通过 mapper 插件系统适配各种卡带电路
- **学习机模式**：裕兴、步步高、小霸王、金字塔、中华学习机、苹果 II 系列等整机，ROM 相当于内置在主板上

另有一个 **3D 电视**模式（WebGL），把画面贴在一台拟物电视机上，带实体按钮和音量旋钮；
关机时播放显像管断电的光栅塌缩动画。

## 目录结构

```
.
├── ember/              上游 Ember 模拟器源码（GPL-3.0，原样拷贝，见下方说明）
│   ├── core/           核心 C++ 源码 + 第三方库
│   ├── plugins/        246 个 mapper 插件（打包进 wasm 的虚拟文件系统）
│   ├── schema/         契约 schema
│   └── tools/          schema-gen 等构建脚本
├── ember-web/          Web 移植工程
│   ├── CMakeLists.txt  Web 版构建入口
│   ├── src/platform/web/   适配层（C API + Embind 绑定）
│   ├── scripts/        构建脚本
│   ├── docs/           移植说明
│   └── web/            React + Vite 前端
│       ├── src/        TypeScript 源码
│       └── public/     静态资源（ROM、wasm 产物）
└── LICENSE             GPL-3.0
```

## 关于 `ember/` 目录

`ember/` 是 [sungbindev/famiclone](https://github.com/sungbindev/famiclone) 仓库里
`ember/` 子目录的拷贝，版本 **0.10.7**，作为本项目的编译输入。

之所以把它放进仓库而不是让使用者自己去拉，是为了让克隆下来就能直接构建 —— 版本锁定，
不会因为上游更新导致编译失败。上游更新后同步这个目录即可。

相对上游原样代码，本目录有**四处移植必需的改动**，其余与上游 0.10.7 完全一致：

**1. 裕兴鼠标绝对坐标（2 个文件）**

`bootstrap/machines/yuxing/yuxing.cpp`、`logic/hardware/mouse-yuxing/mouse-yuxing.{hpp,cpp}`。

上游的 `MouseYuxing` 只有纯位移接口 `move(dx, dy, buttons)` —— 桌面版捕获鼠标后拿到的就是位移。
Web 版未捕获 Pointer Lock 时，浏览器只能给**画面绝对坐标**，必须自己换算成位移流。

补上一条绝对坐标路径：

- `setPointer(absX, absY, buttons)` 记录目标位置，`syncFrame()` 每帧按「目标 − 当前」逼近，
  单帧最多走 `MAX_STEP`（48，落在 7 位编码安全区内），没追完的下一帧接着追 —— 快速甩动不丢步
- `loadPacket()` 装包时结算位移并推进 `pointerOldX_`：ROM 可能隔几帧才读一轮包，
  `old` 只在装包时更新，两次装包之间的位移才能完整累加进这一包
- 已捕获 Pointer Lock 时仍走上游的 `move()`，语义与桌面版一致
- `pointerX_` 在位移模式下**不 clamp**：锁定光标不会撞边，钳在 255 会让指针滑到某处就推不动
- 从位移模式切回绝对坐标时第一帧直接对齐目标、不产生位移，避免光标倒跳

**分流判据必须看「有没有绝对坐标」（`mouse.x >= 0`），不能看「本步位移是否为 0」。**
两个坑都踩过：

- `MouseMotion::take()` 会把界面送来的小数位移攒够 1 个单位才吐出，吐出时 `dx/dy` 基本不为 0。
  用它当判据等于两条路只剩位移那一条，未捕获状态下画面里的鼠标一动不动
- 捕获态下前端送 `x=-1`、`y=-1` 当哨兵。如果 `loadPacket()` 的位移结算写在 `if (pointerActive_)` 里面，
  捕获时 `pointerActive_` 恰好是 false，`frameX_/frameY_` 永远是 0 —— 表现是「点击有效但指针不动」。
  位移结算必须两条路共用，都从 `pointerX_` 取「当前 − 上次装包」

另外画面坐标 0 是合法位置，不能拿 `x == 0` 判断。

**2. `PAGE_SIZE` 改名 `ROM_PAGE_SIZE`（7 个文件、17 处）**

`pitfall`：Emscripten 的 `<bits/limits.h>` 把 `PAGE_SIZE` 定义成宏 `65536`，上游桌面构建没有这个冲突，
但 Web 构建里 `static constexpr ... PAGE_SIZE = ...` 会被宏展开成非法声明，直接编译失败。
`-UPAGE_SIZE` 只对命令行预定义宏有效，挡不住头文件里的 `#define`。

**只改裸标识符**：`PROGRAM_PAGE_SIZE`、`CHARACTER_PAGE_SIZE`、`NAMETABLE_PAGE_SIZE` 这类复合词
不会被宏替换，改了反而画蛇添足。判定用正则 `(?<![A-Za-z0-9_])PAGE_SIZE(?![A-Za-z0-9_])`。

涉及文件：`logic/hardware/dma-2a03/dma-2a03.cpp`、`logic/hardware/dma-um6576/dma-um6576.cpp`、
`logic/hardware/paging-um6576/paging-um6576.hpp`、`logic/hardware/mapper-chips/nametable-band/nametable-band.cpp`、
`bootstrap/machines/sb97/sb97-board.hpp`、`bootstrap/machines/pyramid/pyramid-board.{hpp,cpp}`。

**3. 小霸王矩阵键盘：改用上游版本**

0.6.2 之前，这里有一份自己写的 `logic/hardware/keyboard-subor/`（150 行，只覆盖 mapper 167 卡带、
一套键位表）。**上游 0.6.2 自带了更完整的实现**（239 行，小霸王 + 步步高两套键位表、
三种接线方式、边沿扫描），移植版那份已**整块弃用**。

现在只改**插件清单**：`ember/plugins/subor166/manifest.json` 里声明键盘设备。

```json
"hardware": {
  "ports": [
    { "id": "keyboard", "device": "keyboard-subor", "options": { "keys": "subor" } }
  ]
}
```

上游 0.6.0 起，卡带外设由插件清单声明、核心按声明创建设备。
**不再需要** `fc-expansion-port`（该文件已被上游删除），也不再需要移植层的
`connectSuborKeyboard` 调用（该方法已从 `FcMachine` 移除）。

**4. mapper 插件：mapper-15 去掉 CHR RAM 写保护、mapper-241 收录 Edu 的指纹**

两处都以 VirtuaNESex 同名 `MapperNNN.cpp` 的实现为准。

- `mapper-15/main.js`：删掉 `chr-0000` 的 `setAccess()` 写保护。纯 CHR RAM 的卡
  （CHR 单元数为 0）在 mode 0/3 下会被锁成只读，之后每次 `STA $2007` 都被丢弃，
  表现成「画面全黑、声音和键盘都正常」。小霸王 V20 就栽在这里。
- `mapper-241/manifest.json`：在 `match` 里加一条
  `{ "mapper": 241, "crc32Prg": "D5D6EAC4", "profile": "reduced-lpc" }`。
  Edu (C) 读 `$5FF0` 的位 6 等 LPC 语音芯片就绪，落到没有语音设备的 profile 上会卡死循环。
  **0.6.2 起上游已在 `reduced-lpc` profile 里挂了 `speech-lpc` 设备**，所以这里只补一条
  指纹数据，不再像 1.0.8 那样自写 `main.js` 去接管 `$4100-$5FFF`（那样会与设备范围重叠，
  插件被整包丢弃，报 `mappers.noMatch`）。

以上改动都只影响具体卡带的兼容性与指针手感，不改变机型行为。该目录使用 GPL-3.0-only 许可，
原始版权归 sungbin 所有。

### ROM 扩展名

上游 0.4.5 起，学习机固件统一用 **`.rom`** 扩展名（`disk-rom-storage.cpp` 只扫 `.rom`）。
本项目跟随这一约定：`roms/` 目录下 23 个 ROM 中 21 个是 `.rom`，`machines.json` 的 `file` 字段照实写。

另外 2 个是 `.nes`（裕兴新1号、小霸王 V4.0）—— 它们自带 iNES 头，走卡带解析路径而不是整机固件路径，
扩展名保持 `.nes` 不改，`machines.json` 里也不填 `machine` 字段。

这样做的原因是 `.bin` 太常见，容易和别的二进制文件混在一起 —— 仿真器核心的 mapper 插件、
存档、磁带音频都可能是 `.bin`，`.rom` 一眼就能认出是学习机固件。

## 快速开始

项目提供两种使用方式：**直接用现成部署包**，或者**从源码自己编译**。

### 方式一：下载部署包（无需编译）

到 [Releases](../../releases) 页下载最新版的 `ember-web-<版本>-full.zip`，解压后通过任意 HTTP
服务器打开即可。包内已含编译好的 `.wasm` 与全部机型 ROM，不需要 Emscripten、不需要 Node.js。

本地起个静态服务器最省事：

```bash
unzip ember-web-1.0.4-dist.zip -d ember-web
cd ember-web
npx serve .          # 或 python3 -m http.server 8080
```

### 方式二：从源码编译

需要 **Emscripten SDK**（3.1.62 验证过）和 **Node.js**（18 以上）。

```bash
git clone https://github.com/emscripten-core/emsdk.git
cd emsdk && ./emsdk install latest && source ./emsdk_env.sh
```

然后编译 WebAssembly 模块。**这一步必须在编译前端之前完成**：

```bash
cd ember-web
bash scripts/build-wasm.sh
```

产物会复制到 `web/src/ember/`（胶水 JS）和 `web/public/wasm/`（wasm 与 data）。

最后编译前端：

```bash
cd web
npm install
npm run dev     # 开发模式 http://localhost:5173
npm run build   # 产出到 web/dist/，纯静态，可直接部署
```

### 部署注意事项

- **不能直接双击 `index.html` 打开。** 浏览器在 `file://` 协议下不允许加载 `.wasm`，
  双击只会得到一片白屏。必须通过 HTTP 访问，例如 `npx serve`、
  `python3 -m http.server` 或任意 Web 服务器。
- `.wasm` 必须以 `application/wasm` 返回，`.data` 以 `application/octet-stream` 返回。
  Nginx 若在 `server` 级定义了 `types` 块，会覆盖 MIME 表导致白屏，应写在 `location` 里。
- 项目为单线程编译，**不需要** COOP/COEP 响应头。
- `web/dist/` 是纯静态产物，可直接丢到任意子目录部署；资源引用为相对路径。

## 版本更新

### 1.5.1 — 扩展槽与新机型、安卓原生版并入仓库、内建软盘清单重排

本版合并了上游的扩展槽接口链与新增机型族：扩展槽可以对每个槽位选择
空 / 内置卡 / ROM 卡，槽位变动「重启后生效」；新增 BT686（FC 卡带模式）、
PEC-9388 等依赖扩展槽的机型，内置机型列表仍以 `machines.json` 里的真实
ROM 条目为准。金手指面板接入共享 C API（Game Genie 添加 / 清空 / 计数），
SB-2000 合入上游 DAC 定时器与 PSG 扫频，SB-97 / 步步高 / 邦谷支持双手柄。

**安卓原生版并入本仓库**（`ember-android/`）：Kotlin + Compose 控制面板、
GLES/EGL 渲染、3D 电视离屏着色器；拟物外设面板（软驱、磁带机、打印机、
Modem）、扩展槽与金手指面板、机型菜单动态弹出、按画面自适应的全屏与
返回键退出；内置磁盘清单与 Web 版同步。界面与操作行为对齐 Web 版。

**内建软盘清单重排**：步步高系统盘 01 / 02 因与学习类的「轻轻松松学 DOS
V2.0」及 demo 盘重复而移除（并清理清单外未引用镜像），系统分类为
`bbg-system-03` / `bbg-system-04` + `demo`；小霸王 SB-2000 新增 4 张内置盘
（F-BASIC、少儿英语、唐诗欣赏、画笔）。

其余：机型弹出菜单按可用空间动态定位、网络面板复活站入口链接与拨号地址
持久化、鼠标释放改单击中键。完整明细见 [CHANGELOG.md](CHANGELOG.md)。

### 1.5.0 — 裕兴原版客户端联网兼容全量落地，鼠标捕获 Esc 锁定

本版把「原版裕兴客户端联网」做成了完整可用：邮件收发、论坛发帖与回执、
附件双向、留言板、裕兴世界全部栏目在原版客户端内都能用；在线软件库的
「文件库管理」走原版协议下载磁盘镜像，客户端识别「裕兴磁盘映像」格式后
自主写扇区，支持多段续传、整盘校验，写盘期间自动快进（实测约 6 倍提速）。

鼠标点击画面捕获后会自动进入全屏并锁定 Esc 键，双击右键退出（渲染面板
有开关，默认关闭，关闭时按 Esc 或双击右键均可退出）。渲染面板做了紧凑化。
配套服务端改进（另行发布）：网页自助修改口令、首页拨号地址条、顶栏精简等。

一批协议级修复：ZMODEM CRC 大小写、串口逐字节喂帧、续传正则、拨号重拨等。
完整明细见 [CHANGELOG.md](CHANGELOG.md)。

### 1.4.0 — 同步 Ember 1.1.3 核心，学习机支持即时存读档

本版把内核同步到上游 Ember 1.1.3，主要收获是**学习机的即时存档与读档**，
外加一批机型时序修正和打印相关的修复。

**即时存读档**

学习机现在可以随时存档、读档，回到存下的那一刻。存档只放在**当前页面内存**里，
刷新页面即失效 —— 这一版没有做浏览器持久化，别指望关掉标签页还能读回来。

存档里记的东西不止内存：**软驱里的盘片和磁带机的磁带也会记身份**。
读档时核对是不是同一张盘、同一盘磁带，不是的话从原来的文件换回来。
盘片的不同只看大小与来源文件、不看内容校验值，因为程序在存档之后可能又写过盘，
内容本来就会变。内容本身不进存档 —— 它们在软驱和磁带机里，跟着文件走。
没挂上介质还原时，盘片不同就拒绝读档，磁带保持原样。
磁带的数据线滤波与比较器状态不进存档，读档后按定位处理，位置回到存档那一刻。

**机型时序与卡带制式**

同步了学习机的时序修正，覆盖**裕兴、步步高、SB-97、金字塔和邦谷**。
卡带装载不再只看一种依据，改为**根据插件声明和 NES 文件头共同选择制式**。

邦谷在软盘游戏启动后会切换主机制式，所以原生帧率模式现在**跟随核心回报的场频**：

```ts
const nativeFps = instance.getFps();
if (nativeFps > 1 && nativeFps !== nativeFpsRef.current) {
  nativeFpsRef.current = nativeFps;
  if (frameRateModeRef.current === 'native') frameRateRef.current = nativeFps;
}
```

以前网页按自己算的帧率跑，碰到邦谷切换制式就会和核心对不上。

**鼠标键盘兼容**

保留裕兴鼠标的定位与位移处理，以及小霸王学习卡 V4.0 的**矩阵键盘**支持。
这一版还补了一个裕兴鼠标的 Web 侧测试（`mouse-yuxing-web-test.cpp`）。

**打印预览空白与重复计页**

打印预览原来用一个**页首哈希**判断「是不是同一页」：

```ts
let hash = 0;
for (let i = 0; i < Math.min(page.data.length, 1000); i++) {
  hash = ((hash << 5) - hash + page.data[i]) | 0;
}
if (hash === lastPageHash) return;
```

只取前 1000 字节。页头是空白的时候，算出来的哈希正好等于初始值 0，
于是首次打开预览、以及重开预览，都判定成「没变」直接返回 —— **画布一直是默认的
300×150 透明**。这就是预览空白的根因。

现在页面状态由核心回报的**更新序号**驱动（`printerPageRevision()`），
序号一变就重画，不再靠猜内容：

```ts
const revision = instance.printerPageRevision();
if (revision === lastPrinterRevisionRef.current) return;
```

同一张纸续打也不再重复加页数：只更新位图，输出新纸时才加页数，与上游行为一致。

**裕兴 WPS 打印要注意打印机型号**

裕兴 WPS 默认按 **EPSON LQ 系列 24 针**发打印指令。网页外设面板的打印机型号
如果留在默认的「9 针」，只会出一小块很小的点阵图样，正文打不出来，
缩小看就像一张空白页。**请在外设面板选 24 针。**

另外 WPS 主菜单的「打印」会先读软盘里已存的文档。软驱里没有可读的软盘时，
会提示「软盘坏或未格式化」且输出 0 页 —— 插一张可写软盘、把文档存进去再打印即可。

**WASM 缓存键**

以前 `.wasm` 的缓存键跟在 URL 后面的是**时间戳**，分发新版网页时浏览器可能继续读旧核心。
现在改成按 **WASM 自身内容的哈希**生成（`__EMBER_WASM_HASH__`），内容没变才复用缓存：

```ts
if (path.endsWith('.wasm')) return `${wasmDir}${path}?v=${__EMBER_WASM_HASH__}`;
```

这一版还顺带把顶栏标题的字形换成了 8 位点阵字体 Press Start 2P（OFL 授权）。

### 1.3.3 — 修 1.3.2 引入的「关机后再开机没画面」

1.3.2 加了「待机时不再空转重绘」，改完后有个回归：**关机后再开机，屏幕是空的，
但声音正常**。已修。

**原因**

待机优化让渲染循环在画面静止时**画完一帧就停**，等状态变化再唤醒。这本身没问题，
但唤醒时机和「能不能拿到帧」这两件事没分清：

开机瞬间，核心还没产出第一帧 —— `getFramebufferPtr()` 短暂返回 0，
帧缓冲的宽高也都是 0。这时候 `live` 判定为 false，
代码就按「待机」处理：画一张黑帧，然后**把渲染循环停掉**。

于是再也没人去读帧缓冲。等核心几毫秒后真的产出了画面，也没人去画了 ——
canvas 停在被清空后的透明状态，屏幕上一片空白。
声音正常是因为模拟器的主循环是独立的，跟这个渲染循环不共用。

**修法**

把「通电但还没数据」和「待机」分开处理：

- **通电但拿不到帧**（`powered` 为 true，`live` 为 false）：**继续等下一帧**，
  不停循环。核心一出帧，`live` 就变 true，画面正常绘制。
- **真正待机**（`powered` 为 false）：画完黑帧才停 —— 这部分保留，
  13.7fps → 58fps 的收益不受影响。

顺带修了一个隐患：`animationRef` 记的是「最后排队的 rAF id」，
循环停下来后它仍是旧值。原来的唤醒逻辑用 `=== null` 判断「循环是否在跑」，
循环早就停了它却不是 null，于是永远唤不醒。改成先 cancel 再无条件重启。

**验证**

连续两轮开关机，画面亮度采样：

| 阶段 | 亮度 |
| --- | --- |
| 开机运行中 | 12 |
| 关机后 | 8 |
| 重新开机 | 12 |
| 再关机 | 8 |
| 再开机 | 12 |

「重新开机」与「开机运行中」一致，且画面持续更新（采样值 12 → 13 → 110 → 104，
从暗屏变成游戏画面）。关机后静止不动，空转优化依然生效。

### 1.3.2 — 提示条、存档修复与界面细节

**提示条改为悬浮**

提示条原来占据文档流里的位置，出现和消失都会把下面的画面和面板顶来顶去。
现在改成绝对定位悬浮在应用顶部居中，带投影，不参与布局。

分三档配色，并且文案统一去掉了前缀：

| 场景 | 文案 | 颜色 |
| --- | --- | --- |
| 存档成功 | 已存档 | 绿 |
| 读档成功 | 已恢复存档 | 绿 |
| 机型不支持存档 | 此机型不支持存档 | 黄 |
| 读档失败 | 读档失败：卡带不匹配 | 红 |
| 加载 ROM 失败 | 加载失败：原因 | 红 |

提示带 × 关闭按钮，5 秒后自动消失。渲染器的原始报错会截断到 60 字，
免得 WebGL 编译日志把提示条撑开一整片。

文案按窄屏宽度重新收敛过 —— 320px 屏幕的可用宽度是 260px，
最长的「加载失败：不是有效的 iNES 文件」也只有 184px，一行放得下。
CSS 上用 `-webkit-line-clamp: 2` 兜底，最多两行，超出省略。

**换卡带后读档会死机**

根因是**本地 ROM 加载路径完全没清存档**。内置机型那条路径清了，
浏览本地文件那条漏了 —— 于是 `savedStateRef` 里还留着上一张卡带的字节块，
「读档」按钮也还是亮的，点下去就把旧状态的机器内存灌进新卡带，
签名对不上或结构冲突就卡死了。

现在抽出统一的 `clearSavedState()`，ref 和 state 一起清，调用点两个：
换内置机型、换本地 ROM。

**复位、关机、开机都不清存档** —— 这三种情况没有换机型或卡带，
存档依然对得上，读回去能回到存的那一刻。

**拨杆开关改成平滑滑动**

原来用的是 `transition: transform 0.13s steps(2, end)` —— `steps(2, end)`
是故意做成两步跳变的，0.13 秒内只存在起点和终点两个位置，
中间没有过渡，看起来是「啪」一下跳过去。

现在用 `0.22s cubic-bezier(0.32, 0.72, 0, 1)`：起步快、尾巴柔和收束，
像拨杆被推到位后轻轻停住。实测中间位置从 2 个增加到 12 个。

**待机时不再空转重绘**

没开机时 `!live` 分支每帧都用 rAF 重绘同一张黑帧，画面内容根本不变，
却一直重跑整条后处理链（3D 电视外壳 + 6 级降采样 + 锐化 + 拉伸）。
实测把整页拖到 13.7fps —— 拖动侧栏控件时正是和它抢帧。

改成画完一帧就停，等开机或尺寸变化时再叫醒。叫醒只做唤醒、不重建资源，
所以不会把 CRT 关机动画那 290ms 的卡顿带回来。实测待机帧率从 13.7fps 提到 58fps。

**顶栏图标统一**

手柄（🕹）和键盘（⌨）原来用 emoji，字形大小由系统字体决定：
实测 13px 字号下 🕹 宽 7.8px、⌨ 宽 18.8px，差 2.4 倍，并排看一大一小。
窄屏和宽屏现在都改成自绘 SVG，尺寸写死，两端完全一致：

| 视口 | 按钮 | 图标 |
| --- | --- | --- |
| PC 1280px | 52×23 | 13×13 |
| 手机 390px | 30×23 | 14×14 |

**关于窗口补齐作者信息**

作者 ymb、邮箱 ymingbo@qq.com（mailto 链接）、QQ 79771524。
版本号从正文移到标题后面，跟标题同一行。

**代码清理**

- 删掉空的 `hooks/useTheme.ts`（只剩 `export {}` 和一段解释它为什么留着的说明）
- 删掉讲已经移除的功能的注释（「触摸圆圈已删除」整段）
- 删掉被 `fd-*` 系列取代的旧软驱面板样式（7 条规则）和 6 个没人引用的 CSS 变量
- 修正写错的注释（`.seg-sm` 明明在用，注释却写着「保留备用」）
- 删掉「将来可能需要…」这类占位说明

### 1.3.1 — CRT 关机动画

模拟真实显像管断电时光栅的走向。整段动画都在 WebGL 片元着色器里完成，没有用 CSS 遮罩或过渡。

**三段效果**

- **整屏塌成一条横线**：纵向压缩，起手即动、越压越快。电流瞬断的塌陷是越来越快的，不是匀速
- **横线收成一个点**：横向跟着压缩，两条曲线叠着走，中间没有「什么都不动」的空档
- **中心光点余辉渐灭**：一个炽白的硬核加一圈光晕，按荧光粉的节奏衰减

塌缩过程（整屏 → 线 → 点）单独计时 **250ms**，余辉另计 220ms，不计入那个窗口。

**只在 3D 模式生效。** 2D 模式走的是 Canvas2D 拉伸路径，没有着色器可改，保持原样直接黑屏。

**三个踩过的坑**

1. **断电后没有内容可压缩**：主机一断电就不再出帧，不缓存最后一帧的话屏幕会瞬间定死，
   动画没东西可播。所以 `EmulatorCanvas` 每帧把当前帧拷一份留着。

2. **关机瞬间顿 290ms**：`powered` 原本在渲染循环的 effect 依赖数组里，一关机整个 effect
   就被销毁重建 —— `dispose()` 要拆掉并重建整条后处理链，实测顿约 290ms。
   250ms 的塌缩动画会被这一下整个吃掉，首帧之后画不出第二帧，观感是「闪一下黑了」。
   改用 `ref` 给循环内部读，不再进依赖数组；动画分支也提前到 `getFramebuffer()` 之前，
   动画期间完全不碰帧缓冲。

3. **整屏打白**：亮度增益原本跟压缩量无关，压缩刚开始（画面面积还有一大半）就把整屏打白，
   塌缩过程全被白色盖住。现在增益乘压缩进度的平方加权，压缩到一半才开始明显提亮。
   往白里推也不能用 `color * 1.3 + 0.35` —— 那个加法项会把暗部整体抬成灰白，
   只能放大原有颜色、不加常数。

另外：羽化宽度必须取区域自身尺寸的百分比，用固定的绝对值时，压缩到只剩几个像素会把整片区域吃掉，
表现是画面直接消失。

### 1.3.0 — 核心同步到上游 Ember 0.10.7，新增苹果 II 系列

核心从 0.6.7 一口气对齐到 **0.10.7**，跨 22 个版本。这是目前改动面最大的一次同步：

| 项 | 数量 |
| --- | --- |
| 核心源码同步 | 160 个文件，+8325 / −619 行 |
| 插件 | 保持 246 个 |
| 标识符改名 | `PAGE_SIZE` → `ROM_PAGE_SIZE`，6 个文件 10 处 |
| schema 重新生成 | 13 个模块 |

**新增机型（4 个）**

| 机型 | ROM | 说明 |
| --- | --- | --- |
| 苹果 IIe | `apple2e.rom` | 6502 |
| 苹果 IIe 增强版 | `apple2ee.rom` | **65C02**，指令集与 IIe 不同 |
| CEC-E | `cece_v1.0.rom` | 中华学习机 CEC-E 型 |
| CEC-2000 | `cec2000_v3.0.rom` | 中华学习机 CEC-2000 型 |

CEC 变体取 65536 字节的主 ROM（`CEC-E_MAIN.ROM` CRC=8F8FBB4C、`CEC-2K_MAIN.ROM` CRC=979A6ECC）。
内置机型总数到 **23 个**。

**裕兴机型改为 ROM 绑定变体**

上游删掉了纯 `yuxing` 机型，改成 `yuxingc` / `yuxingd` / `yuxing98` / `yuxingf` 四个变体，
各自绑定一个 ROM 指纹。所以 `machines.json` 里四个裕兴条目分别对应：

| ROM | 机型 |
| --- | --- |
| `yuxing_v8.0-c.rom` | `yuxingc` |
| `yuxing_v8.3-d.rom` | `yuxingd` |
| `yuxing_v9.0-98.rom` | `yuxing98` |
| `yuxing_v9.2-f.rom` | `yuxingf` |

mapper 169 的卡带自动认成 `yuxing98`。

**存档 / 读档接入 Web 界面**

「控制」面板里加了存档 / 读档两个按钮。存档走 Embind 导出：

```cpp
WasmAddress saveState();                    // 尺寸写到 lastStateSize
bool        loadState(WasmAddress, size_t);
void        freeState(WasmAddress);         // 前端拷完即释放
```

前端 `_malloc` → `HEAPU8.set` → `loadState` → `_free`。注意 `_malloc` / `_free` 必须写进
`-sEXPORTED_FUNCTIONS`，写进 `-sEXPORTED_RUNTIME_METHODS` 是无效的。

**功能边界**：上游 0.10.7 里只有普通 FC 卡带（`fc` 机型）实现了 `saveState`，
裕兴 / 步步高 / 小霸王 / 邦谷 / 金字塔 / 中华学习机 / 苹果全部抛 `hardware.stateUnsupported`。
这不是移植缺漏，是上游当前的实现范围 —— 界面上点存档会如实提示「这台机型还不支持存档」。

实测 FC 卡带存档 **517,689 字节**、前 4 字节 `FCMC` 签名，跑 60 帧后读档逐字节回到存档点。

### 1.2.0 — 核心同步到上游 Ember 0.6.7

这次同步的是上游 0.6.2 → 0.6.7，共 16 个提交、144 个文件。**其中大半是桌面版外壳**
（自动更新进度条、窗口 3 倍放大、画面尺寸打勾、快捷键释放鼠标、手柄口占用提示），
Web 版没有对应界面，未纳入。真正影响 Web 版的是外设部分。

**内核换成 0.6.7**

`ember/` 子目录整体同步到上游 0.6.7，插件仍是 246 个。核心源码侧的变化集中在苹果软盘
与鼠标卡，契约层 `file-manager-storage` 只扩了软盘扩展名列表（`2mg` / `2img`），
不影响移植层。

**苹果软盘**

- 新增 `apple-image-container`：能读 `.2mg` / `.2img` 的 2IMG 头与 MacBinary 头，
  镜像里记录的卷号与写保护标志按记录生效
- 按盘面目录认出扇区顺序：存成 ProDOS 顺序的 `.dsk` / `.po` 不再卡在 `APPLE ][` 开机画面
- 支持的盘面尺寸扩到 35 道的多种变体，以及 36 到 40 道的镜像

**奔力一类鼠标卡**

- 慢速移动不再被误判成「没有光标」而退出捕获
- 光标更跟手，`mouse-cursor-tracker` 的逼近结算更新
- 程序切换画面后点击重新捕获鼠标，不再立即退出

**插件**

- `bbk-yuyin2` 增补一个 ROM 指纹
- `waixing178` 新增 `reduced-ps2-fast` 配置（鼠标 `speedPercent: 180`）

**回归修复**

- `subor166` 恢复 `hardware.ports` 键盘声明。同步时整体覆盖 `ember/plugins/` 把这条声明
  换成了上游的 `null`，而 0.6.2 起核心已删除 `connectSuborKeyboard()`，键盘只能走清单声明 ——
  于是 SuporV40 与英语词霸（都是 mapper 167）加载后键盘接不上。
- 移植改动照旧：`yuxing.cpp` 与 `mouse-yuxing` 保持本地版本（上游本次未改，逐字节相同）、
  `mapper-15` 去掉 CHR RAM 写保护、`mapper-241` 收录 Edu 指纹、
  `PAGE_SIZE` 改名 7 个文件 17 处（上游本次比上次多 2 处用法）。

**回归情况**

19 个内置机型逐个实测：全部可开机、无报错。中华学习机两个固件与苹果 II+ 的画面偏黑
**在 0.6.2 基线里完全一致**（另起 worktree 编译上一版跑同一套测试对比过），不是回归；
苹果 II 的非黑比例在 37% 与 50% 之间波动是光标闪烁，基线里也有同样波动。

四张学习卡专项验证：Edu (C)、SuporV20 (C)、SuporV40、英语词霸，`hasKeyboard()` 均为真值、
画面正常、无报错。

**已知限制**

虚拟针式打印机的界面与核心链路经独立探针逐项验证通过（出页尺寸 6120×7920 像素、
退纸、FF 换页、经 `$4016` 位串行送数据均正常），但**尚无一张内置 ROM 实际走到打印那一步**，
所以面板上「已输出 N 页」在常规操作下仍是 0、「查看最后一页」与「退纸」按钮保持禁用。
这不影响其它功能。

### 1.1.0 — 核心同步到上游 Ember 0.6.2

这次同步的是上游的**架构级重构**：从 0.5.0 到 0.6.2，上游 37 个提交、300 个文件、
+10102 −2823 行，核心侧 205 个文件。Web 版把整套核心换了过来。

**内核换成 0.6.2**

- 核心源码从 183 个 `.cpp` 增加到 **195 个**（`core/src`，不含 `generated/`）
- 内置 mapper 插件从 234 个增加到 **246 个**（新增 `bbk-928`、`bbk-yuyin2`、`bit-170` 等 12 个）
- 产物：`.wasm` 2,764,749 字节、`.data` 416,088 字节、`.js` 148,945 字节

**上游的新硬件设备层**

原来键盘、鼠标、打印机散落在各机型目录里，每机型一套实现。0.6.2 收拢成统一的
`bootstrap/hardware/` 设备层，新增 6 个契约（`cartridge-device`、`cartridge-hardware`、
`cartridge-host`、`floppy-bay`、`hardware-catalog`、`input-port-device`）。
`PadSink` 契约被删除，换成 `CartridgeHost`。

**Web 版因此得到的能力**

- **小霸王矩阵键盘更完整**：上游实现的 239 行版本支持小霸王 + 步步高两套键位表、
  三种接线方式、边沿扫描，替换掉移植版原来那份 150 行的简易实现
- **12 个新 mapper 插件**：更多卡带能跑
- **5 个新图形芯片模块**：`bitmap-text`、`nametable-band`、`nametable-font`、
  `nametable-pattern`、`nametable-quarter`，更多中文学习卡可显示
- **邦谷机型大修**：支持 KW2000、KW3000 BIOS，补上行中断、语音录放器、并口打印机
- **虚拟针式打印机**：720 点/英寸真实针距模型
- **软驱控制器**：`disk2`（Apple II）、`fdc-upd765`（NEC）
- **CEC-I 彩色/单色拨动开关**：核心侧支持，Web 版暂未加界面开关

**移植层适配**（`ember-web/src/platform/web/`）

上游接口变更导致五处必须跟着改：

- `mapper-circuit-catalog.hpp` 从 `bootstrap/machines/common/` 迁到 `bootstrap/hardware/`
- `StandardCircuitCatalog` 移入 `ember::bootstrap::hardware` 命名空间
- `PrinterOutput` 新增 `model()` / `paper()` 两个纯虚函数（Web 版存成原子量，界面可切换 9 针 / 24 针 / 不接、窄行 / 宽行）
- `MachineCatalog` 构造第一个参数改成设备目录（`HardwareCatalog`）
- `PluginRegistryOptions` 新增 `devices` 字段 —— **为空时声明了设备的插件根本无法安装**

还有一处关键顺序：上游装配是「创建主机 → `applyCartridgeHardware` 建声明的设备 →
创建 mapper 芯片」，移植层原来直接 `new FcMachine()` 跳过了中间一步，导致卡带声明的键盘
永远装不上（`hasKeyboard()` 恒为 false）。现在改用 `machineCatalog->create("fc")` 并补上
`applyCartridgeHardware`，与上游 `SimulationRuntime::insertCartridge` 的顺序一致。

**回归**

19 个内置机型逐个实测：全部「运行中」、画面有内容、无报错。
mapper 167 卡带（SuporV40）验证 `hasKeyboard()` 为 true、60 FPS 正常。
移动端按键栏 10 键单行、无溢出；开机按钮与状态徽标配色一致。

### 1.0.10 — 移动端功能键栏与内置机型调整

手机上的虚拟键盘是「隐藏 textarea + 系统输入法」的结构，而系统输入法只派发它认识的键
（可打印字符、Enter、Backspace、方向键）。**`Escape`、`Tab`、`Ctrl`、`Alt` 这些根本不会
产生 keydown**，软键盘上永远按不到 —— 学习机系统里退出、取消、`Ctrl+C` 中断程序全要用。

这一版在底部栏栈里加了一条**功能键栏**，直接调核心的键位表，绕开输入法：

```
Esc · Tab · Ctrl · Alt · ← · ↑ · ↓ · → · ⏎ · ⌨
```

- **一行十键，不折行。** 390px 视口下单键 31～41px 宽、36px 高。
- **`Ctrl` / `Alt` 是「点一下锁住、再点一下松开」**，按住的键高亮。组合键必须先按住修饰键
  再按普通键，点完即放等于永远凑不成组合。栏收起、关机、切机型、复位时自动释放，
  避免核心永久卡在按住态（那会让之后所有按键都被当成组合键）。
- **最右边的 ⌨ 是「键盘+上箭头」图标**，比其余键窄（30px），透明底 + 虚线框，且**不随状态变色**
  —— 系统键盘一弹出来就把它自己盖住了，变色看不见。
- 只在虚拟键盘开关打开、且机型有内置键盘时出现（`showVirtualKeyboard && running`）。

**系统键盘不再反复弹出。** 用户嫌软键盘挡住按键栏手动收起后，textarea 仍是页面的
`document.activeElement`（系统键盘收起并不会让元素失焦），此时点按键栏任何按钮，
浏览器把这次点击算成「对当前聚焦输入框的继续交互」，系统键盘就又弹回来盖住整排键。
现在把「按键栏是否显示」和「系统键盘是否唤起」拆成两个状态：点任一功能键先收起系统键盘、
栏留着；要打字时点 ⌨ 键重新叫出来。顶栏与侧栏的那个开关只管整条栏的开关，不兼职切换输入法。

**面板滑过按键栏不再糊住它。** 抽屉（`.drawer`）是 `position: fixed`、`z-index: 20`，
半透明毛玻璃面板收起时向下滑会经过新增的这一栏。给按键栏补上项目里已有的
`position: relative` + `z-index`（取 28：高于触屏手柄 25、低于底栏 30），面板从它后面滑过。

**内置机型调整**：撤掉裕兴 V8.2·D 型机与裕兴 V9.2·98型卡，加入

| 机型 | ROM | mapper |
|------|-----|--------|
| 裕兴 超级学习机 1 号 | `yuxing_new1.nes` | 169 |
| 裕兴 V9.2 · F型卡 | `yuxing_v9.2-f.rom` | 169 |
| 小霸王 电脑学习卡 V4.0 | `suporv40.nes` | 167 |

带 iNES 头的卡带（`.nes`）在 `machines.json` 里**不填 `machine` 字段** —— 填了会让核心
跳过 iNES 解析、整份文件当裸 ROM 用，反而跑不起来。

**图标全面更换**：`favicon.png`（256×256）、`favicon.ico`（16/32/48/64/128/256 六尺寸）、
`brand-mark.png`（128×128），供浏览器标签页、顶栏、关于对话框统一使用。

### 1.0.9 — 同步上游 Ember 0.5.0

跟随上游从 0.4.5 走到 0.5.0，跨 9 个版本（0.4.6～0.4.13、0.5.0）。`ember/core/src` 同步
67 个文件、新增 26 个文件，`schema/` 同步 3 个契约定义。

**新增机型（4 个 ROM，菜单已加上）**

| 机型 | 说明 | ROM |
|------|------|-----|
| 苹果 II | 原版，6502（带十进制模式）、Integer BASIC ROM、13 扇区引导 | `apple2.rom` |
| 苹果 II+ | Applesoft ROM、16 扇区引导 | `apple2plus.rom` |
| 邦谷 Dr.PC Jr. V1.5a | Dendy 制式，2A03 + 2C02，50Hz，带 AT 键盘/鼠标/软驱/语音芯片 | `bung_v1.5a.rom` |
| 邦谷 Dr.PC Jr. V1.0a | 同上，早期版本 | `bung_v1.0a.rom` |

菜单由 `roms/machines.json` 决定，从 15 项增到 19 项，分组新增「苹果」「邦谷」。

**中华学习机 CEC-I 增强**

- 内置真机汉字字库，文本屏英文字符改用显示码 ROM U13 的字形（`cec1-charset`）
- 新增汉卡（槽 4，128K 只读字库卡，GB2312 一级汉字全字库）、128K 内存卡（预装 dBASE II 汉字库）
- 新增 Z80 卡、打印卡（`hanzi-card`、`hanzi-library`、`z80-card`、`printer-card`）

**MMC1 mapper 原生实现**

`logic/hardware/mapper-chips/mmc1` —— FC 最常见的 mapper 之一（塞尔达、银河战士等），
上游从纯 JS 插件改成核心里有原生实现。

**位流软盘编解码重构**

`apple-bitstream-decoder` 改名为 `floppy-bitstream-codec`，支持 `.nib`、`.woz` 格式的
磁道解码与金字塔扇区镜像的编码。

**契约层变化**

- `MachineFactory::createWithRom` 新增 `MachineOptions` 参数（`z80Card`、`hanziCard`），有默认值，现有调用不受影响
- `MachineService::setCard` 新增纯虚函数（装/卸 Z80 卡）
- `FrameOutput` 新增 `mouseCursorLost` 字段

**保留的移植改动（覆盖时逐一打回）**

上游这版对以下几个文件**没有改动**，我们的移植改动原样保留：

| 文件 | 我们的改动 | 上游状态 |
|------|-----------|---------|
| `logic/hardware/mouse-yuxing/` | v1.0.5 鼠标解耦（绝对/位移双模式，位移无界累加） | 仍是旧的 clamp 方案，比我们少 36 行 |
| `bootstrap/machines/fc/fc-expansion-port.hpp`、`fc.{cpp,hpp}` | v1.0.8 接 Subor 键盘（`KeyboardKind` 分派） | 完全未改动 |
| `logic/hardware/keyboard-subor/`（3 个文件） | v1.0.8 新增，13 组 × 2 半字节矩阵 | **上游完全没有** |
| `plugins/mapper-15/main.js` | 去 CHR RAM 写保护（修 SuporV20 黑屏） | 仍是写保护 |
| `plugins/mapper-241/main.js` | `$4100-$5FFF` 返回 `addr>>8`（Edu 卡握手） | 仍返回 0 |

**`PAGE_SIZE` 改名（6 个文件，每次同步都要重做）**

上游 0.5.0 这些文件仍用裸 `PAGE_SIZE`。Emscripten 的 `<limits.h>` 把它定义成宏 `65536`，
`static constexpr ... PAGE_SIZE = ...` 会被宏展开成非法声明。`-UPAGE_SIZE` 挡不住头文件里的
`#define`，所以必须改标识符为 `ROM_PAGE_SIZE`。

涉及：`pyramid-board.{hpp,cpp}`（3+2 处）、`paging-um6576.hpp`（4 处）、`sb97-board.hpp`（2 处）、
`dma-2a03.cpp`（2 处）、`dma-um6576.cpp`（2 处）。

**同步流程（下次照做）**

1. `git checkout -b sync-upstream-X.Y.Z`
2. 备份 6 处移植改动（`mouse-yuxing`、`fc×3`、`keyboard-subor`、`mapper-15/241`）
3. 用上游覆盖 `core/src`、`core/pch`、`plugins`、`schema`
4. 打回 6 处移植改动
5. 重做 `PAGE_SIZE` → `ROM_PAGE_SIZE` 改名（6 个文件，15 处）
6. `node ember/tools/schema-gen/schema-gen.mjs` 重新生成契约
7. 复制新增机型 ROM，更新 `roms/machines.json` 与 `App.tsx` 的 `FALLBACK_ROMS`
8. 编译 wasm + 前端，浏览器实测各机型能开机出图


### 1.0.8 — 小霸王学习卡键盘与资源加载机制

这一版围绕「把小霸王学习卡跑起来」做，顺带堵上了资源版本错配这个会反复咬人的坑。

**新支持的卡带**

- **SuporV40、英语词霸**（mapper 167）—— 小霸王矩阵键盘可用
- **Edu (C)**（mapper 241）—— 教育卡，启动握手与键盘都正常
- **SuporV20 (C)**（mapper 15）—— 画面、声音、键盘均正常

**小霸王矩阵键盘（新增 `KeyboardSubor`）**

这类卡的键盘不走 Family BASIC 的协议：写 `$4016` 用 `$05`/`$04`/`$06` 三个命令推进扫描组
与半字节，读 `$4017` 的位 1-4 取当前组的 4 个键，13 组 × 2 半字节。键位表照抄 FCEUX
`KeyBoardSubor.h`，状态机照 FCEUX 与 VirtuaNESex 的 `EXPAD_Subor_Keyboard`。

接入时机是**按 mapper 号在装载卡带时一次接好**（167 / 241 / 15），不做「等卡带首次写
`$4016=$05` 再接」的惰性接入 —— 后者会让首次写之前的按键全部丢失，且接上后不再退回
手柄选通状态。`$4017` 位 1-4 与普通手柄的 B/A/Select/Start 共用，所以只在键盘真正进入
扫描态后才覆盖，否则手柄读不出任何按键。

**mapper-15 插件：CHR RAM 写保护导致画面全黑**

上游插件在 `mode & 3 == 0/3` 时把 CHR RAM 设成只读。SuporV20 是 PRG 512KB + 纯 CHR RAM
的卡，图形全靠软件 `STA $2007` 写入（ROM 里 209 处），切 bank 用的正是 `STA $8000`
（模式 0），于是每切一次 bank 就把 CHR RAM 锁死，画面全黑而 CPU/APU 照常跑。
去掉了这行写保护，与 VirtuaNESex `Mapper015::Write()` 一致 —— 它只切 PRG bank 和镜像，
完全不碰 CHR 访问权限。

**mapper-241 插件：补上 `$4100-$5FFF` 的开放总线读取**

Edu 在 `$F641` 用 `LDA $5FF0 / AND #$40 / BEQ` 等 LPC 语音芯片就绪位。插件原先没有声明
这段地址的读，读回 0 就永远等不到。补上 `{"bus":"cpu","range":"$4100-$5FFF","read":true}`
并返回 `addr >> 8`（照 VirtuaNESex `Mapper::ReadLow()`），`$5FF0 >> 8 = 0x5F` 位 6 为 1，
恰好满足等待条件。

**资源加载：从机制上杜绝版本错配**

`.wasm` / `.data` 文件名是固定的，静态服务器普遍长缓存；而 `ember_wasm.js` 里内嵌着
插件包的字节数和每个插件在包内的偏移表。只要 `.js` 和 `.data` 不是同一次构建的产物，
偏移表就整体错位，按偏移取插件会取到别的插件的数据 —— 表现是「缺少 mapper 号 167 的插件」
这类假报错、插件张冠李戴，而且**不同浏览器因为缓存不同会给出完全不同的表现**。

这一版做了三件事：

- 缓存键改用插件包**内容哈希**（不是构建时间戳）：插件没变时多版本共用缓存，插件一变
  URL 立刻不同，旧缓存不可能被用到
- 加载前用 HEAD 比对服务器上 `.data` 的实际字节数与构建期注入的期望值：不等就加一次性
  随机参数强制穿透缓存重取，仍不等就抛明确的中文错误，不带着损坏状态硬跑
- 错误信息写清是哪个文件、实际多少字节、期望多少字节

**界面**

- **「机型/卡带」下拉改版** —— 原来的「浏览本地 ROM…」选项移出下拉框，改成下拉框
  右侧独立的「浏览」按钮，选完文件自动加载并开机。加载过的本地文件出现在下拉框
  顶部的「本地 ROM」分组，内置机型按品牌分成「内置 · 裕兴」「内置 · 步步高」等组，
  一眼分清「正在跑的是本地卡带还是内置固件」。没加载任何东西时显示「请选择机型或卡带」，
  不再假装已经选中第一个机型。「经典 FC 卡带」这个只切模式、不加载不打的空选项删掉了 ——
  加载 `.nes` 不传机型参数本身就是 FC 卡带模式。
- **开机按钮自己指示机器状态** —— 没加载 ROM 是灰蓝、加载完可开机是蓝、运行中是亮绿、
  暂停是暗绿。其余三个按钮维持「有功能可点、没功能变灰」。
- **顶栏状态徽标与开机按钮同色** —— 就绪=蓝、运行中=绿、暂停=暗绿，两处能直接对上。
  移动端徽标缩成一个圆形指示点，不再是扁椭圆。
- **3D 电视屏幕阴影过渡** —— 屏幕上半圆形阴影原来用 `clamp` 把边缘拍成硬边，暗场下
  能看出成圈的色阶台阶。改成 `smoothstep` 平滑过渡，并在输出端加 1/255 的抖动
  （dithering）打散 8 位量化误差。这一改动在画面较暗时最明显，运行中同样受益。

**键盘监听器改为常驻**

`KeyboardController` 原来把 `keydown`/`keyup` 的 effect 依赖写成回调身份，父组件任何一次
重渲染都会先解绑再重绑，中间有空窗；React 严格模式下 effect 跑两次，清理顺序一旦错开，
监听器会彻底消失 —— 表现是画面声音正常、键盘手柄鼠标全无反应，而且换回历史版本也复现。
改成回调存 ref、effect 依赖数组留空，监听器只注册一次。

### 1.0.7 — 顶栏手柄开关、主题切换与手机顶栏重排

**顶部栏**
- 新增 **🕹 手柄按钮**，一键开合触屏手柄，不用再展开侧栏去勾选。
  与侧栏的「触屏手柄」复选框是同一状态，两边双向联动
- 新增 **亮色 / 暗色主题切换**（☀/☾）。默认暗色、不跟随系统偏好，
  点一次切换到亮色并记住选择（存 `localStorage`）
- 手机顶栏重新排布：390px 下原本已用到 370px，加按钮后会换行成两行
  （41px → 63px，吃掉画面高度）。现在压缩间距与字号后各宽度均保持单行：
  430 / 414 / 390 / 375 / 360 / 320px 实测都是 41px
- 「触屏手柄」「虚拟键盘」两个按钮在手机上定成等宽 30×22，
  避免 `⌨` 字形比 `🕹` 宽导致一大一小

**触屏手柄**
- 开合加上滑动效：底部栏高度平滑让位（画面区跟着收缩/扩张），
  手柄内容从下往上滑入。此前是条件渲染，DOM 直接增删，没有任何过渡
- 收起后 `pointer-events: none`，避免「看不见却能点」的幽灵热区
- 尊重系统「减少动态效果」偏好（`prefers-reduced-motion`）时跳过动画

**侧栏面板**
- 「虚拟键盘」复选框在手机上此前无条件显示，PC 上也会出现。现在要求
  「学习机机型 **且** 触屏设备」两个条件。触屏判据用
  `navigator.maxTouchPoints`，不用 `pointer: coarse` ——
  后者在带触摸板的笔记本上会误报为 true

**声音 / 截图**
- 「声音」面板新增一键静音按钮（🔊/🔇），压 `GainNode` 到 0，不动核心
- 新增截图功能「保存当前画面」：取核心帧缓冲生成 PNG，
  **不含 3D 电视外壳、扫描线、玻璃反光** —— 要的是机器画面本身

**主题实现**
- `app.css` 里 156 处写死颜色归成 40 个语义变量，`html[data-theme]` 切换
- 暗色取 GitHub Dark 原值，亮色取 GitHub Light
- 写 `html` 属性而非 `body`：`index.html` 里有内联预置脚本，
  CSS 加载前就定好主题，避免刷新时闪一下
- 触屏手柄木纹机身与 3D 电视外壳不跟主题变（后者是 WebGL 着色器绘制，
  CSS 变量管不到）
- 亮色下 `--text-dim` 从 `#6e7781` 加深到 `#5c636a`：
  原值对比度 4.27 低于 WCAG AA 的 4.5，改后 5.72

### 1.0.6 — 移动端面板与外部框架的层叠关系

**底栏**
- 收起面板后，底栏文字不再被面板的半透明毛玻璃糊住（之前下半截会糊掉约 16px）
- 面板收起时整体滑出视口，不再停在底栏上方

**触屏手柄**
- 展开面板时，手柄完整显示在面板之上，不再被面板滑过

**顶栏**
- 矮屏 / 折叠屏上展开面板，顶栏始终显示在面板之上，机型选择等入口可以正常点击

**控制面板**
- 面板收起过程中高度保持稳定，不再有内容从把手下面一闪而过
- 面板滑动只做位移、不做淡入淡出，收起更干脆
- 面板遮挡画面时，开机 / 关机 / 复位会自动收起面板；不遮挡时保持展开

**兼容性**
- 桌面端布局完全不受影响：侧栏仍是并排的常驻列，不参与上述层叠关系

### 1.0.5 — 鼠标指针解耦

这一版解决学习机鼠标指针「滑不到画面边」「推不满」的老问题，PC 端和移动端都修了。
做法不是打补丁，而是**把移植时打断的路径接回上游原样**。

**问题：指针撞墙、画面覆盖不满**

界面侧把指针坐标钳在画面范围内，核心 `setPointer` 又钳一次 `targetX_ = clamp(absX, 0, 255)`。
坐标一到边界，目标就封顶、内部累加器不再增长，指针停住 —— 画面边上那一片永远走不到。
手机端能直接看出来：触摸圆圈已经贴到画面边沿，推不动了。

而 Pointer Lock 下系统光标是**无限可动**的（`ClipCursor(1×1)` 把它钉住，但仍收相对位移），
根本不存在边界。界面一钳，两边就此脱节。

**根因：移植时加的绝对坐标模式**

上游 `MouseYuxing` **根本没有绝对坐标模式** —— `YuxingMachine::applyMouse` 从头到尾只有一句
`mouse_.move(wholeX, wholeY, buttons)`。ROM 收到的是纯位移流，光标走到哪由 ROM 自己决定，
模拟器不维护第二份坐标，自然不存在「两份坐标对不上」。

移植时加 `setPointer` 是为了修「指针追不上」，而那个毛病本身来自 `move()` 路径把位移钳到 ±127。
绕一圈之后 `move()` 变成死代码（`pendingX_` 只写不读），只能靠 `setPointer` 硬撑，于是撞墙。

**改法：解耦，界面只报位移**

| 位置 | 改动 |
|---|---|
| 前端捕获/触摸 | 只发 `dx/dy`，`x/y` 送 `-1` 表示「本轮没有绝对坐标」，**不再钳位** |
| 核心 `applyMouse` | 见到负值走 `mouse_.move()`，小数余数留到下一次（慢速移动不丢步） |
| 核心 `syncFrame` | 位移直接累进 `pointerX_`，**不 clamp**；`pendingX_` 只在位移分支清零 |
| 核心 `setPointer` | 从位移模式切回绝对坐标时，第一帧对齐到目标不产生位移，`pointerOld_` 一并跟上 |

**顺带修正的三处**

- 触摸路径同样拆掉 `isInsideScreen` 拦截与坐标钳位（PC 与移动端是两段独立代码，只改一处不够）
- 点击事件也必须送 `-1`：DOWN/UP 送正值会让 `applyMouse` 调 `setPointer`，位置被瞬间拉到绝对值上，点下去就偏了
- 捕获态坐标哨兵不再写入共用的 `lastMousePosRef`，避免污染触摸路径的位移累加起点

**删掉移动端的触摸圆圈**

圆圈原本是「界面自己维护指针坐标」时的补偿。坐标解耦后指针位置只存在于 ROM 显存，
圆圈画的是「界面以为指针在哪」，和 ROM 实际画的指针必然不同步 —— 等于凭空造出第二个指针。
真机上只有一支笔，不需要额外指示。

**上游的交互规则照抄 `help/manual/input.md`**

1. 点击画面捕获鼠标，**第一次点击只用来捕获，不送给机器**
2. 捕获后指针隐藏，移动和按键送给机器
3. **双击鼠标右键释放**（上游 `kDoubleRightClick = 400ms`）
4. 画面右下角提示「点击捕获鼠标，双击右键释放」，4 秒后自动消失

浏览器对应 Pointer Lock，`unadjustedMovement: true` 关掉系统鼠标加速；不支持时退回普通锁定。
按 Esc 退出也接住了（监听 `pointerlockchange` 同步真实状态）。

**升级无需任何操作**，覆盖部署包即可。

### 1.0.4 — 同步上游 Ember 0.4.5

跟随上游从 0.3.9 走到 0.4.5，`ember/core/src` 同步 27 个文件、新增 5 个文件。

**磁盘「（已修改）」提示变准了**

上游改了 `status.modified` 的语义：原来是「驱动器有未写回的字节」就置位，现在改成
`drive.modified() && failed` —— 只有自动写回**失败**时才置位。之前只要软驱在跑、缓存里有
待写数据，界面上的「（已修改）」就一直挂着，不准确。现在只有真正写不回去（比如写保护）才提示。

**苹果磁盘与位流解码**

- 新增金字塔 DOS 文件系统、Pascal 文件系统，`disk-image-opener` 能认出更多镜像
- `disk2` 修了写入会话的记录位置与磁道填满逻辑：固定时长的格式化写入现在能像真机一样覆盖整圈，
  不会留下旧扇区
- `apple-bitstream-decoder` 拆出 `readTrackBits`，新增 `decodePyramid`

**中华学习机**

`cec1-font.cpp` 换成苹果 IIe 字形的实现，英文字符显示修正。

**调试器**

新增 `cpu-debug-kit`、`call-tracker`、`event-log`、`expression` 与 `machine-debugger` 扩充。

**ROM 扩展名改为 `.rom`（升级注意）**

学习机固件从 `.bin` 统一改成 `.rom`，跟上游保持一致。

**从 1.0.3 及更早版本升级时，需要把 `roms/` 下的固件重命名**，否则机型列表会是空的：

```bash
cd roms
for f in *.bin; do mv "$f" "${f%.bin}.rom"; done
```

`machines.json` 会随部署包一起更新，不用手动改。

**移植侧改动**（见「关于 `ember/` 目录」一节）

- 保住了裕兴鼠标的绝对坐标跟随（上游仍是旧的 clamp 方案）
- 6 个文件的 `PAGE_SIZE` 改名 `ROM_PAGE_SIZE` —— Emscripten 的 `<limits.h>` 把它定义成宏，
  不改编不过

### 1.0.3 — 软驱功能补全

外设面板里的软驱从"只能插入已有镜像"补成完整的一套：新建空白盘、写保护、保存镜像。

**新建空白盘**

软驱空着时面板出现「新建空白盘」按钮，点一下直接插入一张 1.44MB 的全零镜像
（`blank-disk.img`，1474560 字节）。

界面不提供容量选择 —— 学习机会按自己支持的格式重新格式化这张盘，选大小没有意义。
镜像本身不含格式信息，核心按字节数反推（上游 `formatFor`：80 磁道 / 双面 / 每道 18 扇区 / 500kbps）。

**写保护**

盘片插入后那一行有「写保护」勾选框，勾上即只读，文字变黄提示。

拦截发生在 **FDC 控制器层**，不是界面层也不是驱动器层：学习机执行写数据、格式化命令时，
控制器返回 `ST1` 的 `NOT_WRITEABLE` 位，程序能正常感知并报错，与真机磁盘角上的
写保护滑块效果一致。每个驱动器单独设置。

写保护状态每轮从核心实时读回，核心侧被改动（如故障注入清空全部故障）时界面会跟着变，
不是前端自己记的状态。

**保存镜像**

学习机写盘后显示「（已修改）」，点「保存」把当前镜像下载到本地，文件名沿用盘片名。

浏览器无法写回本地原文件（安全限制），所以是下载一份新的。

**实现说明**

新增的两个 C 接口放在移植胶水层（`ember-web/src/platform/web/ember_web_api.hpp/.cpp`
与 `wasm_bindings.cpp`），`ember/` 上游源码未作任何修改。

### 1.0.2 — 移动端界面优化

这一版集中打磨手机上的使用体验：

**控制面板**
- 面板展开 / 收起改用 `transform` 动画，走 GPU 合成层，不再每帧重排；曲线 `cubic-bezier(0.32, 0.72, 0, 1)`，展开 0.42s、收起 0.32s
- 面板展开高度按画面下方空隙自适应：空隙宽裕时只长到空隙里，不遮挡电视画面；空隙紧张（横屏等）才向上覆盖画面
- 面板滑动的毛玻璃全程保留，不因动画临时关掉
- 展开面板不再压缩画面尺寸（旧版展开时画面会明显缩小）

**屏幕适配**
- 修复横竖屏旋转后画面不重新缩放、下半部分溢出屏幕的问题
- 手机端底部控制面板收起时只留一条把手，贴在底栏上方

**顶栏**
- 虚拟键盘按钮只在触屏 / 窄屏设备显示，桌面端隐藏（PC 有实体键盘，这个按钮多余）
- 顶栏 logo 换成图片，浏览器标签页图标同步更新

**兼容性**
- 桌面端布局完全不受影响，侧栏仍常驻 280px

## 支持的机型

加载 ROM 时自动按 iNES mapper 号 + PRG 大小识别：

| 机型标识 | 名称 | mapper | PRG 大小 |
|---------|------|--------|----------|
| `fc` | 经典 FC/NES（卡带模式） | 其他 | — |
| `yuxing` | 裕兴学习机 | 169 | ≥ 1MB |
| `sb97` | 小霸王 97 | 168 | ≥ 1MB |
| `sb2000` | 小霸王 2000 | 171 | ≤ 512KB |
| `bbg1` | 步步高软驱一号 | 171 | ≤ 128KB |
| `bbg98` | 步步高 98 | 171 | > 512KB |
| `pec9588` | 金字塔 PEC-9588 | 179 | ≤ 512KB |
| `cec1` | 中华学习机 CEC-I | — | 64KB |

内置机型清单在 `ember-web/web/public/roms/machines.json`，新增机型不需要改代码，
详见同目录的 `如何新增机型.md`。

## 关于 ROM 文件

`ember-web/web/public/roms/` 目录里是各个学习机的 ROM 固件，仅用于运行模拟器。

**这些固件是有版权的第三方内容，版权归各自厂商所有。本项目不对其主张任何权利，
也不承担由这些文件引起的任何责任。** 如果你是版权持有者并希望移除，请提 issue。

上游 famiclone 仓库同样在 `reference/` 目录公开存放这些文件，本项目的做法与其一致。

## 外设支持

学习机的键盘、软驱、打印机、磁带机都可以在浏览器里直接使用：

- **键盘**：学习机模式下全键盘透传，按 `KeyboardEvent.code` 转发给模拟器；
  手机上通过隐藏的 textarea 挂系统输入法，支持字母、上档符号、方向键、回车退格
- **鼠标**：支持鼠标的机型自动启用画面捕获，坐标从屏幕映射到 256×240 帧坐标
- **软驱**：支持 `.img` / `.dsk` / `.fdi` / `.td0` / `.86f` 镜像；可新建 1.44MB 空白盘；
  盘片可单独设写保护（FDC 层拦截，学习机收到「不可写」错误）；写盘后可下载保存镜像
- **打印机**：虚拟针式打印机，走 ESC/P 指令。可切换型号（不接 / 9 针 / 24 针）与纸张
  （窄行 80 列 / 宽行 136 列）；1 位位图渲染预览；支持退纸（输出纸上全部内容，
  含越过撕纸孔落在下一张上的部分）。空闲超时停在撕纸位置、继续打印接在同一张纸上、
  空白页不输出、写满一张自动换下一张，均按真机行为实现
- **磁带机**：支持 WAV / MP3 / OGG / FLAC，自动重采样到 96kHz

## 致谢

这个项目建立在很多前人的工作上。以下按贡献大小排列：

### 模拟器核心

- **[sungbindev/famiclone](https://github.com/sungbindev/famiclone)** — Ember 模拟器原项目。
  本项目的核心（CPU、PPU、APU、mapper、学习机机型和全部外设）完全来自这里，
  作者 sungbin。没有它就没有这个 Web 版。**这是最需要感谢的一个项目。**
  许可 GPL-3.0-only。

### 渲染管线

- **[em-fceux](https://github.com/tsone/fceux/tree/emscripten)**（作者 Valtteri "tsone" Heikkilä）—
  3D CRT 电视机渲染管线移植自它的 `es2.cpp` / `es2util.cpp` / `meshes.h` 与着色器。
  包括 passScreen → passDownsample → passTV → passCombine 的 pass 结构、电视机网格数据
  （本项目的 `tvMesh.json`）、扫描线／会聚／辉光／荧光余辉的全部参数与换算公式。
  许可 GPL-2.0-or-later。
- **[FCEUX](https://github.com/TASEmulators/fceux)** — em-fceux 的上游，渲染思路与
  NTSC 复合信号模拟的来源。许可 GPL-2.0。

### 开发参考

以下项目没有直接使用其代码，但在实现过程中提供了关键的参考与验证基准：

- **[Mesen](https://github.com/SourMesen/Mesen2)** — 代码/数据标记（CDL）的位定义、
  跟踪日志格式参考。
- **[blargg 的测试 ROM](https://github.com/christopherpow/nes-test-roms)** — PPU 时序、
  APU 长度计数与帧计数器复位时序用它的测试套件验证，`ppu-2c02.cpp`、`apu-2a03.cpp`
  里多处注明「按 blargg 的 xxx 测试调定」。
- **[NESdev Wiki](https://www.nesdev.org/wiki/)** — mapper 电路、PPU/APU 寄存器行为的
  通用资料。

### 第三方库

- **[QuickJS-ng](https://github.com/quickjs-ng/quickjs)** — 插件脚本引擎。
  Copyright (c) Fabrice Bellard、Charlie Gordon、Ben Noordhuis、Saúl Ibarra Corretgé。MIT。
- **[nlohmann/json](https://github.com/nlohmann/json)** — JSON 处理。Copyright (c) Niels Lohmann。MIT。
- **[miniz](https://github.com/richgel999/miniz)** — zlib 压缩。
  Copyright (c) RAD Game Tools and Valve Software、Rich Geldreich and Tenacious Software LLC。MIT。

### 工具链

- **[Emscripten](https://emscripten.org/)** — 把 C++ 核心编译成 WebAssembly。
- **[React](https://react.dev/)** / **[Vite](https://vitejs.dev/)** — 前端框架与构建工具。

### 硬件资料

- 各样机的 ROM 固件、软盘镜像、磁带等资料，来自散落于互联网的爱好者存档与真机dump。
  这些资料的原始版权归各厂商所有，本项目仅用于运行与验证模拟器。

## 许可证

本项目整体使用 **GPL-3.0**，见 [LICENSE](LICENSE)。

原因是本项目链接并分发两处 GPL 代码：

- **Ember 核心**（GPL-3.0-only，sungbin）—— 编译进同一个 `.wasm`，属衍生作品
- **em-fceux 渲染管线**（GPL-2.0-or-later，Valtteri "tsone" Heikkilä）—— 其声明为
  「GPL 第 2 版或任意更新版本」，因此可以并入 GPL-3.0 项目

前端代码同样以 GPL-3.0 发布。

第三方库（QuickJS-ng、nlohmann/json、miniz）为 MIT，与 GPL 兼容，各自版权与许可
保留在原文件里，详见[致谢](#致谢)。
