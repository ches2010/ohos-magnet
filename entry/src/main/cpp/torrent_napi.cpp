// ohos-magnet · M1
// libtorrent <-> ArkTS NAPI 桥接（会话 / 加磁力 / 轮询 / 文件列表）
// 相比参考项目 magnetdown 的改进：
//   1. JSON 统一走 jsonEscape（修复 name 含引号导致 poll() 解析失败的 bug）
//   2. poll() 额外清空 alert 队列，避免积压
//   3. 增加 listFiles / shutdown / version；init 支持 listen_interfaces 与 DHT 配置
#include <cstdio>
#include <cstring>
#include <atomic>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <napi/native_api.h>
#include <hilog/log.h>

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/file_storage.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/version.hpp>

#undef LOG_DOMAIN
#undef LOG_TAG
#define LOG_DOMAIN 0xD001
#define LOG_TAG "MagnetNapi"
#define LOGI(fmt, ...) OH_LOG_Print(LOG_APP, LOG_INFO, LOG_DOMAIN, LOG_TAG, fmt, ##__VA_ARGS__)
#define LOGE(fmt, ...) OH_LOG_Print(LOG_APP, LOG_ERROR, LOG_DOMAIN, LOG_TAG, fmt, ##__VA_ARGS__)

namespace {

std::mutex g_mutex;
lt::session *g_session = nullptr;
std::string g_save_dir;
std::map<int, lt::torrent_handle> g_handles;
std::map<int, std::string> g_magnet;   // taskId -> 原始磁力（便于重启重加）
std::atomic<int> g_next_id{1};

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

const char *stateName(const lt::torrent_status &st)
{
    if (st.errc) return "error";
    if (st.paused) return "paused";
    switch (st.state) {
        case lt::torrent_status::checking_files:      return "queued";
        case lt::torrent_status::downloading_metadata: return "fetching_metadata";
        case lt::torrent_status::downloading:          return "downloading";
        case lt::torrent_status::finished:
        case lt::torrent_status::seeding:              return "completed";
        case lt::torrent_status::allocating:           return "queued";
        default:                                        return "queued";
    }
}

std::string statusToJson(int id, const lt::torrent_status &st)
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
       << ",\"error\":\"" << jsonEscape(st.errc ? st.errc.message() : "") << "\""
       << "}";
    return ss.str();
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

// init(saveDir: string): boolean
napi_value Init(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    if (argc < 1) {
        return MakeBool(env, false);
    }
    std::string saveDir = GetUtf8(env, args[0]);

    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_session != nullptr) {
        g_session->abort();
        delete g_session;
        g_session = nullptr;
    }
    g_handles.clear();
    g_magnet.clear();
    g_next_id = 1;
    g_save_dir = saveDir;

    try {
        lt::settings_pack pack;
        // libtorrent 2.x: alert_category::*；若用 1.2.x 改为 alert::status_notification | alert::error_notification
        pack.set_int(lt::settings_pack::alert_mask,
                     lt::alert_category::status | lt::alert_category::error);
        pack.set_bool(lt::settings_pack::enable_dht, true);
        pack.set_int(lt::settings_pack::active_downloads, 4);
        pack.set_str(lt::settings_pack::listen_interfaces, "0.0.0.0:6881");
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
        napi_create_int32(env, id, &result);
        return result;
    } catch (const std::exception &e) {
        LOGE("AddMagnet exception: %{public}s", e.what());
        napi_create_int32(env, -1, &result);
        return result;
    }
}

// poll(): string (JSON 数组)
napi_value Poll(napi_env env, napi_callback_info)
{
    std::string out = "[";
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_session != nullptr) {
            // 及时取走 alert，避免队列积压（M1 不影响状态展示；M2 将据此维护 piece 位图）
            std::vector<lt::alert *> alerts;
            g_session->pop_alerts(&alerts);
        }
        bool first = true;
        for (const auto &kv : g_handles) {
            try {
                lt::torrent_status st = kv.second.status();
                if (!first) {
                    out += ",";
                }
                first = false;
                out += statusToJson(kv.first, st);
            } catch (const std::exception &e) {
                LOGE("poll status exception: %{public}s", e.what());
            }
        }
    }
    out += "]";
    return MakeString(env, out);
}

// listFiles(taskId: number): string (JSON 数组，元数据未就绪返回 "[]")
napi_value ListFiles(napi_env env, napi_callback_info info)
{
    size_t argc = 1;
    napi_value args[1];
    napi_get_cb_info(env, info, &argc, args, nullptr, nullptr);
    int32_t id = 0;
    if (argc > 0) {
        napi_get_value_int32(env, args[0], &id);
    }
    std::string out = "[]";
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_handles.find(id);
    if (it != g_handles.end()) {
        try {
            std::shared_ptr<const lt::torrent_info> ti = it->second.torrent_file();
            if (ti) {
                const lt::file_storage &fs = ti->files();
                const int n = fs.num_files();
                std::ostringstream ss;
                ss << "[";
                for (int i = 0; i < n; ++i) {
                    lt::file_index_t fi(i);
                    if (i) ss << ",";
                    ss << "{\"index\":" << i
                       << ",\"path\":\"" << jsonEscape(fs.file_path(fi)) << "\""
                       << ",\"size\":" << fs.file_size(fi)
                       << "}";
                }
                ss << "]";
                out = ss.str();
            }
        } catch (const std::exception &e) {
            LOGE("listFiles exception: %{public}s", e.what());
        }
    }
    return MakeString(env, out);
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
        {"init",      nullptr, Init,      nullptr, nullptr, nullptr, napi_default, nullptr},
        {"addMagnet", nullptr, AddMagnet, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"poll",      nullptr, Poll,      nullptr, nullptr, nullptr, napi_default, nullptr},
        {"listFiles", nullptr, ListFiles, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"pause",     nullptr, Pause,     nullptr, nullptr, nullptr, napi_default, nullptr},
        {"resume",    nullptr, Resume,    nullptr, nullptr, nullptr, napi_default, nullptr},
        {"remove",    nullptr, Remove,    nullptr, nullptr, nullptr, napi_default, nullptr},
        {"shutdown",  nullptr, Shutdown,  nullptr, nullptr, nullptr, napi_default, nullptr},
        {"version",   nullptr, Version,   nullptr, nullptr, nullptr, napi_default, nullptr},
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
