
using Microsoft.UI.Xaml.Controls;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace App1
{
    public static class Native
    {
        private static int _requestSequence;
        private static int _passed;
        private static int _failed;

        private const int TimeoutMs = 5000;

        public static async Task RunTestsAsync(WebView2 webView)
        {
            _passed = 0;
            _failed = 0;

            Debug.WriteLine("");
            Debug.WriteLine("====================================");
            Debug.WriteLine(" VADER NATIVE BRIDGE TEST SUITE");
            Debug.WriteLine("====================================");

            try
            {
                await InstallResponseListener(webView);

                await TestSystem(webView);
                await TestFilesystem(webView);
                await TestSQLite(webView);
            }
            catch (Exception ex)
            {
                Debug.WriteLine($"[FATAL] {ex}");
                _failed++;
            }

            Debug.WriteLine("------------------------------------");
            Debug.WriteLine($"PASSED: {_passed}");
            Debug.WriteLine($"FAILED: {_failed}");
            Debug.WriteLine("------------------------------------");
        }

        // ============================================
        // RESPONSE LISTENER
        // ============================================

        private static async Task InstallResponseListener(WebView2 webView)
        {
            await webView.CoreWebView2.ExecuteScriptAsync(@"
                window.__vaderNativeTestResponses = {};

                window.chrome.webview.addEventListener('message', event => {
                    const message = event.data;

                    if (
                        message &&
                        typeof message.id === 'string' &&
                        typeof message.ok === 'boolean'
                    ) {
                        window.__vaderNativeTestResponses[message.id] = message;
                    }
                });
            ");

            Debug.WriteLine("[READY] WebView2 response listener installed.");
        }

        // ============================================
        // REQUEST TRANSPORT
        // ============================================

        private static async Task<JsonElement> SendAsync(
            WebView2 webView,
            string command,
            object args
        )
        {
            string id = $"native-test-{Interlocked.Increment(ref _requestSequence)}";

            var request = new
            {
                id,
                command,
                args
            };

            string requestJson = JsonSerializer.Serialize(request);

            // Send through the exact same channel as VaderJS.
            await webView.CoreWebView2.ExecuteScriptAsync(
                $"window.chrome.webview.postMessage({requestJson});"
            );

            string responseKey = JsonSerializer.Serialize(id);

            string pollScript =
                $"window.__vaderNativeTestResponses[{responseKey}] ?? null";

            var timeout = Stopwatch.StartNew();

            while (timeout.ElapsedMilliseconds < TimeoutMs)
            {
                string result =
                    await webView.CoreWebView2.ExecuteScriptAsync(pollScript);

                if (result != "null" && !string.IsNullOrWhiteSpace(result))
                {
                    using var document = JsonDocument.Parse(result);

                    JsonElement response =
                        document.RootElement.Clone();

                    await webView.CoreWebView2.ExecuteScriptAsync(
                        $"delete window.__vaderNativeTestResponses[{responseKey}];"
                    );

                    return response;
                }

                await Task.Delay(50);
            }

            throw new TimeoutException(
                $"No response received for command '{command}'."
            );
        }

        // ============================================
        // ASSERTIONS
        // ============================================

        private static void Pass(string name)
        {
            _passed++;
            Debug.WriteLine($"[PASS] {name}");
        }

        private static void Fail(string name, Exception ex)
        {
            _failed++;
            Debug.WriteLine($"[FAIL] {name}: {ex.Message}");
        }

        private static void AssertSuccess(
            JsonElement response,
            string command
        )
        {
            if (!response.TryGetProperty("ok", out var ok) ||
                !ok.GetBoolean())
            {
                string code = "UNKNOWN";
                string message = "Unknown native error.";

                if (response.TryGetProperty("error", out var error))
                {
                    code = error.TryGetProperty("code", out var c)
                        ? c.GetString() ?? code
                        : code;

                    message = error.TryGetProperty("message", out var m)
                        ? m.GetString() ?? message
                        : message;
                }

                throw new Exception(
                    $"{command}: {code} - {message}"
                );
            }
        }

        private static JsonElement GetData(JsonElement response)
        {
            return response.GetProperty("data");
        }

        private static async Task Test(
            WebView2 webView,
            string name,
            Func<Task> action
        )
        {
            try
            {
                await action();
                Pass(name);
            }
            catch (Exception ex)
            {
                Fail(name, ex);
            }
        }

        // ============================================
        // SYSTEM TESTS
        // ============================================

        private static async Task TestSystem(WebView2 webView)
        {
            await Test(webView, "system.platform", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "system.platform",
                    new { }
                );

                AssertSuccess(response, "system.platform");

                if (GetData(response).GetString() != "windows")
                    throw new Exception("Expected windows.");
            });

            await Test(webView, "system.arch", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "system.arch",
                    new { }
                );

                AssertSuccess(response, "system.arch");

                string? arch = GetData(response).GetString();

                if (string.IsNullOrWhiteSpace(arch))
                    throw new Exception("Architecture was empty.");
            });

            await Test(webView, "system.hostname", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "system.hostname",
                    new { }
                );

                AssertSuccess(response, "system.hostname");

                if (string.IsNullOrWhiteSpace(GetData(response).GetString()))
                    throw new Exception("Hostname was empty.");
            });
        }

        // ============================================
        // FILESYSTEM TESTS
        // ============================================

        private static async Task TestFilesystem(WebView2 webView)
        {
            string directory = "";

            await Test(webView, "paths.appData", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "paths.appData",
                    new { }
                );

                AssertSuccess(response, "paths.appData");

                directory = GetData(response).GetString()!;

                if (string.IsNullOrWhiteSpace(directory))
                    throw new Exception("App data path was empty.");
            });

            if (string.IsNullOrWhiteSpace(directory))
                return;

            string path = Path.Combine(
                directory,
                "native-bridge-test.txt"
            );

            await Test(webView, "fs.writeFile", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "fs.writeFile",
                    new
                    {
                        path,
                        data = "Hello from VaderJS Native!"
                    }
                );

                AssertSuccess(response, "fs.writeFile");
            });

            await Test(webView, "fs.readFile", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "fs.readFile",
                    new { path }
                );

                AssertSuccess(response, "fs.readFile");

                string content = GetData(response)
                    .GetProperty("content")
                    .GetString()!;

                if (content != "Hello from VaderJS Native!")
                    throw new Exception("File contents did not match.");
            });

            await Test(webView, "fs.exists", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "fs.exists",
                    new { path }
                );

                AssertSuccess(response, "fs.exists");

                if (!GetData(response).GetProperty("exists").GetBoolean())
                    throw new Exception("File should exist.");
            });

            await Test(webView, "fs.stat", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "fs.stat",
                    new { path }
                );

                AssertSuccess(response, "fs.stat");

                if (!GetData(response).GetProperty("isFile").GetBoolean())
                    throw new Exception("Expected a file.");
            });

            await Test(webView, "fs.remove", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "fs.remove",
                    new { path }
                );

                AssertSuccess(response, "fs.remove");
            });
        }

        // ============================================
        // SQLITE TESTS
        // ============================================

        private static async Task TestSQLite(WebView2 webView)
        {
            int databaseId = 0;

            await Test(webView, "db.open", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "db.open",
                    new
                    {
                        path = ":memory:"
                    }
                );

                AssertSuccess(response, "db.open");

                databaseId = GetData(response)
                    .GetProperty("id")
                    .GetInt32();
            });

            if (databaseId <= 0)
                return;

            await Test(webView, "db.createTable", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "db.exec",
                    new
                    {
                        id = databaseId,
                        sql = "CREATE TABLE tests (id INTEGER PRIMARY KEY, name TEXT);"
                    }
                );

                AssertSuccess(response, "db.exec CREATE");
            });

            await Test(webView, "db.insert", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "db.exec",
                    new
                    {
                        id = databaseId,
                        sql = "INSERT INTO tests (name) VALUES ($0);",
                        @params = new[] { "VaderJS" }
                    }
                );

                AssertSuccess(response, "db.exec INSERT");
            });

            await Test(webView, "db.select", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "db.exec",
                    new
                    {
                        id = databaseId,
                        sql = "SELECT name FROM tests;"
                    }
                );

                AssertSuccess(response, "db.exec SELECT");

                var rows = GetData(response).GetProperty("rows");

                if (rows.GetArrayLength() != 1)
                    throw new Exception("Expected one database row.");

                string? name = rows[0]
                    .GetProperty("name")
                    .GetString();

                if (name != "VaderJS")
                    throw new Exception("Unexpected database result.");
            });

            await Test(webView, "db.close", async () =>
            {
                var response = await SendAsync(
                    webView,
                    "db.close",
                    new { id = databaseId }
                );

                AssertSuccess(response, "db.close");
            });
        }
    }
}
