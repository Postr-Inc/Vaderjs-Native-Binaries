
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Windowing;
using Microsoft.Web.WebView2.Core;
using Microsoft.Data.Sqlite;
using System.Runtime.InteropServices.WindowsRuntime;
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Net.Http;
using System.Text;
using System.Text.Json;
using System.Threading.Tasks;
using System.Threading;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Security.Principal;

using Windows.ApplicationModel.DataTransfer;
using Windows.Storage.Pickers;
using Windows.Graphics;
using Windows.System;

namespace App1
{
    public static class Logger
    {
        private static readonly string LogDirectory =
            Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Vader"
            );

        private static readonly string LogFilePath =
            Path.Combine(LogDirectory, "app.log");

        private static readonly object LockObject = new();

        public static void Log(string message)
        {
             string line = $"[{DateTime.Now:HH:mm:ss}] {message}";

    Debug.WriteLine(line);
    Console.WriteLine(line);
            try
            {
                Directory.CreateDirectory(LogDirectory);

                lock (LockObject)
                {
                    File.AppendAllText(
                        LogFilePath,
                        $"[{DateTime.Now:yyyy-MM-dd HH:mm:ss.fff}] {message}{Environment.NewLine}"
                    );
                      
                }
            }
            catch { }
        }

        public static void LogException(Exception ex, string context = "")
        {
            Log($"ERROR [{context}]: {ex}");
        }
    }

    public sealed partial class MainWindow : Window
    {
        private const string AppName = "Vader";
        private const string AppVersion = "1.0.0";
        private const string AppId = "com.vader.app";

        private readonly string _dataDirectory;
        private readonly string _configDirectory;
        private readonly string _cacheDirectory;

        private readonly HttpClient _httpClient = new()
        {
            Timeout = TimeSpan.FromSeconds(30)
        };

        private readonly Dictionary<int, FileSystemWatcher> _watchers = new();
        private readonly Dictionary<int, Process> _processes = new();
        private readonly Dictionary<int, SqliteConnection> _databases = new();

        private readonly Dictionary<string, JsonElement> _memoryStore = new();

        private readonly object _watcherLock = new();
        private readonly object _processLock = new();
        private readonly object _databaseLock = new();

        private int _watcherSequence;
        private int _processSequence;
        private int _databaseSequence;

        private bool _isFullscreen;

        private string WebViewUrl =>
            new Uri(
                Path.Combine(
                    AppContext.BaseDirectory,
                    "Web",
                    "index.html"
                )
            ).AbsoluteUri;
        // ============================================================
        // CLEANUP
        // ============================================================

        private void MainWindow_Closed(
            object sender,
            WindowEventArgs args
        )
        {
            lock (_watcherLock)
            {
                foreach (var watcher in _watchers.Values)
                {
                    watcher.EnableRaisingEvents = false;
                    watcher.Dispose();
                }

                _watchers.Clear();
            }

            lock (_processLock)
            {
                foreach (var process in _processes.Values)
                {
                    try
                    {
                        if (!process.HasExited)
                            process.Kill(true);
                    }
                    catch { }

                    process.Dispose();
                }

                _processes.Clear();
            }

            lock (_databaseLock)
            {
                foreach (var database in _databases.Values)
                {
                    try
                    {
                        database.Close();
                        database.Dispose();
                    }
                    catch { }
                }

                _databases.Clear();
            }

            _httpClient.Dispose();

            Logger.Log("Vader Native closed.");
        }
        public MainWindow()
        {
            InitializeComponent();
            Closed += MainWindow_Closed;
            Title = "Vader";
            ExtendsContentIntoTitleBar = true;

            string localAppData =
                Environment.GetFolderPath(
                    Environment.SpecialFolder.LocalApplicationData
                );

            _dataDirectory = Path.Combine(localAppData, AppName, "Data");
            _configDirectory = Path.Combine(localAppData, AppName, "Config");
            _cacheDirectory = Path.Combine(
                Environment.GetFolderPath(
                    Environment.SpecialFolder.LocalApplicationData
                ),
                AppName,
                "Cache"
            );

            Directory.CreateDirectory(_dataDirectory);
            Directory.CreateDirectory(_configDirectory);
            Directory.CreateDirectory(_cacheDirectory);

            Logger.Log("Vader Native started.");

            MyWebView.Source = new Uri(WebViewUrl);

            InitializeWebView();
        }

        // ============================================================
        // WEBVIEW INITIALIZATION
        // ============================================================

        
private async void InitializeWebView()
{
    Logger.Log("InitializeWebView ENTERED");

    try
    {
        Logger.Log("Calling EnsureCoreWebView2Async...");

         Logger.Log("Starting WebView2 initialization...");

await MyWebView.EnsureCoreWebView2Async()
    .AsTask()
    .WaitAsync(TimeSpan.FromSeconds(30));

Logger.Log("WebView2 initialization successful.");

        Logger.Log("EnsureCoreWebView2Async completed.");

        var core = MyWebView.CoreWebView2;

        core.Settings.IsWebMessageEnabled = true;
        core.Settings.AreDefaultScriptDialogsEnabled = true;

        core.WebMessageReceived += OnWebMessageReceived;

        Logger.Log($"WebView source: {core.Source}");
        Logger.Log("WebView2 initialized.");

        Logger.Log("Calling Native.RunTestsAsync...");

        await Native.RunTestsAsync(MyWebView);

        Logger.Log("Native tests completed.");
    }
    catch (Exception ex)
    {
        Logger.LogException(ex, "InitializeWebView");
    }
}


        private async void OnWebMessageReceived(
            object? sender,
            CoreWebView2WebMessageReceivedEventArgs args
        )
        {
            string requestId = "";

            try
            {
                using JsonDocument document =
                    JsonDocument.Parse(args.WebMessageAsJson);

                JsonElement request = document.RootElement;

                if (request.ValueKind != JsonValueKind.Object)
                    throw new NativeException(
                        "INVALID_REQUEST",
                        "Request must be a JSON object."
                    );

                requestId = GetString(request, "id");

                string command = GetString(request, "command");

                if (string.IsNullOrWhiteSpace(command))
                    throw new NativeException(
                        "INVALID_COMMAND",
                        "A command string is required."
                    );

                JsonElement nativeArgs =
                    request.TryGetProperty("args", out var suppliedArgs) &&
                    suppliedArgs.ValueKind == JsonValueKind.Object
                        ? suppliedArgs
                        : default;

                object? data = await DispatchNative(command, nativeArgs);

                SendSuccess(requestId, data);
            }
            catch (NativeException ex)
            {
                SendError(requestId, ex.Code, ex.Message);
            }
            catch (Exception ex)
            {
                Logger.LogException(ex, "NativeDispatcher");

                SendError(
                    requestId,
                    "NATIVE_ERROR",
                    ex.Message
                );
            }
        }

        // ============================================================
        // JSON HELPERS
        // ============================================================

        private sealed class NativeException : Exception
        {
            public string Code { get; }

            public NativeException(string code, string message)
                : base(message)
            {
                Code = code;
            }
        }

        private static string GetString(
            JsonElement element,
            string name,
            string fallback = ""
        )
        {
            if (!element.TryGetProperty(name, out var value))
                return fallback;

            return value.ValueKind == JsonValueKind.String
                ? value.GetString() ?? fallback
                : fallback;
        }

        private static bool GetBool(
            JsonElement element,
            string name,
            bool fallback = false
        )
        {
            if (!element.TryGetProperty(name, out var value))
                return fallback;

            return value.ValueKind == JsonValueKind.True ||
                   (value.ValueKind != JsonValueKind.False && fallback);
        }

        private static int GetInt(
            JsonElement element,
            string name,
            int fallback = 0
        )
        {
            return element.TryGetProperty(name, out var value) &&
                   value.TryGetInt32(out int result)
                ? result
                : fallback;
        }

        private static JsonElement GetValue(
            JsonElement element,
            string name
        )
        {
            return element.TryGetProperty(name, out var value)
                ? value.Clone()
                : default;
        }

        private static object? JsonValue(JsonElement value)
        {
            if (value.ValueKind == JsonValueKind.Undefined)
                return null;

            return value;
        }

        private static string GetJsonText(JsonElement value)
        {
            if (value.ValueKind == JsonValueKind.String)
                return value.GetString() ?? "";

            if (value.ValueKind == JsonValueKind.Undefined)
                return "";

            return value.GetRawText();
        }

        private static void RequirePath(string path)
        {
            if (string.IsNullOrWhiteSpace(path))
                throw new NativeException(
                    "INVALID_ARGUMENT",
                    "A path is required."
                );
        }

        private static void RequireFile(string path)
        {
            RequirePath(path);

            if (!File.Exists(path))
                throw new NativeException(
                    "FILE_NOT_FOUND",
                    "File does not exist."
                );
        }

        // ============================================================
        // RESPONSE PROTOCOL
        // ============================================================

        private void SendSuccess(string id, object? data)
        {
            SendMessage(new
            {
                id,
                ok = true,
                data
            });
        }

        private void SendError(
            string id,
            string code,
            string message
        )
        {
            SendMessage(new
            {
                id,
                ok = false,
                error = new
                {
                    code,
                    message
                }
            });
        }

        private void SendMessage(object message)
        {
            try
            {
                if (MyWebView?.CoreWebView2 == null)
                    return;

                string json = JsonSerializer.Serialize(message);

                MyWebView.CoreWebView2.PostWebMessageAsJson(json);
            }
            catch (Exception ex)
            {
                Logger.LogException(ex, "SendMessage");
            }
        }

        private void EmitEvent(string name, object? payload)
        {
            SendMessage(new
            {
                type = "native.event",
                name,
                payload
            });
        }

        // ============================================================
        // DISPATCHER
        // ============================================================

        private async Task<object?> DispatchNative(
            string command,
            JsonElement args
        )
        {
            switch (command)
            {
                // ----------------------------------------------------
                // FILESYSTEM
                // ----------------------------------------------------

                case "fs.readFile":
                    {
                        string path = GetString(args, "path");
                        RequireFile(path);

                        string content = await File.ReadAllTextAsync(path);

                        return new { content };
                    }

                case "fs.writeFile":
                    {
                        string path = GetString(args, "path");
                        RequirePath(path);

                        JsonElement value = GetValue(args, "data");
                        string content = GetJsonText(value);

                        string? directory = Path.GetDirectoryName(path);

                        if (!string.IsNullOrEmpty(directory))
                            Directory.CreateDirectory(directory);

                        await File.WriteAllTextAsync(path, content);

                        return true;
                    }

                case "fs.exists":
                    {
                        string path = GetString(args, "path");
                        RequirePath(path);

                        return new
                        {
                            exists = File.Exists(path) || Directory.Exists(path)
                        };
                    }

                case "fs.listDir":
                    {
                        string path = GetString(args, "path", ".");
                        RequirePath(path);

                        if (!Directory.Exists(path))
                            throw new NativeException(
                                "DIRECTORY_NOT_FOUND",
                                "Directory does not exist."
                            );

                        var entries = Directory
                            .EnumerateFileSystemEntries(path)
                            .Select(entry =>
                            {
                                bool isDirectory = Directory.Exists(entry);

                                return new
                                {
                                    name = Path.GetFileName(entry),
                                    path = entry,
                                    isDir = isDirectory,
                                    isFile = File.Exists(entry)
                                };
                            })
                            .ToArray();

                        return new { entries };
                    }

                case "fs.mkdir":
                    {
                        string path = GetString(args, "path");
                        RequirePath(path);

                        Directory.CreateDirectory(path);

                        return true;
                    }

                case "fs.remove":
                    {
                        string path = GetString(args, "path");
                        RequirePath(path);

                        bool recursive = GetBool(args, "recursive");

                        if (Directory.Exists(path))
                            Directory.Delete(path, recursive);
                        else if (File.Exists(path))
                            File.Delete(path);
                        else
                            throw new NativeException(
                                "FILE_NOT_FOUND",
                                "Path does not exist."
                            );

                        return true;
                    }

                case "fs.rename":
                    {
                        string from = GetString(args, "from");
                        string to = GetString(args, "to");

                        RequirePath(from);
                        RequirePath(to);

                        if (Directory.Exists(from))
                            Directory.Move(from, to);
                        else
                            File.Move(from, to);

                        return true;
                    }

                case "fs.copy":
                    {
                        string from = GetString(args, "from");
                        string to = GetString(args, "to");

                        RequirePath(from);
                        RequirePath(to);

                        bool recursive = GetBool(args, "recursive");

                        if (Directory.Exists(from))
                        {
                            CopyDirectory(from, to, recursive);
                        }
                        else
                        {
                            File.Copy(from, to, true);
                        }

                        return true;
                    }

                case "fs.stat":
                    {
                        string path = GetString(args, "path");
                        RequirePath(path);

                        bool exists =
                            File.Exists(path) || Directory.Exists(path);

                        if (!exists)
                            return new
                            {
                                exists = false,
                                isDir = false,
                                isFile = false
                            };

                        bool isDirectory = Directory.Exists(path);
                        bool isFile = File.Exists(path);

                        var result = new Dictionary<string, object?>
                        {
                            ["exists"] = true,
                            ["isDir"] = isDirectory,
                            ["isFile"] = isFile
                        };

                        if (isFile)
                            result["size"] = new FileInfo(path).Length;

                        result["mtime"] =
                            new DateTimeOffset(
                                File.GetLastWriteTimeUtc(path)
                            ).ToUnixTimeSeconds();

                        return result;
                    }

                case "fs.watch":
                    return WatchDirectory(args);

                case "fs.unwatch":
                    return UnwatchDirectory(args);

                // ----------------------------------------------------
                // PATHS
                // ----------------------------------------------------

                case "paths.appData":
                    return EnsureAndReturn(_dataDirectory);

                case "paths.appConfig":
                    return EnsureAndReturn(_configDirectory);

                case "paths.appCache":
                    return EnsureAndReturn(_cacheDirectory);

                case "paths.temp":
                    return Path.GetTempPath();

                case "paths.home":
                    return Environment.GetFolderPath(
                        Environment.SpecialFolder.UserProfile
                    );

                case "paths.cwd":
                    return Environment.CurrentDirectory;

                // ----------------------------------------------------
                // HTTP
                // ----------------------------------------------------

                case "http.request":
                    return await HttpRequest(args);

                // ----------------------------------------------------
                // DIALOGS
                // ----------------------------------------------------

                case "dialog.openFile":
                    return await OpenFileDialog(args);

                case "dialog.saveFile":
                    return await SaveFileDialog(args);

                case "dialog.message":
                    await ShowMessageDialog(args);
                    return true;

                // ----------------------------------------------------
                // CLIPBOARD
                // ----------------------------------------------------

                case "clipboard.readText":
                    {
                        var content = Clipboard.GetContent();

                        string text = content.Contains(StandardDataFormats.Text)
                            ? await content.GetTextAsync()
                            : "";

                        return new { text };
                    }

                case "clipboard.writeText":
                    {
                        string text = GetString(args, "text");

                        var package = new DataPackage();
                        package.SetText(text);

                        Clipboard.SetContent(package);

                        return true;
                    }

                // ----------------------------------------------------
                // NOTIFICATIONS
                // ----------------------------------------------------

                case "notification.show":
                    return ShowNotification(args);

                // ----------------------------------------------------
                // PROCESSES
                // ----------------------------------------------------

                case "process.exec":
                    return await ProcessExec(args);

                case "process.spawn":
                    return ProcessSpawn(args);

                case "process.kill":
                    return ProcessKill(args);

                // ----------------------------------------------------
                // SHELL
                // ----------------------------------------------------

                case "shell.openExternal":
                    {
                        string url = GetString(args, "url");

                        if (string.IsNullOrWhiteSpace(url))
                            throw new NativeException(
                                "INVALID_ARGUMENT",
                                "Missing URL."
                            );

                        await Launcher.LaunchUriAsync(new Uri(url));

                        return true;
                    }

                case "shell.showInFolder":
                    {
                        string path = GetString(args, "path");
                        RequirePath(path);

                        if (!File.Exists(path) && !Directory.Exists(path))
                            throw new NativeException(
                                "FILE_NOT_FOUND",
                                "Path does not exist."
                            );

                        string explorerPath = File.Exists(path)
                            ? $"/select,\"{path}\""
                            : $"\"{path}\"";

                        Process.Start(
                            new ProcessStartInfo("explorer.exe", explorerPath)
                            {
                                UseShellExecute = true
                            }
                        );

                        return true;
                    }

                // ----------------------------------------------------
                // SQLITE
                // ----------------------------------------------------

                case "db.open":
                    return OpenDatabase(args);

                case "db.exec":
                    return ExecuteDatabase(args);

                case "db.close":
                    return CloseDatabase(args);

                // ----------------------------------------------------
                // STORE
                // ----------------------------------------------------

                case "store.get":
                    return StoreGet(args);

                case "store.set":
                    return StoreSet(args);

                // ----------------------------------------------------
                // SYSTEM
                // ----------------------------------------------------

                case "system.platform":
                    return "windows";

                case "system.arch":
                    return RuntimeInformation.ProcessArchitecture switch
                    {
                        Architecture.X64 => "x64",
                        Architecture.X86 => "x86",
                        Architecture.Arm64 => "arm64",
                        _ => "unknown"
                    };

                case "system.hostname":
                    return Environment.MachineName;

                case "system.username":
                    return Environment.UserName;

                case "system.version":
                    return AppVersion;

                case "system.appId":
                    return AppId;

                // ----------------------------------------------------
                // WINDOW
                // ----------------------------------------------------

                case "window.minimize":
                    GetOverlappedPresenter()?.Minimize();
                    return true;

                case "window.maximize":
                    GetOverlappedPresenter()?.Maximize();
                    return true;

                case "window.unmaximize":
                    GetOverlappedPresenter()?.Restore();
                    return true;

                case "window.fullscreen":
                    SetFullscreen(GetBool(args, "value", true));
                    return true;

                case "window.close":
                    Close();
                    return true;

                case "window.center":
                    CenterWindow();
                    return true;

                case "window.setTitle":
                    {
                        string title = GetString(args, "title");

                        Title = title;
                        AppWindow.Title = title;

                        return true;
                    }

                case "window.setSize":
                    {
                        int width = GetInt(args, "w", 1280);
                        int height = GetInt(args, "h", 720);

                        if (width <= 0 || height <= 0)
                            throw new NativeException(
                                "INVALID_ARGUMENT",
                                "Window dimensions must be positive."
                            );

                        AppWindow.Resize(new SizeInt32(width, height));

                        return true;
                    }

                case "window.alwaysOnTop":
                    {
                        var presenter = GetOverlappedPresenter();

                        if (presenter != null)
                            presenter.IsAlwaysOnTop =
                                GetBool(args, "value", true);

                        return true;
                    }

                case "window.resizable":
                    {
                        var presenter = GetOverlappedPresenter();

                        if (presenter != null)
                            presenter.IsResizable =
                                GetBool(args, "value", true);

                        return true;
                    }

                case "window.minSize":
                    throw new NativeException(
                        "NOT_IMPLEMENTED",
                        "Minimum window size is not yet implemented on this Windows backend."
                    );

                // ----------------------------------------------------
                // EVENTS
                // ----------------------------------------------------

                case "events.emit":
                    {
                        string name = GetString(args, "name");

                        if (string.IsNullOrWhiteSpace(name))
                            throw new NativeException(
                                "INVALID_ARGUMENT",
                                "Event name is required."
                            );

                        EmitEvent(name, JsonValue(GetValue(args, "payload")));

                        return true;
                    }

                default:
                    throw new NativeException(
                        "NOT_IMPLEMENTED",
                        $"Unsupported native command: {command}"
                    );
            }
        }

        // ============================================================
        // FILESYSTEM HELPERS
        // ============================================================

        private static string EnsureAndReturn(string path)
        {
            Directory.CreateDirectory(path);
            return path;
        }

        private static void CopyDirectory(
            string source,
            string destination,
            bool recursive
        )
        {
            var directory = new DirectoryInfo(source);

            if (!directory.Exists)
                throw new DirectoryNotFoundException(source);

            Directory.CreateDirectory(destination);

            foreach (FileInfo file in directory.GetFiles())
            {
                string target = Path.Combine(
                    destination,
                    file.Name
                );

                file.CopyTo(target, true);
            }

            if (!recursive)
                return;

            foreach (DirectoryInfo subdirectory in directory.GetDirectories())
            {
                CopyDirectory(
                    subdirectory.FullName,
                    Path.Combine(destination, subdirectory.Name),
                    true
                );
            }
        }

        // ============================================================
        // FILE WATCHERS
        // ============================================================

        private object WatchDirectory(JsonElement args)
        {
            string path = GetString(args, "path");
            RequirePath(path);

            if (!Directory.Exists(path) && !File.Exists(path))
                throw new NativeException(
                    "PATH_NOT_FOUND",
                    "Path does not exist."
                );

            bool isFile = File.Exists(path);

            string watchPath = isFile
                ? Path.GetDirectoryName(path)!
                : path;

            var watcher = new FileSystemWatcher(watchPath)
            {
                IncludeSubdirectories = !isFile,
                NotifyFilter =
                    NotifyFilters.FileName |
                    NotifyFilters.DirectoryName |
                    NotifyFilters.LastWrite |
                    NotifyFilters.Size
            };

            int id = Interlocked.Increment(ref _watcherSequence);

            watcher.Created += (_, e) =>
                EmitFileChange(e.FullPath, "", "created");

            watcher.Deleted += (_, e) =>
                EmitFileChange(e.FullPath, "", "deleted");

            watcher.Changed += (_, e) =>
                EmitFileChange(e.FullPath, "", "changed");

            watcher.Renamed += (_, e) =>
                EmitFileChange(e.FullPath, e.OldFullPath, "renamed");

            watcher.EnableRaisingEvents = true;

            lock (_watcherLock)
                _watchers[id] = watcher;

            return new { id };
        }

        private void EmitFileChange(
            string path,
            string other,
            string kind
        )
        {
            EmitEvent("fs.change", new
            {
                path,
                other,
                kind
            });
        }

        private object UnwatchDirectory(JsonElement args)
        {
            int id = GetInt(args, "id");

            lock (_watcherLock)
            {
                if (!_watchers.TryGetValue(id, out var watcher))
                    throw new NativeException(
                        "NOT_FOUND",
                        "Unknown watcher ID."
                    );

                watcher.EnableRaisingEvents = false;
                watcher.Dispose();

                _watchers.Remove(id);
            }

            return true;
        }

        // ============================================================
        // HTTP
        // ============================================================

        private async Task<object> HttpRequest(JsonElement args)
        {
            string url = GetString(args, "url");

            if (string.IsNullOrWhiteSpace(url))
                throw new NativeException(
                    "INVALID_ARGUMENT",
                    "Missing URL."
                );

            string method = GetString(args, "method", "GET");

            using var request = new HttpRequestMessage(
                new HttpMethod(method),
                url
            );

            if (args.TryGetProperty("headers", out var headers) &&
                headers.ValueKind == JsonValueKind.Object)
            {
                foreach (var header in headers.EnumerateObject())
                {
                    string value = GetJsonText(header.Value);

                    if (!request.Headers.TryAddWithoutValidation(
                        header.Name,
                        value
                    ))
                    {
                        request.Content ??= new StringContent("");

                        request.Content.Headers.TryAddWithoutValidation(
                            header.Name,
                            value
                        );
                    }
                }
            }

            if (args.TryGetProperty("body", out var body) &&
                body.ValueKind != JsonValueKind.Null)
            {
                string content = GetJsonText(body);

                string contentType = GetString(
                    args,
                    "contentType",
                    "application/json"
                );

                request.Content = new StringContent(
                    content,
                    Encoding.UTF8,
                    contentType
                );
            }

            using var response = await _httpClient.SendAsync(
                request,
                HttpCompletionOption.ResponseContentRead
            );

            string responseBody =
                await response.Content.ReadAsStringAsync();

            var responseHeaders =
                new Dictionary<string, string>(
                    StringComparer.OrdinalIgnoreCase
                );

            foreach (var header in response.Headers)
                responseHeaders[header.Key] =
                    string.Join(", ", header.Value);

            foreach (var header in response.Content.Headers)
                responseHeaders[header.Key] =
                    string.Join(", ", header.Value);

            return new
            {
                status = (int)response.StatusCode,
                body = responseBody,
                headers = responseHeaders
            };
        }

        // ============================================================
        // DIALOGS
        // ============================================================

        private async Task<object?> OpenFileDialog(JsonElement args)
        {
            var picker = new FileOpenPicker();

            picker.FileTypeFilter.Add("*");

            WinRT.Interop.InitializeWithWindow.Initialize(
                picker,
                WinRT.Interop.WindowNative.GetWindowHandle(this)
            );

            var file = await picker.PickSingleFileAsync();

            return new
            {
                path = file?.Path
            };
        }

        private async Task<object?> SaveFileDialog(JsonElement args)
        {
            var picker = new FileSavePicker();

            picker.SuggestedStartLocation =
                Windows.Storage.Pickers.PickerLocationId.DocumentsLibrary;

            picker.FileTypeChoices.Add(
                "All files",
                new List<string> { "." }
            );

            picker.SuggestedFileName =
                GetString(args, "fileName", "untitled");

            WinRT.Interop.InitializeWithWindow.Initialize(
                picker,
                WinRT.Interop.WindowNative.GetWindowHandle(this)
            );

            var file = await picker.PickSaveFileAsync();

            return new
            {
                path = file?.Path
            };
        }

        private async Task ShowMessageDialog(JsonElement args)
        {
            var dialog = new ContentDialog
            {
                Title = GetString(args, "title", AppName),
                Content = GetString(args, "message"),
                CloseButtonText = "OK",
                XamlRoot = (Content as FrameworkElement)?.XamlRoot
            };

            await dialog.ShowAsync();
        }

        // ============================================================
        // NOTIFICATIONS
        // ============================================================

       private object ShowNotification(JsonElement args)
{
    string title = GetString(args, "title", AppName);
    string body = GetString(args, "body");

    try
    {
        var notification = new Microsoft.Windows.AppNotifications.AppNotification(
            $"<toast><visual><binding template=\"ToastGeneric\">" +
            $"<text>{System.Security.SecurityElement.Escape(title)}</text>" +
            $"<text>{System.Security.SecurityElement.Escape(body)}</text>" +
            "</binding></visual></toast>"
        );

        Microsoft.Windows.AppNotifications
            .AppNotificationManager.Default
            .Show(notification);

        return true;
    }
    catch (Exception ex)
    {
        Logger.LogException(ex, "Notification");

        throw new NativeException(
            "NOTIFICATION_FAILED",
            ex.Message
        );
    }
}

        // ============================================================
        // PROCESSES
        // ============================================================

        private static ProcessStartInfo CreateProcessStartInfo(
            JsonElement args,
            bool redirect
        )
        {
            string command = GetString(args, "cmd");

            if (string.IsNullOrWhiteSpace(command))
                throw new NativeException(
                    "INVALID_ARGUMENT",
                    "Missing command."
                );

            var info = new ProcessStartInfo
            {
                FileName = command,
                UseShellExecute = false,
                RedirectStandardOutput = redirect,
                RedirectStandardError = redirect,
                CreateNoWindow = true
            };

            if (args.TryGetProperty("args", out var arguments) &&
                arguments.ValueKind == JsonValueKind.Array)
            {
                foreach (var argument in arguments.EnumerateArray())
                {
                    if (argument.ValueKind != JsonValueKind.String)
                        throw new NativeException(
                            "INVALID_ARGUMENT",
                            "Process arguments must be strings."
                        );

                    info.ArgumentList.Add(argument.GetString() ?? "");
                }
            }

            string cwd = GetString(args, "cwd");

            if (!string.IsNullOrWhiteSpace(cwd))
                info.WorkingDirectory = cwd;

            return info;
        }

        private async Task<object> ProcessExec(JsonElement args)
        {
            var info = CreateProcessStartInfo(args, true);

            using var process = new Process
            {
                StartInfo = info
            };

            process.Start();

            Task<string> stdoutTask =
                process.StandardOutput.ReadToEndAsync();

            Task<string> stderrTask =
                process.StandardError.ReadToEndAsync();

            await process.WaitForExitAsync();

            return new
            {
                exitCode = process.ExitCode,
                stdout = await stdoutTask,
                stderr = await stderrTask
            };
        }

        private object ProcessSpawn(JsonElement args)
        {
            var info = CreateProcessStartInfo(args, false);

            var process = new Process
            {
                StartInfo = info,
                EnableRaisingEvents = true
            };

            if (!process.Start())
                throw new NativeException(
                    "PROCESS_START_FAILED",
                    "Unable to start process."
                );

            int id = Interlocked.Increment(ref _processSequence);

            lock (_processLock)
                _processes[id] = process;

            process.Exited += (_, _) =>
            {
                int exitCode = -1;

                try
                {
                    exitCode = process.ExitCode;
                }
                catch { }

                EmitEvent("process.exit", new
                {
                    id,
                    code = exitCode,
                    signaled = false
                });

                lock (_processLock)
                    _processes.Remove(id);

                process.Dispose();
            };

            return new
            {
                id,
                pid = process.Id
            };
        }

        private object ProcessKill(JsonElement args)
        {
            int id = GetInt(args, "id");

            lock (_processLock)
            {
                if (!_processes.TryGetValue(id, out var process))
                    throw new NativeException(
                        "NOT_FOUND",
                        "Unknown process ID."
                    );

                process.Kill(true);
            }

            return true;
        }

        // ============================================================
        // SQLITE
        // ============================================================

        private object OpenDatabase(JsonElement args)
        {
            string path = GetString(args, "path");

            if (string.IsNullOrWhiteSpace(path))
            {
                Directory.CreateDirectory(_dataDirectory);

                path = Path.Combine(
                    _dataDirectory,
                    "app.db"
                );
            }

            string? directory = Path.GetDirectoryName(path);

            if (!string.IsNullOrWhiteSpace(directory))
                Directory.CreateDirectory(directory);

            var connection = new SqliteConnection(
                new SqliteConnectionStringBuilder
                {
                    DataSource = path
                }.ToString()
            );

            connection.Open();

            int id = Interlocked.Increment(ref _databaseSequence);

            lock (_databaseLock)
                _databases[id] = connection;

            return new { id };
        }

        private object ExecuteDatabase(JsonElement args)
        {
            int id = GetInt(args, "id");
            string sql = GetString(args, "sql");

            if (string.IsNullOrWhiteSpace(sql))
                throw new NativeException(
                    "INVALID_ARGUMENT",
                    "SQL statement is required."
                );

            SqliteConnection connection;

            lock (_databaseLock)
            {
                if (!_databases.TryGetValue(id, out connection!))
                    throw new NativeException(
                        "NOT_FOUND",
                        "Unknown database ID."
                    );
            }

            using var command = connection.CreateCommand();

            command.CommandText = sql;

            if (args.TryGetProperty("params", out var parameters) &&
                parameters.ValueKind == JsonValueKind.Array)
            {
                int index = 0;

                foreach (var parameter in parameters.EnumerateArray())
                {
                    var sqlParameter = command.CreateParameter();

                    sqlParameter.ParameterName = $"${index++}";

                    sqlParameter.Value = parameter.ValueKind switch
                    {
                        JsonValueKind.Null => DBNull.Value,
                        JsonValueKind.String => parameter.GetString()!,
                        JsonValueKind.True => 1,
                        JsonValueKind.False => 0,
                        JsonValueKind.Number when parameter.TryGetInt64(out long integer) => integer,
                        JsonValueKind.Number => parameter.GetDouble(),
                        _ => parameter.GetRawText()
                    };

                    command.Parameters.Add(sqlParameter);
                }
            }

            var rows = new List<Dictionary<string, object?>>();

            using var reader = command.ExecuteReader();

            while (reader.Read())
            {
                var row = new Dictionary<string, object?>();

                for (int column = 0; column < reader.FieldCount; column++)
                {
                    object value = reader.GetValue(column);

                    if (value is byte[] bytes)
                        value = Convert.ToBase64String(bytes);

                    row[reader.GetName(column)] =
                        value == DBNull.Value ? null : value;
                }

                rows.Add(row);
            }

            int changes = command.ExecuteNonQuery();

            using var idCommand = connection.CreateCommand();
            idCommand.CommandText = "SELECT last_insert_rowid();";

            long lastInsertId = Convert.ToInt64(idCommand.ExecuteScalar());

            return new
            {
                rows,
                lastInsertId,
                changes
            };
        }

        private object CloseDatabase(JsonElement args)
        {
            int id = GetInt(args, "id");

            lock (_databaseLock)
            {
                if (!_databases.TryGetValue(id, out var connection))
                    throw new NativeException(
                        "NOT_FOUND",
                        "Unknown database ID."
                    );

                connection.Close();
                connection.Dispose();

                _databases.Remove(id);
            }

            return true;
        }

        // ============================================================
        // STORE
        // ============================================================

        private string StorePath =>
            Path.Combine(_configDirectory, "store.json");

        private Dictionary<string, JsonElement> ReadStore()
        {
            try
            {
                if (!File.Exists(StorePath))
                    return new();

                string contents = File.ReadAllText(StorePath);

                return JsonSerializer.Deserialize<
                    Dictionary<string, JsonElement>
                >(contents) ?? new();
            }
            catch
            {
                return new();
            }
        }

        private object StoreGet(JsonElement args)
        {
            string key = GetString(args, "key");

            if (string.IsNullOrWhiteSpace(key))
                throw new NativeException(
                    "INVALID_ARGUMENT",
                    "Missing key."
                );

            var store = ReadStore();

            return new
            {
                value = store.TryGetValue(key, out var value)
                    ? value
                    : (JsonElement?)null
            };
        }

        private object StoreSet(JsonElement args)
        {
            string key = GetString(args, "key");

            if (string.IsNullOrWhiteSpace(key))
                throw new NativeException(
                    "INVALID_ARGUMENT",
                    "Missing key."
                );

            Directory.CreateDirectory(_configDirectory);

            var store = ReadStore();

            JsonElement value = GetValue(args, "value");

            store[key] = value.ValueKind == JsonValueKind.Undefined
                ? JsonDocument.Parse("null").RootElement.Clone()
                : value;

            string temporary = StorePath + ".tmp";

            File.WriteAllText(
                temporary,
                JsonSerializer.Serialize(store)
            );

            File.Move(temporary, StorePath, true);

            return true;
        }

        // ============================================================
        // WINDOW OPERATIONS
        // ============================================================

        private OverlappedPresenter? GetOverlappedPresenter()
        {
            return AppWindow.Presenter as OverlappedPresenter;
        }

        private void CenterWindow()
        {
            var displayArea = DisplayArea.GetFromWindowId(
                AppWindow.Id,
                DisplayAreaFallback.Nearest
            );

            if (displayArea == null)
                return;

            var workArea = displayArea.WorkArea;
            var size = AppWindow.Size;

            AppWindow.Move(new PointInt32(
                workArea.X + (workArea.Width - size.Width) / 2,
                workArea.Y + (workArea.Height - size.Height) / 2
            ));
        }

        private void SetFullscreen(bool enabled)
        {
            if (enabled == _isFullscreen)
                return;

            if (enabled)
            {
                AppWindow.SetPresenter(
                    AppWindowPresenterKind.FullScreen
                );

                _isFullscreen = true;
            }
            else
            {
                AppWindow.SetPresenter(
                    AppWindowPresenterKind.Overlapped
                );

                _isFullscreen = false;
            }
        }

        // ============================================================
        // CLEANUP
        // ============================================================

    }
}
