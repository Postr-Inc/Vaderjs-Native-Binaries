
#include "webview.h"
#include "resources.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <iostream>

#ifdef __linux__
#include <webkit2/webkit2.h>
#include <libsoup/soup.h>
#endif

#ifndef VADER_DEV
#define VADER_DEV 0
#endif

#ifndef VADER_DEV_URL
#error "VADER_DEV_URL must be defined by the build system"
#endif

namespace fs = std::filesystem;

// --------------------------------------------------
// File system helpers
// --------------------------------------------------

std::string readFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary);

    if (!file.is_open()) {
        return "";
    }

    std::stringstream buffer;
    buffer << file.rdbuf();

    return buffer.str();
}

bool writeFile(
    const std::string& path,
    const std::string& content
) {
    std::ofstream file(path, std::ios::binary);

    if (!file.is_open()) {
        return false;
    }

    file << content;

    return file.good();
}

// --------------------------------------------------
// Linux embedded resource scheme
// --------------------------------------------------

#ifdef __linux__

static void handleVaderScheme(
    WebKitURISchemeRequest* request,
    gpointer
) {
    const char* requestPath =
        webkit_uri_scheme_request_get_path(request);

    std::string path = requestPath ? requestPath : "/";

    while (!path.empty() && path.front() == '/') {
        path.erase(path.begin());
    }

    if (path.empty()) {
        path = "index.html";
    }

    const EmbeddedResource* resource = findResource(path);

    if (!resource) {
        GError* error = g_error_new_literal(
            G_IO_ERROR,
            G_IO_ERROR_NOT_FOUND,
            "Embedded resource not found"
        );

        webkit_uri_scheme_request_finish_error(
            request,
            error
        );

        g_error_free(error);
        return;
    }

    GInputStream* stream =
        g_memory_input_stream_new_from_data(
            resource->data,
            resource->size,
            nullptr
        );

    WebKitURISchemeResponse* response =
        webkit_uri_scheme_response_new(
            stream,
            static_cast<gint64>(resource->size)
        );

    webkit_uri_scheme_response_set_status(
        response,
        200,
        "OK"
    );

    webkit_uri_scheme_response_set_content_type(
        response,
        resource->mimeType
    );

    SoupMessageHeaders* headers =
        soup_message_headers_new(
            SOUP_MESSAGE_HEADERS_RESPONSE
        );

    soup_message_headers_append(
        headers,
        "Access-Control-Allow-Origin",
        "*"
    );

    soup_message_headers_append(
        headers,
        "Access-Control-Allow-Methods",
        "GET, OPTIONS"
    );

    soup_message_headers_append(
        headers,
        "Access-Control-Allow-Headers",
        "Content-Type"
    );

    webkit_uri_scheme_response_set_http_headers(
        response,
        headers
    );

    webkit_uri_scheme_request_finish_with_response(
        request,
        response
    );

    g_object_unref(response);
    g_object_unref(stream);
}

static void registerVaderScheme() {
    WebKitWebContext* context =
        webkit_web_context_get_default();

    webkit_web_context_register_uri_scheme(
        context,
        "vader",
        handleVaderScheme,
        nullptr,
        nullptr
    );

    WebKitSecurityManager* security =
        webkit_web_context_get_security_manager(context);

    webkit_security_manager_register_uri_scheme_as_local(
        security,
        "vader"
    );

    webkit_security_manager_register_uri_scheme_as_secure(
        security,
        "vader"
    );

    webkit_security_manager_register_uri_scheme_as_cors_enabled(
        security,
        "vader"
    );
}

#endif

// --------------------------------------------------
// Main application
// --------------------------------------------------

int main() {

#ifdef __linux__
    registerVaderScheme();
#endif

    webview::webview w(true, nullptr);

    w.set_title("Vader");
    w.set_size(1280, 720, WEBVIEW_HINT_NONE);

    // ----------------------------------------------
    // Native file access
    // ----------------------------------------------

    w.bind(
        "readFile",
        [](const std::string& path) -> std::string {
            return readFile(path);
        }
    );

    w.bind(
        "writeFile",
        [](const std::string& req) -> std::string {
            auto split = req.find('|');

            if (split == std::string::npos) {
                return R"({"success":false})";
            }

            std::string path = req.substr(0, split);
            std::string content = req.substr(split + 1);

            bool result = writeFile(path, content);

            return result
                ? R"({"success":true})"
                : R"({"success":false})";
        }
    );

    // ----------------------------------------------
    // Platform detection
    // ----------------------------------------------

    w.bind(
        "getPlatform",
        [](const std::string&) -> std::string {

#ifdef _WIN32
            return "windows";
#elif __linux__
            return "linux";
#elif __APPLE__
            return "macos";
#else
            return "unknown";
#endif

        }
    );

    // ----------------------------------------------
    // Directory listing
    // ----------------------------------------------

    w.bind(
        "listDir",
        [](const std::string& dir) -> std::string {
            std::string result = "[";
            bool first = true;

            try {
                for (const auto& entry : fs::directory_iterator(dir)) {
                    if (!first) {
                        result += ",";
                    }

                    result += "\"";
                    result += entry.path().filename().string();
                    result += "\"";

                    first = false;
                }
            }
            catch (...) {
                return "[]";
            }

            result += "]";

            return result;
        }
    );

    // ----------------------------------------------
    // JavaScript API
    // ----------------------------------------------

    w.init(R"JS(

        // requestIdleCallback fallback
        if (!window.requestIdleCallback) {
            window.requestIdleCallback = function(callback, options = {}) {
                return setTimeout(() => {
                    const start = Date.now();

                    callback({
                        didTimeout: false,
                        timeRemaining: () =>
                            Math.max(0, 50 - (Date.now() - start))
                    });

                }, 1);
            };
        }

        if (!window.cancelIdleCallback) {
            window.cancelIdleCallback = function(id) {
                clearTimeout(id);
            };
        }

        // Native Vader API
        window.Vader = {

            fs: {

                readFile(path) {
                    return readFile(path);
                },

                writeFile(path, content) {
                    return JSON.parse(
                        writeFile(path + "|" + content)
                    );
                },

                listDir(path) {
                    return JSON.parse(
                        listDir(path)
                    );
                }

            },

            os: {

                platform() {
                    return getPlatform();
                }

            }

        };

    )JS");

    // ----------------------------------------------
    // Load frontend
    // ----------------------------------------------

#if VADER_DEV

    // Development: developer-defined URL
    w.navigate(VADER_DEV_URL);

#else

#ifdef __linux__

    // Linux production: embedded frontend
    w.navigate("vader://index.html");

#else

    // Non-Linux production fallback
    w.navigate(VADER_DEV_URL);

#endif

#endif

    // ----------------------------------------------
    // Run application
    // ----------------------------------------------

    w.run();

    return 0;
}
