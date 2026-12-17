// ohos-magnet · M2 (v0.3.1)
// libtorrent <-> ArkTS NAPI 桥接
// M1: init / addMagnet / poll / listFiles / pause / resume / remove / shutdown / version
// M2: setFilePriority / saveState(fastresume + .torrent) / restoreTask / resumeSaved 状态
//     init(saveDir) 会建立 <saveDir>/resume 与 <saveDir>/meta 子目录
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/types.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <deque>
#include <chrono>
#include <cstdarg>

#include <napi/native_api.h>
#include <hilog/log.h>

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/download_priority.hpp>
#include <libtorrent/file_storage.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/span.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/version.hpp>
#include <libtorrent/write_resume_data.hpp>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0xD001
#define LOG_TAG "MagnetNapi"

// 应用自维护的环形日志 + 落盘文件（hilog 无法从应用内回读，导出日志需要自己的缓冲）
namespace {

std::mutex g_log_mutex;
std::deque<std::string> g_logs;
const size_t kMaxLogs = 5000;
std::string g_log_file;              // <saveDir>/logs/app.log
std::atomic<bool> g_log_file_on{false};

std::string pad2(int v)
{
    char b[8];
    std::snprintf(b, sizeof(b), "%02d", v);
    return std::string(b);
}

std::string nowStamp()
{
    using namespace std::chrono;
    system_clock::time_point tp = system_clock::now();
    std::time_t t = system_clock::to_time_t(tp);
    long long ms = static_cast<long long>(
        duration_cast<milliseconds>(tp.time_since_epoch()).count() % 1000);
    struct tm tmv {};
    localtime_r(&t, &tmv);
    return pad2(tmv.tm_mon + 1) + "-" + pad2(tmv.tm_mday) + " " + pad2(tmv.tm_hour) + ":"
        + pad2(tmv.tm_min) + ":" + pad2(tmv.tm_sec) + "." + pad2(static_cast<int>(ms / 10));
}

void appLog(char lvl, const char *fmt, ...)
{
    // 现有日志格式串带 hilog 的隐私标记（%{public}s），vsnprintf 不认识，先剥掉 "{public}" / "{private}"
    std::string f = fmt;
    size_t pos = 0;
    while ((pos = f.find("{public}", pos)) != std::string::npos) f.erase(pos, 8);
    pos = 0;
    while ((pos = f.find("{private}", pos)) != std::string::npos) f.erase(pos, 9);

    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), f.c_str(), ap);
    va_end(ap);
    std::string line = nowStamp() + " " + std::string(1, lvl) + " " + buf;
    {
        std::lock_guard<std::mutex> lk(g_log_mutex);
        g_logs.push_back(line);
        while (g_logs.size() > kMaxLogs) g_logs.pop_front();
    }
    OH_LOG_Print(LOG_APP, lvl == 'E' ? LOG_ERROR : LOG_INFO, LOG_DOMAIN, LOG_TAG, "%{public}s",
                 line.c_str());
    if (g_log_file_on.load()) {
        FILE *f = std::fopen(g_log_file.c_str(), "ab");
        if (f != nullptr) {
            std::fwrite(line.data(), 1, line.size(), f);
            std::fwrite("\n", 1, 1, f);
            std::fclose(f);
        }
    }
}

} // namespace

#define LOGI(fmt, ...) appLog('I', fmt, ##__VA_ARGS__)
#define LOGE(fmt, ...) appLog('E', fmt, ##__VA_ARGS__)

namespace {

std::mutex g_mutex;
lt::session *g_session = nullptr;
std::string g_save_dir;
std::map<int, lt::torrent_handle> g_handles;
std::map<int, std::string> g_magnet;
std::map<int, std::string> g_resume_path;    // 最近一次 saveState 的目标路径
std::map<int, std::string> g_torrent_path;   // 可选：.torrent 目标路径
std::map<int, bool> g_resume_saved;          // 最近一次 saveState 是否已完成
std::map<int, int> g_tracker_replies;        // tracker 成功回复计数
std::map<int, int> g_tracker_errors;         // tracker 失败计数
std::map<int, std::string> g_last_err;       // 最近一次 tracker 错误文本
std::deque<std::string> g_recent_alerts;   // 最近若干条 alert 文本（诊断用）
const size_t kMaxRecentAlerts = 40;
std::atomic<int> g_next_id{1};
int g_listen_port = 0;
bool g_need_session_resume = false;
std::string g_bind_diag;                     // init 时的端口 bind 诊断
std::string g_last_netcheck;                 // 最近一次 netCheck 结果
std::map<int, std::string> g_infohash;       // 任务 infoHash（十六进制）
std::map<int, long long> g_last_boost;       // 上次强制 reannounce 的时间戳（ms）
std::deque<std::string> g_session_logs;      // libtorrent session_log 尾部
const size_t kMaxSessionLogs = 300;
std::string g_local_ip;                      // 探测到的本机 IPv4（UDP connect + getsockname）
std::string g_listen_ifaces;                 // 传给 libtorrent 的 listen_interfaces
bool g_heal_tried = false;                   // 是否已尝试过“未监听时强制重开”

// ---------------- 基础工具 ----------------

std::string jsonEscape(const std::string &in)
{
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

bool ensureDir(const std::string &path)
{
    if (path.empty()) return false;
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur += path[i];
        if (path[i] == '/' || i + 1 == path.size()) {
            if (cur.size() > 1) {
                mkdir(cur.c_str(), 0755);
            }
        }
    }
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool writeFile(const std::string &path, const char *data, size_t len)
{
    FILE *f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) return false;
    size_t n = len > 0 ? std::fwrite(data, 1, len, f) : 0;
    std::fclose(f);
    return n == len;
}

bool readFile(const std::string &path, std::vector<char> &out)
{
    FILE *f = std::fopen(path.c_str(), "rb");
    if (f == nullptr) return false;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        std::fclose(f);
        return false;
    }
    out.resize(static_cast<size_t>(sz));
    size_t n = std::fread(out.data(), 1, static_cast<size_t>(sz), f);
    std::fclose(f);
    return n == static_cast<size_t>(sz);
}

std::string GetUtf8(napi_env env, napi_value v)
{
    size_t len = 0;
    if (napi_get_value_string_utf8(env, v, nullptr, 0, &len) != napi_ok) {
        return std::string();
    }
    std::string out(len + 1, '\0');
    napi_get_value_string_utf8(env, v, out.data(), len + 1, &len);
    out.resize(len);
    return out;
}

std::vector<int> GetIntArray(napi_env env, napi_value v)
{
    std::vector<int> out;
    bool isArr = false;
    if (napi_is_array(env, v, &isArr) != napi_ok || !isArr) {
        return out;
    }
    uint32_t len = 0;
    napi_get_array_length(env, v, &len);
    for (uint32_t i = 0; i < len; ++i) {
        napi_value el = nullptr;
        int32_t x = 0;
        if (napi_get_element(env, v, i, &el) == napi_ok && napi_get_value_int32(env, el, &x) == napi_ok) {
            out.push_back(x);
        }
    }
    return out;
}

napi_value MakeString(napi_env env, const std::string &s)
{
    napi_value out = nullptr;
    napi_create_string_utf8(env, s.c_str(), s.size(), &out);
    return out;
}

napi_value MakeBool(napi_env env, bool b)
{
    napi_value out = nullptr;
    napi_get_boolean(env, b, &out);
    return out;
}

long long nowMs()
{
    using namespace std::chrono;
    return static_cast<long long>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

template <std::ptrdiff_t N>
std::string hexOf(lt::digest32<N> const &h)
{
    static const char *digits = "0123456789abcdef";
    std::string out;
    out.reserve(static_cast<size_t>(h.size()) * 2);
    unsigned char const *p = reinterpret_cast<unsigned char const *>(h.data());
    for (std::ptrdiff_t i = 0; i < h.size(); ++i) {
        out += digits[(p[i] >> 4) & 0x0F];
        out += digits[p[i] & 0x0F];
    }
    return out;
}

std::string infoHashHex(lt::info_hash_t const &ih)
{
    if (ih.has_v1()) return hexOf(ih.v1);
    if (ih.has_v2()) return hexOf(ih.v2);
    return std::string();
}

// ---------------- 状态 JSON ----------------

const char *stateName(const lt::torrent_status &st)
{
    if (st.errc) return "error";
    if (st.paused) return "paused";
    switch (st.state) {
        case lt::torrent_status::checking_files:       return "queued";
        case lt::torrent_status::downloading_metadata: return "fetching_metadata";
        case lt::torrent_status::downloading:          return "downloading";
        case lt::torrent_status::finished:
        case lt::torrent_status::seeding:              return "completed";
        case lt::torrent_status::allocating:           return "queued";
        default:                                        return "queued";
    }
}

std::string statusToJson(int id, const lt::torrent_status &st, bool resumeSaved,
                         int trackerReplies, int trackerErrors, const std::string &lastErr,
                         int trackerCount)
{
    std::ostringstream ss;
    ss << "{\"id\":" << id
       << ",\"name\":\"" << jsonEscape(st.name) << "\""
       << ",\"state\":\"" << stateName(st) << "\""
       << ",\"hasMeta\":" << (st.has_metadata ? "true" : "false")
       << ",\"totalBytes\":" << st.total
       << ",\"doneBytes\":" << st.total_done
       << ",\"downRate\":" << st.download_payload_rate
       << ",\"upRate\":" << st.upload_payload_rate
       << ",\"peers\":" << st.num_peers
       << ",\"seeds\":" << st.num_seeds
       << ",\"progress\":" << st.progress
       << ",\"resumeSaved\":" << (resumeSaved ? "true" : "false")
       << ",\"announcingDht\":" << (st.announcing_to_dht ? "true" : "false")
       << ",\"announcingTrackers\":" << (st.announcing_to_trackers ? "true" : "false")
       << ",\"trackerReplies\":" << trackerReplies
       << ",\"trackerErrors\":" << trackerErrors
       << ",\"lastError\":\"" << jsonEscape(lastErr) << "\""
       << ",\"trackers\":" << trackerCount
       << ",\"error\":\"" << jsonEscape(st.errc ? st.errc.message() : "") << "\""
       << "}";
    return ss.str();
}

int findIdByHandle(lt::torrent_handle const &h)
{
    for (const auto &kv : g_handles) {
        if (kv.second == h) return kv.first;
    }
    return -1;
}

// ---------------- alert 处理（需持有 g_mutex） ----------------

void processAlertsLocked()
{
    if (g_session == nullptr) return;
    std::vector<lt::alert *> alerts;
    g_session->pop_alerts(&alerts);
    for (lt::alert *a : alerts) {
        if (lt::alert_cast<lt::log_alert>(a) != nullptr
            || lt::alert_cast<lt::torrent_log_alert>(a) != nullptr) {
            try {
                std::string lm = a->message();
                if (!lm.empty()) {
                    g_session_logs.push_back(nowStamp() + " " + lm);
                    while (g_session_logs.size() > kMaxSessionLogs) g_session_logs.pop_front();
                }
            } catch (...) {}
            continue;
        }
        try {
            std::string am;
            if (a->what() != nullptr) { am = std::string(a->what()) + ": "; }
            am += a->message();
            g_recent_alerts.push_back(am);
            while (g_recent_alerts.size() > kMaxRecentAlerts) g_recent_alerts.pop_front();
        } catch (...) {}
        if (auto *sr = lt::alert_cast<lt::save_resume_data_alert>(a)) {
            int id = -1;
            for (const auto &kv : g_handles) {
                if (kv.second == sr->handle) { id = kv.first; break; }
            }
            if (id < 0) continue;
            auto rp = g_resume_path.find(id);
            if (rp == g_resume_path.end() || rp->second.empty()) continue;
            try {
                std::vector<char> buf = lt::write_resume_data_buf(sr->params);
                bool ok = writeFile(rp->second, buf.data(), buf.size());
                if (ok && sr->params.ti) {
                    auto tp = g_torrent_path.find(id);
                    if (tp != g_torrent_path.end() && !tp->second.empty()) {
                        std::vector<char> tbuf =
                            lt::write_torrent_file_buf(sr->params, lt::write_torrent_flags_t{});
                        writeFile(tp->second, tbuf.data(), tbuf.size());
                    }
                }
                g_resume_saved[id] = ok;
            } catch (const std::exception &e) {
                LOGE("write resume data failed: %{public}s", e.what());
                g_resume_saved[id] = false;
            }
        } else if (auto *sf = lt::alert_cast<lt::save_resume_data_failed_alert>(a)) {
            LOGE("save_resume_data failed: %{public}s", sf->error.message().c_str());
        } else if (auto *tr = lt::alert_cast<lt::tracker_reply_alert>(a)) {
            int id = findIdByHandle(tr->handle);
            if (id >= 0) {
                g_tracker_replies[id] += 1;
                g_last_err[id].clear();
            }
        } else if (auto *te = lt::alert_cast<lt::tracker_error_alert>(a)) {
            int id = findIdByHandle(te->handle);
            if (id >= 0) {
                g_tracker_errors[id] += 1;
                std::string m = te->error.message();
                char const *em = te->error_message();
                if (em != nullptr && *em != '\0') {
                    m += ": ";
                    m += em;
                }
                g_last_err[id] = m;
                LOGE("tracker error: %{public}s", m.c_str());
            }
        } else if (auto *se = lt::alert_cast<lt::session_error_alert>(a)) {
            LOGE("session_error: %{public}s", se->message().c_str());
            // libtorrent 在 wrap() 捕获异常后会 pause() 整个 session（所有 torrent 停摆）
            // 这里标记，Poll 里立刻 resume() 恢复
            g_need_session_resume = true;
        }
    }
}

static bool tcpReachTest(const char *host, int port, int timeoutMs, std::string &errOut);
static int bindTest(int type, const char *ip, int port, int *errOut);
static int pickListenPort(std::string &diag);
static std::string detectLocalIPv4();

// init(saveDir: string): boolean   （内部创建 resume/ 与 meta/ 子目录）
napi_value Init(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 1) return MakeBool(env, false);
    std::string saveDir = GetUtf8(env, args[0]);

    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_session != nullptr) {
        g_session->abort();
        delete g_session;
        g_session = nullptr;
    }
    g_handles.clear();
    g_magnet.clear();
    g_resume_path.clear();
    g_torrent_path.clear();
    g_resume_saved.clear();
    g_tracker_replies.clear();
    g_tracker_errors.clear();
    g_last_err.clear();
    g_recent_alerts.clear();
    g_infohash.clear();
    g_last_boost.clear();
    g_session_logs.clear();
    g_bind_diag.clear();
    g_local_ip.clear();
    g_listen_ifaces.clear();
    g_heal_tried = false;
    g_next_id = 1;
    g_save_dir = saveDir;

    ensureDir(saveDir);
    ensureDir(saveDir + "/resume");
    ensureDir(saveDir + "/meta");
    ensureDir(saveDir + "/logs");
    g_log_file = saveDir + "/logs/app.log";
    {
        struct stat lst {};
        if (::stat(g_log_file.c_str(), &lst) == 0 && lst.st_size > 512 * 1024) {
            ::unlink(g_log_file.c_str());
        }
    }
    g_log_file_on = true;
    LOGI("init start, saveDir=%{public}s", saveDir.c_str());

    try {
        lt::settings_pack pack;
        pack.set_int(lt::settings_pack::alert_mask,
                     lt::alert_category::status | lt::alert_category::error
                         | lt::alert_category::storage | lt::alert_category::tracker
                         | lt::alert_category::connect | lt::alert_category::dht
                         | lt::alert_category::session_log);
        // 尽量多拿 peer：所有 tracker / 所有 tier 都 announce
        pack.set_bool(lt::settings_pack::announce_to_all_trackers, true);
        pack.set_bool(lt::settings_pack::announce_to_all_tiers, true);
        pack.set_bool(lt::settings_pack::enable_dht, true);
        // bootstrap：域名 + 公共 DHT router 的 IP 兜底（部分网络对 BT 域名解析失败）
        pack.set_str(lt::settings_pack::dht_bootstrap_nodes,
                     "dht.libtorrent.org:25401,router.bittorrent.com:6881,router.utorrent.com:6881,"
                     "router.bitcomet.com:6881,dht.transmissionbt.com:6881,dht.aelitis.com:6881,"
                     "67.215.246.10:6881,87.98.162.88:6881,82.221.103.244:6881,130.79.128.5:6881");
        pack.set_int(lt::settings_pack::active_downloads, 4);
        // OHOS 沙箱：netlink 套接字 bind 返回 EACCES。libtorrent 的 ip_change_notifier 在
        // Linux/OHOS 走 netlink 分支，构造函数里 basic_raw_socket(ios, endpoint) 会 throw，
        // 异常从 session_impl::init() 的 run_all_updates() 冒出去 → wrap() 发 session_error_alert
        // 并 pause() 整个 session，且 init() 后半段的 reopen_listen_sockets() 不会执行 →
        // 会话没有任何监听 socket（UDP/TCP 都不通，DHT 无 socket，tracker 不 announce）。
        // 关掉 ip_notifier 即可避免这次 netlink bind。
        pack.set_bool(lt::settings_pack::enable_ip_notifier, false);
        // 沙箱可能拒绝绑定：自适应端口；全失败则不开监听（仅出站）
        std::string bindDiag;
        int lp = pickListenPort(bindDiag);
        g_listen_port = lp;
        g_bind_diag = bindDiag;
        g_local_ip = detectLocalIPv4();
        std::string ifaces;
        if (lp > 0) {
            // 0.0.0.0 需要枚举网卡展开；沙箱里 netlink 枚举可能失败 → 再显式加一个本机 IP
            ifaces = "0.0.0.0:" + std::to_string(lp);
            if (!g_local_ip.empty()) {
                ifaces += "," + g_local_ip + ":" + std::to_string(lp);
            }
        }
        g_listen_ifaces = ifaces;
        pack.set_str(lt::settings_pack::listen_interfaces, ifaces);
        pack.set_bool(lt::settings_pack::enable_lsd, false);
        pack.set_bool(lt::settings_pack::enable_upnp, false);
        pack.set_bool(lt::settings_pack::enable_natpmp, false);
        LOGI("listen port=%{public}d diag=%{public}s ip=%{public}s ifaces=%{public}s", lp,
             bindDiag.c_str(), g_local_ip.c_str(), ifaces.c_str());
        lt::session_params params(pack);
        g_session = new lt::session(std::move(params));
        LOGI("session created, saveDir=%{public}s", saveDir.c_str());
        return MakeBool(env, true);
    } catch (const std::exception &e) {
        LOGE("init failed: %{public}s", e.what());
        g_session = nullptr;
        return MakeBool(env, false);
    }
}

// addMagnet(uri: string): number   (-1 失败)
napi_value AddMagnet(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string uri = argc > 0 ? GetUtf8(env, args[0]) : std::string();

    std::lock_guard<std::mutex> lock(g_mutex);
    napi_value result = nullptr;
    if (g_session == nullptr) {
        napi_create_int32(env, -1, &result);
        return result;
    }
    try {
        lt::add_torrent_params atp = lt::parse_magnet_uri(uri);
        atp.save_path = g_save_dir;
        atp.flags |= lt::torrent_flags::auto_managed;
        atp.flags &= ~lt::torrent_flags::paused;   // libtorrent 2.x default_flags 含 paused，必须显式清除
        // libtorrent 2.x 不内置任何 tracker；磁力未带 tr 时补一组公共 tracker（已存在不重复）
        static const char *kDefaultTrackers[] = {
            "udp://tracker.opentrackr.org:1337/announce",
            "udp://open.stealth.si:80/announce",
            "udp://tracker.torrent.eu.org:451/announce",
            "udp://exodus.desync.com:6969/announce",
            "udp://tracker.openbittorrent.com:6969/announce",
            "udp://tracker.dler.org:6969/announce",
            "udp://tracker.internetwarriors.net:1337/announce",
            "udp://tracker.tiny-vps.com:6969/announce",
            "udp://opentor.org:2710/announce",
            "http://tracker.opentrackr.org:1337/announce",
            "https://tracker.torrent.eu.org:443/announce",
        };
        for (const char *t : kDefaultTrackers) {
            bool exists = false;
            for (const auto &u : atp.trackers) {
                if (u == t) { exists = true; break; }
            }
            if (!exists) atp.trackers.push_back(t);
        }
        std::string ihHex = infoHashHex(atp.info_hashes);
        lt::error_code ec;
        lt::torrent_handle h = g_session->add_torrent(std::move(atp), ec);
        if (ec) {
            LOGE("add_torrent failed: %{public}s", ec.message().c_str());
            napi_create_int32(env, -1, &result);
            return result;
        }
        const int id = g_next_id.fetch_add(1);
        g_handles[id] = h;
        g_magnet[id] = uri;
        g_infohash[id] = ihHex;
        g_last_boost[id] = 0;
        LOGI("addMagnet id=%{public}d ih=%{public}s", id, ihHex.c_str());
        g_resume_saved[id] = false;
        g_tracker_replies[id] = 0;
        g_tracker_errors[id] = 0;
        g_last_err[id].clear();
        napi_create_int32(env, id, &result);
        return result;
    } catch (const std::exception &e) {
        LOGE("AddMagnet exception: %{public}s", e.what());
        napi_create_int32(env, -1, &result);
        return result;
    }
}

// restoreTask(resumePath: string): number   (-1 失败)
napi_value RestoreTask(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string path = argc > 0 ? GetUtf8(env, args[0]) : std::string();

    std::lock_guard<std::mutex> lock(g_mutex);
    napi_value result = nullptr;
    if (g_session == nullptr) {
        napi_create_int32(env, -1, &result);
        return result;
    }
    std::vector<char> buf;
    if (!readFile(path, buf)) {
        napi_create_int32(env, -1, &result);
        return result;
    }
    try {
        lt::error_code ec;
        lt::add_torrent_params atp = lt::read_resume_data(
            lt::span<char const>(buf.data(), static_cast<std::ptrdiff_t>(buf.size())), ec);
        if (ec) {
            LOGE("read_resume_data failed: %{public}s", ec.message().c_str());
            napi_create_int32(env, -1, &result);
            return result;
        }
        atp.save_path = g_save_dir;
        atp.flags |= lt::torrent_flags::auto_managed;
        atp.flags &= ~lt::torrent_flags::paused;   // libtorrent 2.x default_flags 含 paused，必须显式清除
        std::string ihHex = infoHashHex(atp.info_hashes);
        lt::error_code ec2;
        lt::torrent_handle h = g_session->add_torrent(std::move(atp), ec2);
        if (ec2) {
            LOGE("restore add_torrent failed: %{public}s", ec2.message().c_str());
            napi_create_int32(env, -1, &result);
            return result;
        }
        const int id = g_next_id.fetch_add(1);
        g_handles[id] = h;
        g_infohash[id] = ihHex;
        g_last_boost[id] = 0;
        g_resume_saved[id] = true;
        LOGI("restoreTask id=%{public}d ih=%{public}s path=%{public}s", id, ihHex.c_str(), path.c_str());
        napi_create_int32(env, id, &result);
        return result;
    } catch (const std::exception &e) {
        LOGE("RestoreTask exception: %{public}s", e.what());
        napi_create_int32(env, -1, &result);
        return result;
    }
}

// setFilePriority(taskId: number, idxs: number[], prio: number): boolean
// idxs 为空数组 → 全部文件 default_priority；否则仅 idxs 为 prio，其余 dont_download
// prio: 0=dont_download, 1=default_priority, 2=top_priority
napi_value SetFilePriority(napi_env env, napi_callback_info info)
{
    size_t argc = 3;
    napi_value args[3];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t id = 0;
    if (argc > 0) napi_get_value_int32(env, args[0], &id);
    std::vector<int> idxs;
    if (argc > 1) idxs = GetIntArray(env, args[1]);
    int32_t prio = 1;
    if (argc > 2) napi_get_value_int32(env, args[2], &prio);

    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_handles.find(id);
    if (it == g_handles.end()) return MakeBool(env, false);
    try {
        std::shared_ptr<const lt::torrent_info> ti = it->second.torrent_file();
        if (!ti) return MakeBool(env, false);
        const int n = ti->files().num_files();
        if (n <= 0) return MakeBool(env, false);
        lt::download_priority_t p = lt::default_priority;
        if (prio <= 0) p = lt::dont_download;
        else if (prio >= 2) p = lt::top_priority;
        std::vector<lt::download_priority_t> pr(static_cast<size_t>(n), p);
        if (!idxs.empty()) {
            pr.assign(static_cast<size_t>(n), lt::dont_download);
            for (int idx : idxs) {
                if (idx >= 0 && idx < n) pr[static_cast<size_t>(idx)] = p;
            }
        }
        it->second.prioritize_files(pr);
        return MakeBool(env, true);
    } catch (const std::exception &e) {
        LOGE("SetFilePriority exception: %{public}s", e.what());
        return MakeBool(env, false);
    }
}

// saveState(taskId: number, resumePath: string, torrentPath: string): boolean
napi_value SaveState(napi_env env, napi_callback_info info)
{
    size_t argc = 3;
    napi_value args[3];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t id = 0;
    if (argc > 0) napi_get_value_int32(env, args[0], &id);
    std::string resumePath = argc > 1 ? GetUtf8(env, args[1]) : std::string();
    std::string torrentPath = argc > 2 ? GetUtf8(env, args[2]) : std::string();

    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_handles.find(id);
    if (it == g_handles.end() || g_session == nullptr) return MakeBool(env, false);
    g_resume_path[id] = resumePath;
    g_torrent_path[id] = torrentPath;
    g_resume_saved[id] = false;
    try {
        it->second.save_resume_data(
            lt::torrent_handle::flush_disk_cache | lt::torrent_handle::save_info_dict);
        return MakeBool(env, true);
    } catch (const std::exception &e) {
        LOGE("save_resume_data exception: %{public}s", e.what());
        return MakeBool(env, false);
    }
}

// poll(): string (JSON 数组)
napi_value Poll(napi_env env, napi_callback_info)
{
    std::string out = "[";
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        processAlertsLocked();
        if (g_need_session_resume) {
            g_need_session_resume = false;
            if (g_session != nullptr) {
                try {
                    g_session->resume();
                    bool listening = false;
                    try { listening = g_session->is_listening(); } catch (...) {}
                    LOGI("session resumed after session_error (listening=%{public}d)",
                         listening ? 1 : 0);
                    if (!listening && !g_heal_tried) {
                        g_heal_tried = true;
                        // init() 被异常中断过 → reopen_listen_sockets() 没跑；改一个会触发
                        // apply_settings_pack_impl→reopen_listen_sockets 的无害开关
                        lt::settings_pack hp;
                        hp.set_bool(lt::settings_pack::proxy_peer_connections, true);
                        g_session->apply_settings(hp);
                        LOGI("not listening -> forced reopen_listen_sockets");
                    }
                } catch (...) {}
            }
        }
        bool first = true;
        for (const auto &kv : g_handles) {
            try {
                lt::torrent_status st = kv.second.status();
                if (!st.has_metadata) {
                    auto ib = g_last_boost.find(kv.first);
                    long long last = ib == g_last_boost.end() ? 0 : ib->second;
                    long long nowT = nowMs();
                    if (nowT - last > 15000) {
                        g_last_boost[kv.first] = nowT;
                        try {
                            kv.second.force_reannounce(0, -1);
                            kv.second.force_dht_announce();
                            LOGI("task %{public}d: no metadata -> force reannounce + dht announce",
                                 kv.first);
                        } catch (...) {}
                    }
                }
                if (!first) out += ",";
                first = false;
                bool rs = false;
                auto it = g_resume_saved.find(kv.first);
                if (it != g_resume_saved.end()) rs = it->second;
                int trr = 0;
                int tre = 0;
                std::string le;
                auto ir = g_tracker_replies.find(kv.first);
                if (ir != g_tracker_replies.end()) trr = ir->second;
                auto ie = g_tracker_errors.find(kv.first);
                if (ie != g_tracker_errors.end()) tre = ie->second;
                auto il = g_last_err.find(kv.first);
                if (il != g_last_err.end()) le = il->second;
                int trk = 0;
                try { trk = static_cast<int>(kv.second.trackers().size()); } catch (...) {}
                out += statusToJson(kv.first, st, rs, trr, tre, le, trk);
            } catch (const std::exception &e) {
                LOGE("poll status exception: %{public}s", e.what());
            }
        }
    }
    out += "]";
    return MakeString(env, out);
}

// recentAlerts(): string  (JSON 数组：最近的 alert 文本，旧→新)
napi_value RecentAlerts(napi_env env, napi_callback_info)
{
    std::string out = "[";
    std::lock_guard<std::mutex> lock(g_mutex);
    processAlertsLocked();
    bool first = true;
    for (const auto &m : g_recent_alerts) {
        if (!first) out += ",";
        first = false;
        out += "\"" + jsonEscape(m) + "\"";
    }
    out += "]";
    return MakeString(env, out);
}

// netCheck(): string  —— 一次简单的出站 TCP 连通性自检（DNS + connect 4s）
static bool tcpReachTest(const char *host, int port, int timeoutMs, std::string &errOut)
{
    struct addrinfo hints {};
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    struct addrinfo *res = nullptr;
    char portStr[16];
    std::snprintf(portStr, sizeof(portStr), "%d", port);
    int rc = getaddrinfo(host, portStr, &hints, &res);
    if (rc != 0 || res == nullptr) {
        if (res != nullptr) freeaddrinfo(res);
        errOut = std::string("dns: ") + gai_strerror(rc);
        return false;
    }
    bool ok = false;
    bool timedOut = false;
    for (auto *ai = res; ai != nullptr && !ok; ai = ai->ai_next) {
        int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { errOut = std::string("socket_err: ") + strerror(errno); continue; }
        int fl = fcntl(fd, F_GETFL, 0);
        fcntl(fd, F_SETFL, fl | O_NONBLOCK);
        int c = connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (c == 0) {
            ok = true;
        } else if (errno == EINPROGRESS) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(fd, &wfds);
            struct timeval tv {};
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;
            int sel = select(fd + 1, nullptr, &wfds, nullptr, &tv);
            if (sel > 0) {
                int soerr = 0;
                socklen_t elen = sizeof(soerr);
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &elen);
                if (soerr == 0) { ok = true; }
                else { errOut = std::string("connect_err: ") + strerror(soerr); }
            } else if (sel == 0) {
                timedOut = true;
                errOut = "timeout";
            } else {
                errOut = std::string("select_err: ") + strerror(errno);
            }
        } else {
            errOut = std::string("connect_err: ") + strerror(errno);
        }
        close(fd);
    }
    freeaddrinfo(res);
    if (!ok) {
        if (timedOut) errOut = "timeout";
        else if (errOut.empty()) errOut = "unknown";
    }
    return ok;
}

// 尝试 bind（TCP 还会 listen）；成功返回分配的端口（>0），失败返回 -1 并写 errno
static int bindTest(int type, const char *ip, int port, int *errOut)
{
    int fd = socket(AF_INET, type, 0);
    if (fd < 0) { if (errOut) *errOut = errno; return -1; }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<unsigned short>(port));
    if (ip != nullptr) inet_pton(AF_INET, ip, &a.sin_addr);
    if (bind(fd, reinterpret_cast<struct sockaddr *>(&a), sizeof(a)) != 0) {
        if (errOut) *errOut = errno;
        close(fd);
        return -1;
    }
    if (type == SOCK_STREAM) {
        if (listen(fd, 4) != 0) {
            if (errOut) *errOut = errno;
            close(fd);
            return -1;
        }
    }
    int assigned = port;
    if (port == 0) {
        socklen_t len = sizeof(a);
        if (getsockname(fd, reinterpret_cast<struct sockaddr *>(&a), &len) == 0) {
            assigned = static_cast<int>(ntohs(a.sin_port));
        }
    }
    close(fd);
    return assigned;
}

// 本机 IPv4 探测：UDP connect（不发包）+ getsockname，不依赖 netlink/getifaddrs
std::string detectLocalIPv4()
{
    const char *targets[] = {"8.8.8.8", "223.5.5.5", "114.114.114.114"};
    for (const char *t : targets) {
        int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) continue;
        struct sockaddr_in dst {};
        dst.sin_family = AF_INET;
        dst.sin_port = htons(53);
        if (inet_pton(AF_INET, t, &dst.sin_addr) != 1) { ::close(fd); continue; }
        if (::connect(fd, reinterpret_cast<struct sockaddr *>(&dst), sizeof(dst)) == 0) {
            struct sockaddr_in src {};
            socklen_t slen = sizeof(src);
            if (::getsockname(fd, reinterpret_cast<struct sockaddr *>(&src), &slen) == 0
                && src.sin_family == AF_INET) {
                char ip[64];
                if (inet_ntop(AF_INET, &src.sin_addr, ip, sizeof(ip)) != nullptr) {
                    std::string out(ip);
                    if (!out.empty() && out != "0.0.0.0" && out != "127.0.0.1") {
                        ::close(fd);
                        return out;
                    }
                }
            }
        }
        ::close(fd);
    }
    return std::string();
}

// 自适应选监听端口：6881 → 51413 → 16881 → 40000 → 49500 → 临时端口；全失败返回 -1
static int pickListenPort(std::string &diag)
{
    static const int cands[] = {6881, 51413, 16881, 40000, 49500};
    for (int c : cands) {
        int e = 0;
        int r = bindTest(SOCK_STREAM, "0.0.0.0", c, &e);
        if (r > 0) { diag += std::to_string(c) + ":ok "; return r; }
        diag += std::to_string(c) + ":e" + std::to_string(e) + " ";
    }
    int e = 0;
    int r = bindTest(SOCK_STREAM, "0.0.0.0", 0, &e);
    if (r > 0) { diag += "eph:ok "; return r; }
    diag += std::string("eph:e") + std::to_string(e) + " ";
    return -1;
}

napi_value NetCheck(napi_env env, napi_callback_info)
{
    std::string out;
    std::string err;
    bool ok = tcpReachTest("www.baidu.com", 443, 4000, err);
    out = ok ? "ok(tcp443)" : ("fail(" + err + ")");

    out += " | bind ";
    struct BindCase { int type; const char *ip; int port; const char *name; };
    BindCase cases[] = {
        {SOCK_STREAM, "0.0.0.0", 6881, "t6881"},
        {SOCK_STREAM, "0.0.0.0", 50000, "t50000"},
        {SOCK_STREAM, "0.0.0.0", 0, "t0"},
        {SOCK_STREAM, "127.0.0.1", 0, "lo0"},
        {SOCK_DGRAM, "0.0.0.0", 0, "u0"},
    };
    for (const auto &bc : cases) {
        int e = 0;
        int r = bindTest(bc.type, bc.ip, bc.port, &e);
        out += bc.name;
        out += (r > 0) ? "=ok " : ("=e" + std::to_string(e) + " ");
    }

    out += "| dns ";
    const char *hosts[] = {"tracker.opentrackr.org", "router.bittorrent.com"};
    for (const char *h : hosts) {
        struct addrinfo hints {};
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_family = AF_UNSPEC;
        struct addrinfo *res = nullptr;
        int rc = getaddrinfo(h, "80", &hints, &res);
        out += h;
        out += (rc == 0 && res != nullptr) ? "=ok " : "=no ";
        if (res != nullptr) freeaddrinfo(res);
    }
    out += "| lp=" + std::to_string(g_listen_port);
    if (g_session != nullptr) {
        out += " paused=" + std::to_string(g_session->is_paused() ? 1 : 0);
        bool lis = false;
        try { lis = g_session->is_listening(); } catch (...) {}
        out += " lis=" + std::to_string(lis ? 1 : 0);
    }
    out += " ip=" + g_local_ip;
    g_last_netcheck = out;
    return MakeString(env, out);
}

// 生成文件列表 JSON 数组（需持有 g_mutex）
static std::string filesArrayJson(lt::torrent_handle const &h, bool *hasMetaOut, bool *okOut,
                                  std::string *errOut, int *countOut)
{
    std::ostringstream ss;
    ss << "[";
    bool hasMeta = false;
    bool ok = false;
    int count = 0;
    std::string err;
    try {
        lt::torrent_status st = h.status();
        hasMeta = st.has_metadata;
        if (!hasMeta) {
            err = "metadata not available";
        } else {
            std::shared_ptr<const lt::torrent_info> ti = h.torrent_file();
            if (!ti) {
                err = "torrent_file() is null";
            } else {
                const lt::file_storage &fs = ti->files();
                const int n = fs.num_files();
                for (int i = 0; i < n; ++i) {
                    lt::file_index_t fi(i);
                    if (i) ss << ",";
                    ss << "{\"index\":" << i
                       << ",\"path\":\"" << jsonEscape(fs.file_path(fi)) << "\""
                       << ",\"size\":" << fs.file_size(fi)
                       << "}";
                }
                ok = true;
                count = n;
            }
        }
    } catch (const std::exception &e) {
        err = std::string("exception: ") + e.what();
    }
    ss << "]";
    if (hasMetaOut) *hasMetaOut = hasMeta;
    if (okOut) *okOut = ok;
    if (errOut) *errOut = err;
    if (countOut) *countOut = count;
    return ss.str();
}

// listFiles(taskId: number): string
// JSON 对象: {"ok":bool,"hasMeta":bool,"count":N,"files":[{"index","path","size"}],"error":"..."}
napi_value ListFiles(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t id = 0;
    if (argc > 0) napi_get_value_int32(env, args[0], &id);

    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_handles.find(id);
    if (it == g_handles.end()) {
        return MakeString(env,
            std::string("{\"ok\":false,\"hasMeta\":false,\"count\":0,\"files\":[],"
                        "\"error\":\"no such task\"}"));
    }
    bool hasMeta = false;
    bool ok = false;
    int count = 0;
    std::string err;
    std::string files = filesArrayJson(it->second, &hasMeta, &ok, &err, &count);
    std::ostringstream ss;
    ss << "{\"ok\":" << (ok ? "true" : "false")
       << ",\"hasMeta\":" << (hasMeta ? "true" : "false")
       << ",\"count\":" << count
       << ",\"files\":" << files
       << ",\"error\":\"" << jsonEscape(err) << "\"}";
    return MakeString(env, ss.str());
}

// exportLog(path: string): string —— 汇总诊断信息写入 path（并返回内容）
napi_value ExportLog(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string path = argc > 0 ? GetUtf8(env, args[0]) : std::string();

    std::string content;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        processAlertsLocked();
        std::ostringstream ss;
        ss << "==== ohos-magnet 诊断日志 ====\n";
        ss << "time: " << nowStamp() << "\n";
        ss << "libtorrent: " << LIBTORRENT_VERSION << "\n";
        ss << "saveDir: " << g_save_dir << "\n";
        ss << "listenPort: " << g_listen_port << "  bindDiag: " << g_bind_diag << "\n";
        ss << "localIp: " << g_local_ip << "  listenIfaces: " << g_listen_ifaces << "\n";
        if (g_session != nullptr) {
            ss << "sessionPaused: " << (g_session->is_paused() ? 1 : 0);
            try { ss << "  isListening: " << (g_session->is_listening() ? 1 : 0); } catch (...) {}
            ss << "\n";
        } else {
            ss << "session: null\n";
        }
        ss << "netCheck: " << g_last_netcheck << "\n";
        ss << "tasks: " << g_handles.size() << "\n";

        ss << "\n---- 任务明细 ----\n";
        for (const auto &kv : g_handles) {
            try {
                const int id = kv.first;
                lt::torrent_status st = kv.second.status();
                std::string ih;
                auto iit = g_infohash.find(id);
                if (iit != g_infohash.end()) ih = iit->second;
                int trr = 0, tre = 0, rs = 0;
                std::string le;
                auto ir = g_tracker_replies.find(id);
                if (ir != g_tracker_replies.end()) trr = ir->second;
                auto ie = g_tracker_errors.find(id);
                if (ie != g_tracker_errors.end()) tre = ie->second;
                auto isv = g_resume_saved.find(id);
                if (isv != g_resume_saved.end() && isv->second) rs = 1;
                auto ierr = g_last_err.find(id);
                if (ierr != g_last_err.end()) le = ierr->second;
                std::vector<lt::announce_entry> trs;
                try { trs = kv.second.trackers(); } catch (...) {}
                int trk = static_cast<int>(trs.size());
                ss << "#" << id << "  ih=" << ih << "\n";
                ss << "  name=" << st.name << "\n";
                ss << "  state=" << stateName(st)
                   << "  hasMeta=" << (st.has_metadata ? 1 : 0)
                   << "  paused=" << (st.paused ? 1 : 0)
                   << "  total=" << st.total
                   << "  done=" << st.total_done
                   << "  downRate=" << st.download_payload_rate
                   << "  peers=" << st.num_peers
                   << "  seeds=" << st.num_seeds << "\n";
                ss << "  trackers=" << trk << "  trkOk=" << trr << "  trkErr=" << tre
                   << "  resumeSaved=" << rs << "  lastErr=" << le << "\n";
                for (size_t k = 0; k < trs.size() && k < 24; ++k) {
                    ss << "    - " << trs[k].url
                       << "  verified=" << (trs[k].verified ? 1 : 0)
                       << "  tier=" << static_cast<int>(trs[k].tier) << "\n";
                }
                bool hm = false, okf = false;
                int cnt = 0;
                std::string ferr;
                std::string fj = filesArrayJson(kv.second, &hm, &okf, &ferr, &cnt);
                if (okf) {
                    ss << "  files(" << cnt << "): " << fj << "\n";
                } else {
                    ss << "  files: unavailable (" << ferr << ")\n";
                }
            } catch (const std::exception &e) {
                ss << "  <exception " << e.what() << ">\n";
            }
        }

        ss << "\n---- 最近告警 (" << g_recent_alerts.size() << ") ----\n";
        for (const auto &m : g_recent_alerts) ss << m << "\n";

        ss << "\n---- session_log (" << g_session_logs.size() << ") ----\n";
        for (const auto &m : g_session_logs) ss << m << "\n";

        ss << "\n---- app_log ----\n";
        {
            std::lock_guard<std::mutex> lk(g_log_mutex);
            size_t startAt = g_logs.size() > 600 ? g_logs.size() - 600 : 0;
            for (size_t i = startAt; i < g_logs.size(); ++i) ss << g_logs[i] << "\n";
        }
        content = ss.str();
    }

    bool wrote = false;
    if (!path.empty()) {
        auto slash = path.find_last_of('/');
        if (slash != std::string::npos && slash > 0) {
            ensureDir(path.substr(0, slash));
        }
        wrote = writeFile(path, content.data(), content.size());
        LOGI("exportLog wrote=%{public}d bytes=%{public}zu path=%{public}s", wrote ? 1 : 0,
             content.size(), path.c_str());
        if (wrote) {
            content += "\n[wrote " + path + "]\n";
        } else {
            content += "\n[ERROR] 日志文件写入失败: " + path + "\n";
        }
    }
    return MakeString(env, content);
}

// addTorrentBuffer(buf: ArrayBuffer): string
// 从 .torrent 文件内容直接添加（立即可用，元数据/文件列表无需从网络获取）
// 返回 JSON: {"ok":bool,"id":N,"infoHash":"...","name":"...","error":"..."}
napi_value AddTorrentBuffer(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    std::string out =
        "{\"ok\":false,\"id\":-1,\"infoHash\":\"\",\"name\":\"\",\"error\":\"bad arg\"}";
    if (argc < 1) return MakeString(env, out);

    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_session == nullptr) {
        return MakeString(env, std::string(
            "{\"ok\":false,\"id\":-1,\"infoHash\":\"\",\"name\":\"\",\"error\":\"session null\"}"));
    }
    void *data = nullptr;
    size_t len = 0;
    if (napi_get_arraybuffer_info(env, args[0], &data, &len) != napi_ok || data == nullptr
        || len < 16) {
        return MakeString(env, std::string(
            "{\"ok\":false,\"id\":-1,\"infoHash\":\"\",\"name\":\"\",\"error\":\"invalid buffer\"}"));
    }
    try {
        lt::add_torrent_params atp = lt::load_torrent_buffer(
            lt::span<char const>(static_cast<char const *>(data), static_cast<std::ptrdiff_t>(len)));
        atp.save_path = g_save_dir;
        atp.flags |= lt::torrent_flags::auto_managed;
        atp.flags &= ~lt::torrent_flags::paused;
        std::string ihHex = infoHashHex(atp.info_hashes);
        std::string nm;
        if (atp.ti) nm = atp.ti->name();
        lt::error_code ec;
        lt::torrent_handle h = g_session->add_torrent(std::move(atp), ec);
        if (ec) {
            LOGE("addTorrentBuffer add_torrent failed: %{public}s", ec.message().c_str());
            std::ostringstream es;
            es << "{\"ok\":false,\"id\":-1,\"infoHash\":\"\",\"name\":\"\",\"error\":\""
               << jsonEscape(ec.message()) << "\"}";
            return MakeString(env, es.str());
        }
        const int id = g_next_id.fetch_add(1);
        g_handles[id] = h;
        g_magnet[id] = "";
        g_infohash[id] = ihHex;
        g_last_boost[id] = 0;
        g_resume_saved[id] = false;
        g_tracker_replies[id] = 0;
        g_tracker_errors[id] = 0;
        g_last_err[id].clear();
        LOGI("addTorrentBuffer id=%{public}d ih=%{public}s name=%{public}s", id, ihHex.c_str(),
             nm.c_str());
        std::ostringstream os;
        os << "{\"ok\":true,\"id\":" << id << ",\"infoHash\":\"" << ihHex << "\",\"name\":\""
           << jsonEscape(nm) << "\",\"error\":\"\"}";
        return MakeString(env, os.str());
    } catch (const std::exception &e) {
        LOGE("addTorrentBuffer exception: %{public}s", e.what());
        std::ostringstream es;
        es << "{\"ok\":false,\"id\":-1,\"infoHash\":\"\",\"name\":\"\",\"error\":\""
           << jsonEscape(e.what()) << "\"}";
        return MakeString(env, es.str());
    }
}

napi_value Pause(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t id = 0;
    if (argc > 0) napi_get_value_int32(env, args[0], &id);
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_handles.find(id);
    if (it != g_handles.end()) {
        it->second.unset_flags(lt::torrent_flags::auto_managed);
        it->second.pause();
    }
    return nullptr;
}

napi_value Resume(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t id = 0;
    if (argc > 0) napi_get_value_int32(env, args[0], &id);
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_handles.find(id);
    if (it != g_handles.end()) {
        it->second.set_flags(lt::torrent_flags::auto_managed);
        it->second.resume();
    }
    return nullptr;
}

napi_value Remove(napi_env env, napi_callback_info info)
{
    size_t argc = 2;
    napi_value args[2];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t id = 0;
    bool del = false;
    if (argc > 0) napi_get_value_int32(env, args[0], &id);
    if (argc > 1) napi_get_value_bool(env, args[1], &del);
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_handles.find(id);
    if (it != g_handles.end() && g_session != nullptr) {
        g_session->remove_torrent(it->second,
                                  del ? lt::session_handle::delete_files : lt::remove_flags_t{});
        g_handles.erase(it);
        g_magnet.erase(id);
        g_resume_path.erase(id);
        g_torrent_path.erase(id);
        g_resume_saved.erase(id);
        g_tracker_replies.erase(id);
        g_tracker_errors.erase(id);
        g_last_err.erase(id);
        g_infohash.erase(id);
        g_last_boost.erase(id);
    }
    return nullptr;
}

napi_value Shutdown(napi_env env, napi_callback_info)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_session != nullptr) {
        g_session->abort();
        delete g_session;
        g_session = nullptr;
    }
    g_handles.clear();
    g_magnet.clear();
    g_resume_path.clear();
    g_torrent_path.clear();
    g_resume_saved.clear();
    g_tracker_replies.clear();
    g_tracker_errors.clear();
    g_last_err.clear();
    g_recent_alerts.clear();
    g_infohash.clear();
    g_last_boost.clear();
    g_session_logs.clear();
    g_listen_port = 0;
    return nullptr;
}

napi_value Version(napi_env env, napi_callback_info)
{
    return MakeString(env, LIBTORRENT_VERSION);
}

} // namespace

EXTERN_C_START
static napi_value InitModule(napi_env env, napi_value exports)
{
    napi_property_descriptor desc[] = {
        {"init",            nullptr, Init,            nullptr, nullptr, nullptr, napi_default, nullptr},
        {"addMagnet",       nullptr, AddMagnet,       nullptr, nullptr, nullptr, napi_default, nullptr},
        {"restoreTask",     nullptr, RestoreTask,     nullptr, nullptr, nullptr, napi_default, nullptr},
        {"setFilePriority", nullptr, SetFilePriority, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"saveState",       nullptr, SaveState,       nullptr, nullptr, nullptr, napi_default, nullptr},
        {"poll",            nullptr, Poll,            nullptr, nullptr, nullptr, napi_default, nullptr},
        {"listFiles",       nullptr, ListFiles,       nullptr, nullptr, nullptr, napi_default, nullptr},
        {"pause",           nullptr, Pause,           nullptr, nullptr, nullptr, napi_default, nullptr},
        {"resume",          nullptr, Resume,          nullptr, nullptr, nullptr, napi_default, nullptr},
        {"remove",          nullptr, Remove,          nullptr, nullptr, nullptr, napi_default, nullptr},
        {"shutdown",        nullptr, Shutdown,        nullptr, nullptr, nullptr, napi_default, nullptr},
        {"version",         nullptr, Version,         nullptr, nullptr, nullptr, napi_default, nullptr},
        {"recentAlerts",    nullptr, RecentAlerts,    nullptr, nullptr, nullptr, napi_default, nullptr},
        {"netCheck",        nullptr, NetCheck,        nullptr, nullptr, nullptr, napi_default, nullptr},
        {"exportLog",       nullptr, ExportLog,       nullptr, nullptr, nullptr, napi_default, nullptr},
        {"addTorrentBuffer", nullptr, AddTorrentBuffer, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);
    return exports;
}
EXTERN_C_END

static napi_module torrentModule = {
    .nm_version = 1,
    .nm_flags = 0,
    .nm_filename = nullptr,
    .nm_register_func = InitModule,
    .nm_modname = "torrent_napi",
    .nm_priv = nullptr,
    .reserved = {0},
};

extern "C" __attribute__((constructor)) void RegisterTorrentModule(void)
{
    napi_module_register(&torrentModule);
}
