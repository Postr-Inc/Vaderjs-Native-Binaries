package com.example.Postly

import android.annotation.SuppressLint
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Bundle
import android.os.Message
import android.speech.tts.TextToSpeech
import android.util.Log
import android.view.KeyEvent
import android.webkit.SslErrorHandler
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebChromeClient
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.Toast
import android.app.AlertDialog
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import java.util.Locale

class MainActivity : ComponentActivity() {

    lateinit var webView: WebView
    lateinit var androidBridge: AndroidBridge

    private val baseUrl = "http://169.254.83.107:3000/"
    private val diagnosticsEnabled = true
    private var textToSpeech: TextToSpeech? = null
    private var textToSpeechReady = false
    private var pendingSpeech: String? = null

    @SuppressLint("SetJavaScriptEnabled", "AddJavascriptInterface")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        webView = WebView(this)
        setContentView(webView)

        if (diagnosticsEnabled) {
            textToSpeech = TextToSpeech(this) { status ->
                textToSpeechReady = status == TextToSpeech.SUCCESS
                if (textToSpeechReady) {
                    pendingSpeech?.let(::speakError)
                    pendingSpeech = null
                }
            }
            installUncaughtExceptionReporter()
            showPendingNativeError()
        }

        // --- WebView Settings ---
        webView.settings.apply {
            javaScriptEnabled = true
            allowFileAccess = true
            allowContentAccess = true
            allowFileAccessFromFileURLs = true
            allowUniversalAccessFromFileURLs = true
            domStorageEnabled = true
            databaseEnabled = true
            mediaPlaybackRequiresUserGesture = false

            setSupportMultipleWindows(false)
            loadWithOverviewMode = true
            useWideViewPort = true
            builtInZoomControls = true
            displayZoomControls = false
            setSupportZoom(true)

            javaScriptCanOpenWindowsAutomatically = false
            loadsImagesAutomatically = true
        }

        webView.isFocusable = true
        webView.isFocusableInTouchMode = true
        webView.requestFocus()

        // --- JS Bridge ---
        androidBridge = AndroidBridge(this, webView, baseUrl, ::reportNativeError)
        webView.addJavascriptInterface(androidBridge, "Android")

        // --- WebViewClient ---
        webView.webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView?, url: String?): Boolean {
                return if (url != null && url.startsWith(baseUrl)) {
                    false
                } else {
                    Toast.makeText(
                        this@MainActivity,
                        "Blocked external navigation",
                        Toast.LENGTH_SHORT
                    ).show()
                    true
                }
            }

            override fun onPageFinished(view: WebView?, url: String?) {
                view?.evaluateJavascript(
                    "console.log('Android bridge ready:', !!window.Android)",
                    null
                )
            }

            override fun onReceivedError(
                view: WebView?,
                request: WebResourceRequest?,
                error: WebResourceError?
            ) {
                super.onReceivedError(view, request, error)
                if (diagnosticsEnabled && request?.isForMainFrame == true) {
                    val code = error?.errorCode ?: -1
                    val description = error?.description?.toString() ?: "Unknown WebView load error"
                    val location = request.url?.let { "${it.host}${it.path}" } ?: "unknown URL"
                    reportNativeError(
                        "WEBVIEW_LOAD_$code",
                        "$description\nURL: $location"
                    )
                }
            }

            override fun onReceivedHttpError(
                view: WebView?,
                request: WebResourceRequest?,
                errorResponse: WebResourceResponse?
            ) {
                super.onReceivedHttpError(view, request, errorResponse)
                if (diagnosticsEnabled && request?.isForMainFrame == true) {
                    val status = errorResponse?.statusCode ?: -1
                    val reason = errorResponse?.reasonPhrase ?: "HTTP error"
                    val location = request.url?.let { "${it.host}${it.path}" } ?: "unknown URL"
                    reportNativeError(
                        "WEBVIEW_HTTP_$status",
                        "$reason\nURL: $location"
                    )
                }
            }

            override fun onReceivedSslError(
                view: WebView?,
                handler: SslErrorHandler?,
                error: android.net.http.SslError?
            ) {
                handler?.cancel()
                if (diagnosticsEnabled) {
                    val code = error?.primaryError ?: -1
                    reportNativeError("WEBVIEW_SSL_$code", error?.toString() ?: "SSL error")
                }
            }
        }

        // --- Block popups ---
        webView.webChromeClient = object : WebChromeClient() {
            override fun onCreateWindow(
                view: WebView?,
                isDialog: Boolean,
                isUserGesture: Boolean,
                resultMsg: Message?
            ): Boolean = false
        }

        // --- Back button → JS ---
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                webView.evaluateJavascript(
                    "window.onNativeKey && window.onNativeKey(4)",
                    null
                )
            }
        })

        webView.loadUrl(baseUrl)
    }

    fun reportNativeError(code: String, message: String, throwable: Throwable? = null) {
        if (!diagnosticsEnabled) return

        val details = buildString {
            append("Code: ")
            append(code)
            append("\n")
            append(message)
            if (throwable != null) {
                append("\n")
                append(Log.getStackTraceString(throwable))
            }
        }
        Log.e("VaderAndroid", details, throwable)

        runOnUiThread {
            if (isFinishing || isDestroyed) return@runOnUiThread
            AlertDialog.Builder(this)
                .setTitle("Android error: $code")
                .setMessage(details)
                .setPositiveButton("Speak") { _, _ ->
                    speakError("Android error $code. ${message.take(400)}")
                }
                .setNeutralButton("Copy") { _, _ ->
                    val clipboard = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                    clipboard.setPrimaryClip(ClipData.newPlainText("Android error", details))
                    Toast.makeText(this, "Error copied", Toast.LENGTH_SHORT).show()
                }
                .setNegativeButton("Close", null)
                .show()
        }
    }

    private fun speakError(message: String) {
        if (!textToSpeechReady) {
            pendingSpeech = message
            return
        }
        textToSpeech?.speak(message, TextToSpeech.QUEUE_FLUSH, null, "android-error")
    }

    private fun installUncaughtExceptionReporter() {
        val previousHandler = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { thread, throwable ->
            val details = buildString {
                append("Thread: ")
                append(thread.name)
                append("\n")
                append(throwable::class.java.name)
                append(": ")
                append(throwable.message ?: "No error message")
                append("\n")
                append(Log.getStackTraceString(throwable))
            }
            getSharedPreferences("android_diagnostics", MODE_PRIVATE)
                .edit()
                .putString("pending_error", details)
                .commit()
            Log.e("VaderAndroid", "KOTLIN_UNCAUGHT_EXCEPTION\n$details", throwable)
            previousHandler?.uncaughtException(thread, throwable)
        }
    }

    private fun showPendingNativeError() {
        val preferences = getSharedPreferences("android_diagnostics", MODE_PRIVATE)
        val details = preferences.getString("pending_error", null) ?: return
        preferences.edit().remove("pending_error").commit()
        reportNativeError("KOTLIN_UNCAUGHT_EXCEPTION", details)
    }

    override fun onDestroy() {
        if (::androidBridge.isInitialized) androidBridge.cleanup()
        textToSpeech?.stop()
        textToSpeech?.shutdown()
        super.onDestroy()
    }

    // --- Permission result forwarding ---
    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        androidBridge.onPermissionResult(requestCode, grantResults)
    }

    // --- DPAD / media keys ---
    @SuppressLint("RestrictedApi")
    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (event.action == KeyEvent.ACTION_DOWN) {
            val handled = when (event.keyCode) {
                KeyEvent.KEYCODE_DPAD_UP,
                KeyEvent.KEYCODE_DPAD_DOWN,
                KeyEvent.KEYCODE_DPAD_LEFT,
                KeyEvent.KEYCODE_DPAD_RIGHT,
                KeyEvent.KEYCODE_DPAD_CENTER,
                KeyEvent.KEYCODE_BACK,
                KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE -> {
                    webView.post {
                        webView.evaluateJavascript(
                            "window.onNativeKey && window.onNativeKey(${event.keyCode})",
                            null
                        )
                    }
                    true
                }
                else -> false
            }
            if (handled) return true
        }
        return super.dispatchKeyEvent(event)
    }
}