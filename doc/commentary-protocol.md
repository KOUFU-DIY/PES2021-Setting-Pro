# eFootball PES 2021 实况解说触发机制与外接解说接入协议

分析日期 2026-12-13。来源：`PES2021.exe` 静态反汇编（`sound::app::Match`、`sound::app::ai::Commentary`、`sound::app::ai_selector::*`、`KS::CAdx2CueWrap` 与 3 通道语音端口调度器）、游戏目录 `Data\dt41_*_all.cpk` / `dt43_*_all.cpk` 资源结构分析，以及运行中游戏进程（`PID 21184`）的 `ReadProcessMemory` 实机只读核验。
标注「推断」的条目尚未在实机比赛进球瞬间逐条抓包；其余全局指针、结构体偏移、枚举表与调用关系均已由反汇编与进程内存双重证实。

| 对象 | 路径 / 版本 |
| --- | --- |
| 游戏本体 | `PES2021.exe`，文件版本 `1.1.0.0`，458,739,200 字节，`TimeDateStamp = 0x5F5ED4BF`，`SizeOfImage = 0x1B97C000`（默认加载基址 `base = 0x140000000`）。**下文所有 RVA 与内存偏移均针对该版本** |
| 解说主语音包 | `<游戏目录>\Data\dt41_<lang>_all.cpk`（如普通话 `dt41_man_all.cpk`，1,928,772,024 字节；粤语 `dt41_can_all.cpk`；英语 `dt41_eng_all.cpk`；日语 `dt41_jpn_all.cpk`） |
| 解说增量与配置包 | `<游戏目录>\Data\dt43_<lang>_all.cpk`（如普通话 `dt43_man_all.cpk`，198,443 字节，高优先级覆盖 `dt41` 中的决策树配置与追加语音索引） |
| 关联协议文档 | 手柄与场上 22 人操控映射见 [settings-protocol.md](settings-protocol.md)；全局系统设置（含解说音量/语言）与 32 套玩家个人数据见 [system-save-protocol.md](system-save-protocol.md) |

---

## 1. 解说音频资源、语言枚举与“静音不断树”机制

### 1.1 CPK 虚拟挂载路径与 7 大 CRI AtomEx 语音库（CueSheet）

游戏音频底层基于 **CRIWARE ADX2（CRI AtomEx）**，引擎内部封装命名空间为 `KS::CAdx2CueWrap`（vtable RVA `0x2ACE450`）。进入比赛初始化阶段，`sound::app::ai::Commentary`（vtable RVA `0x294D068`，实例大小 `0x3F0` 字节）按当前解说语言代码 `<lang>` 从虚拟文件系统 `cpk_snd/<lang>/sound/` 加载两类核心资产：

1. **决策树与抑制配置（`cpk_snd/<lang>/sound/config/Rc/`）**
   - `rc_config.bin`（构造加载点 RVA `0x143CFB7`）：编译态二进制解说决策树，包含实时比赛根节点 `RC_ROOT` 与精彩回放根节点 `RC_REPLAY_ROOT`（RVA `0x143DCA0`）。
   - `tree_control.xml`（加载点 RVA `0x143DF50`，绑定于 `[Commentary + 0x238]`）：控制树节点的触发冷却时间、单场最大播报次数及分组频次抑制。
   - `ng_list.xml`（全局单例 `*(u64*)(base + 0x37009F8)`）：屏蔽特定已退役/转会或版权受限的呼名与台词组合。
2. **7 组 `.acb` / `.awb` 解说语音库（`cpk_snd/<lang>/sound/acb/` 与 `awb/`）**
   - `.acb` 常驻内存（保存 `@UTF` 元数据表、`CueId ↔ CueName` 映射与语音时长），`.awb` 按流式句柄异步读取音频帧：

| 语音库名称 | 角色职责 | 典型 `CueName` 内容 |
| --- | --- | --- |
| `00_TEAM` | 球队呼名库 | 球队登场、开球、角球、任意球、进球时的球队名播报 |
| `10_PLAYER` | 球员呼名库 | 球员接球、传球、盘带、传中、起脚射门、进球狂吼、扑救时的球员姓名播报 |
| `20_MAIN` | 主情景台词卷 1 | 开场寒暄、球场/天气/德比背景、基础传接球与中场推进 |
| `30_MAIN` | 主情景台词卷 2 | 进攻三区渗透、边路传中、射门过程、门将扑救与门框弹出 |
| `40_MAIN` | 主情景台词卷 3 | 进球庆祝、比分改写、帽子戏法、扳平/绝杀、回放复盘点评 |
| `50_MAIN` | 主情景台词卷 4 | 犯规、黄红牌、越位、点球大战、伤停补时、半场与终场总结 |
| `60_ADD` | 资料片追加卷 | 数据包（Data Pack）新增球员/球队呼名及赛季更新补充台词 |

### 1.2 解说语言完整枚举表（`S + 0x13028`）

全局设置结构体 `S = *(u64*)(base + 0x370F070)` 中，`S + 0x13028`（`u32`，对应 `SYSTEM00000000` 解密载荷 `+0x12060`，同时同步至静态全局变量 `*(u32*)(base + 0x34FCE68)`）决定当前解说语言。RVA `0x1496330` → `0x14964B0`（16 项跳转表 RVA `0x1496528`）将其转换为内部 `lang_id` 并查表 `base + 0x34FCE70`（步长 `0x20`）写入当前解说语言字符串 `base + 0x3704DE0`：

| `S + 0x13028` 值 | 内部 `lang_id` | 3 字母代码 `<lang>` | 对应语言与本地 CPK 文件名 |
| --- | --- | --- | --- |
| `0` (`0x00`) | `5` | `jpn` | 日语（`dt41_jpn_all.cpk`） |
| `1` (`0x01`) | `0` | `eng` | 英语（`dt41_eng_all.cpk`） |
| `2` (`0x02`) | `1` | `fra` | 法语（`dt41_fra_all.cpk`） |
| `3` (`0x03`) | `2` | `ger` | 德语（`dt41_ger_all.cpk`） |
| `4` (`0x04`) | `4` | `spa` | 西班牙语（`dt41_spa_all.cpk`） |
| `5` (`0x05`) | `3` | `ita` | 意大利语（`dt41_ita_all.cpk`） |
| `6` (`0x06`) | `11` | `mex` | 墨西哥西班牙语（`dt41_mex_all.cpk`） |
| `7` (`0x07`) | `10` | `por` | 葡萄牙语（`dt41_por_all.cpk`） |
| `8` (`0x08`) | `16` | `bra` | 巴西葡萄牙语（`dt41_bra_all.cpk`） |
| `9` (`0x09`) | `13` | `gre` | 希腊语（`dt41_gre_all.cpk`） |
| `10` (`0x0A`) | `19` | `ara` | 阿拉伯语（`dt41_ara_all.cpk`） |
| `11` (`0x0B`) | `20` | `ags` | 阿根廷西班牙语（`dt41_ags_all.cpk`） |
| `12` (`0x0C`) | `21` | `chl` | 智利西班牙语（`dt41_chl_all.cpk`） |
| **`13` (`0x0D`)** | **`22`** | **`man`** | **普通话（王涛 + 苗锟，`dt41_man_all.cpk` + `dt43_man_all.cpk`）** |
| **`14` (`0x0E`)** | **`23`** | **`can`** | **粤语（伍家谦 + 马启仁，`dt41_can_all.cpk` + `dt43_can_all.cpk`）** |
| `15` (`0x0F`) | `6` | `kor` | 韩语（`dt41_kor_all.cpk`） |

> **2026-12-13 补充（运行中的游戏和两份存档只读核对）：** 存在 `S + 0x13028` 里的是上表的「内部 `lang_id`」那一列（本机读到 `22`、`23`，游戏加载的是 `can` 的解说资源时值是 `23`），第一列 `0..15` 是菜单里的行号。另外 `S` 的入口以 [system-save-protocol.md](system-save-protocol.md) §2.1 的 `*(*(base + 0x3705E10) + 0x50)` 为准（`base + 0x370F070` 在本机读到的是 `0`）；`base + 0x3704DE0` 处读到的也不是语言字符串。详见 system-save-protocol.md §4.4 的补充。

### 1.3 关键特性：原声解说静音（`OptVol_Commentary = 0`）不会停用后台解说引擎

对外接解说而言，最核心的工程前提是：**能否在彻底关闭游戏原声解说的同时，保留观众欢呼/草皮踢球声，并让游戏内置解说决策树继续为我们产出精准事件与台词信号？**

反汇编 `sound::app::Match::InitSubsystems`（RVA `0x143B6B0..0x143B814`）与模式判定函数 `0x143C3F0..0x143C474` 证实答案是 **完全可以**：

- `0x143B7A4` 调用 `IsCommentaryEnabledForMode`（RVA `0x143C470`），该函数仅读取 `[Match + 0x1E]` 布尔位；此标志位在 `0x143C3F0` 中**仅当比赛模式为自由训练/技巧训练（`*(M + 0x400)` / `*(M + 0x3B0)`）时才置 `0`**，在友谊赛、杯赛、大师联赛、一球成名及联机对战中恒为 `1`。
- 菜单「系统设定 → 音量设定 → 实况解说」（内存 `S + 0x1301C`，取值 `0..15`）仅映射为 CRI AtomEx 全局 AISAC / DSP 总线推子参数 `OptVol_Commentary`（参数表 RVA `0x34F94D0` / `0x34FA2F8`）。

> [!IMPORTANT]
> 将游戏内**「实况解说音量」设为 `0`**（或写入 `S + 0x1301C = 0` 后在音量菜单确认）时：
> 1. 原生解说人声混音输出增益为 `0.0`（完全静音），但**观众助威声、裁判哨声、触球音效与球场现场广播（`SA_*`）100% 正常发声**；
> 2. `sound::app::ai::Commentary` 决策树、射门弹道预判、动态球员/球队呼名拼接、紧急打断仲裁、3 通道语音端口调度器（`base + 0x37F10B0`）以及底层语音槽位 `CriAtomExCueInfo`（`base + 0x37F1850`）**全部照常运行并更新内存中的 `CueName`**。外接解说进程无需自行从零推导越位/犯规/物理弹道，即可直接消费原版引擎的成熟判定结果。

---

## 2. 解说触发与播音五级全链路架构

```mermaid
flowchart TD
    subgraph S1["Stage 1: 比赛物理/规则引擎 & 声音事件中枢"]
        M["比赛核心单例 M = *(base + 0x36F3DC8)<br/>时钟/阶段 *(M+0x270) | 球权触球 *(M+0x1F8) | 球队 *(M+0x2AD0)"]
        H["比赛声音中枢 H = *(base + 0x3700A08)<br/>参数黑板 +0x30..+0xE0 | 11通道事件总线 +0xF8"]
        M -->|"RVA 0x1454610 / 0x1454690<br/>BALL_TOUCH / SHOOT / FOUL / KICKOFF..."| H
    end

    subgraph S2["Stage 2: 比赛声音主控 sound::app::Match"]
        MA["sound::app::Match (ExecMain + 0x4E8)<br/>+0x28 Commentary* | +0x38 CrowdNoise* | +0x40 PAannouncement*"]
        H --> MA
    end

    subgraph S3["Stage 3: 解说 AI 决策树 sound::app::ai::Commentary (0x3F0B)"]
        DT["EvalTreeRoot (RVA 0x144ABE0)<br/>实时树 RC_ROOT (+0x228) / 回放树 RC_REPLAY_ROOT (+0x22C)<br/>170+ Check* 谓词（含射门未进线前弹道预判）"]
        CN["动态呼名解析 (RVA 0x1470C50 -> 0x144E090 / 0x144E190)<br/>%s_%s_%s%06d_%02d 拼接 6 位球员/球队 ID"]
        ARB["叠音与打断仲裁 (RVA 0x143DAB0)<br/>Kaburi / JiPortNokori / TaPortNokori / ForceClear"]
        Q["待播短语环形队列 [Commentary + 0x390] (步长 0x20B)<br/>+ 近期 3 条防重历史 [Commentary + 0x32C]"]
        MA -->|"每帧 StepFrame (RVA 0x143D150)"| DT
        DT --> CN --> ARB --> Q
    end

    subgraph S4["Stage 4: 3 通道语音端口调度器 KS::VoicePortGroup"]
        VP["*(base + 0x37F10B0) (3 × 0x108B)<br/>PortGroup[0] = 解说 (Speaker[0]=A1 主解说, Speaker[1]=B1 嘉宾)<br/>PortGroup[1] = 球场广播 SA_* | PortGroup[2] = 领唱"]
        Q -->|"PlayVoicePort (RVA 0x148A000)"| VP
        ARB -.->|"ForceClear 100ms 强行切断<br/>StopVoicePort(0, 0, 100) (RVA 0x148A3A0)"| VP
    end

    subgraph S5["Stage 5: CRI AtomEx 活跃语音槽位池"]
        SL["*(base + 0x37F1850) (capacity × 0xB78B)<br/>内嵌 KS::CAdx2CueWrap (+0x18) 与 CriAtomExCueInfo (+0x88)<br/>*(const char**)(slot + 0x90) = 精确 CueName<br/>*(i64*)(slot + 0xA0) = 语音毫秒时长 length_ms"]
        VP -->|"criAtomExPlayer_Start"| SL
    end
```

### 2.1 Stage 1：比赛引擎遥测源与 11 通道事件总线

比赛进行期间（进入球场加载后创建，退回主菜单销毁置 `0`），存在两个核心全局单例：

1. **比赛主引擎单例 `M = *(u64*)(base + 0x36F3DC8)`**
   - `M + 0x180`：场上 22 名球员的本地手柄/玩家操控分配区（详见 [settings-protocol.md](settings-protocol.md)）。
   - `*(u64*)(M + 0x1F8)`：球体物理、当前控球方与最近触球球员追踪器（`+0x1A4`、`+0x248`）。
   - `*(u64*)(M + 0x270)`：比赛进程与帧时钟对象：
     - `+0x1168`（`u32`）：比赛大阶段（入场、上下半场、加时、点球、终场）；
     - `+0x116C`（`u32`）：活球（In-Play）/ 死球（定位球准备、界外球、庆祝、回放）状态；
     - `+0x1198`（`u32`）：比赛逻辑帧递增计数器（`sound::app::Match` 在 `[Match + 0x80]` 缓存上一帧值，仅当该值推进时才步进解说决策树）。
   - `*(u64*)(M + 0x2AD0)`：本场赛事属性、主客队 ID（`+0x490`、`+0x494`）、球场与宿敌德比元数据。
2. **比赛声音参数与事件中枢 `H = *(u64*)(base + 0x3700A08)`**（大小 `0x198` 字节，创建点 RVA `0x144C940`，访问器 RVA `0x144CA00`）
   - `H + 0x00 .. 0x2F`：线程同步临界区锁。
   - `H + 0x30`、`+0x48`、`+0x58`、`+0x68`、`+0x78`、`+0x88`、`+0xE0`：比赛实时态势黑板（记录 `ChanceLevel` 进攻威胁等级、`ExciteReaction` 场面火热程度、`ShootVariousData` 射门参数、`PassSituation` 传球态势、`OffenceRecordVariousData` 进攻履历及 `SetTargetMessageBoard` 当前解说焦点目标球员/球队）。
   - **`H + 0xF8`（大小 `0x70` 字节，访问器 RVA `0x144CA30`，初始化 RVA `0x1454340`）：11 通道瞬态事件总线**
     - `H + 0xF8 + 0x08 + ch * 8`（`ch = 0..10`）：11 个独立事件槽，由比赛逻辑在触球、开球、攻防转换、射门结束、犯规吹罚、点球决断等瞬间调用 `EventBus::PostEvent1`（RVA `0x1454610`，共 36 处调用点，集中于 RVA `0x147B900..0x147CE60`）与 `EventBus::PostEvent2`（RVA `0x1454690`）写入；
     - `H + 0xF8 + 0x60`：过场/序列事件槽，由 `EventBus::PostSequenceEvent`（RVA `0x14546F0`）写入；
     - 事件枚举涵盖：`BALL_TOUCH`、`KICKOFF_START`、`KEEP_TEAM_CHANGE`、`INPLAY`、`RESTART`、`THROW_IN`、`SHOOT_END`、`FOUL_RESTART_END`、`PK_ACTION_DECIDE`、`REPLAY_END`、`DEMO_END`、`GAME_END`、`EXCITE_CHANGE` 等。

### 2.2 Stage 2：`sound::app::Match` 每帧驱动

比赛任务初始化函数 `0x0419250`（由 `0x1FE8D9C` 调用）创建 `sound::app::core::ExecMain`（`0x500` 字节，vtable RVA `0x2961408`）并挂载于 `[MatchTask + 0x7A8]`，其中 `[ExecMain + 0x4E8]` 指向 `sound::app::Match`（`0x88` 字节，vtable RVA `0x294C270`）：

| `Match` 偏移 | 类型 | 字段含义 |
| --- | --- | --- |
| `+0x0C` | `u32` | 子系统加载状态机（`0→1→2→3→4`） |
| `+0x10` | `0x18B` | 语言与模式启用开关块（`+0x1E` = 解说启用位，`+0x1F` = 草皮音效启用位，`+0x20` = 球场广播启用位） |
| **`+0x28`** | **`Commentary*`** | **实况解说 AI 实例指针（`sound::app::ai::Commentary`，`0x3F0` 字节）** |
| `+0x30` | `PitchSound*` | 场上踢球/滑铲/门柱碰撞音效 AI（`0x230` 字节） |
| `+0x38` | `CrowdNoise*` | 看台观众欢呼/嘘声/叹息动态混音 AI（`0x230` 字节） |
| `+0x40` | `PAannouncement*` | 球场现场广播员 AI（`0x240` 字节，驱动 `SA_*` 播报） |
| `+0x48` | `Sequence*` | 入场式/颁奖等过场序列声音 AI（`0x3D8` 字节） |
| `+0x50` | `Chant*` | 主客队球迷助威歌声 AI（`0x238` 字节） |
| `+0x80` | `u32` | 上次已处理的比赛逻辑帧号（对比 `[*(M+0x270) + 0x1198]`） |

每帧 `0x143B4E1` 调用 `Commentary::StepFrame(Commentary* this, ..., bool is_replay)`（RVA `0x143D150`）：当处于正常比赛画面时传入 `is_replay = 0`，评估实时决策树 `RC_ROOT`（`[Commentary + 0x228]`）；当切入进球/精彩扑救慢镜回放时传入 `is_replay = 1`，无缝切换至回放复盘决策树 `RC_REPLAY_ROOT`（`[Commentary + 0x22C]`）。

### 2.3 Stage 3：决策树求值、射门弹道预判、100ms 紧急打断与待播队列

`sound::app::ai::Commentary`（继承自 `sound::app::ai_selector::Base`，基类大小 `0x228` 字节，vtable RVA `0x294FF70`）在每帧 `StepFrame`（RVA `0x143D150..0x143DC90`）按以下四步决策：

1. **决策树求值（`ai_selector::EvalTreeRoot`，RVA `0x144ABE0` → `0x144AD90`）**
   - 自根节点向下遍历 `rc_config.bin` 中的条件分支，调用 `sound::app::ai_selector::SysFuncs`（vtable RVA `0x2952B98`）注册的 **170 余个 `Check*` 条件谓词**，并结合权重属性（`Priority`、`Wait`、`Group`、`Random`）选出叶子节点：

| 谓词类别 | 代表性内置 `Check*` 函数名（提取自 `.rdata` `0x2954000..0x2958F00`） | 关键触发特征 |
| --- | --- | --- |
| **射门与弹道预判** | `CheckFutureShootSuccess`、`CheckFutureShootFailed`、`CheckShootCourse`、`CheckShootDistance`、`CheckShootTouch`、`CheckShootResult`、`CheckLoopShoot` | **预判机制**：球刚离开脚面时，引擎已根据物理弹道预判该球“必进”或“必偏/被扑”，因此球尚在空中飞行时即可触发高亢射门呐喊与呼名 |
| **传控与突破** | `CheckPassKind`、`CheckPassSituation`、`CheckThroughPass`、`CheckCrossKind`、`CheckDribbleBreak`、`CheckBallTouchKind`、`CheckKeepTeam` | 区分普通倒脚、致命直塞、下底传中、过人突破与球权易手 |
| **进攻威胁度** | `CheckChanceLevelInfo`、`CheckExciteReactionInfo`、`CheckArea`、`CheckvitalArea`、`CheckCounterAttack`、`CheckOneOnOneGK` | 根据球所在区域与防守空当实时抬升语调等级（平调 → 紧迫 → 嘶吼） |
| **进球与比分上下文** | `CheckScores`、`CheckScoreDiff`、`CheckGoalKind`、`CheckHatTrick`、`CheckComeBack`、`CheckLateGoal`、`CheckOwnGoal` | 识别首开纪录、梅开二度、帽子戏法、让二追三、伤停补时绝杀与乌龙球 |
| **犯规、定位球与赛制** | `CheckFoulKind`、`CheckCardKind`、`CheckOffside`、`CheckPkSituation`、`CheckMatchMeaning`、`CheckDerby`、`CheckLeagueRank` | 识别战术犯规、红黄牌、越位毫厘之间、德比死敌、争冠/保级关键战 |

2. **动态呼名替换与存在性校验（RVA `0x1470C50`）**
   - 若命中节点带动态呼名占位符（球员呼名或球队呼名），引擎读取焦点球员/球队的 6 位数字 ID，按 `0x144E090` / `0x144E190` 格式化出目标 `CueName`，再调用 `0x1480B30` 检查当前语言 `.acb` 中是否存在该录音且未被 `ng_list.xml` 禁用；若该球员无专属呼名录音，则自动降级为不带姓名的通用解说句式。

3. **叠音控制与 `100 ms` 紧急打断仲裁（RVA `0x143DAB0..0x143DC82`）**
   - 选出新台词后，引擎依据节点配置的 4 个仲裁属性检查当前是否有人正在说话：
     - `Kaburi`：叠音许可策略；
     - `JiPortNokori`：同一解说员（如 `A1` 接 `A1`）当前句子剩余时长低于多少毫秒时允许入队衔接；
     - `TaPortNokori`：搭档解说员（如 `B1` 嘉宾点评后接 `A1` 主解说）剩余时长阈值；
     - `ForceClear`：**高优先级强行打断标志**。当主/副解说正在播报低优先级背景闲聊，而场上突然发生禁区射门、单刀、进球或严重犯规时，`ForceClear` 置位，`0x143DC3D` 立即执行：
       1. 调用 **`StopVoicePort(port_group = 0, mode = 0, fade_ms = 100)`（RVA `0x148A3A0`）**，在 `100 ms` 内快速淡出切断当前正在播放的解说语音；
       2. 调用 `CommentaryQueue::Clear`（RVA `0x14432F0`），清空 `[Commentary + 0x390]` 中尚未播出的排队后续句。

4. **近期防重历史与待播环形队列入队**
   - `[Commentary + 0x32C]`（`3 × 0x18 = 0x48` 字节，写入函数 RVA `0x1443200`）：记录最近刚播报过的 3 组台词/呼名摘要，防止短时间内重复同一句台词或反复连喊同一名控球球员。
   - **`[Commentary + 0x390]`（待播短语 FIFO 环形缓冲区，操作函数 RVA `0x1443310..0x14436AD`）**：容量为 2 的幂，单条元素固定 **`0x20` 字节**。一段完整的解说（例如：`A1` 喊球员名 → 停顿 150ms → `A1` 评述射门 → 停顿 300ms → `B1` 嘉宾补充点评）会被拆成多条 `0x20` 字节指令依次压入该队列：

| 队列元素偏移 | 类型 | 字段含义 |
| --- | --- | --- |
| `+0x00` | `const char*` | 待播放的 ASCII `CueName`（特殊值 `"SILENT"` 表示纯静音停顿占位符） |
| `+0x08` | `u8` | 特殊语音标记 `is_vp_sm` |
| `+0x0C` | `u32` | 说话人子端口 `speaker_subport`：**`0` = 主解说 `A1`**（如王涛），**`1` = 嘉宾评论员 `B1`**（如苗锟） |
| `+0x10` | `u32` | `front_wait_ms`：本句开播前的前置气口等待毫秒数 |
| `+0x14` | `u32` | `ji_wait_ms`：同说话人连续接话间隔毫秒数 |
| `+0x18` | `u32` | `ta_wait_ms`：主副解说轮换接话间隔毫秒数 |
| `+0x1C` | `u32` | `conv_mode`：对话串联模式标记 |

### 2.4 Stage 4：3 通道语音端口调度器 `KS::VoicePortGroup`（静态入口 `base + 0x37F10B0`）

`Commentary` 出队后调用 `PlayVoicePort(port_group = 0, ...)`（RVA `0x148A000` → `0x1B75BE0`），将语音交给独立于普通球场音效之外的 **3 通道人声端口调度器**。该调度器在游戏启动时即完成初始化（无需等进比赛），实机进程（`PID 21184`）已核实全部静态地址：

- **初始化完成标志**：`*(u8*)(base + 0x3700C80)`（`1` = 已就绪）
- **通道组数组起止指针**：`begin = *(u64*)(base + 0x37F10B0)`，`end = *(u64*)(base + 0x37F10B8)`
- **通道组数量与步长**：固定 `(end - begin) / 0x108 == 3` 组，每组大小 **`0x108` 字节**：
  - **`PortGroup[0]`（`begin + 0x000`）**：**实况解说专用组**（含 4 个 `SubportSpeaker`，其中 `Speaker[0]` = 主解说 `A1`，`Speaker[1]` = 嘉宾 `B1`）；
  - **`PortGroup[1]`（`begin + 0x108`）**：**球场现场广播组**（含 2 个 `SubportSpeaker`，播报 `SA_*` 进球球员/换人号码/伤停补时）；
  - **`PortGroup[2]`（`begin + 0x210`）**：**特殊看台呼喊组**（含 2 个 `SubportSpeaker`）。

**`KS::VoicePortGroup`（单组 `0x108` 字节）与 `SubportSpeaker`（单说话人 `0x148` 字节）内存布局**：

| 层级与偏移 | 类型 | 字段含义 |
| --- | --- | --- |
| **`PortGroup + 0x00`** | **`u32`** | **`enqueue_count`：本通道累计入队语音总次数（每触发一句解说/呼名自增 `1`，极适合外接轮询做快速变更检测）** |
| `PortGroup + 0x08` | `0x20B` | 端口待分配请求缓冲队列 |
| **`PortGroup + 0x48`** | **`u64`** | **`speakers_begin`：`SubportSpeaker` 数组首地址（步长 `0x148` 字节）** |
| `PortGroup + 0x50` | `u64` | `speakers_end`：`SubportSpeaker` 数组尾地址（解说组 `(end - begin) / 0x148 == 4`） |
| `PortGroup + 0xB8` | `0x30B` | 端口内部互斥锁对象 |
| `Speaker + 0x08` | `i16` | 当前活跃内部槽索引（空闲时为 `-1`） |
| **`Speaker + 0x10`** | **`u32`** | **说话人状态：`0` = 空闲（Idle），`1` = 正在播音（Speaking），`2` = 气口等待中（Pending）** |
| **`Speaker + 0x14`** | **`u32`** | **`speak_ms`：当前正在播报句子的已持续毫秒数（空闲时归 `0`）** |
| **`Speaker + 0x18`** | **`u32`** | **`silence_ms`：距离该解说员上一句说完已静默的毫秒数（说话时归 `0`，外接 AI 解说可直接用此值判断“冷场插话时机”）** |
| **`Speaker + 0x118`** | **`u64`** | **`voice_handle`：当前正在发声的底层 `KS` 语音句柄（低 16 位 `handle & 0xFFFF` 即下方 Stage 5 槽位池的 `slot_index`；被 `ForceClear` 打断时立即清 `0`）** |

### 2.5 Stage 5：底层 CRI AtomEx 活跃语音槽位池（静态入口 `base + 0x37F1850`）

所有通过 CRI AtomEx 播放的声音最终都在全局语音槽位池中分配一个槽位（分配器 RVA `0x1B8122C`，信息填充 `CAdx2CueWrap::SetPlayInfo` RVA `0x1B88FD0`）。**这组全局静态地址完全不依赖任何比赛对象指针链，在游戏任意时刻均可直接通过 `ReadProcessMemory` 只读扫描**：

- **全局声音分配递增流水号**：`*(u32*)(base + 0x37F1844)`（每次新播任意音频自增 `1`）
- **语音槽位数组首地址**：`slots = *(u64*)(base + 0x37F1850)`，单槽固定步长 **`0xB78` 字节**（`2,936` 字节）
- **当前槽位池总容量**：`capacity = *(u16*)(base + 0x37F18E8)`（主菜单实测为 `32`，进入比赛后扩展）
- **活跃槽位单向链表头**：`active_head = *(i16*)(base + 0x37F18E0)`（`-1` 表示当前无活跃声音；链表节点数组 `nodes = *(u64*)(base + 0x37F18F0)`，步长 `0x10` 字节，`*(i16*)(nodes + idx * 0x10 + 0x02)` 为下一个活跃 `slot_idx`，`*(u64*)(nodes + idx * 0x10 + 0x08)` 为该槽当前 `voice_handle`）
- **已加载 `.acb` 双向循环链表**：哨兵头指针 `head = *(u64*)(base + 0x37F1820)`，节点数 `*(u64*)(base + 0x37F1828)`。遍历 `node = *(u64*)head` 直至 `node == head`：
  - `*(u64*)(node + 0x10)`：内存中的 `@UTF` `.acb` 原始数据首地址；
  - `*(u64*)(node + 0x18)`：`CriAtomExAcbHn` 句柄；
  - **`*(u16*)(node + 0x28)`**：**ACB 分组掩码（解说语音库掩码恒为 `0x0001`，菜单/通用音效为 `0xFFF8` / `0xFFF9`）**；
  - `*(u16*)(node + 0x2E)`：`acb_slot_id`（与下方槽位中的 `slot + 0x670` 一一对应）。

**单个语音槽 `slot = slots + idx * 0xB78` 关键字段偏移表（已由 `PID 21184` 实机核实）**：

| `slot` 相对偏移 | `CAdx2CueWrap` 偏移 | 类型 | 字段含义 |
| --- | --- | --- | --- |
| `+0x00C` | — | `u32` | 槽位分配状态（`0` = 已释放/历史残留，`1` / `3` = 活跃占用中） |
| `+0x018` | `+0x000` | `u64` | 内嵌 `KS::CAdx2CueWrap` 对象起始（vtable `base + 0x2ACE450`） |
| `+0x038` | `+0x020` | `u64` | `CriAtomExPlayerHn` 播放器句柄 |
| **`+0x040`** | `+0x028` | **`u32`** | **CRI `playback_id`（每次新触发播放生成唯一非 `-1` ID，用于精确去重）** |
| **`+0x060`** | `+0x048` | **`u32`** | **`CriAtomExPlayerStatus`：`0` = Stop，`1` = Prep（准备中），`2` = Playing（正在发声），`3` = PlayEnd（自然结束或被打断），`4` = Error** |
| **`+0x068`** | `+0x050` | **`i64`** | **`elapsed_ms`：当前音频已播放毫秒进度** |
| **`+0x088`** | `+0x070` | **`i32`** | **内嵌 `CriAtomExCueInfo.id`（音频在所属 `.acb` 内的 `CueId`）** |
| `+0x08C` | `+0x074` | `u32` | `CriAtomExCueInfo.type` |
| **`+0x090`** | **`+0x078`** | **`const char*`** | **`CriAtomExCueInfo.name`：指向当前播放音频 ASCII `CueName` 字符串的指针（直指内存 `.acb` 常量串，再次 `ReadProcessMemory` 读取 64 字节即可拿到完整台词名）** |
| **`+0x0A0`** | **`+0x088`** | **`i64`** | **`CriAtomExCueInfo.length`：该条原声台词的精确总时长（单位：毫秒 `ms`）** |
| `+0x13C` | `+0x124` | `u32` | 内部状态步进 `E_WRAP_STEP`（`1` = 已设信息，`4` = 播放中，`6` = 已收尾） |
| `+0x614` | `+0x5FC` | `u32` | 请求播放的 `cue_id` |
| **`+0x670`** | **`+0x658`** | **`u16`** | **所属语音库 `acb_slot_id`（空闲未初始化槽为 `0xFFFF`）** |

---

## 3. `CueName` 命名规范与球员/球队动态呼名编码表

外接解说拦截到 `CueName` 后，无需解析音频波形，仅凭字符串本身就能直接解码出**说话人、战术情景、情绪烈度以及 6 位球员/球队 ID**。

### 3.1 说话人角色前缀

- **`A1_...`**（或带语言头 `<LANG>_A1_...`）：主解说员（Play-by-Play Commentator，普通话为王涛），负责实时播报场上动作、呼喊球员名与进球呐喊。
- **`B1_...`**（或 `<LANG>_B1_...`）：嘉宾评论员（Color Analyst，普通话为苗锟），负责战术复盘、球员表现点评、半场/回放分析。
- **`A1B1_...`**：主副解说双人互动对白。
- **`SA_...`**：球场现场广播员（Stadium Announcer，运行于 `PortGroup[1]`），例如 `SA_C_NMB01..99`（球衣号码）、`SA_ENT_01C_01`（入场广播）、`SA_TGG`（主队进球广播）。

### 3.2 球员动态呼名拼接规则（RVA `0x144E090`）与 30 项动作/情绪前缀表

当解说需要点出球员名字时，函数 `0x144E090` 查表 `base + 0x34F6D80`（共 30 项，索引 `0x00..0x1D`），按索引区间选用以下三种 `snprintf` 模板之一生成 `CueName`：

- 索引 `0x04..0x17` 及 `0x1A..0x1B`（主流带多变体语气的呼名）：**`%s_%s_%s%06d_%02d`**（RVA `0x2951838`）
  - 示例：`MAN_A1_PST_P004522_01` / `MAN_A1_PGG_P002111_02`（其中 `%06d` 为 **6 位 PES 标准球员 ID**，末尾 `_%02d` 为同一语气的第 `01..N` 条录音变体）
- 索引 `0x00..0x03` 及 `0x18..0x19`（基础无变体编号呼名）：**`%s_%s_%s%06d`**（RVA `0x2951850`）
- 索引 `0x1C..0x1D`（球场广播员呼名）：**`%s_%s%06d`**（RVA `0x2951860`）

**完整 30 项球员呼名前缀表（`base + 0x34F6D80`）**：

| 索引 | 前缀标识 | 说话人 | 触发语境与情绪烈度说明（供外接解说语义映射） |
| --- | --- | --- | --- |
| `0x00` | `A1_P0` | 主解说 | 普通平调点名（后场/中场常规控球、接球） |
| `0x01` | `A1_P1` | 主解说 | 中等语调点名（前场推进、攻入三十米区域） |
| `0x02` | `A1_P3` | 主解说 | 高亢激昂呐喊点名（禁区内获球、绝佳机会！） |
| `0x03` | `A1_P0A` | 主解说 | 句尾衔接型平调点名 |
| `0x04` | `A1_PCR` | 主解说 | **边路传中（Cross）**瞬间点名 |
| `0x05` | `A1_PDB` | 主解说 | **盘带突破（Dribble）**过人点名 |
| **`0x06`** | **`A1_PGG`** | **主解说** | **进球狂吼（Goal!）球员姓名呐喊** |
| **`0x07`** | **`A1_PGK`** | **主解说** | **门将神勇扑救（Goalkeeper Save）**点名 |
| `0x08` | `A1_PIA` | 主解说 | 赛前/首发关键球员介绍点名 A |
| `0x09` | `A1_PIB` | 主解说 | 赛前/焦点球星介绍点名 B |
| `0x0A` | `A1_PP0` | 主解说 | 常规传球（Pass 0）点名 |
| `0x0B` | `A1_PP1` | 主解说 | 威胁进攻传球（Pass 1）点名 |
| `0x0C` | `A1_PP2` | 主解说 | 致命直塞 / 撕裂防线妙传（Pass 2）点名 |
| `0x0D`..`0x10` | `A1_PPA`..`A1_PPD` | 主解说 | 特定固定句式嵌入点名（A / B / C / D 槽位） |
| `0x11` | `A1_PRC` | 主解说 | 关键位置接球 / 停球（Receive）点名 |
| `0x12` | `A1_POB` | 主解说 | 无球跑位 / 出界球权归属（Off-ball / Out-of-bounds）点名 |
| **`0x13`** | **`A1_PSG`** | **主解说** | **破门得分后总结确认进球者（Scoring Goal）**点名 |
| **`0x14`** | **`A1_PST`** | **主解说** | **起脚射门瞬间（Shoot!）高声急促呼名** |
| `0x15`..`0x16` | `A1_PZA`、`A1_PZB` | 主解说 | 特殊感叹/转折句式点名变体 |
| **`0x17`** | **`A1_PNG`** | **主解说** | **射门偏出 / 错失良机（No Good）惋惜叹息点名** |
| `0x18`..`0x19` | `B1_P0`、`B1_P0A` | 嘉宾 | 嘉宾平调提及球员名 |
| `0x1A` | `B1_PMA` | 嘉宾 | 嘉宾重点夸赞 / 战术点评（Match Analyst）点名 |
| `0x1B` | `A1B1_PMB` | 双人 | 主解说与嘉宾对话互动点名 |
| `0x1C`..`0x1D` | `SA_PP1`、`SA_PP3` | 现场广播 | 球场 PA 广播员播报进球者 / 换人球员姓名 |

### 3.3 球队动态呼名拼接规则（RVA `0x144E190`）与 35 项前缀表

球队呼名由 `0x144E190` 查表 `base + 0x34F6C60`（索引 `0x00..0x22`）生成，其中球队 ID 同样格式化为 `%06d`（6 位 PES 球队 ID）或区域代码 `%04d`：

| 索引区间 | 前缀标识 | 触发语境说明 |
| --- | --- | --- |
| `0x00`..`0x01` | `A1_V1`、`A1_V2` | 赛前报幕对阵双方（主队 VS 客队：`V1` 主队、`V2` 客队） |
| `0x02`..`0x0A` | `A1_T0`..`A1_T6`、`A1_T0A` | 主解说不同语调与句法位置的球队点名 |
| `0x0B`..`0x0E` | `A1_TBL`、`A1_TCK`、`A1_TCT`、`A1_TFK` | 控球权（Ball）、**角球（Corner Kick）**、反击（Counter）、**任意球（Free Kick）**归属球队播报 |
| `0x0F`..`0x12` | `A1_TVZ`、`A1_TUN`、`A1_TMC`、`A1_TKO` | 球队统称/昵称（Uniform/Nickname）、赛事晋级、**开球（Kick Off）**球队播报 |
| **`0x13`..`0x17`** | **`A1_TGA`、`A1_TGB`、`A1_TGC`、`A1_TGE`、`A1_TGG`** | **某队破门得分、领先、扳平、扩大比分时的进球方球队播报** |
| `0x18`..`0x1B` | `A1_TNA`、`A1_TNC`、`A1_TUF`、`A1_TUG` | 无进球僵局、错失机会、球衣颜色代称等语境 |
| `0x1C`..`0x1D` | `B1_T0`、`B1_T0A` | 嘉宾点评提及球队名 |
| `0x1E`..`0x22` | `SA_V1`、`SA_V2`、`SA_TLU`、`SA_TGG`、`SA_TSU` | 球场现场广播播报对阵、首发阵容（Line-Up）、进球方（Goal）、换人方（Substitution） |

---

## 4. 外接解说（External Commentary）三种接入方案与实战指南

### 4.1 三种技术路线对比

| 维度 | 方案 A：零注入 `ReadProcessMemory` 寄生轮询（推荐） | 方案 B：混合增强（方案 A + 比赛实时状态/玩家名融合） | 方案 C：进程内 Hook / Sider 插件直连 |
| --- | --- | --- | --- |
| **是否需要注入 DLL** | **不需要**（纯外部独立进程只读内存，与本工程架构一致） | **不需要**（同为纯外部 `ReadProcessMemory`） | 需要（x64 Inline Hook 或 Sider Lua/C 模块） |
| **原声解说消音方式** | 游戏内设「实况解说音量 = `0`」（`S + 0x1301C = 0`） | 游戏内设「实况解说音量 = `0`」 | Hook `PlayVoicePort` (`0x148A000`) 当 `ecx == 0` 时直接拦截返回，无需改音量 |
| **触发与预判质量** | **极高**（100% 继承原版 `rc_config.bin` 的 170+ 条件与射门空中弹道预判） | **最高**（既有原版精准时机与预判，又掌握比分、时间与真人操控者名字） | **极高**（零轮询间隔，函数调用同帧投递） |
| **事件捕获延迟** | `5 ~ 10 ms`（远低于人耳可感知的 `50 ms` 阈值） | `5 ~ 10 ms` | `< 1 ms` |
| **最适外接形态** | 替换自定义名嘴语音包、方言语音包、角色定制语音切片 | **接入本地/云端 LLM + 流式低延迟 TTS 实时生成个性化解说** | 对原声做逐句选择性放行 + 部分特定球员/事件外接替换 |

---

### 4.2 方案 A & B 实战落地指南（零注入外部进程方案）

#### 第一步：静音原声解说
在游戏菜单将「系统设定 → 音量设定 → 实况解说」调至 `0`（对应 `S + 0x1301C = 0`）。如第 1.3 节所证，此时球场环境声完整保留，而后台 `PortGroup[0]` 与 `KS` 语音槽位池照常更新每一句解说的 `CueName`。

#### 第二步：双层固定全局指针 `5 ~ 10 ms` 高效轮询协议
外接程序只需打开 `PES2021.exe` 的只读句柄（`PROCESS_QUERY_INFORMATION | PROCESS_VM_READ = 0x0410`），无需写入任何游戏内存：

1. **轻量级心跳与打断检测（读取 `PortGroup[0]`，仅需 2 次 `ReadProcessMemory`）**
   - 读取 `vp_begin = *(u64*)(base + 0x37F10B0)`（即为 `PortGroup[0]` 解说组首地址）。
   - 读取 `enqueue_count = *(u32*)(vp_begin + 0x00)` 与 `speakers_ptr = *(u64*)(vp_begin + 0x48)`。
   - 读取 `A1`（`speakers_ptr + 0x000`）与 `B1`（`speakers_ptr + 0x148`）各自的：
     - `state`（`+0x10`）、`speak_ms`（`+0x14`）、`silence_ms`（`+0x18`）、`voice_handle`（`+0x118`）。
   - **捕获 `100 ms` 紧急打断信号**：若上一轮 `Speaker[0]` 正在播报某条长句（预期时长 `length_ms = 3500 ms`，已播 `speak_ms = 800 ms`），而本轮 `voice_handle` 突然变为 `0`（或新 `voice_handle` 替换了旧句柄），说明场上突发了射门/进球触发 `ForceClear`——**外接解说播放器应立即在 `100 ms` 内淡出打断当前外部音频，无缝切入新激动台词！**
   - **利用 `silence_ms` 填充 AI 自由闲聊**：当 `Speaker[0].silence_ms > 4500` 且 `Speaker[1].silence_ms > 4500`（场上连续 4.5 秒处于中后场平稳倒脚、原版解说留白）时，外接 LLM 解说可安全插入一段战术点评或玩家调侃；一旦原版 `enqueue_count` 跳变，立即让路给实时动作解说。

2. **精确提取当前台词 `CueName` 与时长（直接由 `voice_handle` 定位槽位，O(1) 零全表扫描！）**
   - 当检测到 `Speaker[sp].voice_handle`（`sp = 0` 为主解说 `A1`，`sp = 1` 为嘉宾 `B1`）变为一个新的非零值 `vh` 时：
     - 取低 16 位直接得到槽位下标：`slot_idx = vh & 0xFFFF`；
     - 计算槽位地址：`slot = *(u64*)(base + 0x37F1850) + slot_idx * 0xB78`；
     - 读取 `playback_id = *(u32*)(slot + 0x40)`、`name_ptr = *(u64*)(slot + 0x90)`、`length_ms = *(i64*)(slot + 0xA0)`；
     - 从 `name_ptr` 读取以 `\0` 结尾的 ASCII 字符串，即得精确 `CueName`！
   - 若同时还想监听球场广播（`SA_*`），对 `PortGroup[1]`（`vp_begin + 0x108`）的 `Speaker[0..1]` 执行完全相同的 `vh & 0xFFFF` O(1) 取槽即可。

#### 第三步：（方案 B 进阶）联动本工程「真人玩家个人数据名称」实现专属解说
结合本工程已完整打通的两项能力：
1. [settings-protocol.md](settings-protocol.md) 中的 `*(u64*)(base + 0x36F3DC8) + 0x180`（场上 22 名球员当前由哪个本地手柄槽位控制）；
2. [system-save-protocol.md](system-save-protocol.md) 中的 `S + 0x132F0`（32 套玩家个人数据槽位名称，如 `阿杰`、`小林`）。

当外接解说监听到 `CueName` 为 `MAN_A1_PST_P004522_01`（`A1_PST` = 起脚射门呼名，球员 ID = `4522`），同时查出当前操控该射门球员的手柄挂载的是个人数据 **`小林`** 时，外接 TTS / 预录语音包不仅能喊出球星名字，还能实时喊出**“小林禁区外拔脚怒射！”**或**“阿杰直塞找到小林——球进啦！”**。

---

### 4.3 零注入只读外接解说监听器参考实现（Python）

以下脚本仅使用 Windows 标准 `ReadProcessMemory` 只读权限（零内存写入、零注入），以 `8 ms` 周期监听 `PortGroup[0]`（主解说 `A1` + 嘉宾 `B1`）与 `PortGroup[1]`（球场广播 `SA`），实时解析输出触发的 `CueName`、说话人角色、原声毫秒时长、动态球员/球队 6 位 ID、动作情绪语义标签及紧急打断事件：

```python
import ctypes
import ctypes.wintypes as wt
import re
import struct
import time

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
TH32CS_SNAPPROCESS = 0x00000002
TH32CS_SNAPMODULE = 0x00000008
TH32CS_SNAPMODULE32 = 0x00000010

# PES2021.exe (1.1.0.0) 静态 RVA
RVA_VOICEPORT_INIT = 0x3700C80      # u8: 3 通道语音端口调度器就绪标志
RVA_VOICEPORT_BEGIN = 0x37F10B0     # u64: KS::VoicePortGroup[3] 首地址 (stride 0x108)
RVA_VOICE_SLOTS_PTR = 0x37F1850     # u64: KS 语音槽位池首地址 (stride 0xB78)
RVA_VOICE_SLOTS_CAP = 0x37F18E8     # u16: 槽位池容量
RVA_MATCH_CORE_PTR = 0x36F3DC8      # u64: 比赛核心单例 (场外为 0)

CALLNAME_SEMANTICS = {
    "A1_P0": "平调控球点名", "A1_P1": "推进点名", "A1_P3": "高危机会呐喊点名",
    "A1_P0A": "句尾衔接点名", "A1_PCR": "边路传中点名", "A1_PDB": "盘带突破点名",
    "A1_PGG": "进球狂吼点名!", "A1_PGK": "门将扑救点名!", "A1_PIA": "赛前介绍A",
    "A1_PIB": "赛前介绍B", "A1_PP0": "常规传球点名", "A1_PP1": "威胁传球点名",
    "A1_PP2": "致命直塞点名!", "A1_PRC": "关键接球点名", "A1_PSG": "进球者确认点名",
    "A1_PST": "起脚射门呐喊!", "A1_PNG": "射失叹息点名", "B1_PMA": "嘉宾重点点评点名",
    "A1_TCK": "角球球队播报", "A1_TFK": "任意球球队播报", "A1_TKO": "开球球队播报",
    "A1_TGG": "进球球队呐喊!", "SA_TGG": "广播进球球队",
}

CALLNAME_RE = re.compile(
    r"^(?:(?P<lang>[A-Z]{3})_)?(?P<tag>(?:A1B1|A1|B1|SA)_[A-Z0-9]+)_(?P<kind>[PT])?(?P<id>\d{6})(?:_(?P<var>\d{2}))?$"
)

class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
        ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wt.DWORD),
        ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD),
        ("pcPriClassBase", wt.LONG), ("dwFlags", wt.DWORD), ("szExeFile", wt.WCHAR * 260),
    ]

class MODULEENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wt.DWORD), ("th32ModuleID", wt.DWORD), ("th32ProcessID", wt.DWORD),
        ("GlblcntUsage", wt.DWORD), ("ProccntUsage", wt.DWORD),
        ("modBaseAddr", ctypes.c_void_p), ("modBaseSize", wt.DWORD),
        ("hModule", wt.HMODULE), ("szModule", wt.WCHAR * 256), ("szExePath", wt.WCHAR * 260),
    ]

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

def attach_pes2021():
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    pe = PROCESSENTRY32W(dwSize=ctypes.sizeof(PROCESSENTRY32W))
    pid = None
    if k32.Process32FirstW(snap, ctypes.byref(pe)):
        while True:
            if pe.szExeFile.lower() == "pes2021.exe":
                pid = pe.th32ProcessID
                break
            if not k32.Process32NextW(snap, ctypes.byref(pe)):
                break
    k32.CloseHandle(snap)
    if not pid:
        raise RuntimeError("未检测到运行中的 PES2021.exe")

    msnap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid)
    me = MODULEENTRY32W(dwSize=ctypes.sizeof(MODULEENTRY32W))
    base = None
    if k32.Module32FirstW(msnap, ctypes.byref(me)):
        while True:
            if me.szModule.lower() == "pes2021.exe":
                base = me.modBaseAddr
                break
            if not k32.Module32NextW(msnap, ctypes.byref(me)):
                break
    k32.CloseHandle(msnap)
    hproc = k32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not hproc or not base:
        raise RuntimeError(f"OpenProcess 只读附加失败 (PID={pid})")
    return hproc, pid, base

class PesCommentaryMonitor:
    def __init__(self, hproc, base):
        self.hproc = hproc
        self.base = base
        # 记录 (group, subport) -> (last_voice_handle, last_cue_name, expected_len_ms, start_ts)
        self.active_speakers = {}

    def rpm(self, addr, size):
        if not addr:
            return None
        buf = ctypes.create_string_buffer(size)
        nread = ctypes.c_size_t(0)
        ok = k32.ReadProcessMemory(
            ctypes.c_void_p(self.hproc), ctypes.c_void_p(addr), buf, size, ctypes.byref(nread)
        )
        return buf.raw[: nread.value] if ok and nread.value == size else None

    def ru64(self, addr):
        b = self.rpm(addr, 8)
        return struct.unpack("<Q", b)[0] if b else 0

    def ru32(self, addr):
        b = self.rpm(addr, 4)
        return struct.unpack("<I", b)[0] if b else 0

    def ru16(self, addr):
        b = self.rpm(addr, 2)
        return struct.unpack("<H", b)[0] if b else 0

    def rcstr(self, addr, maxlen=96):
        b = self.rpm(addr, maxlen)
        return b.split(b"\x00", 1)[0].decode("ascii", "replace") if b else ""

    def read_slot_cue(self, voice_handle):
        slot_idx = voice_handle & 0xFFFF
        cap = self.ru16(self.base + RVA_VOICE_SLOTS_CAP)
        slots_ptr = self.ru64(self.base + RVA_VOICE_SLOTS_PTR)
        if not slots_ptr or slot_idx >= cap:
            return None
        slot = slots_ptr + slot_idx * 0xB78
        hdr = self.rpm(slot, 0xB0)
        if not hdr:
            return None
        pb_id = struct.unpack_from("<I", hdr, 0x40)[0]
        cri_status = struct.unpack_from("<I", hdr, 0x60)[0]
        cue_id = struct.unpack_from("<i", hdr, 0x88)[0]
        name_ptr = struct.unpack_from("<Q", hdr, 0x90)[0]
        length_ms = struct.unpack_from("<q", hdr, 0xA0)[0]
        cue_name = self.rcstr(name_ptr) if name_ptr else ""
        return {
            "slot_idx": slot_idx,
            "playback_id": pb_id,
            "cri_status": cri_status,
            "cue_id": cue_id,
            "cue_name": cue_name,
            "length_ms": length_ms,
        }

    def poll_once(self):
        vp_begin = self.ru64(self.base + RVA_VOICEPORT_BEGIN)
        if not vp_begin:
            return
        now = time.monotonic()
        role_names = {
            (0, 0): "主解说 A1",
            (0, 1): "嘉宾 B1",
            (1, 0): "现场广播 SA0",
            (1, 1): "现场广播 SA1",
        }
        for (group_idx, sp_idx), role_label in role_names.items():
            g_addr = vp_begin + group_idx * 0x108
            spk_begin = self.ru64(g_addr + 0x48)
            if not spk_begin:
                continue
            sp_addr = spk_begin + sp_idx * 0x148
            vh = self.ru64(sp_addr + 0x118)
            prev = self.active_speakers.get((group_idx, sp_idx))

            # 检测紧急打断（尚未播完预期时长的 75% 即被置 0 或被新句柄抢占）
            if prev and prev[0] != 0 and prev[0] != vh:
                elapsed_ms = (now - prev[3]) * 1000.0
                if prev[2] > 400 and elapsed_ms + 250 < prev[2] * 0.75:
                    print(f"[INTERRUPT 100ms] {role_label} 原台词 {prev[1]!r} 在 {elapsed_ms:.0f}/{prev[2]}ms 被高优事件打断!")

            if vh == 0:
                self.active_speakers[(group_idx, sp_idx)] = None
                continue

            if not prev or prev[0] != vh:
                info = self.read_slot_cue(vh)
                if info and info["cue_name"]:
                    cname = info["cue_name"]
                    self.active_speakers[(group_idx, sp_idx)] = (vh, cname, info["length_ms"], now)
                    extra = ""
                    m = CALLNAME_RE.match(cname)
                    if m:
                        tag = m.group("tag")
                        ent_kind = "球队" if (m.group("kind") == "T" or "_T" in tag or "_V" in tag) else "球员"
                        sem = CALLNAME_SEMANTICS.get(tag, tag)
                        extra = f" | {ent_kind}ID={int(m.group('id'))} ({sem})"
                    print(
                        f"[TRIGGER] {role_label:<10} | Cue={cname:<28} | 时长={info['length_ms']:4d}ms "
                        f"| CueId={info['cue_id']}{extra}"
                    )

if __name__ == "__main__":
    hproc, pid, base = attach_pes2021()
    print(f"已只读附加 PES2021.exe (PID={pid}, Base=0x{base:X})，开始监听解说触发事件...")
    mon = PesCommentaryMonitor(hproc, base)
    try:
        while True:
            mon.poll_once()
            time.sleep(0.008)
    except KeyboardInterrupt:
        pass
    finally:
        k32.CloseHandle(hproc)
```

---

### 4.4 方案 C：进程内零延迟 Hook 接入位点（供 DLL / Sider C 扩展使用）

若后续需要开发进程内插件（例如只拦截解说而不调低游戏内音量，甚至对特定球员呼名做选择性替换、其余台词仍放行给原版王涛语音），最干净的拦截点位于 **Stage 4 入口包装层（`0x148A000..0x148A3B0`）**，共两个函数：

1. **语音入队播放入口 `PlayVoicePort` — RVA `0x148A000`**
   - **x64 调用约定参数**：
     - `ecx`（`u32 port_group`）：`0` = 实况解说（`A1`/`B1`），`1` = 球场现场广播（`SA`），`2` = 看台领唱；
     - `edx`（`u32 speaker_subport`）：当 `ecx == 0` 时，`0` = 主解说 `A1`，`1` = 嘉宾 `B1`；
     - `r8`（`const char* cue_name`）：**明文 ASCII `CueName` 字符串指针**（如 `"MAN_A1_PST_P004522_01"`）；
     - `r9d`（`u32 front_wait_ms`）：前置等待毫秒数；
     - `[rsp + 0x28]`（`u32 ji_wait_ms`）、`[rsp + 0x30]`（`u32 ta_wait_ms`）。
   - **拦截策略**：当 `ecx == 0` 时，将 `(edx, cue_name, front_wait_ms)` 通过 Named Pipe / UDP 发送给外部解说合成器；若希望静音该句原声，直接令 Hook 函数返回 `0`（不向下调用 `0x1B75BE0`），即可在不改动任何音量设置的情况下逐句接管解说。
2. **语音紧急打断入口 `StopVoicePort` — RVA `0x148A3A0`**
   - **x64 调用约定参数**：
     - `ecx`（`u32 port_group`）：`0` = 实况解说；
     - `edx`（`u32 stop_mode`）：`0` = 停止并清空该组排队队列（`ForceClear` 路径），`1` = 仅停止当前发声；
     - `r8d`（`u32 fade_out_ms`）：淡出毫秒数（`Commentary` 触发 `ForceClear` 时固定传入 `100`）。
   - **拦截策略**：当 `ecx == 0` 时，同步通知外部音频播放器在 `r8d` 毫秒内淡出并清空外部待播队列，实现与原版引擎完全一致的进球/射门抢话临场感。
