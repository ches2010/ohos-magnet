# CI 与发布（GitHub Actions）

## 1. 工作流

`.github/workflows/build.yml`：

| job | runner | 说明 |
|---|---|---|
| `build` | ubuntu-24.04 | 安装华为最新 CLT → 交叉编译 libtorrent（缓存）→ `hvigorw assembleHap` → 上传未签名 HAP artifact |
| `release` | ubuntu-latest | 仅 tag `v*` 触发：下载 artifact → 创建 GitHub Release（附 HAP + sha256） |

触发：`push main` / `pull_request` / `push tag v*` / `workflow_dispatch`。

## 2. 工具链

| 项 | 值 | 来源 |
|---|---|---|
| Huawei Command Line Tools | **26.0.1.450**（当前最新，2026-12-13） | workflow 内自己下载 `ErBWs/ohos-sdk` release 26.0.1.450（官方 CLT 包重打包，sha256 校验），带 3 次重试 |
| JDK | 17 (temurin) | `actions/setup-java@v6` |
| hvigor modelVersion | 26.0.1 | `hvigor/hvigor-config.json5` + `oh-package.json5` |
| targetSdkVersion / compatibleSdkVersion | 26.0.0 / 6.1.0(23) | `build-profile.json5` |

> 华为官方下载中心需要登录，CI 使用社区镜像（`ErBWs/ohos-sdk` release 26.0.1.450，官方 CLT 包重打包并带 sha256 校验）。
> 如需换源或自建镜像，替换「Setup HarmonyOS Command Line Tools」这一步即可，其余步骤不变。
> 升级 CLT 时三处联动：`build.yml` 的 `CLT_VERSION`、`hvigor/hvigor-config.json5` 的 `modelVersion`、`oh-package.json5` 的 `modelVersion`（取 CLT 版本前三段）。

## 3. 缓存

| 缓存 | key | 说明 |
|---|---|---|
| CLT SDK（`~/ohos-sdk`） | `ohos-sdk-<os>-<arch>-<CLT_VERSION>` | `save-always: true`；命中时秒过 |
| libtorrent prebuilt（`entry/src/main/cpp/prebuilt`） | `prebuilt-Linux-<CLT_VERSION>-<hash(scripts/build-libtorrent-ohos.sh)>` | 改脚本才会重编；首次 20–40 分钟 |

## 4. 产物

- artifact：`ohos-magnet-unsigned-hap` → `dist/ohos-magnet-<versionName>-unsigned.hap` + `.sha256`
- `versionName` 来自 `AppScope/app.json5`
- tag `v*` 时同名文件自动附到 GitHub Release
- **产物恒为未签名 HAP**（`signingConfigs` 为空）；workflow 中还有一道检查：若非 `*-unsigned.hap` 直接失败。

## 5. 安装（签名）

未签名 HAP 不能直接 `hdc install`。两种方式：

1. DevEco Studio 打开工程 → 自动签名（华为账号）→ 运行 / 构建；
2. 命令行 `hap-sign-tool`（CLT 内）用**你自己的**发布证书与 Profile 本地签名：

```bash
hap-sign-tool sign-app -keyAlias <alias> -signAlg SHA256withECDSA -mode localSign \
  -appCertFile <cert.pem> -profileFile <profile.p7b> \
  -inFile ohos-magnet-<version>-unsigned.hap -keystoreFile <keystore.p12> \
  -outFile ohos-magnet-<version>-signed.hap -keyPwd <***> -keystorePwd <***>

hdc install ohos-magnet-<version>-signed.hap
```

> 仓库内**不保存**任何签名材料。

## 6. 排错

| 现象 | 排查 | 处理 |
|---|---|---|
| `hvigorw: command not found` | setup-ohos 是否成功 | 看「Setup HarmonyOS Command Line Tools」步骤日志 |
| `modelVersion mismatch` / 找不到 hvigor | modelVersion ≠ CLT 版本前三段 | 改 `hvigor/hvigor-config.json5` 与 `oh-package.json5` |
| `缺少 prebuilt/.../libtorrent-rasterbar.a` | prebuilt 缓存未命中且 libtorrent 步骤失败 | 看「Build libtorrent」日志；可临时下载历史 artifact 里的 prebuilt |
| `targetSdkVersion` 不合法 | 与 CLT 代际不匹配 | 参考 CLT 文档调整 `build-profile.json5` |
| HAP 收集失败 | 产物不是 `*-unsigned.hap` | 检查 `signingConfigs` 是否为空 |
| Release 未创建 | tag 不是 `v*` 或未给 `contents: write` | 确认 tag 形式与 job 权限 |

## 7. 发布

```bash
git tag v0.1.0 && git push origin v0.1.0
```

→ Actions 自动构建 → Release 出现（含 `generate_release_notes`）。

## 8. 实测记录（2026-12-16，run #1–#9）

首轮跑通经历的问题与修法（脚本里已固化）：

| 轮次 | 失败点 | 原因 | 修法 |
|---|---|---|---|
| #1 | apt 安装 | Ubuntu 24.04 无 `libncurses5` | 去掉，只装 `libgl1 libx11-6` |
| #2 | Boost 下载 404 | 文件名应为 `boost_1_86_0.tar.bz2`（下划线） | 脚本里改名拼接 |
| #3 | OpenSSL Configure | 3.0.x 不支持 `no-apps` / `no-docs` | 去掉这两个选项 |
| #4–#5 | libtorrent 编译 | boost `sp_thread_sleep.hpp` 调 `pthread_setcancelstate`，OHOS musl 无此声明 | 脚本在编译前 `sed` 把该分支 `#if 0`（`_GNU_SOURCE` 无效） |
| #6 | NAPI 链接 | `deprecated-functions=OFF` 把 `session_params(settings_pack)` / `session(session_params&&)` 裁掉 | 改回 `-Ddeprecated-functions=ON` |
| #7 | CLT 下载 | `gh release download` 网络抖动、无重试 | 自己写下载步骤 + 3 次重试；缓存 `save-always: true` |
| #8 | ✅ 全绿 | — | artifact `ohos-magnet-unsigned-hap`（hap `ohos-magnet-0.1.0-unsigned.hap` 9.96 MB + sha256） |
| #9 | ✅ tag `v0.1.0` | — | Release 发布 2 个附件（hap + sha256），sha256 与附件一致 |

已验证：CLT 26.0.1.450 安装 → `hvigorw --version` 6.26.22 / `ohpm` 26.0.1.220；`ohos.toolchain.cmake` 路径 `$OHOS_NDK_HOME/native`；
libtorrent 2.0.11 + OpenSSL 3.0.15 交叉编译（~5 分钟）；`hvigorw --no-daemon assembleHap --mode module -p product=default -p buildMode=release` 产出未签名 HAP；
artifact / Release 工作正常。
