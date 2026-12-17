# ohos-magnet

[![Build unsigned HAP](https://github.com/ches2010/ohos-magnet/actions/workflows/build.yml/badge.svg)](https://github.com/ches2010/ohos-magnet/actions/workflows/build.yml)

HarmonyOS 7.0+（Stage 模型 / ArkTS + ArkUI）上的**磁力链接在线解析与在线播放**客户端。
**M1（引擎打通）已完成**（CI 跑通，`v0.1.0` 未签名 HAP 已发布）；当前处于 **M2：文件选择 / 持久化 / 重启恢复**（代码已入库，CI 自动编译；真机验收待做）。

**CI 状态**：`Build unsigned HAP` 已跑通；最新 Release **`v0.3.1`** 已发布 `ohos-magnet-0.3.1-unsigned.hap`（未签名，带 `.sha256`）。
> **注意**：`v0.1.0` / `v0.2.0` 有缺陷（任务默认 paused 导致取不到元数据、文件列表为空），请使用 `v0.2.1` 及之后版本；`v0.3.0` 起支持**导出诊断日志**与**从 .torrent 文件添加任务**（元数据立即可用，文件列表无需等网络）；详见 `docs/验收记录.md`。

> 仅做客户端工具，不内置、不提供任何资源与索引。

## 目录

| 路径 | 说明 |
|---|---|
| `entry/src/main/cpp/` | Native 模块：`torrent_napi.cpp`（NAPI）、`CMakeLists.txt`、`prebuilt/`（不入库，脚本生成） |
| `entry/src/main/ets/` | ArkTS：`model/Magnet.ets`（磁力解析）、`service/TorrentService.ets`（NAPI 封装）、`pages/Index.ets` |
| `scripts/build-libtorrent-ohos.sh` | 交叉编译 OpenSSL + libtorrent → `prebuilt/arm64-v8a/` |
| `.github/workflows/build.yml` | CI：自动编译未签名 HAP，tag 触发自动发布 Release |
| `hvigor/hvigor-config.json5` | hvigor modelVersion（与 CLT 版本前三段对齐） |
| `docs/技术方案_v0.1.md` | 总体技术方案 |
| `docs/M1-执行与验收.md` | M1 步骤、验收标准、待验证项 |
| `docs/M2-执行与验收.md` | M2 交付：setFilePriority / saveState / restoreTask / RDB / TaskManager |
| `docs/CI.md` | CI / 发布 / 签名安装说明 |

## 构建产物（未签名 HAP）

- 产物名：`entry-default-unsigned.hap`，发布时重命名为 `ohos-magnet-<versionName>-unsigned.hap`，并附 `.sha256`。
- **全部产物都是未签名 HAP**：`build-profile.json5` 的 `signingConfigs` 为空，构建天然不签名；签名由取包者用自己的证书 / Profile 完成。
- 安装前必须签名（见 `docs/CI.md`「安装（签名）」）。

## CI：GitHub Actions 自动编译并发布

- 工作流：`.github/workflows/build.yml`
- 工具链：华为 **Command Line Tools 最新版**（`CLT_VERSION: 26.0.1.450`）
- 触发：

| 事件 | 行为 |
|---|---|
| push `main` / PR | 构建 + 上传 artifact（该次 run → Artifacts → `ohos-magnet-unsigned-hap`） |
| push tag `v*` | 构建 + 创建 **GitHub Release**，附 HAP 与 sha256 |
| 手动 | Actions → Build unsigned HAP → Run workflow |

- 流程：安装 CLT（workflow 内自带重试下载 + 缓存）→ 缓存 / 构建 libtorrent（OpenSSL + libtorrent → OHOS arm64，按脚本哈希缓存）→ `ohpm install --all` → `hvigorw assembleHap -p buildMode=release` → 收集未签名 HAP。

发版：

```bash
git tag v0.1.0 && git push origin v0.1.0
```

## 本地构建（无 CI 时）

```bash
export OHOS_NDK=/path/to/sdk/default/openharmony/native   # 或 CLT 的 sdk/default/openharmony/native
bash scripts/build-libtorrent-ohos.sh
export DEVECO_SDK_HOME=/path/to/sdk
ohpm install --all
hvigorw --no-daemon assembleHap --mode module -p product=default -p buildMode=release
```

## 路线图

- M1 引擎打通（已完成：`v0.1.0`）
- M2 文件选择 / 持久化 / 重启恢复（代码已入库：`docs/M2-执行与验收.md`）
- M3 本地 Range 流服务 + AVPlayer 边下边播
- M4 后台保活 / 诊断 / 字幕
- M5 兼容性收口

## 界面按钮（v0.3.0）

| 按钮 | 作用 |
|---|---|
| 添加磁力 | 解析 magnet，补默认 tracker 后交给 libtorrent（无元数据时每 15s 强制 reannounce + DHT announce） |
| 添加种子文件 | 通过系统文件选择器选 `.torrent`，`load_torrent_buffer` 直接加载：**元数据立即可用、文件列表立刻可看** |
| 保存全部 | 触发 fastresume（`filesDir/torrents/resume/*.fastresume`）+ `.torrent` + RDB |
| 网络检测 | 出站 TCP / bind / DNS / `lp=` / `paused=` 自检 |
| 导出日志 | 汇总诊断信息（session 状态、任务明细、tracker 列表、文件列表、最近告警、session_log、app_log）写入 `filesDir/torrents/logs/ohos-magnet-<ts>.log`，同时显示并复制到剪贴板 |
| 查看文件 | 打开该任务的文件列表；元数据未就绪时显示明确提示，拿到元数据后自动刷新出来 |

## 第三方

libtorrent（BSD-3-Clause）、Boost（BSL-1.0）、OpenSSL（Apache-2.0）。许可与署名见后续 `THIRD_PARTY_NOTICES.md`。
