package com.ominix.vidiio.data.update

import android.content.ClipData
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.util.Log
import androidx.core.content.FileProvider
import com.ominix.vidiio.BuildConfig
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request
import org.json.JSONObject
import java.io.File
import java.io.IOException

/** A newer release found on GitHub. */
data class AppUpdate(
    val version: String,
    val notes: String,
    val apkUrl: String,
    val sizeBytes: Long,
    val assetName: String = "",
)

/** Progress of the update download that [AppUpdater] runs in the background. */
sealed interface UpdateInstallState {
    data object Idle : UpdateInstallState
    data class Downloading(val progress: Float) : UpdateInstallState
    data class Error(val message: String) : UpdateInstallState
}

/**
 * Updates from GitHub Releases: the latest release of [REPO] is compared with this build's
 * versionName, the APK asset that fits this device (its ABI split, else the universal APK)
 * is downloaded in the background and handed to the system installer.
 *
 * Android only installs it over this app when it is signed with the same key, so release APKs
 * must be built on the same machine (or with the same keystore) as the installed one.
 */
class AppUpdater(private val context: Context, private val client: OkHttpClient) {

    /** The update the app is currently offering; UpdatePrompt shows it and clears it when dismissed. */
    val offered = MutableStateFlow<AppUpdate?>(null)

    /**
     * Download progress and errors. Kept here, not in a screen, so the download keeps going
     * when the prompt leaves the screen and the error is still readable when it returns.
     */
    val installState = MutableStateFlow<UpdateInstallState>(UpdateInstallState.Idle)

    /** Lives as long as the app process: a screen leaving composition must not cancel the download. */
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)

    private val prefs by lazy { context.getSharedPreferences("app_updater_prefs", Context.MODE_PRIVATE) }

    fun ignoreVersion(version: String) {
        prefs.edit().putString("ignored_version", version).apply()
        offered.value = null
        clearInstallError()
    }

    fun getIgnoredVersion(): String? = prefs.getString("ignored_version", null)

    fun clearInstallError() {
        if (installState.value is UpdateInstallState.Error) installState.value = UpdateInstallState.Idle
    }

    /**
     * The latest release if it is newer than this build, else null. Never throws.
     *
     * [respectIgnored] is false for the manual "Check for updates" button: a version the
     * viewer skipped with "Don't show again" is still offered when they ask by hand.
     */
    suspend fun check(respectIgnored: Boolean = true): AppUpdate? = withContext(Dispatchers.IO) {
        try {
            val request = Request.Builder()
                .url("https://api.github.com/repos/$REPO/releases/latest")
                .header("Accept", "application/vnd.github+json")
                .build()
            client.newCall(request).execute().use { response ->
                if (!response.isSuccessful) return@withContext null
                val release = JSONObject(response.body.string())
                val version = release.optString("tag_name").removePrefix("v").removePrefix("V")
                if (respectIgnored && version == getIgnoredVersion()) return@withContext null
                if (!isNewer(version, BuildConfig.VERSION_NAME)) return@withContext null
                val assets = release.optJSONArray("assets") ?: return@withContext null
                val assetList = (0 until assets.length()).map { assets.getJSONObject(it) }
                val apk = pickApkAsset(assetList, deviceAbis()) ?: return@withContext null
                val apkUrl = apk.optString("browser_download_url")
                if (apkUrl.isEmpty()) return@withContext null
                if (version == getIgnoredVersion()) prefs.edit().remove("ignored_version").apply()
                AppUpdate(
                    version = version,
                    notes = release.optString("body").take(1_000),
                    apkUrl = apkUrl,
                    sizeBytes = apk.optLong("size"),
                    assetName = apk.optString("name"),
                )
            }
        } catch (e: Exception) {
            if (e is CancellationException) throw e
            Log.w(TAG, "Update check failed", e)
            null
        }
    }

    /**
     * ABIs this device can run, best match first: the ABI of the installed APK first (the
     * native-library folder of the installed split, e.g. "arm64" -> "arm64-v8a"), then every
     * ABI the device supports in its own preference order.
     */
    private fun deviceAbis(): List<String> {
        val abis = ArrayList<String>()
        val installed = runCatching {
            val dir = context.applicationInfo.nativeLibraryDir ?: return@runCatching null
            when (File(dir).name.lowercase()) {
                "arm64" -> "arm64-v8a"
                "arm" -> "armeabi-v7a"
                "x86_64" -> "x86_64"
                "x86" -> "x86"
                else -> null
            }
        }.getOrNull()
        if (installed != null) abis.add(installed)
        for (abi in Build.SUPPORTED_ABIS) if (abi !in abis) abis.add(abi)
        return abis
    }

    /**
     * Downloads [update] and opens the system installer. Runs in the updater's own scope, so
     * closing the prompt does not cancel it; progress and errors go to [installState].
     */
    fun downloadAndInstall(update: AppUpdate) {
        if (installState.value is UpdateInstallState.Downloading) return
        installState.value = UpdateInstallState.Downloading(0f)
        scope.launch {
            try {
                val apk = download(update) { p -> installState.value = UpdateInstallState.Downloading(p) }
                install(apk)
                offered.value = null
                installState.value = UpdateInstallState.Idle
            } catch (e: Exception) {
                if (e is CancellationException) throw e
                Log.w(TAG, "Update download failed", e)
                installState.value = UpdateInstallState.Error(e.message ?: "unknown error")
            }
        }
    }

    /** Downloads the update's APK, reporting progress 0..1. */
    suspend fun download(update: AppUpdate, onProgress: (Float) -> Unit): File = withContext(Dispatchers.IO) {
        val dir = File(context.cacheDir, "updates").apply { mkdirs() }
        dir.listFiles()?.forEach { it.delete() }
        val part = File(dir, "vidiio-${update.version}.apk.part")
        val target = File(dir, "vidiio-${update.version}.apk")
        client.newCall(Request.Builder().url(update.apkUrl).build()).execute().use { response ->
            if (!response.isSuccessful) throw IOException("Download failed (HTTP ${response.code})")
            val body = response.body
            val total = body.contentLength().takeIf { it > 0 } ?: update.sizeBytes
            body.byteStream().use { input ->
                part.outputStream().use { output ->
                    val buffer = ByteArray(64 * 1024)
                    var done = 0L
                    while (true) {
                        val n = input.read(buffer)
                        if (n < 0) break
                        output.write(buffer, 0, n)
                        done += n
                        if (total > 0) onProgress((done.toFloat() / total).coerceIn(0f, 1f))
                    }
                    if (done == 0L) throw IOException("Downloaded file is empty")
                    if (total > 0 && done < total) {
                        throw IOException("Download incomplete ($done of $total bytes)")
                    }
                }
            }
        }
        // Only a complete file gets the final name the installer opens.
        if (!part.renameTo(target)) {
            part.copyTo(target, overwrite = true)
            part.delete()
        }
        onProgress(1f)
        target
    }

    /** False until the viewer lets this app install apps; [openInstallPermission] takes them there. */
    fun canInstall(): Boolean =
        Build.VERSION.SDK_INT < Build.VERSION_CODES.O || context.packageManager.canRequestPackageInstalls()

    fun openInstallPermission() {
        // The per-app screen first; some Android TV builds lack it, so fall back to the
        // global unknown-sources screen and then to Security settings.
        val candidates = listOf(
            Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:${context.packageName}")),
            Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES),
            Intent(Settings.ACTION_SECURITY_SETTINGS),
        )
        for (intent in candidates) {
            intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            if (runCatching { context.startActivity(intent) }.isSuccess) return
        }
        Log.w(TAG, "No install-permission screen")
    }

    /** Opens the system installer on [apk]. */
    fun install(apk: File) {
        if (!apk.exists() || apk.length() == 0L) throw IOException("Update file is missing")
        val uri = FileProvider.getUriForFile(context, "${context.packageName}.updates", apk)
        val intent = Intent(Intent.ACTION_VIEW)
            .setDataAndType(uri, "application/vnd.android.package-archive")
            .addFlags(
                Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK or
                    Intent.FLAG_ACTIVITY_CLEAR_TOP
            )
        // Older installers only receive the read grant when the URI is also in the clip data.
        intent.clipData = ClipData.newRawUri("Vidiio update", uri)
        context.startActivity(intent)
    }

    companion object {
        private const val TAG = "AppUpdater"
        const val REPO = "ominixisboss/vidiio"

        /** True when [candidate] ("1.10.0") is a higher dotted version than [current] ("1.9.2"). */
        fun isNewer(candidate: String, current: String): Boolean {
            fun parts(v: String) = v.substringBefore('-').split('.').map { it.filter(Char::isDigit).toIntOrNull() ?: 0 }
            val a = parts(candidate)
            val b = parts(current)
            for (i in 0 until maxOf(a.size, b.size)) {
                val x = a.getOrElse(i) { 0 }
                val y = b.getOrElse(i) { 0 }
                if (x != y) return x > y
            }
            return false
        }

        /**
         * Picks the APK asset that fits this device from the release asset names: the ABI
         * split matching the first ABI in [abis] that has one (the installed app's ABI comes
         * first), else the universal APK, else the first APK in the list.
         */
        fun pickApkName(names: List<String>, abis: List<String>): String? {
            val apks = names.filter { it.endsWith(".apk", ignoreCase = true) }
            for (abi in abis) {
                val wanted = abi.trim().lowercase()
                if (wanted.isEmpty()) continue
                val hit = apks.firstOrNull { name ->
                    val base = name.substring(0, name.length - 4).lowercase()
                    base.endsWith("-$wanted") || base.endsWith("_$wanted")
                }
                if (hit != null) return hit
            }
            return apks.firstOrNull { it.contains("universal", ignoreCase = true) } ?: apks.firstOrNull()
        }

        /** The asset object of [pickApkName] for the asset list of a GitHub release. */
        fun pickApkAsset(assets: List<JSONObject>, abis: List<String>): JSONObject? {
            val byName = LinkedHashMap<String, JSONObject>()
            for (asset in assets) {
                val name = asset.optString("name")
                if (name.isNotEmpty()) byName[name] = asset
            }
            val picked = pickApkName(byName.keys.toList(), abis) ?: return null
            return byName[picked]
        }
    }
}
