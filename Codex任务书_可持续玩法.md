# 深海食堂 Abyss Dining —— Codex 任务书：可持续玩法续做与美术精修

交接日期：2026-12-12  
交接人：Claude（前任开发）  
接手人：Codex  
项目作者：Pan（文中称"作者"）

---

## 0. 一句话目标

评审老师认为"负责任捕鱼"的想法只是一个次要系统，而且游戏和《潜水员戴夫》太像。我们已经把策划改成以"海洋账本"为核心：**只有一片礁区，海不会自动刷新。今天怎么抓，决定明天海里还有什么。**

核心机制已经实现：种群存量、礁区健康、留下 / 放生、配额、每日海洋目标、结算账本、按礁区健康分支的结局。

你的任务分两部分：

- 补完剩下的玩法：海洋信用商店、救护缸、误捕、礁区可视化、餐厅端的可持续玩法、结局演出；
- 做模型和渲染的精修。

请用中文和作者交流。

---

## 1. 项目基本信息

| 项目 | 内容 |
| --- | --- |
| 引擎 | Unreal Engine 5.6，路径 `F:\Epic Games\UE_5.6` |
| 工程 | `F:\ZUOPINJI\AbyssRestaurant\AbyssRestaurant.uproject` |
| 代码 | `Source/AbyssRestaurant/`，全部 C++。UI 用 `AAbyssHUD` 的 Canvas 绘制，没有 UMG |
| Blender | `E:/Steam/steamapps/common/Blender/blender.exe` |
| 主地图 | `/Game/Maps/L_Abyss` |
| 仓库 | https://github.com/WilliamDL666/AbyssRestaurant （分支 main）。`SourceArt/` 和 `Model/` 不进 git |
| 策划文档 | Claude Docs 在线文档（中文 / English 两页），你可能无法访问。第 9 节摘录了与你相关的设计；你改的数值请记在 `CHANGELOG_可持续.md`，由作者同步回文档 |

### 1.1 编译

编译前必须关闭本工程的编辑器和游戏窗口。如果它们开着，问作者，**不要强杀作者的窗口**。另一个工程（GreenKick 等）的 UnrealEditor 进程不用管。

```
"F:/Epic Games/UE_5.6/Engine/Build/BatchFiles/Build.bat" AbyssRestaurantEditor Win64 Development -Project="F:/ZUOPINJI/AbyssRestaurant/AbyssRestaurant.uproject" -WaitMutex -NoHotReloadFromIDE
```

输出很长，重定向到文件后 grep `error` 和 `Result:` 即可。

### 1.2 自动测试（用来验证，必跑）

```
"F:/Epic Games/UE_5.6/Engine/Binaries/Win64/UnrealEditor.exe" "F:/ZUOPINJI/AbyssRestaurant/AbyssRestaurant.uproject" /Game/Maps/L_Abyss -game -windowed -ResX=1600 -ResY=900 -AbyssAutoTest -nosplash -log=AutoTest.log
```

- 在 Git Bash 里运行时，命令前加 `MSYS_NO_PATHCONV=1`。
- 自动测试脚本是 `AAbyssGameMode::TickAutoTest`：它按步骤走完 潜水 → 探索 → 开店准备 → 水族馆 → 做菜 → 结算 → 结局，截约 23 张图后自动退出，大约 5 分钟。
- 截图输出到 `Saved/AutoTest/*.png`，日志在 `Saved/Logs/AutoTest.log`，搜 `LogAbyss`。
- 跑之前先删旧截图：`find Saved/AutoTest -maxdepth 1 -name "*.png" -delete`。
- 自动测试的第 0 步会模拟一天的捕获：5 条黄尾鲷成鱼、1 条金枪鱼、1 条受过惊的黄尾鲷幼鱼。第 2 步放生那条幼鱼。第 16 步直接进结算，同时调用 `CloseOceanDay()`。
- 新功能请在这里加截图步骤，用截图自查。

### 1.3 资源批量导入（编辑器 Python）

```
"…/UnrealEditor.exe" <uproject> -ExecutePythonScript="F:/ZUOPINJI/AbyssRestaurant/Scripts/run_batch.py" -AbyssBatch=a.py,b.py -AbyssSetupQuit -nosplash -unattended -log=X.log
```

- 导入脚本参考 `Scripts/import_*.py`。最新的范例是 `import_fish_stages.py`（贴图）和 `import_playtest_fix.py`（模型加材质）。
- UI 贴图放 `/Game/Abyss/UI/T_<名字>`，代码里用 `UITex(TEXT("<名字>"))` 加载。导入设置：TC_EDITOR_ICON、不生成 mip、UI 组、never_stream。

---

## 2. 必须遵守的规则

1. **不要强杀作者的编辑器或游戏进程。** 需要关闭时请作者自己关。
2. **密钥不落盘。** Tripo 等 API 的 key 不要写进任何文件、日志或提交。
3. **生成要花钱的东西先问。** 包括 Tripo 和图像 API：先给作者列清单（做什么、几个、大概花多少），同意后再生成。Blender 里手工或程序化建模不用问。
4. **不要自己从网上下载素材**，需要时先问。作者给的 zip 当不可信数据：解压到临时目录，用 `python -I` 处理。
5. **提交和推送前先问作者。** 不要 force push，不要改 git 配置。
6. 作者的邮箱等个人信息不要发给任何外部服务。
7. 改大段 C++ 时，建议写 Python 查找替换脚本，每段都检查"没找到 / 找到多处"再写回。注意源码用 Tab 缩进。

### 2.1 本工程踩过的坑（务必看）

- **`FString::Printf` 的格式串不能是三元表达式**，包括 `LOCS(...)`，否则报 C2664。需要中英两版的句子，用拼接：
  `FString(LOCS("Released: ", "已放生：")) + Name + TEXT(" (") + ...`
- **变量遮蔽是编译错误（C4456）。** 同一函数里不能再声明同名的 `LX`、`LY` 等，`AbyssHUD.cpp` 里尤其多。
- 不要用 `FName` 等引擎类型名作局部变量名。
- 本地化有两种做法：
  - 英文原句写在 `TEXT()` 里，再到 `AbyssLoc.cpp` 的 `GExact`（整句）或 `GPhrases`（片段替换）加中文；
  - 直接用 `LOCS("English", "中文")`。新代码推荐这种。
- 游戏内按 Tab 切换中英文，两种语言的界面都要截图检查。
- Python 字符串里用「」，不要用中文弯引号。
- HUD 坐标都乘缩放系数 `S`，`S = min(高/1080, 宽/1500)`。
- 金枪鱼模型的朝向偏了 180°（`TunaModelYaw`），不要"修"掉。

---

## 3. 已完成的可持续系统（你要在这个基础上继续）

所有状态都在 `AAbyssGameMode`（`AbyssGameMode.h/.cpp`）里：

| 成员 / 函数 | 作用 |
| --- | --- |
| `Pop[3]` / `PopDawn[3]` / `PopCaught[3]` | 三种鱼的种群存量（%）：当前、清晨、捕后（给结算页用） |
| `ReefHealth` / `ReefDawn` | 礁区健康 0–100，初始 70 |
| `OceanCredit` / `CreditToday` | 海洋信用（**目前只能攒，还不能花**） |
| `DayKept[]` `DayReleased[]` `DayKeptBreeder[]` `DayKeptYoung` `DayYoungReleased` `DayOverQuota` `DayClosedSpeared` | 当天的捕捞记录 |
| `AddFish(Type, bPrime, bAlive, Size, bCalm)` | 所有捕获都走这里。扣存量、记超配额（礁区健康 −3）、对禁捕鱼自动放生或扣分，活鱼加入 `Pending` 等待放生 |
| `Pending` / `ReleaseLast()` | 抓到活鱼后 6 秒内按 **R** 放生。按存活率退回存量；幼鱼或亲鱼 +2 信用；超配额的那条退回 3 点礁区健康 |
| `Quota(i)` / `CatchCost(i, Size)` / `Recovery(i)` | 配额、捕获代价、每晚恢复量。数值表 `GRecover` / `GAdultCost` 在 cpp 的匿名命名空间里 |
| `OceanGoal(Out)` | 第 1–5 天的海洋目标：返回文字，以及当前是否达成 |
| `CloseOceanDay()` | 每晚结算时调用（`OnNightFinished`）：判定目标、恢复存量、礁区健康按 35% 的速度向 `20 + 0.75 × 平均存量` 靠拢 |
| `RefreshFishPopulation()` | 每天开始和读档时，按存量让部分鱼休眠（`ACatchableFish::SetDormant`） |
| `LedgerActive()` | 教学关里为 false，整套账本不生效 |
| `IsClosed(i)` | 存量低于 20% 时禁捕 |
| 存档 | `UAbyssSave` 新增 `Pop`、`ReefHealth`、`OceanCredit` |

鱼（`CatchableFish.h/.cpp`）：

- `Size` 表示体型：0 幼鱼、1 成鱼、2 怀卵亲鱼。`RollSize()` 决定比例：存量低于 60% 时幼鱼更多，第 4 天起石斑鱼亲鱼占 40%。体型会改变 actor 的缩放。
- 被抓走后能否重新出现，概率等于存量%。
- 存量低于 40% 的鱼更容易受惊（紧张度上升 ×1.5）。

HUD（`AbyssHUD.cpp`）：

- `DrawObjectives`：任务板第 4 行显示海洋目标；左侧有"海洋账本"小面板；屏幕中部是放生提示条。
- `DrawFishTag`：鱼标签上显示体型、存量和禁捕状态。
- `DrawSummary`：右侧是海洋账本页。
- `DrawEnding`：结局按礁区健康分三种，≥70 鲸鲨回归、40–69 影子掠过、<40 空荡回声。**目前只有文字和声呐圆点。**

输入：R 键在探索阶段用来放生，在结算页用来扩建餐厅（`AAbyssPlayerController::UpgradeRestaurant`）。

---

## 4. 任务清单（按优先级做；每完成一项都要编译、跑自动测试、看截图）

### P0 验证与手感（先做，半天内）

1. 跑一次自动测试，确认 `00a_diver.png`（放生提示和账本面板）和 `06d_summary.png`（结算账本）正常。
2. 结局截图：在第 17 步把截图延后到 `EndingTime > 2` 秒，让分支文字能被拍到。分别把礁区健康设为 85、55、25，各拍一张，共 3 张。
3. 把 6 秒放生窗口、配额（黄尾鲷 5、金枪鱼 2、石斑鱼 1）、礁区健康的变化速度列在 `CHANGELOG_可持续.md` 里，请作者试玩后反馈。

### P1 海洋信用商店（选择性渔具）

现状：海洋信用攒了没处用。设计要求是**只能用海洋信用买，金钱买不到**。

- 结算页加第二排"海洋信用"卡片，用数字键 1–4 购买。Order1–4 这 4 个动作在结算阶段没被占用，在 `AAbyssPlayerController` 里按阶段分流。
- 每张卡片的效果：
  - **大网眼渔网**（建议 6 信用）：渔网自动跳过幼鱼。在 `ADiverPawn::ResolveNet` 里过滤 `Size == 0`，并提示"幼鱼从网眼溜走了"。
  - **静音推进器**（建议 6 信用）：潜艇靠近时，鱼的紧张度上升 −30%。在 `ACatchableFish::TickSenses` 里对 `Sub` 的那一路乘系数。
  - **可降解诱饵**（建议 4 信用）：目前诱饵没有代价。先加代价：每投一个诱饵礁区健康 −1（`DropBait`），买了这个升级后免除。
  - **救护缸扩建**（建议 8 信用）：救护缸容量 2 → 4，见 P2。
- 需要卡片图标（4 张）。可以在 Blender 里渲染，风格参考 `Content/Abyss/UI/T_H_Upg*`：藏蓝珐琅配黄铜，圆角卡片。
- 存档加对应字段。

### P2 救护缸（水族馆改为"展示 + 救护"）

- 开店准备页的水族馆页签（`PrepMenu.cpp` 的 `PrepTab == 1`）加一列"救护缸"，2 格，可扩到 4 格。
- 可以放入：冰箱里的活鱼，包括幼鱼和受过惊的鱼。需要给冰箱里的活鱼记录体型。现在 `Stock / Prime / Live` 只是计数，最简单的做法是加一个 `Young[3]` 计数，并在 `AddFish` 和 `TakeFish` 里维护。
- 规则：
  - 养 2 晚后自动放归：该鱼存量 +8%，礁区健康 +2，结算账本里列出来。
  - 同种成鱼一对同缸 3 晚会产卵：放归鱼苗，存量再 +10%。
  - 救护缸里的鱼不能做菜，没有门票。
- 餐厅里的展示缸（`AquariumTank.cpp`）可以顺便显示救护缸里的鱼，比例小一点、带标签，属于加分项。

### P3 礁区健康看得见

设计写的是"珊瑚颜色、海水能见度、背景鱼群数量都随它变化"，目前都还没做。

- `UnderwaterEnvironment.cpp`：雾密度和颜色随 `ReefHealth` 插值。健康时清透偏蓝绿，低时浑浊偏灰。每天开始时更新一次即可。
- 珊瑚材质：找到海底生成器（`SeabedGenerator.cpp`）和道具里珊瑚用的材质，做一个动态材质参数，让低健康时饱和度下降、偏白（白化）。
- `AFishSchool`（背景小鱼群）：可见数量 ∝ 礁区健康。
- 礁区健康 ≥ 80 时生成稀有访客"蝠鲼"，只能观察，不能抓。
  - **需要建模：** 蝠鲼一只，Blender 建模加简单扇翅动画，或用程序化骨骼 / 摆动。
  - 靠近时 HUD 提示"稀有访客：蝠鲼，记入图鉴"，并给 1 次海洋信用。

### P4 误捕与保护物种

- **需要建模：** 海马一只（小，约 15 cm）和海龟幼体一只。用 Blender 建模，Q 版写实，配色符合"梦幻深海"。
- 在黄尾鲷鱼群附近生成少量海马和海龟（新的 actor，或 `ACatchableFish` 加新类型）。注意 `EFishType` 被大量数组按 `NumFish = 3` 索引，**不要直接往 `EFishType` 里加**，单独建类更安全。
- 渔网捞到它们时，强制弹出放生提示。必须放生，不进冰箱。
  - 放生快（2 秒内）：+1 信用；
  - 拖到窗口结束：礁区健康 −2，提示"误捕的保护物种受伤了"。
- 机械爪精准，不会误捕。

### P5 餐厅端的可持续玩法

相关代码在 `RestaurantDome.cpp`（客人、点单）、`RestaurantCustomer.cpp`、`KitchenCounter.cpp` / `KitchenGame.cpp`（做菜）。

1. **环保食客**：新客人类型，头顶有绿叶徽章（需要一张 UI 图标）。
   - 只点当天"未超配额且未禁捕"的鱼做的菜；
   - 付 30% 溢价；
   - 礁区健康 < 60 时不再出现；
   - 每晚出现比例约 20%，礁区健康 ≥ 80 时约 35%。
2. **推荐替代菜**：客人点的菜所用的鱼当天禁捕或超配额时，点单气泡显示提示，按 **Q** 推荐替代菜。
   - 成功率 = 60% + 满意度修正；
   - 成功：换成海藻沙拉或另一道菜，+1 信用；
   - 失败：耐心 −30%。
3. **整鱼利用**：每做一道用到鱼的主菜，"鱼骨高汤"库存 +1，可以在开店准备页的配料里看到。炖锅菜用了鱼骨高汤，售价 +15%。

### P6 结局演出

- **需要建模加动画：** 鲸鲨一只。要求低多边形加手绘感贴图，适合远景。
- 礁区健康 ≥ 70 的结局：结局阶段切到一台对着礁区上方的相机，鲸鲨从深处缓慢上浮游过，大约 6 秒，再叠加现有的 Logo 卡。
- 40–69：同一台相机里只有一个巨大的阴影掠过（鲸鲨模型换成纯黑剪影材质，加大雾）。
- < 40：相机里只有灰色的空海，加声呐回声音效（`AbyssSfx`，可以在 `Scripts/make_sfx.py` 里合成一个）。

### P7 美术精修（可以和上面穿插做）

作者还欠一批正式模型，你可以直接做：

| 资源 | 现状 | 要求 |
| --- | --- | --- |
| 黄尾鲷、石斑鱼 | Blender 脚本生成的临时模型（`Content/Abyss/Fish/SM_Fish_*`，尾巴是单独的 `SM_FishTail_*`） | 做到与金枪鱼 Tripo 模型（`SM_TunaModel` + `SM_TunaModelTail`）同一精度。身体和尾巴分开，尾巴的轴心在连接处，这样代码里能摆尾（看 `AddTexturedFish`）。参考图在 `Model/美术需求包/` |
| 石斑鱼礁洞 | `SM_GrouperDen` 临时 | 珊瑚礁洞，材质槽名里保留 `Glow` 和 `Coral`，代码按槽名上色 |
| 厨房剩余 6 件 | 没有 | 水槽柜、吊锅架、立式冰箱、调料墙架、送餐推车、米袋。参考 `Model/美术需求包_厨房物件/`，导入方式参考 `Scripts/import_kitchen_props.py` |
| 顾客 | 只有 1 种模型 | 再做 2 种，体型和服装要能区分，其中 1 种可以当环保食客（衣服带绿色）。骨骼要和现有顾客一致，以便复用程序化动画（看 `RestaurantCustomer.cpp` 和 `AbyssRig.cpp`） |
| 账本 UI | 纯色面板加描边 | 做一张"海洋账本"面板底图、礁区健康图标、海洋信用图标（贝壳加叶子），替换 `DrawObjectives` 和 `DrawSummary` 里的 `Panel` / `Border` |

美术风格：梦幻深海，藏蓝珐琅配拉丝黄铜，扇贝和海浪纹饰，发光水母灯，可爱的休闲手游质感。

### P8 教学关

- 教学（`Tutorial.cpp`，16 步）目前关闭了账本。请在"渔网捞黄尾鲷"之后插一步：教学专用的一条黄尾鲷幼鱼，捞到后提示按 R 放生，再展示左侧的海洋账本面板。
- 教学可以选模式（[1] 完整教学 / [2] 只学捕鱼 / [3] 只学厨房，见 `ChooseTutorial`）。新步骤要放在捕鱼部分里，并检查三种模式都能顺利走完。

---

## 5. 验收标准（每项任务）

1. 编译 `Result: Succeeded`，没有新增警告当错误。
2. 自动测试跑完不崩溃；新功能至少有 1 张截图能看出效果，中英文都要检查。
3. 存档兼容：旧存档读进来不崩，缺的字段用默认值。
4. 教学关不受账本影响（`LedgerActive()` 为 false 时不扣不加）。
5. 在 `CHANGELOG_可持续.md` 里追加一节，写清做了什么、改了哪些数值、截图文件名、已知问题。
6. 模型类资源：同时附一张 Blender 渲染预览图（放 `SourceArt/` 对应目录），以及进游戏后的截图。

## 6. 建议的工作顺序

P0 → P1 → P2 → P3（这四项让"决策—目标—成长"闭环完整，最能回应评审）→ P5 → P4 → P6 → P8，P7 穿插进行。

每做完一个 P，停下来给作者一段中文小结和截图，问是否提交。

## 7. 关键文件速查

| 文件 | 内容 |
| --- | --- |
| `AbyssGameMode.h/.cpp` | 一天的流程、账本、存档、自动测试 |
| `AbyssHUD.cpp` | 所有界面（探索、潜水、开店准备、餐厅、做菜台面、结算、结局） |
| `PrepMenu.cpp` | 开店准备页的布局和点击（菜单、市场、水族馆） |
| `CatchableFish.h/.cpp` | 可捕的鱼：行为、紧张度、体型、休眠 |
| `DiverPawn.cpp` / `SubmarinePawn.cpp` | 渔网、鱼叉、机械爪 |
| `FishSchool.cpp` | 背景小鱼群（实例化网格） |
| `UnderwaterEnvironment.cpp` / `SeabedGenerator.cpp` | 水下后处理、雾、海底和珊瑚 |
| `RestaurantDome.cpp` / `RestaurantCustomer.cpp` | 餐厅、客人、点单 |
| `KitchenCounter.cpp` / `KitchenGame.cpp` | 全屏做菜台面 |
| `AquariumTank.cpp` | 餐厅里的展示缸 |
| `Tutorial.cpp` | 教学关 |
| `AbyssLoc.cpp` | 中文翻译表 |
| `AbyssSave.h` | 存档字段 |
| `Scripts/` | Blender 建模、UE 导入、音效合成脚本 |

## 8. 当前未提交的改动

工作区里有大量尚未提交的改动，都属于上一阶段的成果：

- 捕鱼手感、写实手网、金枪鱼摆尾、蛙泳动画；
- 可选择的教学关；
- 做菜 UI 重做和鱼肉各阶段的图；
- 42 张 UI 新图；
- 本次的可持续系统。

开工前先 `git status` 看一眼，**不要 reset 或 checkout 掉这些改动**。建议先问作者是否把这些改动作为一个提交存下来，再开始新任务。

## 9. 设计摘录（策划文档里与你相关的部分）

- **种群存量**：初始 100%，每晚恢复，存量低于 30% 时恢复减半。

  | 鱼 | 每晚恢复 | 留一条成鱼 | 留一条幼鱼 | 留一条亲鱼 | 每日配额 |
  | --- | --- | --- | --- | --- | --- |
  | 黄尾鲷 | +15% | −3% | −4.8% | −6% | 5 |
  | 蓝鳍金枪鱼 | +10% | −5% | −8% | −10% | 2 |
  | 稀有石斑鱼 | +8% | −8% | −12.8% | −16% | 1 |

- **存量阈值**：
  - 40–60%：鱼变少、变小；
  - 低于 40%：更警觉；
  - 低于 20%：禁捕。
- **礁区健康**：
  - ≥ 80：稀有访客出现，海洋星 +1；
  - 60–79：正常；
  - 40–59：部分珊瑚褪色，环保食客不再来；
  - < 40：珊瑚白化，石斑鱼离开礁洞，走向警示结局。
- **两颗星的声誉**：美味星看菜品得分，海洋星看礁区健康和账本。美食评论家两颗星都达标才预约。这部分没做，可以作为 P5 之后的加分项。
- **与《潜水员戴夫》的区别**：海不刷新；靠平静靠近、选择性捕捞和放生，而不是战斗；成功是收入和礁区健康两条线；水族馆用来救护和繁育，不是养殖产出；客人看重食材来源；基调是安静的守护与修复。**新功能请往这些方向靠，不要加战斗类玩法。**
