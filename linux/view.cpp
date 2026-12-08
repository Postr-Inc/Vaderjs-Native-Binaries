// view.cpp
#include <webview/webview.h>
#include <libsoup/soup.h>
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <sqlite3.h>

#include "resources.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <queue>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using json = nlohmann::json;

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------
static webview::webview* g_wv = nullptr;
static SoupSession*       g_httpSession = nullptr;
static SoupServer*        g_embeddedServer = nullptr;
static std::string        g_appName = "Vader";
static std::string        g_appVersion = "1.0.0";
static std::string        g_appId = "com.vader.app";

// Event queue: native -> JS. Drained on the GTK main thread.
static std::mutex              g_eventMutex;
static std::queue<std::string> g_eventQueue;

// File watchers / process registry / db registry
static std::mutex                                        g_monitorMutex;
static std::unordered_map<std::string, GFileMonitor*>    g_monitors;
static std::atomic<int>                                  g_monitorSeq{0};

static std::mutex                                        g_processMutex;
static std::unordered_map<int, GPid>                     g_processes;
static std::atomic<int>                                  g_processSeq{0};

static std::mutex                                        g_dbMutex;
static std::unordered_map<int, sqlite3*>                 g_dbs;
static std::atomic<int>                                  g_dbSeq{0};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
static json parseJsonOr(const std::string& s, json fallback) {
    try { return json::parse(s); } catch (...) { return fallback; }
}

static std::string okJson(const json& v = json::object()) {
    json r = v.is_object() ? v : json::object();
    r["ok"] = true;
    return r.dump();
}
static std::string errJson(const std::string& msg) {
    return json{{"ok", false}, {"error", msg}}.dump();
}

// Marshal a lambda onto the GTK main thread.
static void onUi(std::function<void()> fn) {
    auto* heap = new std::function<void()>(std::move(fn));
    g_main_context_invoke(
        nullptr,
        [](gpointer p) -> gboolean {
            auto* f = static_cast<std::function<void()>*>(p);
            (*f)();
            delete f;
            return G_SOURCE_REMOVE;
        },
        heap);
}

// Emit an event to the JS side. Must be called with a JSON-serialisable payload.
static void emitEvent(const std::string& name, const json& payload) {
    if (!g_wv) return;
    std::string js =
        "window.__nativeEmit(" +
        json(name).dump() + "," +
        json(payload.dump()).dump() + ");";
    onUi([js] { if (g_wv) g_wv->eval(js); });
}

// Drain the event queue periodically (defensive — emitEvent already marshals).
static gboolean drainEvents(gpointer) {
    std::queue<std::string> local;
    {
        std::lock_guard<std::mutex> lk(g_eventMutex);
        std::swap(local, g_eventQueue);
    }
    while (!local.empty()) {
        if (g_wv) g_wv->eval(local.front());
        local.pop();
    }
    return G_SOURCE_CONTINUE;
}

// JS bootstrap installed before navigation. Provides nativeOn / __nativeEmit
// and a JSON-based calling convention.
static const char* kJsBridge = R"JS(
(function () {
  const handlers = new Map();
  window.__nativeEmit = (name, payload) => {
    const arr = handlers.get(name) || [];
    for (const fn of arr) {
      try { fn(JSON.parse(payload)); } catch (e) { console.error(e); }
    }
  };
  window.nativeOn = (name, fn) => {
    if (!handlers.has(name)) handlers.set(name, []);
    handlers.get(name).push(fn);
    return () => {
      const arr = handlers.get(name) || [];
      handlers.set(name, arr.filter(f => f !== fn));
    };
  };
  window.nativeCall = (fn, arg) => {
    // arg is any JSON-serialisable value; returns parsed JSON.
    if (typeof window[fn] !== 'function')
      return Promise.reject(new Error('no binding: ' + fn));
    return Promise.resolve(window[fn](JSON.stringify(arg || null)))
      .then(raw => { try { return JSON.parse(raw); } catch { return raw; } });
  };
})();
)JS";

// ---------------------------------------------------------------------------
// App paths (XDG)
// ---------------------------------------------------------------------------
static std::string envOr(const char* k, const std::string& fallback) {
    const char* v = std::getenv(k);
    return v ? std::string(v) : fallback;
}
static std::string homeDir() { return envOr("HOME", "."); }
static std::string xdgData() {
    return envOr("XDG_DATA_HOME", homeDir() + "/.local/share");
}
static std::string xdgConfig() {
    return envOr("XDG_CONFIG_HOME", homeDir() + "/.config");
}
static std::string xdgCache() {
    return envOr("XDG_CACHE_HOME", homeDir() + "/.cache");
}
static std::string appDataDir()   { return xdgData()   + "/" + g_appName; }
static std::string appConfigDir() { return xdgConfig() + "/" + g_appName; }
static std::string appCacheDir()  { return xdgCache()  + "/" + g_appName; }

static void ensureDir(const std::string& p) {
    std::error_code ec;
    fs::create_directories(p, ec);
}

// ---------------------------------------------------------------------------
// HTTP (shared persistent session)
// ---------------------------------------------------------------------------
static void initHttp() {
    if (!g_httpSession) g_httpSession = soup_session_new();
}

static std::string httpRequestInternal(const json& req) {
    initHttp();
    std::string method = req.value("method", "GET");
    std::string url    = req.value("url", "");
    std::string body   = req.value("body", "");
    std::string ctype  = req.value("contentType", "application/json");
    int timeoutSec     = req.value("timeout", 30);

    if (url.empty()) return errJson("missing url");

    SoupMessage* msg = soup_message_new(method.c_str(), url.c_str());
    if (!msg) return errJson("invalid url or method");

    if (!body.empty()) {
        GBytes* b = g_bytes_new(body.data(), body.size());
        soup_message_set_request_body_from_bytes(msg, ctype.c_str(), b);
        g_bytes_unref(b);
    }

    // Apply headers
    if (req.contains("headers") && req["headers"].is_object()) {
        SoupMessageHeaders* h = soup_message_get_request_headers(msg);
        for (auto& [k, v] : req["headers"].items())
            soup_message_headers_replace(h, k.c_str(), v.get<std::string>().c_str());
    }

    GError* err = nullptr;
    GBytes* resp = soup_session_send_and_read(g_httpSession, msg, nullptr, &err);

    json out;
    if (!resp) {
        out = json{{"ok", false}, {"error", err ? err->message : "unknown"}};
        if (err) g_error_free(err);
    } else {
        gsize n = 0;
        const char* p = static_cast<const char*>(g_bytes_get_data(resp, &n));
        out = json{
            {"ok", true},
            {"status", soup_message_get_status(msg)},
            {"body", std::string(p, n)}
        };
        // Return headers too
        SoupMessageHeaders* h = soup_message_get_response_headers(msg);
        json hs = json::object();
        soup_message_headers_foreach(
            h,
            [](const char* name, const char* value, gpointer ud) {
                static_cast<json*>(ud)->operator[](name) = value;
            },
            &hs);
        out["headers"] = hs;
        g_bytes_unref(resp);
    }
    g_object_unref(msg);
    (void)timeoutSec; // TODO: wire SoupSession timeout
    return out.dump();
}

// ---------------------------------------------------------------------------
// FS
// ---------------------------------------------------------------------------
static std::string fsRead(const json& a) {
    std::ifstream f(a.value("path", ""));
    if (!f) return errJson("cannot open");
    std::stringstream ss; ss << f.rdbuf();
    return okJson({{"data", ss.str()}});
}
static std::string fsWrite(const json& a) {
    std::ofstream f(a.value("path", ""), std::ios::binary);
    if (!f) return errJson("cannot open");
    const std::string& d = a.value("data", "");
    f.write(d.data(), d.size());
    return f ? okJson() : errJson("write failed");
}
static std::string fsExists(const json& a) {
    std::error_code ec;
    return okJson({{"exists", fs::exists(a.value("path", ""), ec)}});
}
static std::string fsListDir(const json& a) {
    std::error_code ec;
    fs::path p = a.value("path", ".");
    json entries = json::array();
    for (auto& e : fs::directory_iterator(p, ec)) {
        entries.push_back({
            {"name", e.path().filename().string()},
            {"path", e.path().string()},
            {"isDir", e.is_directory()},
            {"isFile", e.is_regular_file()}
        });
    }
    if (ec) return errJson(ec.message());
    return okJson({{"entries", entries}});
}
static std::string fsMkdir(const json& a) {
    std::error_code ec;
    bool ok = fs::create_directories(a.value("path", ""), ec);
    return ok || !ec ? okJson() : errJson(ec.message());
}
static std::string fsRemove(const json& a) {
    std::error_code ec;
    bool ok = a.value("recursive", false)
        ? fs::remove_all(a.value("path", ""), ec)
        : fs::remove(a.value("path", ""), ec);
    return ok || !ec ? okJson() : errJson(ec.message());
}
static std::string fsRename(const json& a) {
    std::error_code ec;
    fs::rename(a.value("from", ""), a.value("to", ""), ec);
    return ec ? errJson(ec.message()) : okJson();
}
static std::string fsCopy(const json& a) {
    std::error_code ec;
    fs::copy(
        a.value("from", ""), a.value("to", ""),
        a.value("recursive", false)
            ? fs::copy_options::recursive
            : fs::copy_options::none,
        ec);
    return ec ? errJson(ec.message()) : okJson();
}
static std::string fsStat(const json& a) {
    std::error_code ec;
    auto s = fs::status(a.value("path", ""), ec);
    if (ec) return errJson(ec.message());
    json out = {
        {"exists", fs::exists(s)},
        {"isDir", fs::is_directory(s)},
        {"isFile", fs::is_regular_file(s)}
    };
    if (fs::exists(s)) {
        auto fsz = fs::file_size(a.value("path", ""), ec);
        if (!ec) out["size"] = fsz;
        auto t = fs::last_write_time(a.value("path", ""), ec);
        if (!ec) out["mtime"] =
            std::chrono::duration_cast<std::chrono::seconds>(
                t.time_since_epoch()).count();
    }
    return okJson(out);
}

// fs.watch — GFileMonitor, emits "fs.change" events.
static gboolean onFileChanged(GFileMonitor*, GFile* file, GFile* other,
                              GFileMonitorEvent ev, gpointer) {
    char* path = g_file_get_path(file);
    char* other_path = other ? g_file_get_path(other) : nullptr;
    const char* kind = "changed";
    switch (ev) {
        case G_FILE_MONITOR_EVENT_CREATED: kind = "created"; break;
        case G_FILE_MONITOR_EVENT_DELETED: kind = "deleted"; break;
        case G_FILE_MONITOR_EVENT_CHANGED: kind = "changed"; break;
        case G_FILE_MONITOR_EVENT_RENAMED: kind = "renamed"; break;
        default: break;
    }
    emitEvent("fs.change", json{
        {"path", path ? path : ""},
        {"other", other_path ? other_path : ""},
        {"kind", kind}
    });
    g_free(path);
    g_free(other_path);
    return G_SOURCE_CONTINUE;
}

// ---------------------------------------------------------------------------
// Clipboard / notifications / dialogs
// ---------------------------------------------------------------------------
static std::string clipboardRead() {
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gchar* t = gtk_clipboard_wait_for_text(cb);
    std::string out = t ? t : "";
    g_free(t);
    return okJson({{"text", out}});
}
static std::string clipboardWrite(const json& a) {
    GtkClipboard* cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);
    gtk_clipboard_set_text(cb, a.value("text", "").c_str(), -1);
    return okJson();
}

// Show a desktop notification via GNotification (falls back silently).
static std::string notificationShow(const json& a) {
    GNotification* n = g_notification_new(a.value("title", "Vader").c_str());
    g_notification_set_body(n, a.value("body", "").c_str());
    GApplication* app = g_application_get_default();
    if (app) g_application_send_notification(app, g_appId.c_str(), n);
    g_object_unref(n);
    return okJson();
}

// Dialog helpers — must run on GTK thread, so we block until done.
struct DialogReq {
    std::string mode;
    json        args;
    json        result;
    bool        done = false;
    std::mutex  m;
    std::condition_variable cv;
};

static void runDialogOnUi(DialogReq* req) {
    GtkWidget* parent = nullptr; // could retrieve webview's GtkWindow
    if (req->mode == "openFile" || req->mode == "saveFile") {
        bool save = req->mode == "saveFile";
        GtkFileChooserNative* fc = gtk_file_chooser_native_new(
            save ? "Save File" : "Open File",
            GTK_WINDOW(parent),
            save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
            save ? "Save" : "Open", "Cancel");
        if (req->args.contains("title"))
            gtk_native_dialog_set_title(
                GTK_NATIVE_DIALOG(fc), req->args["title"].get<std::string>().c_str());
        int rc = gtk_native_dialog_run(GTK_NATIVE_DIALOG(fc));
        if (rc == GTK_RESPONSE_ACCEPT) {
            char* fn = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(fc));
            req->result = okJson({{"path", fn ? fn : ""}});
            g_free(fn);
        } else {
            req->result = okJson({{"path", nullptr}});
        }
        g_object_unref(fc);
    } else if (req->mode == "message") {
        GtkWidget* d = gtk_message_dialog_new(
            GTK_WINDOW(parent), GTK_DIALOG_MODAL,
            GTK_MESSAGE_INFO, GTK_BUTTONS_OK,
            "%s", req->args.value("message", "").c_str());
        gtk_window_set_title(GTK_WINDOW(d), req->args.value("title", "").c_str());
        gtk_dialog_run(GTK_DIALOG(d));
        gtk_widget_destroy(d);
        req->result = okJson();
    }
    req->done = true;
    req->cv.notify_all();
}

static std::string dialogCall(const std::string& mode, const json& a) {
    DialogReq req;
    req.mode = mode;
    req.args = a;
    onUi([&req] { runDialogOnUi(&req); });
    std::unique_lock<std::mutex> lk(req.m);
    req.cv.wait(lk, [&] { return req.done; });
    return req.result.dump();
}

// ---------------------------------------------------------------------------
// Process spawn (GSubprocess)
// ---------------------------------------------------------------------------
struct ProcWatch {
    int id;
    GPid pid;
    GSubprocess* proc;
};

static std::string processExec(const json& a) {
    GError* err = nullptr;
    std::vector<std::string> argvS;
    argvS.push_back(a.value("cmd", ""));
    for (auto& x : a.value("args", json::array())) argvS.push_back(x.get<std::string>());

    std::vector<const char*> argv;
    for (auto& s : argvS) argv.push_back(s.c_str());
    argv.push_back(nullptr);

    GSubprocessFlags flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                             G_SUBPROCESS_FLAGS_STDERR_PIPE;
    GSubprocess* p = g_subprocess_newv(argv.data(), flags, &err);
    if (!p) {
        std::string e = err ? err->message : "spawn failed";
        if (err) g_error_free(err);
        return errJson(e);
    }
    gchar *out = nullptr, *er = nullptr;
    g_subprocess_communicate_utf8(p, nullptr, nullptr, &out, &er, &err);
    json r{
        {"ok", true},
        {"exitCode", g_subprocess_get_exit_status(p)},
        {"stdout", out ? out : ""},
        {"stderr", er ? er : ""}
    };
    g_free(out); g_free(er); g_object_unref(p);
    if (err) { r = json{{"ok", false}, {"error", err->message}}; g_error_free(err); }
    return r.dump();
}

static gboolean onProcExit(GPid pid, gint status, gpointer data) {
    int id = GPOINTER_TO_INT(data);
    emitEvent("process.exit", json{{"id", id}, {"code", status}});
    {
        std::lock_guard<std::mutex> lk(g_processMutex);
        g_processes.erase(id);
    }
    g_spawn_close_pid(pid);
    return G_SOURCE_REMOVE;
}

static std::string processSpawn(const json& a) {
    GError* err = nullptr;
    std::vector<std::string> argvS;
    argvS.push_back(a.value("cmd", ""));
    for (auto& x : a.value("args", json::array())) argvS.push_back(x.get<std::string>());
    std::vector<const char*> argv;
    for (auto& s : argvS) argv.push_back(s.c_str());
    argv.push_back(nullptr);

    GPid pid;
    gboolean ok = g_spawn_async(
        a.value("cwd", (const char*)nullptr).empty()
            ? nullptr : a.value("cwd", "").c_str(),
        const_cast<gchar**>(argv.data()),
        nullptr,
        G_SPAWN_DO_NOT_REAP_CHILD,
        nullptr, nullptr,
        &pid, &err);
    if (!ok) {
        std::string e = err ? err->message : "spawn failed";
        if (err) g_error_free(err);
        return errJson(e);
    }
    int id = ++g_processSeq;
    {
        std::lock_guard<std::mutex> lk(g_processMutex);
        g_processes[id] = pid;
    }
    g_child_watch_add(pid, onProcExit, GINT_TO_POINTER(id));
    return okJson({{"id", id}, {"pid", (int)pid}});
}

// ---------------------------------------------------------------------------
// SQLite
// ---------------------------------------------------------------------------
static std::string dbOpen(const json& a) {
    std::string name = a.value("path", "");
    if (name.empty()) {
        ensureDir(appDataDir());
        name = appDataDir() + "/app.db";
    }
    sqlite3* db = nullptr;
    if (sqlite3_open(name.c_str(), &db) != SQLITE_OK)
        return errJson(sqlite3_errmsg(db));
    int id = ++g_dbSeq;
    { std::lock_guard<std::mutex> lk(g_dbMutex); g_dbs[id] = db; }
    return okJson({{"id", id}});
}
static std::string dbExec(const json& a) {
    int id = a.value("id", 0);
    std::string sql = a.value("sql", "");
    sqlite3* db = nullptr;
    { std::lock_guard<std::mutex> lk(g_dbMutex);
      auto it = g_dbs.find(id); if (it != g_dbs.end()) db = it->second; }
    if (!db) return errJson("unknown db");

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        return errJson(sqlite3_errmsg(db));

    // Bind positional params
    if (a.contains("params") && a["params"].is_array()) {
        int i = 1;
        for (auto& p : a["params"]) {
            if (p.is_null())              sqlite3_bind_null(stmt, i);
            else if (p.is_number_integer()) sqlite3_bind_int64(stmt, i, p.get<long long>());
            else if (p.is_number())        sqlite3_bind_double(stmt, i, p.get<double>());
            else                           sqlite3_bind_text(stmt, i, p.get<std::string>().c_str(), -1, SQLITE_TRANSIENT);
            i++;
        }
    }

    json rows = json::array();
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        json row = json::object();
        int cols = sqlite3_column_count(stmt);
        for (int c = 0; c < cols; c++) {
            const char* name = sqlite3_column_name(stmt, c);
            switch (sqlite3_column_type(stmt, c)) {
                case SQLITE_INTEGER: row[name] = sqlite3_column_int64(stmt, c); break;
                case SQLITE_FLOAT:   row[name] = sqlite3_column_double(stmt, c); break;
                case SQLITE_NULL:    row[name] = nullptr; break;
                default:             row[name] = (const char*)sqlite3_column_text(stmt, c); break;
            }
        }
        rows.push_back(row);
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE && rc != SQLITE_ROW)
        return errJson(sqlite3_errmsg(db));
    return okJson({
        {"rows", rows},
        {"lastInsertId", sqlite3_last_insert_rowid(db)},
        {"changes", sqlite3_changes(db)}
    });
}
static std::string dbClose(const json& a) {
    int id = a.value("id", 0);
    std::lock_guard<std::mutex> lk(g_dbMutex);
    auto it = g_dbs.find(id);
    if (it == g_dbs.end()) return errJson("unknown db");
    sqlite3_close(it->second);
    g_dbs.erase(it);
    return okJson();
}

// ---------------------------------------------------------------------------
// Window ops — use GtkWindow obtained from webview's GTK widget
// ---------------------------------------------------------------------------
static GtkWindow* getGtkWindow() {
    // webview has no public accessor; the top-level widget is the GtkWindow
    // of the current GtkApplication. Fallback to the default GtkWindow list.
    GList* wins = gtk_window_list_toplevels();
    GtkWindow* win = nullptr;
    for (GList* l = wins; l; l = l->next) {
        if (gtk_window_is_active(GTK_WINDOW(l->data))) {
            win = GTK_WINDOW(l->data);
            break;
        }
    }
    if (!win && wins) win = GTK_WINDOW(wins->data);
    g_list_free(wins);
    return win;
}

static void windowOp(const std::string& op, const json& a) {
    onUi([op, a] {
        GtkWindow* w = getGtkWindow();
        if (!w) return;
        if (op == "minimize")  gtk_window_iconify(w);
        else if (op == "maximize")   gtk_window_maximize(w);
        else if (op == "unmaximize") gtk_window_unmaximize(w);
        else if (op == "fullscreen") gtk_window_fullscreen(w);
        else if (op == "unfullscreen") gtk_window_unfullscreen(w);
        else if (op == "close")      gtk_window_close(w);
        else if (op == "center")     gtk_window_set_position(w, GTK_WIN_POS_CENTER);
        else if (op == "title")      gtk_window_set_title(w, a.value("title", "").c_str());
        else if (op == "alwaysOnTop") gtk_window_set_keep_above(w, a.value("value", true));
        else if (op == "resizable")  gtk_window_set_resizable(w, a.value("value", true));
        else if (op == "size")       gtk_window_resize(w, a.value("w", 1280), a.value("h", 720));
        else if (op == "minSize")    gtk_widget_set_size_request(
                                        GTK_WIDGET(w), a.value("w", 0), a.value("h", 0));
    });
}

// ---------------------------------------------------------------------------
// Bindings
// ---------------------------------------------------------------------------
static void registerBindings(webview::webview& w) {
    // ---- FS ----
    w.bind("fs.readFile",  [](std::string s) { return fsRead(parseJsonOr(s, {})); });
    w.bind("fs.writeFile", [](std::string s) { return fsWrite(parseJsonOr(s, {})); });
    w.bind("fs.exists",    [](std::string s) { return fsExists(parseJsonOr(s, {})); });
    w.bind("fs.listDir",   [](std::string s) { return fsListDir(parseJsonOr(s, {})); });
    w.bind("fs.mkdir",     [](std::string s) { return fsMkdir(parseJsonOr(s, {})); });
    w.bind("fs.remove",    [](std::string s) { return fsRemove(parseJsonOr(s, {})); });
    w.bind("fs.rename",    [](std::string s) { return fsRename(parseJsonOr(s, {})); });
    w.bind("fs.copy",      [](std::string s) { return fsCopy(parseJsonOr(s, {})); });
    w.bind("fs.stat",      [](std::string s) { return fsStat(parseJsonOr(s, {})); });
    w.bind("fs.watch",     [](std::string s) -> std::string {
        auto a = parseJsonOr(s, {});
        std::string path = a.value("path", "");
        if (path.empty()) return errJson("missing path");
        GFile* f = g_file_new_for_path(path.c_str());
        GError* err = nullptr;
        GFileMonitor* mon = g_file_monitor(f, G_FILE_MONITOR_NONE, nullptr, &err);
        g_object_unref(f);
        if (!mon) {
            std::string e = err ? err->message : "monitor failed";
            if (err) g_error_free(err);
            return errJson(e);
        }
        int id = ++g_monitorSeq;
        g_signal_connect(mon, "changed", G_CALLBACK(onFileChanged), nullptr);
        { std::lock_guard<std::mutex> lk(g_monitorMutex); g_monitors[std::to_string(id)] = mon; }
        return okJson({{"id", id}});
    });
    w.bind("fs.unwatch",   [](std::string s) -> std::string {
        auto a = parseJsonOr(s, {});
        std::string id = std::to_string(a.value("id", 0));
        std::lock_guard<std::mutex> lk(g_monitorMutex);
        auto it = g_monitors.find(id);
        if (it == g_monitors.end()) return errJson("unknown id");
        g_file_monitor_cancel(it->second);
        g_object_unref(it->second);
        g_monitors.erase(it);
        return okJson();
    });

    // ---- App paths ----
    w.bind("paths.appData",   [](std::string) { ensureDir(appDataDir());   return appDataDir(); });
    w.bind("paths.appConfig", [](std::string) { ensureDir(appConfigDir()); return appConfigDir(); });
    w.bind("paths.appCache",  [](std::string) { ensureDir(appCacheDir());  return appCacheDir(); });
    w.bind("paths.temp",      [](std::string) { return std::string(g_get_tmp_dir()); });
    w.bind("paths.home",      [](std::string) { return homeDir(); });
    w.bind("paths.cwd",       [](std::string) { return fs::current_path().string(); });

    // ---- HTTP ----
    w.bind("http.request", [](std::string s) {
        return httpRequestInternal(parseJsonOr(s, {}));
    });

    // ---- Dialogs ----
    w.bind("dialog.openFile", [](std::string s) { return dialogCall("openFile", parseJsonOr(s, {})); });
    w.bind("dialog.saveFile", [](std::string s) { return dialogCall("saveFile", parseJsonOr(s, {})); });
    w.bind("dialog.message",  [](std::string s) { return dialogCall("message",  parseJsonOr(s, {})); });

    // ---- Clipboard / notifications ----
    w.bind("clipboard.readText",  [](std::string)  { return clipboardRead(); });
    w.bind("clipboard.writeText", [](std::string s){ return clipboardWrite(parseJsonOr(s, {})); });
    w.bind("notification.show",   [](std::string s){ return notificationShow(parseJsonOr(s, {})); });

    // ---- Process ----
    w.bind("process.exec",  [](std::string s) { return processExec(parseJsonOr(s, {})); });
    w.bind("process.spawn", [](std::string s) { return processSpawn(parseJsonOr(s, {})); });
    w.bind("process.kill",  [](std::string s) -> std::string {
        auto a = parseJsonOr(s, {});
        int id = a.value("id", 0);
        std::lock_guard<std::mutex> lk(g_processMutex);
        auto it = g_processes.find(id);
        if (it == g_processes.end()) return errJson("unknown id");
        kill(it->second, SIGTERM);
        return okJson();
    });

    // ---- Shell ----
    w.bind("shell.openExternal", [](std::string url) -> std::string {
        GError* err = nullptr;
        gboolean ok = g_app_info_launch_default_for_uri(url.c_str(), nullptr, &err);
        if (err) g_error_free(err);
        return ok ? std::string("true") : std::string("false");
    });
    w.bind("shell.showInFolder", [](std::string p) -> std::string {
        try {
            fs::path t = fs::absolute(p);
            if (!fs::exists(t)) return "false";
            fs::path d = fs::is_directory(t) ? t : t.parent_path();
            GError* err = nullptr;
            gboolean ok = g_app_info_launch_default_for_uri(
                ("file://" + d.string()).c_str(), nullptr, &err);
            if (err) g_error_free(err);
            return ok ? std::string("true") : std::string("false");
        } catch (...) { return "false"; }
    });

    // ---- SQLite ----
    w.bind("db.open",  [](std::string s) { return dbOpen(parseJsonOr(s, {})); });
    w.bind("db.exec",  [](std::string s) { return dbExec(parseJsonOr(s, {})); });
    w.bind("db.close", [](std::string s) { return dbClose(parseJsonOr(s, {})); });

    // ---- KV store (disk-backed, atomic write) ----
    w.bind("store.get",    [](std::string s) -> std::string {
        auto a = parseJsonOr(s, {});
        std::string f = appConfigDir() + "/store.json";
        std::ifstream in(f);
        if (!in) return "null";
        json store = parseJsonOr(std::string(std::istreambuf_iterator<char>(in), {}), json::object());
        std::string k = a.value("key", "");
        if (!store.contains(k)) return "null";
        return store[k].dump();
    });
    w.bind("store.set",    [](std::string s) -> std::string {
        auto a = parseJsonOr(s, {});
        std::string f = appConfigDir() + "/store.json";
        ensureDir(appConfigDir());
        json store = json::object();
        { std::ifstream in(f); if (in) store = parseJsonOr(std::string(std::istreambuf_iterator<char>(in), {}), json::object()); }
        store[a.value("key", "")] = a.value("value", json(nullptr));
        std::string tmp = f + ".tmp";
        { std::ofstream out(tmp); if (!out) return errJson("write failed"); out << store.dump(); }
        std::error_code ec; fs::rename(tmp, f, ec);
        return okJson();
    });

    // ---- System ----
    w.bind("system.platform", [](std::string) { return std::string("linux"); });
    w.bind("system.arch",     [](std::string) {
#if defined(__x86_64__) || defined(_M_X64)
        return std::string("x64");
#elif defined(__aarch64__)
        return std::string("arm64");
#else
        return std::string("unknown");
#endif
    });
    w.bind("system.hostname", [](std::string) {
        char buf[256] = {0}; gethostname(buf, sizeof(buf)); return std::string(buf);
    });
    w.bind("system.username", [](std::string) {
        const char* u = g_get_user_name(); return u ? std::string(u) : "";
    });
    w.bind("system.version",  [](std::string) { return g_appVersion; });
    w.bind("system.appId",    [](std::string) { return g_appId; });

    // ---- Window ops ----
    w.bind("window.minimize",   [](std::string) { windowOp("minimize", {});   return std::string("true"); });
    w.bind("window.maximize",   [](std::string) { windowOp("maximize", {});   return std::string("true"); });
    w.bind("window.unmaximize", [](std::string) { windowOp("unmaximize", {}); return std::string("true"); });
    w.bind("window.fullscreen", [](std::string s) {
        auto a = parseJsonOr(s, {}); windowOp(a.value("value", true) ? "fullscreen" : "unfullscreen", a);
        return std::string("true");
    });
    w.bind("window.close",      [](std::string) { windowOp("close", {});      return std::string("true"); });
    w.bind("window.center",     [](std::string) { windowOp("center", {});     return std::string("true"); });
    w.bind("window.setTitle",   [](std::string s) { windowOp("title", parseJsonOr(s, {})); return std::string("true"); });
    w.bind("window.setSize",    [&w](std::string s) -> std::string {
        auto a = parseJsonOr(s, {});
        int W = a.value("w", 0), H = a.value("h", 0);
        if (W <= 0 || H <= 0) return "false";
        onUi([&w, W, H] { w.set_size(W, H, WEBVIEW_HINT_NONE); });
        return std::string("true");
    });

    // ---- Events channel API ----
    w.bind("events.emit", [](std::string s) -> std::string {
        auto a = parseJsonOr(s, {});
        emitEvent(a.value("name", ""), a.value("payload", json(nullptr)));
        return okJson();
    });
}

// ---------------------------------------------------------------------------
// Embedded resource server (unchanged behaviour, kept intact)
// ---------------------------------------------------------------------------
#if !VADER_DEV
static void serveEmbeddedResource(SoupServer*, SoupServerMessage* message,
                                  const char* path, GHashTable*, gpointer) {
    std::string rp = path ? path : "/";
    if (rp.empty() || rp == "/") rp = "index.html";
    else if (rp.front() == '/') rp.erase(0, 1);
    if (!rp.empty() && rp.back() == '/') rp += "index.html";

    const EmbeddedResource* res = findResource(rp);
    if (!res && rp.find('.') == std::string::npos) res = findResource("index.html");
    if (!res) {
        static const char nf[] = "Not Found";
        soup_server_message_set_status(message, SOUP_STATUS_NOT_FOUND, nullptr);
        soup_server_message_set_response(message, "text/plain",
            SOUP_MEMORY_STATIC, nf, sizeof(nf) - 1);
        return;
    }
    soup_server_message_set_status(message, SOUP_STATUS_OK, nullptr);
    soup_server_message_set_response(message, res->mimeType, SOUP_MEMORY_COPY,
        reinterpret_cast<const char*>(res->data), res->size);
}
static SoupServer* startEmbeddedResourceServer() {
    SoupServer* s = soup_server_new(nullptr, nullptr);
    soup_server_add_handler(s, nullptr, serveEmbeddedResource, nullptr, nullptr);
    GError* err = nullptr;
    if (!soup_server_listen_local(s, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &err)) {
        std::cerr << "server failed: " << (err ? err->message : "?") << '\n';
        if (err) g_error_free(err);
        g_object_unref(s); return nullptr;
    }
    return s;
}
#endif

// ---------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    gtk_init(&argc, &argv);

    webview::webview w(true, nullptr);
    g_wv = &w;

    w.set_title(g_appName);
    w.set_size(1280, 720, WEBVIEW_HINT_NONE);

    // Bootstrap the JS bridge before any navigation.
    w.init(kJsBridge);

    registerBindings(w);

    // Background drain (defensive) — emitEvent already uses onUi.
    g_timeout_add(100, drainEvents, nullptr);

#if VADER_DEV
    w.navigate(VADER_DEV_URL);
#else
    g_embeddedServer = startEmbeddedResourceServer();
    if (!g_embeddedServer) return 1;

    GSList* uris = soup_server_get_uris(g_embeddedServer);
    if (!uris || !uris->data) return 1;
    int port = g_uri_get_port(static_cast<GUri*>(uris->data));
    for (GSList* l = uris; l; l = l->next) g_uri_unref(static_cast<GUri*>(l->data));
    g_slist_free(uris);
    if (port <= 0) return 1;

    w.navigate("http://127.0.0.1:" + std::to_string(port) + "/");
#endif

    w.run();

    if (g_httpSession)  g_object_unref(g_httpSession);
    if (g_embeddedServer) {
        soup_server_disconnect(g_embeddedServer);
        g_object_unref(g_embeddedServer);
    }
    return 0;
}