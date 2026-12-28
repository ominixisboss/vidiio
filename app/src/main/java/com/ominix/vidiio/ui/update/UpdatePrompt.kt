package com.ominix.vidiio.ui.update

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import com.ominix.vidiio.data.update.AppUpdater
import com.ominix.vidiio.data.update.UpdateInstallState
import kotlinx.coroutines.delay

/**
 * Checks GitHub for a newer release once per launch and, when [AppUpdater.offered] holds one,
 * offers to download and install it. The download runs in [AppUpdater], so closing or leaving
 * this dialog does not cancel it; progress and errors come from [AppUpdater.installState].
 */
@Composable
fun UpdatePrompt(updater: AppUpdater, checkOnStart: Boolean) {
    LaunchedEffect(checkOnStart) {
        if (checkOnStart && updater.offered.value == null) updater.check()?.let { updater.offered.value = it }
    }
    val update by updater.offered.collectAsState()
    val install by updater.installState.collectAsState()
    val current = update ?: return
    val progress = (install as? UpdateInstallState.Downloading)?.progress
    val error = (install as? UpdateInstallState.Error)?.message
    val latestUpdate by rememberUpdatedState(current)
    val focus = remember { FocusRequester() }

    // canRequestPackageInstalls() only changes while the viewer is in system Settings, so
    // read it again when the app comes back to the foreground. When they went there from
    // this dialog, start the update right away once installs are allowed.
    var canInstall by remember { mutableStateOf(updater.canInstall()) }
    var awaitingPermission by remember { mutableStateOf(false) }
    val lifecycleOwner = LocalLifecycleOwner.current
    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                val allowed = updater.canInstall()
                canInstall = allowed
                if (allowed && awaitingPermission) {
                    awaitingPermission = false
                    updater.clearInstallError()
                    updater.downloadAndInstall(latestUpdate)
                }
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    LaunchedEffect(current) {
        updater.clearInstallError()
        awaitingPermission = false
        canInstall = updater.canInstall()
        delay(150)
        runCatching { focus.requestFocus() }
    }

    AlertDialog(
        onDismissRequest = {
            if (progress == null) {
                updater.clearInstallError()
                updater.offered.value = null
            }
        },
        title = { Text("Update to ${current.version}") },
        text = {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                when {
                    error != null -> {
                        Text(
                            "Couldn't download the update: $error",
                            color = MaterialTheme.colorScheme.error
                        )
                        Text("Check the connection and press Update to try again.")
                    }
                    progress != null -> {
                        Text("Downloading update… ${(progress * 100).toInt()}%")
                        LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth())
                        Text(
                            "The system installer opens when the download is done.",
                            fontSize = 13.sp,
                            color = MaterialTheme.colorScheme.onSurfaceVariant
                        )
                    }
                    else -> {
                        Text("A new version of Vidiio is available.")
                        if (current.assetName.isNotBlank()) {
                            Text(
                                "File: ${current.assetName}",
                                fontSize = 12.sp,
                                color = MaterialTheme.colorScheme.onSurfaceVariant
                            )
                        }
                        if (!canInstall) {
                            Text(
                                "Allow Vidiio to install apps, then come back here. The update starts by itself.",
                                color = MaterialTheme.colorScheme.error,
                                fontSize = 13.sp
                            )
                        }
                        if (current.notes.isNotBlank()) {
                            Text(
                                current.notes,
                                fontSize = 13.sp,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                                modifier = Modifier.heightIn(max = 220.dp).verticalScroll(rememberScrollState())
                            )
                        }
                    }
                }
            }
        },
        confirmButton = {
            TextButton(
                enabled = progress == null,
                modifier = Modifier.focusRequester(focus),
                onClick = {
                    if (!updater.canInstall()) {
                        // Android asks once for permission to install apps from Vidiio.
                        canInstall = false
                        awaitingPermission = true
                        updater.openInstallPermission()
                        return@TextButton
                    }
                    canInstall = true
                    awaitingPermission = false
                    updater.clearInstallError()
                    updater.downloadAndInstall(current)
                }
            ) { Text(if (canInstall) "Update" else "Allow installs") }
        },
        dismissButton = {
            Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                TextButton(
                    enabled = progress == null,
                    onClick = { updater.ignoreVersion(current.version) }
                ) {
                    Text("Don't show again")
                }
                TextButton(
                    enabled = progress == null,
                    onClick = {
                        updater.clearInstallError()
                        updater.offered.value = null
                    }
                ) {
                    Text("Later")
                }
            }
        }
    )
}
