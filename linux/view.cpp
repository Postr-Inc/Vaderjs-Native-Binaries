 
#include <webview/webview.h>
#include <libsoup/soup.h>
#include <gtk/gtk.h>
#include <gio/gio.h>
#include <sqlite3.h>
#include "resources.h"
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <csignal>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <queue>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <unistd.h>
#include <sys/wait.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

// ============================================================================
// GLOBALS
// ============================================================================

static webview::webview* g_wv = nullptr;
static SoupSession* g_httpSession = nullptr;
static SoupServer* g_embeddedServer = nullptr;

static std::string g_appName = "Vader";
static std::string g_appVersion = "1.0.0";
static std::string g_appId = "com.vader.app";

static std::mutex g_eventMutex;
static std::queue<std::string> g_eventQueue;

static std::mutex g_monitorMutex;
static std::unordered_map<int, GFileMonitor*> g_monitors;
static std::atomic<int> g_monitorSeq{0};

static std::mutex g_processMutex;
static std::unordered_map<int, GPid> g_processes;
static std::atomic<int> g_processSeq{0};

static std::mutex g_dbMutex;
static std::unordered_map<int, sqlite3*> g_dbs;
static std::atomic<int> g_dbSeq{0};

// ============================================================================
// JSON / ERROR HELPERS
// ============================================================================

struct NativeError : std::runtime_error {
    std::string code;

    NativeError(const std::string& c, const std::string& m)
        : std::runtime_error(m), code(c) {}
};

static json parseJsonOr(const std::string& s, json fallback = json::object()) {
    try {
        return json::parse(s);
    } catch (...) {
        return fallback;
    }
}

static json success(const json& data = nullptr) {
    return {
        {"ok", true},
        {"data", data}
    };
}

static json failure(const std::string& code, const std::string& message) {
    return {
        {"ok", false},
        {"error", {
            {"code", code},
            {"message", message}
        }}
    };
}

static std::string okJson(const json& value = json::object()) {
    json result = value;
    if (!result.is_object()) result = json{{"value", result}};
    result["ok"] = true;
    return result.dump();
}

static std::string errJson(const std::string& message) {
    return json{
        {"ok", false},
        {"error", message}
    }.dump();
}

static json normalizeLegacy(const std::string& raw) {
    json value;

    try {
        value = json::parse(raw);
    } catch (...) {
        return raw;
    }

    if (value.is_object() && value.contains("ok")) {
        if (value["ok"] == false) {
            std::string message = "Native operation failed";
            if (value.contains("error")) {
                if (value["error"].is_string())
                    message = value["error"].get<std::string>();
                else
                    message = value["error"].dump();
            }
            throw NativeError("NATIVE_ERROR", message);
        }

        value.erase("ok");
    }

    return value;
}

// ============================================================================
// GTK THREAD HELPERS
// ============================================================================

static void onUi(std::function<void()> fn) {
    auto* heap = new std::function<void()>(std::move(fn));

    g_main_context_invoke(
        nullptr,
        [](gpointer data) -> gboolean {
            auto* callback =
                static_cast<std::function<void()>*>(data);

            (*callback)();
            delete callback;
            return G_SOURCE_REMOVE;
        },
        heap
    );
}

static GtkWindow* getGtkWindow() {
    GList* windows = gtk_window_list_toplevels();
    GtkWindow* result = nullptr;

    for (GList* item = windows; item; item = item->next) {
        auto* window = GTK_WINDOW(item->data);

        if (gtk_window_is_active(window)) {
            result = window;
            break;
        }
    }

    if (!result && windows)
        result = GTK_WINDOW(windows->data);

    g_list_free(windows);
    return result;
}

// ============================================================================
// EVENTS
// ============================================================================

static void emitEvent(const std::string& name, const json& payload) {
    if (!g_wv) return;

    const std::string js =
        "window.__nativeEmit && window.__nativeEmit(" +
        json(name).dump() + "," +
        payload.dump() + ");";

    onUi([js] {
        if (g_wv) g_wv->eval(js);
    });
}

static gboolean drainEvents(gpointer) {
    std::queue<std::string> pending;

    {
        std::lock_guard<std::mutex> lock(g_eventMutex);
        std::swap(pending, g_eventQueue);
    }

    while (!pending.empty()) {
        if (g_wv)
            g_wv->eval(pending.front());

        pending.pop();
    }

    return G_SOURCE_CONTINUE;
}

static const char* kJsBridge = R"JS(
(() => {
    const handlers = new Map();

    window.__nativeEmit = (name, payload) => {
        const callbacks = handlers.get(name) || [];

        for (const callback of callbacks) {
            try {
                callback(payload);
            } catch (error) {
                console.error("[Vader Native Event]", error);
            }
        }
    };

    window.nativeOn = (name, callback) => {
        if (!handlers.has(name))
            handlers.set(name, []);

        handlers.get(name).push(callback);

        return () => {
            const callbacks = handlers.get(name) || [];
            handlers.set(
                name,
                callbacks.filter(item => item !== callback)
            );
        };
    };

    window.__vaderNativeDispatch = async request => {
        if (typeof window["native.dispatch"] !== "function")
            throw new Error("Native dispatcher is unavailable.");

        const response = await window["native.dispatch"](
            JSON.stringify(request)
        );

        return typeof response === "string"
            ? JSON.parse(response)
            : response;
    };

    window.nativeCall = async (command, args = {}) => {
        const response = await window.__vaderNativeDispatch({
            id: crypto.randomUUID(),
            command,
            args
        });

        if (!response.ok) {
            const error = new Error(
                response.error?.message || "Native operation failed"
            );

            error.code = response.error?.code;
            throw error;
        }

        return response.data;
    };
})();
)JS";

// ============================================================================
// APPLICATION PATHS
// ============================================================================

static std::string envOr(
    const char* key,
    const std::string& fallback
) {
    const char* value = std::getenv(key);
    return value ? value : fallback;
}

static std::string homeDir() {
    return envOr("HOME", ".");
}

static std::string xdgData() {
    return envOr("XDG_DATA_HOME", homeDir() + "/.local/share");
}

static std::string xdgConfig() {
    return envOr("XDG_CONFIG_HOME", homeDir() + "/.config");
}

static std::string xdgCache() {
    return envOr("XDG_CACHE_HOME", homeDir() + "/.cache");
}

static std::string appDataDir() {
    return xdgData() + "/" + g_appName;
}

static std::string appConfigDir() {
    return xdgConfig() + "/" + g_appName;
}

static std::string appCacheDir() {
    return xdgCache() + "/" + g_appName;
}

static void ensureDir(const std::string& path) {
    std::error_code error;
    fs::create_directories(path, error);

    if (error)
        throw NativeError("DIRECTORY_ERROR", error.message());
}

// ============================================================================
// FILESYSTEM
// ============================================================================

static std::string fsRead(const json& args) {
    const std::string path = args.value("path", "");

    if (path.empty())
        return errJson("Missing path");

    std::ifstream file(path, std::ios::binary);

    if (!file)
        return errJson("Unable to open file: " + path);

    std::ostringstream contents;
    contents << file.rdbuf();

    return okJson({
        {"content", contents.str()}
    });
}

static std::string fsWrite(const json& args) {
    const std::string path = args.value("path", "");

    if (path.empty())
        return errJson("Missing path");

    std::string data;

    if (args.contains("data")) {
        if (args["data"].is_string())
            data = args["data"].get<std::string>();
        else
            data = args["data"].dump();
    }

    std::ofstream file(path, std::ios::binary | std::ios::trunc);

    if (!file)
        return errJson("Unable to open file for writing: " + path);

    file.write(data.data(), static_cast<std::streamsize>(data.size()));

    if (!file)
        return errJson("File write failed");

    return okJson();
}

static std::string fsExists(const json& args) {
    std::error_code error;
    const bool exists = fs::exists(args.value("path", ""), error);

    if (error)
        return errJson(error.message());

    return okJson({{"exists", exists}});
}

static std::string fsListDir(const json& args) {
    const fs::path path = args.value("path", ".");

    std::error_code error;
    json entries = json::array();

    fs::directory_iterator iterator(path, error);

    if (error)
        return errJson(error.message());

    for (const auto& entry : iterator) {
        std::error_code itemError;

        entries.push_back({
            {"name", entry.path().filename().string()},
            {"path", entry.path().string()},
            {"isDir", entry.is_directory(itemError)},
            {"isFile", entry.is_regular_file(itemError)}
        });
    }

    return okJson({{"entries", entries}});
}

static std::string fsMkdir(const json& args) {
    const std::string path = args.value("path", "");

    if (path.empty())
        return errJson("Missing path");

    std::error_code error;
    fs::create_directories(path, error);

    return error ? errJson(error.message()) : okJson();
}

static std::string fsRemove(const json& args) {
    const std::string path = args.value("path", "");

    if (path.empty())
        return errJson("Missing path");

    std::error_code error;

    if (args.value("recursive", false))
        fs::remove_all(path, error);
    else
        fs::remove(path, error);

    return error ? errJson(error.message()) : okJson();
}

static std::string fsRename(const json& args) {
    std::error_code error;

    fs::rename(
        args.value("from", ""),
        args.value("to", ""),
        error
    );

    return error ? errJson(error.message()) : okJson();
}

static std::string fsCopy(const json& args) {
    std::error_code error;

    const auto options = args.value("recursive", false)
        ? fs::copy_options::recursive
        : fs::copy_options::none;

    fs::copy(
        args.value("from", ""),
        args.value("to", ""),
        options,
        error
    );

    return error ? errJson(error.message()) : okJson();
}

static std::string fsStat(const json& args) {
    const std::string path = args.value("path", "");

    std::error_code error;
    const auto status = fs::status(path, error);

    if (error)
        return errJson(error.message());

    json result = {
        {"exists", fs::exists(status)},
        {"isDir", fs::is_directory(status)},
        {"isFile", fs::is_regular_file(status)}
    };

    if (fs::exists(status)) {
        if (fs::is_regular_file(status)) {
            const auto size = fs::file_size(path, error);

            if (!error)
                result["size"] = size;
        }

        const auto fileTime = fs::last_write_time(path, error);

        if (!error) {
            const auto systemTime =
                std::chrono::time_point_cast<std::chrono::system_clock::duration>(
                    fileTime - fs::file_time_type::clock::now() +
                    std::chrono::system_clock::now()
                );

            result["mtime"] =
                std::chrono::duration_cast<std::chrono::seconds>(
                    systemTime.time_since_epoch()
                ).count();
        }
    }

    return okJson(result);
}

// ============================================================================
// FILE WATCHERS
// ============================================================================

static gboolean onFileChanged(
    GFileMonitor*,
    GFile* file,
    GFile* other,
    GFileMonitorEvent event,
    gpointer
) {
    char* path = g_file_get_path(file);
    char* otherPath = other ? g_file_get_path(other) : nullptr;

    const char* kind = "changed";

    switch (event) {
        case G_FILE_MONITOR_EVENT_CREATED:
            kind = "created";
            break;

        case G_FILE_MONITOR_EVENT_DELETED:
            kind = "deleted";
            break;

        case G_FILE_MONITOR_EVENT_CHANGED:
            kind = "changed";
            break;

        case G_FILE_MONITOR_EVENT_RENAMED:
        case G_FILE_MONITOR_EVENT_MOVED:
            kind = "renamed";
            break;

        default:
            break;
    }

    emitEvent("fs.change", {
        {"path", path ? path : ""},
        {"other", otherPath ? otherPath : ""},
        {"kind", kind}
    });

    g_free(path);
    g_free(otherPath);

    return G_SOURCE_CONTINUE;
}

static std::string fsWatch(const json& args) {
    const std::string path = args.value("path", "");

    if (path.empty())
        return errJson("Missing path");

    GFile* file = g_file_new_for_path(path.c_str());
    GError* error = nullptr;

    GFileMonitor* monitor = g_file_monitor(
        file,
        G_FILE_MONITOR_NONE,
        nullptr,
        &error
    );

    g_object_unref(file);

    if (!monitor) {
        std::string message = error ? error->message : "Monitor failed";

        if (error)
            g_error_free(error);

        return errJson(message);
    }

    const int id = ++g_monitorSeq;

    g_signal_connect(
        monitor,
        "changed",
        G_CALLBACK(onFileChanged),
        nullptr
    );

    {
        std::lock_guard<std::mutex> lock(g_monitorMutex);
        g_monitors[id] = monitor;
    }

    return okJson({{"id", id}});
}

static std::string fsUnwatch(const json& args) {
    const int id = args.value("id", 0);

    std::lock_guard<std::mutex> lock(g_monitorMutex);

    auto iterator = g_monitors.find(id);

    if (iterator == g_monitors.end())
        return errJson("Unknown watcher ID");

    g_file_monitor_cancel(iterator->second);
    g_object_unref(iterator->second);

    g_monitors.erase(iterator);

    return okJson();
}

// ============================================================================
// HTTP
// ============================================================================

static void initHttp() {
    if (!g_httpSession)
        g_httpSession = soup_session_new();
}

static std::string httpRequestInternal(const json& args) {
    initHttp();

    const std::string method = args.value("method", "GET");
    const std::string url = args.value("url", "");
    const std::string contentType =
        args.value("contentType", "application/json");

    if (url.empty())
        return errJson("Missing URL");

    SoupMessage* message = soup_message_new(
        method.c_str(),
        url.c_str()
    );

    if (!message)
        return errJson("Invalid URL or HTTP method");

    std::string body;

    if (args.contains("body")) {
        if (args["body"].is_string())
            body = args["body"].get<std::string>();
        else
            body = args["body"].dump();
    }

    if (!body.empty()) {
        GBytes* bytes = g_bytes_new(body.data(), body.size());

        soup_message_set_request_body_from_bytes(
            message,
            contentType.c_str(),
            bytes
        );

        g_bytes_unref(bytes);
    }

    if (args.contains("headers") && args["headers"].is_object()) {
        SoupMessageHeaders* headers =
            soup_message_get_request_headers(message);

        for (auto& [key, value] : args["headers"].items()) {
            std::string text = value.is_string()
                ? value.get<std::string>()
                : value.dump();

            soup_message_headers_replace(
                headers,
                key.c_str(),
                text.c_str()
            );
        }
    }

    const int timeout = args.value("timeout", 30);

    if (timeout > 0)
        g_object_set(g_httpSession, "timeout", timeout, nullptr);

    GError* error = nullptr;

    GBytes* response = soup_session_send_and_read(
        g_httpSession,
        message,
        nullptr,
        &error
    );

    if (!response) {
        std::string messageText =
            error ? error->message : "HTTP request failed";

        if (error)
            g_error_free(error);

        g_object_unref(message);

        return errJson(messageText);
    }

    gsize length = 0;
    const char* responseData =
        static_cast<const char*>(g_bytes_get_data(response, &length));

    json headers = json::object();

    soup_message_headers_foreach(
        soup_message_get_response_headers(message),
        [](const char* name, const char* value, gpointer data) {
            auto* output = static_cast<json*>(data);
            (*output)[name] = value;
        },
        &headers
    );

    json result = {
        {"status", soup_message_get_status(message)},
        {"body", std::string(responseData, length)},
        {"headers", headers}
    };

    g_bytes_unref(response);
    g_object_unref(message);

    return okJson(result);
}

// ============================================================================
// CLIPBOARD
// ============================================================================

static std::string clipboardRead() {
    GtkClipboard* clipboard =
        gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);

    gchar* text = gtk_clipboard_wait_for_text(clipboard);

    std::string result = text ? text : "";

    g_free(text);

    return okJson({{"text", result}});
}

static std::string clipboardWrite(const json& args) {
    GtkClipboard* clipboard =
        gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);

    const std::string text = args.value("text", "");

    gtk_clipboard_set_text(
        clipboard,
        text.c_str(),
        static_cast<gint>(text.size())
    );

    gtk_clipboard_store(clipboard);

    return okJson();
}

// ============================================================================
// NOTIFICATIONS
// ============================================================================

static std::string notificationShow(const json& args) {
    GNotification* notification = g_notification_new(
        args.value("title", g_appName).c_str()
    );

    g_notification_set_body(
        notification,
        args.value("body", "").c_str()
    );

    GApplication* application = g_application_get_default();

    if (application) {
        g_application_send_notification(
            application,
            nullptr,
            notification
        );
    }

    g_object_unref(notification);

    return okJson();
}

// ============================================================================
// DIALOGS
// ============================================================================

struct DialogRequest {
    std::string mode;
    json args;
    json result;
    std::mutex mutex;
    std::condition_variable condition;
    bool done = false;
};

static void runDialogOnUi(DialogRequest* request) {
    GtkWindow* parent = getGtkWindow();

    if (request->mode == "openFile" ||
        request->mode == "saveFile") {

        const bool save = request->mode == "saveFile";

        GtkFileChooserNative* chooser =
            gtk_file_chooser_native_new(
                save ? "Save File" : "Open File",
                parent,
                save
                    ? GTK_FILE_CHOOSER_ACTION_SAVE
                    : GTK_FILE_CHOOSER_ACTION_OPEN,
                save ? "Save" : "Open",
                "Cancel"
            );

        if (request->args.contains("title")) {
            gtk_native_dialog_set_title(
                GTK_NATIVE_DIALOG(chooser),
                request->args["title"].get<std::string>().c_str()
            );
        }

        const int response =
            gtk_native_dialog_run(GTK_NATIVE_DIALOG(chooser));

        if (response == GTK_RESPONSE_ACCEPT) {
            char* filename = gtk_file_chooser_get_filename(
                GTK_FILE_CHOOSER(chooser)
            );

            request->result = {
                {"path", filename ? filename : ""}
            };

            g_free(filename);
        } else {
            request->result = {
                {"path", nullptr}
            };
        }

        g_object_unref(chooser);
    }
    else if (request->mode == "message") {
        GtkWidget* dialog = gtk_message_dialog_new(
            parent,
            GTK_DIALOG_MODAL,
            GTK_MESSAGE_INFO,
            GTK_BUTTONS_OK,
            "%s",
            request->args.value("message", "").c_str()
        );

        gtk_window_set_title(
            GTK_WINDOW(dialog),
            request->args.value("title", g_appName).c_str()
        );

        gtk_dialog_run(GTK_DIALOG(dialog));
        gtk_widget_destroy(dialog);
    }

    {
        std::lock_guard<std::mutex> lock(request->mutex);
        request->done = true;
    }

    request->condition.notify_one();
}

static std::string dialogCall(
    const std::string& mode,
    const json& args
) {
    DialogRequest request;
    request.mode = mode;
    request.args = args;

    onUi([&request] {
        runDialogOnUi(&request);
    });

    std::unique_lock<std::mutex> lock(request.mutex);

    request.condition.wait(lock, [&request] {
        return request.done;
    });

    return okJson(request.result);
}

// ============================================================================
// PROCESS MANAGEMENT
// ============================================================================

static std::vector<std::string> makeArgv(const json& args) {
    std::vector<std::string> values;

    const std::string command = args.value("cmd", "");

    if (command.empty())
        throw NativeError("INVALID_ARGUMENT", "Missing command");

    values.push_back(command);

    if (args.contains("args") && args["args"].is_array()) {
        for (const auto& item : args["args"]) {
            if (!item.is_string())
                throw NativeError(
                    "INVALID_ARGUMENT",
                    "Process arguments must be strings"
                );

            values.push_back(item.get<std::string>());
        }
    }

    return values;
}

static std::string processExec(const json& args) {
    auto values = makeArgv(args);

    std::vector<const char*> argv;

    for (const auto& value : values)
        argv.push_back(value.c_str());

    argv.push_back(nullptr);

    GSubprocessFlags flags = static_cast<GSubprocessFlags>(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE |
        G_SUBPROCESS_FLAGS_STDERR_PIPE
    );

    GError* error = nullptr;

    GSubprocess* process = g_subprocess_newv(
        argv.data(),
        flags,
        &error
    );

    if (!process) {
        std::string message =
            error ? error->message : "Process creation failed";

        if (error)
            g_error_free(error);

        return errJson(message);
    }

    gchar* stdoutText = nullptr;
    gchar* stderrText = nullptr;

    const gboolean communicated = g_subprocess_communicate_utf8(
        process,
        nullptr,
        nullptr,
        &stdoutText,
        &stderrText,
        &error
    );

    json result;

    if (!communicated) {
        result = {
            {"ok", false},
            {"error", error ? error->message : "Process failed"}
        };
    } else {
        result = {
            {"ok", true},
            {"exitCode", g_subprocess_get_if_exited(process)
                ? g_subprocess_get_exit_status(process)
                : -1},
            {"stdout", stdoutText ? stdoutText : ""},
            {"stderr", stderrText ? stderrText : ""}
        };
    }

    g_free(stdoutText);
    g_free(stderrText);

    if (error)
        g_error_free(error);

    g_object_unref(process);

    return result.dump();
}

static void onProcExit(GPid pid, gint status, gpointer data) {
    const int id = GPOINTER_TO_INT(data);

    int exitCode = -1;
    bool signaled = false;

    if (WIFEXITED(status)) {
        exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        signaled = true;
    }

    emitEvent("process.exit", {
        {"id", id},
        {"code", exitCode},
        {"signaled", signaled}
    });

    {
        std::lock_guard<std::mutex> lock(g_processMutex);
        g_processes.erase(id);
    }

    g_spawn_close_pid(pid);
}

static std::string processSpawn(const json& args) {
    auto values = makeArgv(args);

    std::vector<gchar*> argv;

    for (auto& value : values)
        argv.push_back(const_cast<gchar*>(value.c_str()));

    argv.push_back(nullptr);

    const std::string cwd = args.value("cwd", "");

    GPid pid = 0;
    GError* error = nullptr;

    const gboolean created = g_spawn_async(
        cwd.empty() ? nullptr : cwd.c_str(),
        argv.data(),
        nullptr,
        static_cast<GSpawnFlags>(G_SPAWN_DO_NOT_REAP_CHILD),
        nullptr,
        nullptr,
        &pid,
        &error
    );

    if (!created) {
        std::string message =
            error ? error->message : "Process creation failed";

        if (error)
            g_error_free(error);

        return errJson(message);
    }

    const int id = ++g_processSeq;

    {
        std::lock_guard<std::mutex> lock(g_processMutex);
        g_processes[id] = pid;
    }

    g_child_watch_add(
        pid,
        onProcExit,
        GINT_TO_POINTER(id)
    );

    return okJson({
        {"id", id},
        {"pid", static_cast<int>(pid)}
    });
}

static std::string processKill(const json& args) {
    const int id = args.value("id", 0);

    std::lock_guard<std::mutex> lock(g_processMutex);

    auto iterator = g_processes.find(id);

    if (iterator == g_processes.end())
        return errJson("Unknown process ID");

    if (kill(iterator->second, SIGTERM) != 0)
        return errJson("Unable to terminate process");

    return okJson();
}

// ============================================================================
// SQLITE
// ============================================================================

static std::string dbOpen(const json& args) {
    std::string path = args.value("path", "");

    if (path.empty()) {
        ensureDir(appDataDir());
        path = appDataDir() + "/app.db";
    }

    sqlite3* database = nullptr;

    const int result = sqlite3_open(
        path.c_str(),
        &database
    );

    if (result != SQLITE_OK) {
        std::string message = database
            ? sqlite3_errmsg(database)
            : "Unable to open database";

        if (database)
            sqlite3_close(database);

        return errJson(message);
    }

    const int id = ++g_dbSeq;

    {
        std::lock_guard<std::mutex> lock(g_dbMutex);
        g_dbs[id] = database;
    }

    return okJson({{"id", id}});
}

static std::string dbExec(const json& args) {
    const int id = args.value("id", 0);
    const std::string sql = args.value("sql", "");

    sqlite3* database = nullptr;

    {
        std::lock_guard<std::mutex> lock(g_dbMutex);

        auto iterator = g_dbs.find(id);

        if (iterator != g_dbs.end())
            database = iterator->second;
    }

    if (!database)
        return errJson("Unknown database ID");

    sqlite3_stmt* statement = nullptr;

    if (sqlite3_prepare_v2(
        database,
        sql.c_str(),
        -1,
        &statement,
        nullptr
    ) != SQLITE_OK) {
        return errJson(sqlite3_errmsg(database));
    }

    if (args.contains("params") && args["params"].is_array()) {
        int index = 1;

        for (const auto& parameter : args["params"]) {
            if (parameter.is_null()) {
                sqlite3_bind_null(statement, index);
            }
            else if (parameter.is_boolean()) {
                sqlite3_bind_int(
                    statement,
                    index,
                    parameter.get<bool>() ? 1 : 0
                );
            }
            else if (parameter.is_number_integer()) {
                sqlite3_bind_int64(
                    statement,
                    index,
                    parameter.get<sqlite3_int64>()
                );
            }
            else if (parameter.is_number()) {
                sqlite3_bind_double(
                    statement,
                    index,
                    parameter.get<double>()
                );
            }
            else if (parameter.is_string()) {
                const auto value = parameter.get<std::string>();

                sqlite3_bind_text(
                    statement,
                    index,
                    value.c_str(),
                    static_cast<int>(value.size()),
                    SQLITE_TRANSIENT
                );
            }
            else {
                const auto value = parameter.dump();

                sqlite3_bind_text(
                    statement,
                    index,
                    value.c_str(),
                    static_cast<int>(value.size()),
                    SQLITE_TRANSIENT
                );
            }

            ++index;
        }
    }

    json rows = json::array();
    int result = SQLITE_OK;

    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
        json row = json::object();

        const int columns = sqlite3_column_count(statement);

        for (int column = 0; column < columns; ++column) {
            const char* name =
                sqlite3_column_name(statement, column);

            switch (sqlite3_column_type(statement, column)) {
                case SQLITE_INTEGER:
                    row[name] = sqlite3_column_int64(
                        statement,
                        column
                    );
                    break;

                case SQLITE_FLOAT:
                    row[name] = sqlite3_column_double(
                        statement,
                        column
                    );
                    break;

                case SQLITE_NULL:
                    row[name] = nullptr;
                    break;

                case SQLITE_BLOB: {
                    const auto* blob = static_cast<const unsigned char*>(
                        sqlite3_column_blob(statement, column)
                    );

                    const int length =
                        sqlite3_column_bytes(statement, column);

                    row[name] = json::binary(
                        std::vector<std::uint8_t>(
                            blob,
                            blob + length
                        )
                    );
                    break;
                }

                default: {
                    const auto* text = sqlite3_column_text(
                        statement,
                        column
                    );

                    row[name] = text
                        ? reinterpret_cast<const char*>(text)
                        : "";
                    break;
                }
            }
        }

        rows.push_back(row);
    }

    sqlite3_finalize(statement);

    if (result != SQLITE_DONE)
        return errJson(sqlite3_errmsg(database));

    return okJson({
        {"rows", rows},
        {"lastInsertId", sqlite3_last_insert_rowid(database)},
        {"changes", sqlite3_changes(database)}
    });
}

static std::string dbClose(const json& args) {
    const int id = args.value("id", 0);

    std::lock_guard<std::mutex> lock(g_dbMutex);

    auto iterator = g_dbs.find(id);

    if (iterator == g_dbs.end())
        return errJson("Unknown database ID");

    const int result = sqlite3_close(iterator->second);

    if (result != SQLITE_OK)
        return errJson(sqlite3_errstr(result));

    g_dbs.erase(iterator);

    return okJson();
}

// ============================================================================
// WINDOW OPERATIONS
// ============================================================================

static void windowOp(const std::string& operation, const json& args) {
    onUi([operation, args] {
        GtkWindow* window = getGtkWindow();

        if (!window)
            return;

        if (operation == "minimize")
            gtk_window_iconify(window);

        else if (operation == "maximize")
            gtk_window_maximize(window);

        else if (operation == "unmaximize")
            gtk_window_unmaximize(window);

        else if (operation == "fullscreen")
            gtk_window_fullscreen(window);

        else if (operation == "unfullscreen")
            gtk_window_unfullscreen(window);

        else if (operation == "close")
            gtk_window_close(window);

        else if (operation == "center")
            gtk_window_set_position(window, GTK_WIN_POS_CENTER);

        else if (operation == "title")
            gtk_window_set_title(
                window,
                args.value("title", "").c_str()
            );

        else if (operation == "alwaysOnTop")
            gtk_window_set_keep_above(
                window,
                args.value("value", true)
            );

        else if (operation == "resizable")
            gtk_window_set_resizable(
                window,
                args.value("value", true)
            );

        else if (operation == "size")
            gtk_window_resize(
                window,
                args.value("w", 1280),
                args.value("h", 720)
            );

        else if (operation == "minSize")
            gtk_widget_set_size_request(
                GTK_WIDGET(window),
                args.value("w", 0),
                args.value("h", 0)
            );
    });
}

// ============================================================================
// SHELL
// ============================================================================

static std::string shellOpenExternal(const json& args) {
    std::string url;

    if (args.is_string())
        url = args.get<std::string>();
    else
        url = args.value("url", "");

    if (url.empty())
        return errJson("Missing URL");

    GError* error = nullptr;

    const gboolean launched =
        g_app_info_launch_default_for_uri(
            url.c_str(),
            nullptr,
            &error
        );

    if (!launched) {
        std::string message =
            error ? error->message : "Unable to open URL";

        if (error)
            g_error_free(error);

        return errJson(message);
    }

    return okJson();
}

static std::string shellShowInFolder(const json& args) {
    const std::string input = args.is_string()
        ? args.get<std::string>()
        : args.value("path", "");

    if (input.empty())
        return errJson("Missing path");

    try {
        const fs::path target = fs::absolute(input);

        if (!fs::exists(target))
            return errJson("Path does not exist");

        const fs::path directory =
            fs::is_directory(target)
                ? target
                : target.parent_path();

        GError* error = nullptr;

        gchar* uri = g_filename_to_uri(
            directory.string().c_str(),
            nullptr,
            &error
        );

        if (!uri) {
            std::string message =
                error ? error->message : "Invalid directory";

            if (error)
                g_error_free(error);

            return errJson(message);
        }

        const gboolean launched =
            g_app_info_launch_default_for_uri(
                uri,
                nullptr,
                &error
            );

        g_free(uri);

        if (!launched) {
            std::string message =
                error ? error->message : "Unable to open folder";

            if (error)
                g_error_free(error);

            return errJson(message);
        }

        return okJson();
    }
    catch (const std::exception& error) {
        return errJson(error.what());
    }
}

// ============================================================================
// STORE
// ============================================================================

static fs::path storePath() {
    return fs::path(appConfigDir()) / "store.json";
}

static json readStore() {
    const fs::path path = storePath();

    std::ifstream file(path);

    if (!file)
        return json::object();

    std::ostringstream contents;
    contents << file.rdbuf();

    json result = parseJsonOr(contents.str());

    return result.is_object() ? result : json::object();
}

static std::string storeGet(const json& args) {
    const std::string key = args.value("key", "");

    if (key.empty())
        return errJson("Missing key");

    const json store = readStore();

    if (!store.contains(key))
        return okJson({{"value", nullptr}});

    return okJson({{"value", store[key]}});
}

static std::string storeSet(const json& args) {
    const std::string key = args.value("key", "");

    if (key.empty())
        return errJson("Missing key");

    ensureDir(appConfigDir());

    json store = readStore();

    store[key] = args.value("value", json(nullptr));

    const fs::path path = storePath();
    const fs::path temporary = path.string() + ".tmp";

    {
        std::ofstream file(
            temporary,
            std::ios::binary | std::ios::trunc
        );

        if (!file)
            return errJson("Unable to write store");

        file << store.dump(2);

        if (!file)
            return errJson("Store write failed");
    }

    std::error_code error;

    fs::rename(temporary, path, error);

    if (error) {
        // POSIX rename replaces an existing destination atomically.
        // This fallback handles filesystems that reject replacement.
        fs::remove(path, error);
        error.clear();
        fs::rename(temporary, path, error);
    }

    return error ? errJson(error.message()) : okJson();
}

// ============================================================================
// SYSTEM
// ============================================================================

static json systemInfo(const std::string& command) {
    if (command == "system.platform")
        return "linux";

    if (command == "system.arch") {
#if defined(__x86_64__)
        return "x64";
#elif defined(__aarch64__)
        return "arm64";
#elif defined(__i386__)
        return "x86";
#else
        return "unknown";
#endif
    }

    if (command == "system.hostname") {
        char hostname[256] = {};
        gethostname(hostname, sizeof(hostname) - 1);
        return hostname;
    }

    if (command == "system.username") {
        const char* username = g_get_user_name();
        return username ? username : "";
    }

    if (command == "system.version")
        return g_appVersion;

    if (command == "system.appId")
        return g_appId;

    throw NativeError("NOT_IMPLEMENTED", "Unknown system command");
}

// ============================================================================
// NATIVE COMMAND DISPATCHER
// ============================================================================

static json dispatchNative(const json& request) {
    const json id = request.value("id", json(nullptr));

    try {
        if (!request.is_object())
            throw NativeError(
                "INVALID_REQUEST",
                "Request must be a JSON object"
            );

        if (!request.contains("command") ||
            !request["command"].is_string()) {
            throw NativeError(
                "INVALID_COMMAND",
                "A command string is required"
            );
        }

        const std::string command =
            request["command"].get<std::string>();

        const json args =
            request.contains("args") && request["args"].is_object()
                ? request["args"]
                : json::object();

        json data;

        // Filesystem
        if (command == "fs.readFile")
            data = normalizeLegacy(fsRead(args));

        else if (command == "fs.writeFile")
            data = normalizeLegacy(fsWrite(args));

        else if (command == "fs.exists")
            data = normalizeLegacy(fsExists(args));

        else if (command == "fs.listDir")
            data = normalizeLegacy(fsListDir(args));

        else if (command == "fs.mkdir")
            data = normalizeLegacy(fsMkdir(args));

        else if (command == "fs.remove")
            data = normalizeLegacy(fsRemove(args));

        else if (command == "fs.rename")
            data = normalizeLegacy(fsRename(args));

        else if (command == "fs.copy")
            data = normalizeLegacy(fsCopy(args));

        else if (command == "fs.stat")
            data = normalizeLegacy(fsStat(args));

        else if (command == "fs.watch")
            data = normalizeLegacy(fsWatch(args));

        else if (command == "fs.unwatch")
            data = normalizeLegacy(fsUnwatch(args));

        // Paths
        else if (command == "paths.appData") {
            ensureDir(appDataDir());
            data = appDataDir();
        }

        else if (command == "paths.appConfig") {
            ensureDir(appConfigDir());
            data = appConfigDir();
        }

        else if (command == "paths.appCache") {
            ensureDir(appCacheDir());
            data = appCacheDir();
        }

        else if (command == "paths.temp")
            data = std::string(g_get_tmp_dir());

        else if (command == "paths.home")
            data = homeDir();

        else if (command == "paths.cwd")
            data = fs::current_path().string();

        // HTTP
        else if (command == "http.request")
            data = normalizeLegacy(httpRequestInternal(args));

        // Dialogs
        else if (command == "dialog.openFile")
            data = normalizeLegacy(dialogCall("openFile", args));

        else if (command == "dialog.saveFile")
            data = normalizeLegacy(dialogCall("saveFile", args));

        else if (command == "dialog.message")
            data = normalizeLegacy(dialogCall("message", args));

        // Clipboard
        else if (command == "clipboard.readText")
            data = normalizeLegacy(clipboardRead());

        else if (command == "clipboard.writeText")
            data = normalizeLegacy(clipboardWrite(args));

        // Notifications
        else if (command == "notification.show")
            data = normalizeLegacy(notificationShow(args));

        // Processes
        else if (command == "process.exec")
            data = normalizeLegacy(processExec(args));

        else if (command == "process.spawn")
            data = normalizeLegacy(processSpawn(args));

        else if (command == "process.kill")
            data = normalizeLegacy(processKill(args));

        // Shell
        else if (command == "shell.openExternal")
            data = normalizeLegacy(shellOpenExternal(args));

        else if (command == "shell.showInFolder")
            data = normalizeLegacy(shellShowInFolder(args));

        // SQLite
        else if (command == "db.open")
            data = normalizeLegacy(dbOpen(args));

        else if (command == "db.exec")
            data = normalizeLegacy(dbExec(args));

        else if (command == "db.close")
            data = normalizeLegacy(dbClose(args));

        // Store
        else if (command == "store.get")
            data = normalizeLegacy(storeGet(args));

        else if (command == "store.set")
            data = normalizeLegacy(storeSet(args));

        // System
        else if (
            command == "system.platform" ||
            command == "system.arch" ||
            command == "system.hostname" ||
            command == "system.username" ||
            command == "system.version" ||
            command == "system.appId"
        ) {
            data = systemInfo(command);
        }

        // Window
        else if (command == "window.minimize") {
            windowOp("minimize", args);
            data = true;
        }

        else if (command == "window.maximize") {
            windowOp("maximize", args);
            data = true;
        }

        else if (command == "window.unmaximize") {
            windowOp("unmaximize", args);
            data = true;
        }

        else if (command == "window.fullscreen") {
            windowOp(
                args.value("value", true)
                    ? "fullscreen"
                    : "unfullscreen",
                args
            );
            data = true;
        }

        else if (command == "window.close") {
            windowOp("close", args);
            data = true;
        }

        else if (command == "window.center") {
            windowOp("center", args);
            data = true;
        }

        else if (command == "window.setTitle") {
            windowOp("title", args);
            data = true;
        }

        else if (command == "window.setSize") {
            const int width = args.value("w", 0);
            const int height = args.value("h", 0);

            if (width <= 0 || height <= 0)
                throw NativeError(
                    "INVALID_ARGUMENT",
                    "Window dimensions must be positive"
                );

            onUi([width, height] {
                if (g_wv)
                    g_wv->set_size(
                        width,
                        height,
                        WEBVIEW_HINT_NONE
                    );
            });

            data = true;
        }

        else if (command == "window.alwaysOnTop") {
            windowOp("alwaysOnTop", args);
            data = true;
        }

        else if (command == "window.resizable") {
            windowOp("resizable", args);
            data = true;
        }

        else if (command == "window.minSize") {
            windowOp("minSize", args);
            data = true;
        }

        // Events
        else if (command == "events.emit") {
            const std::string name = args.value("name", "");

            if (name.empty())
                throw NativeError(
                    "INVALID_ARGUMENT",
                    "Event name is required"
                );

            emitEvent(
                name,
                args.value("payload", json(nullptr))
            );

            data = true;
        }

        else {
            throw NativeError(
                "NOT_IMPLEMENTED",
                "Unsupported native command: " + command
            );
        }

        return {
            {"id", id},
            {"ok", true},
            {"data", data}
        };
    }
    catch (const NativeError& error) {
        return {
            {"id", id},
            {"ok", false},
            {"error", {
                {"code", error.code},
                {"message", error.what()}
            }}
        };
    }
    catch (const std::exception& error) {
        return {
            {"id", id},
            {"ok", false},
            {"error", {
                {"code", "NATIVE_ERROR"},
                {"message", error.what()}
            }}
        };
    }
    catch (...) {
        return {
            {"id", id},
            {"ok", false},
            {"error", {
                {"code", "UNKNOWN_ERROR"},
                {"message", "An unknown native error occurred"}
            }}
        };
    }
}

static std::string nativeDispatch(const std::string& requestText) {
    try {
        const json request = json::parse(requestText);
        return dispatchNative(request).dump();
    }
    catch (const json::exception& error) {
        return json{
            {"id", nullptr},
            {"ok", false},
            {"error", {
                {"code", "INVALID_JSON"},
                {"message", error.what()}
            }}
        }.dump();
    }
}

// ============================================================================
// WEBVIEW BINDING
// ============================================================================

static void registerBindings(webview::webview& window) {
    window.bind(
        "native.dispatch",
        [](const std::string& request) {
            return nativeDispatch(request);
        }
    );
}

// ============================================================================
// EMBEDDED RESOURCE SERVER
// ============================================================================

#if !VADER_DEV

static void serveEmbeddedResource(
    SoupServer*,
    SoupServerMessage* message,
    const char* path,
    GHashTable*,
    gpointer
) {
    std::string resourcePath = path ? path : "/";

    if (resourcePath.empty() || resourcePath == "/")
        resourcePath = "index.html";
    else if (resourcePath.front() == '/')
        resourcePath.erase(0, 1);

    if (!resourcePath.empty() && resourcePath.back() == '/')
        resourcePath += "index.html";

    const EmbeddedResource* resource =
        findResource(resourcePath);

    if (!resource &&
        resourcePath.find('.') == std::string::npos) {
        resource = findResource("index.html");
    }

    if (!resource) {
        static const char notFound[] = "Not Found";

        soup_server_message_set_status(
            message,
            SOUP_STATUS_NOT_FOUND,
            nullptr
        );

        soup_server_message_set_response(
            message,
            "text/plain",
            SOUP_MEMORY_STATIC,
            notFound,
            sizeof(notFound) - 1
        );

        return;
    }

    soup_server_message_set_status(
        message,
        SOUP_STATUS_OK,
        nullptr
    );

    soup_server_message_set_response(
        message,
        resource->mimeType,
        SOUP_MEMORY_COPY,
        reinterpret_cast<const char*>(resource->data),
        resource->size
    );
}

static SoupServer* startEmbeddedResourceServer() {
    SoupServer* server = soup_server_new(nullptr, nullptr);

    soup_server_add_handler(
        server,
        nullptr,
        serveEmbeddedResource,
        nullptr,
        nullptr
    );

    GError* error = nullptr;

    if (!soup_server_listen_local(
        server,
        0,
        SOUP_SERVER_LISTEN_IPV4_ONLY,
        &error
    )) {
        std::cerr
            << "Embedded server failed: "
            << (error ? error->message : "unknown error")
            << '\n';

        if (error)
            g_error_free(error);

        g_object_unref(server);
        return nullptr;
    }

    return server;
}

#endif

// ============================================================================
// CLEANUP
// ============================================================================

static void cleanupNativeResources() {
    {
        std::lock_guard<std::mutex> lock(g_monitorMutex);

        for (auto& [id, monitor] : g_monitors) {
            g_file_monitor_cancel(monitor);
            g_object_unref(monitor);
        }

        g_monitors.clear();
    }

    {
        std::lock_guard<std::mutex> lock(g_dbMutex);

        for (auto& [id, database] : g_dbs)
            sqlite3_close(database);

        g_dbs.clear();
    }

    {
        std::lock_guard<std::mutex> lock(g_processMutex);

        for (auto& [id, pid] : g_processes)
            kill(pid, SIGTERM);

        g_processes.clear();
    }

    if (g_httpSession) {
        g_object_unref(g_httpSession);
        g_httpSession = nullptr;
    }

    if (g_embeddedServer) {
        soup_server_disconnect(g_embeddedServer);
        g_object_unref(g_embeddedServer);
        g_embeddedServer = nullptr;
    }

    g_wv = nullptr;
}

// ============================================================================
// MAIN
// ============================================================================

int main(int argc, char** argv) {
    gtk_init(&argc, &argv);

    ensureDir(appDataDir());
    ensureDir(appConfigDir());
    ensureDir(appCacheDir());

    webview::webview window(true, nullptr);

    g_wv = &window;

    window.set_title(g_appName);
    window.set_size(1280, 720, WEBVIEW_HINT_NONE);

    // Install the JavaScript event and command bridge before navigation.
    window.init(kJsBridge);

    // Register the unified JSON dispatcher.
    registerBindings(window);

    // Keep native event processing on the GTK main thread.
    g_timeout_add(100, drainEvents, nullptr);

#if VADER_DEV

    window.navigate(VADER_DEV_URL);

#else

    g_embeddedServer = startEmbeddedResourceServer();

    if (!g_embeddedServer) {
        cleanupNativeResources();
        return 1;
    }

    GSList* uris = soup_server_get_uris(g_embeddedServer);

    if (!uris || !uris->data) {
        if (uris)
            g_slist_free(uris);

        cleanupNativeResources();
        return 1;
    }

    int port = g_uri_get_port(
        static_cast<GUri*>(uris->data)
    );

    for (GSList* item = uris; item; item = item->next)
        g_uri_unref(static_cast<GUri*>(item->data));

    g_slist_free(uris);

    if (port <= 0) {
        cleanupNativeResources();
        return 1;
    }

    window.navigate(
        "http://127.0.0.1:" +
        std::to_string(port) +
        "/"
    );

#endif

    window.run();

    cleanupNativeResources();

    return 0;
}
