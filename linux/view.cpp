#include <webview/webview.h>
#include <libsoup/soup.h>
#include "resources.h"
#include <iostream>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <mutex>
#include <chrono>
#include <cstdlib>
#include <gio/gio.h>
#include <libsoup/soup.h>
#include <iomanip>
#include <ctime>
namespace fs = std::filesystem;

#if !VADER_DEV
static void serveEmbeddedResource(
    SoupServer*,
    SoupServerMessage* message,
    const char* path,
    GHashTable*,
    gpointer
) {
    std::string resourcePath = path ? path : "/";

    if (resourcePath.empty() || resourcePath == "/") {
        resourcePath = "index.html";
    } else if (resourcePath.front() == '/') {
        resourcePath.erase(0, 1);
    }

    if (!resourcePath.empty() && resourcePath.back() == '/') {
        resourcePath += "index.html";
    }

    const EmbeddedResource* resource = findResource(resourcePath);
    if (!resource && resourcePath.find('.') == std::string::npos) {
        resource = findResource("index.html");
    }

    if (!resource) {
        static const char notFound[] = "Not Found";
        soup_server_message_set_status(message, SOUP_STATUS_NOT_FOUND, nullptr);
        soup_server_message_set_response(
            message,
            "text/plain",
            SOUP_MEMORY_STATIC,
            notFound,
            sizeof(notFound) - 1
        );
        return;
    }

    soup_server_message_set_status(message, SOUP_STATUS_OK, nullptr);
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
        std::cerr << "Failed to start embedded frontend server: "
                  << (error ? error->message : "unknown error")
                  << std::endl;
        if (error) {
            g_error_free(error);
        }
        g_object_unref(server);
        return nullptr;
    }

    return server;
}
#endif


bool deleteFile(const std::string& path) {
    try {
        return fs::remove(path);
    }
    catch (...) {
        return false;
    }
}
static std::unordered_map<std::string, std::string> memoryStore;
static std::mutex memoryMutex;

void memorySet(const std::string& key,
               const std::string& value) {
    std::lock_guard<std::mutex> lock(memoryMutex);
    memoryStore[key] = value;
}

std::string memoryGet(const std::string& key) {
    std::lock_guard<std::mutex> lock(memoryMutex);

    auto it = memoryStore.find(key);

    return it != memoryStore.end() ? it->second : "";
}

bool memoryDelete(const std::string& key) {
    std::lock_guard<std::mutex> lock(memoryMutex);
    return memoryStore.erase(key) > 0;
}

void memoryClear() {
    std::lock_guard<std::mutex> lock(memoryMutex);
    memoryStore.clear();
}
bool openExternal(const std::string& url) {
    GError* error = nullptr;

    gboolean result =
        g_app_info_launch_default_for_uri(
            url.c_str(),
            nullptr,
            &error
        );

    if (error) {
        std::cerr << error->message << std::endl;
        g_error_free(error);
    }

    return result;
}
bool showInFolder(const std::string& path) {
    try {
        fs::path target = fs::absolute(path);

        if (!fs::exists(target)) {
            return false;
        }

        fs::path directory =
            fs::is_directory(target)
                ? target
                : target.parent_path();

        return openExternal(
            "file://" + directory.string()
        );
    }
    catch (...) {
        return false;
    }
}
void logMessage(const std::string& message) {
    static std::mutex logMutex;

    std::lock_guard<std::mutex> lock(logMutex);

    fs::path logPath =
        fs::current_path() / "vader.log";

    std::ofstream file(logPath, std::ios::app);

    if (file.is_open()) {
        auto now = std::chrono::system_clock::now();
        auto time = std::chrono::system_clock::to_time_t(now);

        file << "[" << std::put_time(
            std::localtime(&time), "%Y-%m-%d %H:%M:%S"
        ) << "] " << message << '\n';
    }
}
std::string readFile(const std::string& path) {

    std::ifstream file(path);

    if (!file.is_open()) {
        return "";
    }

    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
}


bool writeFile(const std::string& path, const std::string& content) {

    std::ofstream file(path);

    if (!file.is_open()) {
        return false;
    }

    file << content;

    return true;
}

static std::string jsonEscape(const std::string& value) {
    std::string result;

    for (unsigned char c : value) {
        switch (c) {
            case '"': result += "\\\""; break;
            case '\\': result += "\\\\"; break;
            case '\n': result += "\\n"; break;
            case '\r': result += "\\r"; break;
            case '\t': result += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buffer[7];
                    snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    result += buffer;
                } else {
                    result += static_cast<char>(c);
                }
        }
    }

    return result;
}
std::string httpRequest(const std::string& request) {
    size_t first = request.find('|');

    if (first == std::string::npos)
        return R"({"error":"Invalid request"})";

    size_t second = request.find('|', first + 1);

    std::string method = request.substr(0, first);
    std::string url = request.substr(
        first + 1,
        second == std::string::npos
            ? std::string::npos
            : second - first - 1
    );

    std::string body = second == std::string::npos
        ? ""
        : request.substr(second + 1);

    SoupSession* session = soup_session_new();

    SoupMessage* message = soup_message_new(
        method.c_str(),
        url.c_str()
    );

    if (!message) {
        g_object_unref(session);
        return R"({"error":"Invalid URL or HTTP method"})";
    }

    if (!body.empty()) {
        GBytes* bytes = g_bytes_new(
            body.data(),
            body.size()
        );

        soup_message_set_request_body_from_bytes(
            message,
            "application/json",
            bytes
        );
    }

    GError* error = nullptr;

    GBytes* response = soup_session_send_and_read(
        session,
        message,
        nullptr,
        &error
    );

    if (!response) {
        std::string errorMessage =
            error ? error->message : "Unknown HTTP error";

        if (error)
            g_error_free(error);

        g_object_unref(message);
        g_object_unref(session);

        return "{\"error\":\"" +
            jsonEscape(errorMessage) + "\"}";
    }

    gsize responseSize = 0;

    const char* responseData =
        static_cast<const char*>(
            g_bytes_get_data(response, &responseSize)
        );

    std::string responseBody(
        responseData,
        responseSize
    );

    unsigned int status =
        soup_message_get_status(message);

    std::string result =
        "{\"status\":" + std::to_string(status) +
        ",\"body\":\"" + jsonEscape(responseBody) + "\"}";

    g_bytes_unref(response);
    g_object_unref(message);
    g_object_unref(session);

    return result;
}
int main() {

    webview::webview w(true, nullptr);

    w.set_title("test");
    w.set_size(1280, 720, WEBVIEW_HINT_NONE);


     // Delete file
w.bind("deleteFile",
    [](const std::string& path) -> std::string {
        return deleteFile(path)
            ? "true"
            : "false";
    }
);

// Open external URL
w.bind("openExternal",
    [](const std::string& url) -> std::string {
        return openExternal(url)
            ? "true"
            : "false";
    }
);

// Show file in folder
w.bind("showInFolder",
    [](const std::string& path) -> std::string {
        return showInFolder(path)
            ? "true"
            : "false";
    }
);

// HTTP
w.bind("http",
    [](const std::string& request) -> std::string {
        return httpRequest(request);
    }
);

// Memory
w.bind("memorySet",
    [](const std::string& request) -> std::string {
        auto pos = request.find('|');

        if (pos == std::string::npos)
            return "false";

        memorySet(
            request.substr(0, pos),
            request.substr(pos + 1)
        );

        return "true";
    }
);

w.bind("memoryGet",
    [](const std::string& key) -> std::string {
        return memoryGet(key);
    }
);

w.bind("memoryDelete",
    [](const std::string& key) -> std::string {
        return memoryDelete(key) ? "true" : "false";
    }
);

w.bind("memoryClear",
    [](const std::string&) -> std::string {
        memoryClear();
        return "true";
    }
);

// Logging
w.bind("log",
    [](const std::string& message) -> std::string {
        logMessage(message);
        return "true";
    }
);

// Window resizing
w.bind("setWindowSize",
    [&w](const std::string& dimensions) -> std::string {
        auto pos = dimensions.find('|');

        if (pos == std::string::npos)
            return "false";

        try {
            int width = std::stoi(dimensions.substr(0, pos));
            int height = std::stoi(dimensions.substr(pos + 1));

            if (width <= 0 || height <= 0)
                return "false";

            w.set_size(width, height, WEBVIEW_HINT_NONE);

            return "true";
        }
        catch (...) {
            return "false";
        }
    }
);

// tell the webview it is a linux environment
w.bind("getPlatform",
    [](const std::string&) -> std::string {
        return "linux";
    }
);



    SoupServer* embeddedServer = nullptr;

#if VADER_DEV
    w.navigate(VADER_DEV_URL);
#else
    embeddedServer = startEmbeddedResourceServer();
    if (!embeddedServer) {
        return 1;
    }

    GSList* serverUris = soup_server_get_uris(embeddedServer);
    if (!serverUris || !serverUris->data) {
        std::cerr << "Embedded frontend server did not provide a local URL."
                  << std::endl;
        if (serverUris) {
            for (GSList* item = serverUris; item; item = item->next) {
                g_uri_unref(static_cast<GUri*>(item->data));
            }
            g_slist_free(serverUris);
        }
        soup_server_disconnect(embeddedServer);
        g_object_unref(embeddedServer);
        return 1;
    }

    GUri* serverUri = static_cast<GUri*>(serverUris->data);
    const int serverPort = g_uri_get_port(serverUri);
    for (GSList* item = serverUris; item; item = item->next) {
        g_uri_unref(static_cast<GUri*>(item->data));
    }
    g_slist_free(serverUris);

    if (serverPort <= 0) {
        std::cerr << "Embedded frontend server returned an invalid port."
                  << std::endl;
        soup_server_disconnect(embeddedServer);
        g_object_unref(embeddedServer);
        return 1;
    }

    w.navigate(
        "http://127.0.0.1:" + std::to_string(serverPort) + "/"
    );
#endif

    w.run();

    if (embeddedServer) {
        soup_server_disconnect(embeddedServer);
        g_object_unref(embeddedServer);
    }


    return 0;
}
