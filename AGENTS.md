# AGENTS.md — ohos-magnet Agent 接入指引

> 入口文档。任何 AI Agent / 新协作者接手本仓库时**先读这里**，再读 `docs/agent/接入指引.md`。
> 状态快照：2026-12-17 · 当前里程碑：M2（代码已入库，CI 自动编译；M1 已发 `v0.1.0`）

## 0. 一句话

HarmonyOS 7.0+ 的磁力链接**在线解析 + 在线播放**客户端：
`ArkTS UI` → `NAPI` → `libtorrent 2.x (C++)` → `本地 127.0.0.1 HTTP Range` → `AVPlayer`。

> 工具类客户端：不内置、不提供任何资源或索引。**产物恒为未签名 HAP**。

## 1. 当前状态

| 里程碑 | 状态 | 说明 |
|---|---|---|
| M1 引擎打通 | 🟢 代码 + CI 已跑通，待真机验收 | `v0.1.0` 已发布未签名 HAP；真机验收见 `docs/M1-执行与验收.md` |
| M2 文件选择 / 持久化 | 🟡 代码已入库，CI 自动编译 | `docs/M2-执行与验收.md`：setFilePriority / saveState / restoreTask / RDB / TaskManager；待真机验收 |
| M3 边下边播 | ⬜ 未开始 | |
| M4 体验补齐 | ⬜ 未开始 | 后台保活 / 诊断 / 字幕 |
| M5 兼容性收口 | ⬜ 未开始 | |

## 2. 动工前 30 秒

1. 读 `docs/技术方案_v0.1.md`（架构、选型理由、详细设计）
2. 读 `docs/CI.md`（构建 / 发布 / 签名安装）
3. 读 `docs/M1-执行与验收.md`（M1 步骤、验收标准、未验证清单）
4. 读 `docs/agent/接入指引.md`（环境约束、任务卡、编码约定、交接协议）
5. 查看最近一次 CI：`https://github.com/ches2010/ohos-magnet/actions/workflows/build.yml`

## 3. 仓库地图

```text
AGENTS.md                         ← 你在这里
README.md
.github/workflows/build.yml       ← CI：未签名 HAP + tag 自动 Release
hvigor/hvigor-config.json5        ← modelVersion = CLT 版本前三段（当前 26.0.1）
build-profile.json5               ← signingConfigs 为空；targetSdkVersion 26.0.0
oh-package.json5                  ← modelVersion 同上
docs/技术方案_v0.1.md
docs/M1-执行与验收.md
docs/M2-执行与验收.md
docs/CI.md
docs/agent/接入指引.md
scripts/build-libtorrent-ohos.sh  ← OpenSSL + libtorrent → prebuilt/
entry/src/main/cpp/               ← NAPI + CMakeLists + prebuilt/(不入库)
entry/src/main/ets/               ← ArkTS
```

## 4. 硬约束（不变量）

1. native → ArkTS 的 JSON 必须经 `jsonEscape()`；禁止手拼未转义字符串。
2. `prebuilt/` 不入库，由 `scripts/build-libtorrent-ohos.sh` 生成（CI 缓存）。
3. **产物必须未签名**：`build-profile.json5` 的 `signingConfigs` 保持为空；不要在仓库里放签名材料。
4. （M3 起）本地 HTTP 只监听 `127.0.0.1`，路径带一次性随机 token，`Cache-Control: no-store`，禁用压缩。
5. 不内置索引 / 资源 / 搜索源；不做 DHT 爬虫；不上报用户磁力与文件名。
6. 只写沙箱目录（`context.filesDir`）。
7. 改 CLT 版本时三处联动：`build.yml` 的 `CLT_VERSION`、`hvigor/hvigor-config.json5` 与 `oh-package.json5` 的 `modelVersion`。
8. 每次改动后同步状态表：`README.md` + 本文件 §1。

## 5. 常用命令

```bash
# CI 触发（手动）
gh workflow run "Build unsigned HAP" -R ches2010/ohos-magnet -r main

# 发版（推 tag → 自动 Release）
git tag v0.1.0 && git push origin v0.1.0

# 本地构建（有 CLT/DevEco SDK 时）
export OHOS_NDK=/path/to/sdk/default/openharmony/native
bash scripts/build-libtorrent-ohos.sh
export DEVECO_SDK_HOME=/path/to/sdk
ohpm install --all
hvigorw --no-daemon assembleHap --mode module -p product=default -p buildMode=release
# 产物：entry/build/default/outputs/default/entry-default-unsigned.hap

# 真机日志
hdc shell hilog | grep -E "MagnetNapi|Magnet"
```

## 6. 下一步任务（按优先级）

1. **M1-VERIFY**：看 CI run 是否绿色（CLT/ohos 版本、libtorrent 编译、hvigor 构建）；下载未签名 HAP，自行签名装真机，按 `docs/M1-执行与验收.md` 验收。
2. **M2-VERIFY**：真机验收文件选择 / 重启恢复 / 暂停保持（`docs/M2-执行与验收.md`）；之后再做 M3。
3. **M3**：本地 Range HTTP + 顺序调度 + AVPlayer 起播 + seek。

任务卡（输入 / 步骤 / 产出 / 验收 / 坑）见 `docs/agent/接入指引.md` §5。

## 7. 交接协议

- 提交信息用 `feat|fix|docs|chore(mN): ...`，一次提交只做一件事。
- 不 force push `main`；大改先开分支。
- 验证不了的东西写进"未验证项"，不写"应该没问题"。
- 需要人拍板的（改选型 / 加依赖 / 动架构）先列 2–3 个选项并标推荐。
- 文档改动同步更新状态表。

## 8. 参考

- 骨架来源：https://github.com/MrLauZeo/magnetdown
- Rust 路线（备选）参考：https://github.com/sunjianspss/mydl
- 鸿蒙播放器参考：https://github.com/Pilipala9919/MarcoMovie
- libtorrent：https://www.libtorrent.org/
