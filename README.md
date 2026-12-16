# ohos-magnet

HarmonyOS 7.0+（Stage 模型 / ArkTS + ArkUI）上的**磁力链接在线解析与在线播放**客户端。
当前处于 **M1：引擎打通**（libtorrent 交叉编译 + NAPI 桥接 + 元数据/文件列表）。

> 仅做客户端工具，不内置、不提供任何资源与索引。

## 目录

| 路径 | 说明 |
|---|---|
| `entry/src/main/cpp/` | Native 模块：`torrent_napi.cpp`（NAPI）、`CMakeLists.txt`、`prebuilt/`（不入库，脚本生成） |
| `entry/src/main/ets/` | ArkTS：`model/Magnet.ets`（磁力解析）、`service/TorrentService.ets`（NAPI 封装）、`pages/Index.ets` |
| `scripts/build-libtorrent-ohos.sh` | 交叉编译 OpenSSL + libtorrent → `prebuilt/arm64-v8a/` |
| `docs/技术方案_v0.1.md` | 总体技术方案 |
| `docs/M1-执行与验收.md` | M1 步骤、验收标准、待验证项 |

## M1 状态

| 项 | 状态 |
|---|---|
| 交叉编译脚本 | ✅ 已入库（**未在本机验证**：生成环境无 OHOS NDK） |
| NAPI 源码（init/addMagnet/poll/listFiles/pause/resume/remove/shutdown/version） | ✅ 已入库 |
| ArkTS 最小验证页（粘贴磁力 → 列出文件） | ✅ 已入库 |
| 真机验证（加磁力 → 拿到文件列表） | ⏳ 待构建机执行，见 `docs/M1-执行与验收.md` |

## 快速开始（构建机）

```bash
# 1. 指向 OHOS native SDK（需含 llvm/ 与 sysroot/）
export OHOS_NDK=/path/to/sdk/default/openharmony/native
bash scripts/build-libtorrent-ohos.sh          # 首次约 20–40 分钟

# 2. DevEco Studio 打开仓库根目录，按提示同步
#    build-profile.json5 里的 compileSdkVersion / compatibleSdkVersion 需改成你本地 7.0 SDK 对应值

# 3. 自动签名后运行到真机，粘贴磁力 → 应出现文件列表
```

## 路线图

- M1 引擎打通（进行中）
- M2 文件选择 / 持久化 / 重启恢复
- M3 本地 Range 流服务 + AVPlayer 边下边播
- M4 后台保活 / 诊断 / 字幕
- M5 兼容性收口

## 第三方

libtorrent（BSD-3-Clause）、Boost（BSL-1.0）、OpenSSL（Apache-2.0）。许可与署名见后续 `THIRD_PARTY_NOTICES.md`。
